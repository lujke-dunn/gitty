#include "core/index.h"
#include "core/lock_file.h"
#include "core/object_util.h"
#include <algorithm>
#include <arpa/inet.h>
#include <cstring>
#include <fstream>
#include <iostream>
#include <openssl/sha.h>
#include <sstream>
#include <sys/stat.h>
#include <vector>

namespace {
  constexpr uint32_t kIndexVersion = 2;
  constexpr size_t kFixedEntrySize = 62;
  constexpr uint16_t kPathLengthMask = 0xFFF;

  uint32_t readUint32(std::istream& in) {
    uint32_t value = 0;
    in.read(reinterpret_cast<char*>(&value), sizeof(value));
    return ntohl(value);
  }

  uint16_t readUint16(std::istream& in) {
    uint16_t value = 0;
    in.read(reinterpret_cast<char*>(&value), sizeof(value));
    return ntohs(value);
  }

  void writeUint32(std::ostream& out, uint32_t value) {
    uint32_t networkOrder = htonl(value);
    out.write(reinterpret_cast<const char*>(&networkOrder), sizeof(networkOrder));
  }

  void writeUint16(std::ostream& out, uint16_t value) {
    uint16_t networkOrder = htons(value);
    out.write(reinterpret_cast<const char*>(&networkOrder), sizeof(networkOrder));
  }

  size_t paddingFor(size_t pathLength) {
    size_t entrySize = kFixedEntrySize + pathLength;
    return (8 - (entrySize % 8)) % 8;
  }
}

Index::Index(const fs::path& gitPath) : indexPath(gitPath / "index") {
  if (fs::exists(indexPath)) {
    load();
  }
}

void Index::load() {
  std::ifstream file(indexPath, std::ios::binary);
  if (!file.is_open()) return;

  char signature[4];
  file.read(signature, 4);
  if (std::memcmp(signature, "DIRC", 4) != 0) {
    std::cerr << "Invalid index signature" << std::endl;
    return;
  }

  uint32_t version = readUint32(file);
  if (version != kIndexVersion) {
    std::cerr << "Unsupported index version: " << version << std::endl;
    return;
  }

  uint32_t entryCount = readUint32(file);
  for (uint32_t i = 0; i < entryCount; i++) {
    IndexEntry entry;
    entry.ctime_sec = readUint32(file);
    entry.ctime_nsec = readUint32(file);
    entry.mtime_sec = readUint32(file);
    entry.mtime_nsec = readUint32(file);
    entry.dev = readUint32(file);
    entry.ino = readUint32(file);
    entry.mode = readUint32(file);
    entry.uid = readUint32(file);
    entry.gid = readUint32(file);
    entry.size = readUint32(file);

    std::string rawOid(ObjectUtils::kRawOidLength, '\0');
    file.read(rawOid.data(), static_cast<std::streamsize>(rawOid.size()));
    entry.oid = ObjectUtils::toHex(rawOid);

    uint16_t pathLength = readUint16(file) & kPathLengthMask;
    std::string path(pathLength, '\0');
    file.read(path.data(), pathLength);
    entry.path = path;

    file.seekg(static_cast<std::streamoff>(paddingFor(pathLength)), std::ios::cur);
    entries[entry.path] = entry;
  }
}

std::string Index::serialize() const {
  std::ostringstream data;
  data.write("DIRC", 4);
  writeUint32(data, kIndexVersion);
  writeUint32(data, static_cast<uint32_t>(entries.size()));

  for (const auto& [path, entry] : entries) {
    writeUint32(data, entry.ctime_sec);
    writeUint32(data, entry.ctime_nsec);
    writeUint32(data, entry.mtime_sec);
    writeUint32(data, entry.mtime_nsec);
    writeUint32(data, entry.dev);
    writeUint32(data, entry.ino);
    writeUint32(data, entry.mode);
    writeUint32(data, entry.uid);
    writeUint32(data, entry.gid);
    writeUint32(data, entry.size);
    data << ObjectUtils::fromHex(entry.oid);

    size_t flagLength = std::min<size_t>(path.length(), kPathLengthMask);
    writeUint16(data, static_cast<uint16_t>(flagLength));
    data.write(path.c_str(), static_cast<std::streamsize>(path.length()));
    data << std::string(paddingFor(path.length()), '\0');
  }

  std::string content = data.str();
  unsigned char hash[SHA_DIGEST_LENGTH];
  SHA1(reinterpret_cast<const unsigned char*>(content.data()), content.size(), hash);
  content.append(reinterpret_cast<const char*>(hash), SHA_DIGEST_LENGTH);
  return content;
}

void Index::write() {
  writeFileAtomically(indexPath, serialize());
}

void Index::captureStat(IndexEntry& entry) const {
  fs::path filePath = indexPath.parent_path().parent_path() / entry.path;
  struct stat st;
  if (lstat(filePath.c_str(), &st) != 0) {
    return;
  }
  entry.ctime_sec = static_cast<uint32_t>(st.st_ctime);
  entry.mtime_sec = static_cast<uint32_t>(st.st_mtime);
  entry.dev = static_cast<uint32_t>(st.st_dev);
  entry.ino = static_cast<uint32_t>(st.st_ino);
  entry.uid = st.st_uid;
  entry.gid = st.st_gid;
  entry.size = static_cast<uint32_t>(st.st_size);
}

void Index::add(const std::string& path, const std::string& oid, mode_t mode) {
  IndexEntry entry(path, oid, mode);
  captureStat(entry);
  entries[path] = entry;
  write();
}

void Index::remove(const std::string& path) {
  entries.erase(path);
  write();
}

bool Index::isStaged(const std::string& path) const {
  return entries.find(path) != entries.end();
}

const std::map<std::string, IndexEntry>& Index::getEntries() const {
  return entries;
}

void Index::clear() {
  entries.clear();
  write();
}
