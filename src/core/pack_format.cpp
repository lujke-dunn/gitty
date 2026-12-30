#include "core/pack_format.h"
#include <algorithm>
#include <limits>
#include <openssl/sha.h>
#include <zlib.h>

namespace PackFormat {

  namespace {
    uint64_t readDeltaVarint(const std::string& delta, size_t& position) {
      uint64_t value = 0;
      int shift = 0;
      while (true) {
        if (position >= delta.size()) {
          throw CorruptPackError("truncated delta header");
        }
        if (shift > 63) {
          throw CorruptPackError("delta size varint overflow");
        }
        auto byte = static_cast<uint8_t>(delta[position++]);
        value |= static_cast<uint64_t>(byte & 0x7f) << shift;
        shift += 7;
        if ((byte & 0x80) == 0) {
          return value;
        }
      }
    }
  }

  CorruptPackError::CorruptPackError(const std::string& message) : std::runtime_error(message) {}

  bool isBaseType(int type) {
    return type == kCommit || type == kTree || type == kBlob || type == kTag;
  }

  bool isDeltaType(int type) {
    return type == kOfsDelta || type == kRefDelta;
  }

  std::string typeName(int type) {
    switch (type) {
      case kCommit: return "commit";
      case kTree: return "tree";
      case kBlob: return "blob";
      case kTag: return "tag";
      case kOfsDelta: return "ofs-delta";
      case kRefDelta: return "ref-delta";
      default: throw CorruptPackError("invalid pack object type " + std::to_string(type));
    }
  }

  int typeCode(const std::string& name) {
    if (name == "commit") return kCommit;
    if (name == "tree") return kTree;
    if (name == "blob") return kBlob;
    if (name == "tag") return kTag;
    throw std::runtime_error("unknown object type " + name);
  }

  uint32_t readBigEndian32(const uint8_t* data) {
    return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
           (static_cast<uint32_t>(data[2]) << 8) | static_cast<uint32_t>(data[3]);
  }

  uint64_t readBigEndian64(const uint8_t* data) {
    return (static_cast<uint64_t>(readBigEndian32(data)) << 32) | readBigEndian32(data + 4);
  }

  void appendBigEndian32(std::string& out, uint32_t value) {
    out += static_cast<char>((value >> 24) & 0xff);
    out += static_cast<char>((value >> 16) & 0xff);
    out += static_cast<char>((value >> 8) & 0xff);
    out += static_cast<char>(value & 0xff);
  }

  void appendBigEndian64(std::string& out, uint64_t value) {
    appendBigEndian32(out, static_cast<uint32_t>(value >> 32));
    appendBigEndian32(out, static_cast<uint32_t>(value & 0xffffffffu));
  }

  PackHeader parsePackHeader(const uint8_t* data, size_t length) {
    if (length < kHeaderSize + kTrailerSize) {
      throw CorruptPackError("pack file is too short");
    }
    if (data[0] != 'P' || data[1] != 'A' || data[2] != 'C' || data[3] != 'K') {
      throw CorruptPackError("bad pack signature");
    }
    PackHeader header;
    header.version = readBigEndian32(data + 4);
    if (header.version != 2 && header.version != 3) {
      throw CorruptPackError("unsupported pack version " + std::to_string(header.version));
    }
    header.objectCount = readBigEndian32(data + 8);
    return header;
  }

  EntryHeader parseEntryHeader(const uint8_t* data, size_t length, uint64_t entryOffset) {
    EntryHeader header;
    size_t position = 0;
    if (length == 0) {
      throw CorruptPackError("truncated object header");
    }
    uint8_t byte = data[position++];
    header.type = (byte >> 4) & 0x07;
    header.size = byte & 0x0f;
    int shift = 4;
    while (byte & 0x80) {
      if (position >= length) {
        throw CorruptPackError("truncated object header");
      }
      if (shift > 57) {
        throw CorruptPackError("object size varint overflow");
      }
      byte = data[position++];
      header.size |= static_cast<uint64_t>(byte & 0x7f) << shift;
      shift += 7;
    }

    if (header.type == kOfsDelta) {
      if (position >= length) {
        throw CorruptPackError("truncated ofs-delta offset");
      }
      byte = data[position++];
      uint64_t distance = byte & 0x7f;
      while (byte & 0x80) {
        if (position >= length) {
          throw CorruptPackError("truncated ofs-delta offset");
        }
        if (distance > (std::numeric_limits<uint64_t>::max() >> 7) - 1) {
          throw CorruptPackError("ofs-delta offset overflow");
        }
        byte = data[position++];
        distance = ((distance + 1) << 7) | (byte & 0x7f);
      }
      if (distance == 0 || distance > entryOffset) {
        throw CorruptPackError("ofs-delta base offset out of range");
      }
      header.baseOffset = entryOffset - distance;
    } else if (header.type == kRefDelta) {
      if (length - position < 20) {
        throw CorruptPackError("truncated ref-delta base");
      }
      header.baseOid.assign(reinterpret_cast<const char*>(data + position), 20);
      position += 20;
    } else if (!isBaseType(header.type)) {
      throw CorruptPackError("invalid pack object type " + std::to_string(header.type));
    }

    header.headerLength = position;
    return header;
  }

  std::string encodeEntryHeader(int type, uint64_t size) {
    std::string out;
    auto byte = static_cast<uint8_t>((type << 4) | (size & 0x0f));
    size >>= 4;
    while (size != 0) {
      out += static_cast<char>(byte | 0x80);
      byte = static_cast<uint8_t>(size & 0x7f);
      size >>= 7;
    }
    out += static_cast<char>(byte);
    return out;
  }

