#include <gtest/gtest.h>
#include "test_repo.h"
#include "commands/add_command.h"
#include "commands/checkout_command.h"
#include "commands/commit_command.h"
#include "commands/init_command.h"
#include "commands/status_command.h"
#include "core/database.h"
#include "core/index.h"
#include "core/object_util.h"
#include "core/refs.h"
#include "core/worktree_update.h"
#include <algorithm>
#include <fstream>
#include <map>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {
  struct FileSpec {
    int mode;
    std::string content;
  };

  using FileSet = std::map<std::string, FileSpec>;

  const std::string kDetachedAdvice =
    "You are in 'detached HEAD' state. You can look around, make experimental\n"
    "changes and commit them, and you can discard any commits you make in this\n"
    "state without impacting any branches by switching back to a branch.\n\n"
    "If you want to create a new branch to retain commits you create, you may\n"
    "do so (now or later) by using -c with the switch command. Example:\n\n"
    "  git switch -c <new-branch-name>\n\n"
    "Or undo this operation with:\n\n"
    "  git switch -\n\n"
    "Turn off this advice by setting config variable advice.detachedHead to false\n\n";
}

class CheckoutTest : public ::testing::Test {
protected:
    TestRepo repo;
    TestRepo homeDir;
    fs::path root;
    std::unique_ptr<ScopedCwd> cwd;
    std::unique_ptr<ScopedEnv> home;
    std::unique_ptr<ScopedEnv> ceiling;
    std::unique_ptr<ScopedEnv> globalConfig;
    std::string out;
    std::string err;

    void SetUp() override {
        root = repo.getPath();
        fs::path homePath = homeDir.getPath();
        home = std::make_unique<ScopedEnv>("HOME", homePath.string());
        globalConfig = std::make_unique<ScopedEnv>("GIT_CONFIG_GLOBAL", (homePath / ".gitconfig").string());
        ceiling = std::make_unique<ScopedEnv>("GIT_CEILING_DIRECTORIES", root.parent_path().string());
        std::ofstream(homePath / ".gitconfig") << "[user]\n\tname = Test User\n\temail = test@example.com\n";
        testing::internal::CaptureStdout();
        InitCommand(root.string()).execute();
        testing::internal::GetCapturedStdout();
        cwd = std::make_unique<ScopedCwd>(root);
    }

    void TearDown() override {
        cwd.reset();
    }

