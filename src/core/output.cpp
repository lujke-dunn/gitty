#include "core/output.h"
#include "core/config.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {
  std::string lowercase(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
  }

  std::optional<std::string> colorCode(const std::string& word, bool background) {
    static const std::vector<std::string> names = {"black", "red", "green", "yellow", "blue", "magenta", "cyan", "white"};
    std::string base = word;
    bool bright = false;
    if (base.rfind("bright", 0) == 0) {
      bright = true;
      base = base.substr(6);
    }
    for (size_t i = 0; i < names.size(); ++i) {
      if (names[i] == base) {
        int code = static_cast<int>(i) + (background ? 40 : 30) + (bright ? 60 : 0);
        return std::to_string(code);
      }
    }
    if (bright) return std::nullopt;
    if (word == "default") return background ? "49" : "39";
    if (!word.empty() && word[0] == '#' && word.size() == 7) {
      for (size_t i = 1; i < word.size(); ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(word[i]))) return std::nullopt;
      }
      int r = std::stoi(word.substr(1, 2), nullptr, 16);
      int g = std::stoi(word.substr(3, 2), nullptr, 16);
      int b = std::stoi(word.substr(5, 2), nullptr, 16);
      return std::string(background ? "48" : "38") + ";2;" + std::to_string(r) + ";" + std::to_string(g) + ";" +
             std::to_string(b);
    }
    bool numeric = !word.empty();
    for (char c : word) numeric = numeric && std::isdigit(static_cast<unsigned char>(c));
    if (numeric) {
      int value = std::stoi(word);
      if (value < 0 || value > 255) return std::nullopt;
      if (value < 8) return std::to_string(value + (background ? 40 : 30));
      return std::string(background ? "48" : "38") + ";5;" + std::to_string(value);
    }
    return std::nullopt;
  }

  std::optional<int> attributeCode(const std::string& word, bool& negated) {
    static const std::vector<std::pair<std::string, int>> attributes = {
        {"bold", 1}, {"dim", 2}, {"italic", 3}, {"ul", 4}, {"blink", 5}, {"reverse", 7}, {"strike", 9}};
    std::string name = word;
    negated = false;
    if (name.rfind("no-", 0) == 0) {
      negated = true;
      name = name.substr(3);
    } else if (name.rfind("no", 0) == 0 && name.size() > 2) {
      negated = true;
      name = name.substr(2);
    }
    for (const auto& [attributeName, code] : attributes) {
      if (attributeName == name) return code;
    }
    return std::nullopt;
  }

  bool pagerInUse() {
    const char* value = std::getenv("GIT_PAGER_IN_USE");
    if (!value) return false;
    std::string text = lowercase(value);
    return text == "true" || text == "1" || text == "yes" || text == "on";
  }

  std::optional<ColorWhen> configuredColor(const Config* config, const std::string& name) {
    if (!config) return std::nullopt;
    auto value = config->get(name);
    if (!value) return std::nullopt;
    return parseColorWhen(*value);
  }
}

namespace ansi {
  std::optional<std::string> parseColor(const std::string& spec) {
    std::istringstream stream(spec);
    std::string word;
    std::vector<int> attributes;
    std::optional<std::string> foreground;
    std::optional<std::string> background;
    bool reset = false;
    bool sawAnything = false;

    while (stream >> word) {
      sawAnything = true;
      std::string lowered = lowercase(word);
      if (lowered == "normal") {
        if (!foreground) foreground = "";
        else if (!background) background = "";
        continue;
      }
      if (lowered == "reset") {
        reset = true;
        continue;
      }
      bool negated = false;
      if (auto attribute = attributeCode(lowered, negated)) {
        int code = negated ? (*attribute == 1 ? 22 : *attribute + 20) : *attribute;
        attributes.push_back(code);
        continue;
      }
      if (!foreground) {
        auto code = colorCode(lowered, false);
        if (!code) return std::nullopt;
        foreground = *code;
        continue;
      }
      if (!background) {
        auto code = colorCode(lowered, true);
        if (!code) return std::nullopt;
        background = *code;
        continue;
      }
      return std::nullopt;
    }
    if (!sawAnything) return std::string();

    std::vector<std::string> parts;
    if (reset) parts.push_back("");
    for (int attribute : attributes) parts.push_back(std::to_string(attribute));
    if (foreground && !foreground->empty()) parts.push_back(*foreground);
    if (background && !background->empty()) parts.push_back(*background);
    if (parts.empty()) return std::string();
    if (reset && parts.size() == 1) return std::string(kReset);

    std::string result = "\033[";
    for (size_t i = 0; i < parts.size(); ++i) {
      if (i > 0) result += ";";
      result += parts[i];
    }
    return result + "m";
  }

