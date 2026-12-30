#include "core/index_pack.h"
#include "core/object_util.h"
#include "core/pack_format.h"
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <sstream>
#include <unordered_map>
#include <vector>
#include <zlib.h>

namespace {
  struct ParsedEntry {
    uint64_t offset = 0;
    uint64_t end = 0;
    int packedType = 0;
    int realType = 0;
    uint64_t baseOffset = 0;
    std::string baseOid;
    std::string delta;
    std::string oid;
    uint32_t crc = 0;
    bool resolved = false;
  };

  struct ExternalBase {
    int type = 0;
    std::string oid;
    std::string content;
  };

  using ObjectCallback = std::function<void(int type, const std::string& content)>;

  const uint8_t* bytesOf(const std::string& data) {
    return reinterpret_cast<const uint8_t*>(data.data());
  }

  std::string deflateFast(const std::string& data) {
    uLongf capacity = compressBound(static_cast<uLong>(data.size()));
    std::string out(capacity, '\0');
    int status = compress2(reinterpret_cast<Bytef*>(out.data()), &capacity,
                           reinterpret_cast<const Bytef*>(data.data()), static_cast<uLong>(data.size()), Z_BEST_SPEED);
    if (status != Z_OK) {
      throw std::runtime_error("zlib compression failed with code " + std::to_string(status));
    }
    out.resize(capacity);
    return out;
  }

