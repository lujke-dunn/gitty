#include <gtest/gtest.h>
#include "test_repo.h"
#include "commands/status_command.h"
#include "core/repository.h"
#include <fstream>

namespace fs = std::filesystem;

class RepositoryTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path root;
    std::unique_ptr<ScopedEnv> ceiling;

    void SetUp() override {
        root = repo.getPath();
        ceiling = std::make_unique<ScopedEnv>("GIT_CEILING_DIRECTORIES", root.parent_path().string());
    }
};

TEST_F(RepositoryTest, DiscoversFromWorkTreeRoot) {
    repo.initGitDir();
    auto found = Repository::discover(root);
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->getWorkTree(), root);
    EXPECT_EQ(found->getGitDir(), root / ".git");
    EXPECT_EQ(found->getObjectsDir(), root / ".git" / "objects");
}

TEST_F(RepositoryTest, DiscoversFromNestedSubdirectory) {
    repo.initGitDir();
    fs::create_directories(root / "a" / "b" / "c");
    auto found = Repository::discover(root / "a" / "b" / "c");
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->getWorkTree(), root);
}

TEST_F(RepositoryTest, OutsideRepositoryReturnsNothing) {
    EXPECT_FALSE(Repository::discover(root).has_value());
    try {
        Repository::discoverOrThrow(root);
        FAIL() << "expected NotARepositoryError";
    } catch (const NotARepositoryError& error) {
        EXPECT_STREQ(error.what(), "not a git repository (or any of the parent directories): .git");
    }
}

TEST_F(RepositoryTest, IncompleteDotGitIsNotARepository) {
    fs::create_directories(root / ".git" / "objects");
    EXPECT_FALSE(Repository::discover(root).has_value());
}

TEST_F(RepositoryTest, CeilingDirectoryStopsTheSearch) {
    repo.initGitDir();
    fs::create_directories(root / "inner");
    ScopedEnv innerCeiling("GIT_CEILING_DIRECTORIES", root.string());
    EXPECT_FALSE(Repository::discover(root / "inner").has_value());
    EXPECT_TRUE(Repository::discover(root).has_value());
}

TEST_F(RepositoryTest, FollowsGitFile) {
    fs::path realGitDir = root / "elsewhere.git";
    fs::create_directories(realGitDir / "objects");
    fs::create_directories(realGitDir / "refs");
    std::ofstream(realGitDir / "HEAD") << "ref: refs/heads/master\n";
    fs::create_directories(root / "work");
    std::ofstream(root / "work" / ".git") << "gitdir: ../elsewhere.git\n";

    auto found = Repository::discover(root / "work");
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->getWorkTree(), root / "work");
    EXPECT_EQ(found->getGitDir(), realGitDir);
}

TEST_F(RepositoryTest, ToRepoRelativeConvertsPathsRelativeToCwd) {
    repo.initGitDir();
    fs::create_directories(root / "src" / "lib");
    Repository repository = Repository::discoverOrThrow(root);

    EXPECT_EQ(repository.toRepoRelative("file.txt", root / "src"), "src/file.txt");
    EXPECT_EQ(repository.toRepoRelative("../top.txt", root / "src"), "top.txt");
    EXPECT_EQ(repository.toRepoRelative("lib/../x.c", root / "src"), "src/x.c");
    EXPECT_EQ(repository.toRepoRelative(".", root / "src"), "src");
    EXPECT_EQ(repository.toRepoRelative("lib/", root / "src"), "src/lib");
    EXPECT_EQ(repository.toRepoRelative(".", root), "");
    EXPECT_EQ(repository.toRepoRelative("..", root / "src"), "");
    EXPECT_EQ(repository.toRepoRelative((root / "src" / "a.c").string(), root), "src/a.c");
}

TEST_F(RepositoryTest, ToRepoRelativeRejectsPathsOutsideTheWorkTree) {
    repo.initGitDir();
    Repository repository = Repository::discoverOrThrow(root);
    try {
        repository.toRepoRelative("../outside.txt", root);
        FAIL() << "expected PathOutsideRepositoryError";
    } catch (const PathOutsideRepositoryError& error) {
        std::string expected = "../outside.txt: '../outside.txt' is outside repository at '" + root.string() + "'";
        EXPECT_EQ(std::string(error.what()), expected);
    }
    EXPECT_THROW(repository.toRepoRelative("/etc/passwd", root), PathOutsideRepositoryError);
}

TEST_F(RepositoryTest, CommandOutsideRepositoryFailsWithGitMessage) {
    ScopedCwd cwd(root);
    StatusCommand status;
    testing::internal::CaptureStderr();
    int exitCode = runCommand(status, {"status"});
    std::string errors = testing::internal::GetCapturedStderr();
    EXPECT_EQ(exitCode, 128);
    EXPECT_EQ(errors, "fatal: not a git repository (or any of the parent directories): .git\n");
}
