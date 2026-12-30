#include <gtest/gtest.h>
#include "test_repo.h"
#include "commands/add_command.h"
#include "commands/commit_command.h"
#include "commands/init_command.h"
#include "core/config.h"
#include "core/database.h"
#include "core/index.h"
#include "core/object_parser.h"
#include "core/refs.h"
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

namespace fs = std::filesystem;

class CommitWorkflowTest : public ::testing::Test {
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
        for (const char* name : {"GIT_AUTHOR_NAME", "GIT_AUTHOR_EMAIL", "GIT_AUTHOR_DATE", "GIT_COMMITTER_NAME",
                                 "GIT_COMMITTER_EMAIL", "GIT_COMMITTER_DATE", "EMAIL", "GIT_EDITOR"}) {
            env.push_back(std::make_unique<ScopedEnv>(name, std::nullopt));
        }
        testing::internal::CaptureStdout();
        InitCommand(root.string()).execute();
        testing::internal::GetCapturedStdout();
        Config config = Config::forRepository(root / ".git");
        config.set("user.name", "Config User");
        config.set("user.email", "config@example.com");
        cwd = std::make_unique<ScopedCwd>(root);
    }

    void TearDown() override {
        cwd.reset();
    }

    void setEnv(const std::string& name, const std::string& value) {
        env.push_back(std::make_unique<ScopedEnv>(name, value));
    }

    static int add(std::vector<std::string> paths) {
        paths.insert(paths.begin(), "add");
        AddCommand command;
        return runCommand(command, paths);
    }

    struct Result {
        int code;
        std::string out;
        std::string err;
    };

    static Result commit(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "commit");
        CommitCommand command;
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        int code = runCommand(command, arguments);
        std::string err = testing::internal::GetCapturedStderr();
        std::string out = testing::internal::GetCapturedStdout();
        return {code, out, err};
    }

    Refs refs() const {
        return Refs(root / ".git");
    }

    CommitData readCommit(const std::string& oid) const {
        Database database(root / ".git" / "objects");
        return parseCommit(database.readTyped(oid, "commit").content);
    }

    CommitData headCommit() const {
        return readCommit(refs().getHeadCommit());
    }

    std::string shortHead() const {
        return refs().getHeadCommit().substr(0, 7);
    }

    void commitFile(const std::string& path, const std::string& content, const std::string& message) {
        repo.writeFile(path, content);
        ASSERT_EQ(add({path}), 0);
        ASSERT_EQ(commit({"-m", message}).code, 0);
    }

    fs::path writeEditor(const std::string& body) {
        fs::path script = root / "home" / "editor.sh";
        std::ofstream(script) << "#!/bin/sh\n" << body;
        fs::permissions(script, fs::perms::owner_all);
        return script;
    }
};

TEST_F(CommitWorkflowTest, EmptyRepositoryReportsNothingToCommit) {
    Result result = commit({"-m", "x"});
    EXPECT_EQ(result.code, 1);
    EXPECT_EQ(result.out, "On branch master\n\nInitial commit\n\n"
                          "nothing to commit (create/copy files and use \"git add\" to track)\n");
    EXPECT_EQ(refs().getHeadCommit(), "");
}

TEST_F(CommitWorkflowTest, UntrackedFilesOnlyAreReportedWithCollapsedDirectories) {
    repo.writeFile("a.txt", "a");
    repo.writeFile("sub/deep/s.txt", "s");
    Result result = commit({"-m", "x"});
    EXPECT_EQ(result.code, 1);
    EXPECT_EQ(result.out, "On branch master\n\nInitial commit\n\n"
                          "Untracked files:\n"
                          "  (use \"git add <file>...\" to include in what will be committed)\n"
                          "\ta.txt\n\tsub/\n\n"
                          "nothing added to commit but untracked files present (use \"git add\" to track)\n");
}

TEST_F(CommitWorkflowTest, CleanTreeRefusesWithGitWording) {
    commitFile("a.txt", "a", "first");
    std::string before = refs().getHeadCommit();
    Result result = commit({"-m", "again"});
    EXPECT_EQ(result.code, 1);
    EXPECT_EQ(result.out, "On branch master\nnothing to commit, working tree clean\n");
    EXPECT_EQ(refs().getHeadCommit(), before);
}

