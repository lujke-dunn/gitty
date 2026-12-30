#ifndef INDEX_PACK_H
#define INDEX_PACK_H

#include "core/database.h"
#include "core/pack_index.h"
#include <cstdint>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

struct IndexPackOptions {
  bool fixThin = false;
  uint32_t indexVersion = 2;
  uint64_t off32Limit = PackIndex::kDefaultOff32Limit;
};

struct IndexPackResult {
  std::string packHash;
  fs::path packPath;
  fs::path indexPath;
  uint32_t objectCount = 0;
  uint32_t deltaCount = 0;
  uint32_t thinBasesAppended = 0;
};

struct UnpackResult {
  uint32_t objectCount = 0;
  uint32_t deltaCount = 0;
};

IndexPackResult indexPack(const Database& database, const fs::path& packFile, const fs::path& packDir, bool fixThin);
IndexPackResult indexPack(const Database& database, const fs::path& packFile, const fs::path& packDir,
                          const IndexPackOptions& options);
IndexPackResult indexPackData(const Database& database, std::string packData, const fs::path& packDir,
                              const IndexPackOptions& options = {});

UnpackResult unpackObjects(Database& database, const fs::path& packFile);
UnpackResult unpackObjectsData(Database& database, const std::string& packData);

#endif
