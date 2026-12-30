#include <gtest/gtest.h>
#include "../helpers/test_repo.h"
#include <string>
#include "../include/core/index.h"
#include <fstream>
#include <openssl/sha.h>
#include <arpa/inet.h>
#include <array>
#include <cstring>
#include <optional>
#include <sys/stat.h>
#include <vector>

namespace fs = std::filesystem;

class IndexTest : public ::testing::Test {
protected:
    std::unique_ptr<TestRepo> repo;
    fs::path gitPath;

    void SetUp() override {
        repo    = std::make_unique<TestRepo>();
        gitPath = fs::path(repo->getPath()) / ".git";
        fs::create_directories(gitPath);

        std::string initCmd = "git init " + repo->getPath() + " 2>&1";
        system(initCmd.c_str());

    }

    fs::path indexPath() const {
        return gitPath / "index";
    }

    std::string readRawIndex() {
        std::ifstream file(indexPath(), std::ios::binary);
        std::stringstream buf;
        buf << file.rdbuf();
        return buf.str();
    }

    std::string fakeOid(int n) {
        std::string oid(40, '0');
        std::string num = std::to_string(n);
        for (size_t i = 0; i < num.size(); i++) {
            oid[40 - num.size() + i] = num[i];
        }
        return oid;
    }

    std::string runGit(const std::string& cmd) const {
        std::string gitDir = (fs::path(repo->getPath()) / ".git").string();
        std::string full = "git --git-dir=" + gitDir + " " + cmd + " 2>&1";
        std::array<char, 4096> buffer;
        std::string result;
        FILE* pipe = popen(full.c_str(), "r");
        if (!pipe) return "";
        while (fgets(buffer.data(), buffer.size(), pipe) != nullptr)
            result += buffer.data();
        pclose(pipe);
        return result;
    }
};

TEST_F(IndexTest, RoundTripForSingleEntry) {
    repo->writeFile("file.cpp", "code");

    {
        Index index(gitPath);
        index.add("file.cpp", fakeOid(1), 0100644);
    }

    Index loaded(gitPath);
    ASSERT_EQ(loaded.getEntries().size(), 1);
    EXPECT_EQ(loaded.getEntries().at("file.cpp").oid, fakeOid(1));
    EXPECT_EQ(loaded.getEntries().at("file.cpp").mode, 0100644);
}

TEST_F(IndexTest, RoundTripPreservesStatFields) {
    repo->writeFile("file.php", "php");

    uint32_t originalSize, originalMtime, originalCtime, originalIno;
    {
        Index index(gitPath);
        index.add("file.php", fakeOid(1), 0100644);
        const auto& entry = index.getEntries().at("file.php");
        originalSize   = entry.size;
        originalMtime  = entry.mtime_sec;
        originalCtime  = entry.ctime_sec;
        originalIno    = entry.ino;
    }

    Index loaded(gitPath);
    const auto& entry = loaded.getEntries().at("file.php");
    EXPECT_EQ(entry.size, originalSize);
    EXPECT_EQ(entry.mtime_sec, originalMtime);
    EXPECT_EQ(entry.ctime_sec, originalCtime);
    EXPECT_EQ(entry.ino, originalIno);
}

TEST_F(IndexTest, RoundTripAfterRemove) {
    repo->writeFile("first.txt", "I am first");
    repo->writeFile("second.xml", "I am a valid xml file");

    {
        Index index(gitPath);
        index.add("first.txt", fakeOid(1), 0100644);
        index.add("second.xml", fakeOid(2), 0100644);
        index.remove("first.txt");
    }

    Index loaded(gitPath);
    EXPECT_EQ(loaded.getEntries().size(), 1);
    EXPECT_FALSE(loaded.isStaged("first.txt"));
    EXPECT_TRUE(loaded.isStaged("second.xml"));
}

