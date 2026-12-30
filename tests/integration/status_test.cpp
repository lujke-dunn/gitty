#include <gtest/gtest.h>
#include "test_repo.h"
#include "commands/add_command.h"
#include "commands/init_command.h"
#include "commands/status_command.h"
#include "core/index.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <fcntl.h>
#include <sys/stat.h>

namespace fs = std::filesystem;

namespace {
    struct timespec modificationTimeOf(const struct stat& st) {
#ifdef __APPLE__
        return st.st_mtimespec;
#else
        return st.st_mtim;
#endif
    }

    struct Result {
        int exitCode;
        std::string out;
        std::string err;
    };

    template <typename CommandType>
    Result runGitty(std::vector<std::string> arguments) {
        CommandType command;
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        int exitCode = runCommand(command, std::move(arguments));
        std::cout.flush();
        std::cerr.flush();
        std::string out = testing::internal::GetCapturedStdout();
        std::string err = testing::internal::GetCapturedStderr();
        return {exitCode, out, err};
    }
}

class WorkTreeTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path root;
    std::vector<std::unique_ptr<ScopedEnv>> env;
    std::unique_ptr<ScopedCwd> cwd;

    void SetUp() override {
        root = repo.getPath();
        fs::create_directories(root / "home");
        env.push_back(std::make_unique<ScopedEnv>("HOME", (root / "home").string()));
        env.push_back(std::make_unique<ScopedEnv>("XDG_CONFIG_HOME", std::nullopt));
        env.push_back(std::make_unique<ScopedEnv>("GIT_CONFIG_NOSYSTEM", "1"));
        env.push_back(std::make_unique<ScopedEnv>("GIT_CONFIG_GLOBAL", (root / "home" / ".gitconfig").string()));
        env.push_back(std::make_unique<ScopedEnv>("GIT_CEILING_DIRECTORIES", root.parent_path().string()));
        env.push_back(std::make_unique<ScopedEnv>("GIT_AUTHOR_NAME", "Tester"));
        env.push_back(std::make_unique<ScopedEnv>("GIT_AUTHOR_EMAIL", "tester@example.com"));
        env.push_back(std::make_unique<ScopedEnv>("GIT_COMMITTER_NAME", "Tester"));
        env.push_back(std::make_unique<ScopedEnv>("GIT_COMMITTER_EMAIL", "tester@example.com"));
        fs::create_directories(root / "work");
        testing::internal::CaptureStdout();
        InitCommand((root / "work").string()).execute();
        testing::internal::GetCapturedStdout();
        cwd = std::make_unique<ScopedCwd>(root / "work");
    }

    void TearDown() override {
        cwd.reset();
    }

    fs::path work() const { return root / "work"; }

    void write(const std::string& path, const std::string& content) {
        repo.writeFile("work/" + path, content);
    }

    Result add(std::vector<std::string> args) {
        args.insert(args.begin(), "add");
        return runGitty<AddCommand>(args);
    }

    Result status(std::vector<std::string> args = {}) {
        args.insert(args.begin(), "status");
        return runGitty<StatusCommand>(args);
    }

    std::string git(const std::string& args, int* exitCode = nullptr) const {
        std::string full = "-C '" + work().string() + "' " + args;
        return repo.runGit(full, exitCode);
    }

    Index index() const {
        return Index(work() / ".git");
    }

    void commitWithGit(const std::string& message = "commit") {
        int exitCode = 0;
        std::string output = git("commit -q -m '" + message + "'", &exitCode);
        ASSERT_EQ(exitCode, 0) << output;
    }
};

TEST_F(WorkTreeTest, StatusOnEmptyUnbornRepository) {
    EXPECT_EQ(status().out,
              "On branch master\n\nNo commits yet\n\n"
              "nothing to commit (create/copy files and use \"git add\" to track)\n");
}

