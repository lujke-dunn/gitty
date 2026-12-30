#ifndef COMMAND_OPTION_H
#define COMMAND_OPTION_H

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

class OptionError : public std::runtime_error {
  public:
    explicit OptionError(const std::string& message);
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
    virtual bool isNegatable() const { return false; }
    virtual void apply(const std::string& value) = 0;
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

using OptionList = std::vector<std::unique_ptr<CommandOption>>;

std::vector<std::string> parseOptions(const OptionList& options, const std::vector<std::string>& arguments,
                                      bool stopAtNonOption = false);

std::string formatUsage(const std::vector<std::string>& usageLines, const OptionList& options,
                        const std::string& program = "gitty");

#endif
