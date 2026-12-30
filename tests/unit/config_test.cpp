#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/config.h"
#include "core/lock_file.h"
#include <fstream>

namespace fs = std::filesystem;

class ConfigTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path home;
    fs::path gitDir;
    std::unique_ptr<ScopedEnv> homeEnv;
    std::unique_ptr<ScopedEnv> xdgEnv;
    std::unique_ptr<ScopedEnv> globalEnv;

    void SetUp() override {
        home = fs::path(repo.getPath()) / "home";
        fs::create_directories(home);
        gitDir = repo.initGitDir();
        homeEnv = std::make_unique<ScopedEnv>("HOME", home.string());
        xdgEnv = std::make_unique<ScopedEnv>("XDG_CONFIG_HOME", std::nullopt);
        globalEnv = std::make_unique<ScopedEnv>("GIT_CONFIG_GLOBAL", std::nullopt);
    }

    void writeLocal(const std::string& content) {
        std::ofstream(gitDir / "config") << content;
    }

    std::string readLocal() {
        return repo.readFile(".git/config");
    }

    Config load() {
        return Config::forRepository(gitDir);
    }
};

TEST_F(ConfigTest, LocalOverridesGlobalWhichOverridesXdg) {
    fs::create_directories(home / ".config" / "git");
    std::ofstream(home / ".config" / "git" / "config") << "[user]\n\tname = Xdg\n\temail = xdg@example.com\n\teditor = xdg-ed\n";
    std::ofstream(home / ".gitconfig") << "[user]\n\tname = Global\n\temail = global@example.com\n";
    writeLocal("[user]\n\tname = Local\n");

    Config config = load();
    EXPECT_EQ(config.get("user.name"), "Local");
    EXPECT_EQ(config.get("user.email"), "global@example.com");
    EXPECT_EQ(config.get("user.editor"), "xdg-ed");
    EXPECT_EQ(config.getAll("user.name"), (std::vector<std::string>{"Xdg", "Global", "Local"}));
}

TEST_F(ConfigTest, XdgConfigHomeIsRespected) {
    fs::path xdg = fs::path(repo.getPath()) / "xdg";
    fs::create_directories(xdg / "git");
    std::ofstream(xdg / "git" / "config") << "[core]\n\teditor = from-xdg\n";
    ScopedEnv overrideXdg("XDG_CONFIG_HOME", xdg.string());
    EXPECT_EQ(load().get("core.editor"), "from-xdg");
}

TEST_F(ConfigTest, MissingFilesYieldNothing) {
    Config config = load();
    EXPECT_FALSE(config.get("user.name").has_value());
    EXPECT_EQ(config.getOr("user.name", "fallback"), "fallback");
    EXPECT_TRUE(config.getAll("user.name").empty());
}

TEST_F(ConfigTest, SectionAndKeyNamesAreCaseInsensitiveSubsectionsAreNot) {
    writeLocal("[Core]\n\tFileMode = true\n[remote \"Origin\"]\n\turl = upper\n[remote \"origin\"]\n\tURL = lower\n");
    Config config = load();
    EXPECT_EQ(config.get("core.filemode"), "true");
    EXPECT_EQ(config.get("CORE.FILEMODE"), "true");
    EXPECT_EQ(config.get("remote.Origin.url"), "upper");
    EXPECT_EQ(config.get("remote.origin.url"), "lower");
    EXPECT_EQ(config.subsections("remote"), (std::vector<std::string>{"Origin", "origin"}));
}

TEST_F(ConfigTest, SubsectionsMayContainDotsAndQuotes) {
    writeLocal("[branch \"feature/v1.2\"]\n\tremote = origin\n[weird \"a\\\"b\"]\n\tk = v\n");
    Config config = load();
    EXPECT_EQ(config.get("branch.feature/v1.2.remote"), "origin");
    EXPECT_EQ(config.get("weird.a\"b.k"), "v");
}

TEST_F(ConfigTest, LegacyDottedSectionHeader) {
    writeLocal("[Section.Sub]\n\tkey = v\n");
    EXPECT_EQ(load().get("section.sub.key"), "v");
}

