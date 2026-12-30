#include "core/pack_index.h"
#include "core/object_util.h"
#include "core/pack_format.h"
#include <algorithm>
#include <cctype>
#include <cstring>

namespace {
  constexpr size_t kOidSize = 20;
  constexpr size_t kFanoutSize = 256 * 4;
  constexpr size_t kV2HeaderSize = 8;
  constexpr size_t kTrailerSize = 40;
  constexpr uint8_t kV2Magic[4] = {0xff, 't', 'O', 'c'};

  void sortEntries(std::vector<PackIndexEntry>& entries) {
    std::sort(entries.begin(), entries.end(),
              [](const PackIndexEntry& left, const PackIndexEntry& right) { return left.oid < right.oid; });
    for (const auto& entry : entries) {
      if (entry.oid.size() != kOidSize) {
        throw std::runtime_error("pack index entry has an invalid object id");
      }
    }
    for (size_t i = 1; i < entries.size(); ++i) {
      if (entries[i].oid == entries[i - 1].oid) {
        throw std::runtime_error("duplicate object " + ObjectUtils::toHex(entries[i].oid) + " in pack");
      }
    }
  }

  void appendFanout(std::string& out, const std::vector<PackIndexEntry>& entries) {
    size_t position = 0;
    for (int byte = 0; byte < 256; ++byte) {
      while (position < entries.size() && static_cast<uint8_t>(entries[position].oid[0]) <= byte) {
        ++position;
      }
      PackFormat::appendBigEndian32(out, static_cast<uint32_t>(position));
    }
  }

  void appendTrailer(std::string& out, const std::string& rawPackChecksum) {
    if (rawPackChecksum.size() != kOidSize) {
      throw std::runtime_error("invalid pack checksum");
    }
    out += rawPackChecksum;
    out += PackFormat::sha1Raw(reinterpret_cast<const uint8_t*>(out.data()), out.size());
  }
}

PackIndex::PackIndex(const fs::path& indexPath) : file(std::make_unique<MappedFile>(indexPath)) {
  const uint8_t* data = file->data();
  size_t length = file->size();
  auto corrupt = [&](const std::string& why) {
    return PackFormat::CorruptPackError("corrupt pack index " + indexPath.string() + ": " + why);
  };

  size_t tablesStart = 0;
  if (length >= kV2HeaderSize && std::memcmp(data, kV2Magic, 4) == 0) {
    version = PackFormat::readBigEndian32(data + 4);
    if (version != 2) {
      throw corrupt("unsupported version " + std::to_string(version));
    }
    tablesStart = kV2HeaderSize;
  } else {
    version = 1;
  }

  if (length < tablesStart + kFanoutSize + kTrailerSize) {
    throw corrupt("file too short");
  }
  fanoutTable = data + tablesStart;
  for (int byte = 1; byte < 256; ++byte) {
    if (fanout(byte) < fanout(byte - 1)) {
      throw corrupt("non-monotonic fanout table");
    }
  }
  count = fanout(255);

  size_t afterFanout = tablesStart + kFanoutSize;
  if (version == 1) {
    size_t expected = afterFanout + static_cast<size_t>(count) * (4 + kOidSize) + kTrailerSize;
    if (length != expected) {
      throw corrupt("unexpected size");
    }
    oidTable = data + afterFanout + 4;
    oidStride = 4 + kOidSize;
    offsetTable = data + afterFanout;
  } else {
    size_t minimum = afterFanout + static_cast<size_t>(count) * (kOidSize + 4 + 4) + kTrailerSize;
    if (length < minimum || (length - minimum) % 8 != 0) {
      throw corrupt("unexpected size");
    }
    oidTable = data + afterFanout;
    oidStride = kOidSize;
    crcTable = oidTable + static_cast<size_t>(count) * kOidSize;
    offsetTable = crcTable + static_cast<size_t>(count) * 4;
    largeOffsetTable = offsetTable + static_cast<size_t>(count) * 4;
    largeOffsetCount = (length - minimum) / 8;
  }
}

uint32_t PackIndex::fanout(int byte) const {
  return PackFormat::readBigEndian32(fanoutTable + static_cast<size_t>(byte) * 4);
}

const uint8_t* PackIndex::oidPointer(size_t position) const {
  return oidTable + position * oidStride;
}

std::string PackIndex::oidAt(size_t position) const {
  if (position >= count) {
    throw std::out_of_range("pack index position out of range");
  }
  return std::string(reinterpret_cast<const char*>(oidPointer(position)), kOidSize);
}

std::string PackIndex::hexOidAt(size_t position) const {
  return ObjectUtils::toHex(oidAt(position));
}

