#include "core/pack.h"
#include "core/object_util.h"
#include <arpa/inet.h>
#include <sstream>

namespace {
  constexpr unsigned char kContinuationBit = 0x80;
  constexpr uint32_t kPackVersion = 2;
}

PackFile::PackFile(const fs::path& gitPath) : database(gitPath / "objects") {}

void PackFile::addObject(const std::string& oid) {
  objectOids.push_back(oid);
}

void PackFile::writePackedSize(std::ostream& out, size_t size, int type) {
  unsigned char header = static_cast<unsigned char>(((type & 0x7) << 4) | (size & 0x0F));
  size >>= 4;
  while (size > 0) {
    out.put(static_cast<char>(header | kContinuationBit));
    header = static_cast<unsigned char>(size & 0x7F);
    size >>= 7;
  }
  out.put(static_cast<char>(header));
}

std::string PackFile::generate() {
  std::ostringstream packData;
  packData.write("PACK", 4);
  uint32_t version = htonl(kPackVersion);
  packData.write(reinterpret_cast<const char*>(&version), 4);
  uint32_t count = htonl(static_cast<uint32_t>(objectOids.size()));
  packData.write(reinterpret_cast<const char*>(&count), 4);

  for (const auto& oid : objectOids) {
    RawObject object = database.read(oid);
    writePackedSize(packData, object.content.size(), ObjectUtils::getTypeInt(object.type));
    packData << ObjectUtils::compress(object.content);
  }

  std::string packContent = packData.str();
  return packContent + ObjectUtils::fromHex(ObjectUtils::sha1Hex(packContent));
}
