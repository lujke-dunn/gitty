#include <gtest/gtest.h>
#include "test_repo.h"
#include "commands/add_command.h"
#include "commands/branch_command.h"
#include "commands/commit_command.h"
#include "commands/init_command.h"
#include "core/config.h"
#include "core/refs.h"
#include <filesystem>
#include <memory>
#include <vector>

namespace fs = std::filesystem;

class BranchCommandTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path root;
    std::unique_ptr<ScopedCwd> cwd;
    std::vector<std::unique_ptr<ScopedEnv>> env;

    void SetUp() override {
        root = repo.getPath();
        fs::create_directories(root / "home");
        env.push_back(std::make_unique<ScopedEnv>("HOME", (root / "home").string()));
        env.push_back(std::make_unique<ScopedEnv>("XDG_CONFIG_HOME", (root / "home").string()));
        env.push_back(std::make_unique<ScopedEnv>("GIT_CEILING_DIRECTORIES", root.parent_path().string()));
        env.push_back(std::make_unique<ScopedEnv>("GIT_AUTHOR_NAME", "Branch Tester"));
        env.push_back(std::make_unique<ScopedEnv>("GIT_AUTHOR_EMAIL", "branch@example.com"));
        env.push_back(std::make_unique<ScopedEnv>("GIT_COMMITTER_NAME", "Branch Tester"));
        env.push_back(std::make_unique<ScopedEnv>("GIT_COMMITTER_EMAIL", "branch@example.com"));
        testing::internal::CaptureStdout();
        InitCommand(root.string()).execute();
        testing::internal::GetCapturedStdout();
        cwd = std::make_unique<ScopedCwd>(root);
    }

    void TearDown() override {
        cwd.reset();
    }

    struct Result {
        int code;
        std::string out;
        std::string err;
    };

    static Result branch(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "branch");
        BranchCommand command;
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        int code = runCommand(command, arguments);
        std::string err = testing::internal::GetCapturedStderr();
        std::string out = testing::internal::GetCapturedStdout();
        return {code, out, err};
    }

    void commitFile(const std::string& path, const std::string& content, const std::string& message) {
        repo.writeFile(path, content);
        AddCommand add;
        ASSERT_EQ(runCommand(add, {"add", path}), 0);
        CommitCommand commit;
        testing::internal::CaptureStdout();
        int code = runCommand(commit, {"commit", "-m", message});
        testing::internal::GetCapturedStdout();
        ASSERT_EQ(code, 0);
    }

    Refs refs() const {
        return Refs(root / ".git");
    }

    std::string shortOid(const std::string& oid) const {
        return oid.substr(0, 7);
    }

    std::string notFullyMerged(const std::string& name) const {
        return "error: the branch '" + name + "' is not fully merged\n"
               "hint: If you are sure you want to delete it, run 'git branch -D " + name + "'\n"
               "hint: Disable this message with \"git config set advice.forceDeleteBranch false\"\n";
    }
};

