#include "core/database.h"
#include "core/object_util.h"
#include <algorithm>
#include <cctype>

ObjectNotFoundError::ObjectNotFoundError(const std::string& oid)
  : std::runtime_error("object " + oid + " not found") {}

Database::Database(const fs::path& objectsPath) : objectsPath(objectsPath), looseObjects(objectsPath) {}

void Database::addFallbackSource(std::unique_ptr<ObjectSource> source) {
  fallbackSources.push_back(std::move(source));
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
  if (looseObjects.contains(oid)) {
    return true;
  }
  return std::any_of(fallbackSources.begin(), fallbackSources.end(),
                     [&](const auto& source) { return source->contains(oid); });
}

RawObject Database::read(const std::string& oid) const {
  if (auto object = looseObjects.read(oid)) {
    return *object;
  }
  for (const auto& source : fallbackSources) {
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
  looseObjects.collectOidsWithPrefix(lowered, matches);
  for (const auto& source : fallbackSources) {
    source->collectOidsWithPrefix(lowered, matches);
  }
  return matches;
}
