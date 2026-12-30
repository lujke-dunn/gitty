#include "core/index.h"
#include "core/lock_file.h"
#include "core/object_util.h"
#include <algorithm>
#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <openssl/sha.h>
#include <sstream>
#include <tuple>

namespace {
  constexpr size_t kHeaderSize = 12;
  constexpr size_t kChecksumSize = SHA_DIGEST_LENGTH;
  constexpr size_t kFixedEntrySize = 62;
  constexpr size_t kExtendedFieldSize = 2;
  constexpr uint16_t kNameMask = 0xFFF;
  constexpr uint32_t kMinVersion = 2;
  constexpr uint32_t kMaxVersion = 4;
  constexpr uint32_t kExtendedVersion = 3;
  constexpr uint32_t kBaseVersion = 2;
  constexpr uint32_t kPathPrefixVersion = 4;

  IndexTimestamp modificationTime(const struct stat& st) {
#ifdef __APPLE__
    return {static_cast<uint32_t>(st.st_mtimespec.tv_sec), static_cast<uint32_t>(st.st_mtimespec.tv_nsec)};
#else
    return {static_cast<uint32_t>(st.st_mtim.tv_sec), static_cast<uint32_t>(st.st_mtim.tv_nsec)};
#endif
  }

  IndexTimestamp changeTime(const struct stat& st) {
#ifdef __APPLE__
    return {static_cast<uint32_t>(st.st_ctimespec.tv_sec), static_cast<uint32_t>(st.st_ctimespec.tv_nsec)};
#else
    return {static_cast<uint32_t>(st.st_ctim.tv_sec), static_cast<uint32_t>(st.st_ctim.tv_nsec)};
#endif
  }

  std::optional<IndexTimestamp> fileModificationTime(const fs::path& path) {
    struct stat st;
    if (::stat(path.c_str(), &st) != 0) {
      return std::nullopt;
    }
    return modificationTime(st);
  }

  uint32_t readUint32(const std::string& data, size_t offset) {
    uint32_t value = 0;
    std::memcpy(&value, data.data() + offset, sizeof(value));
    return ntohl(value);
  }

  uint16_t readUint16(const std::string& data, size_t offset) {
    uint16_t value = 0;
    std::memcpy(&value, data.data() + offset, sizeof(value));
    return ntohs(value);
  }

  void writeUint32(std::string& out, uint32_t value) {
    uint32_t networkOrder = htonl(value);
    out.append(reinterpret_cast<const char*>(&networkOrder), sizeof(networkOrder));
  }

  void writeUint16(std::string& out, uint16_t value) {
    uint16_t networkOrder = htons(value);
    out.append(reinterpret_cast<const char*>(&networkOrder), sizeof(networkOrder));
  }

  size_t onDiskEntrySize(size_t fixedSize, size_t pathLength) {
    return (fixedSize + pathLength + 8) & ~static_cast<size_t>(7);
  }

  std::string sha1(const std::string& data, size_t length) {
    unsigned char hash[SHA_DIGEST_LENGTH];
    SHA1(reinterpret_cast<const unsigned char*>(data.data()), length, hash);
    return std::string(reinterpret_cast<const char*>(hash), SHA_DIGEST_LENGTH);
  }

  std::string hexWord(uint32_t value) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%08x", value);
    return buffer;
  }

  uint64_t decodeVarint(const std::string& data, size_t& offset, size_t end) {
    if (offset >= end) throw IndexCorruptError("truncated path prefix");
    unsigned char c = static_cast<unsigned char>(data[offset++]);
    uint64_t value = c & 127;
    while (c & 128) {
      if (offset >= end) throw IndexCorruptError("truncated path prefix");
      value += 1;
      c = static_cast<unsigned char>(data[offset++]);
      value = (value << 7) + (c & 127);
    }
    return value;
  }

  bool entryLess(const IndexEntry& a, const IndexEntry& b) {
    return std::make_tuple(std::cref(a.path), a.stage()) < std::make_tuple(std::cref(b.path), b.stage());
  }

  bool isWithin(const std::string& path, const std::string& directory) {
    return path.size() > directory.size() && path.compare(0, directory.size(), directory) == 0
        && path[directory.size()] == '/';
  }
}

IndexCorruptError::IndexCorruptError(const std::string& reason)
  : std::runtime_error("index file corrupt"), reason(reason) {}

mode_t IndexEntry::modeFromStat(const struct stat& st) {
  if (S_ISLNK(st.st_mode)) return 0120000;
  if (S_ISDIR(st.st_mode)) return 0160000;
  return (st.st_mode & S_IXUSR) ? 0100755 : 0100644;
}

