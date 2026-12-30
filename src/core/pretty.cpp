#include "core/pretty.h"
#include "core/output.h"
#include "core/refs.h"
#include <algorithm>
#include <cctype>
#include <sstream>

namespace {
  bool startsWith(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
  }

  bool isBlank(const std::string& line) {
    return std::all_of(line.begin(), line.end(), [](char c) { return std::isspace(static_cast<unsigned char>(c)); });
  }

  std::string rtrim(std::string text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    return text;
  }

  std::vector<std::string> splitLines(const std::string& text, std::vector<size_t>* offsets = nullptr) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size()) {
      size_t end = text.find('\n', start);
      if (offsets) offsets->push_back(start);
      if (end == std::string::npos) {
        lines.push_back(text.substr(start));
        break;
      }
      lines.push_back(text.substr(start, end - start));
      start = end + 1;
    }
    return lines;
  }

  size_t skipBlankLines(const std::string& text, size_t position) {
    while (position < text.size()) {
      size_t end = text.find('\n', position);
      std::string line = text.substr(position, end == std::string::npos ? std::string::npos : end - position);
      if (!isBlank(line)) break;
      if (end == std::string::npos) return text.size();
      position = end + 1;
    }
    return position;
  }

  size_t displayWidth(const std::string& text) {
    size_t width = 0;
    for (char c : text) {
      if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++width;
    }
    return width;
  }

  std::string expandTabs(const std::string& line) {
    constexpr size_t kTabWidth = 8;
    std::string result;
    size_t start = 0;
    while (true) {
      size_t tab = line.find('\t', start);
      if (tab == std::string::npos) {
        result += line.substr(start);
        return result;
      }
      std::string chunk = line.substr(start, tab - start);
      result += chunk;
      result.append(kTabWidth - (displayWidth(chunk) % kTabWidth), ' ');
      start = tab + 1;
    }
  }

  std::string shortRefName(const std::string& name) {
    for (const std::string prefix : {"refs/heads/", "refs/remotes/", "refs/tags/"}) {
      if (startsWith(name, prefix)) return name.substr(prefix.size());
    }
    return name;
  }

  const char* decorationColor(DecorationKind kind) {
    switch (kind) {
      case DecorationKind::Head: return ansi::kBoldCyan;
      case DecorationKind::Branch: return ansi::kBoldGreen;
      case DecorationKind::RemoteBranch: return ansi::kBoldRed;
      case DecorationKind::Tag: return ansi::kBoldYellow;
      case DecorationKind::Stash: return ansi::kBoldMagenta;
      case DecorationKind::Other: return ansi::kBoldMagenta;
    }
    return "";
  }

  std::string colored(const std::string& text, const char* color, bool enabled) {
    if (!enabled) return text;
    return std::string(color) + text + ansi::kReset;
  }

  std::string identityName(const Signature& signature) {
    return signature.name;
  }

  std::string sanitizeSubject(const std::string& subject) {
    std::string result;
    bool pendingDash = false;
    for (char c : subject) {
      bool keep = std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_';
      if (keep) {
        if (pendingDash && !result.empty()) result += '-';
        pendingDash = false;
        result += c;
      } else {
        pendingDash = true;
      }
    }
    while (!result.empty() && result.back() == '.') result.pop_back();
    while (startsWith(result, ".")) result.erase(0, 1);
    return result;
  }

  int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }
}

Decorations Decorations::load(const fs::path& gitDir, const Database& database, bool fullNames) {
  Decorations result;
  Refs refs(gitDir);

  std::vector<RefEntry> entries = refs.list("refs/");
  std::vector<Decoration> ordered;
  std::vector<std::string> targets;

  auto peel = [&](std::string oid) -> std::vector<std::string> {
    std::vector<std::string> chain;
    try {
      RawObject object = database.read(oid);
      chain.push_back(oid);
      while (object.type == "tag") {
        oid = parseTag(object.content).object;
        chain.push_back(oid);
        object = database.read(oid);
      }
    } catch (const std::exception&) {
    }
    return chain;
  };

  for (const auto& entry : entries) {
    if (startsWith(entry.name, "refs/notes/")) continue;
    Decoration decoration;
    if (startsWith(entry.name, "refs/heads/")) decoration.kind = DecorationKind::Branch;
    else if (startsWith(entry.name, "refs/remotes/")) decoration.kind = DecorationKind::RemoteBranch;
    else if (startsWith(entry.name, "refs/tags/")) decoration.kind = DecorationKind::Tag;
    else if (entry.name == "refs/stash") decoration.kind = DecorationKind::Stash;
    else decoration.kind = DecorationKind::Other;
    decoration.refName = entry.name;
    decoration.displayName = fullNames ? entry.name : shortRefName(entry.name);
    for (const auto& oid : peel(entry.oid)) result.byCommit[oid].insert(result.byCommit[oid].begin(), decoration);
  }

  if (auto head = refs.resolve("HEAD")) {
    Decoration decoration{DecorationKind::Head, "HEAD", "HEAD"};
    for (const auto& oid : peel(*head)) result.byCommit[oid].insert(result.byCommit[oid].begin(), decoration);
    auto symbolic = refs.readSymbolicRef("HEAD");
    if (symbolic && startsWith(*symbolic, "refs/heads/")) result.headTarget = *symbolic;
  }
  return result;
}

