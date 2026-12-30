#ifndef REVISION_H
#define REVISION_H

#include "core/database.h"
#include "core/refs.h"
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

class RevisionError : public std::runtime_error {
  public:
    explicit RevisionError(const std::string& message);
};

class RevisionResolver {
  private:
    Refs refs;
    Database database;

    std::string resolveBase(const std::string& base, const std::string& revision) const;
    std::optional<std::string> resolveShortOid(const std::string& prefix) const;
    std::string nthParent(const std::string& oid, size_t n, const std::string& revision) const;
    std::string nthAncestor(const std::string& oid, size_t generations, const std::string& revision) const;
    std::string peelTo(const std::string& oid, const std::string& targetType, const std::string& revision) const;
    std::string peelTags(const std::string& oid) const;

  public:
    explicit RevisionResolver(const fs::path& gitDir);

    std::optional<std::string> resolveRefName(const std::string& name) const;
    std::string resolve(const std::string& revision) const;
    std::string resolveCommit(const std::string& revision) const;
    std::string resolveTree(const std::string& revision) const;
};

#endif
