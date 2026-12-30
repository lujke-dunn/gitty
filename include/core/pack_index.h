#ifndef PACK_INDEX_H
#define PACK_INDEX_H

#include "core/mapped_file.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct PackIndexEntry {
  std::string oid;
  uint64_t offset = 0;
  uint32_t crc32 = 0;
};

class PackIndex {
  private:
    std::unique_ptr<MappedFile> file;
    uint32_t version = 0;
    uint32_t count = 0;
    const uint8_t* fanoutTable = nullptr;
    const uint8_t* oidTable = nullptr;
    size_t oidStride = 0;
    const uint8_t* crcTable = nullptr;
    const uint8_t* offsetTable = nullptr;
    const uint8_t* largeOffsetTable = nullptr;
    size_t largeOffsetCount = 0;

    const uint8_t* oidPointer(size_t position) const;
    uint32_t fanout(int byte) const;
    size_t lowerBound(const uint8_t* key) const;

  public:
    static constexpr uint64_t kDefaultOff32Limit = 0x7fffffff;

    explicit PackIndex(const fs::path& indexPath);

    uint32_t getVersion() const { return version; }
    size_t size() const { return count; }

    std::string oidAt(size_t position) const;
    std::string hexOidAt(size_t position) const;
    uint64_t offsetAt(size_t position) const;
    std::optional<uint32_t> crcAt(size_t position) const;

    std::optional<size_t> findPosition(const std::string& rawOid) const;
    std::optional<uint64_t> findOffset(const std::string& rawOid) const;
    void collectOidsWithPrefix(const std::string& hexPrefix, std::set<std::string>& out) const;

    std::string packChecksum() const;
    std::string indexChecksum() const;
    bool verify() const;

    static std::string serializeV2(std::vector<PackIndexEntry> entries, const std::string& rawPackChecksum,
                                   uint64_t off32Limit = kDefaultOff32Limit);
    static std::string serializeV1(std::vector<PackIndexEntry> entries, const std::string& rawPackChecksum);
};

#endif