    int checkout(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "checkout");
        CheckoutCommand command;
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        int result = runCommand(command, arguments);
        out = testing::internal::GetCapturedStdout();
        err = testing::internal::GetCapturedStderr();
        return result;
    }

    std::string status() {
        StatusCommand command;
        testing::internal::CaptureStdout();
        runCommand(command, {"status"});
        return testing::internal::GetCapturedStdout();
    }

    int add(std::vector<std::string> paths) {
        paths.insert(paths.begin(), "add");
        AddCommand command;
        testing::internal::CaptureStdout();
        int result = runCommand(command, paths);
        testing::internal::GetCapturedStdout();
        return result;
    }

    Refs refs() const { return Refs(root / ".git"); }

    std::string writeTree(Database& database, const FileSet& files, const std::string& prefix) {
        std::map<std::string, std::pair<int, std::string>> entries;
        std::map<std::string, FileSet> subdirectories;
        for (const auto& [path, spec] : files) {
            if (path.compare(0, prefix.size(), prefix) != 0) continue;
            std::string rest = path.substr(prefix.size());
            size_t slash = rest.find('/');
            if (slash == std::string::npos) {
                entries[rest] = {spec.mode, database.writeObject("blob", spec.content)};
            } else {
                subdirectories[rest.substr(0, slash)];
            }
        }
        for (const auto& [name, unused] : subdirectories) {
            entries[name + "/"] = {040000, writeTree(database, files, prefix + name + "/")};
        }
        std::string content;
        for (const auto& [key, value] : entries) {
            std::string name = key.back() == '/' ? key.substr(0, key.size() - 1) : key;
            char mode[16];
            std::snprintf(mode, sizeof(mode), "%o", value.first);
            content += std::string(mode) + " " + name + '\0' + ObjectUtils::fromHex(value.second);
        }
        return database.writeObject("tree", content);
    }

    std::string makeCommit(const FileSet& files, const std::string& message, const std::vector<std::string>& parents = {}) {
        Database database(root / ".git" / "objects");
        std::string content = "tree " + writeTree(database, files, "") + "\n";
        for (const auto& parent : parents) content += "parent " + parent + "\n";
        content += "author Test User <test@example.com> 1700000000 +0000\n";
        content += "committer Test User <test@example.com> 1700000000 +0000\n\n" + message + "\n";
        return database.writeObject("commit", content);
    }

    void setBranch(const std::string& name, const std::string& oid) {
        Refs r = refs();
        r.updateRef("refs/heads/" + name, oid);
    }

    static FileSet regular(std::map<std::string, std::string> contents) {
        FileSet files;
        for (auto& [path, content] : contents) files[path] = {0100644, content};
        return files;
    }

    std::string abbrev(const std::string& oid) const { return oid.substr(0, 7); }

    bool exists(const std::string& path) const {
        struct stat st;
        return ::lstat((root / path).c_str(), &st) == 0;
    }

    void setUpTwoBranches() {
        master = makeCommit(regular({{"a.txt", "a1\n"}, {"b.txt", "b\n"}, {"dir/sub/c.txt", "c\n"}}), "first");
        feature = makeCommit(regular({{"a.txt", "a2\n"}, {"b.txt", "b\n"}, {"new.txt", "new\n"}}), "second", {master});
        setBranch("master", master);
        setBranch("feature", feature);
        ASSERT_EQ(checkout({"-f", "master"}), 0) << err;
    }

    std::string master;
    std::string feature;
};

TEST_F(CheckoutTest, SwitchingBranchesUpdatesFilesIndexAndLeavesStatusClean) {
    setUpTwoBranches();
    ASSERT_EQ(checkout({"feature"}), 0) << err;
    EXPECT_EQ(err, "Switched to branch 'feature'\n");
    EXPECT_EQ(out, "");
    EXPECT_EQ(refs().getCurrentBranch(), "feature");
    EXPECT_EQ(repo.readFile("a.txt"), "a2\n");
    EXPECT_EQ(repo.readFile("new.txt"), "new\n");
    EXPECT_FALSE(exists("dir"));

    Index index(root / ".git");
    std::vector<std::string> paths;
    for (const auto& [path, entry] : index.getEntries()) paths.push_back(path);
    EXPECT_EQ(paths, (std::vector<std::string>{"a.txt", "b.txt", "new.txt"}));
    EXPECT_EQ(index.getEntries().at("a.txt").size, 3u);
    EXPECT_NE(index.getEntries().at("a.txt").mtime_sec, 0u);
    EXPECT_EQ(status(), "On branch feature\nnothing to commit, working tree clean\n");
}

TEST_F(CheckoutTest, LocalModificationCarriesOverWhenFileIsSameInBothCommits) {
    setUpTwoBranches();
    repo.writeFile("b.txt", "local edit\n");
    ASSERT_EQ(checkout({"feature"}), 0) << err;
    EXPECT_EQ(out, "M\tb.txt\n");
    EXPECT_EQ(err, "Switched to branch 'feature'\n");
    EXPECT_EQ(repo.readFile("b.txt"), "local edit\n");
    EXPECT_EQ(repo.readFile("a.txt"), "a2\n");
}

TEST_F(CheckoutTest, StagedChangeCarriesOverWhenFileIsSameInBothCommits) {
    setUpTwoBranches();
    repo.writeFile("b.txt", "staged\n");
    ASSERT_EQ(add({"b.txt"}), 0);
    ASSERT_EQ(checkout({"feature"}), 0) << err;
    EXPECT_EQ(repo.readFile("b.txt"), "staged\n");
    Index index(root / ".git");
    EXPECT_EQ(index.getEntries().at("b.txt").oid, ObjectUtils::hashObject("blob", "staged\n"));
}

