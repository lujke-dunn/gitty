#include <gtest/gtest.h>
#include "test_repo.h"
#include "commands/push_command.h"
#include "core/config.h"
#include "core/refs.h"
#include <csignal>
#include <fstream>
#include <set>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {
  enum class TransportKind { LocalPath, FileUrl, Http };

  bool python3Available() {
    return std::system("python3 --version > /dev/null 2>&1") == 0;
  }

  std::string trim(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
    return text;
  }

  class LocalHttpServer {
    private:
      pid_t pid = -1;
      int port = 0;

    public:
      LocalHttpServer(const fs::path& projectRoot, const std::vector<std::string>& extraArguments) {
        int pipeFds[2];
        if (pipe(pipeFds) != 0) {
          throw std::runtime_error("pipe failed");
        }
        std::vector<std::string> arguments{"python3", GITTY_TEST_SUPPORT_DIR "/git_http_server.py", projectRoot.string()};
        arguments.insert(arguments.end(), extraArguments.begin(), extraArguments.end());
        std::vector<char*> argv;
        for (auto& argument : arguments) argv.push_back(argument.data());
        argv.push_back(nullptr);

        pid = fork();
        if (pid == 0) {
          dup2(pipeFds[1], STDOUT_FILENO);
          close(pipeFds[0]);
          close(pipeFds[1]);
          execvp(argv[0], argv.data());
          _exit(127);
        }
        close(pipeFds[1]);
        std::string line;
        char c;
        while (read(pipeFds[0], &c, 1) == 1 && c != '\n') {
          line.push_back(c);
        }
        close(pipeFds[0]);
        if (line.empty()) {
          throw std::runtime_error("test HTTP server failed to start");
        }
        port = std::stoi(line);
      }

      ~LocalHttpServer() {
        if (pid > 0) {
          kill(pid, SIGTERM);
          int status = 0;
          waitpid(pid, &status, 0);
        }
      }

      std::string url(const std::string& path) const {
        return "http://127.0.0.1:" + std::to_string(port) + path;
      }
  };
}

class PushTest : public ::testing::TestWithParam<TransportKind> {
  protected:
    TestRepo repo;
    fs::path root;
    fs::path work;
    fs::path remote;
    std::vector<std::unique_ptr<ScopedEnv>> environment;
    std::unique_ptr<LocalHttpServer> server;
    std::string remoteUrl;
    std::string out;
    std::string err;

    void SetUp() override {
      if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
      if (GetParam() == TransportKind::Http && !python3Available()) GTEST_SKIP() << "python3 not available";

      root = repo.getPath();
      work = root / "work";
      remote = root / "srv" / "remote.git";
      fs::create_directories(root / "home");
      fs::create_directories(root / "srv");

      setEnv("HOME", (root / "home").string());
      setEnv("GIT_CONFIG_NOSYSTEM", "1");
      setEnv("GIT_CONFIG_GLOBAL", (root / "home" / ".gitconfig").string());
      setEnv("GIT_CEILING_DIRECTORIES", root.string());
      setEnv("GIT_AUTHOR_NAME", "Test User");
      setEnv("GIT_AUTHOR_EMAIL", "test@example.com");
      setEnv("GIT_COMMITTER_NAME", "Test User");
      setEnv("GIT_COMMITTER_EMAIL", "test@example.com");
      setEnv("GIT_TERMINAL_PROMPT", "0");
      setEnv("GIT_ASKPASS", std::nullopt);
      setEnv("SSH_ASKPASS", std::nullopt);
      setEnv("GITHUB_TOKEN", std::nullopt);
      setEnv("GIT_DIR", std::nullopt);

      git("init -q --bare -b main srv/remote.git");
      git("--git-dir=srv/remote.git config receive.unpackLimit 1");
      git("init -q -b main work");

      switch (GetParam()) {
        case TransportKind::LocalPath:
          remoteUrl = "../srv/remote.git";
          break;
        case TransportKind::FileUrl:
          remoteUrl = "file://" + remote.string();
          break;
        case TransportKind::Http:
          startServer({});
          remoteUrl = server->url("/remote.git");
          break;
      }
      inWork("remote add origin '" + remoteUrl + "'");
    }

