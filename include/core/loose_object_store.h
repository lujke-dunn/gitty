#ifndef LOOSE_OBJECT_STORE_H
#define LOOSE_OBJECT_STORE_H

#include "core/object_source.h"
#include <filesystem>

namespace fs = std::filesystem;

class LooseObjectStore : public ObjectSource {
  private:
    fs::path objectsPath;

    fs::path pathFor(const std::string& oid) const;

  public:
    explicit LooseObjectStore(const fs::path& objectsPath);

    bool contains(const std::string& oid) const override;
    std::optional<RawObject> read(const std::string& oid) const override;
    void collectOidsWithPrefix(const std::string& hexPrefix, std::set<std::string>& out) const override;

    void write(const std::string& oid, const std::string& framedObject) const;
};

#endif
