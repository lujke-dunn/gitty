#include <gtest/gtest.h>
#include "cli_helper.h"
#include <fstream>

namespace fs = std::filesystem;

class ConfigCommandTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path root;
    std::unique_ptr<CliTestEnvironment> environment;

    void SetUp() override {
        root = repo.getPath();
        environment = std::make_unique<CliTestEnvironment>(root);
        runGitty({"init", "-q"});
    }

    void TearDown() override {
        environment.reset();
    }
};

TEST_F(ConfigCommandTest, SetThenGet) {
    EXPECT_EQ(runGitty({"config", "user.name", "Ada Lovelace"}).code, 0);
    CliResult result = runGitty({"config", "user.name"});
    EXPECT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "Ada Lovelace\n");
    EXPECT_EQ(runGitty({"config", "--get", "USER.NAME"}).out, "Ada Lovelace\n");
}

TEST_F(ConfigCommandTest, MissingKeyExitsOneSilently) {
    CliResult result = runGitty({"config", "no.such"});
    EXPECT_EQ(result.code, 1);
    EXPECT_TRUE(result.out.empty());
    EXPECT_TRUE(result.err.empty());
}

TEST_F(ConfigCommandTest, InvalidKeysReportGitErrors) {
    CliResult noSection = runGitty({"config", "foo"});
    EXPECT_EQ(noSection.code, 1);
    EXPECT_EQ(noSection.err, "error: key does not contain a section: foo\n");

    CliResult invalid = runGitty({"config", "a.1b", "x"});
    EXPECT_EQ(invalid.code, 1);
    EXPECT_EQ(invalid.err, "error: invalid key: a.1b\n");
}

TEST_F(ConfigCommandTest, MultiValuedKeys) {
    runGitty({"config", "--add", "a.b", "1"});
    runGitty({"config", "--add", "a.b", "2"});
    EXPECT_EQ(runGitty({"config", "--get", "a.b"}).out, "2\n");
    EXPECT_EQ(runGitty({"config", "--get-all", "a.b"}).out, "1\n2\n");

    CliResult overwrite = runGitty({"config", "a.b", "3"});
    EXPECT_EQ(overwrite.code, 5);
    EXPECT_EQ(overwrite.err, "warning: a.b has multiple values\n"
                             "error: cannot overwrite multiple values with a single value\n"
                             "       Use a regexp, --add or --replace-all to change a.b.\n");

    CliResult unset = runGitty({"config", "--unset", "a.b"});
    EXPECT_EQ(unset.code, 5);
    EXPECT_EQ(unset.err, "warning: a.b has multiple values\n");

    EXPECT_EQ(runGitty({"config", "--unset", "a.b", "^1$"}).code, 0);
    EXPECT_EQ(runGitty({"config", "--get-all", "a.b"}).out, "2\n");

    runGitty({"config", "--add", "a.b", "4"});
    EXPECT_EQ(runGitty({"config", "--replace-all", "a.b", "9"}).code, 0);
    EXPECT_EQ(runGitty({"config", "--get-all", "a.b"}).out, "9\n");
}

TEST_F(ConfigCommandTest, UnsetMissingExitsFiveAndUnsetRemovesEmptySection) {
    EXPECT_EQ(runGitty({"config", "--unset", "nope.x"}).code, 5);
    runGitty({"config", "foo.bar", "baz"});
    EXPECT_EQ(runGitty({"config", "--unset", "foo.bar"}).code, 0);
    EXPECT_EQ(readText(root / ".git" / "config").find("[foo]"), std::string::npos);

    runGitty({"config", "--add", "m.v", "1"});
    runGitty({"config", "--add", "m.v", "2"});
    EXPECT_EQ(runGitty({"config", "--unset-all", "m.v"}).code, 0);
    EXPECT_EQ(runGitty({"config", "--unset-all", "m.v"}).code, 5);
}