uint64_t PackIndex::offsetAt(size_t position) const {
  if (position >= count) {
    throw std::out_of_range("pack index position out of range");
  }
  if (version == 1) {
    return PackFormat::readBigEndian32(offsetTable + position * oidStride);
  }
  uint32_t value = PackFormat::readBigEndian32(offsetTable + position * 4);
  if ((value & 0x80000000u) == 0) {
    return value;
  }
  size_t largeIndex = value & 0x7fffffffu;
  if (largeIndex >= largeOffsetCount) {
    throw PackFormat::CorruptPackError("pack index large offset out of range");
  }
  return PackFormat::readBigEndian64(largeOffsetTable + largeIndex * 8);
}

std::optional<uint32_t> PackIndex::crcAt(size_t position) const {
  if (position >= count) {
    throw std::out_of_range("pack index position out of range");
  }
  if (!crcTable) {
    return std::nullopt;
  }
  return PackFormat::readBigEndian32(crcTable + position * 4);
}

size_t PackIndex::lowerBound(const uint8_t* key) const {
  size_t low = key[0] == 0 ? 0 : fanout(key[0] - 1);
  size_t high = fanout(key[0]);
  while (low < high) {
    size_t middle = low + (high - low) / 2;
    if (std::memcmp(oidPointer(middle), key, kOidSize) < 0) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low;
}

std::optional<size_t> PackIndex::findPosition(const std::string& rawOid) const {
  if (rawOid.size() != kOidSize) {
    return std::nullopt;
  }
  const auto* key = reinterpret_cast<const uint8_t*>(rawOid.data());
  size_t position = lowerBound(key);
  if (position < count && std::memcmp(oidPointer(position), key, kOidSize) == 0) {
    return position;
  }
  return std::nullopt;
}

std::optional<uint64_t> PackIndex::findOffset(const std::string& rawOid) const {
  if (auto position = findPosition(rawOid)) {
    return offsetAt(*position);
  }
  return std::nullopt;
}

void PackIndex::collectOidsWithPrefix(const std::string& hexPrefix, std::set<std::string>& out) const {
  if (hexPrefix.empty() || hexPrefix.size() > 2 * kOidSize || !ObjectUtils::isHex(hexPrefix)) {
    return;
  }
  std::string lowered = hexPrefix;
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::string padded = lowered;
  padded.resize(2 * kOidSize, '0');
  std::string key = ObjectUtils::fromHex(padded);

  for (size_t position = lowerBound(reinterpret_cast<const uint8_t*>(key.data())); position < count; ++position) {
    std::string hex = hexOidAt(position);
    if (hex.compare(0, lowered.size(), lowered) != 0) {
      break;
    }
    out.insert(hex);
  }
}

std::string PackIndex::packChecksum() const {
  return std::string(reinterpret_cast<const char*>(file->data() + file->size() - kTrailerSize), kOidSize);
}

std::string PackIndex::indexChecksum() const {
  return std::string(reinterpret_cast<const char*>(file->data() + file->size() - kOidSize), kOidSize);
}

bool PackIndex::verify() const {
  std::string computed = PackFormat::sha1Raw(file->data(), file->size() - kOidSize);
  if (computed != indexChecksum()) {
    return false;
  }
  for (size_t position = 1; position < count; ++position) {
    if (std::memcmp(oidPointer(position - 1), oidPointer(position), kOidSize) >= 0) {
      return false;
    }
  }
  return true;
}

std::string PackIndex::serializeV2(std::vector<PackIndexEntry> entries, const std::string& rawPackChecksum,
                                   uint64_t off32Limit) {
  sortEntries(entries);
  std::string out(reinterpret_cast<const char*>(kV2Magic), 4);
  PackFormat::appendBigEndian32(out, 2);
  appendFanout(out, entries);
  for (const auto& entry : entries) {
    out += entry.oid;
  }
  for (const auto& entry : entries) {
    PackFormat::appendBigEndian32(out, entry.crc32);
  }
  std::vector<uint64_t> largeOffsets;
  for (const auto& entry : entries) {
    bool large = (entry.offset >> 31) != 0 || entry.offset > off32Limit;
    if (large) {
      PackFormat::appendBigEndian32(out, 0x80000000u | static_cast<uint32_t>(largeOffsets.size()));
      largeOffsets.push_back(entry.offset);
    } else {
      PackFormat::appendBigEndian32(out, static_cast<uint32_t>(entry.offset));
    }
  }
  for (uint64_t offset : largeOffsets) {
    PackFormat::appendBigEndian64(out, offset);
  }
  appendTrailer(out, rawPackChecksum);
  return out;
}

std::string PackIndex::serializeV1(std::vector<PackIndexEntry> entries, const std::string& rawPackChecksum) {
  sortEntries(entries);
  std::string out;
  appendFanout(out, entries);
  for (const auto& entry : entries) {
    if (entry.offset > 0xffffffffu) {
      throw std::runtime_error("pack too large for index version 1");
    }
    PackFormat::appendBigEndian32(out, static_cast<uint32_t>(entry.offset));
    out += entry.oid;
  }
  appendTrailer(out, rawPackChecksum);
  return out;
}
