#include <gtest/gtest.h>
#include "cli_helper.h"
#include "core/config.h"
#include "core/refs.h"
#include <fstream>

namespace fs = std::filesystem;

namespace {
    const std::string kOid = "1111111111111111111111111111111111111111";
}

class RemoteCommandTest : public ::testing::Test {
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

    std::string config() {
        return readText(root / ".git" / "config");
    }

    Refs refs() {
        return Refs(root / ".git");
    }
};

TEST_F(RemoteCommandTest, ListIsEmptyWithoutRemotes) {
    CliResult result = runGitty({"remote"});
    EXPECT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "");
}

TEST_F(RemoteCommandTest, AddWritesUrlAndDefaultRefspec) {
    EXPECT_EQ(runGitty({"remote", "add", "origin", "https://example.com/a.git"}).code, 0);
    EXPECT_NE(config().find("[remote \"origin\"]\n\turl = https://example.com/a.git\n"
                            "\tfetch = +refs/heads/*:refs/remotes/origin/*\n"),
              std::string::npos);
    EXPECT_EQ(runGitty({"remote"}).out, "origin\n");
}

TEST_F(RemoteCommandTest, AddRejectsDuplicatesAndInvalidNames) {
    runGitty({"remote", "add", "origin", "https://example.com/a.git"});
    CliResult duplicate = runGitty({"remote", "add", "origin", "https://other"});
    EXPECT_EQ(duplicate.code, 3);
    EXPECT_EQ(duplicate.err, "error: remote origin already exists.\n");

    CliResult invalid = runGitty({"remote", "add", "bad name", "x"});
    EXPECT_EQ(invalid.code, 128);
    EXPECT_EQ(invalid.err, "fatal: 'bad name' is not a valid remote name\n");
    EXPECT_EQ(runGitty({"remote", "add", "a..b", "x"}).code, 128);
}

TEST_F(RemoteCommandTest, AddWithTrackMasterAndTags) {
    EXPECT_EQ(runGitty({"remote", "add", "-t", "main", "-t", "dev", "-m", "main", "--no-tags", "up",
                        "git@github.com:me/x.git"}).code, 0);
    EXPECT_NE(config().find("\tfetch = +refs/heads/main:refs/remotes/up/main\n"
                            "\tfetch = +refs/heads/dev:refs/remotes/up/dev\n"
                            "\ttagOpt = --no-tags\n"),
              std::string::npos);
    EXPECT_EQ(readText(root / ".git" / "refs" / "remotes" / "up" / "HEAD"), "ref: refs/remotes/up/main\n");
}

TEST_F(RemoteCommandTest, AddWithFetchReportsFetchFailureButKeepsRemote) {
    CliResult result = runGitty({"remote", "add", "-f", "origin", (root / "missing").string()});
    EXPECT_EQ(result.code, 1);
    EXPECT_NE(result.err.find("error: Could not fetch origin\n"), std::string::npos);
    EXPECT_EQ(runGitty({"remote"}).out, "origin\n");
}

TEST_F(RemoteCommandTest, AddWithoutArgumentsPrintsSubcommandUsage) {
    CliResult result = runGitty({"remote", "add"});
    EXPECT_EQ(result.code, 129);
    EXPECT_EQ(result.err.rfind("usage: gitty remote add [<options>] <name> <url>\n", 0), 0u);
}

TEST_F(RemoteCommandTest, VerboseListsFetchAndPushUrls) {
    runGitty({"remote", "add", "origin", "https://example.com/a.git"});
    runGitty({"remote", "add", "up", "git@github.com:me/x.git"});
    runGitty({"remote", "set-url", "--push", "origin", "ssh://push/x"});
    CliResult result = runGitty({"remote", "-v"});
    EXPECT_EQ(result.out, "origin\thttps://example.com/a.git (fetch)\n"
                          "origin\tssh://push/x (push)\n"
                          "up\tgit@github.com:me/x.git (fetch)\n"
                          "up\tgit@github.com:me/x.git (push)\n");
}

