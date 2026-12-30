#ifndef A_GIT_CLONE_CLI_HELPER_H
#define A_GIT_CLONE_CLI_HELPER_H

#include "test_repo.h"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct CliResult {
    int code;
    std::string out;
    std::string err;
};

CliResult runGitty(std::vector<std::string> arguments);

class CliTestEnvironment {
private:
    std::vector<std::unique_ptr<ScopedEnv>> variables;
    std::unique_ptr<ScopedCwd> cwd;

public:
    explicit CliTestEnvironment(const std::filesystem::path& root);
    ~CliTestEnvironment();
};

std::string readText(const std::filesystem::path& path);

#endif
