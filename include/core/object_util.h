#ifndef OBJECT_UTILS_H
#define OBJECT_UTILS_H

#include <string>
#include <utility>
#include <filesystem>

namespace fs = std::filesystem;

namespace ObjectUtils {
  constexpr size_t kRawOidLength = 20;
  constexpr size_t kHexOidLength = 40;

  std::string compress(const std::string& data);
  std::string decompress(const std::string& compressed);

  std::string toHex(const std::string& binary);
  std::string fromHex(const std::string& hex);
  bool isHex(const std::string& text);
  bool isFullOid(const std::string& text);

  std::string sha1Hex(const std::string& data);
  std::string frameObject(const std::string& type, const std::string& content);
  std::string hashObject(const std::string& type, const std::string& content);

  fs::path loosePath(const fs::path& objectsPath, const std::string& oid);
  std::string readLooseObject(const fs::path& objectsPath, const std::string& oid);

  std::string readObject(const fs::path& objectsPath, const std::string& oid);

  std::pair<std::string, std::string> parseObject(const std::string& objectData);

  int getTypeInt(const std::string& type);
}

#endif
