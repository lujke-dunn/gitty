#ifndef REMOTE_H
#define REMOTE_H

#include "config.h"
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

class RefspecError : public std::runtime_error {
  public:
    explicit RefspecError(const std::string& message);
};

struct Refspec {
  bool force = false;
  bool pattern = false;
  std::string source;
  std::string destination;

  static Refspec parse(const std::string& text);
  static std::optional<Refspec> tryParse(const std::string& text);
  static Refspec defaultFetch(const std::string& remoteName);

  std::string toString() const;
  bool matchesSource(const std::string& ref) const;
  bool matchesDestination(const std::string& ref) const;
  std::optional<std::string> mapToDestination(const std::string& sourceRef) const;
  std::optional<std::string> mapToSource(const std::string& destinationRef) const;
};

enum class UrlScheme { Http, Https, Ssh, Git, File, Local, Unknown };

struct RemoteUrl {
  std::string original;
  UrlScheme scheme = UrlScheme::Unknown;
  std::string user;
  std::string host;
  std::string port;
  std::string path;
  bool scpLike = false;

  static RemoteUrl parse(const std::string& url);

  bool isHttpFamily() const { return scheme == UrlScheme::Http || scheme == UrlScheme::Https; }
  bool isLocalFilesystem() const { return scheme == UrlScheme::File || scheme == UrlScheme::Local; }
};

class Remote {
  private:
    std::string name;
    std::vector<std::string> urls;
    std::vector<std::string> pushUrls;
    std::vector<std::string> configuredPushUrls;
    std::vector<Refspec> fetchRefspecs;
    std::vector<Refspec> pushRefspecs;
    std::string tagOpt;
    bool configured = false;

    RemoteUrl primaryUrl() const;

  public:
    Remote(const std::string& remoteName, const std::string& remoteUrl);
    Remote(const std::string& remoteName, const std::string& remoteUrl, const std::string& fetch);

    static Remote fromConfig(const Config& config, const std::string& remoteName);
    static Remote resolve(const Config& config, const std::string& nameOrUrl);
    static bool isConfigured(const Config& config, const std::string& remoteName);
    static std::vector<std::string> configuredNames(const Config& config);
    static bool isValidName(const std::string& remoteName);
    static std::string rewriteUrl(const Config& config, const std::string& url, bool forPush = false);

    const std::string& getName() const { return name; }
    std::string getUrl() const;
    const std::vector<std::string>& getUrls() const { return urls; }
    const std::vector<std::string>& getPushUrls() const { return pushUrls; }
    const std::vector<std::string>& getConfiguredPushUrls() const { return configuredPushUrls; }
    const std::vector<Refspec>& getFetchRefspecs() const { return fetchRefspecs; }
    const std::vector<Refspec>& getPushRefspecs() const { return pushRefspecs; }
    const std::string& getTagOpt() const { return tagOpt; }
    bool isConfigured() const { return configured; }

    std::optional<std::string> trackingRefFor(const std::string& remoteRef) const;

    bool isHTTP() const;
    bool isHTTPS() const;
    bool isSSH() const;
    bool isGitProtocol() const;
    bool isLocal() const;

    std::string getServiceUrl(const std::string& service) const;
};

#endif