TEST_F(CheckoutTest, RefusesWhenLocallyModifiedFileDiffersBetweenCommits) {
    setUpTwoBranches();
    repo.writeFile("a.txt", "local\n");
    EXPECT_EQ(checkout({"feature"}), 1);
    EXPECT_EQ(err,
              "error: Your local changes to the following files would be overwritten by checkout:\n"
              "\ta.txt\n"
              "Please commit your changes or stash them before you switch branches.\n"
              "Aborting\n");
    EXPECT_EQ(refs().getCurrentBranch(), "master");
    EXPECT_EQ(repo.readFile("a.txt"), "local\n");
    EXPECT_FALSE(exists("new.txt"));
    EXPECT_TRUE(exists("dir/sub/c.txt"));
}

TEST_F(CheckoutTest, RefusesWhenStagedFileDiffersBetweenCommits) {
    setUpTwoBranches();
    repo.writeFile("a.txt", "staged\n");
    ASSERT_EQ(add({"a.txt"}), 0);
    repo.writeFile("a.txt", "worktree\n");
    repo.writeFile("dir/sub/c.txt", "edited\n");
    EXPECT_EQ(checkout({"feature"}), 1);
    EXPECT_EQ(err,
              "error: Your local changes to the following files would be overwritten by checkout:\n"
              "\ta.txt\n"
              "Please commit your changes or stash them before you switch branches.\n"
              "error: Your local changes to the following files would be overwritten by checkout:\n"
              "\tdir/sub/c.txt\n"
              "Please commit your changes or stash them before you switch branches.\n"
              "Aborting\n");
    EXPECT_EQ(refs().getCurrentBranch(), "master");
    EXPECT_EQ(repo.readFile("a.txt"), "worktree\n");
}

TEST_F(CheckoutTest, RefusesToOverwriteUntrackedFile) {
    setUpTwoBranches();
    repo.writeFile("new.txt", "precious\n");
    EXPECT_EQ(checkout({"feature"}), 1);
    EXPECT_EQ(err,
              "error: The following untracked working tree files would be overwritten by checkout:\n"
              "\tnew.txt\n"
              "Please move or remove them before you switch branches.\n"
              "Aborting\n");
    EXPECT_EQ(repo.readFile("new.txt"), "precious\n");
    EXPECT_EQ(refs().getCurrentBranch(), "master");
}

TEST_F(CheckoutTest, RefusesToRemoveFileWhoseDeletionIsStaged) {
    setUpTwoBranches();
    std::string gone = makeCommit(regular({{"a.txt", "a1\n"}, {"b.txt", "b\n"}}), "gone", {master});
    setBranch("gone", gone);
    Index(root / ".git").remove("dir/sub/c.txt");
    EXPECT_EQ(checkout({"gone"}), 1);
    EXPECT_EQ(err,
              "error: The following untracked working tree files would be removed by checkout:\n"
              "\tdir/sub/c.txt\n"
              "Please move or remove them before you switch branches.\n"
              "Aborting\n");
}

TEST_F(CheckoutTest, UntrackedFilesThatDoNotCollideArePreserved) {
    setUpTwoBranches();
    repo.writeFile("notes.txt", "mine\n");
    repo.writeFile("dir/sub/scratch.txt", "scratch\n");
    ASSERT_EQ(checkout({"feature"}), 0) << err;
    EXPECT_EQ(repo.readFile("notes.txt"), "mine\n");
    EXPECT_EQ(repo.readFile("dir/sub/scratch.txt"), "scratch\n");
    EXPECT_FALSE(exists("dir/sub/c.txt"));
}

