#ifndef LOCK_FILE_H
#define LOCK_FILE_H

#include <filesystem>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

class LockError : public std::runtime_error {
  public:
    explicit LockError(const fs::path& lockPath);
};

class LockFile {
  private:
    fs::path targetPath;
    fs::path lockPath;
    int descriptor;

    void closeDescriptor();

  public:
    explicit LockFile(const fs::path& target);
    ~LockFile();

    LockFile(const LockFile&) = delete;
    LockFile& operator=(const LockFile&) = delete;

    const fs::path& getLockPath() const { return lockPath; }
    bool isHeld() const { return descriptor >= 0; }

    void write(const std::string& content);
    void commit();
    void rollback();
};

void writeFileAtomically(const fs::path& target, const std::string& content);

#endif
