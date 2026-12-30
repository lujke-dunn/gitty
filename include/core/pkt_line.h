#ifndef PKT_LINE_H
#define PKT_LINE_H

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

class ProtocolError : public std::runtime_error {
  public:
    explicit ProtocolError(const std::string& message);
};

class ByteSource {
  public:
    virtual ~ByteSource() = default;
    virtual size_t read(char* buffer, size_t capacity) = 0;
};

class StringByteSource : public ByteSource {
  private:
    std::string data;
    size_t position = 0;

  public:
    explicit StringByteSource(std::string content);
    size_t read(char* buffer, size_t capacity) override;
};

class FdByteSource : public ByteSource {
  private:
    int descriptor;

  public:
    explicit FdByteSource(int fd);
    size_t read(char* buffer, size_t capacity) override;
};

namespace pktline {
  constexpr size_t kMaxPacketLength = 65520;
  constexpr size_t kMaxPayloadLength = kMaxPacketLength - 4;

  enum class PacketType { Data, Flush, Delimiter, ResponseEnd };

  struct Packet {
    PacketType type = PacketType::Flush;
    std::string payload;

    bool isData() const { return type == PacketType::Data; }
    bool isFlush() const { return type == PacketType::Flush; }
    std::string text() const;
  };

  std::string encode(std::string_view payload);
  std::string encodeLine(std::string_view line);
  std::string flush();
  std::string delimiter();
  std::string responseEnd();
}

class PktLineReader {
  private:
    ByteSource& source;
    std::optional<pktline::Packet> pushedBack;

    bool readExact(char* buffer, size_t length, bool allowCleanEof);

  public:
    explicit PktLineReader(ByteSource& byteSource);

    std::optional<pktline::Packet> next();
    pktline::Packet expectNext();
    void pushBack(pktline::Packet packet);
    std::string readRemaining();
};

#endif
