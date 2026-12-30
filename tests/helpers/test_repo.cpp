#include "test_repo.h"
#include "commands/command.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <sys/wait.h>

namespace fs = std::filesystem;

static std::string generateTempDirName() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<> dis(1000000, 9999999);

    std::ostringstream oss;
    oss << "gitty_test_" << dis(gen);
    return oss.str();
}

TestRepo::TestRepo() {
    fs::path tempDir = fs::temp_directory_path() / generateTempDirName();
    fs::create_directories(tempDir);
    tempPath = fs::canonical(tempDir).string();
}

TestRepo::~TestRepo() {
    try {
        if (!tempPath.empty() && fs::exists(tempPath)) {
            fs::remove_all(tempPath);
        }
    } catch (const std::exception& e) {
        std::cout << e.what() << std::endl;
    }
}

std::string TestRepo::getPath() const {
    return tempPath;
}

fs::path TestRepo::gitDir() const {
    return fs::path(tempPath) / ".git";
}

fs::path TestRepo::initGitDir() const {
    fs::path dotGit = gitDir();
    fs::create_directories(dotGit / "objects");
    fs::create_directories(dotGit / "refs" / "heads");
    fs::create_directories(dotGit / "refs" / "tags");
    std::ofstream(dotGit / "HEAD") << "ref: refs/heads/master\n";
    return dotGit;
}

void TestRepo::writeFile(const std::string &path, const std::string &content) {
    fs::path fullPath = fs::path(tempPath) / path;

    fs::create_directories(fullPath.parent_path());

    std::ofstream file(fullPath, std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open file for writing: " + fullPath.string());
    }

    file << content;
    file.close();
}

std::string TestRepo::readFile(const std::string &path) {
    fs::path fullPath = fs::path(tempPath) / path;

    std::ifstream file(fullPath, std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open file for reading: " + fullPath.string());
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

std::string TestRepo::runGit(const std::string& arguments, int* exitCode) const {
    std::string full = "cd '" + tempPath + "' && git " + arguments + " 2>&1";
    std::array<char, 4096> buffer{};
    std::string result;
    FILE* pipe = popen(full.c_str(), "r");
    if (!pipe) {
        if (exitCode) *exitCode = -1;
        return "";
    }
    while (fgets(buffer.data(), buffer.size(), pipe) != nullptr) {
        result += buffer.data();
    }
    int status = pclose(pipe);
    if (exitCode) *exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return result;
}

bool TestRepo::gitAvailable() {
    return std::system("git --version > /dev/null 2>&1") == 0;
}

ScopedEnv::ScopedEnv(const std::string& name, const std::optional<std::string>& value) : name(name) {
    if (const char* existing = std::getenv(name.c_str())) {
        previous = existing;
    }
    if (value) {
        setenv(name.c_str(), value->c_str(), 1);
    } else {
        unsetenv(name.c_str());
    }
}

ScopedEnv::~ScopedEnv() {
    if (previous) {
        setenv(name.c_str(), previous->c_str(), 1);
    } else {
        unsetenv(name.c_str());
    }
}

ScopedCwd::ScopedCwd(const fs::path& directory) : previous(fs::current_path()) {
    fs::current_path(directory);
}

ScopedCwd::~ScopedCwd() {
    std::error_code ignored;
    fs::current_path(previous, ignored);
}

int runCommand(Command& command, std::vector<std::string> arguments) {
    std::vector<char*> argv;
    for (auto& argument : arguments) argv.push_back(argument.data());
    return command.run(static_cast<int>(argv.size()), argv.data());
}
