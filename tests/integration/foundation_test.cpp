#include <gtest/gtest.h>
#include "test_repo.h"
#include "commands/add_command.h"
#include "commands/branch_command.h"
#include "commands/checkout_command.h"
#include "commands/commit_command.h"
#include "commands/init_command.h"
#include "commands/log_command.h"
#include "core/index.h"
#include "core/refs.h"
#include <fstream>
#include <random>

namespace fs = std::filesystem;

class FoundationTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path root;
    std::unique_ptr<ScopedCwd> cwd;
    std::unique_ptr<ScopedEnv> home;
    std::unique_ptr<ScopedEnv> ceiling;
    std::unique_ptr<ScopedEnv> committerName;
    std::unique_ptr<ScopedEnv> committerEmail;

    void SetUp() override {
        root = repo.getPath();
        fs::create_directories(root / "home");
        home = std::make_unique<ScopedEnv>("HOME", (root / "home").string());
        ceiling = std::make_unique<ScopedEnv>("GIT_CEILING_DIRECTORIES", root.parent_path().string());
        committerName = std::make_unique<ScopedEnv>("GIT_COMMITTER_NAME", "Test User");
        committerEmail = std::make_unique<ScopedEnv>("GIT_COMMITTER_EMAIL", "test@example.com");
        testing::internal::CaptureStdout();
        InitCommand(root.string()).execute();
        testing::internal::GetCapturedStdout();
        cwd = std::make_unique<ScopedCwd>(root);
    }

    void TearDown() override {
        cwd.reset();
    }

    static int add(std::vector<std::string> paths) {
        paths.insert(paths.begin(), "add");
        AddCommand command;
        return runCommand(command, paths);
    }

    static std::string commit(const std::string& message, int* exitCode = nullptr) {
        CommitCommand command;
        testing::internal::CaptureStdout();
        int result = runCommand(command, {"commit", "-m", message, "--author", "Test User <test@example.com>"});
        std::string output = testing::internal::GetCapturedStdout();
        if (exitCode) *exitCode = result;
        return output;
    }

    static int checkout(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "checkout");
        CheckoutCommand command;
        testing::internal::CaptureStdout();
        int result = runCommand(command, arguments);
        testing::internal::GetCapturedStdout();
        return result;
    }

    static int branch(std::vector<std::string> arguments, std::string* output = nullptr) {
        arguments.insert(arguments.begin(), "branch");
        BranchCommand command;
        testing::internal::CaptureStdout();
        int result = runCommand(command, arguments);
        std::string captured = testing::internal::GetCapturedStdout();
        if (output) *output = captured;
        return result;
    }

    Refs refs() const {
        return Refs(root / ".git");
    }

    void commitFile(const std::string& path, const std::string& content, const std::string& message) {
        repo.writeFile(path, content);
        ASSERT_EQ(add({path}), 0);
        int exitCode = 0;
        commit(message, &exitCode);
        ASSERT_EQ(exitCode, 0);
    }
};

TEST_F(FoundationTest, CommitOnNonMasterBranchAdvancesThatBranchOnly) {
    commitFile("a.txt", "a", "first");
    std::string masterBefore = refs().getBranchCommit("master");

    ASSERT_EQ(checkout({"-b", "topic"}), 0);
    repo.writeFile("b.txt", "b");
    add({"b.txt"});
    std::string output = commit("on topic");

    EXPECT_EQ(refs().getBranchCommit("master"), masterBefore);
    EXPECT_NE(refs().getBranchCommit("topic"), masterBefore);
    EXPECT_EQ(refs().getHeadCommit(), refs().getBranchCommit("topic"));
    EXPECT_EQ(output, "[topic " + refs().getBranchCommit("topic").substr(0, 7) + "] on topic\n"
                      " 1 file changed, 1 insertion(+)\n create mode 100644 b.txt\n");
}

