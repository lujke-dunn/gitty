#include "cli_helper.h"
#include "commands/cli.h"
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>

namespace fs = std::filesystem;

CliResult runGitty(std::vector<std::string> arguments) {
    arguments.insert(arguments.begin(), "gitty");
    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    int code = runCli(arguments);
    std::string out = testing::internal::GetCapturedStdout();
    std::string err = testing::internal::GetCapturedStderr();
    return CliResult{code, out, err};
}

CliTestEnvironment::CliTestEnvironment(const fs::path& root) {
    fs::create_directories(root / "home");
    variables.push_back(std::make_unique<ScopedEnv>("HOME", (root / "home").string()));
    variables.push_back(std::make_unique<ScopedEnv>("GIT_CEILING_DIRECTORIES", root.parent_path().string()));
    variables.push_back(std::make_unique<ScopedEnv>("GIT_CONFIG_NOSYSTEM", "1"));
    for (const char* name : {"XDG_CONFIG_HOME", "GIT_CONFIG_GLOBAL", "GIT_CONFIG_PARAMETERS", "GIT_DIR",
                             "GIT_WORK_TREE"}) {
        variables.push_back(std::make_unique<ScopedEnv>(name, std::nullopt));
    }
    cwd = std::make_unique<ScopedCwd>(root);
}

CliTestEnvironment::~CliTestEnvironment() {
    cwd.reset();
}

std::string readText(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}