TEST_F(CheckoutTest, RemovesFilesAbsentFromTargetAndCleansEmptyDirectories) {
    setUpTwoBranches();
    ASSERT_EQ(checkout({"feature"}), 0) << err;
    EXPECT_FALSE(exists("dir/sub/c.txt"));
    EXPECT_FALSE(exists("dir"));
    ASSERT_EQ(checkout({"master"}), 0) << err;
    EXPECT_FALSE(exists("new.txt"));
    EXPECT_EQ(repo.readFile("dir/sub/c.txt"), "c\n");
}

TEST_F(CheckoutTest, DirectoryWithUntrackedFilesBlocksReplacementByFile) {
    setUpTwoBranches();
    std::string fileDir = makeCommit(regular({{"a.txt", "a1\n"}, {"b.txt", "b\n"}, {"dir", "now a file\n"}}), "df", {master});
    setBranch("df", fileDir);
    repo.writeFile("dir/untracked.txt", "u\n");
    EXPECT_EQ(checkout({"df"}), 1);
    EXPECT_EQ(err,
              "error: Updating the following directories would lose untracked files in them:\n"
              "\tdir\n\n"
              "Aborting\n");
    fs::remove(root / "dir" / "untracked.txt");
    ASSERT_EQ(checkout({"df"}), 0) << err;
    EXPECT_EQ(repo.readFile("dir"), "now a file\n");
    ASSERT_EQ(checkout({"master"}), 0) << err;
    EXPECT_EQ(repo.readFile("dir/sub/c.txt"), "c\n");
}

TEST_F(CheckoutTest, RestoresExecutableBitAndSymlinks) {
    setUpTwoBranches();
    FileSet files = regular({{"a.txt", "a1\n"}, {"b.txt", "b\n"}});
    files["run.sh"] = {0100755, "#!/bin/sh\n"};
    files["link"] = {0120000, "a.txt"};
    setBranch("modes", makeCommit(files, "modes", {master}));

    ASSERT_EQ(checkout({"modes"}), 0) << err;
    struct stat st;
    ASSERT_EQ(::lstat((root / "run.sh").c_str(), &st), 0);
    EXPECT_TRUE(S_ISREG(st.st_mode));
    EXPECT_TRUE(st.st_mode & S_IXUSR);
    ASSERT_EQ(::lstat((root / "a.txt").c_str(), &st), 0);
    EXPECT_FALSE(st.st_mode & S_IXUSR);
    ASSERT_EQ(::lstat((root / "link").c_str(), &st), 0);
    EXPECT_TRUE(S_ISLNK(st.st_mode));
    EXPECT_EQ(fs::read_symlink(root / "link").string(), "a.txt");

    Index index(root / ".git");
    EXPECT_EQ(index.getEntries().at("run.sh").mode, 0100755u);
    EXPECT_EQ(index.getEntries().at("link").mode, 0120000u);
    EXPECT_EQ(index.getEntries().at("link").size, 5u);

    ASSERT_EQ(checkout({"master"}), 0) << err;
    EXPECT_FALSE(exists("link"));
    EXPECT_FALSE(exists("run.sh"));
}

TEST_F(CheckoutTest, ModeOnlyChangeIsApplied) {
    setUpTwoBranches();
    FileSet files = regular({{"a.txt", "a1\n"}, {"b.txt", "b\n"}, {"dir/sub/c.txt", "c\n"}});
    files["b.txt"].mode = 0100755;
    setBranch("exec", makeCommit(files, "exec", {master}));
    ASSERT_EQ(checkout({"exec"}), 0) << err;
    struct stat st;
    ASSERT_EQ(::lstat((root / "b.txt").c_str(), &st), 0);
    EXPECT_TRUE(st.st_mode & S_IXUSR);
}

TEST_F(CheckoutTest, ForceDiscardsLocalChangesAndOverwritesUntracked) {
    setUpTwoBranches();
    repo.writeFile("a.txt", "local\n");
    repo.writeFile("b.txt", "local b\n");
    repo.writeFile("new.txt", "untracked\n");
    repo.writeFile("added.txt", "added\n");
    ASSERT_EQ(add({"added.txt"}), 0);
    ASSERT_EQ(checkout({"-f", "feature"}), 0) << err;
    EXPECT_EQ(out, "");
    EXPECT_EQ(repo.readFile("a.txt"), "a2\n");
    EXPECT_EQ(repo.readFile("b.txt"), "b\n");
    EXPECT_EQ(repo.readFile("new.txt"), "new\n");
    EXPECT_FALSE(exists("added.txt"));
    EXPECT_FALSE(Index(root / ".git").isStaged("added.txt"));
    EXPECT_EQ(status(), "On branch feature\nnothing to commit, working tree clean\n");
}