TEST_F(RemoteCommandTest, UnknownSubcommandIsUsageError) {
    CliResult result = runGitty({"remote", "bogus"});
    EXPECT_EQ(result.code, 129);
    EXPECT_EQ(result.err.rfind("error: unknown subcommand: `bogus'\nusage: gitty remote [-v | --verbose]\n", 0), 0u);
}

TEST_F(RemoteCommandTest, RemoveDeletesConfigTrackingRefsAndBranchSettings) {
    runGitty({"remote", "add", "origin", "https://example.com/a.git"});
    runGitty({"remote", "add", "keep", "https://example.com/k.git"});
    runGitty({"config", "branch.master.remote", "origin"});
    runGitty({"config", "branch.master.merge", "refs/heads/master"});
    runGitty({"config", "branch.other.remote", "keep"});
    refs().updateRef("refs/remotes/origin/master", kOid);
    refs().updateSymbolicRef("refs/remotes/origin/HEAD", "refs/remotes/origin/master");
    refs().updateRef("refs/remotes/keep/master", kOid);

    EXPECT_EQ(runGitty({"remote", "rm", "origin"}).code, 0);
    EXPECT_EQ(config().find("origin"), std::string::npos);
    EXPECT_EQ(config().find("[branch \"master\"]"), std::string::npos);
    EXPECT_NE(config().find("[branch \"other\"]\n\tremote = keep\n"), std::string::npos);
    EXPECT_FALSE(fs::exists(root / ".git" / "refs" / "remotes" / "origin"));
    EXPECT_TRUE(refs().exists("refs/remotes/keep/master"));
    EXPECT_EQ(runGitty({"remote"}).out, "keep\n");
}

TEST_F(RemoteCommandTest, RemoveMissingRemote) {
    CliResult result = runGitty({"remote", "remove", "nope"});
    EXPECT_EQ(result.code, 2);
    EXPECT_EQ(result.err, "error: No such remote: 'nope'\n");
}

TEST_F(RemoteCommandTest, RenameMovesConfigRefsAndBranchSettings) {
    runGitty({"remote", "add", "origin", "https://example.com/a.git"});
    runGitty({"config", "branch.master.remote", "origin"});
    runGitty({"config", "branch.master.merge", "refs/heads/master"});
    refs().updateRef("refs/remotes/origin/master", kOid);
    refs().updateSymbolicRef("refs/remotes/origin/HEAD", "refs/remotes/origin/master");

    EXPECT_EQ(runGitty({"remote", "rename", "origin", "upstream"}).code, 0);
    EXPECT_NE(config().find("[remote \"upstream\"]\n\turl = https://example.com/a.git\n"
                            "\tfetch = +refs/heads/*:refs/remotes/upstream/*\n"),
              std::string::npos);
    EXPECT_EQ(runGitty({"config", "branch.master.remote"}).out, "upstream\n");
    EXPECT_EQ(refs().resolve("refs/remotes/upstream/master"), kOid);
    EXPECT_EQ(refs().readSymbolicRef("refs/remotes/upstream/HEAD"), "refs/remotes/upstream/master");
    EXPECT_FALSE(refs().exists("refs/remotes/origin/master"));
    EXPECT_FALSE(fs::exists(root / ".git" / "refs" / "remotes" / "origin"));
}

TEST_F(RemoteCommandTest, RenameErrors) {
    runGitty({"remote", "add", "origin", "https://a"});
    runGitty({"remote", "add", "up", "https://b"});

    CliResult missing = runGitty({"remote", "rename", "nope", "x"});
    EXPECT_EQ(missing.code, 2);
    EXPECT_EQ(missing.err, "error: No such remote: 'nope'\n");

    CliResult exists = runGitty({"remote", "rename", "origin", "up"});
    EXPECT_EQ(exists.code, 3);
    EXPECT_EQ(exists.err, "error: remote up already exists.\n");

    CliResult invalid = runGitty({"remote", "rename", "origin", "bad name"});
    EXPECT_EQ(invalid.code, 128);
    EXPECT_EQ(invalid.err, "fatal: 'bad name' is not a valid remote name\n");

    EXPECT_EQ(runGitty({"remote", "rename", "origin"}).code, 129);
}

