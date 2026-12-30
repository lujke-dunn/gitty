#include "core/subprocess.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

SubprocessError::SubprocessError(const std::string& message) : std::runtime_error(message) {}

namespace {
  constexpr int kExecFailedExitCode = 127;

  class Pipe {
    public:
      int fds[2] = {-1, -1};

      Pipe() {
        if (pipe(fds) != 0) {
          throw SubprocessError(std::string("pipe failed: ") + std::strerror(errno));
        }
        fcntl(fds[0], F_SETFD, FD_CLOEXEC);
        fcntl(fds[1], F_SETFD, FD_CLOEXEC);
      }

      ~Pipe() {
        closeEnd(0);
        closeEnd(1);
      }

      void closeEnd(int end) {
        if (fds[end] >= 0) {
          close(fds[end]);
          fds[end] = -1;
        }
      }
  };

  std::vector<std::string> buildEnvironment(const std::map<std::string, std::optional<std::string>>& overrides) {
    std::vector<std::string> result;
    for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
      std::string variable(*entry);
      std::string name = variable.substr(0, variable.find('='));
      if (overrides.count(name) == 0) {
        result.push_back(variable);
      }
    }
    for (const auto& [name, value] : overrides) {
      if (value) {
        result.push_back(name + "=" + *value);
      }
    }
    return result;
  }

  void ignoreSigpipe(int fd) {
#ifdef F_SETNOSIGPIPE
    fcntl(fd, F_SETNOSIGPIPE, 1);
#else
    (void)fd;
    signal(SIGPIPE, SIG_IGN);
#endif
  }

  void appendAvailable(int fd, std::string& target, bool& open) {
    char buffer[16384];
    ssize_t count = read(fd, buffer, sizeof(buffer));
    if (count > 0) {
      target.append(buffer, static_cast<size_t>(count));
    } else if (count == 0 || (errno != EINTR && errno != EAGAIN)) {
      open = false;
    }
  }
}

ProcessResult runProcess(const std::vector<std::string>& argv, const std::string& input, const ProcessOptions& options) {
  if (argv.empty()) {
    throw SubprocessError("cannot run an empty command");
  }

  std::vector<std::string> environmentStrings = buildEnvironment(options.environment);
  std::vector<char*> environmentPointers;
  for (auto& variable : environmentStrings) environmentPointers.push_back(variable.data());
  environmentPointers.push_back(nullptr);

  std::vector<std::string> argumentStrings = argv;
  std::vector<char*> argumentPointers;
  for (auto& argument : argumentStrings) argumentPointers.push_back(argument.data());
  argumentPointers.push_back(nullptr);

  std::string directory = options.workingDirectory ? options.workingDirectory->string() : "";

  Pipe stdinPipe;
  Pipe stdoutPipe;
  Pipe stderrPipe;

  pid_t pid = fork();
  if (pid < 0) {
    throw SubprocessError(std::string("fork failed: ") + std::strerror(errno));
  }
  if (pid == 0) {
    dup2(stdinPipe.fds[0], STDIN_FILENO);
    dup2(stdoutPipe.fds[1], STDOUT_FILENO);
    if (options.captureStderr) {
      dup2(stderrPipe.fds[1], STDERR_FILENO);
    }
    if (!directory.empty() && chdir(directory.c_str()) != 0) {
      _exit(kExecFailedExitCode);
    }
    environ = environmentPointers.data();
    execvp(argumentPointers[0], argumentPointers.data());
    _exit(kExecFailedExitCode);
  }

  stdinPipe.closeEnd(0);
  stdoutPipe.closeEnd(1);
  stderrPipe.closeEnd(1);
  if (!options.captureStderr) {
    stderrPipe.closeEnd(0);
  }

  ignoreSigpipe(stdinPipe.fds[1]);
  fcntl(stdinPipe.fds[1], F_SETFL, fcntl(stdinPipe.fds[1], F_GETFL) | O_NONBLOCK);

  ProcessResult result;
  size_t written = 0;
  bool stdoutOpen = true;
  bool stderrOpen = options.captureStderr;
  if (input.empty()) {
    stdinPipe.closeEnd(1);
  }

  while (stdoutOpen || stderrOpen || stdinPipe.fds[1] >= 0) {
    std::vector<pollfd> descriptors;
    if (stdinPipe.fds[1] >= 0) descriptors.push_back({stdinPipe.fds[1], POLLOUT, 0});
    if (stdoutOpen) descriptors.push_back({stdoutPipe.fds[0], POLLIN, 0});
    if (stderrOpen) descriptors.push_back({stderrPipe.fds[0], POLLIN, 0});

    if (poll(descriptors.data(), descriptors.size(), -1) < 0) {
      if (errno == EINTR) continue;
      break;
    }

    for (const auto& descriptor : descriptors) {
      if (descriptor.revents == 0) continue;
      if (descriptor.fd == stdinPipe.fds[1]) {
        ssize_t count = write(descriptor.fd, input.data() + written, input.size() - written);
        if (count > 0) {
          written += static_cast<size_t>(count);
        } else if (count < 0 && errno != EAGAIN && errno != EINTR) {
          written = input.size();
        }
        if (written >= input.size() || (descriptor.revents & (POLLERR | POLLHUP))) {
          stdinPipe.closeEnd(1);
        }
      } else if (descriptor.fd == stdoutPipe.fds[0]) {
        appendAvailable(descriptor.fd, result.output, stdoutOpen);
      } else {
        appendAvailable(descriptor.fd, result.errorOutput, stderrOpen);
      }
    }
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) {
      throw SubprocessError(std::string("waitpid failed: ") + std::strerror(errno));
    }
  }
  if (WIFEXITED(status)) {
    result.exitCode = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status)) {
    result.exitCode = 128 + WTERMSIG(status);
  }
  return result;
}

ProcessResult runShellCommand(const std::string& command, const std::string& input, const ProcessOptions& options) {
  return runProcess({"/bin/sh", "-c", command}, input, options);
}

std::string shellQuote(const std::string& argument) {
  std::string quoted = "'";
  for (char c : argument) {
    if (c == '\'') {
      quoted += "'\\''";
    } else {
      quoted.push_back(c);
    }
  }
  quoted.push_back('\'');
  return quoted;
}
