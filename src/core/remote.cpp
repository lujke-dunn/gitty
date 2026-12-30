#include "core/remote.h"
#include "core/refs.h"
#include <algorithm>
#include <cctype>

namespace {
  bool startsWith(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
  }

  bool endsWith(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
  }

  std::string lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
  }

  void splitHostPort(const std::string& authority, RemoteUrl& url) {
    std::string hostPort = authority;
    size_t at = hostPort.rfind('@');
    if (at != std::string::npos) {
      std::string userInfo = hostPort.substr(0, at);
      hostPort = hostPort.substr(at + 1);
      size_t colon = userInfo.find(':');
      url.hasUser = true;
      url.user = percentDecode(userInfo.substr(0, colon));
      if (colon != std::string::npos) {
        url.password = percentDecode(userInfo.substr(colon + 1));
        url.hasPassword = true;
      }
    }
    if (startsWith(hostPort, "[")) {
      size_t close = hostPort.find(']');
      if (close != std::string::npos) {
        url.host = hostPort.substr(1, close - 1);
        if (close + 1 < hostPort.size() && hostPort[close + 1] == ':') {
          url.port = hostPort.substr(close + 2);
        }
        return;
      }
    }
    size_t colon = hostPort.rfind(':');
    if (colon != std::string::npos) {
      url.host = hostPort.substr(0, colon);
      url.port = hostPort.substr(colon + 1);
    } else {
      url.host = hostPort;
    }
  }

  int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  UrlScheme schemeFromName(const std::string& name) {
    std::string scheme = lowercase(name);
    if (scheme == "http") return UrlScheme::Http;
    if (scheme == "https") return UrlScheme::Https;
    if (scheme == "ssh" || scheme == "git+ssh" || scheme == "ssh+git") return UrlScheme::Ssh;
    if (scheme == "git") return UrlScheme::Git;
    if (scheme == "file") return UrlScheme::File;
    return UrlScheme::Unknown;
  }
}

RemoteUrl RemoteUrl::parse(const std::string& text) {
  RemoteUrl url;
  url.original = text;

  size_t separator = text.find("://");
  if (separator != std::string::npos) {
    url.schemeName = text.substr(0, separator);
    url.scheme = schemeFromName(url.schemeName);
    std::string rest = text.substr(separator + 3);
    if (url.scheme == UrlScheme::File) {
      size_t slash = rest.find('/');
      url.host = slash == std::string::npos ? rest : rest.substr(0, slash);
      url.path = slash == std::string::npos ? "" : rest.substr(slash);
      return url;
    }
    size_t slash = rest.find('/');
    splitHostPort(rest.substr(0, slash), url);
    url.path = slash == std::string::npos ? "" : rest.substr(slash);
    return url;
  }

  size_t colon = text.find(':');
  size_t slash = text.find('/');
  if (startsWith(text, "[")) {
    size_t close = text.find(']');
    if (close != std::string::npos) {
      colon = text.find(':', close);
    }
  }
  bool scpLike = colon != std::string::npos && colon > 0 && (slash == std::string::npos || colon < slash);
  if (scpLike) {
    url.scheme = UrlScheme::Ssh;
    url.scpLike = true;
    std::string authority = text.substr(0, colon);
    size_t at = authority.rfind('@');
    if (at != std::string::npos) {
      url.user = authority.substr(0, at);
      url.hasUser = true;
      authority = authority.substr(at + 1);
    }
    if (startsWith(authority, "[") && endsWith(authority, "]")) {
      authority = authority.substr(1, authority.size() - 2);
    }
    url.host = authority;
    url.path = text.substr(colon + 1);
    return url;
  }

  url.scheme = UrlScheme::Local;
  url.path = text;
  return url;
}

std::string RemoteUrl::hostWithPort() const {
  std::string bracketed = host.find(':') != std::string::npos ? "[" + host + "]" : host;
  return port.empty() ? bracketed : bracketed + ":" + port;
}

std::string RemoteUrl::withoutCredentials() const {
  if (schemeName.empty()) {
    return original;
  }
  return schemeName + "://" + hostWithPort() + path;
}

std::string percentDecode(const std::string& text) {
  std::string decoded;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '%' && i + 2 < text.size()) {
      int high = hexDigit(text[i + 1]);
      int low = hexDigit(text[i + 2]);
      if (high >= 0 && low >= 0) {
        decoded.push_back(static_cast<char>((high << 4) | low));
        i += 2;
        continue;
      }
    }
    decoded.push_back(text[i]);
  }
  return decoded;
}

std::string anonymizeUrl(const std::string& url) {
  RemoteUrl parsed = RemoteUrl::parse(url);
  if (parsed.schemeName.empty() || !parsed.hasUser) {
    return url;
  }
  return parsed.withoutCredentials();
}

bool isLocalUrl(const std::string& url) {
  return RemoteUrl::parse(url).isLocalFilesystem();
}

