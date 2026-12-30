#include "core/git_protocol.h"
#include "core/object_util.h"

RemoteError::RemoteError(const std::string& message) : std::runtime_error(message) {}

namespace protocol {
  bool isZeroOid(const std::string& oid) {
    return oid.empty() || oid.find_first_not_of('0') == std::string::npos;
  }
}

namespace {
  constexpr char kBandData = 1;
  constexpr char kBandProgress = 2;
  constexpr char kBandError = 3;
  constexpr std::string_view kPeeledSuffix = "^{}";

  bool startsWith(std::string_view text, std::string_view prefix) {
    return text.substr(0, prefix.size()) == prefix;
  }

  void throwIfError(const std::string& line) {
    if (startsWith(line, "ERR ")) {
      throw RemoteError("remote error: " + line.substr(4));
    }
  }
}

Capabilities Capabilities::parse(std::string_view text) {
  Capabilities capabilities;
  size_t position = 0;
  while (position < text.size()) {
    size_t end = text.find_first_of(" \n", position);
    if (end == std::string_view::npos) {
      end = text.size();
    }
    std::string_view token = text.substr(position, end - position);
    if (!token.empty()) {
      size_t equals = token.find('=');
      if (equals == std::string_view::npos) {
        capabilities.entries.emplace_back(std::string(token), "");
      } else {
        capabilities.entries.emplace_back(std::string(token.substr(0, equals)), std::string(token.substr(equals + 1)));
      }
    }
    position = end + 1;
  }
  return capabilities;
}

bool Capabilities::has(std::string_view name) const {
  for (const auto& entry : entries) {
    if (entry.first == name) {
      return true;
    }
  }
  return false;
}

std::optional<std::string> Capabilities::value(std::string_view name) const {
  for (const auto& entry : entries) {
    if (entry.first == name) {
      return entry.second;
    }
  }
  return std::nullopt;
}

std::optional<std::string> RefAdvertisement::find(const std::string& name) const {
  for (const auto& ref : refs) {
    if (ref.name == name) {
      return ref.oid;
    }
  }
  return std::nullopt;
}

void readServiceHeader(PktLineReader& reader, const std::string& service) {
  pktline::Packet first = reader.expectNext();
  if (!first.isData()) {
    throw ProtocolError("invalid server response; expected service header, got flush packet");
  }
  std::string line = first.text();
  throwIfError(line);
  if (line != "# service=" + service) {
    throw ProtocolError("invalid server response; got '" + line + "'");
  }
  while (true) {
    auto packet = reader.next();
    if (!packet || packet->isFlush()) {
      return;
    }
    if (packet->isData()) {
      reader.pushBack(*packet);
      return;
    }
  }
}

RefAdvertisement parseRefAdvertisement(PktLineReader& reader) {
  RefAdvertisement advertisement;
  bool first = true;

  while (true) {
    auto packet = reader.next();
    if (!packet || packet->isFlush()) {
      break;
    }
    if (!packet->isData()) {
      throw ProtocolError("unexpected special packet in ref advertisement");
    }

    std::string line = packet->payload;
    if (!line.empty() && line.back() == '\n') {
      line.pop_back();
    }
    throwIfError(line);

    if (first && line == "version 1") {
      continue;
    }
    if (first && line == "version 2") {
      throw ProtocolError("protocol v2 is not supported by this client");
    }
    if (startsWith(line, "shallow ")) {
      continue;
    }

    std::string refPart = line;
    size_t nul = line.find('\0');
    if (nul != std::string::npos) {
      refPart = line.substr(0, nul);
      if (first) {
        advertisement.capabilities = Capabilities::parse(std::string_view(line).substr(nul + 1));
      }
    }
    first = false;

    size_t space = refPart.find(' ');
    if (space != ObjectUtils::kHexOidLength || !ObjectUtils::isFullOid(refPart.substr(0, space))) {
      throw ProtocolError("protocol error: unexpected ref advertisement line '" + refPart + "'");
    }
    std::string oid = refPart.substr(0, space);
    std::string name = refPart.substr(space + 1);

    if (name == "capabilities^{}") {
      continue;
    }
    if (name.size() > kPeeledSuffix.size() && name.compare(name.size() - kPeeledSuffix.size(), kPeeledSuffix.size(), kPeeledSuffix) == 0) {
      std::string base = name.substr(0, name.size() - kPeeledSuffix.size());
      if (!advertisement.refs.empty() && advertisement.refs.back().name == base) {
        advertisement.refs.back().peeled = oid;
      }
      continue;
    }
    advertisement.refs.push_back({name, oid, ""});
  }

  return advertisement;
}

