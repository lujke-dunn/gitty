#include <gtest/gtest.h>
#include "test_repo.h"
#include "commands/checkout_command.h"
#include "commands/log_command.h"
#include "commands/status_command.h"
#include "core/database.h"
#include "core/index_pack.h"
#include "core/object_util.h"
#include "core/pack_index.h"
#include "core/pack_reader.h"
#include <array>
#include <cstdio>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <sys/wait.h>

namespace fs = std::filesystem;

namespace {
    struct CatFileObject {
        std::string oid;
        std::string type;
        std::string content;
    };

    std::string shell(const std::string& command, int* exitCode = nullptr) {
        FILE* pipe = popen(command.c_str(), "r");
        if (!pipe) {
            if (exitCode) *exitCode = -1;
            return "";
        }
        std::string output;
        std::array<char, 65536> buffer{};
        size_t got = 0;
        while ((got = fread(buffer.data(), 1, buffer.size(), pipe)) > 0) {
            output.append(buffer.data(), got);
        }
        int status = pclose(pipe);
        if (exitCode) *exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        return output;
    }

    std::string quote(const fs::path& path) {
        return "'" + path.string() + "'";
    }

    std::string readBytes(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    std::string trim(std::string text) {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
        return text;
    }

    std::vector<fs::path> filesWithExtension(const fs::path& directory, const std::string& extension) {
        std::vector<fs::path> found;
        if (!fs::is_directory(directory)) return found;
        for (const auto& entry : fs::directory_iterator(directory)) {
            if (entry.path().extension() == extension) found.push_back(entry.path());
        }
        std::sort(found.begin(), found.end());
        return found;
    }

    std::string generatedText(unsigned seed, size_t lines) {
        std::mt19937 generator(seed);
        std::uniform_int_distribution<int> letters('a', 'z');
        std::ostringstream out;
        for (size_t i = 0; i < lines; ++i) {
            out << "line " << i << ": ";
            for (int j = 0; j < 60; ++j) out << static_cast<char>(letters(generator));
            out << '\n';
        }
        return out.str();
    }

    std::string mutateLines(const std::string& text, unsigned seed, int changes) {
        std::vector<std::string> lines;
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) lines.push_back(line);
        std::mt19937 generator(seed);
        std::uniform_int_distribution<size_t> pick(0, lines.size() - 1);
        for (int i = 0; i < changes; ++i) {
            lines[pick(generator)] = "changed by revision " + std::to_string(seed) + " step " + std::to_string(i);
        }
        std::string result;
        for (const auto& l : lines) result += l + "\n";
        return result;
    }
}

class PackGitTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path root;
    fs::path scratch;
    std::vector<std::unique_ptr<ScopedEnv>> environment;
    std::vector<std::string> commitMessages;

    void SetUp() override {
        if (!TestRepo::gitAvailable()) {
            GTEST_SKIP() << "git is not installed";
        }
        root = fs::path(repo.getPath()) / "work";
        scratch = fs::path(repo.getPath()) / "scratch";
        fs::create_directories(root);
        fs::create_directories(scratch);
        fs::create_directories(fs::path(repo.getPath()) / "home");
        auto set = [&](const std::string& name, const std::optional<std::string>& value) {
            environment.push_back(std::make_unique<ScopedEnv>(name, value));
        };
        set("HOME", (fs::path(repo.getPath()) / "home").string());
        set("XDG_CONFIG_HOME", (fs::path(repo.getPath()) / "home").string());
        set("GIT_CONFIG_NOSYSTEM", "1");
        set("GIT_CEILING_DIRECTORIES", repo.getPath());
        set("GIT_AUTHOR_NAME", "Pack Tester");
        set("GIT_AUTHOR_EMAIL", "pack@example.com");
        set("GIT_COMMITTER_NAME", "Pack Tester");
        set("GIT_COMMITTER_EMAIL", "pack@example.com");
        set("GIT_AUTHOR_DATE", "1700000000 +0000");
        set("GIT_COMMITTER_DATE", "1700000000 +0000");
        set("GIT_DIR", std::nullopt);
        set("GIT_WORK_TREE", std::nullopt);
        set("GIT_OBJECT_DIRECTORY", std::nullopt);
        set("GIT_INDEX_FILE", std::nullopt);
    }

    std::string git(const std::string& arguments, int* exitCode = nullptr, const fs::path& directory = {}) const {
        fs::path where = directory.empty() ? root : directory;
        return shell("cd " + quote(where) + " && git " + arguments, exitCode);
    }

    void gitOk(const std::string& arguments, const fs::path& directory = {}) const {
        int code = 0;
        std::string output = git(arguments + " 2>&1", &code, directory);
        ASSERT_EQ(code, 0) << "git " << arguments << "\n" << output;
    }

    void writeFile(const std::string& path, const std::string& content) const {
        fs::path full = root / path;
        fs::create_directories(full.parent_path());
        std::ofstream(full, std::ios::binary) << content;
    }

    void commitAll(const std::string& message) {
        gitOk("add -A");
        gitOk("commit -q -m '" + message + "'");
        commitMessages.push_back(message);
    }

    void buildHistory() {
        gitOk("init -q -b master");
        gitOk("config core.autocrlf false");
        std::string big = generatedText(1, 4000);
        std::string medium = generatedText(2, 300);
        writeFile("big.txt", big);
        writeFile("docs/guide.md", medium);
        writeFile("docs/guide-copy.md", mutateLines(medium, 99, 3));
        writeFile("empty.txt", "");
        std::string binary;
        for (int i = 0; i < 70000; ++i) binary += static_cast<char>((i * 31 + i / 7) & 0xff);
        writeFile("assets/blob.bin", binary);
        commitAll("initial import");

        for (unsigned revision = 1; revision <= 12; ++revision) {
            big = mutateLines(big, revision, 5);
            writeFile("big.txt", big);
            medium = mutateLines(medium, revision + 100, 2);
            writeFile("docs/guide.md", medium);
            writeFile("src/file" + std::to_string(revision) + ".c", "int value = " + std::to_string(revision) + ";\n");
            if (revision % 4 == 0) {
                binary[static_cast<size_t>(revision) * 100] ^= 0x5a;
                writeFile("assets/blob.bin", binary);
            }
            commitAll("revision " + std::to_string(revision));
        }
        gitOk("tag -a v1.0 -m 'release one'");
        gitOk("checkout -q -b feature");
        writeFile("feature.txt", "feature work\n");
        writeFile("big.txt", mutateLines(big, 777, 10));
        gitOk("add -A");
        gitOk("commit -q -m 'feature commit'");
        gitOk("checkout -q master");
        big = mutateLines(big, 555, 4);
        writeFile("big.txt", big);
        commitAll("final master commit");
    }

    void gcAggressively() {
        gitOk("gc -q --aggressive --prune=now");
        gitOk("repack -q -adf --depth=50 --window=50");
        gitOk("prune-packed");
    }

    fs::path objectsDir() const { return root / ".git" / "objects"; }

    std::vector<CatFileObject> allCatFileObjects(const fs::path& directory = {}) const {
        std::string output = git("cat-file --batch-all-objects --batch", nullptr, directory);
        std::vector<CatFileObject> objects;
        size_t position = 0;
        while (position < output.size()) {
            size_t newline = output.find('\n', position);
            std::istringstream header(output.substr(position, newline - position));
            CatFileObject object;
            size_t size = 0;
            header >> object.oid >> object.type >> size;
            object.content = output.substr(newline + 1, size);
            position = newline + 1 + size + 1;
            objects.push_back(std::move(object));
        }
        return objects;
    }

    size_t looseObjectCount() const {
        size_t count = 0;
        for (const auto& entry : fs::directory_iterator(objectsDir())) {
            std::string name = entry.path().filename().string();
            if (entry.is_directory() && name.size() == 2 && ObjectUtils::isHex(name)) {
                count += static_cast<size_t>(std::distance(fs::directory_iterator(entry.path()), fs::directory_iterator()));
            }
        }
        return count;
    }
};

