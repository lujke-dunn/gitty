#include "commands/config_command.h"
#include "core/lock_file.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <iostream>
#include <regex>

namespace {
  constexpr int kMissingExitCode = 1;
  constexpr int kNothingToUnsetExitCode = 5;
  constexpr int kLockExitCode = 255;

  std::string lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
  }

  [[noreturn]] void wrongArgumentCount(const std::string& expected) {
    throw CommandExit(kUsageExitCode, "error: wrong number of arguments, should be " + expected);
  }

  void requireCount(const std::vector<std::string>& args, size_t minimum, size_t maximum) {
    if (args.size() >= minimum && args.size() <= maximum) {
      return;
    }
    if (minimum == maximum) {
      wrongArgumentCount(std::to_string(minimum));
    }
    wrongArgumentCount("from " + std::to_string(minimum) + " to " + std::to_string(maximum));
  }

  std::string canonicalName(const std::string& name) {
    ConfigKey key = ConfigKey::parse(name);
    std::string canonical = key.section;
    if (!key.subsection.empty()) {
      canonical += "." + key.subsection;
    }
    return canonical + "." + key.key;
  }

  std::string validatedName(const std::string& name) {
    try {
      return canonicalName(name);
    } catch (const ConfigError& error) {
      throw CommandExit(kMissingExitCode, std::string("error: ") + error.what());
    }
  }

  std::optional<bool> parseBool(const std::string& value, bool hasValue) {
    if (!hasValue) {
      return true;
    }
    std::string lowered = lowercase(value);
    if (lowered == "true" || lowered == "yes" || lowered == "on") {
      return true;
    }
    if (lowered.empty() || lowered == "false" || lowered == "no" || lowered == "off") {
      return false;
    }
    errno = 0;
    char* end = nullptr;
    long long number = std::strtoll(value.c_str(), &end, 10);
    if (*end == '\0' && errno == 0) {
      return number != 0;
    }
    return std::nullopt;
  }

  std::string parseInt(const std::string& value, std::string& error) {
    if (value.empty()) {
      error = "invalid unit";
      return "";
    }
    errno = 0;
    char* end = nullptr;
    long long number = std::strtoll(value.c_str(), &end, 10);
    if (end == value.c_str()) {
      error = "invalid unit";
      return "";
    }
    long long factor = 1;
    std::string unit = lowercase(end);
    if (unit == "k") {
      factor = 1024LL;
    } else if (unit == "m") {
      factor = 1024LL * 1024;
    } else if (unit == "g") {
      factor = 1024LL * 1024 * 1024;
    } else if (!unit.empty()) {
      error = "invalid unit";
      return "";
    }
    if (errno == ERANGE || number > LLONG_MAX / factor || number < LLONG_MIN / factor) {
      error = "out of range";
      return "";
    }
    return std::to_string(number * factor);
  }

  std::function<bool(const std::string&)> valueMatcher(const std::optional<std::string>& pattern) {
    if (!pattern) {
      return [](const std::string&) { return true; };
    }
    bool negate = !pattern->empty() && pattern->front() == '!';
    std::string body = negate ? pattern->substr(1) : *pattern;
    std::shared_ptr<std::regex> regex;
    try {
      regex = std::make_shared<std::regex>(body, std::regex::extended);
    } catch (const std::regex_error&) {
      throw CommandExit(6, "error: invalid pattern: " + body);
    }
    return [regex, negate](const std::string& value) { return std::regex_search(value, *regex) != negate; };
  }

  std::optional<std::string> argumentAt(const std::vector<std::string>& args, size_t index) {
    return index < args.size() ? std::optional<std::string>(args[index]) : std::nullopt;
  }
}