IndexEntry IndexEntry::fromStat(const std::string& path, const std::string& oid, const struct stat& st) {
  IndexEntry entry(path, oid, modeFromStat(st));
  entry.updateStat(st);
  return entry;
}

void IndexEntry::updateStat(const struct stat& st) {
  IndexTimestamp changed = changeTime(st);
  IndexTimestamp modified = modificationTime(st);
  ctime_sec = changed.sec;
  ctime_nsec = changed.nsec;
  mtime_sec = modified.sec;
  mtime_nsec = modified.nsec;
  dev = static_cast<uint32_t>(st.st_dev);
  ino = static_cast<uint32_t>(st.st_ino);
  uid = static_cast<uint32_t>(st.st_uid);
  gid = static_cast<uint32_t>(st.st_gid);
  size = static_cast<uint32_t>(st.st_size);
}

bool IndexEntry::matchesStat(const struct stat& st) const {
  IndexTimestamp changed = changeTime(st);
  IndexTimestamp modified = modificationTime(st);
  return mtime_sec == modified.sec && mtime_nsec == modified.nsec
      && ctime_sec == changed.sec && ctime_nsec == changed.nsec
      && ino == static_cast<uint32_t>(st.st_ino)
      && uid == static_cast<uint32_t>(st.st_uid)
      && gid == static_cast<uint32_t>(st.st_gid)
      && size == static_cast<uint32_t>(st.st_size)
      && mode == modeFromStat(st);
}

Index::Index(const fs::path& gitPath, const fs::path& workTreePath)
  : indexPath(gitPath / "index"), workTree(workTreePath.empty() ? gitPath.parent_path() : workTreePath) {
  load();
}

Index::~Index() = default;
Index::Index(Index&& other) noexcept = default;
Index& Index::operator=(Index&& other) noexcept = default;