std::string Decorations::format(const std::string& oid, bool color, const std::string& prefix,
                                const std::string& separator, const std::string& suffix) const {
  auto it = byCommit.find(oid);
  if (it == byCommit.end() || it->second.empty()) return "";
  const auto& list = it->second;

  const Decoration* current = nullptr;
  bool hasHead = std::any_of(list.begin(), list.end(), [](const Decoration& d) { return d.kind == DecorationKind::Head; });
  if (hasHead && !headTarget.empty()) {
    for (const auto& decoration : list) {
      if (decoration.kind == DecorationKind::Branch && decoration.refName == headTarget) current = &decoration;
    }
  }

  std::string result;
  bool first = true;
  for (const auto& decoration : list) {
    if (&decoration == current) continue;
    result += colored(first ? prefix : separator, ansi::kYellow, color);
    first = false;
    const char* paint = decorationColor(decoration.kind);
    if (decoration.kind == DecorationKind::Tag) result += colored("tag: ", paint, color);
    result += colored(decoration.displayName, paint, color);
    if (decoration.kind == DecorationKind::Head && current) {
      result += colored(" -> ", ansi::kYellow, color);
      result += colored(current->displayName, decorationColor(current->kind), color);
    }
  }
  result += colored(suffix, ansi::kYellow, color);
  return result;
}

OidAbbreviator::OidAbbreviator(const Database& database, size_t minimumLength)
    : database(database), minimumLength(minimumLength) {}

std::string OidAbbreviator::abbreviate(const std::string& oid) {
  auto it = cache.find(oid);
  if (it != cache.end()) return it->second;
  size_t length = std::min(minimumLength, oid.size());
  while (length < oid.size() && database.findOidsWithPrefix(oid.substr(0, length)).size() > 1) ++length;
  std::string result = oid.substr(0, length);
  cache.emplace(oid, result);
  return result;
}

std::optional<PrettyOptions> PrettyOptions::parse(const std::string& specification) {
  PrettyOptions options;
  if (specification.empty()) {
    options.style = PrettyStyle::User;
    options.useTerminator = true;
  } else if (specification == "medium") {
    options.style = PrettyStyle::Medium;
  } else if (specification == "oneline") {
    options.style = PrettyStyle::Oneline;
    options.useTerminator = true;
  } else if (specification == "short") {
    options.style = PrettyStyle::Short;
  } else if (specification == "full") {
    options.style = PrettyStyle::Full;
  } else if (specification == "fuller") {
    options.style = PrettyStyle::Fuller;
  } else if (specification == "raw") {
    options.style = PrettyStyle::Raw;
  } else if (startsWith(specification, "format:")) {
    options.style = PrettyStyle::User;
    options.userFormat = specification.substr(7);
  } else if (startsWith(specification, "tformat:")) {
    options.style = PrettyStyle::User;
    options.userFormat = specification.substr(8);
    options.useTerminator = true;
  } else if (specification.find('%') != std::string::npos) {
    options.style = PrettyStyle::User;
    options.userFormat = specification;
    options.useTerminator = true;
  } else {
    return std::nullopt;
  }
  return options;
}

CommitMessageParts splitMessage(const std::string& message) {
  CommitMessageParts parts;
  size_t position = skipBlankLines(message, 0);
  bool first = true;
  while (position < message.size()) {
    size_t end = message.find('\n', position);
    std::string line = message.substr(position, end == std::string::npos ? std::string::npos : end - position);
    if (isBlank(line)) break;
    if (!first) parts.subject += " ";
    parts.subject += rtrim(line);
    first = false;
    position = end == std::string::npos ? message.size() : end + 1;
  }
  position = skipBlankLines(message, position);
  parts.body = message.substr(std::min(position, message.size()));
  return parts;
}

CommitFormatter::CommitFormatter(const Database& database, const Decorations* decorations, PrettyOptions options)
    : database(database), decorations(decorations), pretty(std::move(options)), abbreviator(database) {}

std::string CommitFormatter::decorationsFor(const std::string& oid, const std::string& prefix,
                                            const std::string& separator, const std::string& suffix,
                                            bool color) const {
  if (!decorations) return "";
  return decorations->format(oid, color, prefix, separator, suffix);
}

