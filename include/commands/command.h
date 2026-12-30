#ifndef COMMAND_H
#define COMMAND_H

#include "command_option.h"
#include "../core/config.h"
#include "../core/output.h"
#include "../core/repository.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

constexpr int kUsageExitCode = 129;
constexpr int kFatalExitCode = 128;

struct CommandSpec {
  std::string name;
  std::string summary;
  std::vector<std::string> usage;
};

class UsageError : public std::runtime_error {
  private:
    std::string usageText;

  public:
    UsageError(const std::string& message, const std::string& usageText);
    const std::string& getUsage() const { return usageText; }
};

class CommandExit : public std::runtime_error {
  private:
    int code;

  public:
    explicit CommandExit(int code, const std::string& message = "");
    int getCode() const { return code; }
};

struct GlobalOptions {
  bool noPager = false;
  bool paginate = false;
};

GlobalOptions& globalOptions();

class Command {
  protected:
    OptionList options;
    std::vector<std::string> positionalArgs;
    std::optional<size_t> separatorIndex;
    std::optional<CommandSpec> spec;

    std::optional<Repository> repository;
    fs::path rootPath;
    fs::path gitPath;
    fs::path dbPath;

    std::unique_ptr<Config> config;
    Pager pager;

    void addOption(std::unique_ptr<CommandOption> option);
    std::string getConfigValue(const std::string& section, const std::string& key, const std::string& defaultValue = "");
    std::string getEditor();
    void openRepository();
    std::string toRepoRelative(const std::string& userPath) const;
    bool pagerDisabled() const { return globalOptions().noPager; }
    void setupPager(const std::string& commandName);
    std::optional<std::string> configuredPager() const;

    std::vector<std::string> parseSubcommandOptions(const OptionList& subOptions,
                                                    const std::vector<std::string>& arguments,
                                                    const std::vector<std::string>& usageLines,
                                                    bool stopAtNonOption = false) const;
    [[noreturn]] void usageError(const std::string& message = "") const;

    virtual bool stopsAtFirstPositional() const { return false; }
    virtual bool unknownOptionIsFatal() const { return false; }
    bool sawSeparator() const { return separatorIndex.has_value(); }
    std::vector<std::string> argumentsBeforeSeparator() const;
    std::vector<std::string> argumentsAfterSeparator() const;

  public:
    Command() = default;
    virtual ~Command() = default;

    virtual bool requiresRepository() const { return true; }

    void setSpec(const CommandSpec& commandSpec) { spec = commandSpec; }
    std::string usage() const;

    void parseArgs(int argc, char* argv[]);
    virtual int execute() = 0;
    int run(int argc, char* argv[]);
    void showHelp() const;
};

#endif