ConfigCommand::ConfigCommand() {
  setSpec({"config", "Get and set repository or global options", usageLines()});
  addOption(std::make_unique<BoolOption>("", "--global", &useGlobal, "use global config file"));
  addOption(std::make_unique<BoolOption>("", "--local", &useLocal, "use repository config file"));
  addOption(std::make_unique<StringOption>("-f", "--file", &file, "use given config file", "<file>"));
  addOption(std::make_unique<BoolOption>("", "--get", &get, "get value: name [<value-pattern>]"));
  addOption(std::make_unique<BoolOption>("", "--get-all", &getAll, "get all values: key [<value-pattern>]"));
  addOption(std::make_unique<BoolOption>("", "--get-regexp", &getRegexp,
                                         "get values for regexp: name-regex [<value-pattern>]"));
  addOption(std::make_unique<BoolOption>("", "--replace-all", &replaceAll,
                                         "replace all matching variables: name value [<value-pattern>]"));
  addOption(std::make_unique<BoolOption>("", "--add", &add, "add a new variable: name value"));
  addOption(std::make_unique<BoolOption>("", "--unset", &unset, "remove a variable: name [<value-pattern>]"));
  addOption(std::make_unique<BoolOption>("", "--unset-all", &unsetAll,
                                         "remove all matches: name [<value-pattern>]"));
  addOption(std::make_unique<BoolOption>("", "--rename-section", &renameSection,
                                         "rename section: old-name new-name"));
  addOption(std::make_unique<BoolOption>("", "--remove-section", &removeSection, "remove a section: name"));
  addOption(std::make_unique<BoolOption>("-l", "--list", &list, "list all"));
  addOption(std::make_unique<StringOption>("", "--type", &type, "value is given this type", "<type>"));
  addOption(std::make_unique<BoolOption>("", "--bool", &typeBool, "value is \"true\" or \"false\""));
  addOption(std::make_unique<BoolOption>("", "--int", &typeInt, "value is decimal number"));
  addOption(std::make_unique<BoolOption>("", "--show-origin", &showOrigin,
                                         "show origin of config (file, standard input, blob, command line)"));
  auto fallback = std::make_unique<StringOption>("", "--default", &defaultValue,
                                                 "with --get, use default value when missing entry", "<value>");
  defaultOption = fallback.get();
  addOption(std::move(fallback));
}

std::vector<std::string> ConfigCommand::usageLines() {
  return {"config [<options>] <name> [<value> [<value-pattern>]]",
          "config [<options>] --get <name> [<value-pattern>]",
          "config [<options>] --get-all <name> [<value-pattern>]",
          "config [<options>] --get-regexp <name-regex> [<value-pattern>]",
          "config [<options>] --add <name> <value>",
          "config [<options>] --replace-all <name> <value> [<value-pattern>]",
          "config [<options>] --unset <name> [<value-pattern>]",
          "config [<options>] --unset-all <name> [<value-pattern>]",
          "config [<options>] --rename-section <old-name> <new-name>",
          "config [<options>] --remove-section <name>",
          "config [<options>] -l | --list"};
}

std::string ConfigCommand::resolvedType() const {
  int chosen = (typeBool ? 1 : 0) + (typeInt ? 1 : 0) + (type.empty() ? 0 : 1);
  if (chosen > 1) {
    throw CommandExit(kUsageExitCode, "error: only one type at a time");
  }
  if (typeBool) return "bool";
  if (typeInt) return "int";
  if (!type.empty() && type != "bool" && type != "int") {
    throw CommandExit(kUsageExitCode, "error: unrecognized --type argument, " + type);
  }
  return type;
}

void ConfigCommand::resolveLocation() {
  try {
    repo = Repository::discoverFromCwd();
  } catch (const NotARepositoryError&) {
    repo.reset();
  }

  int locations = (useGlobal ? 1 : 0) + (useLocal ? 1 : 0) + (file.empty() ? 0 : 1);
  if (locations > 1) {
    throw CommandExit(kUsageExitCode, "error: only one config file at a time");
  }
  explicitLocation = locations == 1;

  if (!file.empty()) {
    writeTarget = file;
    return;
  }
  if (useGlobal) {
    std::vector<fs::path> globals = Config::globalConfigPaths();
    if (globals.empty()) {
      throw std::runtime_error("$HOME not set");
    }
    writeTarget = globals.back();
    if (globals.size() > 1 && !fs::exists(globals.back()) && fs::exists(globals.front())) {
      writeTarget = globals.front();
    }
    return;
  }
  if (useLocal && !repo) {
    throw std::runtime_error("--local can only be used inside a git repository");
  }
  if (repo) {
    writeTarget = repo->getGitDir() / "config";
  }
}

Config ConfigCommand::readerConfig() const {
  if (!file.empty() || useLocal) {
    return Config(writeTarget);
  }
  if (useGlobal) {
    std::vector<fs::path> globals = Config::globalConfigPaths();
    fs::path top = globals.back();
    globals.pop_back();
    return Config(top, globals);
  }
  if (repo) {
    return Config::forRepository(repo->getGitDir());
  }
  std::vector<fs::path> globals = Config::globalConfigPaths();
  if (globals.empty()) {
    Config config(fs::path{});
    config.withCommandLineOverrides();
    return config;
  }
  fs::path top = globals.back();
  globals.pop_back();
  Config config(top, globals);
  config.withCommandLineOverrides();
  return config;
}

