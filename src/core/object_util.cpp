#include "core/object_util.h"
#include "core/database.h"
#include <array>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <openssl/sha.h>
#include <zlib.h>

namespace ObjectUtils {

  namespace {
    constexpr size_t kChunkSize = 64 * 1024;

    const Bytef* asBytes(const std::string& data) {
      return reinterpret_cast<const Bytef*>(data.data());
    }

    int hexDigitValue(char c) {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return -1;
    }

    std::string readWholeFile(const fs::path& path) {
      std::ifstream file(path, std::ios::binary);
      if (!file) {
        throw std::runtime_error("unable to open " + path.string());
      }
      std::ostringstream buffer;
      buffer << file.rdbuf();
      return buffer.str();
    }
  }

  std::string compress(const std::string& data) {
    uLongf compressedSize = compressBound(data.size());
    std::string compressed(compressedSize, '\0');
    int result = compress2(reinterpret_cast<Bytef*>(compressed.data()), &compressedSize,
                           asBytes(data), data.size(), Z_DEFAULT_COMPRESSION);
    if (result != Z_OK) {
      throw std::runtime_error("zlib compression failed with code " + std::to_string(result));
    }
    compressed.resize(compressedSize);
    return compressed;
  }

  std::string decompress(const std::string& compressed) {
    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) {
      throw std::runtime_error("unable to initialise zlib inflate");
    }

    stream.next_in = const_cast<Bytef*>(asBytes(compressed));
    stream.avail_in = static_cast<uInt>(compressed.size());

    std::string output;
    std::array<char, kChunkSize> chunk{};
    int result = Z_OK;
    while (result != Z_STREAM_END) {
      stream.next_out = reinterpret_cast<Bytef*>(chunk.data());
      stream.avail_out = static_cast<uInt>(chunk.size());
      result = inflate(&stream, Z_NO_FLUSH);
      if (result != Z_OK && result != Z_STREAM_END) {
        inflateEnd(&stream);
        throw std::runtime_error("corrupt zlib stream (code " + std::to_string(result) + ")");
      }
      output.append(chunk.data(), chunk.size() - stream.avail_out);
      bool stalled = stream.avail_in == 0 && stream.avail_out != 0 && result != Z_STREAM_END;
      if (stalled) {
        inflateEnd(&stream);
        throw std::runtime_error("truncated zlib stream");
      }
    }

    inflateEnd(&stream);
    return output;
  }

  std::string toHex(const std::string& binary) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(binary.size() * 2);
    for (unsigned char byte : binary) {
      hex += digits[byte >> 4];
      hex += digits[byte & 0x0F];
    }
    return hex;
  }

  std::string fromHex(const std::string& hex) {
    if (hex.size() % 2 != 0) {
      throw std::runtime_error("invalid hex string: " + hex);
    }
    std::string binary;
    binary.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
      int high = hexDigitValue(hex[i]);
      int low = hexDigitValue(hex[i + 1]);
      if (high < 0 || low < 0) {
        throw std::runtime_error("invalid hex string: " + hex);
      }
      binary += static_cast<char>((high << 4) | low);
    }
    return binary;
  }

  bool isHex(const std::string& text) {
    for (char c : text) {
      if (hexDigitValue(c) < 0) return false;
    }
    return !text.empty();
  }

  bool isFullOid(const std::string& text) {
    return text.size() == kHexOidLength && isHex(text);
  }

  std::string sha1Hex(const std::string& data) {
    unsigned char hash[SHA_DIGEST_LENGTH];
    SHA1(reinterpret_cast<const unsigned char*>(data.data()), data.size(), hash);
    return toHex(std::string(reinterpret_cast<char*>(hash), SHA_DIGEST_LENGTH));
  }

  std::string frameObject(const std::string& type, const std::string& content) {
    std::string framed = type + " " + std::to_string(content.size());
    framed += '\0';
    framed += content;
    return framed;
  }

  std::string hashObject(const std::string& type, const std::string& content) {
    return sha1Hex(frameObject(type, content));
  }

  fs::path loosePath(const fs::path& objectsPath, const std::string& oid) {
    return objectsPath / oid.substr(0, 2) / oid.substr(2);
  }

  std::string readLooseObject(const fs::path& objectsPath, const std::string& oid) {
    fs::path path = loosePath(objectsPath, oid);
    if (!fs::exists(path)) {
      throw std::runtime_error("Object not found: " + oid);
    }
    try {
      return decompress(readWholeFile(path));
    } catch (const std::exception& error) {
      throw std::runtime_error("Failed to decompress object " + oid + ": " + error.what());
    }
  }

  std::string readObject(const fs::path& objectsPath, const std::string& oid) {
    RawObject object = Database(objectsPath).read(oid);
    return frameObject(object.type, object.content);
  }

  std::pair<std::string, std::string> parseObject(const std::string& objectData) {
    size_t spacePos = objectData.find(' ');
    if (spacePos == std::string::npos) {
      throw std::runtime_error("Invalid object format: no space found");
    }

    size_t nullPos = objectData.find('\0', spacePos);
    if (nullPos == std::string::npos) {
      throw std::runtime_error("Invalid object format: no null byte found");
    }

    std::string type = objectData.substr(0, spacePos);
    std::string declaredSize = objectData.substr(spacePos + 1, nullPos - spacePos - 1);
    std::string content = objectData.substr(nullPos + 1);

    if (declaredSize != std::to_string(content.size())) {
      throw std::runtime_error("Invalid object format: size mismatch");
    }

    return {type, content};
  }

  int getTypeInt(const std::string& type) {
    if (type == "commit") return 1;
    if (type == "tree")   return 2;
    if (type == "blob")   return 3;
    if (type == "tag")    return 4;
    throw std::runtime_error("Unknown object type: " + type);
  }

}