  std::string readFileBytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
      throw std::runtime_error("unable to open pack " + path.string());
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
  }

  void writeFileAtomically(const fs::path& target, const std::string& bytes) {
    static thread_local std::mt19937_64 generator{std::random_device{}()};
    fs::path temporary = target.parent_path() / ("tmp_" + target.filename().string() + "_" + std::to_string(generator()));
    {
      std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
      if (!file) {
        throw std::runtime_error("unable to create " + temporary.string());
      }
      file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
      file.close();
      if (!file) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw std::runtime_error("unable to write " + temporary.string());
      }
    }
    std::error_code ignored;
    fs::permissions(temporary, fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read,
                    fs::perm_options::replace, ignored);
    std::error_code renameError;
    fs::rename(temporary, target, renameError);
    if (renameError) {
      fs::remove(temporary, ignored);
      throw std::runtime_error("unable to move pack file into place at " + target.string() + ": " +
                               renameError.message());
    }
  }

  class PackParser {
    private:
      const std::string& data;
      std::vector<ParsedEntry> entries;
      std::unordered_map<uint64_t, std::vector<size_t>> ofsChildren;
      std::unordered_map<std::string, std::vector<size_t>> refChildren;
      ObjectCallback onObject;
      uint32_t resolvedCount = 0;

      void parseEntries(uint32_t objectCount) {
        uint64_t dataEnd = data.size() - PackFormat::kTrailerSize;
        uint64_t position = PackFormat::kHeaderSize;
        entries.reserve(objectCount);
        for (uint32_t i = 0; i < objectCount; ++i) {
          if (position >= dataEnd) {
            throw PackFormat::CorruptPackError("pack is truncated: expected " + std::to_string(objectCount) +
                                               " objects, found " + std::to_string(i));
          }
          auto header = PackFormat::parseEntryHeader(bytesOf(data) + position, static_cast<size_t>(dataEnd - position),
                                                     position);
          uint64_t payloadStart = position + header.headerLength;
          size_t consumed = 0;
          std::string payload = PackFormat::inflateExact(bytesOf(data) + payloadStart,
                                                         static_cast<size_t>(dataEnd - payloadStart), header.size,
                                                         &consumed);
          ParsedEntry entry;
          entry.offset = position;
          entry.end = payloadStart + consumed;
          entry.packedType = header.type;
          entry.crc = PackFormat::crc32(bytesOf(data) + position, static_cast<size_t>(entry.end - position));
          if (PackFormat::isBaseType(header.type)) {
            entry.realType = header.type;
            entry.oid = ObjectUtils::fromHex(ObjectUtils::hashObject(PackFormat::typeName(header.type), payload));
          } else {
            entry.baseOffset = header.baseOffset;
            entry.baseOid = std::move(header.baseOid);
            entry.delta = std::move(payload);
          }
          entries.push_back(std::move(entry));
          position = entries.back().end;
        }
        if (position != dataEnd) {
          throw PackFormat::CorruptPackError("pack has trailing garbage after the last object");
        }
      }

      void indexChildren() {
        std::unordered_map<uint64_t, size_t> byOffset;
        for (size_t i = 0; i < entries.size(); ++i) {
          byOffset[entries[i].offset] = i;
        }
        for (size_t i = 0; i < entries.size(); ++i) {
          const ParsedEntry& entry = entries[i];
          if (entry.packedType == PackFormat::kOfsDelta) {
            if (!byOffset.count(entry.baseOffset)) {
              throw PackFormat::CorruptPackError("ofs-delta at offset " + std::to_string(entry.offset) +
                                                 " points to a non-object offset");
            }
            ofsChildren[entry.baseOffset].push_back(i);
          } else if (entry.packedType == PackFormat::kRefDelta) {
            refChildren[entry.baseOid].push_back(i);
          }
        }
      }

      bool hasChildren(uint64_t offset, const std::string& oid, bool hasOffset) const {
        return (hasOffset && ofsChildren.count(offset)) || refChildren.count(oid);
      }

      void resolveTree(std::optional<size_t> rootEntry, int rootType, const std::string& rootOid,
                       std::shared_ptr<const std::string> rootContent) {
        struct Frame {
          std::optional<size_t> entry;
          std::string oid;
          std::shared_ptr<const std::string> content;
        };
        std::vector<Frame> stack;
        stack.push_back({rootEntry, rootOid, std::move(rootContent)});

        while (!stack.empty()) {
          Frame frame = std::move(stack.back());
          stack.pop_back();

          std::vector<size_t> children;
          if (frame.entry) {
            if (auto found = ofsChildren.find(entries[*frame.entry].offset); found != ofsChildren.end()) {
              children.insert(children.end(), found->second.begin(), found->second.end());
            }
          }
          if (auto found = refChildren.find(frame.oid); found != refChildren.end()) {
            children.insert(children.end(), found->second.begin(), found->second.end());
          }

          for (size_t childIndex : children) {
            ParsedEntry& child = entries[childIndex];
            if (child.resolved) {
              continue;
            }
            auto content = std::make_shared<const std::string>(PackFormat::applyDelta(*frame.content, child.delta));
            child.realType = rootType;
            child.oid = ObjectUtils::fromHex(ObjectUtils::hashObject(PackFormat::typeName(rootType), *content));
            child.resolved = true;
            std::string().swap(child.delta);
            ++resolvedCount;
            if (onObject) {
              onObject(rootType, *content);
            }
            stack.push_back({childIndex, child.oid, std::move(content)});
          }
        }
      }

    public:
      PackParser(const std::string& packData, ObjectCallback callback) : data(packData), onObject(std::move(callback)) {}

      void parse() {
        auto header = PackFormat::parsePackHeader(bytesOf(data), data.size());
        std::string trailer = data.substr(data.size() - PackFormat::kTrailerSize);
        if (PackFormat::sha1Raw(bytesOf(data), data.size() - PackFormat::kTrailerSize) != trailer) {
          throw PackFormat::CorruptPackError("pack checksum mismatch");
        }
        parseEntries(header.objectCount);
        indexChildren();
      }

      void resolveInternal() {
        uint64_t dataEnd = data.size() - PackFormat::kTrailerSize;
        for (size_t i = 0; i < entries.size(); ++i) {
          ParsedEntry& entry = entries[i];
          if (!PackFormat::isBaseType(entry.packedType)) {
            continue;
          }
          entry.resolved = true;
          bool needsContent = onObject || hasChildren(entry.offset, entry.oid, true);
          if (!needsContent) {
            continue;
          }
          auto header = PackFormat::parseEntryHeader(bytesOf(data) + entry.offset,
                                                     static_cast<size_t>(dataEnd - entry.offset), entry.offset);
          uint64_t payloadStart = entry.offset + header.headerLength;
          auto content = std::make_shared<const std::string>(PackFormat::inflateExact(
            bytesOf(data) + payloadStart, static_cast<size_t>(dataEnd - payloadStart), header.size));
          if (onObject) {
            onObject(entry.realType, *content);
          }
          resolveTree(i, entry.realType, entry.oid, std::move(content));
        }
      }

      std::vector<ExternalBase> resolveExternal(const Database& database) {
        std::vector<ExternalBase> used;
        for (auto& entry : entries) {
          if (entry.resolved || entry.packedType != PackFormat::kRefDelta) {
            continue;
          }
          std::string hexBase = ObjectUtils::toHex(entry.baseOid);
          if (!database.exists(hexBase)) {
            continue;
          }
          RawObject base = database.read(hexBase);
          if (ObjectUtils::hashObject(base.type, base.content) != hexBase) {
            throw std::runtime_error("local object " + hexBase + " is corrupt");
          }
          int type = PackFormat::typeCode(base.type);
          auto content = std::make_shared<const std::string>(std::move(base.content));
          used.push_back({type, entry.baseOid, *content});
          resolveTree(std::nullopt, type, entry.baseOid, std::move(content));
        }
        return used;
      }

      size_t unresolvedCount() const {
        size_t count = 0;
        for (const auto& entry : entries) {
          if (!entry.resolved) {
            ++count;
          }
        }
        return count;
      }

      uint32_t deltaCount() const { return resolvedCount; }
      const std::vector<ParsedEntry>& getEntries() const { return entries; }
  };

  std::string appendThinBases(const std::string& original, const std::vector<ExternalBase>& bases,
                              uint32_t originalCount, std::vector<PackIndexEntry>& indexEntries) {
    std::string updated = original.substr(0, original.size() - PackFormat::kTrailerSize);
    for (const auto& base : bases) {
      uint64_t offset = updated.size();
      updated += PackFormat::encodeEntryHeader(base.type, base.content.size());
      updated += deflateFast(base.content);
      uint32_t crc = PackFormat::crc32(bytesOf(updated) + offset, static_cast<size_t>(updated.size() - offset));
      indexEntries.push_back({base.oid, offset, crc});
    }
    uint64_t newCount = static_cast<uint64_t>(originalCount) + bases.size();
    if (newCount > 0xffffffffu) {
      throw std::runtime_error("too many objects in pack");
    }
    std::string countBytes;
    PackFormat::appendBigEndian32(countBytes, static_cast<uint32_t>(newCount));
    updated.replace(8, 4, countBytes);
    updated += PackFormat::sha1Raw(bytesOf(updated), updated.size());
    return updated;
  }
}