TEST_F(CheckoutTest, ForceOnCurrentBranchResetsWorkingTree) {
    setUpTwoBranches();
    repo.writeFile("a.txt", "local\n");
    ASSERT_EQ(checkout({"--force", "master"}), 0) << err;
    EXPECT_EQ(err, "Already on 'master'\n");
    EXPECT_EQ(repo.readFile("a.txt"), "a1\n");
}

TEST_F(CheckoutTest, CreateBranchWithStartPoint) {
    setUpTwoBranches();
    ASSERT_EQ(checkout({"feature"}), 0) << err;
    ASSERT_EQ(checkout({"-b", "topic", "master"}), 0) << err;
    EXPECT_EQ(err, "Switched to a new branch 'topic'\n");
    EXPECT_EQ(refs().getCurrentBranch(), "topic");
    EXPECT_EQ(refs().getBranchCommit("topic"), master);
    EXPECT_EQ(repo.readFile("a.txt"), "a1\n");
    EXPECT_FALSE(exists("new.txt"));
}

TEST_F(CheckoutTest, CreateBranchWithoutStartPointKeepsWorkingTree) {
    setUpTwoBranches();
    repo.writeFile("a.txt", "local\n");
    ASSERT_EQ(checkout({"-b", "topic"}), 0) << err;
    EXPECT_EQ(out, "");
    EXPECT_EQ(refs().getBranchCommit("topic"), master);
    EXPECT_EQ(repo.readFile("a.txt"), "local\n");
}

TEST_F(CheckoutTest, CreateBranchFailures) {
    setUpTwoBranches();
    EXPECT_EQ(checkout({"-b", "feature"}), 128);
    EXPECT_EQ(err, "fatal: a branch named 'feature' already exists\n");
    EXPECT_EQ(checkout({"-b", "a..b"}), 128);
    EXPECT_EQ(err, "fatal: 'a..b' is not a valid branch name\n");
    EXPECT_EQ(checkout({"-b", "topic", "nope"}), 128);
    EXPECT_EQ(err, "fatal: 'nope' is not a commit and a branch 'topic' cannot be created from it\n");
    EXPECT_FALSE(refs().branchExists("topic"));
    EXPECT_EQ(refs().getCurrentBranch(), "master");
}

TEST_F(CheckoutTest, ForceCreateResetsExistingBranch) {
    setUpTwoBranches();
    ASSERT_EQ(checkout({"-B", "feature", "master"}), 0) << err;
    EXPECT_EQ(err, "Switched to and reset branch 'feature'\n");
    EXPECT_EQ(refs().getBranchCommit("feature"), master);
    EXPECT_EQ(refs().getCurrentBranch(), "feature");

    ASSERT_EQ(checkout({"-B", "feature", feature}), 0) << err;
    EXPECT_EQ(err, "Reset branch 'feature'\n");
    EXPECT_EQ(refs().getBranchCommit("feature"), feature);
    EXPECT_EQ(repo.readFile("a.txt"), "a2\n");

    ASSERT_EQ(checkout({"-B", "fresh"}), 0) << err;
    EXPECT_EQ(err, "Switched to a new branch 'fresh'\n");
    EXPECT_EQ(refs().getBranchCommit("fresh"), feature);
}