TEST_F(CommitWorkflowTest, UnstagedChangesRefuseWithNoChangesAdded) {
    commitFile("a.txt", "a", "first");
    repo.writeFile("a.txt", "changed");
    Result result = commit({"-m", "again"});
    EXPECT_EQ(result.code, 1);
    EXPECT_EQ(result.out, "On branch master\n"
                          "Changes not staged for commit:\n"
                          "  (use \"git add <file>...\" to update what will be committed)\n"
                          "  (use \"git restore <file>...\" to discard changes in working directory)\n"
                          "\tmodified:   a.txt\n\n"
                          "no changes added to commit (use \"git add\" and/or \"git commit -a\")\n");
}

TEST_F(CommitWorkflowTest, AllowEmptyCreatesCommitWithSameTree) {
    commitFile("a.txt", "a", "first");
    std::string first = refs().getHeadCommit();
    Result result = commit({"--allow-empty", "-m", "empty one"});
    ASSERT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "[master " + shortHead() + "] empty one\n");
    CommitData data = headCommit();
    EXPECT_EQ(data.parents, std::vector<std::string>{first});
    EXPECT_EQ(data.tree, readCommit(first).tree);
}

TEST_F(CommitWorkflowTest, AllowEmptyWorksOnUnbornBranch) {
    Result result = commit({"--allow-empty", "-m", "root"});
    ASSERT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "[master (root-commit) " + shortHead() + "] root\n");
    EXPECT_EQ(headCommit().tree, "4b825dc642cb6eb9a060e54bf8d69288fbee4904");
}

TEST_F(CommitWorkflowTest, AllFlagStagesModifiedAndDeletedTrackedFiles) {
    repo.writeFile("keep.txt", "1");
    repo.writeFile("gone.txt", "g");
    ASSERT_EQ(add({"keep.txt", "gone.txt"}), 0);
    ASSERT_EQ(commit({"-m", "first"}).code, 0);
    repo.writeFile("keep.txt", "2");
    fs::remove(root / "gone.txt");
    repo.writeFile("new.txt", "untracked");

    Result result = commit({"-a", "-m", "all"});
    ASSERT_EQ(result.code, 0) << result.err;
    Index index(root / ".git");
    EXPECT_TRUE(index.isStaged("keep.txt"));
    EXPECT_FALSE(index.isStaged("gone.txt"));
    EXPECT_FALSE(index.isStaged("new.txt"));
    EXPECT_EQ(commit({"-m", "again"}).code, 1);
}

TEST_F(CommitWorkflowTest, MultipleMessagesBecomeParagraphs) {
    commitFile("a.txt", "a", "first");
    repo.writeFile("b.txt", "b");
    add({"b.txt"});
    Result result = commit({"-m", "subject", "-m", "body one", "-m", "body two"});
    ASSERT_EQ(result.code, 0);
    EXPECT_EQ(headCommit().message, "subject\n\nbody one\n\nbody two\n");
    EXPECT_EQ(result.out, "[master " + shortHead() + "] subject\n"
                          " 1 file changed, 1 insertion(+)\n create mode 100644 b.txt\n");
}

TEST_F(CommitWorkflowTest, MessageWhitespaceIsCleanedButCommentsKeptForMessageOption) {
    Result result = commit({"--allow-empty", "-m", "\n\n  indented  \n# not a comment\n\n\n\nlast   \n\n"});
    ASSERT_EQ(result.code, 0);
    EXPECT_EQ(headCommit().message, "  indented\n# not a comment\n\nlast\n");
    EXPECT_EQ(result.out, "[master (root-commit) " + shortHead() + "]   indented # not a comment\n");
}

TEST_F(CommitWorkflowTest, EmptyMessageAborts) {
    Result result = commit({"--allow-empty", "-m", "", "-m", "   "});
    EXPECT_EQ(result.code, 1);
    EXPECT_EQ(result.err, "Aborting commit due to empty commit message.\n");
    EXPECT_EQ(refs().getHeadCommit(), "");
}

