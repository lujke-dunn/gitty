#include "commands/command_option.h"
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <sstream>

namespace {
  constexpr size_t kOptionColumnWidth = 24;
  constexpr size_t kOptionGap = 2;

  std::string stripDashes(const std::string& flag) {
    size_t start = flag.find_first_not_of('-');
    return start == std::string::npos ? "" : flag.substr(start);
  }

  bool startsWith(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
  }

  CommandOption* findNumber(const OptionList& options) {
    for (const auto& option : options) {
      if (option->isNumber()) {
        return option.get();
      }
    }
    return nullptr;
  }

  bool isDigit(char c) {
    return c >= '0' && c <= '9';
  }

  CommandOption* findShort(const OptionList& options, char name) {
    for (const auto& option : options) {
      if (option->shortName() == name) {
        return option.get();
      }
    }
    return nullptr;
  }

  struct LongMatch {
    CommandOption* option = nullptr;
    bool negated = false;
  };

  LongMatch findLong(const OptionList& options, const std::string& name) {
    for (const auto& option : options) {
      if (option->longName() == name) {
        return {option.get(), false};
      }
    }
    if (startsWith(name, "no-")) {
      std::string positive = name.substr(3);
      for (const auto& option : options) {
        if (option->isNegatable() && option->longName() == positive) {
          return {option.get(), true};
        }
      }
    }

    std::vector<CommandOption*> candidates;
    for (const auto& option : options) {
      if (!option->longName().empty() && startsWith(option->longName(), name)) {
        candidates.push_back(option.get());
      }
    }
    if (candidates.size() == 1) {
      return {candidates.front(), false};
    }
    if (candidates.size() > 1) {
      throw OptionError("ambiguous option: " + name + " (could be --" + candidates[0]->longName() + " or --"
                        + candidates[1]->longName() + ")");
    }
    return {};
  }

  void applyValue(CommandOption& option, const std::string& value, const std::string& label) {
    try {
      option.apply(value);
    } catch (const OptionError& error) {
      throw OptionError(label + " " + error.what());
    }
  }

  void parseLong(const OptionList& options, const std::vector<std::string>& arguments, size_t& index) {
    std::string body = arguments[index].substr(2);
    std::optional<std::string> inlineValue;
    size_t equals = body.find('=');
    if (equals != std::string::npos) {
      inlineValue = body.substr(equals + 1);
      body = body.substr(0, equals);
    }

    if (body == "help") {
      throw HelpRequested(true);
    }

    LongMatch match = findLong(options, body);
    if (match.option == nullptr) {
      throw UnknownOptionError("unknown option `" + body + "'", arguments[index]);
    }
    CommandOption* option = match.option;

    if (match.negated) {
      if (inlineValue) {
        throw OptionError("option `" + body + "' takes no value");
      }
      option->negate();
      ++index;
      return;
    }

    if (!option->takesValue()) {
      if (inlineValue) {
        throw OptionError("option `" + option->longName() + "' takes no value");
      }
      option->apply("");
      ++index;
      return;
    }

    std::string label = "option `" + option->longName() + "'";
    if (inlineValue) {
      applyValue(*option, *inlineValue, label);
      ++index;
      return;
    }
    if (option->valueIsOptional()) {
      try {
        option->applyWithoutValue();
      } catch (const OptionError& error) {
        throw OptionError(label + " " + error.what());
      }
      ++index;
      return;
    }
    if (index + 1 >= arguments.size()) {
      throw OptionError("option `" + option->longName() + "' requires a value");
    }
    applyValue(*option, arguments[index + 1], label);
    index += 2;
  }

