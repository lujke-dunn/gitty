#ifndef OBJECT_SOURCE_H
#define OBJECT_SOURCE_H

#include <optional>
#include <set>
#include <string>

struct RawObject {
  std::string type;
  std::string content;
};

class ObjectSource {
  public:
    virtual ~ObjectSource() = default;

    virtual bool contains(const std::string& oid) const = 0;
    virtual std::optional<RawObject> read(const std::string& oid) const = 0;
    virtual void collectOidsWithPrefix(const std::string& hexPrefix, std::set<std::string>& out) const = 0;
};

#endif