TEST_F(CommitWorkflowTest, MessageFromFile) {
    std::ofstream(root / "home" / "msg.txt") << "\n\nfrom file\n# kept\n\n\n";
    Result result = commit({"--allow-empty", "-F", (root / "home" / "msg.txt").string()});
    ASSERT_EQ(result.code, 0);
    EXPECT_EQ(headCommit().message, "from file\n# kept\n");
}

TEST_F(CommitWorkflowTest, MessageFileRelativeToWorkingDirectory) {
    fs::create_directories(root / "sub");
    std::ofstream(root / "sub" / "m.txt") << "relative\n";
    ScopedCwd inSub(root / "sub");
    ASSERT_EQ(commit({"--allow-empty", "-F", "m.txt"}).code, 0);
    EXPECT_EQ(headCommit().message, "relative\n");
}

TEST_F(CommitWorkflowTest, MessageAndFileTogetherIsFatal) {
    Result result = commit({"--allow-empty", "-m", "a", "-F", "x"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: options '-m' and '-F' cannot be used together\n");
}

TEST_F(CommitWorkflowTest, MissingMessageFileIsFatal) {
    Result result = commit({"--allow-empty", "-F", "nope.txt"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: could not read log file 'nope.txt': No such file or directory\n");
}

TEST_F(CommitWorkflowTest, AuthorOverrideTrimsNameAndEmail) {
    Result result = commit({"--allow-empty", "--author", "  Some One   <  one@x.com >", "-m", "authored"});
    ASSERT_EQ(result.code, 0) << result.err;
    Signature author = parseSignature(headCommit().author);
    Signature committer = parseSignature(headCommit().committer);
    EXPECT_EQ(author.name, "Some One");
    EXPECT_EQ(author.email, "one@x.com");
    EXPECT_EQ(committer.name, "Config User");
    EXPECT_EQ(committer.email, "config@example.com");
    EXPECT_EQ(result.out, "[master (root-commit) " + shortHead() + "] authored\n Author: Some One <one@x.com>\n");
}

TEST_F(CommitWorkflowTest, AuthorOverrideWithoutEmailFindsExistingAuthor) {
    ASSERT_EQ(commit({"--allow-empty", "--author", "Bob Q <bob@q>", "-m", "bob"}).code, 0);
    ASSERT_EQ(commit({"--allow-empty", "--author", "bob", "-m", "nick"}).code, 0);
    Signature author = parseSignature(headCommit().author);
    EXPECT_EQ(author.name, "Bob Q");
    EXPECT_EQ(author.email, "bob@q");

    Result missing = commit({"--allow-empty", "--author", "nobody", "-m", "x"});
    EXPECT_EQ(missing.code, 128);
    EXPECT_EQ(missing.err, "fatal: --author 'nobody' is not 'Name <email>' and matches no existing author\n");
}

TEST_F(CommitWorkflowTest, AuthorOverrideWithEmptyNameIsFatal) {
    Result result = commit({"--allow-empty", "--author", " <e@x>", "-m", "x"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: empty ident name (for <e@x>) not allowed\n");
}

TEST_F(CommitWorkflowTest, EnvironmentOverridesIdentityAndDates) {
    setEnv("GIT_AUTHOR_NAME", "Env Author");
    setEnv("GIT_AUTHOR_EMAIL", "author@env");
    setEnv("GIT_AUTHOR_DATE", "1234567890 +0530");
    setEnv("GIT_COMMITTER_NAME", "Env Committer");
    setEnv("GIT_COMMITTER_EMAIL", "committer@env");
    setEnv("GIT_COMMITTER_DATE", "2005-04-07T22:13:13+02:00");
    ASSERT_EQ(commit({"--allow-empty", "-m", "env"}).code, 0);
    CommitData data = headCommit();
    EXPECT_EQ(data.author, "Env Author <author@env> 1234567890 +0530");
    EXPECT_EQ(data.committer, "Env Committer <committer@env> 1112904793 +0200");
}

TEST_F(CommitWorkflowTest, InvalidEnvironmentDateIsFatal) {
    setEnv("GIT_AUTHOR_DATE", "garbage");
    Result result = commit({"--allow-empty", "-m", "x"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: invalid date format: garbage\n");
}

TEST_F(CommitWorkflowTest, DateOptionOverridesAuthorDateAndIsShown) {
    Result result = commit({"--allow-empty", "--date", "2001-02-03 04:05:06 +0100", "-m", "dated"});
    ASSERT_EQ(result.code, 0);
    EXPECT_EQ(parseSignature(headCommit().author).timestamp, 981169506);
    EXPECT_EQ(result.out, "[master (root-commit) " + shortHead() + "] dated\n Date: Sat Feb 3 04:05:06 2001 +0100\n");
}

TEST_F(CommitWorkflowTest, AuthorConfigSectionTakesPrecedenceOverUser) {
    Config config = Config::forRepository(root / ".git");
    config.set("author.name", "Section Author");
    ASSERT_EQ(commit({"--allow-empty", "-m", "x"}).code, 0);
    EXPECT_EQ(parseSignature(headCommit().author).name, "Section Author");
    EXPECT_EQ(parseSignature(headCommit().committer).name, "Config User");
}

TEST_F(CommitWorkflowTest, AmendReusesParentsAuthorAndMessage) {
    commitFile("a.txt", "a", "first");
    std::string first = refs().getHeadCommit();
    setEnv("GIT_AUTHOR_DATE", "1111111111 +0000");
    repo.writeFile("b.txt", "b");
    add({"b.txt"});
    ASSERT_EQ(commit({"--author", "Orig <orig@x>", "-m", "second"}).code, 0);
    std::string originalAuthor = headCommit().author;

    repo.writeFile("c.txt", "c");
    add({"c.txt"});
    setEnv("GIT_EDITOR", ":");
    setEnv("GIT_AUTHOR_DATE", "1222222222 +0000");
    Result result = commit({"--amend"});
    ASSERT_EQ(result.code, 0) << result.err;
    CommitData amended = headCommit();
    EXPECT_EQ(amended.parents, std::vector<std::string>{first});
    EXPECT_EQ(amended.message, "second\n");
    EXPECT_EQ(amended.author, originalAuthor);
    EXPECT_EQ(result.out, "[master " + shortHead() + "] second\n Author: Orig <orig@x>\n"
                          " Date: Fri Mar 18 01:58:31 2005 +0000\n"
                          " 2 files changed, 2 insertions(+)\n create mode 100644 b.txt\n create mode 100644 c.txt\n");
}

TEST_F(CommitWorkflowTest, AmendWithMessageAndResetAuthor) {
    ASSERT_EQ(commit({"--allow-empty", "--author", "Orig <orig@x>", "-m", "root"}).code, 0);
    Result result = commit({"--amend", "--allow-empty", "--reset-author", "-m", "reworded"});
    ASSERT_EQ(result.code, 0);
    EXPECT_TRUE(headCommit().parents.empty());
    EXPECT_EQ(headCommit().message, "reworded\n");
    EXPECT_EQ(parseSignature(headCommit().author).name, "Config User");
    EXPECT_EQ(result.out.rfind("[master (root-commit) " + shortHead() + "] reworded\n Date: ", 0), 0u);
}

TEST_F(CommitWorkflowTest, AmendRefusesToMakeCommitEmpty) {
    commitFile("a.txt", "a", "first");
    ASSERT_EQ(commit({"--allow-empty", "-m", "empty"}).code, 0);
    Result result = commit({"--amend", "-m", "again"});
    EXPECT_EQ(result.code, 1);
    EXPECT_EQ(result.err, "You asked to amend the most recent commit, but doing so would make\n"
                          "it empty. You can repeat your command with --allow-empty, or you can\n"
                          "remove the commit entirely with \"git reset HEAD^\".\n");
    EXPECT_EQ(result.out, "On branch master\nNo changes\n");
}

TEST_F(CommitWorkflowTest, AmendWithoutHeadIsFatal) {
    Result result = commit({"--amend", "-m", "x"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: You have nothing to amend.\n");
}

TEST_F(CommitWorkflowTest, EditorTemplateHasGitLayoutAndCommentsAreStripped) {
    repo.writeFile("a.txt", "a");
    add({"a.txt"});
    fs::path copy = root / "home" / "template.txt";
    setEnv("GIT_EDITOR", writeEditor("cp \"$1\" '" + copy.string() + "'\nprintf 'edited\\n# comment\\n\\nbody\\n' > \"$1\"\n").string());
    Result result = commit({"--author", "Other <o@o>"});
    ASSERT_EQ(result.code, 0) << result.err;
    EXPECT_EQ(headCommit().message, "edited\n\nbody\n");
    std::ifstream file(copy);
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    EXPECT_EQ(content, "\n"
                       "# Please enter the commit message for your changes. Lines starting\n"
                       "# with '#' will be ignored, and an empty message aborts the commit.\n"
                       "#\n"
                       "# Author:    Other <o@o>\n"
                       "#\n"
                       "# On branch master\n"
                       "#\n"
                       "# Initial commit\n"
                       "#\n"
                       "# Changes to be committed:\n"
                       "#\tnew file:   a.txt\n"
                       "#\n"
                       "# Untracked files:\n"
                       "#\thome/\n"
                       "#\n");
}

TEST_F(CommitWorkflowTest, EditorRespectsCoreCommentChar) {
    Config::forRepository(root / ".git").set("core.commentChar", ";");
    setEnv("GIT_EDITOR", writeEditor("printf '; dropped\\n# kept\\n' > \"$1\"\n").string());
    ASSERT_EQ(commit({"--allow-empty"}).code, 0);
    EXPECT_EQ(headCommit().message, "# kept\n");
}

TEST_F(CommitWorkflowTest, EditorWithOnlyCommentsAborts) {
    setEnv("GIT_EDITOR", writeEditor("printf '# only\\n' > \"$1\"\n").string());
    Result result = commit({"--allow-empty"});
    EXPECT_EQ(result.code, 1);
    EXPECT_EQ(result.err, "Aborting commit due to empty commit message.\n");
}

TEST_F(CommitWorkflowTest, FailingEditorReportsError) {
    setEnv("GIT_EDITOR", "false");
    Result result = commit({"--allow-empty"});
    EXPECT_EQ(result.code, 1);
    EXPECT_EQ(result.err, "error: There was a problem with the editor 'false'.\n"
                          "Please supply the message using either -m or -F option.\n");
}

TEST_F(CommitWorkflowTest, OutputNamesNestedBranch) {
    refs().setHeadToBranch("feature/v1.0");
    Result result = commit({"--allow-empty", "-m", "start"});
    ASSERT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "[feature/v1.0 (root-commit) " + shortHead() + "] start\n");
}

TEST_F(CommitWorkflowTest, DetachedCommitMovesHeadOnly) {
    commitFile("a.txt", "a", "first");
    std::string first = refs().getHeadCommit();
    refs().detachHead(first);
    Result result = commit({"--allow-empty", "-m", "det"});
    ASSERT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "[detached HEAD " + shortHead() + "] det\n");
    EXPECT_TRUE(refs().isDetachedHead());
    EXPECT_EQ(refs().getBranchCommit("master"), first);
    EXPECT_EQ(headCommit().parents, std::vector<std::string>{first});
}

TEST_F(CommitWorkflowTest, QuietSuppressesSummary) {
    Result result = commit({"--allow-empty", "-q", "-m", "x"});
    EXPECT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "");
}

TEST_F(CommitWorkflowTest, ImplicitCommitterIdentityPrintsAdvice) {
    Config config = Config::forRepository(root / ".git");
    config.unset("user.name");
    config.unset("user.email");
    setEnv("GIT_AUTHOR_NAME", "A");
    setEnv("GIT_AUTHOR_EMAIL", "a@a");
    setEnv("EMAIL", "implicit@example.com");
    Result result = commit({"--allow-empty", "-m", "x"});
    ASSERT_EQ(result.code, 0) << result.err;
    Signature committer = parseSignature(headCommit().committer);
    EXPECT_EQ(committer.email, "implicit@example.com");
    EXPECT_NE(result.out.find(" Committer: " + committer.name + " <implicit@example.com>\n"
                              "Your name and email address were configured automatically based\n"),
              std::string::npos);
    EXPECT_NE(result.out.find("    git commit --amend --reset-author\n"), std::string::npos);
}

TEST_F(CommitWorkflowTest, GitAcceptsCommitsAndReadsIdentity) {
    if (!TestRepo::gitAvailable()) {
        GTEST_SKIP() << "git not installed";
    }
    setEnv("GIT_AUTHOR_DATE", "1700000000 +0200");
    setEnv("GIT_COMMITTER_DATE", "1700000100 -0500");
    repo.writeFile("dir/a.txt", "a\n");
    add({"dir/a.txt"});
    ASSERT_EQ(commit({"--author", "Writer Person <writer@x.com>", "-m", "first", "-m", "body"}).code, 0);
    repo.writeFile("dir/a.txt", "b\n");
    ASSERT_EQ(commit({"-a", "-m", "second"}).code, 0);
    ASSERT_EQ(commit({"--amend", "-m", "second amended"}).code, 0);

    int exitCode = -1;
    std::string fsck = repo.runGit("fsck --full --strict", &exitCode);
    EXPECT_EQ(exitCode, 0) << fsck;
    EXPECT_EQ(repo.runGit("log --format='%an %ae %ad|%cn %ce %cd' --date=raw"),
              "Config User config@example.com 1700000000 +0200|Config User config@example.com 1700000100 -0500\n"
              "Writer Person writer@x.com 1700000000 +0200|Config User config@example.com 1700000100 -0500\n");
    EXPECT_EQ(repo.runGit("log -1 --format=%B HEAD~1"), "first\n\nbody\n\n");
    EXPECT_EQ(repo.runGit("status --porcelain"), "");
}

TEST_F(CommitWorkflowTest, CommitIdsMatchRealGit) {
    if (!TestRepo::gitAvailable()) {
        GTEST_SKIP() << "git not installed";
    }
    setEnv("GIT_AUTHOR_DATE", "1700000000 +0200");
    setEnv("GIT_COMMITTER_DATE", "1700000100 -0500");
    repo.writeFile("a.txt", "a\n");
    add({"a.txt"});
    ASSERT_EQ(commit({"-m", "subject", "-m", "body"}).code, 0);
    std::string ours = refs().getHeadCommit();
    std::string theirs = repo.runGit("commit-tree " + headCommit().tree + " -m subject -m body");
    theirs.erase(theirs.find_last_not_of("\n") + 1);
    EXPECT_EQ(ours, theirs);
}

TEST_F(CommitWorkflowTest, SummaryDiffstatMatchesRealGit) {
    if (!TestRepo::gitAvailable()) {
        GTEST_SKIP() << "git not installed";
    }
    setEnv("GIT_AUTHOR_DATE", "1700000000 +0000");
    setEnv("GIT_COMMITTER_DATE", "1700000000 +0000");

    auto compare = [&](const std::string& message, bool rootCommit) {
        Result ours = commit({"-m", message});
        ASSERT_EQ(ours.code, 0) << ours.err;
        repo.runGit(rootCommit ? "update-ref -d HEAD" : "reset -q --soft HEAD~1");
        int exitCode = -1;
        std::string theirs = repo.runGit("commit -m " + message, &exitCode);
        ASSERT_EQ(exitCode, 0) << theirs;
        EXPECT_EQ(ours.out, theirs) << "for commit " << message;
    };

    repo.writeFile("a.txt", "one\ntwo\nthree\n");
    repo.writeFile("dir/b.txt", "b\n");
    repo.runGit("add -A");
    compare("root", true);

    repo.writeFile("a.txt", "one\nTWO\nthree\nfour\n");
    repo.writeFile("c.txt", "c\n");
    fs::permissions(root / "dir" / "b.txt", fs::perms::owner_exec, fs::perm_options::add);
    repo.runGit("add -A");
    compare("modify", false);

    repo.runGit("mv c.txt moved.txt");
    repo.runGit("rm -q dir/b.txt");
    compare("rename", false);

    repo.writeFile("bin.dat", std::string("\0\1\2", 3));
    repo.writeFile("nonl.txt", "x");
    repo.runGit("add -A");
    compare("binary", false);

    repo.runGit("rm -q a.txt bin.dat nonl.txt moved.txt");
    compare("everything-gone", false);
}