TEST_F(WorkTreeTest, StatusLongFormatForNewFilesOnUnbornBranch) {
    write("a.txt", "a");
    write("dir/b.txt", "b");
    ASSERT_EQ(add({"a.txt"}).exitCode, 0);
    EXPECT_EQ(status().out,
              "On branch master\n\nNo commits yet\n\n"
              "Changes to be committed:\n"
              "  (use \"git rm --cached <file>...\" to unstage)\n"
              "\tnew file:   a.txt\n\n"
              "Untracked files:\n"
              "  (use \"git add <file>...\" to include in what will be committed)\n"
              "\tdir/\n\n");
}

TEST_F(WorkTreeTest, StatusOnlyUntrackedShowsSummaryLine) {
    write("a.txt", "a");
    EXPECT_EQ(status().out,
              "On branch master\n\nNo commits yet\n\n"
              "Untracked files:\n"
              "  (use \"git add <file>...\" to include in what will be committed)\n"
              "\ta.txt\n\n"
              "nothing added to commit but untracked files present (use \"git add\" to track)\n");
}

TEST_F(WorkTreeTest, StatusAfterCommitShowsModifiedDeletedAndStagedDeletion) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    write("keep.txt", "keep");
    write("mod.txt", "one");
    write("gone.txt", "gone");
    write("staged-gone.txt", "x");
    ASSERT_EQ(add({"."}).exitCode, 0);
    commitWithGit();

    write("mod.txt", "two!");
    fs::remove(work() / "gone.txt");
    fs::remove(work() / "staged-gone.txt");
    ASSERT_EQ(add({"staged-gone.txt"}).exitCode, 0);

    EXPECT_EQ(status().out,
              "On branch master\n"
              "Changes to be committed:\n"
              "  (use \"git restore --staged <file>...\" to unstage)\n"
              "\tdeleted:    staged-gone.txt\n\n"
              "Changes not staged for commit:\n"
              "  (use \"git add/rm <file>...\" to update what will be committed)\n"
              "  (use \"git restore <file>...\" to discard changes in working directory)\n"
              "\tdeleted:    gone.txt\n"
              "\tmodified:   mod.txt\n\n");
    EXPECT_EQ(status({"-s"}).out, " D gone.txt\n M mod.txt\nD  staged-gone.txt\n");
}

TEST_F(WorkTreeTest, StatusCleanTreeAfterCommit) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    write("a.txt", "a");
    ASSERT_EQ(add({"a.txt"}).exitCode, 0);
    commitWithGit();
    EXPECT_EQ(status().out, "On branch master\nnothing to commit, working tree clean\n");
}

TEST_F(WorkTreeTest, UnstagedOnlyShowsNoChangesAddedLine) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    write("a.txt", "a");
    ASSERT_EQ(add({"a.txt"}).exitCode, 0);
    commitWithGit();
    write("a.txt", "changed");
    EXPECT_EQ(status().out,
              "On branch master\n"
              "Changes not staged for commit:\n"
              "  (use \"git add <file>...\" to update what will be committed)\n"
              "  (use \"git restore <file>...\" to discard changes in working directory)\n"
              "\tmodified:   a.txt\n\n"
              "no changes added to commit (use \"git add\" and/or \"git commit -a\")\n");
}

TEST_F(WorkTreeTest, RegressionStagingOneFileKeepsOtherModifiedFileDirty) {
    write("a.txt", "a");
    write("b.txt", "b");
    ASSERT_EQ(add({"a.txt", "b.txt"}).exitCode, 0);
    write("b.txt", "b2");
    ASSERT_EQ(add({"b.txt"}).exitCode, 0);
    write("a.txt", "a-modified");
    ASSERT_EQ(add({"b.txt"}).exitCode, 0);
    EXPECT_EQ(status({"--porcelain"}).out, "AM a.txt\nA  b.txt\n");
}

TEST_F(WorkTreeTest, SameSizeModificationIsDetected) {
    write("a.txt", "aaaa");
    ASSERT_EQ(add({"a.txt"}).exitCode, 0);
    write("a.txt", "bbbb");
    EXPECT_EQ(status({"--porcelain"}).out, "AM a.txt\n");
}

