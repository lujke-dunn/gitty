#include "core/pack.h"
#include "core/object_util.h"
#include <algorithm>
#include <stdexcept>

namespace {
  constexpr unsigned char kContinuationBit = 0x80;
  constexpr uint32_t kPackVersion = 2;

  void appendBigEndian32(std::string& out, uint32_t value) {
    out.push_back(static_cast<char>((value >> 24) & 0xFF));
    out.push_back(static_cast<char>((value >> 16) & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
    out.push_back(static_cast<char>(value & 0xFF));
  }

  int typeRank(PackObjectType type) {
    switch (type) {
      case PackObjectType::Commit: return 0;
      case PackObjectType::Tag: return 1;
      case PackObjectType::Tree: return 2;
      default: return 3;
    }
  }
}

PackObjectType packTypeFor(const std::string& objectType) {
  if (objectType == "commit") return PackObjectType::Commit;
  if (objectType == "tree") return PackObjectType::Tree;
  if (objectType == "blob") return PackObjectType::Blob;
  if (objectType == "tag") return PackObjectType::Tag;
  throw std::runtime_error("cannot pack object of unknown type '" + objectType + "'");
}

PackWriter::PackWriter(const Database& objectDatabase) : database(objectDatabase) {}

bool PackWriter::addObject(const std::string& oid) {
  if (contains(oid)) {
    return false;
  }
  RawObject object = database.read(oid);
  PackEntry entry;
  entry.oid = oid;
  entry.baseType = packTypeFor(object.type);
  entry.data = std::move(object.content);
  entryIndex[oid] = entries.size();
  entries.push_back(std::move(entry));
  return true;
}

void PackWriter::addDelta(const std::string& oid, const std::string& baseOid, std::string deltaData) {
  if (contains(oid)) {
    throw std::runtime_error("object " + oid + " is already in the pack");
  }
  if (oid == baseOid) {
    throw std::runtime_error("object " + oid + " cannot be a delta against itself");
  }
  PackEntry entry;
  entry.oid = oid;
  entry.data = std::move(deltaData);
  entry.deltaBase = baseOid;
  if (auto base = entryIndex.find(baseOid); base != entryIndex.end()) {
    entry.baseType = entries[base->second].baseType;
  }
  entryIndex[oid] = entries.size();
  entries.push_back(std::move(entry));
}

void PackWriter::writeEntryHeader(std::string& out, PackObjectType type, uint64_t size) {
  unsigned char byte = static_cast<unsigned char>(((static_cast<int>(type) & 0x7) << 4) | (size & 0x0F));
  size >>= 4;
  while (size > 0) {
    out.push_back(static_cast<char>(byte | kContinuationBit));
    byte = static_cast<unsigned char>(size & 0x7F);
    size >>= 7;
  }
  out.push_back(static_cast<char>(byte));
}

void PackWriter::writeOffsetEncoding(std::string& out, uint64_t distance) {
  unsigned char buffer[16];
  size_t position = sizeof(buffer) - 1;
  buffer[position] = static_cast<unsigned char>(distance & 0x7F);
  while (distance >>= 7) {
    --distance;
    buffer[--position] = static_cast<unsigned char>(kContinuationBit | (distance & 0x7F));
  }
  out.append(reinterpret_cast<const char*>(buffer + position), sizeof(buffer) - position);
}

std::vector<size_t> PackWriter::writeOrder() const {
  std::vector<size_t> order;
  std::vector<size_t> pendingDeltas;
  for (size_t i = 0; i < entries.size(); ++i) {
    if (entries[i].deltaBase) {
      pendingDeltas.push_back(i);
    } else {
      order.push_back(i);
    }
  }
  std::stable_sort(order.begin(), order.end(), [this](size_t a, size_t b) {
    return typeRank(entries[a].baseType) < typeRank(entries[b].baseType);
  });

  std::vector<bool> emitted(entries.size(), false);
  for (size_t index : order) emitted[index] = true;

  while (!pendingDeltas.empty()) {
    std::vector<size_t> blocked;
    for (size_t index : pendingDeltas) {
      auto base = entryIndex.find(*entries[index].deltaBase);
      if (base == entryIndex.end() || emitted[base->second]) {
        order.push_back(index);
        emitted[index] = true;
      } else {
        blocked.push_back(index);
      }
    }
    if (blocked.size() == pendingDeltas.size()) {
      throw std::runtime_error("delta chain cycle detected while writing pack");
    }
    pendingDeltas = std::move(blocked);
  }
  return order;
}

std::string PackWriter::write() {
  std::string pack;
  pack.append("PACK", 4);
  appendBigEndian32(pack, kPackVersion);
  appendBigEndian32(pack, static_cast<uint32_t>(entries.size()));

  std::map<std::string, uint64_t> offsets;
  for (size_t index : writeOrder()) {
    const PackEntry& entry = entries[index];
    uint64_t offset = pack.size();
    offsets[entry.oid] = offset;

    if (!entry.deltaBase) {
      writeEntryHeader(pack, entry.baseType, entry.data.size());
    } else if (auto base = offsets.find(*entry.deltaBase); base != offsets.end()) {
      writeEntryHeader(pack, PackObjectType::OfsDelta, entry.data.size());
      writeOffsetEncoding(pack, offset - base->second);
    } else {
      writeEntryHeader(pack, PackObjectType::RefDelta, entry.data.size());
      pack += ObjectUtils::fromHex(*entry.deltaBase);
    }
    pack += ObjectUtils::compress(entry.data);
  }

  trailerHex = ObjectUtils::sha1Hex(pack);
  pack += ObjectUtils::fromHex(trailerHex);
  return pack;
}