  void parseShortCluster(const OptionList& options, const std::vector<std::string>& arguments, size_t& index) {
    const std::string& cluster = arguments[index];
    for (size_t position = 1; position < cluster.size(); ++position) {
      char name = cluster[position];
      if (isDigit(name)) {
        if (CommandOption* number = findNumber(options)) {
          size_t end = position;
          while (end < cluster.size() && isDigit(cluster[end])) {
            ++end;
          }
          applyValue(*number, cluster.substr(position, end - position), "switch `" + std::string(1, name) + "'");
          position = end - 1;
          continue;
        }
      }
      CommandOption* option = findShort(options, name);
      if (option == nullptr) {
        if (name == 'h') {
          throw HelpRequested(false);
        }
        throw UnknownOptionError(std::string("unknown switch `") + name + "'", cluster);
      }
      if (!option->takesValue()) {
        option->apply("");
        continue;
      }
      std::string label = std::string("switch `") + name + "'";
      if (option->valueIsOptional()) {
        if (position + 1 < cluster.size()) {
          applyValue(*option, cluster.substr(position + 1), label);
        } else {
          try {
            option->applyWithoutValue();
          } catch (const OptionError& error) {
            throw OptionError(label + " " + error.what());
          }
        }
        ++index;
        return;
      }
      if (position + 1 < cluster.size()) {
        applyValue(*option, cluster.substr(position + 1), label);
        ++index;
        return;
      }
      if (index + 1 >= arguments.size()) {
        throw OptionError(std::string("switch `") + name + "' requires a value");
      }
      applyValue(*option, arguments[index + 1], label);
      index += 2;
      return;
    }
    ++index;
  }

  void appendHelpLine(std::ostringstream& out, const CommandOption& option) {
    std::string left = "    ";
    if (option.isNumber()) {
      left += "-<n>";
      out << left << std::string(kOptionColumnWidth - left.size() + kOptionGap, ' ') << option.getHelp() << "\n";
      return;
    }
    char shortName = option.shortName();
    std::string longName = option.longName();
    if (shortName != '\0') {
      left += std::string("-") + shortName;
      if (!longName.empty()) {
        left += ", ";
      }
    }
    if (!longName.empty()) {
      left += option.isNegatable() ? "--[no-]" + longName : "--" + longName;
    }
    if (option.takesValue() && !option.getValueName().empty()) {
      if (option.valueIsOptional()) {
        left += longName.empty() ? "[" + option.getValueName() + "]" : "[=" + option.getValueName() + "]";
      } else {
        left += " " + option.getValueName();
      }
    }

    out << left;
    size_t pad;
    if (left.size() <= kOptionColumnWidth) {
      pad = kOptionColumnWidth - left.size();
    } else {
      out << "\n";
      pad = kOptionColumnWidth;
    }
    out << std::string(pad + kOptionGap, ' ') << option.getHelp() << "\n";
  }
}

OptionError::OptionError(const std::string& message) : std::runtime_error(message) {}

UnknownOptionError::UnknownOptionError(const std::string& message, const std::string& argument)
  : OptionError(message), argument(argument) {}

CommandOption::CommandOption(const std::string& shortF, const std::string& longF, const std::string& help,
                             const std::string& valueName)
  : shortFlag(shortF), longFlag(longF), helpText(help), valueName(valueName) {}

void CommandOption::applyWithoutValue() {
  throw OptionError("requires a value");
}

void CommandOption::negate() {
  throw OptionError("option `no-" + longName() + "' isn't available");
}

char CommandOption::shortName() const {
  std::string name = stripDashes(shortFlag);
  return name.size() == 1 ? name[0] : '\0';
}

std::string CommandOption::longName() const {
  return stripDashes(longFlag);
}

BoolOption::BoolOption(const std::string& shortF, const std::string& longF, bool* val, const std::string& help)
  : CommandOption(shortF, longF, help), value(val), wasSet(false) {
  *value = false;
}

bool BoolOption::isNegatable() const {
  return !longName().empty() && !startsWith(longName(), "no-");
}

void BoolOption::apply(const std::string&) {
  *value = true;
  wasSet = true;
}

void BoolOption::negate() {
  *value = false;
  wasSet = true;
}

bool BoolOption::isSet() const {
  return *value;
}

IntOption::IntOption(const std::string& shortF, const std::string& longF, int* val, const std::string& help,
                     const std::string& valueName)
  : CommandOption(shortF, longF, help, valueName), value(val), wasSet(false) {}

void IntOption::apply(const std::string& text) {
  if (text.empty()) {
    throw OptionError("expects a numerical value");
  }
  errno = 0;
  char* end = nullptr;
  long parsed = std::strtol(text.c_str(), &end, 10);
  if (*end != '\0' || errno == ERANGE || parsed > INT_MAX || parsed < INT_MIN) {
    throw OptionError("expects a numerical value");
  }
  *value = static_cast<int>(parsed);
  wasSet = true;
}