TEST_F(WorkTreeTest, TouchedButIdenticalFileIsCleanAndRefreshed) {
    write("a.txt", "same");
    ASSERT_EQ(add({"a.txt"}).exitCode, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    write("a.txt", "same");
    struct stat before;
    ASSERT_EQ(lstat((work() / "a.txt").c_str(), &before), 0);
    EXPECT_FALSE(index().getEntries().at("a.txt").matchesStat(before));

    EXPECT_EQ(status({"--porcelain"}).out, "A  a.txt\n");
    EXPECT_TRUE(index().getEntries().at("a.txt").matchesStat(before));
}

TEST_F(WorkTreeTest, RacilyCleanEntryIsRehashed) {
    write("a.txt", "aaaa");
    ASSERT_EQ(add({"a.txt"}).exitCode, 0);
    struct stat original;
    ASSERT_EQ(lstat((work() / "a.txt").c_str(), &original), 0);
    write("a.txt", "bbbb");
    struct timespec times[2] = {modificationTimeOf(original), modificationTimeOf(original)};
    ASSERT_EQ(utimensat(AT_FDCWD, (work() / "a.txt").c_str(), times, 0), 0);
    struct stat rewritten;
    ASSERT_EQ(lstat((work() / "a.txt").c_str(), &rewritten), 0);
    {
        Index staged = index();
        staged.lockForUpdate();
        staged.refreshStat("a.txt", rewritten);
        staged.writeUpdates();
    }
    ASSERT_TRUE(index().getEntries().at("a.txt").matchesStat(rewritten));

    fs::path indexFile = work() / ".git" / "index";
    ASSERT_EQ(utimensat(AT_FDCWD, indexFile.c_str(), times, 0), 0);

    EXPECT_EQ(status({"--porcelain"}).out, "AM a.txt\n");
}

TEST_F(WorkTreeTest, DotfilesAreTrackedButGitDirectoryIsNot) {
    write(".env", "secret");
    write(".config/settings", "x");
    EXPECT_EQ(status({"-s"}).out, "?? .config/\n?? .env\n");
    ASSERT_EQ(add({"."}).exitCode, 0);
    EXPECT_TRUE(index().isStaged(".env"));
    EXPECT_TRUE(index().isStaged(".config/settings"));
    Index current = index();
    for (const auto& [path, entry] : current.getEntries()) {
        EXPECT_NE(path.rfind(".git/", 0), 0u) << path;
    }
}

TEST_F(WorkTreeTest, SymlinksAreStoredAsLinkBlobs) {
    write("target.txt", "content");
    fs::create_symlink("target.txt", work() / "link");
    fs::create_symlink("missing", work() / "dangling");
    ASSERT_EQ(add({"."}).exitCode, 0);

    Index current = index();
    const auto& entries = current.getEntries();
    ASSERT_TRUE(entries.count("link"));
    EXPECT_EQ(entries.at("link").mode, static_cast<mode_t>(0120000));
    EXPECT_EQ(entries.at("dangling").mode, static_cast<mode_t>(0120000));
    EXPECT_EQ(status({"--porcelain"}).out, "A  dangling\nA  link\nA  target.txt\n");

    if (TestRepo::gitAvailable()) {
        EXPECT_EQ(git("cat-file -p " + entries.at("link").oid), "target.txt");
        EXPECT_NE(git("ls-files --stage link").find("120000"), std::string::npos);
        EXPECT_EQ(git("status --porcelain"), "A  dangling\nA  link\nA  target.txt\n");
    }

    fs::remove(work() / "link");
    write("link", "now a file");
    EXPECT_EQ(status({"--porcelain"}).out, "A  dangling\nAT link\nA  target.txt\n");
}

TEST_F(WorkTreeTest, GitignoreHidesUntrackedButNotTrackedFiles) {
    write(".gitignore", "*.log\nbuild/\n");
    write("app.log", "log");
    write("build/out.o", "o");
    write("src/main.c", "int main;");
    write("tracked.log", "t");
    ASSERT_EQ(add({"-f", "tracked.log"}).exitCode, 0);
    write("tracked.log", "t2");
    EXPECT_EQ(status({"-s"}).out, "AM tracked.log\n?? .gitignore\n?? src/\n");
}

TEST_F(WorkTreeTest, StatusIgnoredListsIgnoredEntriesLikeGit) {
    write(".gitignore", "*.log\nbuild/\n");
    write("build/out.o", "o");
    write("onlyign/i.log", "i");
    write("mixed/i.log", "i");
    write("mixed/j.txt", "j");
    write("top.log", "t");
    EXPECT_EQ(status({"-s", "--ignored"}).out,
              "?? .gitignore\n?? mixed/\n!! build/\n!! mixed/i.log\n!! onlyign/\n!! top.log\n");
    EXPECT_EQ(status({"--ignored"}).out,
              "On branch master\n\nNo commits yet\n\n"
              "Untracked files:\n"
              "  (use \"git add <file>...\" to include in what will be committed)\n"
              "\t.gitignore\n\tmixed/\n\n"
              "Ignored files:\n"
              "  (use \"git add -f <file>...\" to include in what will be committed)\n"
              "\tbuild/\n\tmixed/i.log\n\tonlyign/\n\ttop.log\n\n"
              "nothing added to commit but untracked files present (use \"git add\" to track)\n");
}

TEST_F(WorkTreeTest, UntrackedDirectoriesCollapseAndUntrackedAllExpands) {
    write("a/b/c.txt", "c");
    write("a/d.txt", "d");
    write("empty-holder/.keep", "");
    fs::create_directories(work() / "really-empty");
    EXPECT_EQ(status({"-s"}).out, "?? a/\n?? empty-holder/\n");
    EXPECT_EQ(status({"-s", "-uall"}).out, "?? a/b/c.txt\n?? a/d.txt\n?? empty-holder/.keep\n");
    EXPECT_EQ(status({"-s", "-uno"}).out, "");
}

TEST_F(WorkTreeTest, StatusPathsAreRelativeToCwd) {
    write("top.txt", "t");
    write("sub/inner.txt", "i");
    write("sub/deep/x.txt", "x");
    write("other/o.txt", "o");
    ASSERT_EQ(add({"top.txt", "sub/inner.txt"}).exitCode, 0);
    ScopedCwd inSub(work() / "sub");
    EXPECT_EQ(status({"-s"}).out, "A  inner.txt\nA  ../top.txt\n?? ../other/\n?? deep/\n");
    EXPECT_EQ(status({"--porcelain"}).out, "A  sub/inner.txt\nA  top.txt\n?? other/\n?? sub/deep/\n");
    std::string longOutput = status().out;
    EXPECT_NE(longOutput.find("\tnew file:   ../top.txt\n"), std::string::npos);
    EXPECT_NE(longOutput.find("\tnew file:   inner.txt\n"), std::string::npos);
    EXPECT_NE(longOutput.find("\t../other/\n"), std::string::npos);
}

TEST_F(WorkTreeTest, StatusShowsCurrentUntrackedDirectoryAsDot) {
    write("d/x.txt", "x");
    ScopedCwd inD(work() / "d");
    EXPECT_EQ(status({"-s"}).out, "?? ./\n");
}

TEST_F(WorkTreeTest, ShortFormatQuotesSpecialPaths) {
    write("sp ace", "s");
    write("tab\tx", "t");
    write("\xc3\xbc" "b", "u");
    EXPECT_EQ(status({"-s"}).out, "?? \"sp ace\"\n?? \"tab\\tx\"\n?? \"\\303\\274b\"\n");
    std::string longOutput = status().out;
    EXPECT_NE(longOutput.find("\tsp ace\n"), std::string::npos);
    EXPECT_NE(longOutput.find("\t\"tab\\tx\"\n"), std::string::npos);
}

TEST_F(WorkTreeTest, ShortBranchHeader) {
    write("a", "a");
    EXPECT_EQ(status({"-s", "-b"}).out, "## No commits yet on master\n?? a\n");
}

TEST_F(WorkTreeTest, StatusPathspecLimitsOutput) {
    write("a/x.txt", "x");
    write("b/y.txt", "y");
    ASSERT_EQ(add({"."}).exitCode, 0);
    EXPECT_EQ(status({"-s", "a"}).out, "A  a/x.txt\n");
}

TEST_F(WorkTreeTest, StatusFailsOnCorruptIndex) {
    std::ofstream(work() / ".git" / "index", std::ios::binary) << "DIRC garbage that is not an index";
    Result result = status();
    EXPECT_EQ(result.exitCode, 128);
    EXPECT_EQ(result.err, "fatal: index file corrupt\n");
}

TEST_F(WorkTreeTest, AddFailsOnCorruptIndex) {
    write("a.txt", "a");
    std::ofstream(work() / ".git" / "index", std::ios::binary) << "garbage garbage garbage garbage!!";
    Result result = add({"a.txt"});
    EXPECT_EQ(result.exitCode, 128);
    EXPECT_EQ(result.err, "fatal: index file corrupt\n");
    EXPECT_FALSE(fs::exists(work() / ".git" / "index.lock"));
}

TEST_F(WorkTreeTest, AddRefusesIgnoredPathsWithGitMessage) {
    write(".gitignore", "*.log\nbuild/\n");
    write("keep.txt", "k");
    write("a.log", "a");
    write("build/x.o", "x");
    Result result = add({"keep.txt", "a.log", "build/x.o"});
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.err,
              "The following paths are ignored by one of your .gitignore files:\n"
              "a.log\nbuild\n"
              "hint: Use -f if you really want to add them.\n"
              "hint: Disable this message with \"git config set advice.addIgnoredFile false\"\n");
    EXPECT_TRUE(index().isStaged("keep.txt"));
    EXPECT_FALSE(index().isStaged("a.log"));
    EXPECT_FALSE(index().isStaged("build/x.o"));
}