TEST_F(IndexTest, RoundTripAfterClear) {
    repo->writeFile("file.txt", "me file yes");
    {
        Index index(gitPath);
        index.add("file.txt", fakeOid(1), 0100644);
        index.clear();
    }

    Index loaded(gitPath);
    EXPECT_EQ(loaded.getEntries().size(), 0);
}

TEST_F(IndexTest, TrailingChecksumValid) {
    repo->writeFile("fie.txt", "data");
    {
        Index index(gitPath);
        index.add("fie.txt", fakeOid(1), 0100644);
    }

    std::string raw = readRawIndex();
    ASSERT_GT(raw.size(), 20u);

    std::string content    = raw.substr(0, raw.size() - 20);
    std::string storedHash = raw.substr(raw.size() - 20);

    unsigned char computed[SHA_DIGEST_LENGTH];
    SHA1(reinterpret_cast<const unsigned char*>(content.data()), content.size(), computed);

    EXPECT_EQ(std::memcmp(computed, storedHash.data(), 20), 0);
}

TEST_F(IndexTest, EntryPadding8ByteAligned) {
    repo->writeFile("abc", "abc");
    repo->writeFile("abcde", "daphyduck");
    repo->writeFile("abcdef", "ronaldmcdonald");

    Index index(gitPath);
    index.add("abc", fakeOid(1), 0100644);
    index.add("abcde", fakeOid(2), 0100644);
    index.add("abcdef", fakeOid(3), 0100644);

    std::string raw = readRawIndex();
    size_t offset = 12;

    for (int i = 0; i < 3; i++) {
        uint16_t flags;
        std::memcpy(&flags, raw.data() + offset + 60, 2);
        uint16_t pathLen = ntohs(flags) & 0xFFF;

        offset += (62 + pathLen + 8) & ~static_cast<size_t>(7);
    }

    EXPECT_EQ(offset, raw.size() - 20);
}

TEST_F(IndexTest, LoadsRejectsInvalidSignature) {
    std::ofstream file(indexPath(), std::ios::binary);
    file << "JUNK";
    file.close();

    EXPECT_THROW(Index index(gitPath), IndexCorruptError);
}

TEST_F(IndexTest, LoadRejectsUnsupportedVersion) {
    std::string data("DIRC", 4);
    uint32_t version = htonl(5);
    data.append(reinterpret_cast<const char*>(&version), 4);
    data.append(4, '\0');
    unsigned char hash[SHA_DIGEST_LENGTH];
    SHA1(reinterpret_cast<const unsigned char*>(data.data()), data.size(), hash);
    data.append(reinterpret_cast<const char*>(hash), SHA_DIGEST_LENGTH);
    std::ofstream file(indexPath(), std::ios::binary);
    file << data;
    file.close();

    EXPECT_THROW(Index index(gitPath), IndexCorruptError);
}

TEST_F(IndexTest, RealGitCanReadIndex) {
    repo->writeFile("hello.txt", "hello");
    repo->writeFile("src/main.cpp", "int main() {}");

    Index index(gitPath);
    index.add("hello.txt", fakeOid(1), 0100644);
    index.add("src/main.cpp", fakeOid(2), 0100644);

    std::string output = runGit("ls-files --stage");

    EXPECT_NE(output.find("hello.txt"), std::string::npos);
    EXPECT_NE(output.find("src/main.cpp"), std::string::npos);
    EXPECT_EQ(output.find("fatal: "), std::string::npos);
    EXPECT_EQ(output.find("error: "), std::string::npos);
}

TEST_F(IndexTest, RealGitReportsCorrectOids) {
    repo->writeFile("file.txt", "text");

    Index index(gitPath);
    index.add("file.txt", fakeOid(42), 0100644);

    std::string output = runGit("ls-files --stage");
    EXPECT_NE(output.find(fakeOid(42)), std::string::npos);
}

