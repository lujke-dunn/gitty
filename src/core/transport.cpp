#include "core/transport.h"
#include "core/http_transport.h"
#include "core/local_transport.h"
#include <stdexcept>

std::string serviceName(Service service) {
  return service == Service::UploadPack ? "git-upload-pack" : "git-receive-pack";
}

namespace {
  int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  bool isScpLike(const std::string& url) {
    size_t colon = url.find(':');
    if (colon == std::string::npos || colon == 0) {
      return false;
    }
    size_t slash = url.find('/');
    return slash == std::string::npos || colon < slash;
  }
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

std::optional<GitUrl> GitUrl::parse(const std::string& url) {
  size_t schemeEnd = url.find("://");
  if (schemeEnd == std::string::npos || schemeEnd == 0) {
    return std::nullopt;
  }
  GitUrl parsed;
  parsed.scheme = url.substr(0, schemeEnd);
  std::string rest = url.substr(schemeEnd + 3);

  size_t pathStart = rest.find('/');
  std::string authority = pathStart == std::string::npos ? rest : rest.substr(0, pathStart);
  parsed.path = pathStart == std::string::npos ? "" : rest.substr(pathStart);

  size_t at = authority.rfind('@');
  if (at != std::string::npos) {
    std::string userInfo = authority.substr(0, at);
    authority = authority.substr(at + 1);
    size_t colon = userInfo.find(':');
    parsed.hasUsername = true;
    if (colon == std::string::npos) {
      parsed.username = percentDecode(userInfo);
    } else {
      parsed.username = percentDecode(userInfo.substr(0, colon));
      parsed.password = percentDecode(userInfo.substr(colon + 1));
      parsed.hasPassword = true;
    }
  }
  parsed.host = authority;
  return parsed;
}

std::string GitUrl::withoutCredentials() const {
  return scheme + "://" + host + path;
}

std::string anonymizeUrl(const std::string& url) {
  auto parsed = GitUrl::parse(url);
  if (!parsed || !parsed->hasUsername) {
    return url;
  }
  return parsed->withoutCredentials();
}

bool isLocalUrl(const std::string& url) {
  if (url.rfind("file://", 0) == 0) {
    return true;
  }
  if (url.find("://") != std::string::npos) {
    return false;
  }
  return !isScpLike(url);
}

std::vector<std::string> Transport::receivePackCapabilities(const Capabilities& server,
                                                            const std::vector<RefUpdate>& updates,
                                                            const SendPackOptions& options) {
  std::vector<std::string> capabilities;
  if (server.has("report-status")) {
    capabilities.push_back("report-status");
  }
  if (server.has("side-band-64k")) {
    capabilities.push_back("side-band-64k");
  }
  bool hasDelete = false;
  for (const auto& update : updates) {
    hasDelete = hasDelete || update.isDelete();
  }
  if (hasDelete && server.has("delete-refs")) {
    capabilities.push_back("delete-refs");
  }
  if (options.quiet && server.has("quiet")) {
    capabilities.push_back("quiet");
  }
  if (server.has("ofs-delta")) {
    capabilities.push_back("ofs-delta");
  }
  if (server.has("agent")) {
    capabilities.push_back("agent=" + options.agent);
  }
  return capabilities;
}

ReportStatus Transport::sendPack(const RefAdvertisement& advertisement,
                                 const std::vector<RefUpdate>& updates,
                                 const std::optional<std::string>& packData,
                                 const SendPackOptions& options) {
  const Capabilities& server = advertisement.capabilities;
  for (const auto& update : updates) {
    if (update.isDelete() && !server.has("delete-refs")) {
      throw RemoteError("the receiving end does not support deleting refs");
    }
  }

  std::vector<std::string> capabilities = receivePackCapabilities(server, updates, options);
  std::string request = buildReceivePackRequest(updates, capabilities, packData);
  std::string response = statelessRpc(Service::ReceivePack, request);

  if (!server.has("report-status")) {
    ReportStatus assumed;
    assumed.unpackOk = true;
    for (const auto& update : updates) {
      assumed.refs.push_back({update.refName, true, ""});
    }
    return assumed;
  }

  StringByteSource source(response);
  PktLineReader reader(source);
  if (server.has("side-band-64k")) {
    RemoteProgressWriter progress(options.progress ? *options.progress : std::cerr);
    std::string data = readSidebandData(reader, [&progress](std::string_view text) { progress.write(text); });
    progress.finish();
    StringByteSource inner(data);
    PktLineReader innerReader(inner);
    return parseReportStatus(innerReader);
  }
  return parseReportStatus(reader);
}

std::unique_ptr<Transport> openTransport(const std::string& url, const Config* config) {
  if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0) {
    return std::make_unique<HttpTransport>(url, config);
  }
  if (isLocalUrl(url)) {
    return std::make_unique<LocalTransport>(url);
  }
  throw std::runtime_error("unsupported protocol for remote '" + anonymizeUrl(url) + "'");
}
