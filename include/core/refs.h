#ifndef A_GIT_CLONE_REFS_H
#define A_GIT_CLONE_REFS_H

#include <filesystem>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class RefError : public std::runtime_error {
  public:
    explicit RefError(const std::string& message);
};

struct RefEntry {
  std::string name;
  std::string oid;
  std::string symbolicTarget;
};

class Refs {
  private:
    struct PackedRef {
      std::string oid;
      std::string peeled;
    };

    fs::path gitPath;

    fs::path pathFor(const std::string& name) const;
    std::optional<std::string> readLooseContent(const std::string& name) const;
    std::map<std::string, PackedRef> readPackedRefs() const;
    void writePackedRefs(const std::map<std::string, PackedRef>& refs) const;
    void ensureNoNameConflict(const std::string& name) const;
    void removeEmptyParents(const fs::path& start) const;
    void writeRefFile(const std::string& name, const std::string& content) const;
    void validateWritableName(const std::string& name) const;

  public:
    explicit Refs(const fs::path& gitPath);

    static bool isValidRefName(const std::string& name);
    static bool isValidBranchName(const std::string& branchName);
    static bool isPseudoRef(const std::string& name);

    std::optional<std::string> readSymbolicRef(const std::string& name) const;
    std::string resolveSymbolicChain(const std::string& name) const;
    std::optional<std::string> resolve(const std::string& name) const;
    bool exists(const std::string& name) const;
    std::vector<RefEntry> list(const std::string& prefix) const;

    void updateRef(const std::string& name, const std::string& oid);
    void updateSymbolicRef(const std::string& name, const std::string& target);
    void deleteRef(const std::string& name);
    void advanceHead(const std::string& oid);

    std::string getCurrentBranch() const;
    std::string getHeadCommit() const;
    bool isDetachedHead() const;

    bool branchExists(const std::string& branchName) const;
    std::string getBranchCommit(const std::string& branchName) const;
    void setHeadToBranch(const std::string& branchName);
    void detachHead(const std::string& commitOid);
    void createBranch(const std::string& branchName, const std::string& commitOid);
    void deleteBranch(const std::string& branchName);
};

#endif