    void setEnv(const std::string& name, const std::optional<std::string>& value) {
      environment.push_back(std::make_unique<ScopedEnv>(name, value));
    }

    void startServer(const std::vector<std::string>& arguments) {
      server.reset();
      server = std::make_unique<LocalHttpServer>(root / "srv", arguments);
    }

    std::string git(const std::string& arguments, int expectedExit = 0) {
      int exitCode = 0;
      std::string output = repo.runGit(arguments, &exitCode);
      EXPECT_EQ(exitCode, expectedExit) << "git " << arguments << "\n" << output;
      return output;
    }

    std::string inWork(const std::string& arguments) {
      return git("-C work " + arguments);
    }

    std::string inRemote(const std::string& arguments, int expectedExit = 0) {
      return git("--git-dir=srv/remote.git " + arguments, expectedExit);
    }

    void commitFile(const std::string& path, const std::string& content, const std::string& message) {
      repo.writeFile("work/" + path, content);
      inWork("add " + path);
      inWork("commit -q -m '" + message + "'");
    }

    std::string localRev(const std::string& revision) {
      return trim(inWork("rev-parse " + revision));
    }

    std::string remoteRev(const std::string& revision, int expectedExit = 0) {
      return trim(inRemote("rev-parse --verify -q " + revision, expectedExit));
    }

    int push(std::vector<std::string> arguments) {
      ScopedCwd cwd(work);
      arguments.insert(arguments.begin(), "push");
      PushCommand command;
      testing::internal::CaptureStdout();
      testing::internal::CaptureStderr();
      int result = runCommand(command, arguments);
      err = testing::internal::GetCapturedStderr();
      out = testing::internal::GetCapturedStdout();
      return result;
    }

    std::set<fs::path> remotePackIndexes() {
      std::set<fs::path> indexes;
      fs::path packDir = remote / "objects" / "pack";
      if (fs::exists(packDir)) {
        for (const auto& entry : fs::directory_iterator(packDir)) {
          if (entry.path().extension() == ".idx") indexes.insert(entry.path());
        }
      }
      return indexes;
    }

    size_t objectsInIndex(const fs::path& index) {
      std::string listing = git("show-index < '" + index.string() + "'");
      return static_cast<size_t>(std::count(listing.begin(), listing.end(), '\n'));
    }

    void expectRemoteHealthy() {
      std::string output = inRemote("fsck --no-dangling");
      EXPECT_EQ(output.find("error"), std::string::npos) << output;
      EXPECT_EQ(output.find("missing"), std::string::npos) << output;
    }

    void writeHook(const std::string& name, const std::string& body) {
      fs::path hook = remote / "hooks" / name;
      fs::create_directories(hook.parent_path());
      std::ofstream(hook) << "#!/bin/sh\n" << body;
      fs::permissions(hook, fs::perms::owner_all);
    }

    std::string displayUrl() const {
      return remoteUrl;
    }
};

TEST_P(PushTest, FirstPushOfNewBranchWithUpstream) {
  commitFile("a.txt", "alpha\n", "first");

  ASSERT_EQ(push({"-u", "origin", "main"}), 0) << err;
  EXPECT_NE(err.find("To " + displayUrl() + "\n"), std::string::npos) << err;
  EXPECT_NE(err.find(" * [new branch]      main -> main\n"), std::string::npos) << err;
  EXPECT_NE(out.find("branch 'main' set up to track 'origin/main'."), std::string::npos) << out;

  EXPECT_EQ(remoteRev("refs/heads/main"), localRev("HEAD"));
  EXPECT_EQ(localRev("refs/remotes/origin/main"), localRev("HEAD"));
  EXPECT_EQ(trim(inWork("config branch.main.remote")), "origin");
  EXPECT_EQ(trim(inWork("config branch.main.merge")), "refs/heads/main");
  EXPECT_NE(inRemote("log --format=%s main").find("first"), std::string::npos);
  expectRemoteHealthy();
}

