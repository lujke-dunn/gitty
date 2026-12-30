#ifndef TRANSPORT_H
#define TRANSPORT_H

#include "core/config.h"
#include "core/git_protocol.h"
#include <iostream>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

enum class Service { UploadPack, ReceivePack };

std::string serviceName(Service service);

struct GitUrl {
  std::string scheme;
  std::string username;
  std::string password;
  std::string host;
  std::string path;
  bool hasUsername = false;
  bool hasPassword = false;

  static std::optional<GitUrl> parse(const std::string& url);
  std::string withoutCredentials() const;
};

std::string anonymizeUrl(const std::string& url);
std::string percentDecode(const std::string& text);
bool isLocalUrl(const std::string& url);

struct SendPackOptions {
  bool quiet = false;
  std::ostream* progress = &std::cerr;
  std::string agent = "gitty/1.0";
};

class Transport {
  public:
    virtual ~Transport() = default;

    virtual RefAdvertisement advertisedRefs(Service service) = 0;
    virtual std::string statelessRpc(Service service, const std::string& request) = 0;
    virtual std::string displayUrl() const = 0;

    ReportStatus sendPack(const RefAdvertisement& advertisement,
                          const std::vector<RefUpdate>& updates,
                          const std::optional<std::string>& packData,
                          const SendPackOptions& options = {});

    static std::vector<std::string> receivePackCapabilities(const Capabilities& server,
                                                            const std::vector<RefUpdate>& updates,
                                                            const SendPackOptions& options);
};

std::unique_ptr<Transport> openTransport(const std::string& url, const Config* config);

#endif
