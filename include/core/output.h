#ifndef OUTPUT_H
#define OUTPUT_H

#include <optional>
#include <string>

class Config;

namespace ansi {
  inline constexpr const char* kReset = "\033[m";
  inline constexpr const char* kBold = "\033[1m";
  inline constexpr const char* kRed = "\033[31m";
  inline constexpr const char* kGreen = "\033[32m";
  inline constexpr const char* kYellow = "\033[33m";
  inline constexpr const char* kBlue = "\033[34m";
  inline constexpr const char* kMagenta = "\033[35m";
  inline constexpr const char* kCyan = "\033[36m";
  inline constexpr const char* kBoldRed = "\033[1;31m";
  inline constexpr const char* kBoldGreen = "\033[1;32m";
  inline constexpr const char* kBoldYellow = "\033[1;33m";
  inline constexpr const char* kBoldBlue = "\033[1;34m";
  inline constexpr const char* kBoldMagenta = "\033[1;35m";
  inline constexpr const char* kBoldCyan = "\033[1;36m";

  std::optional<std::string> parseColor(const std::string& spec);
  std::string wrap(const std::string& text, const std::string& color, bool enabled);
}

enum class ColorWhen { Never, Always, Auto };

std::optional<ColorWhen> parseColorWhen(const std::string& value);

bool isTerminal(int fd);

class OutputSettings {
  public:
    static bool useColor(const Config* config, const std::string& slot, std::optional<ColorWhen> override, int fd = 1);
    static std::optional<std::string> pagerCommand(const Config* config, const std::string& commandName);
};

class Pager {
  private:
    int childPid = -1;
    int savedStdout = -1;

  public:
    Pager() = default;
    Pager(const Pager&) = delete;
    Pager& operator=(const Pager&) = delete;
    ~Pager();

    bool start(const std::string& command);
    bool active() const { return childPid > 0; }
    void finish();

    static bool startForCommand(Pager& pager, const Config* config, const std::string& commandName, bool disabled);
};

#endif