TEST_P(PushTest, FastForwardSendsOnlyNewObjects) {
  commitFile("a.txt", "alpha\n", "first");
  commitFile("dir/b.txt", "beta\n", "second");
  ASSERT_EQ(push({"-u", "origin", "main"}), 0) << err;
  std::string before = localRev("HEAD");

  auto packsBefore = remotePackIndexes();
  commitFile("dir/b.txt", "beta changed\n", "third");
  ASSERT_EQ(push({}), 0) << err;

  std::string after = localRev("HEAD");
  EXPECT_NE(err.find("   " + before.substr(0, 7) + ".." + after.substr(0, 7) + "  main -> main\n"), std::string::npos) << err;
  EXPECT_EQ(remoteRev("main"), after);

  std::vector<fs::path> newPacks;
  for (const auto& index : remotePackIndexes()) {
    if (!packsBefore.count(index)) newPacks.push_back(index);
  }
  ASSERT_EQ(newPacks.size(), 1u);
  EXPECT_EQ(objectsInIndex(newPacks[0]), 4u);
  expectRemoteHealthy();
}

TEST_P(PushTest, NonFastForwardIsRejectedUntilForced) {
  commitFile("a.txt", "alpha\n", "first");
  commitFile("a.txt", "alpha 2\n", "second");
  ASSERT_EQ(push({"-u", "origin", "main"}), 0) << err;
  std::string original = localRev("HEAD");

  inWork("reset -q --hard HEAD~1");
  commitFile("a.txt", "diverged\n", "diverged");

  EXPECT_EQ(push({}), 1);
  EXPECT_NE(err.find(" ! [rejected]        main -> main (non-fast-forward)\n"), std::string::npos) << err;
  EXPECT_NE(err.find("error: failed to push some refs to '" + displayUrl() + "'"), std::string::npos) << err;
  EXPECT_NE(err.find("hint: Updates were rejected because the tip of your current branch is behind"), std::string::npos);
  EXPECT_EQ(remoteRev("main"), original);
  EXPECT_EQ(localRev("refs/remotes/origin/main"), original);

  ASSERT_EQ(push({"--force"}), 0) << err;
  std::string forced = localRev("HEAD");
  EXPECT_NE(err.find(" + " + original.substr(0, 7) + "..." + forced.substr(0, 7) + " main -> main (forced update)\n"),
            std::string::npos) << err;
  EXPECT_EQ(remoteRev("main"), forced);
  EXPECT_EQ(localRev("refs/remotes/origin/main"), forced);
  expectRemoteHealthy();
}

TEST_P(PushTest, PlusRefspecForcesSingleRef) {
  commitFile("a.txt", "alpha\n", "first");
  commitFile("a.txt", "alpha 2\n", "second");
  ASSERT_EQ(push({"origin", "main"}), 0) << err;
  inWork("reset -q --hard HEAD~1");

  EXPECT_EQ(push({"origin", "main:main"}), 1);
  ASSERT_EQ(push({"origin", "+main:main"}), 0) << err;
  EXPECT_NE(err.find("(forced update)"), std::string::npos) << err;
  EXPECT_EQ(remoteRev("main"), localRev("HEAD"));
}

