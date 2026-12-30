#include <gtest/gtest.h>
#include "cli_helper.h"
#include "commands/cli.h"
#include "commands/command.h"
#include "commands/command_factory.h"
#include "commands/command_option.h"
#include "core/config.h"
#include <cstdlib>

namespace fs = std::filesystem;

class CliTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path root;
    std::unique_ptr<CliTestEnvironment> environment;

    void SetUp() override {
        root = repo.getPath();
        environment = std::make_unique<CliTestEnvironment>(root);
        CommandFactory::initializeCommands();
    }

    void TearDown() override {
        environment.reset();
    }
};

TEST_F(CliTest, NoArgumentsPrintsUsageAndCommandListAndExitsOne) {
    CliResult result = runGitty({});
    EXPECT_EQ(result.code, 1);
    EXPECT_EQ(result.out.rfind("usage: gitty [-v | --version] [-h | --help] [-C <path>]", 0), 0u);
    EXPECT_NE(result.out.find("   init       Create an empty Git repository"), std::string::npos);
}

TEST_F(CliTest, HelpListsEveryRegisteredCommandWithSummary) {
    CliResult result = runGitty({"help"});
    EXPECT_EQ(result.code, 0);
    for (const auto& spec : CommandFactory::all()) {
        EXPECT_NE(result.out.find("   " + spec.name + " "), std::string::npos) << spec.name;
        EXPECT_NE(result.out.find(spec.summary), std::string::npos) << spec.name;
    }
    EXPECT_EQ(runGitty({"--help"}).out, result.out);
    EXPECT_EQ(runGitty({"--help"}).code, 0);
}

TEST_F(CliTest, RegistryIsSingleSourceForNewCommands) {
    class EchoCommand : public Command {
      public:
        bool requiresRepository() const override { return false; }
        int execute() override { return static_cast<int>(positionalArgs.size()); }
    };
    CommandFactory::registerCommand({"zz-echo", "Echo test command", {"zz-echo <args>..."}},
                                    [] { return std::make_unique<EchoCommand>(); });
    EXPECT_NE(runGitty({"help"}).out.find("zz-echo"), std::string::npos);
}

TEST_F(CliTest, HelpForCommandPrintsUsageGeneratedFromOptions) {
    CliResult result = runGitty({"help", "init"});
    EXPECT_EQ(result.code, 0);
    EXPECT_EQ(result.out.rfind("usage: gitty init [-q | --quiet] [--bare]", 0), 0u);
    EXPECT_NE(result.out.find("    -q, --[no-]quiet      be quiet\n"), std::string::npos);
    EXPECT_NE(result.out.find("    -b, --initial-branch <name>\n"
                              "                          override the name of the initial branch\n"),
              std::string::npos);
}

TEST_F(CliTest, DashHPrintsUsageToStdoutWithExit129AndDashDashHelpExitsZero) {
    CliResult shortHelp = runGitty({"init", "-h"});
    EXPECT_EQ(shortHelp.code, 129);
    EXPECT_EQ(shortHelp.out.rfind("usage: gitty init", 0), 0u);
    EXPECT_TRUE(shortHelp.err.empty());

    CliResult longHelp = runGitty({"init", "--help"});
    EXPECT_EQ(longHelp.code, 0);
    EXPECT_EQ(longHelp.out, shortHelp.out);
    EXPECT_FALSE(fs::exists(root / ".git"));
}

TEST_F(CliTest, VersionComesFromBuild) {
    CliResult result = runGitty({"--version"});
    EXPECT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "gitty version " + gittyVersion() + "\n");
    EXPECT_EQ(runGitty({"version"}).out, result.out);
    EXPECT_FALSE(gittyVersion().empty());
}

TEST_F(CliTest, UnknownCommandSuggestsTheMostSimilar) {
    CliResult result = runGitty({"stauts"});
    EXPECT_EQ(result.code, 1);
    EXPECT_EQ(result.err, "gitty: 'stauts' is not a gitty command. See 'gitty --help'.\n\n"
                          "The most similar command is\n\tstatus\n");

    CliResult far = runGitty({"xyzzyqwerty"});
    EXPECT_EQ(far.code, 1);
    EXPECT_EQ(far.err, "gitty: 'xyzzyqwerty' is not a gitty command. See 'gitty --help'.\n");
}

TEST_F(CliTest, PrefixMatchesAreAllSuggested) {
    std::vector<std::string> suggestions = similarCommands("co");
    EXPECT_NE(std::find(suggestions.begin(), suggestions.end(), "commit"), suggestions.end());
    EXPECT_NE(std::find(suggestions.begin(), suggestions.end(), "config"), suggestions.end());
    EXPECT_NE(runGitty({"co"}).err.find("The most similar commands are\n"), std::string::npos);
}

