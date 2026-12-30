#include <gtest/gtest.h>
#include "cli_helper.h"
#include <fstream>

namespace fs = std::filesystem;

class InitCliTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path root;
    std::unique_ptr<CliTestEnvironment> environment;

    void SetUp() override {
        root = fs::path(repo.getPath());
        environment = std::make_unique<CliTestEnvironment>(root);
    }

    void TearDown() override {
        environment.reset();
    }
};

TEST_F(InitCliTest, PrintsGitMessagesForInitAndReinit) {
    CliResult first = runGitty({"init", "project"});
    EXPECT_EQ(first.code, 0);
    EXPECT_EQ(first.out, "Initialized empty Git repository in " + (root / "project" / ".git").string() + "/\n");
    EXPECT_NE(first.err.find("hint: Using 'master' as the name for the initial branch."), std::string::npos);

    CliResult second = runGitty({"init", "project"});
    EXPECT_EQ(second.out, "Reinitialized existing Git repository in " + (root / "project" / ".git").string() + "/\n");
    EXPECT_TRUE(second.err.empty());
}

TEST_F(InitCliTest, CreatesStandardLayout) {
    runGitty({"init", "-q"});
    fs::path gitDir = root / ".git";
    for (const char* dir : {"objects/info", "objects/pack", "refs/heads", "refs/tags", "hooks", "info"}) {
        EXPECT_TRUE(fs::is_directory(gitDir / dir)) << dir;
    }
    EXPECT_EQ(readText(gitDir / "description"),
              "Unnamed repository; edit this file 'description' to name the repository.\n");
    EXPECT_EQ(readText(gitDir / "info" / "exclude").rfind("# git ls-files --others --exclude-from=.git/info/exclude\n", 0),
              0u);
    EXPECT_EQ(readText(gitDir / "HEAD"), "ref: refs/heads/master\n");
    std::string config = readText(gitDir / "config");
    EXPECT_NE(config.find("\trepositoryformatversion = 0\n"), std::string::npos);
    EXPECT_NE(config.find("\tfilemode = true\n"), std::string::npos);
    EXPECT_NE(config.find("\tbare = false\n"), std::string::npos);
    EXPECT_NE(config.find("\tlogallrefupdates = true\n"), std::string::npos);
}

TEST_F(InitCliTest, QuietPrintsNothing) {
    CliResult result = runGitty({"init", "--quiet"});
    EXPECT_EQ(result.code, 0);
    EXPECT_TRUE(result.out.empty());
    EXPECT_TRUE(result.err.empty());
}

TEST_F(InitCliTest, ReinitKeepsHeadConfigAndData) {
    runGitty({"init", "-q", "-b", "trunk"});
    runGitty({"config", "user.name", "Keep Me"});
    runGitty({"config", "core.filemode", "false"});
    std::ofstream(root / ".git" / "objects" / "marker") << "data";

    CliResult result = runGitty({"init", "-b", "other"});
    EXPECT_EQ(result.code, 0);
    EXPECT_EQ(result.err, "warning: re-init: ignored --initial-branch=other\n");
    EXPECT_EQ(readText(root / ".git" / "HEAD"), "ref: refs/heads/trunk\n");
    EXPECT_EQ(runGitty({"config", "user.name"}).out, "Keep Me\n");
    EXPECT_EQ(runGitty({"config", "core.filemode"}).out, "false\n");
    EXPECT_EQ(readText(root / ".git" / "objects" / "marker"), "data");
}

TEST_F(InitCliTest, InitialBranchOptionAndConfig) {
    runGitty({"init", "-q", "--initial-branch=main", "a"});
    EXPECT_EQ(readText(root / "a" / ".git" / "HEAD"), "ref: refs/heads/main\n");

    runGitty({"config", "--global", "init.defaultBranch", "trunk"});
    CliResult configured = runGitty({"init", "b"});
    EXPECT_EQ(readText(root / "b" / ".git" / "HEAD"), "ref: refs/heads/trunk\n");
    EXPECT_TRUE(configured.err.empty());

    runGitty({"-c", "init.defaultBranch=dev", "init", "-q", "c"});
    EXPECT_EQ(readText(root / "c" / ".git" / "HEAD"), "ref: refs/heads/dev\n");
}

TEST_F(InitCliTest, InvalidInitialBranchIsFatal) {
    CliResult result = runGitty({"init", "-b", "a..b", "bad"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: invalid initial branch name: 'a..b'\n");
}

TEST_F(InitCliTest, BareRepository) {
    CliResult result = runGitty({"init", "--bare", "store.git"});
    EXPECT_EQ(result.out, "Initialized empty Git repository in " + (root / "store.git").string() + "/\n");
    EXPECT_TRUE(fs::exists(root / "store.git" / "HEAD"));
    EXPECT_FALSE(fs::exists(root / "store.git" / ".git"));
    std::string config = readText(root / "store.git" / "config");
    EXPECT_NE(config.find("\tbare = true\n"), std::string::npos);
    EXPECT_EQ(config.find("logallrefupdates"), std::string::npos);
}

TEST_F(InitCliTest, CreatesMissingDirectories) {
    EXPECT_EQ(runGitty({"init", "-q", "deep/nested/dir"}).code, 0);
    EXPECT_TRUE(fs::exists(root / "deep" / "nested" / "dir" / ".git" / "HEAD"));
}

TEST_F(InitCliTest, TooManyArgumentsIsUsageError) {
    CliResult result = runGitty({"init", "a", "b"});
    EXPECT_EQ(result.code, 129);
    EXPECT_EQ(result.err.rfind("usage: gitty init", 0), 0u);
}

TEST_F(InitCliTest, RealGitAcceptsGittyRepositories) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    runGitty({"init", "-q", "-b", "main"});
    int code = 0;
    std::string status = repo.runGit("status", &code);
    EXPECT_EQ(code, 0);
    EXPECT_NE(status.find("On branch main"), std::string::npos);
    repo.runGit("fsck --strict", &code);
    EXPECT_EQ(code, 0);

    runGitty({"init", "-q", "--bare", "bare.git"});
    EXPECT_EQ(repo.runGit("--git-dir=bare.git rev-parse --is-bare-repository"), "true\n");
}
