#include "core/credential.h"
#include "core/subprocess.h"
#include <cstdlib>
#include <fcntl.h>
#include <sstream>
#include <termios.h>
#include <unistd.h>

CredentialError::CredentialError(const std::string& message) : std::runtime_error(message) {}

namespace {
  constexpr const char* kGithubTokenUser = "x-access-token";

  bool isGithubHost(const std::string& host) {
    std::string name = host.substr(0, host.find(':'));
    const std::string suffix = ".github.com";
    return name == "github.com" ||
           (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0);
  }

  std::optional<std::string> nonEmptyEnv(const char* name) {
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') {
      return std::nullopt;
    }
    return std::string(value);
  }

  std::string trimNewline(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
      text.pop_back();
    }
    return text;
  }
}

std::string Credential::describe() const {
  std::string url = protocol + "://" + host;
  if (!path.empty()) {
    url += "/" + path;
  }
  return url;
}

CredentialManager::CredentialManager(const Config* config) {
  if (config == nullptr) {
    return;
  }
  for (const auto& helper : config->getAll("credential.helper")) {
    if (helper.empty()) {
      helpers.clear();
    } else {
      helpers.push_back(helper);
    }
  }
  configuredUsername = config->get("credential.username");
  configuredAskPass = config->get("core.askPass");
  useHttpPath = config->getBool("credential.useHttpPath").value_or(false);
}

std::string CredentialManager::helperCommand(const std::string& helper, const std::string& action) {
  if (!helper.empty() && helper[0] == '!') {
    return helper.substr(1) + " " + action;
  }
  if (!helper.empty() && helper[0] == '/') {
    return helper + " " + action;
  }
  return "git credential-" + helper + " " + action;
}

std::string CredentialManager::serialize(const Credential& credential, bool includePath) {
  std::string text;
  auto field = [&text](const std::string& key, const std::string& value) {
    if (!value.empty()) {
      text += key + "=" + value + "\n";
    }
  };
  field("protocol", credential.protocol);
  field("host", credential.host);
  if (includePath) {
    field("path", credential.path);
  }
  field("username", credential.username);
  field("password", credential.password);
  return text;
}

void CredentialManager::applyHelperOutput(const std::string& output, Credential& credential, bool& quit) {
  std::istringstream lines(output);
  std::string line;
  while (std::getline(lines, line)) {
    line = trimNewline(line);
    if (line.empty()) {
      break;
    }
    size_t equals = line.find('=');
    if (equals == std::string::npos) {
      continue;
    }
    std::string key = line.substr(0, equals);
    std::string value = line.substr(equals + 1);
    if (key == "username" && !value.empty()) {
      credential.username = value;
    } else if (key == "password" && !value.empty()) {
      credential.password = value;
    } else if (key == "quit") {
      quit = value == "1" || value == "true";
    }
  }
}

void CredentialManager::runHelper(const std::string& helper, const std::string& action, Credential& credential, bool& quit) const {
  ProcessResult result = runShellCommand(helperCommand(helper, action), serialize(credential, useHttpPath));
  if (action == "get" && result.succeeded()) {
    applyHelperOutput(result.output, credential, quit);
  }
}

void CredentialManager::broadcast(const std::string& action, const Credential& credential) const {
  if (credential.username.empty() && credential.password.empty()) {
    return;
  }
  for (const auto& helper : helpers) {
    Credential copy = credential;
    bool quit = false;
    runHelper(helper, action, copy, quit);
  }
}

std::optional<std::string> CredentialManager::askPassProgram() const {
  if (auto program = nonEmptyEnv("GIT_ASKPASS")) return program;
  if (configuredAskPass && !configuredAskPass->empty()) return configuredAskPass;
  if (auto program = nonEmptyEnv("SSH_ASKPASS")) return program;
  return std::nullopt;
}

std::string CredentialManager::prompt(const std::string& text, bool secret) const {
  if (auto program = askPassProgram()) {
    ProcessResult result = runProcess({*program, text});
    if (!result.succeeded()) {
      throw CredentialError("unable to read askpass response from '" + *program + "'");
    }
    return trimNewline(result.output);
  }

  std::string subject = text.substr(0, text.find_last_not_of(": ") + 1);
  const char* terminalPrompt = std::getenv("GIT_TERMINAL_PROMPT");
  if (terminalPrompt != nullptr && std::string(terminalPrompt) == "0") {
    throw CredentialError("could not read " + subject + ": terminal prompts disabled");
  }

  int tty = open("/dev/tty", O_RDWR | O_CLOEXEC);
  if (tty < 0) {
    throw CredentialError("could not read " + subject + ": No such device or address");
  }

  termios original{};
  bool restore = false;
  if (secret && tcgetattr(tty, &original) == 0) {
    termios silent = original;
    silent.c_lflag &= static_cast<tcflag_t>(~ECHO);
    restore = tcsetattr(tty, TCSAFLUSH, &silent) == 0;
  }

  ssize_t ignored = write(tty, text.data(), text.size());
  (void)ignored;
  std::string answer;
  char c;
  while (read(tty, &c, 1) == 1 && c != '\n') {
    answer.push_back(c);
  }
  if (restore) {
    tcsetattr(tty, TCSAFLUSH, &original);
    ignored = write(tty, "\n", 1);
  }
  close(tty);
  return trimNewline(answer);
}

Credential CredentialManager::fill(const Credential& request) const {
  Credential credential = request;
  if (credential.username.empty() && configuredUsername) {
    credential.username = *configuredUsername;
  }

  for (const auto& helper : helpers) {
    if (credential.isComplete()) {
      break;
    }
    bool quit = false;
    runHelper(helper, "get", credential, quit);
    if (quit) {
      throw CredentialError("credential helper '" + helper + "' told us to quit");
    }
  }

  if (!credential.isComplete() && isGithubHost(credential.host)) {
    if (auto token = nonEmptyEnv("GITHUB_TOKEN")) {
      if (credential.username.empty()) {
        credential.username = nonEmptyEnv("GITHUB_USERNAME").value_or(kGithubTokenUser);
      }
      credential.password = *token;
    }
  }

  std::string location = credential.protocol + "://" + credential.host;
  if (credential.username.empty()) {
    credential.username = prompt("Username for '" + location + "': ", false);
  }
  if (credential.password.empty()) {
    std::string userLocation = credential.protocol + "://" + credential.username + "@" + credential.host;
    credential.password = prompt("Password for '" + userLocation + "': ", true);
  }
  return credential;
}

void CredentialManager::approve(const Credential& credential) const {
  if (credential.isComplete()) {
    broadcast("store", credential);
  }
}

void CredentialManager::reject(const Credential& credential) const {
  broadcast("erase", credential);
}
