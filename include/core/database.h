#ifndef DATABASE_H
#define DATABASE_H

#include "core/git_object.h"
#include "core/loose_object_store.h"
#include "core/object_source.h"
#include <filesystem>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class ObjectNotFoundError : public std::runtime_error {
  public:
    explicit ObjectNotFoundError(const std::string& oid);
};

class Database {
  private:
    fs::path objectsPath;
    LooseObjectStore looseObjects;
    std::vector<std::unique_ptr<ObjectSource>> packSources;
    std::vector<std::unique_ptr<ObjectSource>> alternateSources;
    std::vector<std::unique_ptr<ObjectSource>> fallbackSources;

    void loadAlternates(const fs::path& directory, int depth, std::set<fs::path>& visited);
    std::vector<const ObjectSource*> sourcesInOrder() const;

  public:
    explicit Database(const fs::path& objectsPath);

    const fs::path& getObjectsPath() const { return objectsPath; }

    void addFallbackSource(std::unique_ptr<ObjectSource> source);
    void reloadPacks();
    size_t packCount() const { return packSources.size(); }

    static std::vector<std::unique_ptr<ObjectSource>> openPacks(const fs::path& objectsPath);

    std::string store(GitObject& object);
    std::string writeObject(const std::string& type, const std::string& content);

    bool exists(const std::string& oid) const;
    RawObject read(const std::string& oid) const;
    RawObject readTyped(const std::string& oid, const std::string& expectedType) const;
    std::set<std::string> findOidsWithPrefix(const std::string& hexPrefix) const;
};

#endif