Config ConfigCommand::writerConfig() const {
  if (writeTarget.empty()) {
    throw std::runtime_error("not in a git directory");
  }
  return Config(writeTarget);
}

std::string ConfigCommand::displayOrigin(const fs::path& path) const {
  if (repo && path == repo->getGitDir() / "config") {
    fs::path relative = path.lexically_relative(repo->getWorkTree());
    std::string text = relative.generic_string();
    if (!relative.empty() && text.rfind("..", 0) != 0) {
      return text;
    }
  }
  return path.string();
}

std::string ConfigCommand::canonicalValue(const std::string& name, const std::string& value, bool hasValue,
                                          const std::string& originSuffix) const {
  std::string kind = resolvedType();
  if (kind == "bool") {
    auto parsed = parseBool(value, hasValue);
    if (!parsed) {
      throw std::runtime_error("bad boolean config value '" + value + "' for '" + name + "'");
    }
    return *parsed ? "true" : "false";
  }
  if (kind == "int") {
    std::string error;
    std::string parsed = parseInt(value, error);
    if (!error.empty()) {
      throw std::runtime_error("bad numeric config value '" + value + "' for '" + name + "'" + originSuffix + ": "
                               + error);
    }
    return parsed;
  }
  return value;
}

int ConfigCommand::doGet(const std::vector<std::string>& args, bool all) {
  requireCount(args, 1, 2);
  std::string name = validatedName(args[0]);
  auto matches = valueMatcher(argumentAt(args, 1));
  Config config = readerConfig();

  std::vector<std::string> values;
  for (const auto& entry : config.list()) {
    if (entry.name != name || !matches(entry.value)) {
      continue;
    }
    std::string suffix = entry.fromCommandLine ? "" : " in file " + displayOrigin(entry.origin);
    std::string value = canonicalValue(name, entry.value, entry.hasValue, suffix);
    values.push_back(showOrigin ? (entry.fromCommandLine ? "command line:" : "file:" + displayOrigin(entry.origin))
                                      + "\t" + value
                                : value);
  }

  if (values.empty()) {
    if (defaultOption != nullptr && defaultOption->isSet()) {
      std::cout << canonicalValue(name, defaultValue, true, "") << std::endl;
      return 0;
    }
    return kMissingExitCode;
  }
  if (all) {
    for (const auto& value : values) {
      std::cout << value << "\n";
    }
  } else {
    std::cout << values.back() << "\n";
  }
  std::cout << std::flush;
  return 0;
}

int ConfigCommand::doGetRegexp(const std::vector<std::string>& args) {
  requireCount(args, 1, 2);
  std::regex namePattern;
  try {
    namePattern = std::regex(args[0], std::regex::extended);
  } catch (const std::regex_error&) {
    throw CommandExit(6, "error: invalid key pattern: " + args[0]);
  }
  auto matches = valueMatcher(argumentAt(args, 1));
  bool found = false;
  for (const auto& entry : readerConfig().list()) {
    if (!std::regex_search(entry.name, namePattern) || !matches(entry.value)) {
      continue;
    }
    found = true;
    if (showOrigin) {
      std::cout << (entry.fromCommandLine ? "command line:" : "file:" + displayOrigin(entry.origin)) << "\t";
    }
    std::cout << entry.name;
    if (entry.hasValue || !resolvedType().empty()) {
      std::cout << " " << canonicalValue(entry.name, entry.value, entry.hasValue, "");
    }
    std::cout << "\n";
  }
  std::cout << std::flush;
  return found ? 0 : kMissingExitCode;
}

int ConfigCommand::doList() {
  if (explicitLocation && !fs::exists(writeTarget)) {
    throw std::runtime_error("unable to read config file '" + writeTarget.string() + "': No such file or directory");
  }
  for (const auto& entry : readerConfig().list()) {
    if (showOrigin) {
      std::cout << (entry.fromCommandLine ? "command line:" : "file:" + displayOrigin(entry.origin)) << "\t";
    }
    std::cout << entry.name;
    if (entry.hasValue) {
      std::cout << "=" << entry.value;
    }
    std::cout << "\n";
  }
  std::cout << std::flush;
  return 0;
}

