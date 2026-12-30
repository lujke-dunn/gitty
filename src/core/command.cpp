#include "commands/command.h"
#include <cstdlib>
#include <iostream>

namespace {
  constexpr int kFatalExitCode = 128;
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

void Command::parseArgs(int argc, char* argv[]) {
  int i = 1;

  while (i < argc) {
    std::string arg = argv[i];

    bool matched = false;
    for (auto& option : options) {
      if (option->matches(arg)) {
        i += option->parse(argc, argv, i);
        matched = true;
        break;
      }
    }

    if (!matched) {
      if (arg.size() > 1 && arg[0] == '-') {
        throw std::runtime_error("unknown option: " + arg);
      }
      positionalArgs.push_back(arg);
      i++;
    }
  }
}

int Command::run(int argc, char* argv[]) {
  try {
    parseArgs(argc, argv);
    if (requiresRepository()) {
      openRepository();
    }
    return execute();
  } catch (const std::exception& e) {
    std::cerr << "fatal: " << e.what() << std::endl;
    return kFatalExitCode;
  }
}

void Command::showHelp() {
  std::cout << "Options:" << std::endl;
  for (const auto& opt : options) {
    std::cout << "  ";
    if (!opt->getShortFlag().empty()) {
      std::cout << opt->getShortFlag();
      if (!opt->getLongFlag().empty()) {
        std::cout << ", ";
      }
    }
    if (!opt->getLongFlag().empty()) {
      std::cout << opt->getLongFlag();
    }
    std::cout << "\t" << opt->getHelp() << std::endl;
  }
}
