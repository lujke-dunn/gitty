#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/lock_file.h"
#include "core/refs.h"
#include <fstream>

namespace fs = std::filesystem;

namespace {
    std::string oid(char c) {
        return std::string(40, c);
    }
}

class RefsTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path gitDir;

    void SetUp() override {
        gitDir = repo.initGitDir();
    }

    void writePackedRefs(const std::string& content) {
        std::ofstream(gitDir / "packed-refs") << content;
    }
};

TEST_F(RefsTest, ReadsPackedRefsIncludingPeeledLines) {
    writePackedRefs(
        "# pack-refs with: peeled fully-peeled sorted \n" +
        oid('a') + " refs/heads/master\n" +
        oid('b') + " refs/tags/v1\n"
        "^" + oid('c') + "\n" +
        oid('d') + " refs/remotes/origin/main\n");
    Refs refs(gitDir);
    EXPECT_EQ(refs.resolve("refs/heads/master"), oid('a'));
    EXPECT_EQ(refs.getHeadCommit(), oid('a'));
    EXPECT_EQ(refs.resolve("refs/tags/v1"), oid('b'));
    EXPECT_EQ(refs.resolve("refs/remotes/origin/main"), oid('d'));
    EXPECT_TRUE(refs.branchExists("master"));
}

TEST_F(RefsTest, LooseRefOverridesPackedRef) {
    writePackedRefs(oid('a') + " refs/heads/master\n");
    std::ofstream(gitDir / "refs" / "heads" / "master") << oid('b') << "\n";
    EXPECT_EQ(Refs(gitDir).resolve("refs/heads/master"), oid('b'));
}

TEST_F(RefsTest, ResolvesSymbolicChains) {
    Refs refs(gitDir);
    refs.updateRef("refs/heads/main", oid('1'));
    refs.updateSymbolicRef("refs/remotes/origin/HEAD", "refs/heads/main");
    refs.updateSymbolicRef("HEAD", "refs/remotes/origin/HEAD");
    EXPECT_EQ(refs.resolveSymbolicChain("HEAD"), "refs/heads/main");
    EXPECT_EQ(refs.resolve("HEAD"), oid('1'));
    EXPECT_EQ(refs.readSymbolicRef("HEAD"), "refs/remotes/origin/HEAD");
}

TEST_F(RefsTest, UnbornBranchHasNoCommitButKnowsItsName) {
    Refs refs(gitDir);
    EXPECT_EQ(refs.getHeadCommit(), "");
    EXPECT_EQ(refs.getCurrentBranch(), "master");
    EXPECT_FALSE(refs.isDetachedHead());
    EXPECT_EQ(refs.resolveSymbolicChain("HEAD"), "refs/heads/master");
}

TEST_F(RefsTest, UpdateRefWritesLooseFileThroughLock) {
    Refs refs(gitDir);
    refs.updateRef("refs/heads/feature", oid('A'));
    EXPECT_EQ(repo.readFile(".git/refs/heads/feature"), oid('a') + "\n");
    EXPECT_FALSE(fs::exists(gitDir / "refs" / "heads" / "feature.lock"));
}

TEST_F(RefsTest, UpdateRefFailsWhenLocked) {
    Refs refs(gitDir);
    refs.updateRef("refs/heads/feature", oid('a'));
    std::ofstream(gitDir / "refs" / "heads" / "feature.lock") << "";
    EXPECT_THROW(refs.updateRef("refs/heads/feature", oid('b')), LockError);
    EXPECT_EQ(refs.resolve("refs/heads/feature"), oid('a'));
}

TEST_F(RefsTest, UpdateRefRejectsBadNamesAndOids) {
    Refs refs(gitDir);
    EXPECT_THROW(refs.updateRef("refs/heads/bad..name", oid('a')), RefError);
    EXPECT_THROW(refs.updateRef("config", oid('a')), RefError);
    EXPECT_THROW(refs.updateRef("refs/heads/ok", "not-an-oid"), RefError);
}

TEST_F(RefsTest, NestedAndDottedBranchesAreListedRecursively) {
    Refs refs(gitDir);
    refs.createBranch("master", oid('1'));
    refs.createBranch("feature/login.v2", oid('2'));
    refs.createBranch("feature/deep/nested", oid('3'));
    refs.createBranch("release-1.0", oid('4'));
    writePackedRefs(oid('5') + " refs/heads/packed/only\n" + oid('6') + " refs/tags/v1\n");

    auto branches = refs.list("refs/heads/");
    std::vector<std::string> names;
    for (const auto& ref : branches) names.push_back(ref.name);
    EXPECT_EQ(names, (std::vector<std::string>{
        "refs/heads/feature/deep/nested",
        "refs/heads/feature/login.v2",
        "refs/heads/master",
        "refs/heads/packed/only",
        "refs/heads/release-1.0"}));
    EXPECT_EQ(branches[1].oid, oid('2'));
    EXPECT_TRUE(refs.branchExists("feature/login.v2"));
    EXPECT_EQ(refs.getBranchCommit("packed/only"), oid('5'));
}