TEST_F(ConfigTest, ValueParsingHandlesQuotesEscapesCommentsAndContinuations) {
    writeLocal(
        "# leading comment\n"
        "[test]\n"
        "\tplain = hello world   \n"
        "\tquoted = \"  padded  \"\n"
        "\tescapes = tab\\there\\nnewline \\\"q\\\" back\\\\slash\n"
        "\tcomment = value # trailing comment\n"
        "\tsemi = value ; other comment\n"
        "\thash = \"a # not comment\"\n"
        "\tcontinued = first \\\n"
        "second\n"
        "\tmixed = a\"  b  \"c\n"
        "\tempty =\n"
        "\tflag\n");
    Config config = load();
    EXPECT_EQ(config.get("test.plain"), "hello world");
    EXPECT_EQ(config.get("test.quoted"), "  padded  ");
    EXPECT_EQ(config.get("test.escapes"), "tab\there\nnewline \"q\" back\\slash");
    EXPECT_EQ(config.get("test.comment"), "value");
    EXPECT_EQ(config.get("test.semi"), "value");
    EXPECT_EQ(config.get("test.hash"), "a # not comment");
    EXPECT_EQ(config.get("test.continued"), "first second");
    EXPECT_EQ(config.get("test.mixed"), "a  b  c");
    EXPECT_EQ(config.get("test.empty"), "");
    EXPECT_EQ(config.getBool("test.flag"), true);
    EXPECT_EQ(config.getBool("test.empty"), false);
}

TEST_F(ConfigTest, BooleanValues) {
    writeLocal("[b]\n\ta = yes\n\tb = Off\n\tc = 1\n\td = maybe\n");
    Config config = load();
    EXPECT_EQ(config.getBool("b.a"), true);
    EXPECT_EQ(config.getBool("b.b"), false);
    EXPECT_EQ(config.getBool("b.c"), true);
    EXPECT_FALSE(config.getBool("b.missing").has_value());
    EXPECT_THROW(config.getBool("b.d"), ConfigError);
}

TEST_F(ConfigTest, MultiValuedKeys) {
    writeLocal("[remote \"origin\"]\n\tfetch = one\n\tfetch = two\n[remote \"origin\"]\n\tfetch = three\n");
    Config config = load();
    EXPECT_EQ(config.get("remote.origin.fetch"), "three");
    EXPECT_EQ(config.getAll("remote.origin.fetch"), (std::vector<std::string>{"one", "two", "three"}));
}

TEST_F(ConfigTest, MalformedFileRaisesError) {
    writeLocal("[core]\n\tkey = \"unterminated\n");
    EXPECT_THROW(load(), ConfigError);
    writeLocal("key = outside section\n");
    EXPECT_THROW(load(), ConfigError);
}

TEST_F(ConfigTest, InvalidKeyNames) {
    Config config = load();
    EXPECT_THROW(config.get("nosection"), ConfigError);
    EXPECT_THROW(config.get("core."), ConfigError);
    EXPECT_THROW(config.set("core.1bad", "x"), ConfigError);
}

TEST_F(ConfigTest, SetReplacesValueInPlacePreservingTheRestOfTheFile) {
    writeLocal("# keep me\n[core]\n\tbare = false ; inline\n\tfilemode = true\n\n[user]\n\tname = Old\n");
    Config config = load();
    config.set("core.bare", "true");
    EXPECT_EQ(readLocal(), "# keep me\n[core]\n\tbare = true\n\tfilemode = true\n\n[user]\n\tname = Old\n");
    EXPECT_EQ(config.get("core.bare"), "true");
}

TEST_F(ConfigTest, SetAppendsToExistingSectionOrCreatesOne) {
    writeLocal("[core]\n\tbare = false\n[user]\n\tname = A\n");
    Config config = load();
    config.set("core.editor", "vim");
    config.set("remote.origin.url", "https://example.com/r.git");
    EXPECT_EQ(readLocal(),
              "[core]\n\tbare = false\n\teditor = vim\n[user]\n\tname = A\n"
              "[remote \"origin\"]\n\turl = https://example.com/r.git\n");
    EXPECT_EQ(load().get("remote.origin.url"), "https://example.com/r.git");
}

TEST_F(ConfigTest, SetCreatesFileWhenMissing) {
    fs::remove(gitDir / "config");
    Config config = load();
    config.set("user.name", "Fresh");
    EXPECT_EQ(readLocal(), "[user]\n\tname = Fresh\n");
}

TEST_F(ConfigTest, SetQuotesAndEscapesValuesSoTheyRoundTrip) {
    Config config = load();
    std::string tricky = " lead # hash; \"quote\" back\\slash\ttab\nline ";
    config.set("test.tricky", tricky);
    EXPECT_EQ(load().get("test.tricky"), tricky);
}

