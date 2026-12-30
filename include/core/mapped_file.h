#ifndef MAPPED_FILE_H
#define MAPPED_FILE_H

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace fs = std::filesystem;

class MappedFile {
  private:
    void* mapping = nullptr;
    size_t length = 0;

  public:
    explicit MappedFile(const fs::path& path);
    ~MappedFile();

    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    const uint8_t* data() const { return static_cast<const uint8_t*>(mapping); }
    size_t size() const { return length; }
};

#endif
