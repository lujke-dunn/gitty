#ifndef A_GIT_CLONE_TEST_REPO_H
#define A_GIT_CLONE_TEST_REPO_H
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

class TestRepo {
private:
    std::string tempPath;
public:
    TestRepo();
    ~TestRepo();

    std::string getPath() const;
    std::filesystem::path gitDir() const;
    std::filesystem::path initGitDir() const;
    void writeFile(const std::string& path, const std::string& content);
    std::string readFile(const std::string& path);
    std::string runGit(const std::string& arguments, int* exitCode = nullptr) const;

    static bool gitAvailable();
};

class ScopedEnv {
private:
    std::string name;
    std::optional<std::string> previous;
public:
    ScopedEnv(const std::string& name, const std::optional<std::string>& value);
    ~ScopedEnv();
};

class ScopedCwd {
private:
    std::filesystem::path previous;
public:
    explicit ScopedCwd(const std::filesystem::path& directory);
    ~ScopedCwd();
};

int runCommand(class Command& command, std::vector<std::string> arguments);

#endif