  std::string wrap(const std::string& text, const std::string& color, bool enabled) {
    if (!enabled || color.empty()) return text;
    return color + text + kReset;
  }
}

std::optional<ColorWhen> parseColorWhen(const std::string& value) {
  std::string lowered = lowercase(value);
  if (lowered == "always") return ColorWhen::Always;
  if (lowered == "never" || lowered == "false" || lowered == "no" || lowered == "off" || lowered == "0") {
    return ColorWhen::Never;
  }
  if (lowered == "auto" || lowered == "true" || lowered == "yes" || lowered == "on" || lowered == "1" ||
      lowered.empty()) {
    return ColorWhen::Auto;
  }
  return std::nullopt;
}

bool isTerminal(int fd) {
  if (fd == 1 && pagerInUse()) return true;
  return isatty(fd) != 0;
}

bool OutputSettings::useColor(const Config* config, const std::string& slot, std::optional<ColorWhen> override, int fd) {
  std::optional<ColorWhen> when = override;
  if (!when && !slot.empty()) when = configuredColor(config, "color." + slot);
  if (!when) when = configuredColor(config, "color.ui");
  ColorWhen decided = when.value_or(ColorWhen::Auto);
  if (decided == ColorWhen::Always) return true;
  if (decided == ColorWhen::Never) return false;
  if (!isTerminal(fd)) return false;
  const char* term = std::getenv("TERM");
  return !(term && std::string(term) == "dumb");
}

std::optional<std::string> OutputSettings::pagerCommand(const Config* config, const std::string& commandName) {
  if (!isatty(1)) return std::nullopt;

  std::optional<std::string> commandPager;
  if (config && !commandName.empty()) {
    if (auto value = config->get("pager." + commandName)) {
      auto when = parseColorWhen(*value);
      if (when == ColorWhen::Never) return std::nullopt;
      if (!when) commandPager = *value;
    }
  }

  std::optional<std::string> pager = commandPager;
  if (!pager) {
    if (const char* env = std::getenv("GIT_PAGER")) pager = env;
  }
  if (!pager && config) pager = config->get("core.pager");
  if (!pager) {
    if (const char* env = std::getenv("PAGER")) pager = env;
  }
  if (!pager) pager = "less";
  if (pager->empty() || *pager == "cat") return std::nullopt;
  return pager;
}

Pager::~Pager() {
  finish();
}

bool Pager::start(const std::string& command) {
  if (active()) return true;
  int fds[2];
  if (pipe(fds) != 0) return false;

  std::cout.flush();
  std::fflush(stdout);

  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return false;
  }
  if (pid == 0) {
    dup2(fds[0], STDIN_FILENO);
    close(fds[0]);
    close(fds[1]);
    setenv("LESS", std::getenv("LESS") ? std::getenv("LESS") : "FRX", 1);
    setenv("LV", std::getenv("LV") ? std::getenv("LV") : "-c", 1);
    execl("/bin/sh", "sh", "-c", command.c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }

  close(fds[0]);
  savedStdout = dup(STDOUT_FILENO);
  dup2(fds[1], STDOUT_FILENO);
  close(fds[1]);
  childPid = pid;
  setenv("GIT_PAGER_IN_USE", "true", 1);
  return true;
}

void Pager::finish() {
  if (!active()) return;
  std::cout.flush();
  std::fflush(stdout);
  if (savedStdout >= 0) {
    dup2(savedStdout, STDOUT_FILENO);
    close(savedStdout);
    savedStdout = -1;
  }
  int status = 0;
  waitpid(childPid, &status, 0);
  childPid = -1;
  unsetenv("GIT_PAGER_IN_USE");
}

bool Pager::startForCommand(Pager& pager, const Config* config, const std::string& commandName, bool disabled) {
  if (disabled) return false;
  auto command = OutputSettings::pagerCommand(config, commandName);
  if (!command) return false;
  return pager.start(*command);
}