TEST_F(ConfigCommandTest, ListAndShowOrigin) {
    runGitty({"config", "--global", "user.name", "Global"});
    runGitty({"config", "x.y", "local"});
    CliResult list = runGitty({"config", "--list"});
    EXPECT_EQ(list.code, 0);
    EXPECT_EQ(list.out.rfind("user.name=Global\ncore.repositoryformatversion=0\n", 0), 0u);
    EXPECT_NE(list.out.find("x.y=local\n"), std::string::npos);

    CliResult origin = runGitty({"-c", "a.b=1", "config", "-l", "--show-origin"});
    fs::path globalFile = root / "home" / ".gitconfig";
    EXPECT_NE(origin.out.find("file:" + globalFile.string() + "\tuser.name=Global\n"), std::string::npos);
    EXPECT_NE(origin.out.find("file:.git/config\tx.y=local\n"), std::string::npos);
    EXPECT_NE(origin.out.find("command line:\ta.b=1\n"), std::string::npos);

    EXPECT_EQ(runGitty({"config", "--list", "extra"}).code, 129);
}

TEST_F(ConfigCommandTest, ListShowsValuelessKeysWithoutEquals) {
    std::ofstream(root / ".git" / "config", std::ios::app) << "[v]\n\tnoval\n";
    EXPECT_NE(runGitty({"config", "--list"}).out.find("\nv.noval\n"), std::string::npos);
    EXPECT_EQ(runGitty({"config", "v.noval"}).out, "\n");
    EXPECT_EQ(runGitty({"config", "--bool", "v.noval"}).out, "true\n");
}

TEST_F(ConfigCommandTest, GlobalWritesToHomeGitconfig) {
    EXPECT_EQ(runGitty({"config", "--global", "user.email", "me@example.com"}).code, 0);
    EXPECT_EQ(readText(root / "home" / ".gitconfig"), "[user]\n\temail = me@example.com\n");
    EXPECT_EQ(runGitty({"config", "--global", "--get", "user.email"}).out, "me@example.com\n");
    EXPECT_EQ(runGitty({"config", "--local", "user.email"}).code, 1);
    EXPECT_EQ(runGitty({"config", "user.email"}).out, "me@example.com\n");
}