namespace {
    std::string sha1Raw(const std::string& data) {
        unsigned char hash[SHA_DIGEST_LENGTH];
        SHA1(reinterpret_cast<const unsigned char*>(data.data()), data.size(), hash);
        return std::string(reinterpret_cast<const char*>(hash), SHA_DIGEST_LENGTH);
    }

    void put32(std::string& out, uint32_t value) {
        uint32_t n = htonl(value);
        out.append(reinterpret_cast<const char*>(&n), 4);
    }

    void put16(std::string& out, uint16_t value) {
        uint16_t n = htons(value);
        out.append(reinterpret_cast<const char*>(&n), 2);
    }

    std::string rawEntry(const std::string& path, uint16_t extraFlags, std::optional<uint16_t> extended, char oidByte) {
        std::string out;
        for (int i = 0; i < 6; i++) put32(out, static_cast<uint32_t>(i + 1));
        put32(out, 0100644);
        put32(out, 7);
        put32(out, 8);
        put32(out, 9);
        out.append(20, oidByte);
        uint16_t flags = static_cast<uint16_t>(std::min<size_t>(path.size(), 0xFFF)) | extraFlags;
        if (extended) flags |= 0x4000;
        put16(out, flags);
        size_t fixed = 62;
        if (extended) {
            put16(out, *extended);
            fixed += 2;
        }
        out += path;
        size_t total = (fixed + path.size() + 8) & ~static_cast<size_t>(7);
        out.append(total - fixed - path.size(), '\0');
        return out;
    }

    std::string rawIndex(uint32_t version, const std::vector<std::string>& entries, const std::string& extensions = "") {
        std::string out("DIRC", 4);
        put32(out, version);
        put32(out, static_cast<uint32_t>(entries.size()));
        for (const auto& e : entries) out += e;
        out += extensions;
        out += sha1Raw(out);
        return out;
    }
}

TEST_F(IndexTest, RoundTripPreservesNanosecondTimestamps) {
    Index index(gitPath);
    IndexEntry entry("nsec.txt", fakeOid(5), 0100644);
    entry.mtime_sec = 1700000000;
    entry.mtime_nsec = 123456789;
    entry.ctime_sec = 1700000001;
    entry.ctime_nsec = 987654321;
    entry.size = 42;
    index.add(entry);

    Index loaded(gitPath);
    const auto& stored = loaded.getEntries().at("nsec.txt");
    EXPECT_EQ(stored.mtime_sec, 1700000000u);
    EXPECT_EQ(stored.mtime_nsec, 123456789u);
    EXPECT_EQ(stored.ctime_sec, 1700000001u);
    EXPECT_EQ(stored.ctime_nsec, 987654321u);
    EXPECT_EQ(stored.size, 42u);
}

TEST_F(IndexTest, AddCapturesNanosecondStatOfWorkingFile) {
    repo->writeFile("stat.txt", "content");
    Index index(gitPath);
    index.add("stat.txt", fakeOid(1), 0100644);
    struct stat st;
    ASSERT_EQ(lstat((fs::path(repo->getPath()) / "stat.txt").c_str(), &st), 0);
    EXPECT_TRUE(index.getEntries().at("stat.txt").matchesStat(st));
}

TEST_F(IndexTest, StoredStatIsNotRefreshedWhenOtherEntriesAreWritten) {
    repo->writeFile("a.txt", "one");
    repo->writeFile("b.txt", "one");
    {
        Index index(gitPath);
        index.add("a.txt", fakeOid(1), 0100644);
    }
    uint32_t before = Index(gitPath).getEntries().at("a.txt").size;
    repo->writeFile("a.txt", "much longer content");
    {
        Index index(gitPath);
        index.add("b.txt", fakeOid(2), 0100644);
    }
    EXPECT_EQ(Index(gitPath).getEntries().at("a.txt").size, before);
}