void Index::load() {
  entries.clear();
  unmerged.clear();
  fileTimestamp.reset();
  dirty = false;
  upToDate.clear();

  std::ifstream file(indexPath, std::ios::binary);
  if (!file.is_open()) {
    return;
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  parse(buffer.str());
  fileTimestamp = fileModificationTime(indexPath);
}

void Index::parse(const std::string& data) {
  if (data.size() < kHeaderSize + kChecksumSize) {
    throw IndexCorruptError("index file smaller than expected");
  }
  if (std::memcmp(data.data(), "DIRC", 4) != 0) {
    throw IndexCorruptError("bad signature " + hexWord(readUint32(data, 0)));
  }
  uint32_t version = readUint32(data, 4);
  if (version < kMinVersion || version > kMaxVersion) {
    throw IndexCorruptError("bad index version " + std::to_string(version));
  }

  size_t end = data.size() - kChecksumSize;
  std::string trailer = data.substr(end);
  if (trailer != std::string(kChecksumSize, '\0') && sha1(data, end) != trailer) {
    throw IndexCorruptError("bad index file sha1 signature");
  }

  uint32_t count = readUint32(data, 8);
  size_t offset = kHeaderSize;
  std::string previousPath;
  std::optional<IndexEntry> previous;

  for (uint32_t i = 0; i < count; i++) {
    if (offset + kFixedEntrySize > end) {
      throw IndexCorruptError("entry " + std::to_string(i) + " truncated");
    }
    IndexEntry entry;
    entry.ctime_sec = readUint32(data, offset);
    entry.ctime_nsec = readUint32(data, offset + 4);
    entry.mtime_sec = readUint32(data, offset + 8);
    entry.mtime_nsec = readUint32(data, offset + 12);
    entry.dev = readUint32(data, offset + 16);
    entry.ino = readUint32(data, offset + 20);
    entry.mode = readUint32(data, offset + 24);
    entry.uid = readUint32(data, offset + 28);
    entry.gid = readUint32(data, offset + 32);
    entry.size = readUint32(data, offset + 36);
    entry.oid = ObjectUtils::toHex(data.substr(offset + 40, ObjectUtils::kRawOidLength));
    uint16_t flags = readUint16(data, offset + 60);

    size_t fixedSize = kFixedEntrySize;
    if (flags & IndexEntry::kExtendedFlag) {
      if (version < kExtendedVersion || offset + fixedSize + kExtendedFieldSize > end) {
        throw IndexCorruptError("unexpected extended flags");
      }
      entry.extendedFlags = readUint16(data, offset + fixedSize);
      fixedSize += kExtendedFieldSize;
    }
    entry.flags = static_cast<uint16_t>(flags & ~(kNameMask | IndexEntry::kExtendedFlag));
    size_t nameStart = offset + fixedSize;

    if (version == kPathPrefixVersion) {
      size_t cursor = nameStart;
      uint64_t strip = decodeVarint(data, cursor, end);
      size_t terminator = data.find('\0', cursor);
      if (strip > previousPath.size() || terminator == std::string::npos || terminator >= end) {
        throw IndexCorruptError("bad path prefix");
      }
      entry.path = previousPath.substr(0, previousPath.size() - strip) + data.substr(cursor, terminator - cursor);
      offset = terminator + 1;
    } else {
      size_t nameLength = flags & kNameMask;
      if (nameLength == kNameMask) {
        size_t terminator = data.find('\0', nameStart + nameLength);
        if (terminator == std::string::npos || terminator >= end) {
          throw IndexCorruptError("unterminated path");
        }
        nameLength = terminator - nameStart;
      } else if (nameStart + nameLength >= end || data[nameStart + nameLength] != '\0') {
        throw IndexCorruptError("bad path length");
      }
      entry.path = data.substr(nameStart, nameLength);
      size_t entrySize = onDiskEntrySize(fixedSize, nameLength);
      if (offset + entrySize > end) {
        throw IndexCorruptError("entry " + std::to_string(i) + " truncated");
      }
      offset += entrySize;
    }

    if (entry.path.empty() || entry.path.find('\0') != std::string::npos) {
      throw IndexCorruptError("invalid path");
    }
    if (previous) {
      if (!entryLess(*previous, entry)) {
        throw IndexCorruptError("unordered stage entries in index");
      }
      if (previous->path == entry.path && previous->stage() == 0) {
        throw IndexCorruptError("multiple stage entries for merged file '" + entry.path + "'");
      }
    }
    previousPath = entry.path;
    previous = entry;
    if (entry.stage() == 0) {
      entries.emplace(entry.path, entry);
    } else {
      unmerged.push_back(entry);
    }
  }

  while (offset + 8 <= end) {
    std::string signature = data.substr(offset, 4);
    uint32_t extensionSize = readUint32(data, offset + 4);
    if (offset + 8 + static_cast<uint64_t>(extensionSize) > end) {
      throw IndexCorruptError("extension " + signature + " truncated");
    }
    if (signature[0] < 'A' || signature[0] > 'Z') {
      throw IndexCorruptError("index uses " + signature + " extension, which we do not understand");
    }
    offset += 8 + extensionSize;
  }
  if (offset != end) {
    throw IndexCorruptError("trailing garbage");
  }
}

std::string Index::serialize() const {
  std::vector<const IndexEntry*> ordered;
  ordered.reserve(entries.size() + unmerged.size());
  bool needsExtended = false;
  for (const auto& [path, entry] : entries) {
    ordered.push_back(&entry);
    needsExtended = needsExtended || entry.extendedFlags != 0;
  }
  for (const auto& entry : unmerged) {
    ordered.push_back(&entry);
    needsExtended = needsExtended || entry.extendedFlags != 0;
  }
  std::sort(ordered.begin(), ordered.end(),
            [](const IndexEntry* a, const IndexEntry* b) { return entryLess(*a, *b); });

  std::string data;
  data.append("DIRC", 4);
  writeUint32(data, needsExtended ? kExtendedVersion : kBaseVersion);
  writeUint32(data, static_cast<uint32_t>(ordered.size()));

  for (const IndexEntry* entry : ordered) {
    size_t start = data.size();
    writeUint32(data, entry->ctime_sec);
    writeUint32(data, entry->ctime_nsec);
    writeUint32(data, entry->mtime_sec);
    writeUint32(data, entry->mtime_nsec);
    writeUint32(data, entry->dev);
    writeUint32(data, entry->ino);
    writeUint32(data, entry->mode);
    writeUint32(data, entry->uid);
    writeUint32(data, entry->gid);
    writeUint32(data, entry->size);
    data += ObjectUtils::fromHex(entry->oid);

    bool extended = entry->extendedFlags != 0;
    uint16_t flags = static_cast<uint16_t>(entry->flags & ~(kNameMask | IndexEntry::kExtendedFlag));
    flags |= static_cast<uint16_t>(std::min<size_t>(entry->path.size(), kNameMask));
    if (extended) flags |= IndexEntry::kExtendedFlag;
    writeUint16(data, flags);
    if (extended) writeUint16(data, entry->extendedFlags);

    data += entry->path;
    size_t fixedSize = kFixedEntrySize + (extended ? kExtendedFieldSize : 0);
    size_t written = data.size() - start;
    data.append(onDiskEntrySize(fixedSize, entry->path.size()) - written, '\0');
  }

  data += sha1(data, data.size());
  return data;
}

void Index::smudgeRacyEntries(const IndexTimestamp& writeTime) {
  for (auto& [path, entry] : entries) {
    if (upToDate.count(path) != 0) {
      continue;
    }
    if (!(entry.mtime() < writeTime) && !(entry.mtime_sec == 0 && entry.mtime_nsec == 0)) {
      entry.size = 0;
    }
  }
}

void Index::writeTo(LockFile& target) {
  if (auto lockTime = fileModificationTime(target.getLockPath())) {
    smudgeRacyEntries(*lockTime);
  }
  target.write(serialize());
  target.commit();
  fileTimestamp = fileModificationTime(indexPath);
  dirty = false;
  upToDate.clear();
}

void Index::persist() {
  if (lock) {
    dirty = true;
    return;
  }
  LockFile immediate(indexPath);
  writeTo(immediate);
}

void Index::discardConflictingEntries(const std::string& path) {
  size_t slash = 0;
  while ((slash = path.find('/', slash)) != std::string::npos) {
    entries.erase(path.substr(0, slash));
    slash++;
  }
  std::string directory = path + "/";
  auto it = entries.lower_bound(directory);
  while (it != entries.end() && it->first.compare(0, directory.size(), directory) == 0) {
    it = entries.erase(it);
  }
  unmerged.erase(std::remove_if(unmerged.begin(), unmerged.end(), [&](const IndexEntry& entry) {
    return entry.path == path || isWithin(entry.path, path) || isWithin(path, entry.path);
  }), unmerged.end());
}

void Index::add(const std::string& path, const std::string& oid, mode_t mode) {
  IndexEntry entry(path, oid, mode);
  struct stat st;
  if (::lstat((workTree / path).c_str(), &st) == 0) {
    entry.updateStat(st);
  }
  add(entry);
}

void Index::add(const IndexEntry& entry) {
  discardConflictingEntries(entry.path);
  IndexEntry stored = entry;
  stored.flags = static_cast<uint16_t>(stored.flags & ~(kNameMask | IndexEntry::kExtendedFlag | IndexEntry::kStageMask));
  entries[stored.path] = stored;
  if (stored.mtime_sec != 0 || stored.mtime_nsec != 0) {
    upToDate.insert(stored.path);
  } else {
    upToDate.erase(stored.path);
  }
  persist();
}

void Index::remove(const std::string& path) {
  size_t before = entries.size() + unmerged.size();
  entries.erase(path);
  unmerged.erase(std::remove_if(unmerged.begin(), unmerged.end(),
                                [&](const IndexEntry& entry) { return entry.path == path; }),
                 unmerged.end());
  if (entries.size() + unmerged.size() != before || !lock) {
    persist();
  }
}

void Index::clear() {
  entries.clear();
  unmerged.clear();
  persist();
}

bool Index::isStaged(const std::string& path) const {
  return entries.find(path) != entries.end();
}

const IndexEntry* Index::find(const std::string& path) const {
  auto it = entries.find(path);
  return it == entries.end() ? nullptr : &it->second;
}

bool Index::isTrackedDirectory(const std::string& directory) const {
  if (directory.empty()) {
    return !entries.empty() || !unmerged.empty();
  }
  std::string prefix = directory + "/";
  auto it = entries.lower_bound(prefix);
  if (it != entries.end() && it->first.compare(0, prefix.size(), prefix) == 0) {
    return true;
  }
  return std::any_of(unmerged.begin(), unmerged.end(),
                     [&](const IndexEntry& entry) { return isWithin(entry.path, directory); });
}

const std::map<std::string, IndexEntry>& Index::getEntries() const {
  return entries;
}

const std::vector<IndexEntry>& Index::getUnmergedEntries() const {
  return unmerged;
}

void Index::lockForUpdate() {
  if (lock) {
    return;
  }
  lock = std::make_unique<LockFile>(indexPath);
  try {
    load();
  } catch (...) {
    lock.reset();
    throw;
  }
}

bool Index::tryLockForUpdate() {
  try {
    lockForUpdate();
    return true;
  } catch (const LockError&) {
    return false;
  }
}

void Index::writeUpdates() {
  if (!lock) {
    throw std::logic_error("index is not locked for update");
  }
  std::unique_ptr<LockFile> held = std::move(lock);
  if (dirty) {
    writeTo(*held);
  }
}

void Index::releaseLock() {
  lock.reset();
}

bool Index::isRacy(const IndexEntry& entry) const {
  return fileTimestamp.has_value() && !(entry.mtime() < *fileTimestamp);
}

void Index::refreshStat(const std::string& path, const struct stat& st) {
  auto it = entries.find(path);
  if (it == entries.end()) {
    return;
  }
  it->second.updateStat(st);
  upToDate.insert(path);
  dirty = true;
}
