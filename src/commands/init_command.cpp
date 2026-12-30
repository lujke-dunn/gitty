#include "commands/init_command.h"
#include "core/config.h"
#include "core/lock_file.h"
#include "core/refs.h"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sys/stat.h>
#include <vector>

namespace fs = std::filesystem;

namespace {
  constexpr const char* kDefaultBranch = "master";

  constexpr const char* kDescription = "Unnamed repository; edit this file 'description' to name the repository.\n";

  constexpr const char* kExclude =
      "# git ls-files --others --exclude-from=.git/info/exclude\n"
      "# Lines that start with '#' are comments.\n"
      "# For a project mostly in C, the following would be a good set of\n"
      "# exclude patterns (uncomment them if you want to use them):\n"
      "# *.[oa]\n"
      "# *~\n";

  constexpr const char* kDefaultBranchHint =
      "hint: Using 'master' as the name for the initial branch. This default branch name\n"
      "hint: is subject to change. To configure the initial branch name to use in all\n"
      "hint: of your new repositories, which will suppress this warning, call:\n"
      "hint:\n"
      "hint: \tgitty config --global init.defaultBranch <name>\n"
      "hint:\n"
      "hint: Names commonly chosen instead of 'master' are 'main', 'trunk' and\n"
      "hint: 'development'. The just-created branch can be renamed via this command:\n"
      "hint:\n"
      "hint: \tgitty branch -m <name>\n"
      "hint:\n"
      "hint: Disable this message with \"gitty config advice.defaultBranchName false\"\n";

  void writeIfMissing(const fs::path& path, const std::string& content) {
    if (!fs::exists(path)) {
      writeFileAtomically(path, content);
    }
  }

  bool fileModeIsTrusted(const fs::path& gitDir) {
    fs::path probe = gitDir / "config.filemode-probe";
    writeFileAtomically(probe, "");
    struct stat before {};
    struct stat after {};
    bool trusted = false;
    if (stat(probe.c_str(), &before) == 0 && chmod(probe.c_str(), before.st_mode ^ S_IXUSR) == 0
        && stat(probe.c_str(), &after) == 0) {
      trusted = (before.st_mode & S_IXUSR) != (after.st_mode & S_IXUSR);
    }
    std::error_code ignored;
    fs::remove(probe, ignored);
    return trusted;
  }

  fs::path displayPath(const fs::path& path) {
    std::error_code error;
    fs::path resolved = fs::weakly_canonical(path, error);
    return error ? path.lexically_normal() : resolved;
  }

  std::string withTrailingSlash(const fs::path& path) {
    std::string text = path.string();
    if (text.empty() || text.back() != '/') {
      text += '/';
    }
    return text;
  }
}

InitCommand::InitCommand() {
  addOption(std::make_unique<BoolOption>("-q", "--quiet", &quiet, "be quiet"));
  addOption(std::make_unique<BoolOption>("", "--bare", &bare, "create a bare repository"));
  addOption(std::make_unique<StringOption>("-b", "--initial-branch", &initialBranch,
                                           "override the name of the initial branch", "<name>"));
}

InitCommand::InitCommand(const std::string& path) : InitCommand() {
  defaultDirectory = path;
}

std::string InitCommand::resolveInitialBranch(const fs::path& gitDir, bool& fromDefault) const {
  fromDefault = false;
  if (!initialBranch.empty()) {
    return initialBranch;
  }
  Config settings = Config::forRepository(gitDir);
  if (auto configured = settings.get("init.defaultBranch"); configured && !configured->empty()) {
    return *configured;
  }
  fromDefault = settings.getBool("advice.defaultBranchName").value_or(true);
  return kDefaultBranch;
}

int InitCommand::execute() {
  if (positionalArgs.size() > 1) {
    usageError();
  }

  const char* gitDirOverride = std::getenv("GIT_DIR");
  const char* workTreeOverride = std::getenv("GIT_WORK_TREE");
  std::string directory = !positionalArgs.empty() ? positionalArgs[0] : defaultDirectory.value_or(".");

  fs::path rootPath = fs::absolute(directory);
  fs::path gitDir = bare ? rootPath : rootPath / ".git";
  if (gitDirOverride != nullptr && *gitDirOverride != '\0') {
    gitDir = fs::absolute(gitDirOverride);
    if (positionalArgs.empty() && workTreeOverride != nullptr && *workTreeOverride != '\0') {
      rootPath = fs::absolute(workTreeOverride);
    }
  }

  if (!initialBranch.empty() && !Refs::isValidBranchName(initialBranch)) {
    throw std::runtime_error("invalid initial branch name: '" + initialBranch + "'");
  }

  std::error_code mkdirError;
  fs::create_directories(rootPath, mkdirError);
  if (mkdirError) {
    throw std::runtime_error("cannot mkdir " + directory + ": " + mkdirError.message());
  }

  bool reinitialize = fs::exists(gitDir / "HEAD");

  for (const char* dir : {"objects/info", "objects/pack", "refs/heads", "refs/tags", "hooks", "info"}) {
    fs::create_directories(gitDir / dir);
  }
  writeIfMissing(gitDir / "description", kDescription);
  writeIfMissing(gitDir / "info" / "exclude", kExclude);

  if (!reinitialize) {
    bool fromDefault = false;
    std::string branch = resolveInitialBranch(gitDir, fromDefault);
    if (!Refs::isValidBranchName(branch)) {
      throw std::runtime_error("invalid initial branch name: '" + branch + "'");
    }
    if (fromDefault && !quiet) {
      std::cerr << kDefaultBranchHint;
    }
    writeFileAtomically(gitDir / "HEAD", "ref: refs/heads/" + branch + "\n");
  } else if (!initialBranch.empty()) {
    std::cerr << "warning: re-init: ignored --initial-branch=" << initialBranch << std::endl;
  }

  Config repositoryConfig(gitDir / "config");
  std::vector<std::pair<std::string, std::string>> defaults = {
    {"core.repositoryformatversion", "0"},
    {"core.filemode", fileModeIsTrusted(gitDir) ? "true" : "false"},
    {"core.bare", bare ? "true" : "false"},
  };
  if (!bare) {
    defaults.emplace_back("core.logallrefupdates", "true");
  }
  for (const auto& [name, value] : defaults) {
    if (!repositoryConfig.get(name)) {
      repositoryConfig.set(name, value);
    }
  }
  if (!reinitialize && fs::exists(gitDir / "CoNfIg") && !repositoryConfig.get("core.ignorecase")) {
    repositoryConfig.set("core.ignorecase", "true");
  }

  if (!quiet) {
    std::cout << (reinitialize ? "Reinitialized existing" : "Initialized empty") << " Git repository in "
              << withTrailingSlash(displayPath(gitDir)) << std::endl;
  }
  return 0;
}