TEST_F(ConfigTest, WrittenValuesAreReadableByRealGit) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not on PATH";
    Config config = load();
    config.set("user.name", "Name With Spaces");
    config.set("test.value", " padded; with # specials ");
    config.set("remote.origin.url", "https://example.com/x.git");
    std::string configFile = (gitDir / "config").string();
    EXPECT_EQ(repo.runGit("config --file '" + configFile + "' user.name"), "Name With Spaces\n");
    EXPECT_EQ(repo.runGit("config --file '" + configFile + "' test.value"), " padded; with # specials \n");
    EXPECT_EQ(repo.runGit("config --file '" + configFile + "' remote.origin.url"), "https://example.com/x.git\n");
}

TEST_F(ConfigTest, ReadsValuesWrittenByRealGit) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not on PATH";
    std::string configFile = (gitDir / "config").string();
    repo.runGit("config --file '" + configFile + "' test.value '  spaced \"quoted\" ; semi'");
    repo.runGit("config --file '" + configFile + "' --add multi.key one");
    repo.runGit("config --file '" + configFile + "' --add multi.key two");
    Config config = load();
    EXPECT_EQ(config.get("test.value"), "  spaced \"quoted\" ; semi");
    EXPECT_EQ(config.getAll("multi.key"), (std::vector<std::string>{"one", "two"}));
}

TEST_F(ConfigTest, SetOnMultiValuedKeyFails) {
    writeLocal("[m]\n\tk = 1\n\tk = 2\n");
    Config config = load();
    EXPECT_THROW(config.set("m.k", "3"), ConfigError);
    EXPECT_EQ(readLocal(), "[m]\n\tk = 1\n\tk = 2\n");
}

TEST_F(ConfigTest, AddAppendsAnotherValue) {
    writeLocal("[m]\n\tk = 1\n[other]\n\tx = y\n");
    Config config = load();
    config.add("m.k", "2");
    EXPECT_EQ(config.getAll("m.k"), (std::vector<std::string>{"1", "2"}));
    EXPECT_EQ(readLocal(), "[m]\n\tk = 1\n\tk = 2\n[other]\n\tx = y\n");
}

TEST_F(ConfigTest, UnsetRemovesOnlyTheMatchingLineIncludingContinuations) {
    writeLocal("[a]\n\tkeep = 1\n\tdrop = long \\\nvalue\n\tafter = 2\n");
    Config config = load();
    EXPECT_TRUE(config.unset("a.drop"));
    EXPECT_FALSE(config.unset("a.drop"));
    EXPECT_EQ(readLocal(), "[a]\n\tkeep = 1\n\tafter = 2\n");
}

TEST_F(ConfigTest, UnsetMultiValuedRequiresUnsetAll) {
    writeLocal("[m]\n\tk = 1\n\tk = 2\n\tother = x\n");
    Config config = load();
    EXPECT_THROW(config.unset("m.k"), ConfigError);
    EXPECT_EQ(config.unsetAll("m.k"), 2u);
    EXPECT_EQ(readLocal(), "[m]\n\tother = x\n");
}

TEST_F(ConfigTest, UnsetDoesNotTouchGlobalConfig) {
    std::ofstream(home / ".gitconfig") << "[user]\n\tname = Global\n";
    Config config = load();
    EXPECT_FALSE(config.unset("user.name"));
    EXPECT_EQ(config.get("user.name"), "Global");
}

TEST_F(ConfigTest, RemoveAndRenameSection) {
    writeLocal("[core]\n\tbare = false\n[remote \"origin\"]\n\turl = u\n\tfetch = f\n[user]\n\tname = n\n");
    Config config = load();
    EXPECT_TRUE(config.renameSection("remote.origin", "remote.upstream"));
    EXPECT_EQ(config.get("remote.upstream.url"), "u");
    EXPECT_FALSE(config.get("remote.origin.url").has_value());
    EXPECT_TRUE(config.removeSection("remote.upstream"));
    EXPECT_FALSE(config.removeSection("remote.upstream"));
    EXPECT_EQ(readLocal(), "[core]\n\tbare = false\n[user]\n\tname = n\n");
}

TEST_F(ConfigTest, LockedConfigCannotBeWritten) {
    writeLocal("[core]\n\tbare = false\n");
    std::ofstream(gitDir / "config.lock") << "";
    Config config = load();
    EXPECT_THROW(config.set("core.bare", "true"), LockError);
    EXPECT_EQ(readLocal(), "[core]\n\tbare = false\n");
}
