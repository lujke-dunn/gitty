#ifndef PACK_H
#define PACK_H

#include "core/database.h"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

enum class PackObjectType : int {
  Commit = 1,
  Tree = 2,
  Blob = 3,
  Tag = 4,
  OfsDelta = 6,
  RefDelta = 7,
};

PackObjectType packTypeFor(const std::string& objectType);

struct PackEntry {
  std::string oid;
  PackObjectType baseType = PackObjectType::Blob;
  std::string data;
  std::optional<std::string> deltaBase;
};

class PackWriter {
  private:
    const Database& database;
    std::vector<PackEntry> entries;
    std::map<std::string, size_t> entryIndex;
    std::string trailerHex;

    static void writeEntryHeader(std::string& out, PackObjectType type, uint64_t size);
    static void writeOffsetEncoding(std::string& out, uint64_t distance);
    std::vector<size_t> writeOrder() const;

  public:
    explicit PackWriter(const Database& objectDatabase);

    bool addObject(const std::string& oid);
    void addDelta(const std::string& oid, const std::string& baseOid, std::string deltaData);
    bool contains(const std::string& oid) const { return entryIndex.count(oid) > 0; }

    size_t objectCount() const { return entries.size(); }
    std::string write();
    const std::string& checksum() const { return trailerHex; }
};

#endif
