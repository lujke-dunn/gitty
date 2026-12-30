#ifndef PACK_H
#define PACK_H

#include "core/database.h"
#include <filesystem>
#include <ostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class PackFile {
  private:
    Database database;
    std::vector<std::string> objectOids;

    void writePackedSize(std::ostream& out, size_t size, int type);

  public:
    explicit PackFile(const fs::path& gitPath);

    void addObject(const std::string& oid);
    std::string generate();

    size_t getObjectCount() const { return objectOids.size(); }
};

#endif
