#ifndef COMMAND_FACTORY_H
#define COMMAND_FACTORY_H

#include "command.h"
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class CommandFactory {
  public:
    using CommandCreator = std::function<std::unique_ptr<Command>()>;

  private:
    struct Registration {
      CommandSpec spec;
      CommandCreator creator;
    };

    static std::map<std::string, Registration>& registry();

  public:
    static void registerCommand(const CommandSpec& spec, CommandCreator creator);

    template <typename CommandType>
    static void registerCommand(const CommandSpec& spec) {
      registerCommand(spec, [] { return std::make_unique<CommandType>(); });
    }

    static std::unique_ptr<Command> create(const std::string& name);
    static const CommandSpec* find(const std::string& name);
    static std::vector<CommandSpec> all();
    static void initializeCommands();
};

#endif
