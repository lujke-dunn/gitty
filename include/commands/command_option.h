#ifndef COMMAND_OPTION_H
#define COMMAND_OPTION_H

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

class OptionError : public std::runtime_error {
  public:
    explicit OptionError(const std::string& message);
};

class UnknownOptionError : public OptionError {
  private:
    std::string argument;

  public:
    UnknownOptionError(const std::string& message, const std::string& argument);
    const std::string& getArgument() const { return argument; }
};

class HelpRequested : public std::exception {
  private:
    bool full;

  public:
    explicit HelpRequested(bool full) : full(full) {}
    bool isFull() const { return full; }
    const char* what() const noexcept override { return "help requested"; }
};

class CommandOption {
  protected:
    std::string shortFlag;
    std::string longFlag;
    std::string helpText;
    std::string valueName;

  public:
    CommandOption(const std::string& shortF, const std::string& longF, const std::string& help,
                  const std::string& valueName = "");
    virtual ~CommandOption() = default;

    virtual bool takesValue() const = 0;
    virtual bool valueIsOptional() const { return false; }
    virtual bool isNumber() const { return false; }
    virtual bool isNegatable() const { return false; }
    virtual void apply(const std::string& value) = 0;
    virtual void applyWithoutValue();
    virtual void negate();
    virtual bool isSet() const = 0;

    char shortName() const;
    std::string longName() const;

    std::string getShortFlag() const { return shortFlag; }
    std::string getLongFlag() const { return longFlag; }
    std::string getHelp() const { return helpText; }
    std::string getValueName() const { return valueName; }
};

class BoolOption : public CommandOption {
  private:
    bool* value;
    bool wasSet;

  public:
    BoolOption(const std::string& shortF, const std::string& longF, bool* val, const std::string& help);

    bool takesValue() const override { return false; }
    bool isNegatable() const override;
    void apply(const std::string& value) override;
    void negate() override;
    bool isSet() const override;
};

class IntOption : public CommandOption {
  private:
    int* value;
    bool wasSet;

  public:
    IntOption(const std::string& shortF, const std::string& longF, int* val, const std::string& help,
              const std::string& valueName = "<n>");

    bool takesValue() const override { return true; }
    void apply(const std::string& value) override;
    bool isSet() const override;
};

class StringOption : public CommandOption {
  private:
    std::string* value;
    bool wasSet;

  public:
    StringOption(const std::string& shortF, const std::string& longF, std::string* val, const std::string& help,
                 const std::string& valueName = "<value>");

    bool takesValue() const override { return true; }
    void apply(const std::string& value) override;
    bool isSet() const override;
};

class MultiStringOption : public CommandOption {
  private:
    std::vector<std::string>* values;

  public:
    MultiStringOption(const std::string& shortF, const std::string& longF, std::vector<std::string>* vals,
                      const std::string& help, const std::string& valueName = "<value>");

    bool takesValue() const override { return true; }
    bool isNegatable() const override { return true; }
    void apply(const std::string& value) override;
    void negate() override;
    bool isSet() const override;
};

class OptionalStringOption : public StringOption {
  private:
    std::string implicitValue;

  public:
    OptionalStringOption(const std::string& shortF, const std::string& longF, std::string* val,
                         const std::string& implicit, const std::string& help,
                         const std::string& valueName = "<value>");

    bool valueIsOptional() const override { return true; }
    void applyWithoutValue() override;
};

enum class ArgumentMode { None, Required, Optional };

class CallbackOption : public CommandOption {
  public:
    using Handler = std::function<void(const std::optional<std::string>&)>;
    using NegateHandler = std::function<void()>;

  private:
    ArgumentMode mode;
    Handler handler;
    NegateHandler negateHandler;
    bool wasSet;

  public:
    CallbackOption(const std::string& shortF, const std::string& longF, const std::string& help, ArgumentMode mode,
                   Handler handler, NegateHandler negateHandler = nullptr, const std::string& valueName = "<value>");

    bool takesValue() const override { return mode != ArgumentMode::None; }
    bool valueIsOptional() const override { return mode == ArgumentMode::Optional; }
    bool isNegatable() const override { return negateHandler != nullptr && !longName().empty(); }
    void apply(const std::string& value) override;
    void applyWithoutValue() override;
    void negate() override;
    bool isSet() const override { return wasSet; }
};

class NumberOption : public CommandOption {
  private:
    std::function<void(const std::string&)> handler;
    bool wasSet;

  public:
    NumberOption(const std::string& help, std::function<void(const std::string&)> handler);

    bool takesValue() const override { return true; }
    bool isNumber() const override { return true; }
    void apply(const std::string& value) override;
    bool isSet() const override { return wasSet; }
};

using OptionList = std::vector<std::unique_ptr<CommandOption>>;

struct ParsedArguments {
  std::vector<std::string> positional;
  std::optional<size_t> separatorIndex;
};

ParsedArguments parseArguments(const OptionList& options, const std::vector<std::string>& arguments,
                               bool stopAtNonOption = false);

std::vector<std::string> parseOptions(const OptionList& options, const std::vector<std::string>& arguments,
                                      bool stopAtNonOption = false);

std::string formatUsage(const std::vector<std::string>& usageLines, const OptionList& options,
                        const std::string& program = "gitty");

#endif