TEST_F(PackGitTest, ReadsEveryObjectAfterAggressiveGc) {
    buildHistory();
    gcAggressively();
    ASSERT_EQ(looseObjectCount(), 0u);

    std::vector<fs::path> packs = filesWithExtension(objectsDir() / "pack", ".pack");
    ASSERT_EQ(packs.size(), 1u);
    std::string verbose = git("verify-pack -v " + quote(packs[0]));
    ASSERT_NE(verbose.find("chain length = 2"), std::string::npos) << "fixture produced no delta chains";

    auto objects = allCatFileObjects();
    ASSERT_GT(objects.size(), 40u);
    std::map<std::string, int> typeCounts;

    Database database(objectsDir());
    EXPECT_EQ(database.packCount(), 1u);
    for (const auto& expected : objects) {
        ASSERT_TRUE(database.exists(expected.oid)) << expected.oid;
        RawObject actual = database.read(expected.oid);
        EXPECT_EQ(actual.type, expected.type) << expected.oid;
        EXPECT_EQ(actual.content.size(), expected.content.size()) << expected.oid;
        EXPECT_TRUE(actual.content == expected.content) << expected.oid;
        ++typeCounts[actual.type];
    }
    EXPECT_GT(typeCounts["commit"], 10);
    EXPECT_GT(typeCounts["tree"], 10);
    EXPECT_GT(typeCounts["blob"], 10);
    EXPECT_EQ(typeCounts["tag"], 1);

    fs::path index = packs[0];
    index.replace_extension(".idx");
    PackObjectSource source(index);
    EXPECT_TRUE(source.verify());
    EXPECT_EQ(source.getPack().getObjectCount(), objects.size());

    for (const auto& probe : {objects.front(), objects.back()}) {
        std::string size = trim(git("cat-file -s " + probe.oid));
        EXPECT_EQ(std::to_string(database.read(probe.oid).content.size()), size);
        EXPECT_EQ(trim(git("cat-file -t " + probe.oid)), database.read(probe.oid).type);
    }
}

TEST_F(PackGitTest, ShortShaPrefixesSpanLooseAndPackedObjects) {
    buildHistory();
    gcAggressively();
    Database database(objectsDir());
    std::set<std::string> all;
    for (const auto& object : allCatFileObjects()) all.insert(object.oid);
    for (int i = 0; i < 40; ++i) {
        all.insert(database.writeObject("blob", "loose object number " + std::to_string(i)));
    }
    ASSERT_GT(looseObjectCount(), 0u);

    Database reopened(objectsDir());
    for (const auto& oid : all) {
        auto matches = reopened.findOidsWithPrefix(oid.substr(0, 10));
        ASSERT_EQ(matches.size(), 1u) << oid;
        EXPECT_EQ(*matches.begin(), oid);
    }
    for (const std::string prefix : {"0a", "3c", "e6", "ff", "12"}) {
        std::set<std::string> expected;
        for (const auto& oid : all) if (oid.rfind(prefix, 0) == 0) expected.insert(oid);
        EXPECT_EQ(reopened.findOidsWithPrefix(prefix), expected) << prefix;
    }
    std::string sample = *all.begin();
    std::string upper = sample.substr(0, 8);
    std::transform(upper.begin(), upper.end(), upper.begin(), ::toupper);
    EXPECT_EQ(reopened.findOidsWithPrefix(upper).count(sample), 1u);
    std::string resolved = trim(git("rev-parse --verify --quiet " + sample.substr(0, 12)));
    EXPECT_EQ(resolved, sample);
}

TEST_F(PackGitTest, ReadsAndWritesIndexVersionOne) {
    buildHistory();
    gcAggressively();
    fs::path pack = filesWithExtension(objectsDir() / "pack", ".pack").at(0);
    fs::path gitV1 = scratch / "git-v1.idx";
    gitOk("index-pack --index-version=1 -o " + quote(gitV1) + " " + quote(pack));

    PackIndex v1(gitV1);
    EXPECT_EQ(v1.getVersion(), 1u);
    EXPECT_TRUE(v1.verify());

    fs::path idx = pack;
    idx.replace_extension(".idx");
    fs::permissions(idx, fs::perms::owner_all, fs::perm_options::add);
    fs::copy_file(gitV1, idx, fs::copy_options::overwrite_existing);
    fs::remove(fs::path(pack).replace_extension(".rev"));

    Database database(objectsDir());
    for (const auto& expected : allCatFileObjects()) {
        RawObject actual = database.read(expected.oid);
        ASSERT_EQ(actual.type, expected.type);
        ASSERT_TRUE(actual.content == expected.content) << expected.oid;
    }
    EXPECT_TRUE(PackObjectSource(idx).verify());

    IndexPackOptions options;
    options.indexVersion = 1;
    fs::path out = scratch / "gitty-v1";
    IndexPackResult result = indexPack(database, pack, out, options);
    EXPECT_EQ(readBytes(result.indexPath), readBytes(gitV1));
}

