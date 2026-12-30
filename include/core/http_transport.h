#ifndef HTTP_TRANSPORT_H
#define HTTP_TRANSPORT_H

#include "core/credential.h"
#include "core/transport.h"
#include <optional>
#include <string>
#include <vector>

struct HttpResponse {
  long status = 0;
  std::string body;
  std::string contentType;
  std::string effectiveUrl;
  unsigned long availableAuth = 0;
};

class HttpTransport : public Transport {
  private:
    std::string display;
    RemoteUrl url;
    std::string baseUrl;
    CredentialManager credentials;
    std::optional<Credential> credential;
    bool credentialFromHelpers = false;
    bool credentialApproved = false;
    unsigned long authMethods;
    std::vector<std::string> extraHeaders;
    bool sslVerify = true;

    Credential credentialRequest() const;
    HttpResponse perform(const std::string& target, const std::string* body,
                         const std::vector<std::string>& headers, bool followRedirects) const;
    HttpResponse request(const std::string& target, const std::string* body,
                         const std::vector<std::string>& headers, bool followRedirects);
    void checkStatus(const HttpResponse& response) const;
    void rebaseAfterRedirect(const std::string& effectiveUrl, const std::string& suffix);

  public:
    HttpTransport(const std::string& remoteUrl, const Config* config);

    const std::string& getBaseUrl() const { return baseUrl; }

    RefAdvertisement advertisedRefs(Service service) override;
    std::string statelessRpc(Service service, const std::string& request) override;
    std::string displayUrl() const override { return display; }
};

#endif