TEST_P(PushTest, RemoteWorkUnknownLocallyRequiresFetchFirst) {
  commitFile("a.txt", "alpha\n", "first");
  ASSERT_EQ(push({"-u", "origin", "main"}), 0) << err;

  git("clone -q srv/remote.git other");
  repo.writeFile("other/c.txt", "from elsewhere\n");
  git("-C other add c.txt");
  git("-C other commit -q -m elsewhere");
  git("-C other push -q origin main");
  std::string theirs = remoteRev("main");

  commitFile("a.txt", "mine\n", "mine");
  EXPECT_EQ(push({}), 1);
  EXPECT_NE(err.find(" ! [rejected]        main -> main (fetch first)\n"), std::string::npos) << err;
  EXPECT_NE(err.find("hint: Updates were rejected because the remote contains work that you do not"), std::string::npos);
  EXPECT_EQ(remoteRev("main"), theirs);
}

TEST_P(PushTest, DeletesRemoteBranches) {
  commitFile("a.txt", "alpha\n", "first");
  inWork("branch feature");
  inWork("branch topic");
  ASSERT_EQ(push({"origin", "main", "feature", "topic"}), 0) << err;
  EXPECT_FALSE(remoteRev("feature").empty());
  EXPECT_FALSE(localRev("refs/remotes/origin/topic").empty());

  ASSERT_EQ(push({"--delete", "origin", "feature"}), 0) << err;
  EXPECT_NE(err.find(" - [deleted]         feature\n"), std::string::npos) << err;
  remoteRev("refs/heads/feature", 1);

  ASSERT_EQ(push({"origin", ":topic"}), 0) << err;
  remoteRev("refs/heads/topic", 1);
  EXPECT_FALSE(Refs(work / ".git").exists("refs/remotes/origin/topic"));

  EXPECT_EQ(push({"origin", ":missing"}), 1);
  EXPECT_NE(err.find("unable to delete 'missing': remote ref does not exist"), std::string::npos) << err;
  expectRemoteHealthy();
}

TEST_P(PushTest, PushesTagsAndRefusesToMoveThem) {
  commitFile("a.txt", "alpha\n", "first");
  inWork("tag -a v1 -m 'release one'");
  inWork("tag light");
  ASSERT_EQ(push({"origin", "main"}), 0) << err;

  ASSERT_EQ(push({"--tags", "origin"}), 0) << err;
  EXPECT_NE(err.find(" * [new tag]         v1 -> v1\n"), std::string::npos) << err;
  EXPECT_NE(err.find(" * [new tag]         light -> light\n"), std::string::npos) << err;
  EXPECT_EQ(remoteRev("refs/tags/v1"), localRev("refs/tags/v1"));
  EXPECT_EQ(trim(inRemote("cat-file -t refs/tags/v1")), "tag");
  expectRemoteHealthy();

  commitFile("a.txt", "beta\n", "second");
  inWork("tag -f light");
  EXPECT_EQ(push({"origin", "light"}), 1);
  EXPECT_NE(err.find(" ! [rejected]        light -> light (already exists)\n"), std::string::npos) << err;
  ASSERT_EQ(push({"-f", "origin", "light"}), 0) << err;
  EXPECT_EQ(remoteRev("refs/tags/light"), localRev("HEAD"));
  expectRemoteHealthy();
}

TEST_P(PushTest, MultipleRefspecsInOneRequest) {
  commitFile("a.txt", "alpha\n", "first");
  inWork("branch feature");
  ASSERT_EQ(push({"origin", "main", "feature:refs/heads/renamed", "HEAD:refs/heads/from-head"}), 0) << err;
  EXPECT_NE(err.find(" * [new branch]      feature -> renamed\n"), std::string::npos) << err;
  EXPECT_EQ(remoteRev("renamed"), localRev("feature"));
  EXPECT_EQ(remoteRev("from-head"), localRev("HEAD"));
  EXPECT_EQ(remoteRev("main"), localRev("HEAD"));
}

