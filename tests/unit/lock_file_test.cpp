#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/index.h"
#include "core/lock_file.h"
#include <fstream>

namespace fs = std::filesystem;

class LockFileTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path target;

    void SetUp() override {
        target = fs::path(repo.getPath()) / "file.txt";
    }

    fs::path lockPath() const {
        fs::path lock = target;
        lock += ".lock";
        return lock;
    }
};

TEST_F(LockFileTest, WriteFileAtomicallyCreatesTargetAndRemovesLock) {
    writeFileAtomically(target, "content\n");
    EXPECT_EQ(repo.readFile("file.txt"), "content\n");
    EXPECT_FALSE(fs::exists(lockPath()));
}

TEST_F(LockFileTest, WriteFileAtomicallyReplacesExistingContent) {
    repo.writeFile("file.txt", "old");
    writeFileAtomically(target, "new");
    EXPECT_EQ(repo.readFile("file.txt"), "new");
}

TEST_F(LockFileTest, ExistingLockCausesCleanFailureAndKeepsOriginal) {
    repo.writeFile("file.txt", "original");
    std::ofstream(lockPath()) << "held by someone else";

    try {
        writeFileAtomically(target, "clobber");
        FAIL() << "expected LockError";
    } catch (const LockError& error) {
        std::string expected = "Unable to create '" + lockPath().string() + "': File exists.";
        EXPECT_EQ(std::string(error.what()), expected);
    }

    EXPECT_EQ(repo.readFile("file.txt"), "original");
    EXPECT_EQ(repo.readFile("file.txt.lock"), "held by someone else");
}

TEST_F(LockFileTest, SecondLockOnSameFileFailsWhileFirstIsHeld) {
    LockFile first(target);
    EXPECT_THROW(LockFile second(target), LockError);
    first.rollback();
    EXPECT_NO_THROW(LockFile third(target));
}

TEST_F(LockFileTest, DestructorWithoutCommitRollsBack) {
    repo.writeFile("file.txt", "keep");
    {
        LockFile lock(target);
        lock.write("discarded");
        EXPECT_TRUE(fs::exists(lockPath()));
    }
    EXPECT_FALSE(fs::exists(lockPath()));
    EXPECT_EQ(repo.readFile("file.txt"), "keep");
}

TEST_F(LockFileTest, CommitIsVisibleOnlyAfterCommit) {
    repo.writeFile("file.txt", "before");
    LockFile lock(target);
    lock.write("after");
    EXPECT_EQ(repo.readFile("file.txt"), "before");
    lock.commit();
    EXPECT_EQ(repo.readFile("file.txt"), "after");
    EXPECT_FALSE(lock.isHeld());
}

TEST_F(LockFileTest, CreatesMissingParentDirectories) {
    fs::path nested = fs::path(repo.getPath()) / "a" / "b" / "c";
    writeFileAtomically(nested, "deep");
    EXPECT_EQ(repo.readFile("a/b/c"), "deep");
}

TEST_F(LockFileTest, IndexWriteFailsWhenIndexIsLocked) {
    fs::path gitDir = repo.initGitDir();
    repo.writeFile("tracked.txt", "x");
    std::ofstream(gitDir / "index.lock") << "";

    Index index(gitDir);
    EXPECT_THROW(index.add("tracked.txt", std::string(40, 'a'), 0100644), LockError);
    EXPECT_FALSE(fs::exists(gitDir / "index"));
}