std::string CommitFormatter::commitLine(const std::string& oid) {
  std::string line;
  std::string id = pretty.abbrevCommit ? abbreviator.abbreviate(oid) : oid;
  std::string text = (pretty.style == PrettyStyle::Oneline ? "" : "commit ") + id;
  line += colored(text, ansi::kYellow, pretty.color);
  if (pretty.decorate) line += decorationsFor(oid, " (", ", ", ")", pretty.color);
  return line;
}

std::string CommitFormatter::indentedBody(const std::string& message, bool titleOnly) const {
  std::string result;
  size_t position = skipBlankLines(message, 0);
  std::string rest = message.substr(std::min(position, message.size()));
  for (const auto& rawLine : splitLines(rest)) {
    std::string line = rtrim(rawLine);
    if (line.empty() && titleOnly) break;
    result += "    ";
    bool expand = pretty.expandTabs && (pretty.style == PrettyStyle::Medium || pretty.style == PrettyStyle::Full ||
                                        pretty.style == PrettyStyle::Fuller);
    result += expand ? expandTabs(line) : line;
    result += "\n";
  }
  return result;
}

std::string CommitFormatter::headerLines(const CommitData& data, const std::vector<std::string>& parents) {
  std::string result;
  Signature author = parseSignature(data.author);
  Signature committer = parseSignature(data.committer);

  if (pretty.style == PrettyStyle::Raw) {
    result += "tree " + data.tree + "\n";
    for (const auto& parent : parents) result += "parent " + parent + "\n";
    result += "author " + data.author + "\n";
    result += "committer " + data.committer + "\n";
    return result;
  }

  if (parents.size() > 1) {
    result += "Merge:";
    for (const auto& parent : parents) result += " " + abbreviator.abbreviate(parent);
    result += "\n";
  }

  std::string authorIdentity = author.name + " <" + author.email + ">";
  std::string committerIdentity = committer.name + " <" + committer.email + ">";
  switch (pretty.style) {
    case PrettyStyle::Short:
      result += "Author: " + authorIdentity + "\n";
      break;
    case PrettyStyle::Medium:
      result += "Author: " + authorIdentity + "\n";
      result += "Date:   " + formatDate(author.timestamp, author.timezone, pretty.dateMode) + "\n";
      break;
    case PrettyStyle::Full:
      result += "Author: " + authorIdentity + "\n";
      result += "Commit: " + committerIdentity + "\n";
      break;
    case PrettyStyle::Fuller:
      result += "Author:     " + authorIdentity + "\n";
      result += "AuthorDate: " + formatDate(author.timestamp, author.timezone, pretty.dateMode) + "\n";
      result += "Commit:     " + committerIdentity + "\n";
      result += "CommitDate: " + formatDate(committer.timestamp, committer.timezone, pretty.dateMode) + "\n";
      break;
    default:
      break;
  }
  return result;
}

std::string CommitFormatter::message(const std::string& oid, const CommitData& data,
                                     const std::vector<std::string>& parents) {
  switch (pretty.style) {
    case PrettyStyle::User:
      return expand(pretty.userFormat, oid, data, parents);
    case PrettyStyle::Oneline:
      return splitMessage(data.message).subject;
    default:
      break;
  }

  std::string result = headerLines(data, parents);
  result += "\n";
  result += indentedBody(data.message, pretty.style == PrettyStyle::Short);
  result = rtrim(result);
  result += "\n";
  return result;
}