TEST_F(WorkTreeTest, AddForceStagesIgnoredPaths) {
    write(".gitignore", "*.log\n");
    write("a.log", "a");
    Result result = add({"-f", "a.log"});
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(index().isStaged("a.log"));
}

TEST_F(WorkTreeTest, AddDotSilentlySkipsIgnoredFiles) {
    write(".gitignore", "*.log\nbuild/\n!keep.log\n");
    write("a.log", "a");
    write("keep.log", "k");
    write("build/x.o", "x");
    write("src/s.c", "s");
    Result result = add({"."});
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.err, "");
    std::vector<std::string> paths;
    Index current = index();
    for (const auto& [path, entry] : current.getEntries()) paths.push_back(path);
    EXPECT_EQ(paths, (std::vector<std::string>{".gitignore", "keep.log", "src/s.c"}));
}

TEST_F(WorkTreeTest, AddGlobMatchingOnlyIgnoredFilesFails) {
    write(".gitignore", "*.log\n");
    write("a.log", "a");
    Result result = add({"*.log"});
    EXPECT_EQ(result.exitCode, 128);
    EXPECT_EQ(result.err, "fatal: pathspec '*.log' did not match any files\n");
}

TEST_F(WorkTreeTest, AddGlobPathspecMatchesAcrossDirectories) {
    write("g1.c", "1");
    write("sub/g2.c", "2");
    write("sub/g3.h", "3");
    ASSERT_EQ(add({"*.c"}).exitCode, 0);
    EXPECT_TRUE(index().isStaged("g1.c"));
    EXPECT_TRUE(index().isStaged("sub/g2.c"));
    EXPECT_FALSE(index().isStaged("sub/g3.h"));
}