TEST_P(PushTest, PreReceiveRejectionIsReported) {
  commitFile("a.txt", "alpha\n", "first");
  writeHook("pre-receive", "echo 'policy says no'\nexit 1\n");

  EXPECT_EQ(push({"origin", "main"}), 1);
  EXPECT_NE(err.find("remote: policy says no"), std::string::npos) << err;
  EXPECT_NE(err.find(" ! [remote rejected] main -> main (pre-receive hook declined)\n"), std::string::npos) << err;
  remoteRev("refs/heads/main", 1);
  EXPECT_FALSE(Refs(work / ".git").exists("refs/remotes/origin/main"));
}

TEST_P(PushTest, DryRunChangesNothing) {
  commitFile("a.txt", "alpha\n", "first");
  ASSERT_EQ(push({"--dry-run", "-u", "origin", "main"}), 0) << err;
  EXPECT_NE(err.find(" * [new branch]      main -> main\n"), std::string::npos) << err;
  remoteRev("refs/heads/main", 1);
  EXPECT_FALSE(Refs(work / ".git").exists("refs/remotes/origin/main"));
  EXPECT_FALSE(Config::forRepository(work / ".git").get("branch.main.remote").has_value());
}

TEST_P(PushTest, UpToDateAndVerboseOutput) {
  commitFile("a.txt", "alpha\n", "first");
  ASSERT_EQ(push({"-u", "origin", "main"}), 0) << err;
  ASSERT_EQ(push({}), 0) << err;
  EXPECT_EQ(err, "Everything up-to-date\n");
  ASSERT_EQ(push({"-v"}), 0) << err;
  EXPECT_NE(err.find("Pushing to " + displayUrl()), std::string::npos) << err;
  EXPECT_NE(err.find(" = [up to date]      main -> main\n"), std::string::npos) << err;
  ASSERT_EQ(push({"-q"}), 0) << err;
  EXPECT_EQ(err, "");
}

TEST_P(PushTest, MissingUpstreamGivesGitStyleError) {
  commitFile("a.txt", "alpha\n", "first");
  EXPECT_EQ(push({}), 128);
  EXPECT_NE(err.find("fatal: The current branch main has no upstream branch."), std::string::npos) << err;
  EXPECT_NE(err.find("push --set-upstream origin main"), std::string::npos) << err;
}

TEST_P(PushTest, ForceWithLeaseUsesRemoteTrackingRef) {
  commitFile("a.txt", "alpha\n", "first");
  ASSERT_EQ(push({"-u", "origin", "main"}), 0) << err;

  git("clone -q srv/remote.git other");
  repo.writeFile("other/c.txt", "elsewhere\n");
  git("-C other add c.txt");
  git("-C other commit -q -m elsewhere");
  git("-C other push -q origin main");

  commitFile("a.txt", "mine\n", "mine");
  EXPECT_EQ(push({"--force-with-lease"}), 1);
  EXPECT_NE(err.find("(stale info)"), std::string::npos) << err;

  inWork("fetch -q origin");
  EXPECT_EQ(localRev("refs/remotes/origin/main"), remoteRev("main"));
  ASSERT_EQ(push({"--force-with-lease"}), 0) << err;
  EXPECT_EQ(remoteRev("main"), localRev("HEAD"));
}

INSTANTIATE_TEST_SUITE_P(Transports, PushTest,
                         ::testing::Values(TransportKind::LocalPath, TransportKind::FileUrl, TransportKind::Http),
                         [](const ::testing::TestParamInfo<TransportKind>& info) {
                           switch (info.param) {
                             case TransportKind::LocalPath: return std::string("LocalPath");
                             case TransportKind::FileUrl: return std::string("FileUrl");
                             default: return std::string("Http");
                           }
                         });

class HttpPushTest : public PushTest {};

