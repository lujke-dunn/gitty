#ifndef PRETTY_H
#define PRETTY_H

#include "core/database.h"
#include "core/date.h"
#include "core/object_parser.h"
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

enum class DecorationKind { Head, Branch, RemoteBranch, Tag, Stash, Other };

struct Decoration {
  DecorationKind kind;
  std::string refName;
  std::string displayName;
};

class Decorations {
  public:
    static Decorations load(const fs::path& gitDir, const Database& database, bool fullNames);

    std::string format(const std::string& oid, bool color, const std::string& prefix, const std::string& separator,
                       const std::string& suffix) const;
    bool has(const std::string& oid) const { return byCommit.count(oid) > 0; }

  private:
    std::unordered_map<std::string, std::vector<Decoration>> byCommit;
    std::string headTarget;
};

class OidAbbreviator {
  public:
    explicit OidAbbreviator(const Database& database, size_t minimumLength = 7);
    std::string abbreviate(const std::string& oid);

  private:
    const Database& database;
    size_t minimumLength;
    std::unordered_map<std::string, std::string> cache;
};

enum class PrettyStyle { Oneline, Short, Medium, Full, Fuller, Raw, User };

struct PrettyOptions {
  PrettyStyle style = PrettyStyle::Medium;
  std::string userFormat;
  bool useTerminator = false;
  bool abbrevCommit = false;
  DateMode dateMode;
  bool color = false;
  bool decorate = false;
  bool expandTabs = true;

  static std::optional<PrettyOptions> parse(const std::string& specification);
};

struct CommitMessageParts {
  std::string subject;
  std::string body;
};

CommitMessageParts splitMessage(const std::string& message);

class CommitFormatter {
  public:
    CommitFormatter(const Database& database, const Decorations* decorations, PrettyOptions options);

    const PrettyOptions& options() const { return pretty; }
    std::string commitLine(const std::string& oid);
    std::string message(const std::string& oid, const CommitData& data, const std::vector<std::string>& parents);
    std::string expand(const std::string& format, const std::string& oid, const CommitData& data,
                       const std::vector<std::string>& parents);
    std::string decorationsFor(const std::string& oid, const std::string& prefix, const std::string& separator,
                               const std::string& suffix, bool color) const;

  private:
    const Database& database;
    const Decorations* decorations;
    PrettyOptions pretty;
    OidAbbreviator abbreviator;

    std::string headerLines(const CommitData& data, const std::vector<std::string>& parents);
    std::string indentedBody(const std::string& message, bool titleOnly) const;
};

#endif
