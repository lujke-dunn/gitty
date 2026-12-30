#include "core/local_transport.h"
#include "core/subprocess.h"
#include <stdexcept>

namespace {
  std::runtime_error notARepository(const std::string& url) {
    return std::runtime_error("'" + url + "' does not appear to be a git repository\n"
                              "fatal: Could not read from remote repository.\n\n"
                              "Please make sure you have the correct access rights\n"
                              "and the repository exists.");
  }
}

LocalTransport::LocalTransport(const std::string& remoteUrl) : url(remoteUrl), repositoryPath(pathFromUrl(remoteUrl)) {
  std::error_code error;
  if (!fs::is_directory(repositoryPath, error)) {
    throw notARepository(url);
  }
  repositoryPath = fs::absolute(repositoryPath, error);
}

fs::path LocalTransport::pathFromUrl(const std::string& remoteUrl) {
  const std::string prefix = "file://";
  if (remoteUrl.rfind(prefix, 0) == 0) {
    std::string rest = remoteUrl.substr(prefix.size());
    if (rest.rfind("localhost/", 0) == 0) {
      rest = rest.substr(9);
    }
    return fs::path(percentDecode(rest));
  }
  return fs::path(remoteUrl);
}

std::vector<std::string> LocalTransport::serviceCommand(Service service, bool advertise) const {
  std::vector<std::string> command{"git", serviceName(service).substr(4), "--stateless-rpc"};
  if (advertise) {
    command.push_back("--advertise-refs");
  }
  command.push_back(repositoryPath.string());
  return command;
}

std::string LocalTransport::run(Service service, bool advertise, const std::string& input) const {
  ProcessOptions options;
  for (const char* variable : {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_OBJECT_DIRECTORY", "GIT_PROTOCOL"}) {
    options.environment[variable] = std::nullopt;
  }
  ProcessResult result;
  try {
    result = runProcess(serviceCommand(service, advertise), input, options);
  } catch (const SubprocessError& error) {
    throw std::runtime_error(std::string("unable to start ") + serviceName(service) + ": " + error.what());
  }
  if (!result.succeeded() && result.output.empty()) {
    throw notARepository(url);
  }
  return result.output;
}

RefAdvertisement LocalTransport::advertisedRefs(Service service) {
  StringByteSource source(run(service, true, ""));
  PktLineReader reader(source);
  return parseRefAdvertisement(reader);
}

std::string LocalTransport::statelessRpc(Service service, const std::string& request) {
  return run(service, false, request);
}
