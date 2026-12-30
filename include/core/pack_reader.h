#ifndef PACK_READER_H
#define PACK_READER_H

#include "core/mapped_file.h"
#include "core/object_source.h"
#include "core/pack_format.h"
#include "core/pack_index.h"
#include <cstdint>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace fs = std::filesystem;

class PackReader {
  private:
    fs::path path;
    std::unique_ptr<MappedFile> file;
    PackFormat::PackHeader header;

  public:
    explicit PackReader(const fs::path& packPath);

    const fs::path& getPath() const { return path; }
    uint32_t getVersion() const { return header.version; }
    uint32_t getObjectCount() const { return header.objectCount; }
    uint64_t dataEnd() const;

    PackFormat::EntryHeader entryHeaderAt(uint64_t offset) const;
    std::string inflateEntry(uint64_t offset, const PackFormat::EntryHeader& entry, size_t* consumed = nullptr) const;
    uint32_t crcOfRange(uint64_t begin, uint64_t end) const;

    std::string checksum() const;
    bool verify() const;
};

class PackObjectCache {
  private:
    using Entry = std::pair<uint64_t, std::shared_ptr<const RawObject>>;

    size_t maxBytes;
    size_t maxEntries;
    size_t currentBytes = 0;
    std::list<Entry> order;
    std::unordered_map<uint64_t, std::list<Entry>::iterator> lookup;

  public:
    PackObjectCache(size_t maxBytes, size_t maxEntries);

    std::shared_ptr<const RawObject> get(uint64_t offset);
    void put(uint64_t offset, std::shared_ptr<const RawObject> object);
    size_t size() const { return order.size(); }
    size_t bytes() const { return currentBytes; }
};

class PackObjectSource : public ObjectSource {
  private:
    fs::path indexPath;
    PackIndex index;
    PackReader pack;
    mutable std::mutex cacheMutex;
    mutable PackObjectCache cache;

    std::shared_ptr<const RawObject> resolve(uint64_t offset) const;

  public:
    static constexpr size_t kDefaultCacheBytes = 32 * 1024 * 1024;
    static constexpr size_t kDefaultCacheEntries = 512;

    PackObjectSource(const fs::path& indexPath, const fs::path& packPath);
    explicit PackObjectSource(const fs::path& indexPath);

    bool contains(const std::string& oid) const override;
    std::optional<RawObject> read(const std::string& oid) const override;
    void collectOidsWithPrefix(const std::string& hexPrefix, std::set<std::string>& out) const override;

    RawObject readAtOffset(uint64_t offset) const;
    bool verify() const;

    const fs::path& getIndexPath() const { return indexPath; }
    const PackIndex& getIndex() const { return index; }
    const PackReader& getPack() const { return pack; }
};

#endif
