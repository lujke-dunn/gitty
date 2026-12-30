#ifndef SUBPROCESS_H
#define SUBPROCESS_H

#include <filesystem>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class SubprocessError : public std::runtime_error {
  public:
    explicit SubprocessError(const std::string& message);
};

struct ProcessOptions {
  std::map<std::string, std::optional<std::string>> environment;
  std::optional<fs::path> workingDirectory;
  bool captureStderr = false;
};

struct ProcessResult {
  int exitCode = -1;
  std::string output;
  std::string errorOutput;

  bool succeeded() const { return exitCode == 0; }
};

ProcessResult runProcess(const std::vector<std::string>& argv,
                         const std::string& input = "",
                         const ProcessOptions& options = {});

ProcessResult runShellCommand(const std::string& command,
                              const std::string& input = "",
                              const ProcessOptions& options = {});

std::string shellQuote(const std::string& argument);

#endif