TEST_F(IndexTest, PathOnEightByteBoundaryGetsFullPadding) {
    Index index(gitPath);
    index.add(IndexEntry("ab", fakeOid(1), 0100644));
    index.add(IndexEntry("abcdefghij", fakeOid(2), 0100644));

    std::string raw = readRawIndex();
    EXPECT_EQ(raw.size(), 12u + 72u + 80u + 20u);
    EXPECT_EQ(raw[12 + 62 + 2], '\0');

    Index loaded(gitPath);
    EXPECT_TRUE(loaded.isStaged("ab"));
    EXPECT_TRUE(loaded.isStaged("abcdefghij"));
    if (TestRepo::gitAvailable()) {
        EXPECT_EQ(runGit("ls-files"), "ab\nabcdefghij\n");
    }
}

TEST_F(IndexTest, ReadsIndexWrittenByGitWithAlignedPath) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    repo->writeFile("ab", "x");
    repo->writeFile("abcdefghij", "y");
    repo->runGit("add ab abcdefghij");
    Index loaded(gitPath);
    ASSERT_EQ(loaded.getEntries().size(), 2u);
    EXPECT_TRUE(loaded.isStaged("ab"));
    EXPECT_TRUE(loaded.isStaged("abcdefghij"));
}

TEST_F(IndexTest, ChecksumMismatchIsCorrupt) {
    Index index(gitPath);
    index.add(IndexEntry("file", fakeOid(1), 0100644));
    std::string raw = readRawIndex();
    raw[raw.size() - 30] ^= 0x01;
    std::ofstream(indexPath(), std::ios::binary | std::ios::trunc) << raw;
    try {
        Index broken(gitPath);
        FAIL() << "expected corrupt index error";
    } catch (const IndexCorruptError& e) {
        EXPECT_STREQ(e.what(), "index file corrupt");
        EXPECT_EQ(e.getReason(), "bad index file sha1 signature");
    }
}

TEST_F(IndexTest, TruncatedIndexIsCorrupt) {
    Index index(gitPath);
    index.add(IndexEntry("file", fakeOid(1), 0100644));
    std::string raw = readRawIndex();
    std::ofstream(indexPath(), std::ios::binary | std::ios::trunc) << raw.substr(0, 40);
    EXPECT_THROW(Index broken(gitPath), IndexCorruptError);
}

TEST_F(IndexTest, EntryCountBeyondDataIsCorrupt) {
    std::string raw = rawIndex(2, {rawEntry("a", 0, std::nullopt, 1)});
    raw[11] = 2;
    std::string body = raw.substr(0, raw.size() - 20);
    std::ofstream(indexPath(), std::ios::binary | std::ios::trunc) << body + sha1Raw(body);
    EXPECT_THROW(Index broken(gitPath), IndexCorruptError);
}

TEST_F(IndexTest, EmptyIndexFileIsCorrupt) {
    std::ofstream(indexPath(), std::ios::binary | std::ios::trunc);
    EXPECT_THROW(Index broken(gitPath), IndexCorruptError);
}

TEST_F(IndexTest, UnorderedEntriesAreCorrupt) {
    std::string raw = rawIndex(2, {rawEntry("b", 0, std::nullopt, 1), rawEntry("a", 0, std::nullopt, 2)});
    std::ofstream(indexPath(), std::ios::binary | std::ios::trunc) << raw;
    EXPECT_THROW(Index broken(gitPath), IndexCorruptError);
}

