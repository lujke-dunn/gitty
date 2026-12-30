#include "core/database.h"
#include "core/object_util.h"
#include "core/pack_reader.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>

ObjectNotFoundError::ObjectNotFoundError(const std::string& oid)
  : std::runtime_error("object " + oid + " not found") {}

namespace {
  constexpr int kMaxAlternateDepth = 5;
}

Database::Database(const fs::path& objectsPath) : objectsPath(objectsPath), looseObjects(objectsPath) {
  reloadPacks();
}

void Database::addFallbackSource(std::unique_ptr<ObjectSource> source) {
  fallbackSources.push_back(std::move(source));
}

std::vector<std::unique_ptr<ObjectSource>> Database::openPacks(const fs::path& objectsPath) {
  std::vector<std::unique_ptr<ObjectSource>> packs;
  fs::path packDir = objectsPath / "pack";
  std::error_code error;
  if (!fs::is_directory(packDir, error)) {
    return packs;
  }

  std::vector<std::pair<fs::file_time_type, fs::path>> indexes;
  for (const auto& entry : fs::directory_iterator(packDir, error)) {
    const fs::path& path = entry.path();
    if (path.extension() != ".idx" || path.filename().string().rfind("pack-", 0) != 0) {
      continue;
    }
    fs::path packPath = path;
    packPath.replace_extension(".pack");
    if (!fs::exists(packPath, error)) {
      continue;
    }
    indexes.emplace_back(fs::last_write_time(packPath, error), path);
  }
  std::sort(indexes.begin(), indexes.end(), [](const auto& left, const auto& right) {
    return left.first != right.first ? left.first > right.first : left.second < right.second;
  });

  for (const auto& [time, indexPath] : indexes) {
    try {
      packs.push_back(std::make_unique<PackObjectSource>(indexPath));
    } catch (const std::exception& failure) {
      std::cerr << "warning: ignoring unreadable pack " << indexPath.string() << ": " << failure.what() << std::endl;
    }
  }
  return packs;
}

void Database::loadAlternates(const fs::path& directory, int depth, std::set<fs::path>& visited) {
  std::ifstream alternates(directory / "info" / "alternates");
  if (!alternates) {
    return;
  }
  std::string line;
  while (std::getline(alternates, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
      line.pop_back();
    }
    if (line.empty() || line[0] == '#') {
      continue;
    }
    fs::path alternate = fs::path(line).is_absolute() ? fs::path(line) : directory / line;
    std::error_code error;
    fs::path canonical = fs::weakly_canonical(alternate, error);
    if (error || !fs::is_directory(canonical, error) || !visited.insert(canonical).second) {
      continue;
    }
    alternateSources.push_back(std::make_unique<LooseObjectStore>(canonical));
    for (auto& pack : openPacks(canonical)) {
      alternateSources.push_back(std::move(pack));
    }
    if (depth + 1 < kMaxAlternateDepth) {
      loadAlternates(canonical, depth + 1, visited);
    }
  }
}

void Database::reloadPacks() {
  packSources = openPacks(objectsPath);
  alternateSources.clear();
  std::set<fs::path> visited;
  std::error_code error;
  visited.insert(fs::weakly_canonical(objectsPath, error));
  loadAlternates(objectsPath, 0, visited);
}

std::vector<const ObjectSource*> Database::sourcesInOrder() const {
  std::vector<const ObjectSource*> sources;
  sources.reserve(1 + packSources.size() + alternateSources.size() + fallbackSources.size());
  sources.push_back(&looseObjects);
  for (const auto* group : {&packSources, &alternateSources, &fallbackSources}) {
    for (const auto& source : *group) {
      sources.push_back(source.get());
    }
  }
  return sources;
}

std::string Database::store(GitObject& object) {
  std::string oid = writeObject(object.getType(), object.getContent());
  object.setOid(oid);
  return oid;
}

std::string Database::writeObject(const std::string& type, const std::string& content) {
  std::string framed = ObjectUtils::frameObject(type, content);
  std::string oid = ObjectUtils::sha1Hex(framed);
  if (!exists(oid)) {
    looseObjects.write(oid, framed);
  }
  return oid;
}

bool Database::exists(const std::string& oid) const {
  auto sources = sourcesInOrder();
  return std::any_of(sources.begin(), sources.end(), [&](const ObjectSource* source) { return source->contains(oid); });
}

RawObject Database::read(const std::string& oid) const {
  for (const ObjectSource* source : sourcesInOrder()) {
    if (auto object = source->read(oid)) {
      return *object;
    }
  }
  throw ObjectNotFoundError(oid);
}

RawObject Database::readTyped(const std::string& oid, const std::string& expectedType) const {
  RawObject object = read(oid);
  if (object.type != expectedType) {
    throw std::runtime_error("object " + oid + " is a " + object.type + ", not a " + expectedType);
  }
  return object;
}

std::set<std::string> Database::findOidsWithPrefix(const std::string& hexPrefix) const {
  std::string lowered = hexPrefix;
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

  std::set<std::string> matches;
  for (const ObjectSource* source : sourcesInOrder()) {
    source->collectOidsWithPrefix(lowered, matches);
  }
  return matches;
}