TEST_F(WorkTreeTest, IgnoredDirectoryCannotReincludeChildren) {
    write(".gitignore", "build/\n!build/keep.txt\n");
    write("build/keep.txt", "k");
    ASSERT_EQ(add({"."}).exitCode, 0);
    EXPECT_FALSE(index().isStaged("build/keep.txt"));
    EXPECT_EQ(status({"-s"}).out, "A  .gitignore\n");
}

TEST_F(WorkTreeTest, NestedGitignoreAndInfoExclude) {
    write("sub/.gitignore", "*.tmp\n");
    write("sub/a.tmp", "a");
    write("b.tmp", "b");
    write("secret", "s");
    fs::create_directories(work() / ".git" / "info");
    std::ofstream(work() / ".git" / "info" / "exclude", std::ios::app) << "secret\n";
    EXPECT_EQ(status({"-s", "-uall"}).out, "?? b.tmp\n?? sub/.gitignore\n");
}

TEST_F(WorkTreeTest, GlobalExcludesFileFromXdgConfigHome) {
    ScopedEnv xdg("XDG_CONFIG_HOME", (root / "xdg").string());
    repo.writeFile("xdg/git/ignore", "*.swp\n");
    write("a.swp", "s");
    write("a.txt", "a");
    EXPECT_EQ(status({"-s"}).out, "?? a.txt\n");
}