bool IntOption::isSet() const {
  return wasSet;
}

StringOption::StringOption(const std::string& shortF, const std::string& longF, std::string* val,
                           const std::string& help, const std::string& valueName)
  : CommandOption(shortF, longF, help, valueName), value(val), wasSet(false) {}

void StringOption::apply(const std::string& text) {
  *value = text;
  wasSet = true;
}

bool StringOption::isSet() const {
  return wasSet;
}

MultiStringOption::MultiStringOption(const std::string& shortF, const std::string& longF,
                                     std::vector<std::string>* vals, const std::string& help,
                                     const std::string& valueName)
  : CommandOption(shortF, longF, help, valueName), values(vals) {}

void MultiStringOption::apply(const std::string& text) {
  values->push_back(text);
}

void MultiStringOption::negate() {
  values->clear();
}

bool MultiStringOption::isSet() const {
  return !values->empty();
}

OptionalStringOption::OptionalStringOption(const std::string& shortF, const std::string& longF, std::string* val,
                                           const std::string& implicit, const std::string& help,
                                           const std::string& valueName)
  : StringOption(shortF, longF, val, help, valueName), implicitValue(implicit) {}

void OptionalStringOption::applyWithoutValue() {
  apply(implicitValue);
}

CallbackOption::CallbackOption(const std::string& shortF, const std::string& longF, const std::string& help,
                               ArgumentMode mode, Handler handler, NegateHandler negateHandler,
                               const std::string& valueName)
  : CommandOption(shortF, longF, help, mode == ArgumentMode::None ? "" : valueName), mode(mode),
    handler(std::move(handler)), negateHandler(std::move(negateHandler)), wasSet(false) {}

void CallbackOption::apply(const std::string& value) {
  wasSet = true;
  if (mode == ArgumentMode::None) {
    handler(std::nullopt);
  } else {
    handler(value);
  }
}

void CallbackOption::applyWithoutValue() {
  if (mode == ArgumentMode::Required) {
    CommandOption::applyWithoutValue();
  }
  wasSet = true;
  handler(std::nullopt);
}

void CallbackOption::negate() {
  if (!negateHandler) {
    CommandOption::negate();
  }
  wasSet = true;
  negateHandler();
}

NumberOption::NumberOption(const std::string& help, std::function<void(const std::string&)> handler)
  : CommandOption("", "", help), handler(std::move(handler)), wasSet(false) {}

void NumberOption::apply(const std::string& value) {
  wasSet = true;
  handler(value);
}

std::vector<std::string> parseOptions(const OptionList& options, const std::vector<std::string>& arguments,
                                      bool stopAtNonOption) {
  return parseArguments(options, arguments, stopAtNonOption).positional;
}

ParsedArguments parseArguments(const OptionList& options, const std::vector<std::string>& arguments,
                               bool stopAtNonOption) {
  ParsedArguments parsed;
  std::vector<std::string>& positional = parsed.positional;
  size_t index = 0;
  while (index < arguments.size()) {
    const std::string& argument = arguments[index];
    if (argument == "--") {
      parsed.separatorIndex = positional.size();
      positional.insert(positional.end(), arguments.begin() + static_cast<long>(index) + 1, arguments.end());
      break;
    }
    if (argument.size() < 2 || argument[0] != '-') {
      if (stopAtNonOption) {
        positional.insert(positional.end(), arguments.begin() + static_cast<long>(index), arguments.end());
        break;
      }
      positional.push_back(argument);
      ++index;
      continue;
    }
    if (argument[1] == '-') {
      parseLong(options, arguments, index);
    } else {
      parseShortCluster(options, arguments, index);
    }
  }
  return parsed;
}

std::string formatUsage(const std::vector<std::string>& usageLines, const OptionList& options,
                        const std::string& program) {
  std::ostringstream out;
  for (size_t i = 0; i < usageLines.size(); ++i) {
    out << (i == 0 ? "usage: " : "   or: ") << program << " " << usageLines[i] << "\n";
  }
  if (usageLines.empty()) {
    out << "usage: " << program << " [<options>]\n";
  }
  out << "\n";
  if (!options.empty()) {
    for (const auto& option : options) {
      appendHelpLine(out, *option);
    }
    out << "\n";
  }
  return out.str();
}