TEST_F(PackGitTest, HandlesLargeOffsetTable) {
    buildHistory();
    gcAggressively();
    fs::path pack = filesWithExtension(objectsDir() / "pack", ".pack").at(0);
    fs::path gitLarge = scratch / "git-large.idx";
    gitOk("index-pack --index-version=2,0x10 -o " + quote(gitLarge) + " " + quote(pack));

    std::string raw = readBytes(gitLarge);
    fs::path normalIdx = pack;
    normalIdx.replace_extension(".idx");
    ASSERT_GT(raw.size(), readBytes(normalIdx).size()) << "git did not emit a 64-bit offset table";

    PackIndex large(gitLarge);
    PackIndex normal(normalIdx);
    ASSERT_EQ(large.size(), normal.size());
    for (size_t i = 0; i < normal.size(); ++i) {
        EXPECT_EQ(large.oidAt(i), normal.oidAt(i));
        EXPECT_EQ(large.offsetAt(i), normal.offsetAt(i));
        EXPECT_EQ(large.crcAt(i), normal.crcAt(i));
    }

    Database database(objectsDir());
    IndexPackOptions options;
    options.off32Limit = 0x10;
    IndexPackResult result = indexPack(database, pack, scratch / "gitty-large", options);
    EXPECT_EQ(readBytes(result.indexPath), raw);

    fs::permissions(normalIdx, fs::perms::owner_all, fs::perm_options::add);
    fs::copy_file(gitLarge, normalIdx, fs::copy_options::overwrite_existing);
    Database viaLarge(objectsDir());
    for (const auto& expected : allCatFileObjects()) {
        ASSERT_TRUE(viaLarge.read(expected.oid).content == expected.content) << expected.oid;
    }
}

TEST_F(PackGitTest, IndexPackMatchesGitByteForByte) {
    buildHistory();
    fs::path pack = scratch / "incoming.pack";
    gitOk("pack-objects --all --stdout --delta-base-offset --depth=50 --window=20 < /dev/null > " + quote(pack));

    fs::path gitIdx = scratch / "git.idx";
    gitOk("index-pack -o " + quote(gitIdx) + " " + quote(pack));

    TestRepo empty;
    fs::path emptyObjects = empty.initGitDir() / "objects";
    Database database(emptyObjects);
    IndexPackResult result = indexPack(database, pack, emptyObjects / "pack", false);

    EXPECT_EQ(readBytes(result.indexPath), readBytes(gitIdx));
    EXPECT_EQ(readBytes(result.packPath), readBytes(pack));
    EXPECT_GT(result.deltaCount, 0u);
    int code = 0;
    std::string output = git("verify-pack -v " + quote(result.indexPath) + " 2>&1", &code);
    EXPECT_EQ(code, 0) << output;

    gitOk("pack-objects --all --stdout --no-reuse-delta < /dev/null > " + quote(scratch / "refdelta.pack"));
    fs::path gitRefIdx = scratch / "git-ref.idx";
    gitOk("index-pack -o " + quote(gitRefIdx) + " " + quote(scratch / "refdelta.pack"));
    IndexPackResult refResult = indexPack(database, scratch / "refdelta.pack", scratch / "ref-out", false);
    EXPECT_EQ(readBytes(refResult.indexPath), readBytes(gitRefIdx));

    Database reopened(emptyObjects);
    for (const auto& expected : allCatFileObjects()) {
        ASSERT_TRUE(reopened.read(expected.oid).content == expected.content) << expected.oid;
    }
}

TEST_F(PackGitTest, FixThinPackMatchesGit) {
    buildHistory();
    gcAggressively();
    fs::path thin = scratch / "thin.pack";
    gitOk("rev-parse HEAD~1 > " + quote(scratch / "base.txt"));
    std::string baseCommit = trim(readBytes(scratch / "base.txt"));
    shell("printf 'master\\n^" + baseCommit + "\\n' | (cd " + quote(root) +
          " && git pack-objects --thin --revs --stdout --no-reuse-delta) > " + quote(thin));
    ASSERT_GT(fs::file_size(thin), 32u);

    fs::path copy = fs::path(repo.getPath()) / "copy";
    fs::copy(root, copy, fs::copy_options::recursive);
    int code = 0;
    std::string gitOutput = shell("cd " + quote(copy) + " && git index-pack --stdin --fix-thin < " + quote(thin), &code);
    ASSERT_EQ(code, 0) << gitOutput;
    std::string gitHash = trim(gitOutput);
    if (gitHash.rfind("pack\t", 0) == 0) gitHash = gitHash.substr(5);
    fs::path gitPackDir = copy / ".git" / "objects" / "pack";

    Database database(objectsDir());
    fs::path out = scratch / "thin-out";
    EXPECT_THROW(indexPack(database, thin, out, false), std::runtime_error);

    IndexPackResult result = indexPack(database, thin, out, true);
    EXPECT_GT(result.thinBasesAppended, 0u);
    EXPECT_EQ(result.packHash, gitHash);
    EXPECT_EQ(readBytes(result.packPath), readBytes(gitPackDir / ("pack-" + gitHash + ".pack")));
    EXPECT_EQ(readBytes(result.indexPath), readBytes(gitPackDir / ("pack-" + gitHash + ".idx")));
    std::string verify = git("verify-pack " + quote(result.indexPath) + " 2>&1", &code);
    EXPECT_EQ(code, 0) << verify;
    EXPECT_TRUE(PackObjectSource(result.indexPath).verify());
}