TEST_F(WorkTreeTest, AddFromSubdirectoryUsesCwdRelativePaths) {
    write("root.txt", "r");
    write("sub/s.txt", "s");
    write("sub/deep/d.txt", "d");
    {
        ScopedCwd inSub(work() / "sub");
        Result result = add({"-v", "."});
        EXPECT_EQ(result.exitCode, 0);
        EXPECT_EQ(result.out, "add 'sub/deep/d.txt'\nadd 'sub/s.txt'\n");
        EXPECT_EQ(add({"deep"}).exitCode, 0);
        EXPECT_EQ(add({"../root.txt"}).exitCode, 0);
    }
    EXPECT_TRUE(index().isStaged("root.txt"));
    EXPECT_TRUE(index().isStaged("sub/s.txt"));
    EXPECT_TRUE(index().isStaged("sub/deep/d.txt"));
}

TEST_F(WorkTreeTest, AddAllFromSubdirectoryCoversWholeTree) {
    write("root.txt", "r");
    write("sub/s.txt", "s");
    ScopedCwd inSub(work() / "sub");
    Result result = add({"-A", "-v"});
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.out, "add 'root.txt'\nadd 'sub/s.txt'\n");
}

TEST_F(WorkTreeTest, AddUpdateOnlyTouchesTrackedFiles) {
    write("tracked.txt", "t");
    write("gone.txt", "g");
    ASSERT_EQ(add({"."}).exitCode, 0);
    write("tracked.txt", "t2");
    fs::remove(work() / "gone.txt");
    write("new.txt", "n");
    Result result = add({"-u", "-v"});
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.out, "remove 'gone.txt'\nadd 'tracked.txt'\n");
    EXPECT_FALSE(index().isStaged("new.txt"));
    EXPECT_FALSE(index().isStaged("gone.txt"));
}

TEST_F(WorkTreeTest, AddUpdateWithUntrackedPathspecReportsError) {
    write("tracked.txt", "t");
    ASSERT_EQ(add({"tracked.txt"}).exitCode, 0);
    write("tracked.txt", "t2");
    write("untracked.txt", "u");
    Result result = add({"-u", "-v", "tracked.txt", "untracked.txt"});
    EXPECT_EQ(result.exitCode, 128);
    EXPECT_EQ(result.err, "error: pathspec 'untracked.txt' did not match any file(s) known to git\n");
    EXPECT_EQ(result.out, "add 'tracked.txt'\n");
    EXPECT_FALSE(index().isStaged("untracked.txt"));
}