TEST_F(FoundationTest, RootCommitOnUnbornNestedBranchReportsBranchName) {
    refs().setHeadToBranch("feature/v1.0");
    repo.writeFile("a.txt", "a");
    add({"a.txt"});
    std::string output = commit("initial");
    std::string oid = refs().getBranchCommit("feature/v1.0");
    ASSERT_EQ(oid.size(), 40u);
    EXPECT_EQ(output, "[feature/v1.0 (root-commit) " + oid.substr(0, 7) + "] initial\n"
                      " 1 file changed, 1 insertion(+)\n create mode 100644 a.txt\n");
    EXPECT_FALSE(refs().branchExists("master"));
}

TEST_F(FoundationTest, CommitWhileDetachedMovesHeadAndReportsDetached) {
    commitFile("a.txt", "a", "first");
    std::string first = refs().getHeadCommit();
    ASSERT_EQ(checkout({first}), 0);
    ASSERT_TRUE(refs().isDetachedHead());

    repo.writeFile("b.txt", "b");
    add({"b.txt"});
    std::string output = commit("detached work");

    std::string head = refs().getHeadCommit();
    EXPECT_NE(head, first);
    EXPECT_EQ(refs().getBranchCommit("master"), first);
    EXPECT_EQ(output, "[detached HEAD " + head.substr(0, 7) + "] detached work\n"
                      " 1 file changed, 1 insertion(+)\n create mode 100644 b.txt\n");
}

TEST_F(FoundationTest, CheckoutAcceptsRevisionSyntax) {
    commitFile("a.txt", "1", "first");
    commitFile("a.txt", "2", "second");
    ASSERT_EQ(checkout({"HEAD~1"}), 0);
    EXPECT_EQ(repo.readFile("a.txt"), "1");
    EXPECT_TRUE(refs().isDetachedHead());
}

TEST_F(FoundationTest, AddAndCommitFromSubdirectoryUseCwdRelativePaths) {
    repo.writeFile("src/lib/util.c", "util");
    repo.writeFile("README", "readme");
    {
        ScopedCwd inSubdirectory(root / "src");
        ASSERT_EQ(add({"lib/util.c", "../README"}), 0);
        int exitCode = 0;
        commit("from subdir", &exitCode);
        EXPECT_EQ(exitCode, 0);
    }
    Index index(root / ".git");
    EXPECT_TRUE(index.isStaged("src/lib/util.c"));
    EXPECT_TRUE(index.isStaged("README"));
    EXPECT_EQ(index.getEntries().size(), 2u);
    EXPECT_EQ(refs().getBranchCommit("master").size(), 40u);
}

TEST_F(FoundationTest, AddDotInSubdirectoryOnlyStagesThatSubtree) {
    repo.writeFile("src/a.c", "a");
    repo.writeFile("src/nested/b.c", "b");
    repo.writeFile("other.txt", "other");
    {
        ScopedCwd inSubdirectory(root / "src");
        ASSERT_EQ(add({"."}), 0);
    }
    Index index(root / ".git");
    EXPECT_TRUE(index.isStaged("src/a.c"));
    EXPECT_TRUE(index.isStaged("src/nested/b.c"));
    EXPECT_FALSE(index.isStaged("other.txt"));
}

TEST_F(FoundationTest, AddPathOutsideRepositoryFails) {
    testing::internal::CaptureStderr();
    int exitCode = add({"../escape.txt"});
    std::string errors = testing::internal::GetCapturedStderr();
    EXPECT_EQ(exitCode, 128);
    EXPECT_NE(errors.find("is outside repository at"), std::string::npos);
}

TEST_F(FoundationTest, CommandsFailOutsideRepository) {
    fs::path outside = root / "outside";
    fs::create_directories(outside);
    ScopedEnv stopAtOutside("GIT_CEILING_DIRECTORIES", root.string());
    ScopedCwd inOutside(outside);

    LogCommand log;
    testing::internal::CaptureStderr();
    int exitCode = runCommand(log, {"log"});
    std::string errors = testing::internal::GetCapturedStderr();
    EXPECT_EQ(exitCode, 128);
    EXPECT_EQ(errors, "fatal: not a git repository (or any of the parent directories): .git\n");
}