  std::string inflateExact(const uint8_t* data, size_t available, uint64_t expectedSize, size_t* consumed) {
    if (expectedSize > std::numeric_limits<size_t>::max() - 1) {
      throw CorruptPackError("object too large");
    }
    std::string output(static_cast<size_t>(expectedSize) + 1, '\0');

    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) {
      throw std::runtime_error("unable to initialise zlib inflate");
    }
    stream.next_out = reinterpret_cast<Bytef*>(output.data());
    size_t outputRemaining = output.size();
    size_t inputRemaining = available;
    const uint8_t* input = data;
    constexpr size_t kMaxChunk = std::numeric_limits<uInt>::max();

    int result = Z_OK;
    while (result != Z_STREAM_END) {
      if (stream.avail_in == 0 && inputRemaining > 0) {
        size_t chunk = std::min(inputRemaining, kMaxChunk);
        stream.next_in = const_cast<Bytef*>(input);
        stream.avail_in = static_cast<uInt>(chunk);
        input += chunk;
        inputRemaining -= chunk;
      }
      if (stream.avail_out == 0 && outputRemaining > 0) {
        size_t chunk = std::min(outputRemaining, kMaxChunk);
        stream.avail_out = static_cast<uInt>(chunk);
        outputRemaining -= chunk;
      }
      uInt beforeIn = stream.avail_in;
      uInt beforeOut = stream.avail_out;
      result = inflate(&stream, Z_NO_FLUSH);
      if (result == Z_STREAM_END) {
        break;
      }
      bool progressed = stream.avail_in != beforeIn || stream.avail_out != beforeOut;
      if ((result != Z_OK && result != Z_BUF_ERROR) || (!progressed && inputRemaining == 0 && stream.avail_in == 0) ||
          (stream.avail_out == 0 && outputRemaining == 0)) {
        inflateEnd(&stream);
        throw CorruptPackError("corrupt or truncated zlib stream in pack");
      }
    }

    uint64_t produced = stream.total_out;
    size_t used = available - inputRemaining - stream.avail_in;
    inflateEnd(&stream);
    if (produced != expectedSize) {
      throw CorruptPackError("inflated size mismatch in pack (expected " + std::to_string(expectedSize) +
                             ", got " + std::to_string(produced) + ")");
    }
    output.resize(static_cast<size_t>(expectedSize));
    if (consumed) {
      *consumed = used;
    }
    return output;
  }

  std::string applyDelta(const std::string& base, const std::string& delta) {
    size_t position = 0;
    uint64_t sourceSize = readDeltaVarint(delta, position);
    uint64_t targetSize = readDeltaVarint(delta, position);
    if (sourceSize != base.size()) {
      throw CorruptPackError("delta base size mismatch");
    }
    if (targetSize > std::numeric_limits<size_t>::max()) {
      throw CorruptPackError("delta target too large");
    }

    std::string target;
    target.reserve(static_cast<size_t>(targetSize));
    while (position < delta.size()) {
      auto opcode = static_cast<uint8_t>(delta[position++]);
      if (opcode & 0x80) {
        uint64_t copyOffset = 0;
        uint64_t copySize = 0;
        for (int bit = 0; bit < 4; ++bit) {
          if (opcode & (1u << bit)) {
            if (position >= delta.size()) {
              throw CorruptPackError("truncated delta copy instruction");
            }
            copyOffset |= static_cast<uint64_t>(static_cast<uint8_t>(delta[position++])) << (8 * bit);
          }
        }
        for (int bit = 0; bit < 3; ++bit) {
          if (opcode & (1u << (4 + bit))) {
            if (position >= delta.size()) {
              throw CorruptPackError("truncated delta copy instruction");
            }
            copySize |= static_cast<uint64_t>(static_cast<uint8_t>(delta[position++])) << (8 * bit);
          }
        }
        if (copySize == 0) {
          copySize = 0x10000;
        }
        if (copyOffset > base.size() || copySize > base.size() - copyOffset) {
          throw CorruptPackError("delta copy out of base bounds");
        }
        if (copySize > targetSize - target.size()) {
          throw CorruptPackError("delta copy overflows target");
        }
        target.append(base, static_cast<size_t>(copyOffset), static_cast<size_t>(copySize));
      } else if (opcode != 0) {
        size_t insertSize = opcode;
        if (insertSize > delta.size() - position) {
          throw CorruptPackError("truncated delta insert instruction");
        }
        if (insertSize > targetSize - target.size()) {
          throw CorruptPackError("delta insert overflows target");
        }
        target.append(delta, position, insertSize);
        position += insertSize;
      } else {
        throw CorruptPackError("invalid delta opcode 0");
      }
    }
    if (target.size() != targetSize) {
      throw CorruptPackError("delta target size mismatch");
    }
    return target;
  }

  uint32_t crc32(const uint8_t* data, size_t length, uint32_t seed) {
    uLong crc = seed;
    constexpr size_t kMaxChunk = std::numeric_limits<uInt>::max();
    while (length > 0) {
      size_t chunk = std::min(length, kMaxChunk);
      crc = ::crc32(crc, data, static_cast<uInt>(chunk));
      data += chunk;
      length -= chunk;
    }
    return static_cast<uint32_t>(crc);
  }

  std::string sha1Raw(const uint8_t* data, size_t length) {
    unsigned char hash[SHA_DIGEST_LENGTH];
    SHA1(data, length, hash);
    return std::string(reinterpret_cast<char*>(hash), SHA_DIGEST_LENGTH);
  }
}
