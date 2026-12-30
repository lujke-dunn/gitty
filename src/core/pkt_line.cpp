#include "core/pkt_line.h"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <unistd.h>

ProtocolError::ProtocolError(const std::string& message) : std::runtime_error(message) {}

StringByteSource::StringByteSource(std::string content) : data(std::move(content)) {}

size_t StringByteSource::read(char* buffer, size_t capacity) {
  size_t count = std::min(capacity, data.size() - position);
  std::memcpy(buffer, data.data() + position, count);
  position += count;
  return count;
}

FdByteSource::FdByteSource(int fd) : descriptor(fd) {}

size_t FdByteSource::read(char* buffer, size_t capacity) {
  while (true) {
    ssize_t count = ::read(descriptor, buffer, capacity);
    if (count >= 0) {
      return static_cast<size_t>(count);
    }
    if (errno != EINTR) {
      throw ProtocolError(std::string("read error: ") + std::strerror(errno));
    }
  }
}

namespace pktline {
  std::string Packet::text() const {
    if (!payload.empty() && payload.back() == '\n') {
      return payload.substr(0, payload.size() - 1);
    }
    return payload;
  }

  std::string encode(std::string_view payload) {
    if (payload.size() > kMaxPayloadLength) {
      throw ProtocolError("pkt-line payload too large: " + std::to_string(payload.size()) + " bytes");
    }
    static const char* digits = "0123456789abcdef";
    size_t length = payload.size() + 4;
    std::string packet;
    packet.reserve(length);
    for (int shift = 12; shift >= 0; shift -= 4) {
      packet.push_back(digits[(length >> shift) & 0xF]);
    }
    packet.append(payload);
    return packet;
  }

  std::string encodeLine(std::string_view line) {
    std::string withNewline(line);
    withNewline.push_back('\n');
    return encode(withNewline);
  }

  std::string flush() { return "0000"; }
  std::string delimiter() { return "0001"; }
  std::string responseEnd() { return "0002"; }
}

namespace {
  int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }
}

PktLineReader::PktLineReader(ByteSource& byteSource) : source(byteSource) {}

bool PktLineReader::readExact(char* buffer, size_t length, bool allowCleanEof) {
  size_t total = 0;
  while (total < length) {
    size_t count = source.read(buffer + total, length - total);
    if (count == 0) {
      if (total == 0 && allowCleanEof) {
        return false;
      }
      throw ProtocolError("the remote end hung up unexpectedly");
    }
    total += count;
  }
  return true;
}

std::optional<pktline::Packet> PktLineReader::next() {
  if (pushedBack) {
    auto packet = std::move(pushedBack);
    pushedBack.reset();
    return packet;
  }

  char header[4];
  if (!readExact(header, 4, true)) {
    return std::nullopt;
  }

  size_t length = 0;
  for (char c : header) {
    int value = hexValue(c);
    if (value < 0) {
      throw ProtocolError("protocol error: bad line length character: " + std::string(header, 4));
    }
    length = (length << 4) | static_cast<size_t>(value);
  }

  pktline::Packet packet;
  switch (length) {
    case 0:
      packet.type = pktline::PacketType::Flush;
      return packet;
    case 1:
      packet.type = pktline::PacketType::Delimiter;
      return packet;
    case 2:
      packet.type = pktline::PacketType::ResponseEnd;
      return packet;
    case 3:
      throw ProtocolError("protocol error: bad line length 3");
    default:
      break;
  }
  if (length > pktline::kMaxPacketLength) {
    throw ProtocolError("protocol error: bad line length " + std::to_string(length));
  }

  packet.type = pktline::PacketType::Data;
  packet.payload.resize(length - 4);
  if (!packet.payload.empty()) {
    readExact(packet.payload.data(), packet.payload.size(), false);
  }
  return packet;
}

pktline::Packet PktLineReader::expectNext() {
  auto packet = next();
  if (!packet) {
    throw ProtocolError("the remote end hung up unexpectedly");
  }
  return *packet;
}

void PktLineReader::pushBack(pktline::Packet packet) {
  pushedBack = std::move(packet);
}

std::string PktLineReader::readRemaining() {
  if (pushedBack) {
    throw ProtocolError("cannot read raw data after a pushed-back packet");
  }
  std::string rest;
  char buffer[8192];
  while (size_t count = source.read(buffer, sizeof(buffer))) {
    rest.append(buffer, count);
  }
  return rest;
}