TEST_P(HttpPushTest, AuthenticatesThroughCredentialHelper) {
  startServer({"--auth", "alice:s3cret", "--log", (root / "server.log").string()});
  remoteUrl = server->url("/remote.git");
  inWork("remote set-url origin '" + remoteUrl + "'");

  fs::path helperLog = root / "helper.log";
  fs::path helper = root / "helper.sh";
  std::ofstream(helper) << "#!/bin/sh\n"
                        << "echo \"$1\" >> '" << helperLog.string() << "'\n"
                        << "cat > /dev/null\n"
                        << "if [ \"$1\" = get ]; then echo username=alice; echo password=$(cat '"
                        << (root / "password").string() << "'); fi\n";
  fs::permissions(helper, fs::perms::owner_all);
  std::ofstream(root / "password") << "s3cret";
  inWork("config credential.helper '" + helper.string() + "'");

  commitFile("a.txt", "alpha\n", "first");
  ASSERT_EQ(push({"-u", "origin", "main"}), 0) << err;
  EXPECT_EQ(remoteRev("main"), localRev("HEAD"));
  EXPECT_EQ(repo.readFile("helper.log"), "get\nstore\n");
  EXPECT_EQ(err.find("s3cret"), std::string::npos);
  EXPECT_EQ(out.find("s3cret"), std::string::npos);

  std::ofstream(root / "password") << "wrong";
  commitFile("a.txt", "beta\n", "second");
  EXPECT_EQ(push({}), 128);
  EXPECT_NE(err.find("Authentication failed for '" + remoteUrl + "/'"), std::string::npos) << err;
  EXPECT_EQ(err.find("wrong"), std::string::npos);
  EXPECT_EQ(repo.readFile("helper.log"), "get\nstore\nget\nerase\n");
}

TEST_P(HttpPushTest, AcceptsCredentialsEmbeddedInUrlWithoutPrintingThem) {
  startServer({"--auth", "bob:hunter2"});
  std::string anonymous = server->url("/remote.git");
  std::string withSecret = "http://bob:hunter2@" + anonymous.substr(std::string("http://").size());
  inWork("remote set-url origin '" + withSecret + "'");

  commitFile("a.txt", "alpha\n", "first");
  ASSERT_EQ(push({"origin", "main"}), 0) << err;
  EXPECT_NE(err.find("To " + anonymous + "\n"), std::string::npos) << err;
  EXPECT_EQ(err.find("hunter2"), std::string::npos) << err;
  EXPECT_EQ(remoteRev("main"), localRev("HEAD"));
}

TEST_P(HttpPushTest, FailsCleanlyWithoutCredentials) {
  startServer({"--auth", "alice:s3cret"});
  inWork("remote set-url origin '" + server->url("/remote.git") + "'");
  commitFile("a.txt", "alpha\n", "first");
  EXPECT_EQ(push({"origin", "main"}), 128);
  EXPECT_NE(err.find("could not read Username for 'http://127.0.0.1:"), std::string::npos) << err;
}

TEST_P(HttpPushTest, FollowsRedirectOnDiscovery) {
  inWork("remote set-url origin '" + server->url("/moved/remote.git") + "'");
  commitFile("a.txt", "alpha\n", "first");
  ASSERT_EQ(push({"origin", "main"}), 0) << err;
  EXPECT_EQ(remoteRev("main"), localRev("HEAD"));
}

TEST_P(HttpPushTest, ReportsForbiddenAndMissingRepositories) {
  commitFile("a.txt", "alpha\n", "first");
  inWork("remote set-url origin '" + server->url("/forbidden/remote.git") + "'");
  EXPECT_EQ(push({"origin", "main"}), 128);
  EXPECT_NE(err.find("The requested URL returned error: 403"), std::string::npos) << err;

  inWork("remote set-url origin '" + server->url("/absent.git") + "'");
  EXPECT_EQ(push({"origin", "main"}), 128);
  EXPECT_NE(err.find("not found"), std::string::npos) << err;
}

INSTANTIATE_TEST_SUITE_P(Http, HttpPushTest, ::testing::Values(TransportKind::Http),
                         [](const ::testing::TestParamInfo<TransportKind>&) { return std::string("Http"); });