TEST_F(RefsTest, ListReportsSymbolicTargets) {
    Refs refs(gitDir);
    refs.updateRef("refs/remotes/origin/main", oid('1'));
    refs.updateSymbolicRef("refs/remotes/origin/HEAD", "refs/remotes/origin/main");
    auto remotes = refs.list("refs/remotes/");
    ASSERT_EQ(remotes.size(), 2u);
    EXPECT_EQ(remotes[0].name, "refs/remotes/origin/HEAD");
    EXPECT_EQ(remotes[0].symbolicTarget, "refs/remotes/origin/main");
    EXPECT_EQ(remotes[0].oid, oid('1'));
}

TEST_F(RefsTest, BranchNameValidationFollowsCheckRefFormat) {
    for (const std::string valid : {"master", "feature/x", "a.b", "release-1.0", "user/name/topic", "x@y", "v1.2.3"}) {
        EXPECT_TRUE(Refs::isValidBranchName(valid)) << valid;
    }
    for (const std::string invalid : {"", "-x", "HEAD", "a..b", ".hidden", "dir/.hidden", "foo.lock", "dir/foo.lock",
                                      "trailing.", "trailing/", "/leading", "dou//ble", "has space", "til~de",
                                      "car^et", "co:lon", "que?stion", "st*ar", "br[acket", "back\\slash",
                                      "at@{brace", "@", "ctrl\x01"}) {
        EXPECT_FALSE(Refs::isValidBranchName(invalid)) << invalid;
    }
}

TEST_F(RefsTest, CreateBranchErrorsMatchGit) {
    Refs refs(gitDir);
    refs.createBranch("topic", oid('1'));
    try {
        refs.createBranch("topic", oid('2'));
        FAIL();
    } catch (const RefError& error) {
        EXPECT_STREQ(error.what(), "a branch named 'topic' already exists");
    }
    try {
        refs.createBranch("a..b", oid('2'));
        FAIL();
    } catch (const RefError& error) {
        EXPECT_STREQ(error.what(), "'a..b' is not a valid branch name");
    }
}

TEST_F(RefsTest, DirectoryFileConflictsAreRejected) {
    Refs refs(gitDir);
    refs.createBranch("x/y", oid('1'));
    try {
        refs.createBranch("x", oid('2'));
        FAIL();
    } catch (const RefError& error) {
        EXPECT_STREQ(error.what(), "cannot lock ref 'refs/heads/x': 'refs/heads/x/y' exists; cannot create 'refs/heads/x'");
    }
    refs.createBranch("plain", oid('3'));
    EXPECT_THROW(refs.createBranch("plain/child", oid('4')), RefError);
}

TEST_F(RefsTest, DeleteRefRemovesLooseAndPackedCopiesAndEmptyDirectories) {
    Refs refs(gitDir);
    writePackedRefs(oid('1') + " refs/heads/team/topic\n" + oid('2') + " refs/heads/other\n");
    refs.updateRef("refs/heads/team/topic", oid('3'));

    refs.deleteBranch("team/topic");
    EXPECT_FALSE(refs.branchExists("team/topic"));
    EXPECT_FALSE(fs::exists(gitDir / "refs" / "heads" / "team"));
    EXPECT_TRUE(refs.branchExists("other"));
    EXPECT_EQ(repo.readFile(".git/packed-refs").find("team/topic"), std::string::npos);
    EXPECT_THROW(refs.deleteBranch("team/topic"), RefError);
}

TEST_F(RefsTest, AdvanceHeadMovesCurrentBranch) {
    Refs refs(gitDir);
    refs.createBranch("master", oid('1'));
    refs.createBranch("dev", oid('1'));
    refs.setHeadToBranch("dev");
    refs.advanceHead(oid('2'));
    EXPECT_EQ(refs.getBranchCommit("dev"), oid('2'));
    EXPECT_EQ(refs.getBranchCommit("master"), oid('1'));
    EXPECT_EQ(refs.getCurrentBranch(), "dev");
}

TEST_F(RefsTest, AdvanceHeadCreatesUnbornBranch) {
    Refs refs(gitDir);
    refs.setHeadToBranch("feature/new");
    refs.advanceHead(oid('7'));
    EXPECT_EQ(refs.getBranchCommit("feature/new"), oid('7'));
}

TEST_F(RefsTest, AdvanceHeadWhenDetachedMovesHeadOnly) {
    Refs refs(gitDir);
    refs.createBranch("master", oid('1'));
    refs.detachHead(oid('1'));
    EXPECT_TRUE(refs.isDetachedHead());
    EXPECT_EQ(refs.getCurrentBranch(), "");
    refs.advanceHead(oid('2'));
    EXPECT_EQ(refs.getHeadCommit(), oid('2'));
    EXPECT_EQ(refs.getBranchCommit("master"), oid('1'));
    EXPECT_EQ(repo.readFile(".git/HEAD"), oid('2') + "\n");
}

TEST_F(RefsTest, AdvanceHeadUpdatesPackedOnlyBranchAsLooseRef) {
    writePackedRefs(oid('1') + " refs/heads/master\n");
    Refs refs(gitDir);
    refs.advanceHead(oid('2'));
    EXPECT_EQ(refs.getHeadCommit(), oid('2'));
}