TEST_F(FoundationTest, BranchListingShowsNestedAndDottedNames) {
    commitFile("a.txt", "a", "first");
    ASSERT_EQ(branch({"feature/login.v2"}), 0);
    ASSERT_EQ(branch({"release-1.0"}), 0);
    std::string listing;
    branch({}, &listing);
    EXPECT_EQ(listing, "  feature/login.v2\n* master\n  release-1.0\n");
}

TEST_F(FoundationTest, BranchRejectsInvalidNames) {
    commitFile("a.txt", "a", "first");
    testing::internal::CaptureStderr();
    EXPECT_NE(branch({"bad..name"}), 0);
    std::string errors = testing::internal::GetCapturedStderr();
    EXPECT_NE(errors.find("'bad..name' is not a valid branch name"), std::string::npos);
}

TEST_F(FoundationTest, UserIdentityComesFromGlobalConfig) {
    std::ofstream(root / "home" / ".gitconfig") << "[user]\n\tname = Global Person\n\temail = global@example.com\n";
    repo.writeFile("a.txt", "a");
    add({"a.txt"});
    CommitCommand command;
    testing::internal::CaptureStdout();
    int exitCode = runCommand(command, {"commit", "-m", "identity"});
    testing::internal::GetCapturedStdout();
    ASSERT_EQ(exitCode, 0);

    LogCommand log;
    testing::internal::CaptureStdout();
    runCommand(log, {"log"});
    std::string output = testing::internal::GetCapturedStdout();
    EXPECT_NE(output.find("Author: Global Person <global@example.com>"), std::string::npos);
}

TEST_F(FoundationTest, RealGitValidatesGittyHistory) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not on PATH";

    std::mt19937 generator(7);
    std::string big(1536 * 1024, '\0');
    for (auto& c : big) c = static_cast<char>(generator() & 0xFF);

    commitFile("README.md", "hello\n", "first commit");
    commitFile("src/deep/nested/file.cpp", "int main() {}\n", "second commit");
    commitFile("assets/big.bin", big, "large binary");
    ASSERT_EQ(checkout({"-b", "feature/x.y"}), 0);
    commitFile("feature.txt", "feature\n", "feature commit");

    int fsckExit = -1;
    std::string fsck = repo.runGit("fsck --full --strict", &fsckExit);
    EXPECT_EQ(fsckExit, 0) << fsck;

    std::string log = repo.runGit("log --format=%s feature/x.y");
    EXPECT_EQ(log, "feature commit\nlarge binary\nsecond commit\nfirst commit\n");
    EXPECT_EQ(repo.runGit("log --format=%s master"), "large binary\nsecond commit\nfirst commit\n");
    EXPECT_EQ(repo.runGit("rev-parse --abbrev-ref HEAD"), "feature/x.y\n");
    EXPECT_EQ(repo.runGit("cat-file -s HEAD:assets/big.bin"), std::to_string(big.size()) + "\n");
    EXPECT_EQ(repo.runGit("status --porcelain"), "");
}

TEST_F(FoundationTest, GittyReadsPackedRefsWrittenByRealGit) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not on PATH";
    commitFile("a.txt", "a", "first");
    ASSERT_EQ(branch({"topic/one"}), 0);
    repo.runGit("pack-refs --all");
    ASSERT_FALSE(fs::exists(root / ".git" / "refs" / "heads" / "topic" / "one"));

    std::string listing;
    branch({}, &listing);
    EXPECT_EQ(listing, "* master\n  topic/one\n");

    commitFile("b.txt", "b", "second");
    EXPECT_EQ(repo.runGit("log --format=%s master"), "second\nfirst\n");
    EXPECT_EQ(repo.runGit("log --format=%s topic/one"), "first\n");
}