TEST_F(WorkTreeTest, AddTrackedFileInsideIgnoredDirectoryUpdatesAndReportsDirectory) {
    write("build/t", "t");
    ASSERT_EQ(add({"build/t"}).exitCode, 0);
    write(".gitignore", "build/\n");
    write("build/t", "t2");
    write("build/new", "n");
    Result result = add({"-v", "build/t"});
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.out, "add 'build/t'\n");
    EXPECT_EQ(result.err.rfind("The following paths are ignored by one of your .gitignore files:\nbuild\n", 0), 0u);
    EXPECT_FALSE(index().isStaged("build/new"));
    EXPECT_EQ(status({"-s", "--ignored"}).out, "A  build/t\n?? .gitignore\n!! build/new\n");
}

TEST_F(WorkTreeTest, AddTrackedButIgnoredFileIsAllowed) {
    write("tracked", "t");
    ASSERT_EQ(add({"tracked"}).exitCode, 0);
    write(".gitignore", "tracked\n");
    write("tracked", "t2");
    Result result = add({"tracked"});
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.err, "");
}

TEST_F(WorkTreeTest, AddUpdateWithMissingPathspecIsFatal) {
    Result result = add({"-u", "nope"});
    EXPECT_EQ(result.exitCode, 128);
    EXPECT_EQ(result.err, "fatal: pathspec 'nope' did not match any files\n");
}

TEST_F(WorkTreeTest, AddAllAndUpdateAreExclusive) {
    Result result = add({"-A", "-u"});
    EXPECT_EQ(result.exitCode, 128);
    EXPECT_EQ(result.err, "fatal: options '-A' and '-u' cannot be used together\n");
}

TEST_F(WorkTreeTest, AddDryRunReportsWithoutWriting) {
    write("a.txt", "a");
    write("b.txt", "b");
    ASSERT_EQ(add({"b.txt"}).exitCode, 0);
    fs::remove(work() / "b.txt");
    Result result = add({"-n", "."});
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.out, "remove 'b.txt'\nadd 'a.txt'\n");
    EXPECT_FALSE(index().isStaged("a.txt"));
    EXPECT_TRUE(index().isStaged("b.txt"));
}

TEST_F(WorkTreeTest, AddPathspecStagesDeletionOfRemovedDirectory) {
    write("dir/a.txt", "a");
    write("dir/b.txt", "b");
    ASSERT_EQ(add({"dir"}).exitCode, 0);
    fs::remove_all(work() / "dir");
    Result result = add({"dir"});
    EXPECT_EQ(result.exitCode, 0) << result.err;
    EXPECT_TRUE(index().getEntries().empty());
}

TEST_F(WorkTreeTest, AddReplacesFileWithDirectory) {
    write("thing", "file");
    ASSERT_EQ(add({"thing"}).exitCode, 0);
    fs::remove(work() / "thing");
    write("thing/inner", "nested");
    Result result = add({"-v", "."});
    EXPECT_EQ(result.out, "remove 'thing'\nadd 'thing/inner'\n");
    EXPECT_FALSE(index().isStaged("thing"));
    EXPECT_TRUE(index().isStaged("thing/inner"));
}

TEST_F(WorkTreeTest, AddWithNoPathspecGivesHint) {
    Result result = add({});
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.err,
              "Nothing specified, nothing added.\n"
              "hint: Maybe you wanted to say 'git add .'?\n"
              "hint: Disable this message with \"git config set advice.addEmptyPathspec false\"\n");
}

TEST_F(WorkTreeTest, AddManyFilesWritesIndexOnce) {
    for (int i = 0; i < 300; i++) {
        write("many/file" + std::to_string(i) + ".txt", std::to_string(i));
    }
    auto start = std::chrono::steady_clock::now();
    ASSERT_EQ(add({"."}).exitCode, 0);
    auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_EQ(index().getEntries().size(), 300u);
    EXPECT_LT(std::chrono::duration_cast<std::chrono::seconds>(elapsed).count(), 10);
    EXPECT_FALSE(fs::exists(work() / ".git" / "index.lock"));
}

