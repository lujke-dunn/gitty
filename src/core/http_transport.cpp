#include "core/http_transport.h"
#include <cstdlib>
#include <curl/curl.h>
#include <mutex>
#include <stdexcept>

namespace {
  constexpr long kMaxRedirects = 20;
  constexpr long kStatusUnauthorized = 401;
  constexpr long kStatusForbidden = 403;
  constexpr long kStatusNotFound = 404;
  constexpr long kStatusErrorThreshold = 400;
  constexpr const char* kUserAgent = "git/2.0 (gitty/1.0)";

  void ensureCurlInitialized() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  }

  size_t appendBody(void* contents, size_t size, size_t count, void* target) {
    size_t total = size * count;
    static_cast<std::string*>(target)->append(static_cast<char*>(contents), total);
    return total;
  }

  struct CurlHandle {
    CURL* handle = curl_easy_init();
    curl_slist* headers = nullptr;

    ~CurlHandle() {
      if (headers) curl_slist_free_all(headers);
      if (handle) curl_easy_cleanup(handle);
    }
  };

  bool endsWith(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
  }

  std::string mediaType(const std::string& contentType) {
    std::string type = contentType.substr(0, contentType.find(';'));
    while (!type.empty() && type.back() == ' ') type.pop_back();
    return type;
  }
}

HttpTransport::HttpTransport(const std::string& remoteUrl, const Config* config)
    : display(anonymizeUrl(remoteUrl)), credentials(config), authMethods(CURLAUTH_ANY) {
  url = RemoteUrl::parse(remoteUrl);
  if (!url.isHttpFamily()) {
    throw std::runtime_error("invalid URL '" + display + "'");
  }
  baseUrl = url.withoutCredentials();
  while (endsWith(baseUrl, "/")) {
    baseUrl.pop_back();
  }

  if (url.hasUser) {
    Credential initial = credentialRequest();
    initial.username = url.user;
    initial.password = url.password;
    credential = initial;
  }

  if (config) {
    for (const auto& header : config->getAll("http.extraHeader")) {
      if (header.empty()) {
        extraHeaders.clear();
      } else {
        extraHeaders.push_back(header);
      }
    }
    sslVerify = config->getBool("http.sslVerify").value_or(true);
  }
  const char* noVerify = std::getenv("GIT_SSL_NO_VERIFY");
  if (noVerify != nullptr && *noVerify != '\0') {
    sslVerify = false;
  }
}

Credential HttpTransport::credentialRequest() const {
  Credential request;
  request.protocol = url.schemeName;
  request.host = url.hostWithPort();
  std::string path = url.path;
  while (!path.empty() && path.front() == '/') path.erase(path.begin());
  request.path = path;
  if (credential) {
    request.username = credential->username;
  }
  return request;
}

HttpResponse HttpTransport::perform(const std::string& target, const std::string* body,
                                    const std::vector<std::string>& headers, bool followRedirects) const {
  ensureCurlInitialized();
  CurlHandle curl;
  if (!curl.handle) {
    throw std::runtime_error("failed to initialize libcurl");
  }

  HttpResponse response;
  CURL* handle = curl.handle;
  curl_easy_setopt(handle, CURLOPT_URL, target.c_str());
  curl_easy_setopt(handle, CURLOPT_USERAGENT, kUserAgent);
  curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, appendBody);
  curl_easy_setopt(handle, CURLOPT_WRITEDATA, &response.body);
  curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, followRedirects ? 1L : 0L);
  curl_easy_setopt(handle, CURLOPT_MAXREDIRS, kMaxRedirects);
  if (!sslVerify) {
    curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 0L);
  }

  if (credential && credential->isComplete()) {
    curl_easy_setopt(handle, CURLOPT_HTTPAUTH, authMethods);
    curl_easy_setopt(handle, CURLOPT_USERNAME, credential->username.c_str());
    curl_easy_setopt(handle, CURLOPT_PASSWORD, credential->password.c_str());
  }

  if (body) {
    curl_easy_setopt(handle, CURLOPT_POST, 1L);
    curl_easy_setopt(handle, CURLOPT_POSTFIELDS, body->data());
    curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body->size()));
  }

  for (const auto& header : headers) {
    curl.headers = curl_slist_append(curl.headers, header.c_str());
  }
  for (const auto& header : extraHeaders) {
    curl.headers = curl_slist_append(curl.headers, header.c_str());
  }
  curl.headers = curl_slist_append(curl.headers, "Pragma: no-cache");
  curl.headers = curl_slist_append(curl.headers, "Expect:");
  curl_easy_setopt(handle, CURLOPT_HTTPHEADER, curl.headers);

  CURLcode result = curl_easy_perform(handle);
  if (result != CURLE_OK) {
    throw std::runtime_error("unable to access '" + display + "/': " + curl_easy_strerror(result));
  }

  curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &response.status);
  char* contentType = nullptr;
  if (curl_easy_getinfo(handle, CURLINFO_CONTENT_TYPE, &contentType) == CURLE_OK && contentType) {
    response.contentType = contentType;
  }
  char* effective = nullptr;
  if (curl_easy_getinfo(handle, CURLINFO_EFFECTIVE_URL, &effective) == CURLE_OK && effective) {
    response.effectiveUrl = effective;
  }
  long available = 0;
  if (curl_easy_getinfo(handle, CURLINFO_HTTPAUTH_AVAIL, &available) == CURLE_OK) {
    response.availableAuth = static_cast<unsigned long>(available);
  }
  return response;
}

