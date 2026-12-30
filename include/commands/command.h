#ifndef COMMAND_H
#define COMMAND_H

#include "command_option.h"
#include "../core/config.h"
#include "../core/repository.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class Command {
  protected:
    std::vector<std::unique_ptr<CommandOption>> options;
    std::vector<std::string> positionalArgs;

    std::optional<Repository> repository;
    fs::path rootPath;
    fs::path gitPath;
    fs::path dbPath;

    std::unique_ptr<Config> config;

    void addOption(std::unique_ptr<CommandOption> option);
    std::string getConfigValue(const std::string& section, const std::string& key, const std::string& defaultValue = "");
    std::string getEditor();
    void openRepository();
    std::string toRepoRelative(const std::string& userPath) const;

    virtual bool requiresRepository() const { return true; }

  public:
    Command() = default;
    virtual ~Command() = default;

    virtual void parseArgs(int argc, char* argv[]);
    virtual int execute() = 0;
    int run(int argc, char* argv[]);
    void showHelp();
};

#endif