TEST_F(IndexTest, ReadsVersionThreeExtendedFlags) {
    std::string raw = rawIndex(3, {rawEntry("plain", 0, std::nullopt, 1),
                                   rawEntry("sparse", 0, IndexEntry::kSkipWorktreeFlag, 2)});
    std::ofstream(indexPath(), std::ios::binary | std::ios::trunc) << raw;
    {
        Index index(gitPath);
        ASSERT_EQ(index.getEntries().size(), 2u);
        EXPECT_EQ(index.getEntries().at("sparse").extendedFlags, IndexEntry::kSkipWorktreeFlag);
        EXPECT_EQ(index.getEntries().at("plain").mtime_sec, 3u);
        EXPECT_EQ(index.getEntries().at("plain").mtime_nsec, 4u);
        index.add(IndexEntry("new", fakeOid(3), 0100644));
    }
    std::string written = readRawIndex();
    EXPECT_EQ(written[7], 3);
    Index reloaded(gitPath);
    EXPECT_EQ(reloaded.getEntries().at("sparse").extendedFlags, IndexEntry::kSkipWorktreeFlag);
}

TEST_F(IndexTest, ExtendedFlagInVersionTwoIsCorrupt) {
    std::string raw = rawIndex(2, {rawEntry("x", 0, IndexEntry::kIntentToAddFlag, 1)});
    std::ofstream(indexPath(), std::ios::binary | std::ios::trunc) << raw;
    EXPECT_THROW(Index broken(gitPath), IndexCorruptError);
}

TEST_F(IndexTest, OptionalExtensionsAreSkippedAndDropped) {
    std::string extension("TREE", 4);
    put32(extension, 6);
    extension += "abcdef";
    std::string raw = rawIndex(2, {rawEntry("a", 0, std::nullopt, 1)}, extension);
    std::ofstream(indexPath(), std::ios::binary | std::ios::trunc) << raw;
    {
        Index index(gitPath);
        EXPECT_TRUE(index.isStaged("a"));
        index.add(IndexEntry("b", fakeOid(2), 0100644));
    }
    EXPECT_EQ(readRawIndex().find("TREE"), std::string::npos);
    EXPECT_TRUE(Index(gitPath).isStaged("b"));
}

TEST_F(IndexTest, UnknownRequiredExtensionIsFatal) {
    std::string extension("link", 4);
    put32(extension, 0);
    std::string raw = rawIndex(2, {rawEntry("a", 0, std::nullopt, 1)}, extension);
    std::ofstream(indexPath(), std::ios::binary | std::ios::trunc) << raw;
    EXPECT_THROW(Index broken(gitPath), IndexCorruptError);
}

TEST_F(IndexTest, LongPathsRoundTrip) {
    std::string longPath = std::string(200, 'd') + "/" + std::string(250, 'e') + "/" + std::string(250, 'f');
    longPath = longPath + "/" + longPath + "/" + longPath + "/" + longPath + "/" + longPath + "/" + longPath;
    ASSERT_GT(longPath.size(), 0xFFFu);
    {
        Index index(gitPath);
        index.add(IndexEntry(longPath, fakeOid(1), 0100644));
        index.add(IndexEntry("short", fakeOid(2), 0100644));
    }
    Index loaded(gitPath);
    ASSERT_EQ(loaded.getEntries().size(), 2u);
    EXPECT_TRUE(loaded.isStaged(longPath));
    EXPECT_EQ(loaded.getEntries().at(longPath).oid, fakeOid(1));
    if (TestRepo::gitAvailable()) {
        std::string output = runGit("ls-files --stage");
        EXPECT_NE(output.find(longPath), std::string::npos);
        EXPECT_EQ(output.find("fatal"), std::string::npos);
    }
}

TEST_F(IndexTest, ReadsVersionFourIndexWrittenByGit) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    repo->writeFile("dir/alpha.txt", "a");
    repo->writeFile("dir/alphabet.txt", "b");
    repo->writeFile("zeta", "z");
    repo->runGit("add .");
    repo->runGit("update-index --index-version 4");
    Index loaded(gitPath);
    ASSERT_EQ(loaded.getEntries().size(), 3u);
    EXPECT_TRUE(loaded.isStaged("dir/alpha.txt"));
    EXPECT_TRUE(loaded.isStaged("dir/alphabet.txt"));
    EXPECT_TRUE(loaded.isStaged("zeta"));
}

