#include "core/lock_file.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace {
  fs::path lockPathFor(const fs::path& target) {
    fs::path lock = target;
    lock += ".lock";
    return lock;
  }

  std::string systemError(const std::string& action, const fs::path& path) {
    return action + " '" + path.string() + "': " + std::strerror(errno);
  }
}

LockError::LockError(const fs::path& lockPath)
  : std::runtime_error("Unable to create '" + lockPath.string() + "': File exists.") {}

LockFile::LockFile(const fs::path& target)
  : targetPath(target), lockPath(lockPathFor(target)), descriptor(-1) {
  if (!targetPath.parent_path().empty()) {
    fs::create_directories(targetPath.parent_path());
  }
  descriptor = ::open(lockPath.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
  if (descriptor >= 0) {
    return;
  }
  if (errno == EEXIST) {
    throw LockError(lockPath);
  }
  throw std::runtime_error(systemError("Unable to create", lockPath));
}

LockFile::~LockFile() {
  rollback();
}

void LockFile::closeDescriptor() {
  if (descriptor >= 0) {
    ::close(descriptor);
    descriptor = -1;
  }
}

void LockFile::write(const std::string& content) {
  if (!isHeld()) {
    throw std::logic_error("write to released lock " + lockPath.string());
  }
  size_t written = 0;
  while (written < content.size()) {
    ssize_t result = ::write(descriptor, content.data() + written, content.size() - written);
    if (result < 0 && errno == EINTR) {
      continue;
    }
    if (result < 0) {
      throw std::runtime_error(systemError("Unable to write", lockPath));
    }
    written += static_cast<size_t>(result);
  }
}

void LockFile::commit() {
  if (!isHeld()) {
    throw std::logic_error("commit of released lock " + lockPath.string());
  }
  if (::fsync(descriptor) != 0 && errno != EINVAL) {
    throw std::runtime_error(systemError("Unable to sync", lockPath));
  }
  closeDescriptor();
  if (std::rename(lockPath.c_str(), targetPath.c_str()) != 0) {
    std::string message = systemError("Unable to rename", lockPath);
    ::unlink(lockPath.c_str());
    throw std::runtime_error(message);
  }
}

void LockFile::rollback() {
  if (!isHeld()) {
    return;
  }
  closeDescriptor();
  ::unlink(lockPath.c_str());
}

void writeFileAtomically(const fs::path& target, const std::string& content) {
  LockFile lock(target);
  lock.write(content);
  lock.commit();
}
