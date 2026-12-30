#ifndef LOCAL_TRANSPORT_H
#define LOCAL_TRANSPORT_H

#include "core/transport.h"
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class LocalTransport : public Transport {
  private:
    std::string url;
    fs::path repositoryPath;

    std::vector<std::string> serviceCommand(Service service, bool advertise) const;
    std::string run(Service service, bool advertise, const std::string& input) const;

  public:
    explicit LocalTransport(const std::string& remoteUrl);

    static fs::path pathFromUrl(const std::string& remoteUrl);

    const fs::path& getRepositoryPath() const { return repositoryPath; }

    RefAdvertisement advertisedRefs(Service service) override;
    std::string statelessRpc(Service service, const std::string& request) override;
    std::string displayUrl() const override { return url; }
};

#endif
