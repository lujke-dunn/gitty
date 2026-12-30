#include "commands/cli.h"
#include "commands/command_factory.h"
#include "core/config.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <sstream>

namespace {
  constexpr int kSimilarityFloor = 7;
  constexpr int kUnknownCommandExitCode = 1;

  class EnvironmentGuard {
    private:
      std::vector<std::pair<std::string, std::optional<std::string>>> saved;
      fs::path originalDirectory;
      GlobalOptions originalOptions;

      void remember(const std::string& name) {
        for (const auto& entry : saved) {
          if (entry.first == name) {
            return;
          }
        }
        const char* current = std::getenv(name.c_str());
        saved.emplace_back(name, current ? std::optional<std::string>(current) : std::nullopt);
      }

    public:
      EnvironmentGuard() : originalDirectory(fs::current_path()), originalOptions(globalOptions()) {}

      ~EnvironmentGuard() {
        for (const auto& [name, value] : saved) {
          if (value) {
            setenv(name.c_str(), value->c_str(), 1);
          } else {
            unsetenv(name.c_str());
          }
        }
        std::error_code ignored;
        fs::current_path(originalDirectory, ignored);
        globalOptions() = originalOptions;
      }

      void set(const std::string& name, const std::string& value) {
        remember(name);
        setenv(name.c_str(), value.c_str(), 1);
      }

      void track(const std::string& name) {
        remember(name);
      }
  };

  std::optional<std::string> optionValue(const std::vector<std::string>& arguments, size_t& index,
                                         const std::string& longName) {
    const std::string& argument = arguments[index];
    std::string withEquals = longName + "=";
    if (argument.rfind(withEquals, 0) == 0) {
      return argument.substr(withEquals.size());
    }
    if (argument == longName) {
      if (index + 1 >= arguments.size()) {
        return std::nullopt;
      }
      return arguments[++index];
    }
    return std::nullopt;
  }

  int missingValue(const std::string& option) {
    std::cerr << "no directory given for '" << option << "' option\n" << mainUsage();
    return kUsageExitCode;
  }

  int dispatch(const std::string& name, const std::vector<std::string>& arguments, size_t commandIndex) {
    std::unique_ptr<Command> command = CommandFactory::create(name);
    if (!command) {
      std::cerr << unknownCommandMessage(name);
      return kUnknownCommandExitCode;
    }
    std::vector<std::string> commandArguments(arguments.begin() + static_cast<long>(commandIndex), arguments.end());
    std::vector<char*> argv;
    for (auto& argument : commandArguments) {
      argv.push_back(argument.data());
    }
    argv.push_back(nullptr);
    return command->run(static_cast<int>(commandArguments.size()), argv.data());
  }
}

std::string gittyVersion() {
  return GITTY_VERSION;
}

std::string mainUsage() {
  return "usage: gitty [-v | --version] [-h | --help] [-C <path>] [-c <name>=<value>]\n"
         "             [-p | --paginate | -P | --no-pager] [--git-dir=<path>]\n"
         "             [--work-tree=<path>] <command> [<args>]\n";
}

std::string mainHelp() {
  std::vector<CommandSpec> specs = CommandFactory::all();
  size_t width = 0;
  for (const auto& spec : specs) {
    width = std::max(width, spec.name.size());
  }

  std::ostringstream out;
  out << mainUsage() << "\nThese are the available gitty commands:\n\n";
  for (const auto& spec : specs) {
    out << "   " << spec.name << std::string(width + 3 - spec.name.size(), ' ') << spec.summary << "\n";
  }
  out << "\nSee 'gitty help <command>' or 'gitty <command> --help' to read about a specific subcommand.\n";
  return out.str();
}

int levenshtein(const std::string& first, const std::string& second, int swapCost, int substitutionCost,
                int insertionCost, int deletionCost) {
  size_t columns = second.size() + 1;
  std::vector<int> previousPrevious(columns), previous(columns), current(columns);
  for (size_t j = 0; j < columns; ++j) {
    previous[j] = static_cast<int>(j) * insertionCost;
  }
  for (size_t i = 0; i < first.size(); ++i) {
    current[0] = static_cast<int>(i + 1) * deletionCost;
    for (size_t j = 0; j < second.size(); ++j) {
      current[j + 1] = previous[j] + substitutionCost * (first[i] != second[j]);
      if (i > 0 && j > 0 && first[i - 1] == second[j] && first[i] == second[j - 1]
          && current[j + 1] > previousPrevious[j - 1] + swapCost) {
        current[j + 1] = previousPrevious[j - 1] + swapCost;
      }
      current[j + 1] = std::min(current[j + 1], previous[j + 1] + deletionCost);
      current[j + 1] = std::min(current[j + 1], current[j] + insertionCost);
    }
    std::swap(previousPrevious, previous);
    std::swap(previous, current);
  }
  return previous[second.size()];
}