TEST_F(CheckoutTest, DetachFlagDetachesWithoutAdvice) {
    setUpTwoBranches();
    ASSERT_EQ(checkout({"--detach"}), 0) << err;
    EXPECT_EQ(err, "HEAD is now at " + abbrev(master) + " first\n");
    EXPECT_TRUE(refs().isDetachedHead());
    EXPECT_EQ(refs().getHeadCommit(), master);

    ASSERT_EQ(checkout({"--detach", "feature"}), 0) << err;
    EXPECT_EQ(err, "Previous HEAD position was " + abbrev(master) + " first\nHEAD is now at " + abbrev(feature) + " second\n");
    EXPECT_TRUE(refs().isDetachedHead());
    EXPECT_EQ(repo.readFile("a.txt"), "a2\n");
}

TEST_F(CheckoutTest, RevisionTargetDetachesWithAdvice) {
    setUpTwoBranches();
    ASSERT_EQ(checkout({"feature"}), 0) << err;
    ASSERT_EQ(checkout({"HEAD~1"}), 0) << err;
    EXPECT_EQ(err, "Note: switching to 'HEAD~1'.\n\n" + kDetachedAdvice + "HEAD is now at " + abbrev(master) + " first\n");
    EXPECT_TRUE(refs().isDetachedHead());
    EXPECT_EQ(refs().getHeadCommit(), master);
    EXPECT_EQ(repo.readFile("a.txt"), "a1\n");
    EXPECT_EQ(status(), "HEAD detached at " + abbrev(master) + "\nnothing to commit, working tree clean\n");
}

TEST_F(CheckoutTest, DetachedAdviceCanBeDisabled) {
    setUpTwoBranches();
    std::ofstream(root / ".git" / "config", std::ios::app) << "[advice]\n\tdetachedHead = false\n";
    ASSERT_EQ(checkout({feature.substr(0, 10)}), 0) << err;
    EXPECT_EQ(err, "HEAD is now at " + abbrev(feature) + " second\n");
}

TEST_F(CheckoutTest, AlreadyOnBranch) {
    setUpTwoBranches();
    ASSERT_EQ(checkout({"master"}), 0) << err;
    EXPECT_EQ(err, "Already on 'master'\n");
}

TEST_F(CheckoutTest, DashReturnsToPreviousBranch) {
    setUpTwoBranches();
    ASSERT_EQ(checkout({"feature"}), 0) << err;
    ASSERT_EQ(checkout({"-"}), 0) << err;
    EXPECT_EQ(err, "Switched to branch 'master'\n");
    EXPECT_EQ(refs().getCurrentBranch(), "master");
    ASSERT_EQ(checkout({"-"}), 0) << err;
    EXPECT_EQ(refs().getCurrentBranch(), "feature");
    ASSERT_EQ(checkout({"@{-1}"}), 0) << err;
    EXPECT_EQ(refs().getCurrentBranch(), "master");

    ASSERT_EQ(checkout({"master~0"}), 0) << err;
    ASSERT_EQ(checkout({"-"}), 0) << err;
    EXPECT_EQ(refs().getCurrentBranch(), "master");
    ASSERT_EQ(checkout({"-"}), 0) << err;
    EXPECT_TRUE(refs().isDetachedHead());
    EXPECT_EQ(refs().getHeadCommit(), master);
}

TEST_F(CheckoutTest, DashWithoutHistoryIsPathspecError) {
    setUpTwoBranches();
    fs::remove(root / ".git" / "logs" / "HEAD");
    EXPECT_EQ(checkout({"-"}), 1);
    EXPECT_EQ(err, "error: pathspec '-' did not match any file(s) known to git\n");
}

TEST_F(CheckoutTest, UnknownTargetIsPathspecError) {
    setUpTwoBranches();
    EXPECT_EQ(checkout({"nope"}), 1);
    EXPECT_EQ(err, "error: pathspec 'nope' did not match any file(s) known to git\n");
    EXPECT_EQ(checkout({"nope", "--", "a.txt"}), 128);
    EXPECT_EQ(err, "fatal: invalid reference: nope\n");
    EXPECT_EQ(checkout({"master", "feature", "--", "a.txt"}), 128);
    EXPECT_EQ(err, "fatal: only one reference expected, 2 given.\n");
}