TEST_F(CliTest, LevenshteinMatchesGitWeights) {
    EXPECT_EQ(levenshtein("stauts", "status", 0, 2, 1, 3), 0);
    EXPECT_EQ(levenshtein("comit", "commit", 0, 2, 1, 3), 1);
    EXPECT_EQ(levenshtein("abc", "abc", 0, 2, 1, 3), 0);
    EXPECT_EQ(levenshtein("abcd", "abc", 0, 2, 1, 3), 3);
    EXPECT_EQ(levenshtein("abc", "abd", 0, 2, 1, 3), 2);
}

TEST_F(CliTest, UnknownGlobalOptionIsUsageError) {
    CliResult result = runGitty({"--bogus"});
    EXPECT_EQ(result.code, 129);
    EXPECT_EQ(result.err.rfind("unknown option: --bogus\nusage: gitty", 0), 0u);
}

TEST_F(CliTest, UnknownCommandOptionIsUsageErrorWithGitWording) {
    CliResult longOption = runGitty({"init", "--bogus"});
    EXPECT_EQ(longOption.code, 129);
    EXPECT_EQ(longOption.err.rfind("error: unknown option `bogus'\nusage: gitty init", 0), 0u);

    CliResult shortOption = runGitty({"init", "-Z"});
    EXPECT_EQ(shortOption.code, 129);
    EXPECT_EQ(shortOption.err.rfind("error: unknown switch `Z'\n", 0), 0u);

    CliResult missing = runGitty({"init", "-b"});
    EXPECT_EQ(missing.code, 129);
    EXPECT_EQ(missing.err.rfind("error: switch `b' requires a value\n", 0), 0u);
}