IndexPackResult indexPack(const Database& database, const fs::path& packFile, const fs::path& packDir, bool fixThin) {
  IndexPackOptions options;
  options.fixThin = fixThin;
  return indexPack(database, packFile, packDir, options);
}

IndexPackResult indexPack(const Database& database, const fs::path& packFile, const fs::path& packDir,
                          const IndexPackOptions& options) {
  return indexPackData(database, readFileBytes(packFile), packDir, options);
}

IndexPackResult indexPackData(const Database& database, std::string packData, const fs::path& packDir,
                              const IndexPackOptions& options) {
  if (options.indexVersion != 1 && options.indexVersion != 2) {
    throw std::invalid_argument("unsupported index version " + std::to_string(options.indexVersion));
  }

  PackParser parser(packData, nullptr);
  parser.parse();
  parser.resolveInternal();

  std::vector<ExternalBase> thinBases;
  if (parser.unresolvedCount() > 0 && options.fixThin) {
    thinBases = parser.resolveExternal(database);
  }
  if (size_t unresolved = parser.unresolvedCount(); unresolved > 0) {
    throw PackFormat::CorruptPackError("pack has " + std::to_string(unresolved) + " unresolved delta" +
                                       (unresolved == 1 ? "" : "s"));
  }

  std::vector<PackIndexEntry> indexEntries;
  indexEntries.reserve(parser.getEntries().size() + thinBases.size());
  for (const auto& entry : parser.getEntries()) {
    indexEntries.push_back({entry.oid, entry.offset, entry.crc});
  }

  auto originalCount = static_cast<uint32_t>(parser.getEntries().size());
  if (!thinBases.empty()) {
    packData = appendThinBases(packData, thinBases, originalCount, indexEntries);
  }

  std::string checksum = packData.substr(packData.size() - PackFormat::kTrailerSize);
  std::string indexBytes = options.indexVersion == 1 ? PackIndex::serializeV1(indexEntries, checksum)
                                                     : PackIndex::serializeV2(indexEntries, checksum, options.off32Limit);

  IndexPackResult result;
  result.packHash = ObjectUtils::toHex(checksum);
  result.packPath = packDir / ("pack-" + result.packHash + ".pack");
  result.indexPath = packDir / ("pack-" + result.packHash + ".idx");
  result.objectCount = static_cast<uint32_t>(indexEntries.size());
  result.deltaCount = parser.deltaCount();
  result.thinBasesAppended = static_cast<uint32_t>(thinBases.size());

  fs::create_directories(packDir);
  if (!fs::exists(result.packPath)) {
    writeFileAtomically(result.packPath, packData);
  }
  writeFileAtomically(result.indexPath, indexBytes);
  return result;
}

UnpackResult unpackObjects(Database& database, const fs::path& packFile) {
  return unpackObjectsData(database, readFileBytes(packFile));
}

UnpackResult unpackObjectsData(Database& database, const std::string& packData) {
  UnpackResult result;
  PackParser parser(packData, [&](int type, const std::string& content) {
    database.writeObject(PackFormat::typeName(type), content);
    ++result.objectCount;
  });
  parser.parse();
  parser.resolveInternal();
  if (parser.unresolvedCount() > 0) {
    parser.resolveExternal(database);
  }
  if (size_t unresolved = parser.unresolvedCount(); unresolved > 0) {
    throw PackFormat::CorruptPackError("pack has " + std::to_string(unresolved) + " unresolved delta" +
                                       (unresolved == 1 ? "" : "s"));
  }
  result.deltaCount = parser.deltaCount();
  return result;
}
