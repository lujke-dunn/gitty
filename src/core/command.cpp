#include "commands/command.h"
#include <cstdlib>
#include <iostream>

UsageError::UsageError(const std::string& message, const std::string& usageText)
  : std::runtime_error(message), usageText(usageText) {}

CommandExit::CommandExit(int code, const std::string& message) : std::runtime_error(message), code(code) {}

GlobalOptions& globalOptions() {
  static GlobalOptions options;
  return options;
}

void Command::addOption(std::unique_ptr<CommandOption> option) {
  options.push_back(std::move(option));
}

std::string Command::getConfigValue(const std::string& section, const std::string& key, const std::string& defaultValue) {
  if (!config) return defaultValue;
  return config->getOr(section + "." + key, defaultValue);
}

std::string Command::getEditor() {
  if (const char* gitEditor = std::getenv("GIT_EDITOR")) return gitEditor;

  std::string editor = getConfigValue("core", "editor");
  if (!editor.empty()) return editor;

  if (const char* visual = std::getenv("VISUAL")) return visual;
  if (const char* editorEnv = std::getenv("EDITOR")) return editorEnv;

  return "vi";
}

void Command::openRepository() {
  repository = Repository::discoverFromCwd();
  rootPath = repository->getWorkTree();
  gitPath = repository->getGitDir();
  dbPath = repository->getObjectsDir();
  config = std::make_unique<Config>(Config::forRepository(gitPath));
}

std::string Command::toRepoRelative(const std::string& userPath) const {
  return repository->toRepoRelative(userPath);
}

void Command::setupPager(const std::string& commandName) {
  if (globalOptions().noPager || pager.active()) {
    return;
  }
  Pager::startForCommand(pager, config.get(), commandName, false);
}

std::optional<std::string> Command::configuredPager() const {
  if (!config || !spec) {
    return std::nullopt;
  }
  return config->get("pager." + spec->name);
}

std::string Command::usage() const {
  if (spec) {
    return formatUsage(spec->usage, options);
  }
  return formatUsage({}, options);
}

void Command::showHelp() const {
  std::cout << usage();
}

void Command::usageError(const std::string& message) const {
  throw UsageError(message, usage());
}

std::vector<std::string> Command::parseSubcommandOptions(const OptionList& subOptions,
                                                         const std::vector<std::string>& arguments,
                                                         const std::vector<std::string>& usageLines,
                                                         bool stopAtNonOption) const {
  try {
    return parseOptions(subOptions, arguments, stopAtNonOption);
  } catch (const OptionError& error) {
    throw UsageError(error.what(), formatUsage(usageLines, subOptions));
  } catch (const HelpRequested& help) {
    std::cout << formatUsage(usageLines, subOptions);
    throw CommandExit(help.isFull() ? 0 : kUsageExitCode);
  }
}

void Command::parseArgs(int argc, char* argv[]) {
  std::vector<std::string> arguments(argv + 1, argv + argc);
  ParsedArguments parsed = parseArguments(options, arguments, stopsAtFirstPositional());
  positionalArgs = std::move(parsed.positional);
  separatorIndex = parsed.separatorIndex;
}

std::vector<std::string> Command::argumentsBeforeSeparator() const {
  size_t end = separatorIndex.value_or(positionalArgs.size());
  return std::vector<std::string>(positionalArgs.begin(), positionalArgs.begin() + static_cast<long>(end));
}

std::vector<std::string> Command::argumentsAfterSeparator() const {
  if (!separatorIndex) {
    return {};
  }
  return std::vector<std::string>(positionalArgs.begin() + static_cast<long>(*separatorIndex), positionalArgs.end());
}

int Command::run(int argc, char* argv[]) {
  try {
    try {
      parseArgs(argc, argv);
    } catch (const UnknownOptionError& error) {
      if (unknownOptionIsFatal()) {
        throw std::runtime_error("unrecognized argument: " + error.getArgument());
      }
      usageError(error.what());
    } catch (const OptionError& error) {
      usageError(error.what());
    } catch (const HelpRequested& help) {
      showHelp();
      return help.isFull() ? 0 : kUsageExitCode;
    }
    if (requiresRepository()) {
      openRepository();
    }
    if (!globalOptions().noPager && spec) {
      std::optional<std::string> configured = configuredPager();
      bool configuredOn = configured && parseColorWhen(*configured) != ColorWhen::Never;
      if (globalOptions().paginate || configuredOn) {
        setupPager(spec->name);
      }
    }
    int status = execute();
    pager.finish();
    return status;
  } catch (const UsageError& error) {
    std::string message = error.what();
    if (!message.empty()) {
      std::cerr << "error: " << message << "\n";
    }
    std::cerr << error.getUsage() << std::flush;
    return kUsageExitCode;
  } catch (const CommandExit& exit) {
    std::string message = exit.what();
    if (!message.empty()) {
      std::cerr << message << std::endl;
    }
    return exit.getCode();
  } catch (const std::exception& e) {
    std::cerr << "fatal: " << e.what() << std::endl;
    return kFatalExitCode;
  }
}
