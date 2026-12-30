#include "core/transport.h"
#include "core/http_transport.h"
#include "core/local_transport.h"
#include <stdexcept>

std::string serviceName(Service service) {
  return service == Service::UploadPack ? "git-upload-pack" : "git-receive-pack";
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
  if (RemoteUrl::parse(url).isHttpFamily()) {
    return std::make_unique<HttpTransport>(url, config);
  }
  if (isLocalUrl(url)) {
    return std::make_unique<LocalTransport>(url);
  }
  throw std::runtime_error("unsupported protocol for remote '" + anonymizeUrl(url) + "'");
}