HttpResponse HttpTransport::request(const std::string& target, const std::string* body,
                                    const std::vector<std::string>& headers, bool followRedirects) {
  while (true) {
    HttpResponse response = perform(target, body, headers, followRedirects);

    if (response.status == kStatusUnauthorized) {
      if (response.availableAuth != 0) {
        authMethods = response.availableAuth;
      }
      if (credential && credential->isComplete()) {
        if (credentialFromHelpers) {
          credentials.reject(*credential);
        }
        throw std::runtime_error("Authentication failed for '" + display + "/'");
      }
      credential = credentials.fill(credentialRequest());
      credentialFromHelpers = true;
      continue;
    }

    checkStatus(response);
    if (credential && credentialFromHelpers && !credentialApproved) {
      credentials.approve(*credential);
      credentialApproved = true;
    }
    return response;
  }
}

void HttpTransport::checkStatus(const HttpResponse& response) const {
  if (response.status == kStatusNotFound) {
    throw std::runtime_error("repository '" + display + "/' not found");
  }
  if (response.status == kStatusForbidden) {
    throw std::runtime_error("unable to access '" + display + "/': The requested URL returned error: 403");
  }
  if (response.status >= kStatusErrorThreshold || response.status < 200) {
    throw std::runtime_error("unable to access '" + display + "/': The requested URL returned error: " +
                             std::to_string(response.status));
  }
}

void HttpTransport::rebaseAfterRedirect(const std::string& effectiveUrl, const std::string& suffix) {
  if (effectiveUrl.empty() || !endsWith(effectiveUrl, suffix)) {
    return;
  }
  std::string newBase = effectiveUrl.substr(0, effectiveUrl.size() - suffix.size());
  if (newBase == baseUrl) {
    return;
  }
  RemoteUrl parsed = RemoteUrl::parse(newBase);
  if (!parsed.isHttpFamily()) {
    return;
  }
  baseUrl = newBase;
  url.scheme = parsed.scheme;
  url.schemeName = parsed.schemeName;
  url.host = parsed.host;
  url.port = parsed.port;
  url.path = parsed.path;
}

RefAdvertisement HttpTransport::advertisedRefs(Service service) {
  std::string name = serviceName(service);
  std::string suffix = "/info/refs?service=" + name;
  HttpResponse response = request(baseUrl + suffix, nullptr,
                                  {"Accept: application/x-" + name + "-advertisement, */*"}, true);
  rebaseAfterRedirect(response.effectiveUrl, suffix);

  if (mediaType(response.contentType) != "application/x-" + name + "-advertisement") {
    throw std::runtime_error("unable to access '" + display + "/': the server does not support the smart HTTP protocol");
  }

  StringByteSource source(std::move(response.body));
  PktLineReader reader(source);
  readServiceHeader(reader, name);
  return parseRefAdvertisement(reader);
}

std::string HttpTransport::statelessRpc(Service service, const std::string& body) {
  std::string name = serviceName(service);
  HttpResponse response = request(baseUrl + "/" + name, &body,
                                  {"Content-Type: application/x-" + name + "-request",
                                   "Accept: application/x-" + name + "-result"},
                                  false);
  if (mediaType(response.contentType) != "application/x-" + name + "-result") {
    throw std::runtime_error("unable to access '" + display + "/': unexpected Content-Type '" +
                             response.contentType + "' in response");
  }
  return response.body;
}