TEST_F(ConfigCommandTest, GlobalListOfMissingFileIsFatal) {
    CliResult result = runGitty({"config", "--global", "--list"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: unable to read config file '" + (root / "home" / ".gitconfig").string()
                          + "': No such file or directory\n");
}

TEST_F(ConfigCommandTest, LocalOverridesGlobal) {
    runGitty({"config", "--global", "core.editor", "vim"});
    runGitty({"config", "core.editor", "nano"});
    EXPECT_EQ(runGitty({"config", "core.editor"}).out, "nano\n");
    EXPECT_EQ(runGitty({"config", "--global", "core.editor"}).out, "vim\n");
}

TEST_F(ConfigCommandTest, FileOption) {
    EXPECT_EQ(runGitty({"config", "--file", "custom.cfg", "s.k", "v"}).code, 0);
    EXPECT_EQ(readText(root / "custom.cfg"), "[s]\n\tk = v\n");
    EXPECT_EQ(runGitty({"config", "-f", "custom.cfg", "--list"}).out, "s.k=v\n");
    EXPECT_EQ(runGitty({"config", "s.k"}).code, 1);
}

TEST_F(ConfigCommandTest, InvalidFileIsFatal) {
    std::ofstream(root / "bad.cfg") << "[bad\n";
    CliResult result = runGitty({"config", "--file", "bad.cfg", "--list"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: bad config line 1 in file bad.cfg\n");
}

TEST_F(ConfigCommandTest, BoolAndIntCanonicalisation) {
    runGitty({"config", "--bool", "x.flag", "yes"});
    runGitty({"config", "--int", "x.size", "1k"});
    EXPECT_EQ(runGitty({"config", "x.flag"}).out, "true\n");
    EXPECT_EQ(runGitty({"config", "x.size"}).out, "1024\n");

    runGitty({"config", "x.raw", "On"});
    EXPECT_EQ(runGitty({"config", "--bool", "x.raw"}).out, "true\n");
    EXPECT_EQ(runGitty({"config", "--type=int", "core.repositoryformatversion"}).out, "0\n");

    CliResult badBool = runGitty({"config", "--bool", "x.y", "maybe"});
    EXPECT_EQ(badBool.code, 128);
    EXPECT_EQ(badBool.err, "fatal: bad boolean config value 'maybe' for 'x.y'\n");

    CliResult badInt = runGitty({"config", "--int", "core.bare"});
    EXPECT_EQ(badInt.code, 128);
    EXPECT_EQ(badInt.err, "fatal: bad numeric config value 'false' for 'core.bare' in file .git/config: invalid unit\n");
}

TEST_F(ConfigCommandTest, DefaultValue) {
    EXPECT_EQ(runGitty({"config", "--default", "fallback", "--get", "no.key"}).out, "fallback\n");
}

TEST_F(ConfigCommandTest, GetRegexp) {
    runGitty({"config", "remote.a.url", "https://a"});
    runGitty({"config", "remote.b.url", "https://b"});
    CliResult result = runGitty({"config", "--get-regexp", "remote\\..*\\.url"});
    EXPECT_EQ(result.out, "remote.a.url https://a\nremote.b.url https://b\n");
}

TEST_F(ConfigCommandTest, RemoveAndRenameSection) {
    runGitty({"config", "old.k", "v"});
    EXPECT_EQ(runGitty({"config", "--rename-section", "old", "new"}).code, 0);
    EXPECT_EQ(runGitty({"config", "new.k"}).out, "v\n");
    EXPECT_EQ(runGitty({"config", "--remove-section", "new"}).code, 0);
    EXPECT_EQ(runGitty({"config", "new.k"}).code, 1);

    CliResult missing = runGitty({"config", "--remove-section", "nope"});
    EXPECT_EQ(missing.code, 128);
    EXPECT_EQ(missing.err, "fatal: no such section: nope\n");

    CliResult missingRename = runGitty({"config", "--rename-section", "nope", "x"});
    EXPECT_EQ(missingRename.code, 128);
    EXPECT_EQ(missingRename.err, "fatal: no such section: nope\n");
}

TEST_F(ConfigCommandTest, ArgumentErrors) {
    CliResult none = runGitty({"config"});
    EXPECT_EQ(none.code, 129);
    EXPECT_EQ(none.err, "error: no action specified\n");

    CliResult get = runGitty({"config", "--get"});
    EXPECT_EQ(get.code, 129);
    EXPECT_EQ(get.err, "error: wrong number of arguments, should be from 1 to 2\n");
}

TEST_F(ConfigCommandTest, LockedConfigCannotBeWritten) {
    std::ofstream(root / ".git" / "config.lock") << "";
    CliResult result = runGitty({"config", "a.b", "c"});
    EXPECT_EQ(result.code, 255);
    EXPECT_EQ(result.err, "error: could not lock config file .git/config: File exists\n");
}

TEST_F(ConfigCommandTest, SetOutsideRepositoryIsFatal) {
    fs::create_directories(root / "outside");
    TestRepo outside;
    ScopedCwd cwd(outside.getPath());
    CliResult result = runGitty({"config", "a.b", "c"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: not in a git directory\n");
}

TEST_F(ConfigCommandTest, RealGitReadsWhatGittyWrote) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    runGitty({"config", "user.name", "Quote \"Me\" # not comment"});
    runGitty({"config", "--add", "multi.v", "1"});
    runGitty({"config", "--add", "multi.v", "2"});
    runGitty({"config", "--global", "global.key", "g"});
    int code = 0;
    std::string output = repo.runGit("config --list", &code);
    EXPECT_EQ(code, 0);
    EXPECT_NE(output.find("user.name=Quote \"Me\" # not comment\n"), std::string::npos);
    EXPECT_NE(output.find("multi.v=1\nmulti.v=2\n"), std::string::npos);
    EXPECT_NE(output.find("global.key=g\n"), std::string::npos);
}

TEST_F(ConfigCommandTest, GittyListMatchesRealGitList) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    repo.runGit("config section.key value");
    repo.runGit("config --add section.multi a");
    repo.runGit("config --add section.multi b");
    repo.runGit("config 'sub.Name With Space.k' v");
    std::string expected = repo.runGit("config --local --list");
    EXPECT_EQ(runGitty({"config", "--local", "--list"}).out, expected);
}