TEST_F(CheckoutTest, PathsAreRestoredFromIndex) {
    setUpTwoBranches();
    repo.writeFile("a.txt", "staged\n");
    ASSERT_EQ(add({"a.txt"}), 0);
    repo.writeFile("a.txt", "scribble\n");
    repo.writeFile("b.txt", "scribble\n");

    ASSERT_EQ(checkout({"--", "a.txt"}), 0) << err;
    EXPECT_EQ(err, "");
    EXPECT_EQ(repo.readFile("a.txt"), "staged\n");
    EXPECT_EQ(repo.readFile("b.txt"), "scribble\n");

    ASSERT_EQ(checkout({"b.txt"}), 0) << err;
    EXPECT_EQ(err, "Updated 1 path from the index\n");
    EXPECT_EQ(repo.readFile("b.txt"), "b\n");
    EXPECT_EQ(refs().getCurrentBranch(), "master");
}

TEST_F(CheckoutTest, DirectoryPathspecRestoresEverythingBeneath) {
    setUpTwoBranches();
    repo.writeFile("dir/sub/c.txt", "scribble\n");
    fs::create_directories(root / "dir" / "sub");
    {
        ScopedCwd inner(root / "dir");
        ASSERT_EQ(checkout({"sub"}), 0) << err;
    }
    EXPECT_EQ(err, "Updated 1 path from the index\n");
    EXPECT_EQ(repo.readFile("dir/sub/c.txt"), "c\n");
}

TEST_F(CheckoutTest, PathsAreRestoredFromRevisionAndIndexUpdated) {
    setUpTwoBranches();
    ASSERT_EQ(checkout({"feature", "--", "a.txt", "new.txt"}), 0) << err;
    EXPECT_EQ(err, "");
    EXPECT_EQ(refs().getCurrentBranch(), "master");
    EXPECT_EQ(repo.readFile("a.txt"), "a2\n");
    EXPECT_EQ(repo.readFile("new.txt"), "new\n");
    Index index(root / ".git");
    EXPECT_EQ(index.getEntries().at("a.txt").oid, ObjectUtils::hashObject("blob", "a2\n"));
    EXPECT_TRUE(index.isStaged("new.txt"));
    EXPECT_TRUE(index.isStaged("dir/sub/c.txt"));

    ASSERT_EQ(checkout({"master", "a.txt"}), 0) << err;
    Database database(root / ".git" / "objects");
    std::string tree = parseCommit(database.readTyped(master, "commit").content).tree;
    EXPECT_EQ(err, "Updated 1 path from " + tree.substr(0, 7) + "\n");
    EXPECT_EQ(repo.readFile("a.txt"), "a1\n");
}

TEST_F(CheckoutTest, UnmatchedPathspecAbortsWithoutChanges) {
    setUpTwoBranches();
    repo.writeFile("a.txt", "scribble\n");
    EXPECT_EQ(checkout({"--", "a.txt", "missing.txt"}), 1);
    EXPECT_EQ(err, "error: pathspec 'missing.txt' did not match any file(s) known to git\n");
    EXPECT_EQ(repo.readFile("a.txt"), "scribble\n");
    EXPECT_EQ(checkout({"feature", "--", "dir"}), 1);
    EXPECT_EQ(err, "error: pathspec 'dir' did not match any file(s) known to git\n");
}

TEST_F(CheckoutTest, BranchesCreatedWithAddAndCommitRoundTrip) {
    repo.writeFile("one.txt", "1\n");
    ASSERT_EQ(add({"one.txt"}), 0);
    CommitCommand first;
    testing::internal::CaptureStdout();
    ASSERT_EQ(runCommand(first, {"commit", "-m", "one"}), 0);
    testing::internal::GetCapturedStdout();

    ASSERT_EQ(checkout({"-b", "topic"}), 0) << err;
    repo.writeFile("two.txt", "2\n");
    ASSERT_EQ(add({"two.txt"}), 0);
    CommitCommand second;
    testing::internal::CaptureStdout();
    ASSERT_EQ(runCommand(second, {"commit", "-m", "two"}), 0);
    testing::internal::GetCapturedStdout();

    ASSERT_EQ(checkout({"master"}), 0) << err;
    EXPECT_FALSE(exists("two.txt"));
    EXPECT_EQ(status(), "On branch master\nnothing to commit, working tree clean\n");
    ASSERT_EQ(checkout({"-"}), 0) << err;
    EXPECT_EQ(repo.readFile("two.txt"), "2\n");
    EXPECT_EQ(status(), "On branch topic\nnothing to commit, working tree clean\n");
}

