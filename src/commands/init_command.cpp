#include "commands/init_command.h"
#include "core/config.h"
#include "core/lock_file.h"
#include <filesystem>
#include <iostream>
#include <vector>

namespace fs = std::filesystem;

InitCommand::InitCommand(const std::string& path) : path(path) {}

int InitCommand::execute() {
  fs::path rootPath = fs::absolute(path);
  fs::path gitDir = rootPath / ".git";

  try {
    for (const char* dir : {"objects", "refs/heads", "refs/tags"}) {
      fs::create_directories(gitDir / dir);
    }

    if (!fs::exists(gitDir / "HEAD")) {
      writeFileAtomically(gitDir / "HEAD", "ref: refs/heads/master\n");
    }

    Config repositoryConfig(gitDir / "config");
    repositoryConfig.set("core.repositoryformatversion", "0");
    repositoryConfig.set("core.filemode", "true");
    repositoryConfig.set("core.bare", "false");
  } catch (const std::exception& error) {
    std::cerr << "fatal: " << error.what() << std::endl;
    return 1;
  }

  std::cout << "Initialized empty git repository in " << gitDir << std::endl;
  return 0;
}
