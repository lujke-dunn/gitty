#include <gtest/gtest.h>
#include "cli_helper.h"
#include "commands/command_factory.h"
#include "commands/command_option.h"
#include <fstream>
#include <memory>

namespace fs = std::filesystem;

class ParserExtensionsTest : public ::testing::Test {
protected:
    std::string porcelain;
    std::string untracked;
    std::vector<std::string> numbers;
    std::vector<std::string> seen;
    bool all = false;
    OptionList options;

    void SetUp() override {
        options.push_back(std::make_unique<BoolOption>("-a", "--all", &all, "all"));
        options.push_back(std::make_unique<OptionalStringOption>("", "--porcelain", &porcelain, "v1", "porcelain",
                                                                 "<version>"));
        options.push_back(std::make_unique<OptionalStringOption>("-u", "--untracked-files", &untracked, "all",
                                                                 "untracked", "<mode>"));
        options.push_back(std::make_unique<NumberOption>(
            "limit", [this](const std::string& value) { numbers.push_back(value); }));
        options.push_back(std::make_unique<CallbackOption>(
            "-U", "--unified", "context", ArgumentMode::Optional,
            [this](const std::optional<std::string>& value) { seen.push_back("U=" + value.value_or("<none>")); },
            nullptr, "<n>"));
        options.push_back(std::make_unique<CallbackOption>(
            "", "--decorate", "decorate", ArgumentMode::Optional,
            [this](const std::optional<std::string>& value) { seen.push_back("decorate=" + value.value_or("short")); },
            [this] { seen.push_back("no-decorate"); }, "<style>"));
    }
};

TEST_F(ParserExtensionsTest, OptionalValuesAttachOnlyWithEqualsOrInShortCluster) {
    auto positional = parseOptions(options, {"--porcelain", "v2", "-uno"});
    EXPECT_EQ(porcelain, "v1");
    EXPECT_EQ(untracked, "no");
    EXPECT_EQ(positional, std::vector<std::string>{"v2"});

    parseOptions(options, {"--porcelain=v2", "-u", "--untracked-files=normal"});
    EXPECT_EQ(porcelain, "v2");
    EXPECT_EQ(untracked, "normal");

    parseOptions(options, {"-u"});
    EXPECT_EQ(untracked, "all");
}

TEST_F(ParserExtensionsTest, NumericShortOptions) {
    parseOptions(options, {"-5", "-a12"});
    EXPECT_EQ(numbers, (std::vector<std::string>{"5", "12"}));
    EXPECT_TRUE(all);
}

TEST_F(ParserExtensionsTest, CallbacksReceiveOptionalValuesAndNegation) {
    parseOptions(options, {"-U5", "--unified=7", "-U", "--decorate", "--decorate=full", "--no-decorate"});
    EXPECT_EQ(seen, (std::vector<std::string>{"U=5", "U=7", "U=<none>", "decorate=short", "decorate=full",
                                              "no-decorate"}));
}

TEST_F(ParserExtensionsTest, SeparatorPositionIsReported) {
    ParsedArguments parsed = parseArguments(options, {"rev", "-a", "--", "path", "-5"});
    EXPECT_EQ(parsed.positional, (std::vector<std::string>{"rev", "path", "-5"}));
    ASSERT_TRUE(parsed.separatorIndex.has_value());
    EXPECT_EQ(*parsed.separatorIndex, 1u);
    EXPECT_TRUE(numbers.empty());
    EXPECT_FALSE(parseArguments(options, {"rev"}).separatorIndex.has_value());
}

TEST_F(ParserExtensionsTest, UnknownOptionsCarryTheOriginalArgument) {
    try {
        parseOptions(options, {"-ax"});
        FAIL() << "expected an unknown switch";
    } catch (const UnknownOptionError& error) {
        EXPECT_EQ(error.getArgument(), "-ax");
        EXPECT_EQ(std::string(error.what()), "unknown switch `x'");
    }
}

TEST_F(ParserExtensionsTest, HelpShowsOptionalAndNumericForms) {
    std::string help = formatUsage({"probe"}, options);
    EXPECT_NE(help.find("--porcelain[=<version>]"), std::string::npos) << help;
    EXPECT_NE(help.find("-u, --untracked-files[=<mode>]"), std::string::npos) << help;
    EXPECT_NE(help.find("-<n>"), std::string::npos) << help;
    EXPECT_NE(help.find("--[no-]decorate[=<style>]"), std::string::npos) << help;
}

class OptionFormsTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path root;
    std::unique_ptr<CliTestEnvironment> environment;
    std::vector<std::unique_ptr<ScopedEnv>> identity;

    void SetUp() override {
        if (!TestRepo::gitAvailable()) {
            GTEST_SKIP() << "git is not installed";
        }
        root = repo.getPath();
        environment = std::make_unique<CliTestEnvironment>(root);
        CommandFactory::initializeCommands();
        for (const auto& [name, value] : std::vector<std::pair<std::string, std::string>>{
                 {"GIT_AUTHOR_NAME", "Ada"}, {"GIT_AUTHOR_EMAIL", "ada@example.com"},
                 {"GIT_COMMITTER_NAME", "Ada"}, {"GIT_COMMITTER_EMAIL", "ada@example.com"},
                 {"GIT_AUTHOR_DATE", "1700000000 +0000"}, {"GIT_COMMITTER_DATE", "1700000000 +0000"},
                 {"TZ", "UTC"}}) {
            identity.push_back(std::make_unique<ScopedEnv>(name, value));
        }
        ASSERT_EQ(runGitty({"init", "-q", "-b", "main"}).code, 0);
    }

    void TearDown() override {
        environment.reset();
    }

    std::string git(const std::string& arguments) {
        int code = -1;
        std::string output = repo.runGit(arguments, &code);
        EXPECT_EQ(code, 0) << arguments << "\n" << output;
        return output;
    }

    void commitFile(const std::string& path, const std::string& content, const std::string& message) {
        repo.writeFile(path, content);
        ASSERT_EQ(runGitty({"add", path}).code, 0);
        CliResult result = runGitty({"commit", "-q", "-m", message});
        ASSERT_EQ(result.code, 0) << result.err;
    }
};

TEST_F(OptionFormsTest, CommitAcceptsAttachedLongValuesAndCombinedShortFlags) {
    repo.writeFile("a.txt", "a\n");
    ASSERT_EQ(runGitty({"add", "a.txt"}).code, 0);
    CliResult first = runGitty({"commit", "--author=Bob <bob@example.com>", "--message=first one"});
    ASSERT_EQ(first.code, 0) << first.err;
    EXPECT_EQ(git("log -1 '--format=%an|%ae|%s'"), "Bob|bob@example.com|first one\n");

    repo.writeFile("a.txt", "b\n");
    CliResult second = runGitty({"commit", "-am", "second"});
    ASSERT_EQ(second.code, 0) << second.err;
    EXPECT_EQ(git("log -1 --format=%s"), "second\n");
    EXPECT_EQ(git("status --porcelain"), "");
}

TEST_F(OptionFormsTest, LogCountsFormatsAndDates) {
    for (int i = 1; i <= 6; ++i) {
        identity.push_back(std::make_unique<ScopedEnv>("GIT_COMMITTER_DATE", std::to_string(1700000000 + i * 86400)
                                                                                 + " +0000"));
        commitFile("f.txt", std::to_string(i) + "\n", "commit" + std::to_string(i));
    }
    EXPECT_EQ(runGitty({"log", "-5", "--format=%s"}).out, git("log -5 --format=%s"));
    EXPECT_EQ(runGitty({"log", "-n2", "--format=%s"}).out, "commit6\ncommit5\n");
    EXPECT_EQ(runGitty({"log", "--since=1700300000", "--format=%s"}).out,
              git("log --since=1700300000 --format=%s"));
    EXPECT_EQ(runGitty({"log", "--format=%h %s", "-1", "--", "f.txt"}).out, git("log --format='%h %s' -1 -- f.txt"));
}

TEST_F(OptionFormsTest, DiffContextSpellingsAgreeWithGit) {
    std::string base;
    for (int i = 1; i <= 30; ++i) base += std::to_string(i) + "\n";
    commitFile("n.txt", base, "numbers");
    std::string changed = base;
    changed.replace(changed.find("\n15\n"), 4, "\nfifteen\n");
    repo.writeFile("n.txt", changed);

    std::string expected = git("diff -U5");
    EXPECT_EQ(runGitty({"diff", "-U5"}).out, expected);
    EXPECT_EQ(runGitty({"diff", "--unified=5"}).out, expected);
    int gitCode = -1;
    repo.runGit("diff --unified 5", &gitCode);
    CliResult separated = runGitty({"diff", "--unified", "5"});
    EXPECT_EQ(separated.code, gitCode);
    EXPECT_NE(separated.err.find("ambiguous argument '5'"), std::string::npos) << separated.err;
    EXPECT_EQ(runGitty({"diff", "--stat", "--", "n.txt"}).out, git("diff --stat -- n.txt"));
}

