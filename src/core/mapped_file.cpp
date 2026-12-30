#include "core/mapped_file.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

MappedFile::MappedFile(const fs::path& path) {
  int descriptor = ::open(path.c_str(), O_RDONLY);
  if (descriptor < 0) {
    throw std::runtime_error("unable to open " + path.string() + ": " + std::strerror(errno));
  }
  struct stat info {};
  if (::fstat(descriptor, &info) != 0) {
    int error = errno;
    ::close(descriptor);
    throw std::runtime_error("unable to stat " + path.string() + ": " + std::strerror(error));
  }
  length = static_cast<size_t>(info.st_size);
  if (length > 0) {
    void* result = ::mmap(nullptr, length, PROT_READ, MAP_PRIVATE, descriptor, 0);
    if (result == MAP_FAILED) {
      int error = errno;
      ::close(descriptor);
      throw std::runtime_error("unable to map " + path.string() + ": " + std::strerror(error));
    }
    mapping = result;
  }
  ::close(descriptor);
}

MappedFile::~MappedFile() {
  if (mapping) {
    ::munmap(mapping, length);
  }
}