TEST_F(IndexTest, UnmergedEntriesSurviveRoundTripAndAddResolves) {
    std::string raw = rawIndex(2, {rawEntry("c", 0x1000, std::nullopt, 1), rawEntry("c", 0x2000, std::nullopt, 2),
                                   rawEntry("c", 0x3000, std::nullopt, 3), rawEntry("d", 0, std::nullopt, 4)});
    std::ofstream(indexPath(), std::ios::binary | std::ios::trunc) << raw;
    {
        Index index(gitPath);
        EXPECT_EQ(index.getUnmergedEntries().size(), 3u);
        EXPECT_FALSE(index.isStaged("c"));
        index.add(IndexEntry("e", fakeOid(9), 0100644));
    }
    {
        Index index(gitPath);
        EXPECT_EQ(index.getUnmergedEntries().size(), 3u);
        index.add(IndexEntry("c", fakeOid(7), 0100644));
    }
    Index resolved(gitPath);
    EXPECT_TRUE(resolved.getUnmergedEntries().empty());
    EXPECT_EQ(resolved.getEntries().at("c").oid, fakeOid(7));
}

TEST_F(IndexTest, AddingFileReplacesConflictingDirectoryAndFileEntries) {
    Index index(gitPath);
    index.add(IndexEntry("a", fakeOid(1), 0100644));
    index.add(IndexEntry("a/b", fakeOid(2), 0100644));
    EXPECT_FALSE(index.isStaged("a"));
    index.add(IndexEntry("a/c", fakeOid(3), 0100644));
    index.add(IndexEntry("a", fakeOid(4), 0100644));
    EXPECT_FALSE(index.isStaged("a/b"));
    EXPECT_FALSE(index.isStaged("a/c"));
    EXPECT_TRUE(index.isStaged("a"));
}

TEST_F(IndexTest, BatchedUpdatesWriteOnceUnderLock) {
    Index index(gitPath);
    index.lockForUpdate();
    EXPECT_TRUE(fs::exists(gitPath / "index.lock"));
    for (int i = 0; i < 50; i++) {
        index.add(IndexEntry("f" + std::to_string(i), fakeOid(i + 1), 0100644));
    }
    EXPECT_FALSE(fs::exists(indexPath()));
    index.writeUpdates();
    EXPECT_FALSE(fs::exists(gitPath / "index.lock"));
    EXPECT_EQ(Index(gitPath).getEntries().size(), 50u);
}

TEST_F(IndexTest, ReleasingLockDiscardsBatchedUpdates) {
    Index index(gitPath);
    index.lockForUpdate();
    index.add(IndexEntry("f", fakeOid(1), 0100644));
    index.releaseLock();
    EXPECT_FALSE(fs::exists(gitPath / "index.lock"));
    EXPECT_FALSE(fs::exists(indexPath()));
}

TEST_F(IndexTest, EntriesModifiedAtOrAfterIndexWriteAreRacy) {
    repo->writeFile("racy.txt", "x");
    Index index(gitPath);
    index.add("racy.txt", fakeOid(1), 0100644);
    Index loaded(gitPath);
    IndexEntry entry = loaded.getEntries().at("racy.txt");
    EXPECT_FALSE(loaded.isRacy(entry));
    entry.mtime_sec += 100;
    EXPECT_TRUE(loaded.isRacy(entry));
}

TEST_F(IndexTest, SymlinkStatUsesLinkItself) {
    fs::create_symlink("target-that-does-not-exist", fs::path(repo->getPath()) / "link");
    Index index(gitPath);
    index.add("link", fakeOid(1), 0120000);
    struct stat st;
    ASSERT_EQ(lstat((fs::path(repo->getPath()) / "link").c_str(), &st), 0);
    EXPECT_EQ(IndexEntry::modeFromStat(st), static_cast<mode_t>(0120000));
    EXPECT_TRUE(index.getEntries().at("link").matchesStat(st));
}


