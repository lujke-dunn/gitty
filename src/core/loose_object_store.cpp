#include "core/loose_object_store.h"
#include "core/object_util.h"
#include <fstream>
#include <random>
#include <stdexcept>

namespace {
  std::string uniqueSuffix() {
    static thread_local std::mt19937_64 generator{std::random_device{}()};
    return std::to_string(generator());
  }

  void writeBytes(const fs::path& path, const std::string& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
      throw std::runtime_error("unable to create temporary object file " + path.string());
    }
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
    if (!file) {
      throw std::runtime_error("unable to write temporary object file " + path.string());
    }
  }

  void makeReadOnly(const fs::path& path) {
    std::error_code ignored;
    fs::permissions(path, fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read,
                    fs::perm_options::replace, ignored);
  }
}

LooseObjectStore::LooseObjectStore(const fs::path& objectsPath) : objectsPath(objectsPath) {}

fs::path LooseObjectStore::pathFor(const std::string& oid) const {
  return ObjectUtils::loosePath(objectsPath, oid);
}

bool LooseObjectStore::contains(const std::string& oid) const {
  return ObjectUtils::isFullOid(oid) && fs::exists(pathFor(oid));
}

std::optional<RawObject> LooseObjectStore::read(const std::string& oid) const {
  if (!contains(oid)) {
    return std::nullopt;
  }
  auto [type, content] = ObjectUtils::parseObject(ObjectUtils::readLooseObject(objectsPath, oid));
  return RawObject{std::move(type), std::move(content)};
}

void LooseObjectStore::collectOidsWithPrefix(const std::string& hexPrefix, std::set<std::string>& out) const {
  if (hexPrefix.size() < 2) {
    return;
  }
  fs::path fanoutDir = objectsPath / hexPrefix.substr(0, 2);
  if (!fs::is_directory(fanoutDir)) {
    return;
  }
  std::string rest = hexPrefix.substr(2);
  for (const auto& entry : fs::directory_iterator(fanoutDir)) {
    std::string name = entry.path().filename().string();
    std::string oid = hexPrefix.substr(0, 2) + name;
    if (name.compare(0, rest.size(), rest) == 0 && ObjectUtils::isFullOid(oid)) {
      out.insert(oid);
    }
  }
}

void LooseObjectStore::write(const std::string& oid, const std::string& framedObject) const {
  fs::path target = pathFor(oid);
  fs::create_directories(target.parent_path());

  fs::path temporary = target.parent_path() / ("tmp_obj_" + uniqueSuffix());
  try {
    writeBytes(temporary, ObjectUtils::compress(framedObject));
    makeReadOnly(temporary);
    fs::rename(temporary, target);
  } catch (...) {
    std::error_code ignored;
    fs::remove(temporary, ignored);
    throw;
  }
}