TEST_F(CliTest, FatalErrorsExit128) {
    CliResult result = runGitty({"remote"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "fatal: not a git repository (or any of the parent directories): .git\n");
}

TEST_F(CliTest, DashCChangesDirectoryBeforeRunning) {
    fs::create_directories(root / "nested");
    CliResult result = runGitty({"-C", "nested", "init", "-q"});
    EXPECT_EQ(result.code, 0);
    EXPECT_TRUE(fs::exists(root / "nested" / ".git" / "HEAD"));
    EXPECT_EQ(fs::current_path(), root);

    CliResult missing = runGitty({"-C", "nope", "status"});
    EXPECT_EQ(missing.code, 128);
    EXPECT_EQ(missing.err, "fatal: cannot change to 'nope': No such file or directory\n");
}

TEST_F(CliTest, DashLowerCOverridesConfigForCommands) {
    runGitty({"init", "-q"});
    runGitty({"config", "user.name", "Stored"});

    CliResult overridden = runGitty({"-c", "User.Name=Override", "config", "user.name"});
    EXPECT_EQ(overridden.out, "Override\n");
    EXPECT_EQ(runGitty({"config", "user.name"}).out, "Stored\n");
    EXPECT_EQ(std::getenv("GIT_CONFIG_PARAMETERS"), nullptr);

    CliResult valueless = runGitty({"-c", "a.flag", "config", "--bool", "a.flag"});
    EXPECT_EQ(valueless.out, "true\n");

    CliResult quoted = runGitty({"-c", "a.q=it's", "config", "a.q"});
    EXPECT_EQ(quoted.out, "it's\n");
}

TEST_F(CliTest, DashLowerCWithoutSectionIsFatal) {
    CliResult result = runGitty({"-c", "baz", "config", "--list"});
    EXPECT_EQ(result.code, 128);
    EXPECT_EQ(result.err, "error: key does not contain a section: baz\nfatal: unable to parse command-line config\n");
}

TEST_F(CliTest, CommandLineOverridesAreVisibleToConfigLookups) {
    Config::addCommandLineOverride("core.editor=nano");
    TestRepo other;
    fs::path gitDir = other.initGitDir();
    Config config = Config::forRepository(gitDir);
    EXPECT_EQ(config.get("core.editor"), "nano");
}

TEST_F(CliTest, GitDirAndWorkTreeOptions) {
    runGitty({"init", "-q", "--bare", "store.git"});
    fs::create_directories(root / "tree");
    CliResult result = runGitty({"--git-dir=store.git", "--work-tree", "tree", "config", "core.bare"});
    EXPECT_EQ(result.code, 0);
    EXPECT_EQ(result.out, "true\n");

    runGitty({"--git-dir", "store.git", "remote", "add", "origin", "https://example.com/r.git"});
    EXPECT_NE(readText(root / "store.git" / "config").find("[remote \"origin\"]"), std::string::npos);
    EXPECT_EQ(std::getenv("GIT_DIR"), nullptr);
}

TEST_F(CliTest, NoPagerFlagIsStoredForCommands) {
    class PagerProbe : public Command {
      public:
        bool requiresRepository() const override { return false; }
        int execute() override { return pagerDisabled() ? 7 : 3; }
    };
    CommandFactory::registerCommand({"zz-pager", "Pager probe", {"zz-pager"}},
                                    [] { return std::make_unique<PagerProbe>(); });
    EXPECT_EQ(runGitty({"--no-pager", "zz-pager"}).code, 7);
    EXPECT_EQ(runGitty({"-P", "zz-pager"}).code, 7);
    EXPECT_EQ(runGitty({"zz-pager"}).code, 3);
}

class OptionParsingTest : public ::testing::Test {
protected:
    bool all = false;
    bool verbose = false;
    std::string message;
    int count = 0;
    std::vector<std::string> tracks;
    OptionList options;

    void SetUp() override {
        options.push_back(std::make_unique<BoolOption>("-a", "--all", &all, "all"));
        options.push_back(std::make_unique<BoolOption>("-v", "--verbose", &verbose, "verbose"));
        options.push_back(std::make_unique<StringOption>("-m", "--message", &message, "message", "<msg>"));
        options.push_back(std::make_unique<IntOption>("-n", "--count", &count, "count"));
        options.push_back(std::make_unique<MultiStringOption>("-t", "--track", &tracks, "track", "<branch>"));
    }
};

TEST_F(OptionParsingTest, CombinedShortFlagsWithTrailingValue) {
    auto positional = parseOptions(options, {"-am", "msg", "file"});
    EXPECT_TRUE(all);
    EXPECT_EQ(message, "msg");
    EXPECT_EQ(positional, std::vector<std::string>{"file"});
}

TEST_F(OptionParsingTest, AttachedShortValue) {
    parseOptions(options, {"-avmhello", "-n5"});
    EXPECT_TRUE(all);
    EXPECT_TRUE(verbose);
    EXPECT_EQ(message, "hello");
    EXPECT_EQ(count, 5);
}

TEST_F(OptionParsingTest, LongOptionWithEqualsAndSeparateValue) {
    parseOptions(options, {"--message=a=b", "--count", "12", "--track=x", "--track", "y"});
    EXPECT_EQ(message, "a=b");
    EXPECT_EQ(count, 12);
    EXPECT_EQ(tracks, (std::vector<std::string>{"x", "y"}));
}

TEST_F(OptionParsingTest, DoubleDashEndsOptions) {
    auto positional = parseOptions(options, {"-a", "--", "-v", "--message"});
    EXPECT_TRUE(all);
    EXPECT_FALSE(verbose);
    EXPECT_EQ(positional, (std::vector<std::string>{"-v", "--message"}));
}

TEST_F(OptionParsingTest, NegatedBooleanAndMultiValue) {
    parseOptions(options, {"--all", "--no-all", "-t", "a", "--no-track", "-t", "b"});
    EXPECT_FALSE(all);
    EXPECT_EQ(tracks, std::vector<std::string>{"b"});
}

TEST_F(OptionParsingTest, UniqueLongPrefixIsAccepted) {
    parseOptions(options, {"--mess", "hi", "--verb"});
    EXPECT_EQ(message, "hi");
    EXPECT_TRUE(verbose);
}

TEST_F(OptionParsingTest, ErrorsUseGitWording) {
    auto errorFor = [this](std::vector<std::string> args) {
        try {
            parseOptions(options, args);
        } catch (const OptionError& error) {
            return std::string(error.what());
        }
        return std::string();
    };
    EXPECT_EQ(errorFor({"--nope"}), "unknown option `nope'");
    EXPECT_EQ(errorFor({"-x"}), "unknown switch `x'");
    EXPECT_EQ(errorFor({"-m"}), "switch `m' requires a value");
    EXPECT_EQ(errorFor({"--message"}), "option `message' requires a value");
    EXPECT_EQ(errorFor({"--all=yes"}), "option `all' takes no value");
    EXPECT_EQ(errorFor({"-n", "abc"}), "switch `n' expects a numerical value");
}

TEST_F(OptionParsingTest, StopAtNonOptionLeavesRestForSubcommand) {
    auto positional = parseOptions(options, {"-v", "add", "-a"}, true);
    EXPECT_TRUE(verbose);
    EXPECT_FALSE(all);
    EXPECT_EQ(positional, (std::vector<std::string>{"add", "-a"}));
}

TEST_F(OptionParsingTest, HelpRequestsAreSignalled) {
    EXPECT_THROW(parseOptions(options, {"-h"}), HelpRequested);
    EXPECT_THROW(parseOptions(options, {"--help"}), HelpRequested);
}