TEST_F(RemoteCommandTest, SetUrlVariants) {
    runGitty({"remote", "add", "origin", "https://example.com/a.git"});
    EXPECT_EQ(runGitty({"remote", "set-url", "origin", "https://example.com/b.git"}).code, 0);
    EXPECT_EQ(runGitty({"remote", "get-url", "origin"}).out, "https://example.com/b.git\n");

    EXPECT_EQ(runGitty({"remote", "set-url", "--add", "origin", "https://mirror/b.git"}).code, 0);
    EXPECT_EQ(runGitty({"remote", "get-url", "--all", "origin"}).out,
              "https://example.com/b.git\nhttps://mirror/b.git\n");

    EXPECT_EQ(runGitty({"remote", "set-url", "origin", "https://new/c.git", "mirror"}).code, 0);
    EXPECT_EQ(runGitty({"remote", "get-url", "--all", "origin"}).out,
              "https://example.com/b.git\nhttps://new/c.git\n");

    EXPECT_EQ(runGitty({"remote", "set-url", "--delete", "origin", "new"}).code, 0);
    EXPECT_EQ(runGitty({"remote", "get-url", "--all", "origin"}).out, "https://example.com/b.git\n");

    CliResult all = runGitty({"remote", "set-url", "--delete", "origin", "example"});
    EXPECT_EQ(all.code, 128);
    EXPECT_EQ(all.err, "fatal: Will not delete all non-push URLs\n");

    CliResult nomatch = runGitty({"remote", "set-url", "--delete", "origin", "zzz"});
    EXPECT_EQ(nomatch.code, 128);
    EXPECT_EQ(nomatch.err, "fatal: could not unset 'remote.origin.url'\n");

    CliResult noUrl = runGitty({"remote", "set-url", "origin", "x", "zzz"});
    EXPECT_EQ(noUrl.code, 128);
    EXPECT_EQ(noUrl.err, "fatal: No such URL found: zzz\n");

    CliResult missing = runGitty({"remote", "set-url", "nope", "x"});
    EXPECT_EQ(missing.code, 2);
    EXPECT_EQ(missing.err, "error: No such remote 'nope'\n");
}

TEST_F(RemoteCommandTest, GetUrlPushFallsBackToFetchUrl) {
    runGitty({"remote", "add", "origin", "https://example.com/a.git"});
    EXPECT_EQ(runGitty({"remote", "get-url", "--push", "origin"}).out, "https://example.com/a.git\n");
    runGitty({"remote", "set-url", "--push", "origin", "ssh://push/a"});
    EXPECT_EQ(runGitty({"remote", "get-url", "--push", "origin"}).out, "ssh://push/a\n");

    CliResult missing = runGitty({"remote", "get-url", "nope"});
    EXPECT_EQ(missing.code, 2);
    EXPECT_EQ(missing.err, "error: No such remote 'nope'\n");
}

TEST_F(RemoteCommandTest, InsteadOfRewritesDisplayedUrls) {
    runGitty({"config", "url.https://github.com/.insteadOf", "gh:"});
    runGitty({"config", "url.ssh://git@github.com/.pushInsteadOf", "gh:"});
    runGitty({"remote", "add", "o", "gh:me/x"});
    EXPECT_EQ(runGitty({"remote", "-v"}).out, "o\thttps://github.com/me/x (fetch)\n"
                                             "o\tssh://git@github.com/me/x (push)\n");
    EXPECT_EQ(runGitty({"remote", "get-url", "o"}).out, "https://github.com/me/x\n");
}

