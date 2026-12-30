#include <gtest/gtest.h>
#include "test_repo.h"
#include "commands/log_command.h"
#include <fstream>
#include <ctime>
#include <memory>

namespace fs = std::filesystem;

class LogCompatTest : public ::testing::Test {
protected:
    std::unique_ptr<TestRepo> repo;
    std::vector<std::unique_ptr<ScopedEnv>> environment;
    std::int64_t clock = 1700000000;

    void SetUp() override {
        if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git is not installed";
        repo = std::make_unique<TestRepo>();
        fs::create_directories(fs::path(repo->getPath()) / "home");
        setEnv("HOME", (fs::path(repo->getPath()) / "home").string());
        setEnv("GIT_CONFIG_GLOBAL", "/dev/null");
        setEnv("GIT_CONFIG_NOSYSTEM", "1");
        setEnv("GIT_AUTHOR_NAME", "Alice Author");
        setEnv("GIT_AUTHOR_EMAIL", "alice@example.com");
        setEnv("GIT_COMMITTER_NAME", "Carol Committer");
        setEnv("GIT_COMMITTER_EMAIL", "carol@example.com");
        setEnv("TZ", "UTC");
        git("init -q -b main");
    }

    void setEnv(const std::string& name, const std::string& value) {
        environment.push_back(std::make_unique<ScopedEnv>(name, value));
    }

    std::string git(const std::string& arguments) {
        int exitCode = 0;
        std::string output = repo->runGit(arguments, &exitCode);
        EXPECT_EQ(exitCode, 0) << "git " << arguments << "\n" << output;
        return output;
    }

    void tick(const std::string& zone = "+0000") {
        clock += 3600;
        std::string date = std::to_string(clock) + " " + zone;
        setEnv("GIT_AUTHOR_DATE", date);
        setEnv("GIT_COMMITTER_DATE", date);
    }

    void commitFile(const std::string& path, const std::string& message, const std::string& zone = "+0000") {
        tick(zone);
        std::string existing;
        fs::path full = fs::path(repo->getPath()) / path;
        if (fs::exists(full)) existing = repo->readFile(path);
        repo->writeFile(path, existing + message + "\n");
        git("add " + path);
        git("commit -q -m '" + message + "'");
    }

    void merge(const std::string& branch) {
        tick();
        git("merge -q --no-ff --no-edit " + branch);
    }

    void buildMergedHistory() {
        commitFile("a.txt", "first");
        commitFile("a.txt", "second", "+0530");
        git("checkout -q -b topic");
        commitFile("dir/b.txt", "topic one");
        commitFile("dir/b.txt", "topic two", "-0800");
        git("checkout -q main");
        commitFile("a.txt", "third");
        merge("topic");
        commitFile("c.txt", "after merge");
        git("tag v1.0 HEAD~1");
        git("tag -a annotated -m note HEAD~3");
    }

    struct Result {
        int exitCode;
        std::string out;
        std::string err;
    };

    Result gitty(const std::string& arguments) {
        std::vector<std::string> argv = {"log"};
        std::string current;
        bool quoted = false;
        for (char c : arguments) {
            if (c == '\'') {
                quoted = !quoted;
            } else if (c == ' ' && !quoted) {
                if (!current.empty()) argv.push_back(current);
                current.clear();
            } else {
                current += c;
            }
        }
        if (!current.empty()) argv.push_back(current);

        ScopedCwd cwd(repo->getPath());
        LogCommand command;
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        int exitCode = runCommand(command, argv);
        std::string out = testing::internal::GetCapturedStdout();
        std::string err = testing::internal::GetCapturedStderr();
        return {exitCode, out, err};
    }

    void expectSameAsGit(const std::string& arguments) {
        std::string expected = git("log --no-color " + arguments);
        Result actual = gitty(arguments);
        EXPECT_EQ(actual.exitCode, 0) << actual.err;
        EXPECT_EQ(actual.out, expected) << "for: log " << arguments;
    }
};

TEST_F(LogCompatTest, DefaultFormatMatchesGit) {
    buildMergedHistory();
    expectSameAsGit("");
}

TEST_F(LogCompatTest, OnelineMatchesGit) {
    buildMergedHistory();
    expectSameAsGit("--oneline");
    expectSameAsGit("--oneline --decorate");
    expectSameAsGit("--oneline --decorate --all");
}

