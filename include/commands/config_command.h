#ifndef CONFIG_COMMAND_H
#define CONFIG_COMMAND_H

#include "command.h"
#include <optional>
#include <string>
#include <vector>

class ConfigCommand : public Command {
  private:
    bool useGlobal = false;
    bool useLocal = false;
    std::string file;
    bool get = false;
    bool getAll = false;
    bool getRegexp = false;
    bool add = false;
    bool replaceAll = false;
    bool unset = false;
    bool unsetAll = false;
    bool list = false;
    bool showOrigin = false;
    bool typeBool = false;
    bool typeInt = false;
    std::string type;
    bool removeSection = false;
    bool renameSection = false;
    std::string defaultValue;
    CommandOption* defaultOption = nullptr;

    std::optional<Repository> repo;
    fs::path writeTarget;
    bool explicitLocation = false;

    void resolveLocation();
    Config readerConfig() const;
    Config writerConfig() const;
    std::string displayOrigin(const fs::path& path) const;
    std::string canonicalValue(const std::string& name, const std::string& value, bool hasValue,
                               const std::string& originSuffix) const;
    std::string resolvedType() const;

    int doGet(const std::vector<std::string>& args, bool all);
    int doGetRegexp(const std::vector<std::string>& args);
    int doList();
    int doSet(const std::vector<std::string>& args);
    int doAdd(const std::vector<std::string>& args);
    int doReplaceAll(const std::vector<std::string>& args);
    int doUnset(const std::vector<std::string>& args, bool all);
    int doRemoveSection(const std::vector<std::string>& args);
    int doRenameSection(const std::vector<std::string>& args);

  public:
    ConfigCommand();
    static std::vector<std::string> usageLines();
    bool requiresRepository() const override { return false; }
    int execute() override;
};

#endif