RemoteProgressWriter::RemoteProgressWriter(std::ostream& stream) : out(stream) {}

RemoteProgressWriter::~RemoteProgressWriter() {
  finish();
}

void RemoteProgressWriter::write(std::string_view text) {
  for (char c : text) {
    if (atLineStart) {
      out << "remote: ";
      atLineStart = false;
    }
    out << c;
    if (c == '\n' || c == '\r') {
      atLineStart = true;
    }
  }
  out.flush();
}

void RemoteProgressWriter::finish() {
  if (!atLineStart) {
    out << '\n';
    atLineStart = true;
  }
  out.flush();
}

SidebandDemuxer::SidebandDemuxer(Sink data, Sink progress) : dataSink(std::move(data)), progressSink(std::move(progress)) {}

void SidebandDemuxer::feed(const pktline::Packet& packet) {
  if (!packet.isData() || packet.payload.empty()) {
    return;
  }
  std::string_view body = std::string_view(packet.payload).substr(1);
  switch (packet.payload[0]) {
    case kBandData:
      if (dataSink) dataSink(body);
      return;
    case kBandProgress:
      if (progressSink) progressSink(body);
      return;
    case kBandError: {
      std::string message(body);
      while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) {
        message.pop_back();
      }
      throw RemoteError("remote error: " + message);
    }
    default:
      throw ProtocolError("protocol error: bad band #" + std::to_string(static_cast<unsigned char>(packet.payload[0])));
  }
}

void SidebandDemuxer::run(PktLineReader& reader) {
  while (true) {
    auto packet = reader.next();
    if (!packet || packet->isFlush()) {
      return;
    }
    feed(*packet);
  }
}

std::string readSidebandData(PktLineReader& reader, const SidebandDemuxer::Sink& progress) {
  std::string data;
  SidebandDemuxer demuxer([&data](std::string_view chunk) { data.append(chunk); }, progress);
  demuxer.run(reader);
  return data;
}

const RefStatus* ReportStatus::find(const std::string& refName) const {
  for (const auto& status : refs) {
    if (status.refName == refName) {
      return &status;
    }
  }
  return nullptr;
}

ReportStatus parseReportStatus(PktLineReader& reader) {
  ReportStatus report;
  pktline::Packet first = reader.expectNext();
  std::string unpackLine = first.text();
  throwIfError(unpackLine);
  if (!first.isData() || !startsWith(unpackLine, "unpack ")) {
    throw ProtocolError("protocol error: expected 'unpack' status, got '" + unpackLine + "'");
  }
  std::string unpackResult = unpackLine.substr(7);
  report.unpackOk = unpackResult == "ok";
  if (!report.unpackOk) {
    report.unpackError = unpackResult;
  }

  while (true) {
    auto packet = reader.next();
    if (!packet || packet->isFlush()) {
      break;
    }
    std::string line = packet->text();
    if (startsWith(line, "ok ")) {
      report.refs.push_back({line.substr(3), true, ""});
    } else if (startsWith(line, "ng ")) {
      std::string rest = line.substr(3);
      size_t space = rest.find(' ');
      RefStatus status;
      status.ok = false;
      if (space == std::string::npos) {
        status.refName = rest;
        status.reason = "failed";
      } else {
        status.refName = rest.substr(0, space);
        status.reason = rest.substr(space + 1);
      }
      report.refs.push_back(status);
    } else if (startsWith(line, "option ")) {
      continue;
    } else {
      throw ProtocolError("protocol error: invalid ref status from remote: " + line);
    }
  }
  return report;
}

std::string buildReceivePackRequest(const std::vector<RefUpdate>& updates,
                                    const std::vector<std::string>& capabilities,
                                    const std::optional<std::string>& packData) {
  std::string request;
  bool first = true;
  for (const auto& update : updates) {
    std::string command = update.oldOid + " " + update.newOid + " " + update.refName;
    if (first) {
      command.push_back('\0');
      for (size_t i = 0; i < capabilities.size(); ++i) {
        if (i > 0) command.push_back(' ');
        command += capabilities[i];
      }
      first = false;
    }
    command.push_back('\n');
    request += pktline::encode(command);
  }
  request += pktline::flush();
  if (packData) {
    request += *packData;
  }
  return request;
}