int ConfigCommand::doSet(const std::vector<std::string>& args) {
  std::string name = validatedName(args[0]);
  std::string value = canonicalValue(name, args[1], true, "");
  Config writer = writerConfig();

  if (args.size() == 3) {
    if (writer.replaceMatching(name, value, valueMatcher(args[2])) == 0) {
      writer.add(name, value);
    }
    return 0;
  }
  if (writer.getAll(name).size() > 1) {
    throw CommandExit(kNothingToUnsetExitCode,
                      "warning: " + args[0] + " has multiple values\n"
                      "error: cannot overwrite multiple values with a single value\n"
                      "       Use a regexp, --add or --replace-all to change " + args[0] + ".");
  }
  writer.set(name, value);
  return 0;
}

int ConfigCommand::doAdd(const std::vector<std::string>& args) {
  requireCount(args, 2, 2);
  std::string name = validatedName(args[0]);
  writerConfig().add(name, canonicalValue(name, args[1], true, ""));
  return 0;
}

int ConfigCommand::doReplaceAll(const std::vector<std::string>& args) {
  requireCount(args, 2, 3);
  std::string name = validatedName(args[0]);
  std::string value = canonicalValue(name, args[1], true, "");
  Config writer = writerConfig();
  writer.unsetMatching(name, valueMatcher(argumentAt(args, 2)));
  writer.add(name, value);
  return 0;
}

int ConfigCommand::doUnset(const std::vector<std::string>& args, bool all) {
  requireCount(args, 1, 2);
  std::string name = validatedName(args[0]);
  auto matches = valueMatcher(argumentAt(args, 1));
  Config writer = writerConfig();

  std::vector<std::string> values = writer.getAll(name);
  size_t matching = static_cast<size_t>(std::count_if(values.begin(), values.end(), matches));
  if (matching == 0) {
    return kNothingToUnsetExitCode;
  }
  if (!all && matching > 1) {
    throw CommandExit(kNothingToUnsetExitCode, "warning: " + args[0] + " has multiple values");
  }
  writer.unsetMatching(name, matches);
  return 0;
}

int ConfigCommand::doRemoveSection(const std::vector<std::string>& args) {
  requireCount(args, 1, 1);
  bool removed = false;
  try {
    removed = writerConfig().removeSection(args[0]);
  } catch (const ConfigError&) {
    removed = false;
  }
  if (!removed) {
    throw std::runtime_error("no such section: " + args[0]);
  }
  return 0;
}

int ConfigCommand::doRenameSection(const std::vector<std::string>& args) {
  requireCount(args, 2, 2);
  try {
    ConfigKey::parseSection(args[1]);
  } catch (const ConfigError&) {
    throw CommandExit(kLockExitCode, "error: invalid section name: " + args[1]);
  }
  bool renamed = false;
  try {
    renamed = writerConfig().renameSection(args[0], args[1]);
  } catch (const ConfigError&) {
    renamed = false;
  }
  if (!renamed) {
    throw std::runtime_error("no such section: " + args[0]);
  }
  return 0;
}

int ConfigCommand::execute() {
  int actions = get + getAll + getRegexp + add + replaceAll + unset + unsetAll + list + removeSection + renameSection;
  if (actions > 1) {
    throw CommandExit(kUsageExitCode, "error: only one action at a time");
  }
  resolvedType();
  resolveLocation();

  try {
    if (list) {
      requireCount(positionalArgs, 0, 0);
      return doList();
    }
    if (get) return doGet(positionalArgs, false);
    if (getAll) return doGet(positionalArgs, true);
    if (getRegexp) return doGetRegexp(positionalArgs);
    if (add) return doAdd(positionalArgs);
    if (replaceAll) return doReplaceAll(positionalArgs);
    if (unset) return doUnset(positionalArgs, false);
    if (unsetAll) return doUnset(positionalArgs, true);
    if (removeSection) return doRemoveSection(positionalArgs);
    if (renameSection) return doRenameSection(positionalArgs);

    if (positionalArgs.empty()) {
      throw CommandExit(kUsageExitCode, "error: no action specified");
    }
    if (positionalArgs.size() == 1) {
      return doGet(positionalArgs, false);
    }
    requireCount(positionalArgs, 2, 3);
    return doSet(positionalArgs);
  } catch (const LockError&) {
    throw CommandExit(kLockExitCode,
                      "error: could not lock config file " + displayOrigin(writeTarget) + ": File exists");
  }
}