std::string CommitFormatter::expand(const std::string& format, const std::string& oid, const CommitData& data,
                                    const std::vector<std::string>& parents) {
  std::string out;
  bool autoColor = false;
  bool color = pretty.color;
  std::optional<Signature> author;
  std::optional<Signature> committer;
  std::optional<CommitMessageParts> parts;

  auto getAuthor = [&]() -> const Signature& {
    if (!author) author = parseSignature(data.author);
    return *author;
  };
  auto getCommitter = [&]() -> const Signature& {
    if (!committer) committer = parseSignature(data.committer);
    return *committer;
  };
  auto getParts = [&]() -> const CommitMessageParts& {
    if (!parts) parts = splitMessage(data.message);
    return *parts;
  };
  auto autoPaint = [&](const std::string& text, const char* paint) {
    if (autoColor && color) return std::string(paint) + text + ansi::kReset;
    return text;
  };

  auto personField = [&](const Signature& person, char field, std::string& target) -> bool {
    switch (field) {
      case 'n':
      case 'N':
        target += identityName(person);
        return true;
      case 'e':
      case 'E':
        target += person.email;
        return true;
      case 'l':
      case 'L':
        target += person.email.substr(0, person.email.find('@'));
        return true;
      case 'd':
        target += formatDate(person.timestamp, person.timezone, pretty.dateMode);
        return true;
      case 'D': {
        DateMode mode;
        mode.style = DateStyle::Rfc2822;
        target += formatDate(person.timestamp, person.timezone, mode);
        return true;
      }
      case 'r': {
        DateMode mode;
        mode.style = DateStyle::Relative;
        target += formatDate(person.timestamp, person.timezone, mode);
        return true;
      }
      case 't':
        target += std::to_string(person.timestamp);
        return true;
      case 'i': {
        DateMode mode;
        mode.style = DateStyle::Iso;
        target += formatDate(person.timestamp, person.timezone, mode);
        return true;
      }
      case 'I': {
        DateMode mode;
        mode.style = DateStyle::IsoStrict;
        target += formatDate(person.timestamp, person.timezone, mode);
        return true;
      }
      case 's': {
        DateMode mode;
        mode.style = DateStyle::Short;
        target += formatDate(person.timestamp, person.timezone, mode);
        return true;
      }
      default:
        return false;
    }
  };

  size_t i = 0;
  while (i < format.size()) {
    char c = format[i];
    if (c != '%' || i + 1 >= format.size()) {
      out += c;
      ++i;
      continue;
    }
    char p = format[i + 1];
    size_t consumed = 2;
    switch (p) {
      case '%':
        out += '%';
        break;
      case 'n':
        out += '\n';
        break;
      case 'H':
        out += autoPaint(oid, ansi::kYellow);
        break;
      case 'h':
        out += autoPaint(abbreviator.abbreviate(oid), ansi::kYellow);
        break;
      case 'T':
        out += data.tree;
        break;
      case 't':
        out += abbreviator.abbreviate(data.tree);
        break;
      case 'P':
      case 'p': {
        for (size_t k = 0; k < parents.size(); ++k) {
          if (k > 0) out += ' ';
          out += p == 'P' ? parents[k] : abbreviator.abbreviate(parents[k]);
        }
        break;
      }
      case 'd':
        out += decorationsFor(oid, " (", ", ", ")", autoColor && color);
        break;
      case 'D':
        out += decorationsFor(oid, "", ", ", "", autoColor && color);
        break;
      case 's':
        out += getParts().subject;
        break;
      case 'f':
        out += sanitizeSubject(getParts().subject);
        break;
      case 'b':
        out += getParts().body;
        break;
      case 'B': {
        size_t start = skipBlankLines(data.message, 0);
        out += data.message.substr(std::min(start, data.message.size()));
        break;
      }
      case 'e':
        break;
      case 'a':
      case 'c': {
        if (i + 2 < format.size()) {
          const Signature& person = p == 'a' ? getAuthor() : getCommitter();
          if (personField(person, format[i + 2], out)) {
            consumed = 3;
            break;
          }
        }
        out += format.substr(i, 2);
        break;
      }
      case 'x': {
        if (i + 3 < format.size() && hexValue(format[i + 2]) >= 0 && hexValue(format[i + 3]) >= 0) {
          out += static_cast<char>(hexValue(format[i + 2]) * 16 + hexValue(format[i + 3]));
          consumed = 4;
        } else {
          out += format.substr(i, 2);
        }
        break;
      }
      case 'C': {
        std::string rest = format.substr(i + 2);
        if (startsWith(rest, "(")) {
          size_t close = format.find(')', i + 2);
          if (close == std::string::npos) {
            out += format.substr(i, 2);
            break;
          }
          std::string spec = format.substr(i + 3, close - i - 3);
          consumed = close - i + 1;
          bool always = false;
          if (startsWith(spec, "always,")) {
            always = true;
            spec = spec.substr(7);
          } else if (startsWith(spec, "auto,")) {
            spec = spec.substr(5);
          }
          if (spec == "auto") {
            autoColor = true;
            if (color && !out.empty()) out += ansi::kReset;
            break;
          }
          auto code = ansi::parseColor(spec);
          if (!code) {
            out += format.substr(i, consumed);
            break;
          }
          if (color || always) out += *code;
        } else if (startsWith(rest, "red")) {
          consumed = 5;
          if (color) out += ansi::kRed;
        } else if (startsWith(rest, "green")) {
          consumed = 7;
          if (color) out += ansi::kGreen;
        } else if (startsWith(rest, "blue")) {
          consumed = 6;
          if (color) out += ansi::kBlue;
        } else if (startsWith(rest, "reset")) {
          consumed = 7;
          if (color) out += ansi::kReset;
        } else {
          out += format.substr(i, 2);
        }
        break;
      }
      default:
        out += format.substr(i, 2);
        break;
    }
    i += consumed;
  }
  return out;
}
