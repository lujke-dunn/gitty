#include "commands/command_factory.h"
#include "commands/add_command.h"
#include "commands/branch_command.h"
#include "commands/checkout_command.h"
#include "commands/cli.h"
#include "commands/commit_command.h"
#include "commands/config_command.h"
#include "commands/diff_command.h"
#include "commands/init_command.h"
#include "commands/log_command.h"
#include "commands/push_command.h"
#include "commands/remote_command.h"
#include "commands/status_command.h"

std::map<std::string, CommandFactory::Registration>& CommandFactory::registry() {
  static std::map<std::string, Registration> commands;
  return commands;
}

void CommandFactory::registerCommand(const CommandSpec& spec, CommandCreator creator) {
  registry()[spec.name] = Registration{spec, std::move(creator)};
}

std::unique_ptr<Command> CommandFactory::create(const std::string& name) {
  auto it = registry().find(name);
  if (it == registry().end()) {
    return nullptr;
  }
  std::unique_ptr<Command> command = it->second.creator();
  command->setSpec(it->second.spec);
  return command;
}

const CommandSpec* CommandFactory::find(const std::string& name) {
  auto it = registry().find(name);
  return it == registry().end() ? nullptr : &it->second.spec;
}

std::vector<CommandSpec> CommandFactory::all() {
  std::vector<CommandSpec> specs;
  for (const auto& [name, registration] : registry()) {
    specs.push_back(registration.spec);
  }
  return specs;
}

void CommandFactory::initializeCommands() {
  registerCommand<AddCommand>({"add", "Add file contents to the index",
                               {"add [<options>] [--] <pathspec>..."}});
  registerCommand<BranchCommand>({"branch", "List, create, or delete branches",
                                  {"branch [<options>] [-r | -a] [--merged] [--no-merged]",
                                   "branch [<options>] [-f] <branch-name> [<start-point>]",
                                   "branch [<options>] [-l] [<pattern>...]",
                                   "branch [<options>] [-r] (-d | -D) <branch-name>...",
                                   "branch [<options>] (-m | -M) [<old-branch>] <new-branch>"}});
  registerCommand<CheckoutCommand>({"checkout", "Switch branches or restore working tree files",
                                    {"checkout [<options>] <branch>",
                                     "checkout [<options>] [<branch>] -- <file>..."}});
  registerCommand<CommitCommand>({"commit", "Record changes to the repository",
                                  {"commit [<options>] [--] <pathspec>..."}});
  registerCommand<ConfigCommand>({"config", "Get and set repository or global options",
                                  ConfigCommand::usageLines()});
  registerCommand<DiffCommand>({"diff", "Show changes between commits, commit and working tree, etc",
                                {"diff [<options>] [<commit>] [--] [<path>...]"}});
  registerCommand<HelpCommand>({"help", "Display help information about gitty",
                                {"help [-a | --all] [<command>]"}});
  registerCommand<InitCommand>({"init", "Create an empty Git repository or reinitialize an existing one",
                                {"init [-q | --quiet] [--bare] [-b <branch-name> | --initial-branch=<branch-name>] "
                                 "[<directory>]"}});
  registerCommand<LogCommand>({"log", "Show commit logs",
                               {"log [<options>] [<revision-range>] [[--] <path>...]"}});
  registerCommand<PushCommand>({"push", "Update remote refs along with associated objects",
                                {"push [<options>] [<repository> [<refspec>...]]"}});
  registerCommand<RemoteCommand>({"remote", "Manage set of tracked repositories", RemoteCommand::usageLines()});
  registerCommand<StatusCommand>({"status", "Show the working tree status",
                                  {"status [<options>] [--] [<pathspec>...]"}});
  registerCommand<VersionCommand>({"version", "Display version information about gitty", {"version"}});
}