std::vector<std::string> similarCommands(const std::string& unknown) {
  std::vector<std::pair<int, std::string>> scored;
  for (const auto& spec : CommandFactory::all()) {
    int score = spec.name.rfind(unknown, 0) == 0 ? 0 : levenshtein(unknown, spec.name, 0, 2, 1, 3) + 1;
    scored.emplace_back(score, spec.name);
  }
  std::stable_sort(scored.begin(), scored.end(),
                   [](const auto& a, const auto& b) { return a.first < b.first; });

  std::vector<std::string> suggestions;
  if (scored.empty()) {
    return suggestions;
  }
  int best = scored.front().first;
  if (best >= kSimilarityFloor) {
    return suggestions;
  }
  for (const auto& [score, name] : scored) {
    if (score != best) {
      break;
    }
    suggestions.push_back(name);
  }
  return suggestions;
}

std::string unknownCommandMessage(const std::string& unknown) {
  std::ostringstream out;
  out << "gitty: '" << unknown << "' is not a gitty command. See 'gitty --help'.\n";
  std::vector<std::string> suggestions = similarCommands(unknown);
  if (!suggestions.empty()) {
    out << "\n" << (suggestions.size() == 1 ? "The most similar command is" : "The most similar commands are") << "\n";
    for (const auto& suggestion : suggestions) {
      out << "\t" << suggestion << "\n";
    }
  }
  return out.str();
}

HelpCommand::HelpCommand() {
  addOption(std::make_unique<BoolOption>("-a", "--all", &all, "print all available commands"));
}

int HelpCommand::execute() {
  if (positionalArgs.empty() || all) {
    std::cout << mainHelp();
    return 0;
  }
  std::unique_ptr<Command> command = CommandFactory::create(positionalArgs[0]);
  if (!command) {
    std::cerr << unknownCommandMessage(positionalArgs[0]);
    return kUnknownCommandExitCode;
  }
  command->showHelp();
  return 0;
}

int VersionCommand::execute() {
  std::cout << "gitty version " << gittyVersion() << std::endl;
  return 0;
}

int runCli(const std::vector<std::string>& arguments) {
  CommandFactory::initializeCommands();
  EnvironmentGuard guard;
  guard.track("GIT_DIR");
  guard.track("GIT_WORK_TREE");
  guard.track("GIT_CONFIG_PARAMETERS");

  size_t index = 1;
  while (index < arguments.size()) {
    const std::string& argument = arguments[index];
    if (argument.empty() || argument[0] != '-') {
      break;
    }
    if (argument == "-h" || argument == "--help") {
      std::cout << mainHelp();
      return 0;
    }
    if (argument == "-v" || argument == "--version") {
      std::cout << "gitty version " << gittyVersion() << std::endl;
      return 0;
    }
    if (argument == "-P" || argument == "--no-pager") {
      globalOptions().noPager = true;
      globalOptions().paginate = false;
    } else if (argument == "-p" || argument == "--paginate") {
      globalOptions().paginate = true;
      globalOptions().noPager = false;
    } else if (argument == "-C") {
      if (index + 1 >= arguments.size()) {
        return missingValue("-C");
      }
      const std::string& directory = arguments[++index];
      if (!directory.empty()) {
        std::error_code error;
        fs::current_path(directory, error);
        if (error) {
          std::cerr << "fatal: cannot change to '" << directory << "': " << std::strerror(error.value()) << std::endl;
          return kFatalExitCode;
        }
      }
    } else if (argument == "-c") {
      if (index + 1 >= arguments.size()) {
        std::cerr << "-c expects a configuration string\n" << mainUsage();
        return kUsageExitCode;
      }
      try {
        Config::addCommandLineOverride(arguments[++index]);
      } catch (const ConfigError& error) {
        std::cerr << "error: " << error.what() << "\nfatal: unable to parse command-line config" << std::endl;
        return kFatalExitCode;
      }
    } else if (argument == "--git-dir" || argument.rfind("--git-dir=", 0) == 0) {
      auto value = optionValue(arguments, index, "--git-dir");
      if (!value) {
        return missingValue("--git-dir");
      }
      guard.set("GIT_DIR", fs::absolute(*value).lexically_normal().string());
    } else if (argument == "--work-tree" || argument.rfind("--work-tree=", 0) == 0) {
      auto value = optionValue(arguments, index, "--work-tree");
      if (!value) {
        return missingValue("--work-tree");
      }
      guard.set("GIT_WORK_TREE", fs::absolute(*value).lexically_normal().string());
    } else {
      std::cerr << "unknown option: " << argument << "\n" << mainUsage();
      return kUsageExitCode;
    }
    ++index;
  }

  if (index >= arguments.size()) {
    std::cout << mainHelp();
    return 1;
  }

  return dispatch(arguments[index], arguments, index);
}