TEST_F(LogCompatTest, BuiltinPrettyFormatsMatchGit) {
    buildMergedHistory();
    for (const std::string format : {"oneline", "short", "medium", "full", "fuller", "raw"}) {
        expectSameAsGit("--pretty=" + format);
    }
}

TEST_F(LogCompatTest, UserFormatsMatchGit) {
    buildMergedHistory();
    expectSameAsGit("'--format=%H %h %T %t %P %p'");
    expectSameAsGit("'--format=%an <%ae> %ad | %cn <%ce> %cd'");
    expectSameAsGit("'--format=%ai %aI %aD %at %as %ci %cI %cD %ct %cs'");
    expectSameAsGit("'--format=%s%n%b%%'");
    expectSameAsGit("'--format=[%d] [%D]'");
    expectSameAsGit("'--pretty=format:<%h %s>'");
    expectSameAsGit("'--pretty=tformat:%B'");
    expectSameAsGit("'--format=%C(red)%h%Creset %s'");
}

TEST_F(LogCompatTest, DateModesMatchGit) {
    buildMergedHistory();
    for (const std::string mode : {"iso", "iso-strict", "rfc", "short", "unix", "raw", "default", "relative",
                                   "format:%Y-%m-%d@%H"}) {
        expectSameAsGit("'--date=" + mode + "'");
    }
}

TEST_F(LogCompatTest, RelativeDatesMatchGit) {
    std::int64_t now = static_cast<std::int64_t>(std::time(nullptr));
    clock = now - 3 * 86400 - 3600;
    commitFile("a.txt", "old");
    clock = now - 7200;
    commitFile("a.txt", "recent");
    expectSameAsGit("'--format=%ar %cr'");
}

TEST_F(LogCompatTest, GraphOfMergedHistoryMatchesGit) {
    buildMergedHistory();
    expectSameAsGit("--graph");
    expectSameAsGit("--graph --oneline");
    expectSameAsGit("--graph --oneline --decorate --all");
    expectSameAsGit("--graph '--format=%h %s'");
}

TEST_F(LogCompatTest, GraphWithCrossingBranchesAndOctopusMatchesGit) {
    commitFile("base.txt", "base");
    git("checkout -q -b one");
    commitFile("one.txt", "one a");
    git("checkout -q main");
    git("checkout -q -b two");
    commitFile("two.txt", "two a");
    git("checkout -q main");
    git("checkout -q -b three");
    commitFile("three.txt", "three a");
    git("checkout -q main");
    commitFile("main.txt", "main a");
    git("checkout -q one");
    commitFile("one.txt", "one b");
    git("checkout -q main");
    tick();
    git("merge -q --no-ff --no-edit two three");
    merge("one");
    expectSameAsGit("--graph --oneline");
    expectSameAsGit("--graph --oneline --date-order");
    expectSameAsGit("--graph");
}

TEST_F(LogCompatTest, RevisionSelectionMatchesGit) {
    buildMergedHistory();
    expectSameAsGit("--oneline topic");
    expectSameAsGit("--oneline main..topic");
    expectSameAsGit("--oneline topic..main");
    expectSameAsGit("--oneline main...topic");
    expectSameAsGit("--oneline ^topic main");
    expectSameAsGit("--oneline HEAD~2");
    expectSameAsGit("--oneline --first-parent");
    expectSameAsGit("--oneline --topo-order");
    expectSameAsGit("--oneline --reverse");
    expectSameAsGit("--oneline -n 2 --skip=1");
    expectSameAsGit("--oneline -3");
    expectSameAsGit("--oneline --max-count=1");
    expectSameAsGit("--oneline --merges");
    expectSameAsGit("--oneline --no-merges");
}

TEST_F(LogCompatTest, FiltersMatchGit) {
    buildMergedHistory();
    expectSameAsGit("--oneline --author=Alice");
    expectSameAsGit("--oneline --author=nobody");
    expectSameAsGit("--oneline --grep=topic");
    expectSameAsGit("--oneline -i --grep=TOPIC");
    expectSameAsGit("--oneline --since=1700010000");
    expectSameAsGit("--oneline --until=1700010000");
    expectSameAsGit("--oneline '--since=2023-11-15 00:00:00 +0000'");
}

TEST_F(LogCompatTest, PathLimitingMatchesGit) {
    buildMergedHistory();
    expectSameAsGit("--oneline -- a.txt");
    expectSameAsGit("--oneline -- dir");
    expectSameAsGit("--oneline dir/b.txt");
    expectSameAsGit("--graph --oneline -- dir");
    expectSameAsGit("--oneline -- c.txt a.txt");
}