TEST_F(OptionFormsTest, StatusSpellings) {
    commitFile("a.txt", "a\n", "base");
    repo.writeFile("a.txt", "changed\n");
    repo.writeFile("new/untracked.txt", "u\n");
    EXPECT_EQ(runGitty({"status", "--porcelain=v1"}).out, git("status --porcelain=v1"));
    EXPECT_EQ(runGitty({"status", "-uno", "--porcelain"}).out, git("status -uno --porcelain"));
    EXPECT_EQ(runGitty({"status", "-sb", "-uall"}).out, git("status -sb -uall"));
    EXPECT_EQ(runGitty({"status", "--untracked-files=no", "-s"}).out, git("status --untracked-files=no -s"));
    CliResult invalid = runGitty({"status", "-ubogus"});
    EXPECT_EQ(invalid.code, 128);
    EXPECT_EQ(invalid.err, "fatal: Invalid untracked files mode 'bogus'\n");
}

TEST_F(OptionFormsTest, CheckoutSeparatesPathsAfterDoubleDash) {
    commitFile("a.txt", "one\n", "one");
    ASSERT_EQ(runGitty({"branch", "other"}).code, 0);
    commitFile("a.txt", "two\n", "two");
    repo.writeFile("a.txt", "dirty\n");
    ASSERT_EQ(runGitty({"checkout", "--", "a.txt"}).code, 0);
    EXPECT_EQ(repo.readFile("a.txt"), "two\n");
    ASSERT_EQ(runGitty({"checkout", "other", "--", "a.txt"}).code, 0);
    EXPECT_EQ(repo.readFile("a.txt"), "one\n");
    EXPECT_EQ(git("status --porcelain"), "M  a.txt\n");
    EXPECT_FALSE(fs::exists(root / ".git" / "index.lock"));
}

TEST_F(OptionFormsTest, PushCombinedShortFlagsAndForceWithLeaseExpectation) {
    git("init -q --bare remote.git");
    commitFile("a.txt", "a\n", "first");
    ASSERT_EQ(runGitty({"remote", "add", "origin", (root / "remote.git").string()}).code, 0);

    CliResult dryRun = runGitty({"push", "-nv", "origin", "main"});
    ASSERT_EQ(dryRun.code, 0) << dryRun.err;
    EXPECT_NE(dryRun.err.find("[new branch]"), std::string::npos) << dryRun.err;
    int code = -1;
    repo.runGit("--git-dir=remote.git rev-parse --verify -q refs/heads/main", &code);
    EXPECT_NE(code, 0);

    ASSERT_EQ(runGitty({"push", "origin", "main"}).code, 0);
    std::string published = git("rev-parse HEAD");
    published.pop_back();

    git("commit -q --amend -m rewritten");
    CliResult stale = runGitty({"push", "--force-with-lease=main:" + std::string(40, '1'), "origin", "main"});
    EXPECT_EQ(stale.code, 1);
    EXPECT_NE(stale.err.find("(stale info)"), std::string::npos) << stale.err;

    CliResult leased = runGitty({"push", "--force-with-lease=main:" + published, "origin", "main"});
    EXPECT_EQ(leased.code, 0) << leased.err;
    EXPECT_EQ(git("--git-dir=remote.git rev-parse refs/heads/main"), git("rev-parse HEAD"));
}

TEST_F(OptionFormsTest, CheckoutTakesTheIndexLockBeforeTouchingTheWorktree) {
    commitFile("a.txt", "one\n", "one");
    ASSERT_EQ(runGitty({"branch", "other"}).code, 0);
    commitFile("a.txt", "two\n", "two");
    std::ofstream(root / ".git" / "index.lock") << "";
    CliResult locked = runGitty({"checkout", "other"});
    EXPECT_EQ(locked.code, 128);
    EXPECT_NE(locked.err.find("index.lock': File exists."), std::string::npos) << locked.err;
    EXPECT_EQ(repo.readFile("a.txt"), "two\n");
    fs::remove(root / ".git" / "index.lock");

    CliResult switched = runGitty({"checkout", "-q", "other"});
    ASSERT_EQ(switched.code, 0) << switched.err;
    EXPECT_EQ(repo.readFile("a.txt"), "one\n");
    EXPECT_FALSE(fs::exists(root / ".git" / "index.lock"));
    EXPECT_EQ(git("status --porcelain"), "");
    EXPECT_EQ(git("diff-files --name-only"), "");
}

TEST_F(OptionFormsTest, HelpListsEveryCoreCommand) {
    CliResult help = runGitty({"help"});
    ASSERT_EQ(help.code, 0);
    for (const char* name : {"add", "branch", "checkout", "commit", "config", "diff", "init", "log", "push", "remote",
                             "status"}) {
        EXPECT_NE(help.out.find(std::string("   ") + name + " "), std::string::npos) << name;
        ASSERT_NE(CommandFactory::find(name), nullptr) << name;
        EXPECT_FALSE(CommandFactory::find(name)->usage.empty()) << name;
    }
}