TEST_F(RemoteCommandTest, ShowOfflineFormat) {
    runGitty({"remote", "add", "origin", "https://example.com/a.git"});
    runGitty({"remote", "set-url", "--push", "origin", "ssh://push/x"});
    runGitty({"config", "branch.master.remote", "origin"});
    runGitty({"config", "branch.master.merge", "refs/heads/master"});
    runGitty({"config", "branch.longername.remote", "origin"});
    runGitty({"config", "branch.longername.merge", "refs/heads/dev"});
    runGitty({"config", "branch.longername.rebase", "true"});
    runGitty({"config", "--add", "remote.origin.push", "refs/heads/master:refs/heads/main"});
    runGitty({"config", "--add", "remote.origin.push", "+refs/heads/x:refs/heads/y"});
    refs().updateRef("refs/remotes/origin/master", kOid);
    refs().updateSymbolicRef("refs/remotes/origin/HEAD", "refs/remotes/origin/master");

    CliResult result = runGitty({"remote", "show", "-n", "origin"});
    EXPECT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "* remote origin\n"
                          "  Fetch URL: https://example.com/a.git\n"
                          "  Push  URL: ssh://push/x\n"
                          "  HEAD branch: (not queried)\n"
                          "  Remote branches: (status not queried)\n"
                          "    HEAD\n"
                          "    master\n"
                          "  Local branches configured for 'git pull':\n"
                          "    longername rebases onto remote dev\n"
                          "    master      merges with remote master\n"
                          "  Local refs configured for 'git push' (status not queried):\n"
                          "    refs/heads/master pushes to refs/heads/main\n"
                          "    refs/heads/x      forces to refs/heads/y\n");
}

TEST_F(RemoteCommandTest, ShowWithoutTrackingRefsOrBranches) {
    runGitty({"remote", "add", "up", "git@github.com:me/x.git"});
    EXPECT_EQ(runGitty({"remote", "show", "-n", "up"}).out,
              "* remote up\n"
              "  Fetch URL: git@github.com:me/x.git\n"
              "  Push  URL: git@github.com:me/x.git\n"
              "  HEAD branch: (not queried)\n"
              "  Local ref configured for 'git push' (status not queried):\n"
              "    (matching) pushes to (matching)\n");
}

TEST_F(RemoteCommandTest, WorksWhenRepositoryConfigIsMissing) {
    fs::remove(root / ".git" / "config");
    EXPECT_EQ(runGitty({"remote"}).code, 0);
    EXPECT_EQ(runGitty({"remote", "add", "origin", "https://a"}).code, 0);
    EXPECT_EQ(runGitty({"remote", "-v"}).out, "origin\thttps://a (fetch)\norigin\thttps://a (push)\n");
}

TEST_F(RemoteCommandTest, RealGitReadsGittyRemotes) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    runGitty({"remote", "add", "origin", "https://example.com/a.git"});
    runGitty({"remote", "add", "-t", "main", "up", "git@github.com:me/x.git"});
    runGitty({"remote", "set-url", "--push", "origin", "ssh://push/x"});
    runGitty({"remote", "rename", "up", "upstream"});
    int code = 0;
    std::string output = repo.runGit("remote -v", &code);
    EXPECT_EQ(code, 0);
    EXPECT_EQ(output, runGitty({"remote", "-v"}).out);
    EXPECT_EQ(repo.runGit("config --get-all remote.upstream.fetch"), "+refs/heads/main:refs/remotes/upstream/main\n");
}

TEST_F(RemoteCommandTest, GittyReadsRemotesWrittenByRealGit) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
    repo.runGit("remote add origin https://example.com/a.git");
    repo.runGit("remote set-url --add --push origin ssh://p1");
    repo.runGit("remote set-url --add --push origin ssh://p2");
    EXPECT_EQ(runGitty({"remote", "-v"}).out, repo.runGit("remote -v"));
    EXPECT_EQ(runGitty({"remote", "show", "-n", "origin"}).out, repo.runGit("remote show -n origin"));
}