TEST_F(WorkTreeTest, AddFailsWhenIndexLocked) {
    write("a.txt", "a");
    std::ofstream(work() / ".git" / "index.lock") << "";
    Result result = add({"a.txt"});
    EXPECT_EQ(result.exitCode, 128);
    EXPECT_NE(result.err.find("index.lock': File exists."), std::string::npos);
}

TEST_F(WorkTreeTest, InteropGitStatusPorcelainAgreesWithGitty) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    write(".gitignore", "*.log\nbuild/\n");
    write("a.txt", "a");
    write("b.txt", "b");
    write("c.txt", "c");
    write("dir/d.txt", "d");
    write("dir/e.txt", "e");
    write(".hidden", "h");
    fs::create_symlink("a.txt", work() / "link");
    ASSERT_EQ(add({"."}).exitCode, 0);
    commitWithGit();

    write("a.txt", "a changed");
    fs::remove(work() / "b.txt");
    write("new.txt", "n");
    write("untracked/u.txt", "u");
    write("x.log", "x");
    write("build/o", "o");
    write("dir/d.txt", "d changed");
    ASSERT_EQ(add({"dir/d.txt", "new.txt"}).exitCode, 0);
    write("new.txt", "n changed");
    write("c.txt", "c");

    std::string gittyOutput = status({"--porcelain"}).out;
    EXPECT_EQ(git("status --porcelain"), gittyOutput);
    EXPECT_EQ(git("status --porcelain --ignored"), status({"--porcelain", "--ignored"}).out);
    EXPECT_EQ(git("status --porcelain -uall"), status({"--porcelain", "-uall"}).out);
    EXPECT_EQ(git("status"), status().out);
    EXPECT_EQ(git("status -s"), status({"-s"}).out);
}

TEST_F(WorkTreeTest, InteropGitLsFilesReadsGittyIndex) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    write("a.txt", "a");
    write("dir/b.sh", "#!/bin/sh\n");
    fs::permissions(work() / "dir/b.sh", fs::perms::owner_exec, fs::perm_options::add);
    fs::create_symlink("a.txt", work() / "link");
    ASSERT_EQ(add({"."}).exitCode, 0);

    std::string expected;
    Index current = index();
    for (const auto& [path, entry] : current.getEntries()) {
        char mode[16];
        std::snprintf(mode, sizeof(mode), "%06o", static_cast<unsigned>(entry.mode));
        expected += std::string(mode) + " " + entry.oid + " 0\t" + path + "\n";
    }
    int exitCode = 0;
    EXPECT_EQ(git("ls-files --stage", &exitCode), expected);
    EXPECT_EQ(exitCode, 0);
    EXPECT_NE(expected.find("100755"), std::string::npos);
    EXPECT_NE(expected.find("120000"), std::string::npos);
    EXPECT_EQ(git("diff-files --name-only"), "");
}

TEST_F(WorkTreeTest, InteropGittyReadsIndexWrittenByGit) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    write("a.txt", "a");
    write("b.txt", "b");
    git("add a.txt b.txt");
    commitWithGit();
    write("b.txt", "bb");
    write("c.txt", "c");
    git("add c.txt");
    EXPECT_EQ(status({"--porcelain"}).out, git("status --porcelain"));
}

TEST_F(WorkTreeTest, InteropLongStatusMatchesGitFromSubdirectory) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    write("top.txt", "t");
    write("sub/a.txt", "a");
    write("sub/new/n.txt", "n");
    write("other/o.txt", "o");
    ASSERT_EQ(add({"top.txt", "sub/a.txt"}).exitCode, 0);
    ScopedCwd inSub(work() / "sub");
    std::string gitOutput = repo.runGit("-C '" + (work() / "sub").string() + "' status");
    EXPECT_EQ(status().out, gitOutput);
    std::string gitShort = repo.runGit("-C '" + (work() / "sub").string() + "' status -s");
    EXPECT_EQ(status({"-s"}).out, gitShort);
}