TEST_F(CheckoutTest, RealGitSeesCleanTreeAndReadsReflog) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    setUpTwoBranches();
    FileSet files = regular({{"a.txt", "a3\n"}, {"lib/x.c", "x\n"}});
    files["run.sh"] = {0100755, "#!/bin/sh\n"};
    files["link"] = {0120000, "a.txt"};
    setBranch("modes", makeCommit(files, "modes", {feature}));

    ASSERT_EQ(checkout({"feature"}), 0) << err;
    EXPECT_EQ(repo.runGit("status --porcelain"), "");
    ASSERT_EQ(checkout({"modes"}), 0) << err;
    EXPECT_EQ(repo.runGit("status --porcelain"), "");
    EXPECT_EQ(repo.runGit("rev-parse --abbrev-ref @{-1}"), "feature\n");
    ASSERT_EQ(checkout({"HEAD~2"}), 0) << err;
    EXPECT_EQ(repo.runGit("status --porcelain"), "");
    ASSERT_EQ(checkout({"master", "--"}), 0) << err;
    EXPECT_EQ(repo.runGit("status --porcelain"), "");
    ASSERT_EQ(checkout({"modes", "--", "lib"}), 0) << err;
    EXPECT_EQ(repo.runGit("status --porcelain"), "A  lib/x.c\n");
}

TEST(WorktreeUpdaterTest, PlanReportsConflictsWithoutTouchingWorktree) {
    TestRepo repo;
    fs::path root = repo.getPath();
    repo.initGitDir();
    Database database(root / ".git" / "objects");
    std::string blobA = database.writeObject("blob", "a\n");
    std::string blobB = database.writeObject("blob", "b\n");
    repo.writeFile("f.txt", "untracked\n");

    WorktreeUpdater updater(root, root / ".git");
    TreeFiles target{{"f.txt", TreeEntry{0100644, "f.txt", blobA}}, {"g.txt", TreeEntry{0100644, "g.txt", blobB}}};
    WorktreeUpdateOptions options;
    WorktreeUpdatePlan plan = updater.planTwoWayMerge({}, target, options);
    EXPECT_EQ(plan.conflicts.untrackedOverwritten, std::vector<std::string>{"f.txt"});
    EXPECT_EQ(plan.writes.size(), 2u);
    EXPECT_THROW(updater.twoWayMerge({}, target, options), WorktreeUpdateError);
    EXPECT_EQ(repo.readFile("f.txt"), "untracked\n");
    EXPECT_FALSE(fs::exists(root / "g.txt"));

    options.force = true;
    options.command = "merge";
    options.action = "merge";
    updater.twoWayMerge({}, target, options);
    EXPECT_EQ(repo.readFile("f.txt"), "a\n");
    EXPECT_EQ(repo.readFile("g.txt"), "b\n");
    EXPECT_TRUE(updater.localChanges(target).empty());
}

TEST(WorktreeUpdaterTest, ConflictFormattingUsesCommandAndAction) {
    WorktreeConflicts conflicts;
    conflicts.notUpToDate = {"x"};
    WorktreeUpdateOptions options;
    options.command = "merge";
    options.action = "merge";
    EXPECT_EQ(conflicts.format(options),
              "error: Your local changes to the following files would be overwritten by merge:\n"
              "\tx\n"
              "Please commit your changes or stash them before you merge.\n"
              "Aborting\n");
}