TEST_F(BranchCommandTest, UnbornRepositoryListsNothingAndCannotCreate) {
    EXPECT_EQ(branch({}).out, "");
    Result result = branch({"foo"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: not a valid object name: 'master'\n");
    EXPECT_EQ(branch({"--show-current"}).out, "master\n");
}

TEST_F(BranchCommandTest, ListsSortedNestedAndDottedNames) {
    commitFile("a.txt", "a", "init");
    for (const char* name : {"zeta", "alpha", "feature/x/y", "v1.0", "feature/a"}) {
        ASSERT_EQ(branch({name}).code, 0) << name;
    }
    EXPECT_EQ(branch({}).out, "  alpha\n  feature/a\n  feature/x/y\n* master\n  v1.0\n  zeta\n");
    EXPECT_EQ(branch({"--list", "feature/*"}).out, "  feature/a\n  feature/x/y\n");
}

TEST_F(BranchCommandTest, VerboseShowsAlignedShaAndSubject) {
    commitFile("a.txt", "a", "init");
    std::string first = refs().getHeadCommit();
    branch({"feature/long-name"});
    commitFile("b.txt", "b", "second commit\n\nbody");
    std::string second = refs().getHeadCommit();
    EXPECT_EQ(branch({"-v"}).out, "  feature/long-name " + shortOid(first) + " init\n"
                                  "* master            " + shortOid(second) + " second commit\n");
}

TEST_F(BranchCommandTest, DetachedHeadIsShownFirst) {
    commitFile("a.txt", "a", "init");
    std::string first = refs().getHeadCommit();
    commitFile("b.txt", "b", "second");
    refs().detachHead(first);
    EXPECT_EQ(branch({}).out, "* (HEAD detached at " + shortOid(first) + ")\n  master\n");
    std::string verbose = branch({"-v"}).out;
    EXPECT_EQ(verbose.substr(0, verbose.find('\n')),
              "* (HEAD detached at " + shortOid(first) + ") " + shortOid(first) + " init");
    EXPECT_EQ(branch({"--show-current"}).out, "");
}

TEST_F(BranchCommandTest, CreateFromStartPointUsesRevisionSyntax) {
    commitFile("a.txt", "a", "init");
    std::string first = refs().getHeadCommit();
    commitFile("b.txt", "b", "second");
    ASSERT_EQ(branch({"old", "HEAD~1"}).code, 0);
    EXPECT_EQ(refs().getBranchCommit("old"), first);
    ASSERT_EQ(branch({"short", shortOid(first)}).code, 0);
    EXPECT_EQ(refs().getBranchCommit("short"), first);

    Result bad = branch({"q", "nope"});
    EXPECT_EQ(bad.code, 128);
    EXPECT_EQ(bad.err, "fatal: not a valid object name: 'nope'\n");
    EXPECT_FALSE(refs().branchExists("q"));
}

TEST_F(BranchCommandTest, RejectsExistingAndInvalidNames) {
    commitFile("a.txt", "a", "init");
    branch({"alpha"});
    Result exists = branch({"alpha"});
    EXPECT_EQ(exists.code, 128);
    EXPECT_EQ(exists.err, "fatal: a branch named 'alpha' already exists\n");

    for (const char* name : {"bad..name", "HEAD", "a b", "trailing/", "x.lock"}) {
        Result invalid = branch({name});
        EXPECT_EQ(invalid.code, 128) << name;
        EXPECT_EQ(invalid.err, std::string("fatal: '") + name + "' is not a valid branch name\n"
                               "hint: See `man git check-ref-format`\n"
                               "hint: Disable this message with \"git config set advice.refSyntax false\"\n");
    }
}

TEST_F(BranchCommandTest, ForceResetsBranchButNotCurrent) {
    commitFile("a.txt", "a", "init");
    std::string first = refs().getHeadCommit();
    commitFile("b.txt", "b", "second");
    branch({"other"});
    ASSERT_EQ(branch({"-f", "other", "HEAD~1"}).code, 0);
    EXPECT_EQ(refs().getBranchCommit("other"), first);

    Result current = branch({"-f", "master", "HEAD~1"});
    EXPECT_EQ(current.code, 128);
    EXPECT_EQ(current.err, "fatal: cannot force update the branch 'master' used by worktree at '" + root.string() + "'\n");
}

TEST_F(BranchCommandTest, DeleteRefusesUnmergedBranch) {
    commitFile("a.txt", "a", "init");
    branch({"topic"});
    refs().setHeadToBranch("topic");
    commitFile("t.txt", "t", "topic work");
    std::string topic = refs().getHeadCommit();
    refs().setHeadToBranch("master");

    Result refused = branch({"-d", "topic"});
    EXPECT_EQ(refused.code, 1);
    EXPECT_EQ(refused.err, notFullyMerged("topic"));
    EXPECT_TRUE(refs().branchExists("topic"));

    Result forced = branch({"-D", "topic"});
    EXPECT_EQ(forced.code, 0);
    EXPECT_EQ(forced.out, "Deleted branch topic (was " + shortOid(topic) + ").\n");
    EXPECT_FALSE(refs().branchExists("topic"));
}

TEST_F(BranchCommandTest, DeleteMergedBranchAndForceFlagCombination) {
    commitFile("a.txt", "a", "init");
    std::string first = refs().getHeadCommit();
    branch({"merged"});
    commitFile("b.txt", "b", "second");
    Result deleted = branch({"-d", "merged"});
    EXPECT_EQ(deleted.code, 0);
    EXPECT_EQ(deleted.out, "Deleted branch merged (was " + shortOid(first) + ").\n");

    branch({"ahead"});
    refs().setHeadToBranch("ahead");
    commitFile("c.txt", "c", "ahead");
    refs().setHeadToBranch("master");
    EXPECT_EQ(branch({"-d", "-f", "ahead"}).code, 0);
    EXPECT_FALSE(refs().branchExists("ahead"));
}

TEST_F(BranchCommandTest, DeleteErrors) {
    commitFile("a.txt", "a", "init");
    Result missing = branch({"-d", "nope"});
    EXPECT_EQ(missing.code, 1);
    EXPECT_EQ(missing.err, "error: branch 'nope' not found\n");

    Result current = branch({"-d", "master"});
    EXPECT_EQ(current.code, 1);
    EXPECT_EQ(current.err, "error: cannot delete branch 'master' used by worktree at '" + root.string() + "'\n");

    Result none = branch({"-d"});
    EXPECT_EQ(none.code, 128);
    EXPECT_EQ(none.err, "fatal: branch name required\n");
}

TEST_F(BranchCommandTest, DeleteRemovesBranchConfig) {
    commitFile("a.txt", "a", "init");
    branch({"cfg"});
    Config::forRepository(root / ".git").set("branch.cfg.description", "x");
    ASSERT_EQ(branch({"-d", "cfg"}).code, 0);
    EXPECT_FALSE(Config::forRepository(root / ".git").get("branch.cfg.description").has_value());
}

TEST_F(BranchCommandTest, RenameCurrentBranchMovesHead) {
    commitFile("a.txt", "a", "init");
    std::string head = refs().getHeadCommit();
    Result result = branch({"-m", "main"});
    EXPECT_EQ(result.code, 0);
    EXPECT_EQ(refs().getCurrentBranch(), "main");
    EXPECT_FALSE(refs().branchExists("master"));
    EXPECT_EQ(refs().getBranchCommit("main"), head);
    EXPECT_EQ(branch({}).out, "* main\n");
}

TEST_F(BranchCommandTest, RenameIntoNestedNameOfItself) {
    commitFile("a.txt", "a", "init");
    branch({"a"});
    ASSERT_EQ(branch({"-m", "a", "a/b"}).code, 0);
    EXPECT_EQ(branch({}).out, "  a/b\n* master\n");
}

TEST_F(BranchCommandTest, RenameErrors) {
    commitFile("a.txt", "a", "init");
    branch({"zeta"});
    branch({"v1.0"});

    Result exists = branch({"-m", "zeta", "v1.0"});
    EXPECT_EQ(exists.code, 128);
    EXPECT_EQ(exists.err, "fatal: a branch named 'v1.0' already exists\n");

    Result missing = branch({"-m", "nope", "other"});
    EXPECT_EQ(missing.code, 128);
    EXPECT_EQ(missing.err, "fatal: no branch named 'nope'\n");

    Result invalid = branch({"-m", "zeta", "x..y"});
    EXPECT_EQ(invalid.code, 128);
    EXPECT_EQ(invalid.err.rfind("fatal: 'x..y' is not a valid branch name\n", 0), 0u);

    Result tooMany = branch({"-m", "a", "b", "c"});
    EXPECT_EQ(tooMany.code, 128);
    EXPECT_EQ(tooMany.err, "fatal: too many arguments for a rename operation\n");

    ASSERT_EQ(branch({"-M", "zeta", "v1.0"}).code, 0);
    EXPECT_EQ(branch({}).out, "* master\n  v1.0\n");
}

TEST_F(BranchCommandTest, RenameWhileDetachedIsFatal) {
    commitFile("a.txt", "a", "init");
    refs().detachHead(refs().getHeadCommit());
    Result result = branch({"-m", "foo"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: cannot rename the current branch while not on any\n");
}

TEST_F(BranchCommandTest, RenameUnbornCurrentBranch) {
    ASSERT_EQ(branch({"-m", "trunk"}).code, 0);
    EXPECT_EQ(refs().getCurrentBranch(), "trunk");
}

TEST_F(BranchCommandTest, CopyKeepsHeadOnOriginal) {
    commitFile("a.txt", "a", "init");
    ASSERT_EQ(branch({"-c", "copy"}).code, 0);
    EXPECT_EQ(refs().getCurrentBranch(), "master");
    EXPECT_EQ(refs().getBranchCommit("copy"), refs().getBranchCommit("master"));
}

TEST_F(BranchCommandTest, TooManyArgumentsPrintsUsage) {
    commitFile("a.txt", "a", "init");
    Result result = branch({"a", "b", "c"});
    EXPECT_EQ(result.code, 129);
    EXPECT_EQ(result.err.rfind("usage: git branch", 0), 0u);
    EXPECT_NE(result.err.find("    -d, --delete          delete fully merged branch\n"), std::string::npos);
}

TEST_F(BranchCommandTest, RemoteTrackingStartPointSetsUpstream) {
    commitFile("a.txt", "a", "init");
    Config::forRepository(root / ".git").set("remote.origin.url", "https://example.com/r.git");
    refs().updateRef("refs/remotes/origin/main", refs().getHeadCommit());
    Result result = branch({"work", "origin/main"});
    EXPECT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "branch 'work' set up to track 'origin/main'.\n");
    Config config = Config::forRepository(root / ".git");
    EXPECT_EQ(config.get("branch.work.remote").value_or(""), "origin");
    EXPECT_EQ(config.get("branch.work.merge").value_or(""), "refs/heads/main");
    EXPECT_EQ(branch({"-r"}).out, "  origin/main\n");
    EXPECT_EQ(branch({"-a"}).out, "* master\n  work\n  remotes/origin/main\n");
}

TEST_F(BranchCommandTest, MatchesRealGitListing) {
    if (!TestRepo::gitAvailable()) {
        GTEST_SKIP() << "git not installed";
    }
    commitFile("a.txt", "a", "init");
    for (const char* name : {"zeta", "feature/x", "v1.0"}) {
        branch({name});
    }
    EXPECT_EQ(branch({}).out, repo.runGit("branch"));
    EXPECT_EQ(branch({"-v"}).out, repo.runGit("branch -v"));
    int exitCode = -1;
    repo.runGit("fsck --full", &exitCode);
    EXPECT_EQ(exitCode, 0);
}