Remote::Remote(const std::string& remoteName, const std::string& remoteUrl) : name(remoteName) {
  if (!remoteUrl.empty()) {
    urls.push_back(remoteUrl);
    pushUrls.push_back(remoteUrl);
  }
}

Remote::Remote(const std::string& remoteName, const std::string& remoteUrl, const std::string& fetch)
  : Remote(remoteName, remoteUrl) {
  if (!fetch.empty()) {
    fetchRefspecs.push_back(Refspec::parse(fetch));
  }
}

std::string Remote::rewriteUrl(const Config& config, const std::string& url, bool forPush) {
  std::string key = forPush ? "pushinsteadof" : "insteadof";
  std::string bestBase;
  size_t bestLength = 0;
  bool found = false;
  for (const auto& base : config.subsections("url")) {
    for (const auto& prefix : config.getAll("url." + base + "." + key)) {
      if (startsWith(url, prefix) && (!found || prefix.size() > bestLength)) {
        bestBase = base;
        bestLength = prefix.size();
        found = true;
      }
    }
  }
  if (!found) {
    return url;
  }
  return bestBase + url.substr(bestLength);
}

bool Remote::isConfigured(const Config& config, const std::string& remoteName) {
  auto names = config.subsections("remote");
  return std::find(names.begin(), names.end(), remoteName) != names.end();
}

std::vector<std::string> Remote::configuredNames(const Config& config) {
  return config.subsections("remote");
}

bool Remote::isValidName(const std::string& remoteName) {
  return !remoteName.empty() && Refs::isValidRefName("refs/remotes/" + remoteName + "/test");
}

Remote Remote::resolve(const Config& config, const std::string& nameOrUrl) {
  Remote remote(nameOrUrl, "");
  std::string prefix = "remote." + nameOrUrl + ".";
  remote.configured = isConfigured(config, nameOrUrl);

  if (remote.configured) {
    for (const auto& url : config.getAll(prefix + "url")) {
      remote.urls.push_back(rewriteUrl(config, url));
    }
    for (const auto& url : config.getAll(prefix + "pushurl")) {
      remote.configuredPushUrls.push_back(rewriteUrl(config, url));
    }
    for (const auto& spec : config.getAll(prefix + "fetch")) {
      remote.fetchRefspecs.push_back(Refspec::parse(spec));
    }
    for (const auto& spec : config.getAll(prefix + "push")) {
      remote.pushRefspecs.push_back(Refspec::parsePush(spec));
    }
    remote.tagOpt = config.getOr(prefix + "tagopt", "");
  }

  std::vector<std::string> rawUrls = remote.configured ? config.getAll(prefix + "url")
                                                       : std::vector<std::string>{nameOrUrl};
  if (!remote.configured) {
    remote.urls.push_back(rewriteUrl(config, nameOrUrl));
  }

  if (!remote.configuredPushUrls.empty()) {
    remote.pushUrls = remote.configuredPushUrls;
  } else {
    for (const auto& url : rawUrls) {
      std::string pushRewritten = rewriteUrl(config, url, true);
      remote.pushUrls.push_back(pushRewritten != url ? pushRewritten : rewriteUrl(config, url));
    }
  }
  return remote;
}

Remote Remote::fromConfig(const Config& config, const std::string& remoteName) {
  if (!isConfigured(config, remoteName) || config.getAll("remote." + remoteName + ".url").empty()) {
    throw std::runtime_error("'" + remoteName + "' does not appear to be a git repository");
  }
  return resolve(config, remoteName);
}

std::string Remote::getUrl() const {
  return urls.empty() ? "" : urls.front();
}

std::optional<std::string> Remote::trackingRefFor(const std::string& remoteRef) const {
  for (const auto& spec : fetchRefspecs) {
    if (auto mapped = spec.mapToDestination(remoteRef)) {
      return mapped;
    }
  }
  return std::nullopt;
}

RemoteUrl Remote::primaryUrl() const {
  return RemoteUrl::parse(getUrl());
}

bool Remote::isHTTP() const {
  return primaryUrl().scheme == UrlScheme::Http;
}

bool Remote::isHTTPS() const {
  return primaryUrl().scheme == UrlScheme::Https;
}

bool Remote::isSSH() const {
  return primaryUrl().scheme == UrlScheme::Ssh;
}

bool Remote::isGitProtocol() const {
  return primaryUrl().scheme == UrlScheme::Git;
}

bool Remote::isLocal() const {
  return primaryUrl().isLocalFilesystem();
}

std::string Remote::getServiceUrl(const std::string& service) const {
  if (!primaryUrl().isHttpFamily()) {
    throw std::runtime_error("unsupported remote URL '" + getUrl() + "': only http and https transports are available");
  }
  std::string baseUrl = getUrl();
  while (!baseUrl.empty() && baseUrl.back() == '/') {
    baseUrl.pop_back();
  }
  return baseUrl + "/info/refs?service=" + service;
}
