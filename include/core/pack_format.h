#ifndef PACK_FORMAT_H
#define PACK_FORMAT_H

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace PackFormat {
  constexpr int kCommit = 1;
  constexpr int kTree = 2;
  constexpr int kBlob = 3;
  constexpr int kTag = 4;
  constexpr int kOfsDelta = 6;
  constexpr int kRefDelta = 7;

  constexpr size_t kHeaderSize = 12;
  constexpr size_t kTrailerSize = 20;

  class CorruptPackError : public std::runtime_error {
    public:
      explicit CorruptPackError(const std::string& message);
  };

  struct PackHeader {
    uint32_t version = 0;
    uint32_t objectCount = 0;
  };

  struct EntryHeader {
    int type = 0;
    uint64_t size = 0;
    size_t headerLength = 0;
    uint64_t baseOffset = 0;
    std::string baseOid;
  };

  bool isBaseType(int type);
  bool isDeltaType(int type);
  std::string typeName(int type);
  int typeCode(const std::string& name);

  PackHeader parsePackHeader(const uint8_t* data, size_t length);
  EntryHeader parseEntryHeader(const uint8_t* data, size_t length, uint64_t entryOffset);
  std::string encodeEntryHeader(int type, uint64_t size);

  std::string inflateExact(const uint8_t* data, size_t available, uint64_t expectedSize, size_t* consumed = nullptr);
  std::string applyDelta(const std::string& base, const std::string& delta);

  uint32_t readBigEndian32(const uint8_t* data);
  uint64_t readBigEndian64(const uint8_t* data);
  void appendBigEndian32(std::string& out, uint32_t value);
  void appendBigEndian64(std::string& out, uint64_t value);

  uint32_t crc32(const uint8_t* data, size_t length, uint32_t seed = 0);
  std::string sha1Raw(const uint8_t* data, size_t length);
}

#endif