TEST_F(PackGitTest, UnpackObjectsExplodesGitPack) {
    buildHistory();
    fs::path pack = scratch / "explode.pack";
    gitOk("pack-objects --all --stdout < /dev/null > " + quote(pack));

    TestRepo empty;
    fs::path emptyObjects = empty.initGitDir() / "objects";
    Database database(emptyObjects);
    UnpackResult result = unpackObjects(database, pack);
    auto objects = allCatFileObjects();
    EXPECT_EQ(result.objectCount, objects.size());
    for (const auto& expected : objects) {
        EXPECT_TRUE(fs::exists(ObjectUtils::loosePath(emptyObjects, expected.oid))) << expected.oid;
        ASSERT_TRUE(database.read(expected.oid).content == expected.content) << expected.oid;
    }
}

TEST_F(PackGitTest, ReloadPacksPicksUpNewlyIndexedPack) {
    buildHistory();
    fs::path pack = scratch / "late.pack";
    gitOk("pack-objects --all --stdout < /dev/null > " + quote(pack));

    TestRepo empty;
    fs::path emptyObjects = empty.initGitDir() / "objects";
    Database database(emptyObjects);
    std::string head = trim(git("rev-parse HEAD"));
    EXPECT_FALSE(database.exists(head));
    indexPack(database, pack, emptyObjects / "pack", false);
    EXPECT_FALSE(database.exists(head));
    database.reloadPacks();
    EXPECT_TRUE(database.exists(head));
    EXPECT_EQ(database.read(head).type, "commit");
}

TEST_F(PackGitTest, AlternatesAreConsulted) {
    buildHistory();
    gcAggressively();
    TestRepo borrower;
    fs::path borrowerObjects = borrower.initGitDir() / "objects";
    fs::create_directories(borrowerObjects / "info");
    std::ofstream(borrowerObjects / "info" / "alternates") << objectsDir().string() << "\n";

    Database database(borrowerObjects);
    std::string head = trim(git("rev-parse HEAD"));
    EXPECT_TRUE(database.exists(head));
    EXPECT_EQ(database.read(head).type, "commit");
    EXPECT_EQ(database.findOidsWithPrefix(head.substr(0, 9)).count(head), 1u);
}

TEST_F(PackGitTest, CommandsWorkInRepositoryGcdByGit) {
    buildHistory();
    gcAggressively();
    ASSERT_EQ(looseObjectCount(), 0u);
    ScopedCwd inRepo(root);

    LogCommand log;
    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    int logCode = runCommand(log, {"log"});
    std::string logOutput = testing::internal::GetCapturedStdout();
    std::string logErrors = testing::internal::GetCapturedStderr();
    ASSERT_EQ(logCode, 0) << logErrors;
    for (const auto& message : commitMessages) {
        EXPECT_NE(logOutput.find("    " + message + "\n"), std::string::npos) << message;
    }
    EXPECT_NE(logOutput.find("commit " + trim(git("rev-parse HEAD"))), std::string::npos);

    StatusCommand status;
    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    int statusCode = runCommand(status, {"status"});
    std::string statusOutput = testing::internal::GetCapturedStdout();
    std::string statusErrors = testing::internal::GetCapturedStderr();
    ASSERT_EQ(statusCode, 0) << statusErrors;
    EXPECT_NE(statusOutput.find("On branch master"), std::string::npos) << statusOutput;
    EXPECT_NE(statusOutput.find("nothing to commit, working tree clean"), std::string::npos) << statusOutput;

    CheckoutCommand checkout;
    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    int checkoutCode = runCommand(checkout, {"checkout", "feature"});
    testing::internal::GetCapturedStdout();
    std::string checkoutErrors = testing::internal::GetCapturedStderr();
    ASSERT_EQ(checkoutCode, 0) << checkoutErrors;
    EXPECT_EQ(readBytes(root / "feature.txt"), "feature work\n");
    EXPECT_EQ(readBytes(root / "big.txt"), git("show feature:big.txt"));
    EXPECT_EQ(trim(git("symbolic-ref HEAD")), "refs/heads/feature");
    EXPECT_EQ(trim(git("status --porcelain")), "");
}
