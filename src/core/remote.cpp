#include "core/remote.h"
#include <stdexcept>

Remote::Remote(const std::string& remoteName, const std::string& remoteUrl) : name(remoteName), url(remoteUrl), fetchSpec("") {}

Remote::Remote(const std::string& remoteName, const std::string& remoteUrl, const std::string& fetch)
  : name(remoteName), url(remoteUrl), fetchSpec(fetch) {}

Remote Remote::fromConfig(const Config& config, const std::string& remoteName) {
  auto url = config.get("remote." + remoteName + ".url");
  if (!url) {
    throw std::runtime_error("'" + remoteName + "' does not appear to be a git repository");
  }
  return Remote(remoteName, *url, config.getOr("remote." + remoteName + ".fetch", ""));
}

bool Remote::isHTTP() const {
  return url.find("http://") == 0;
}

bool Remote::isHTTPS() const {
  return url.find("https://") == 0;
}

bool Remote::isSSH() const {
  return url.find("ssh://") == 0 || url.find("git@") == 0;
}

bool Remote::isGitProtocol() const {
  return url.find("git://") == 0;
}

std::string Remote::getServiceUrl(const std::string& service) const {
  if (!isHTTP() && !isHTTPS()) {
    throw std::runtime_error("unsupported remote URL '" + url + "': only http and https transports are available");
  }

  std::string baseUrl = url;
  while (!baseUrl.empty() && baseUrl.back() == '/') {
    baseUrl.pop_back();
  }
  return baseUrl + "/info/refs?service=" + service;
}
