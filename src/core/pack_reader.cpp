#include "core/pack_reader.h"
#include "core/object_util.h"
#include <algorithm>
#include <unordered_set>
#include <vector>

PackReader::PackReader(const fs::path& packPath) : path(packPath), file(std::make_unique<MappedFile>(packPath)) {
  header = PackFormat::parsePackHeader(file->data(), file->size());
}

uint64_t PackReader::dataEnd() const {
  return file->size() - PackFormat::kTrailerSize;
}

PackFormat::EntryHeader PackReader::entryHeaderAt(uint64_t offset) const {
  if (offset < PackFormat::kHeaderSize || offset >= dataEnd()) {
    throw PackFormat::CorruptPackError("object offset " + std::to_string(offset) + " out of range in " +
                                       path.string());
  }
  return PackFormat::parseEntryHeader(file->data() + offset, static_cast<size_t>(dataEnd() - offset), offset);
}

std::string PackReader::inflateEntry(uint64_t offset, const PackFormat::EntryHeader& entry, size_t* consumed) const {
  uint64_t start = offset + entry.headerLength;
  if (start > dataEnd()) {
    throw PackFormat::CorruptPackError("object data out of range in " + path.string());
  }
  return PackFormat::inflateExact(file->data() + start, static_cast<size_t>(dataEnd() - start), entry.size, consumed);
}

uint32_t PackReader::crcOfRange(uint64_t begin, uint64_t end) const {
  if (begin > end || end > dataEnd()) {
    throw PackFormat::CorruptPackError("crc range out of bounds in " + path.string());
  }
  return PackFormat::crc32(file->data() + begin, static_cast<size_t>(end - begin));
}

std::string PackReader::checksum() const {
  return std::string(reinterpret_cast<const char*>(file->data() + dataEnd()), PackFormat::kTrailerSize);
}

bool PackReader::verify() const {
  return PackFormat::sha1Raw(file->data(), static_cast<size_t>(dataEnd())) == checksum();
}

PackObjectCache::PackObjectCache(size_t maxBytes, size_t maxEntries) : maxBytes(maxBytes), maxEntries(maxEntries) {}

std::shared_ptr<const RawObject> PackObjectCache::get(uint64_t offset) {
  auto found = lookup.find(offset);
  if (found == lookup.end()) {
    return nullptr;
  }
  order.splice(order.begin(), order, found->second);
  return found->second->second;
}

void PackObjectCache::put(uint64_t offset, std::shared_ptr<const RawObject> object) {
  size_t cost = object->content.size();
  if (maxEntries == 0 || cost > maxBytes / 4) {
    return;
  }
  if (auto found = lookup.find(offset); found != lookup.end()) {
    order.splice(order.begin(), order, found->second);
    return;
  }
  order.emplace_front(offset, std::move(object));
  lookup[offset] = order.begin();
  currentBytes += cost;
  while (order.size() > maxEntries || currentBytes > maxBytes) {
    const Entry& victim = order.back();
    currentBytes -= victim.second->content.size();
    lookup.erase(victim.first);
    order.pop_back();
  }
}

namespace {
  fs::path packPathFor(const fs::path& indexPath) {
    fs::path packPath = indexPath;
    packPath.replace_extension(".pack");
    return packPath;
  }
}

PackObjectSource::PackObjectSource(const fs::path& indexPath, const fs::path& packPath)
  : indexPath(indexPath), index(indexPath), pack(packPath), cache(kDefaultCacheBytes, kDefaultCacheEntries) {
  if (index.size() != pack.getObjectCount()) {
    throw PackFormat::CorruptPackError("pack index " + indexPath.string() + " does not match pack object count");
  }
}

PackObjectSource::PackObjectSource(const fs::path& indexPath) : PackObjectSource(indexPath, packPathFor(indexPath)) {}

bool PackObjectSource::contains(const std::string& oid) const {
  if (!ObjectUtils::isFullOid(oid)) {
    return false;
  }
  return index.findPosition(ObjectUtils::fromHex(oid)).has_value();
}

std::optional<RawObject> PackObjectSource::read(const std::string& oid) const {
  if (!ObjectUtils::isFullOid(oid)) {
    return std::nullopt;
  }
  auto offset = index.findOffset(ObjectUtils::fromHex(oid));
  if (!offset) {
    return std::nullopt;
  }
  return *resolve(*offset);
}

void PackObjectSource::collectOidsWithPrefix(const std::string& hexPrefix, std::set<std::string>& out) const {
  index.collectOidsWithPrefix(hexPrefix, out);
}

RawObject PackObjectSource::readAtOffset(uint64_t offset) const {
  return *resolve(offset);
}

std::shared_ptr<const RawObject> PackObjectSource::resolve(uint64_t offset) const {
  struct PendingDelta {
    uint64_t offset;
    PackFormat::EntryHeader header;
  };

  std::lock_guard<std::mutex> guard(cacheMutex);
  std::vector<PendingDelta> chain;
  std::unordered_set<uint64_t> visited;
  std::shared_ptr<const RawObject> current;
  uint64_t position = offset;

  while (true) {
    if (auto cached = cache.get(position)) {
      current = cached;
      break;
    }
    if (!visited.insert(position).second) {
      throw PackFormat::CorruptPackError("delta cycle detected in " + pack.getPath().string());
    }
    PackFormat::EntryHeader header = pack.entryHeaderAt(position);
    if (PackFormat::isBaseType(header.type)) {
      current = std::make_shared<const RawObject>(
        RawObject{PackFormat::typeName(header.type), pack.inflateEntry(position, header)});
      cache.put(position, current);
      break;
    }
    uint64_t next = 0;
    if (header.type == PackFormat::kOfsDelta) {
      next = header.baseOffset;
    } else {
      auto baseOffset = index.findOffset(header.baseOid);
      if (!baseOffset) {
        throw PackFormat::CorruptPackError("delta base " + ObjectUtils::toHex(header.baseOid) + " missing from " +
                                           pack.getPath().string());
      }
      next = *baseOffset;
    }
    chain.push_back({position, std::move(header)});
    position = next;
  }

  for (auto link = chain.rbegin(); link != chain.rend(); ++link) {
    std::string delta = pack.inflateEntry(link->offset, link->header);
    current = std::make_shared<const RawObject>(RawObject{current->type, PackFormat::applyDelta(current->content, delta)});
    cache.put(link->offset, current);
  }
  return current;
}

bool PackObjectSource::verify() const {
  if (!pack.verify() || !index.verify() || index.packChecksum() != pack.checksum()) {
    return false;
  }
  std::vector<std::pair<uint64_t, size_t>> byOffset;
  byOffset.reserve(index.size());
  for (size_t position = 0; position < index.size(); ++position) {
    byOffset.emplace_back(index.offsetAt(position), position);
  }
  std::sort(byOffset.begin(), byOffset.end());
  try {
    for (size_t i = 0; i < byOffset.size(); ++i) {
      auto [offset, position] = byOffset[i];
      uint64_t end = i + 1 < byOffset.size() ? byOffset[i + 1].first : pack.dataEnd();
      if (auto expected = index.crcAt(position); expected && *expected != pack.crcOfRange(offset, end)) {
        return false;
      }
      auto object = resolve(offset);
      if (ObjectUtils::hashObject(object->type, object->content) != index.hexOidAt(position)) {
        return false;
      }
    }
  } catch (const std::exception&) {
    return false;
  }
  return true;
}
