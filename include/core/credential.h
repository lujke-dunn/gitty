#ifndef CREDENTIAL_H
#define CREDENTIAL_H

#include "core/config.h"
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

class CredentialError : public std::runtime_error {
  public:
    explicit CredentialError(const std::string& message);
};

struct Credential {
  std::string protocol;
  std::string host;
  std::string path;
  std::string username;
  std::string password;

  bool isComplete() const { return !username.empty() && !password.empty(); }
  std::string describe() const;
};

class CredentialManager {
  private:
    std::vector<std::string> helpers;
    std::optional<std::string> configuredUsername;
    std::optional<std::string> configuredAskPass;
    bool useHttpPath = false;

    void runHelper(const std::string& helper, const std::string& action, Credential& credential, bool& quit) const;
    void broadcast(const std::string& action, const Credential& credential) const;
    std::optional<std::string> askPassProgram() const;
    std::string prompt(const std::string& text, bool secret) const;

  public:
    explicit CredentialManager(const Config* config);

    const std::vector<std::string>& getHelpers() const { return helpers; }

    Credential fill(const Credential& request) const;
    void approve(const Credential& credential) const;
    void reject(const Credential& credential) const;

    static std::string helperCommand(const std::string& helper, const std::string& action);
    static std::string serialize(const Credential& credential, bool includePath);
    static void applyHelperOutput(const std::string& output, Credential& credential, bool& quit);
};

#endif