TEST_F(LogCompatTest, MessageWhitespaceMatchesGit) {
    tick();
    std::ofstream(fs::path(repo->getPath()) / "message.txt") << "subject\n\nbody\twith tab\n   \ntrailing   \n\n\n";
    git("commit -q --allow-empty --cleanup=verbatim -F message.txt");
    expectSameAsGit("");
    expectSameAsGit("'--format=<%s|%b>'");
    expectSameAsGit("--pretty=short");
}

TEST_F(LogCompatTest, UnbornBranchIsFatal) {
    Result result = gitty("");
    EXPECT_EQ(result.exitCode, 128);
    EXPECT_EQ(result.err, "fatal: your current branch 'main' does not have any commits yet\n");
}

TEST_F(LogCompatTest, UnknownRevisionErrorMatchesGit) {
    commitFile("a.txt", "first");
    int exitCode = 0;
    std::string expected = repo->runGit("log nonexistent", &exitCode);
    Result result = gitty("nonexistent");
    EXPECT_EQ(result.exitCode, exitCode);
    EXPECT_EQ(result.err, expected);
}

class LogDiffCompatTest : public LogCompatTest {
protected:
    void write(const std::string& path, const std::string& content) {
        repo->writeFile(path, content);
    }

    void commitAll(const std::string& message) {
        tick();
        git("add -A");
        git("commit -q --allow-empty -m " + message);
    }

    void buildChangeHistory() {
        write("a.txt", "one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\n");
        write("dir/b.txt", "b\n");
        commitAll("first");
        write("a.txt", "one\nTWO\nthree\nfour\nfive\nsix\nseven\nEIGHT\nnine\n");
        write("c.txt", "new\n");
        fs::permissions(fs::path(repo->getPath()) / "dir" / "b.txt", fs::perms::owner_exec,
                        fs::perm_options::add);
        commitAll("second");
        git("checkout -q -b topic");
        git("mv c.txt moved.txt");
        write("bin.dat", std::string("\0\1\2", 3));
        write("nonl.txt", "x");
        commitAll("topic-work");
        git("checkout -q main");
        git("rm -q dir/b.txt");
        commitAll("remove");
        merge("topic");
        commitAll("empty");
    }
};

TEST_F(LogDiffCompatTest, StatFormatsMatchGit) {
    buildChangeHistory();
    expectSameAsGit("--stat");
    expectSameAsGit("--shortstat");
    expectSameAsGit("--numstat");
    expectSameAsGit("--oneline --stat");
    expectSameAsGit("--format=%h --stat");
    expectSameAsGit("--format=tformat:%s --shortstat");
    expectSameAsGit("--format=format:%s --shortstat");
}

TEST_F(LogDiffCompatTest, NameFormatsMatchGit) {
    buildChangeHistory();
    expectSameAsGit("--name-only");
    expectSameAsGit("--name-status");
    expectSameAsGit("--oneline --name-status");
    expectSameAsGit("--name-only --oneline -- dir");
}

TEST_F(LogDiffCompatTest, PatchOutputMatchesGit) {
    buildChangeHistory();
    expectSameAsGit("-p");
    expectSameAsGit("--patch --reverse");
    expectSameAsGit("--stat -p");
    expectSameAsGit("-U1 -n 3");
    expectSameAsGit("--unified=0 -2");
    expectSameAsGit("--first-parent -p");
    expectSameAsGit("-p -- a.txt");
}

TEST_F(LogDiffCompatTest, GraphWithDiffOutputMatchesGit) {
    buildChangeHistory();
    expectSameAsGit("--graph --stat");
    expectSameAsGit("--graph --oneline --name-status");
    expectSameAsGit("--graph -p");
}

TEST_F(LogCompatTest, PerlRegexpIsRejected) {
    commitFile("a.txt", "first");
    Result result = gitty("-P --grep=first");
    EXPECT_EQ(result.exitCode, 128);
    EXPECT_NE(result.err.find("fatal: "), std::string::npos);
    EXPECT_NE(result.err.find("not supported"), std::string::npos);
    EXPECT_EQ(result.out, "");
}

TEST_F(LogCompatTest, UnknownOptionIsFatalLikeGit) {
    commitFile("a.txt", "first");
    int exitCode = 0;
    std::string expected = repo->runGit("log --bogus-option", &exitCode);
    Result result = gitty("--bogus-option");
    EXPECT_EQ(result.exitCode, exitCode);
    EXPECT_EQ(result.err, expected);
}
