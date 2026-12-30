#include "core/config.h"
#include "core/lock_file.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace {
  constexpr const char* kParametersVariable = "GIT_CONFIG_PARAMETERS";

  std::string singleQuote(const std::string& text) {
    std::string quoted = "'";
    for (char c : text) {
      if (c == '\'') {
        quoted += "'\\''";
      } else {
        quoted += c;
      }
    }
    return quoted + "'";
  }

  [[noreturn]] void bogusParameters() {
    throw ConfigError(std::string("bogus format in ") + kParametersVariable);
  }

  std::string readQuoted(const std::string& raw, size_t& pos) {
    if (pos >= raw.size() || raw[pos] != '\'') {
      bogusParameters();
    }
    ++pos;
    std::string text;
    while (true) {
      if (pos >= raw.size()) {
        bogusParameters();
      }
      char c = raw[pos++];
      if (c != '\'') {
        text += c;
        continue;
      }
      bool escaped = pos + 2 < raw.size() && raw[pos] == '\\' && (raw[pos + 1] == '\'' || raw[pos + 1] == '!')
          && raw[pos + 2] == '\'';
      if (!escaped) {
        return text;
      }
      text += raw[pos + 1];
      pos += 3;
    }
  }

  std::vector<std::pair<std::string, std::optional<std::string>>> parseParameters(const std::string& raw) {
    std::vector<std::pair<std::string, std::optional<std::string>>> parameters;
    size_t pos = 0;
    while (true) {
      while (pos < raw.size() && std::isspace(static_cast<unsigned char>(raw[pos]))) {
        ++pos;
      }
      if (pos >= raw.size()) {
        return parameters;
      }
      std::string first = readQuoted(raw, pos);
      if (pos < raw.size() && raw[pos] == '=') {
        ++pos;
        bool emptyValue = pos >= raw.size() || std::isspace(static_cast<unsigned char>(raw[pos]));
        parameters.emplace_back(first, emptyValue ? std::string() : readQuoted(raw, pos));
        continue;
      }
      size_t equals = first.find('=');
      if (equals == std::string::npos) {
        parameters.emplace_back(first, std::nullopt);
      } else {
        parameters.emplace_back(first.substr(0, equals), first.substr(equals + 1));
      }
    }
  }

  std::string lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
  }

  bool isKeyChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '-';
  }

  bool isSectionChar(char c) {
    return isKeyChar(c) || c == '.';
  }

  bool isBlank(char c) {
    return c == ' ' || c == '\t';
  }

  size_t effectiveLength(const std::string& line) {
    return (!line.empty() && line.back() == '\r') ? line.size() - 1 : line.size();
  }

  std::vector<std::string> readLines(const fs::path& path) {
    std::vector<std::string> lines;
    std::ifstream file(path, std::ios::binary);
    std::string line;
    while (std::getline(file, line)) {
      lines.push_back(line);
    }
    return lines;
  }

  std::string escapeValue(const std::string& value) {
    bool needsQuotes = !value.empty()
        && (isBlank(value.front()) || isBlank(value.back()) || value.find_first_of(";#") != std::string::npos);
    std::string escaped = needsQuotes ? "\"" : "";
    for (char c : value) {
      switch (c) {
        case '\\': escaped += "\\\\"; break;
        case '"':  escaped += "\\\""; break;
        case '\n': escaped += "\\n"; break;
        case '\t': escaped += "\\t"; break;
        case '\b': escaped += "\\b"; break;
        default:   escaped += c;
      }
    }
    if (needsQuotes) {
      escaped += '"';
    }
    return escaped;
  }

  std::string formatEntry(const std::string& key, const std::string& value) {
    return "\t" + key + " = " + escapeValue(value);
  }

  std::string formatHeader(const std::string& section, const std::string& subsection) {
    if (subsection.empty()) {
      return "[" + section + "]";
    }
    std::string escaped;
    for (char c : subsection) {
      if (c == '"' || c == '\\') {
        escaped += '\\';
      }
      escaped += c;
    }
    return "[" + section + " \"" + escaped + "\"]";
  }

  class LineParser {
    private:
      const fs::path& path;
      const std::vector<std::string>& lines;

    public:
      LineParser(const fs::path& path, const std::vector<std::string>& lines) : path(path), lines(lines) {}

      [[noreturn]] void fail(size_t line) const {
        throw ConfigError("bad config line " + std::to_string(line + 1) + " in file " + path.string());
      }

      std::pair<std::string, std::string> parseHeader(size_t lineIndex, size_t pos) const {
        const std::string& line = lines[lineIndex];
        size_t end = effectiveLength(line);
        size_t cursor = pos + 1;
        std::string name;
        while (cursor < end && isSectionChar(line[cursor])) {
          name += line[cursor++];
        }
        if (name.empty() || cursor >= end) {
          fail(lineIndex);
        }
        if (line[cursor] == ']') {
          size_t dot = name.find('.');
          if (dot == std::string::npos) {
            return {lowercase(name), ""};
          }
          return {lowercase(name.substr(0, dot)), lowercase(name.substr(dot + 1))};
        }
        if (!isBlank(line[cursor]) || name.find('.') != std::string::npos) {
          fail(lineIndex);
        }
        while (cursor < end && isBlank(line[cursor])) {
          ++cursor;
        }
        if (cursor >= end || line[cursor] != '"') {
          fail(lineIndex);
        }
        ++cursor;
        std::string subsection;
        while (cursor < end && line[cursor] != '"') {
          if (line[cursor] == '\\' && cursor + 1 < end) {
            ++cursor;
          }
          subsection += line[cursor++];
        }
        if (cursor + 1 >= end || line[cursor + 1] != ']') {
          fail(lineIndex);
        }
        return {lowercase(name), subsection};
      }

      size_t parseValue(size_t lineIndex, size_t pos, std::string& value) const {
        bool quoted = false;
        size_t pendingSpaces = 0;
        auto flushSpaces = [&]() {
          value.append(pendingSpaces, ' ');
          pendingSpaces = 0;
        };

        while (true) {
          const std::string& line = lines[lineIndex];
          size_t end = effectiveLength(line);
          if (pos >= end) {
            if (quoted) {
              fail(lineIndex);
            }
            return lineIndex;
          }
          char c = line[pos];
          if (c == '\\') {
            if (pos + 1 >= end) {
              if (lineIndex + 1 >= lines.size()) {
                return lineIndex;
              }
              ++lineIndex;
              pos = 0;
              continue;
            }
            flushSpaces();
            switch (line[pos + 1]) {
              case 'n':  value += '\n'; break;
              case 't':  value += '\t'; break;
              case 'b':  value += '\b'; break;
              case '"':  value += '"'; break;
              case '\\': value += '\\'; break;
              default:   fail(lineIndex);
            }
            pos += 2;
            continue;
          }
          if (!quoted && isBlank(c)) {
            if (!value.empty()) {
              ++pendingSpaces;
            }
            ++pos;
            continue;
          }
          if (!quoted && (c == '#' || c == ';')) {
            return lineIndex;
          }
          flushSpaces();
          if (c == '"') {
            quoted = !quoted;
          } else {
            value += c;
          }
          ++pos;
        }
      }
  };
}

ConfigError::ConfigError(const std::string& message) : std::runtime_error(message) {}

ConfigKey ConfigKey::parse(const std::string& name) {
  size_t firstDot = name.find('.');
  size_t lastDot = name.rfind('.');
  if (firstDot == std::string::npos || firstDot == 0) {
    throw ConfigError("key does not contain a section: " + name);
  }
  std::string key = name.substr(lastDot + 1);
  if (key.empty()) {
    throw ConfigError("key does not contain variable name: " + name);
  }
  bool validKey = std::isalpha(static_cast<unsigned char>(key[0])) && std::all_of(key.begin(), key.end(), isKeyChar);
  std::string section = name.substr(0, firstDot);
  bool validSection = std::all_of(section.begin(), section.end(), isKeyChar);
  if (!validKey || !validSection) {
    throw ConfigError("invalid key: " + name);
  }
  std::string subsection = firstDot == lastDot ? "" : name.substr(firstDot + 1, lastDot - firstDot - 1);
  return ConfigKey{lowercase(section), subsection, lowercase(key), section, key};
}

ConfigKey ConfigKey::parseSection(const std::string& name) {
  size_t dot = name.find('.');
  std::string section = name.substr(0, dot);
  if (section.empty() || !std::all_of(section.begin(), section.end(), isKeyChar)) {
    throw ConfigError("invalid section name: " + name);
  }
  std::string subsection = dot == std::string::npos ? "" : name.substr(dot + 1);
  return ConfigKey{lowercase(section), subsection, "", section, ""};
}

Config::Config(const fs::path& localPath, const std::vector<fs::path>& lowerPriorityPaths) {
  for (const auto& path : lowerPriorityPaths) {
    layers.push_back(loadLayer(path));
  }
  localIndex = layers.size();
  layers.push_back(loadLayer(localPath));
}

Config Config::forRepository(const fs::path& gitDir) {
  Config config(gitDir / "config", globalConfigPaths());
  config.withCommandLineOverrides();
  return config;
}

void Config::addCommandLineOverride(const std::string& assignment) {
  size_t equals = assignment.find('=');
  std::string name = assignment.substr(0, equals);
  ConfigKey::parse(name);

  std::string parameter = singleQuote(name);
  if (equals != std::string::npos) {
    parameter += "=" + singleQuote(assignment.substr(equals + 1));
  }
  const char* existing = std::getenv(kParametersVariable);
  bool hasExisting = existing != nullptr && *existing != '\0';
  std::string combined = hasExisting ? std::string(existing) + " " + parameter : parameter;
  setenv(kParametersVariable, combined.c_str(), 1);
}

Config& Config::withCommandLineOverrides() {
  const char* raw = std::getenv(kParametersVariable);
  if (raw == nullptr || *raw == '\0') {
    return *this;
  }
  Layer layer;
  layer.commandLine = true;
  for (const auto& [name, value] : parseParameters(raw)) {
    ConfigKey key = ConfigKey::parse(name);
    layer.headers.push_back(SectionHeader{key.section, key.subsection, layer.headers.size()});
    layer.entries.push_back(Entry{key.section, key.subsection, key.key, value.value_or(""), value.has_value(),
                                  layer.headers.size() - 1, 0, 0});
  }
  layers.push_back(std::move(layer));
  return *this;
}

std::vector<fs::path> Config::globalConfigPaths() {
  const char* explicitGlobal = std::getenv("GIT_CONFIG_GLOBAL");
  if (explicitGlobal != nullptr) {
    return {fs::path(explicitGlobal)};
  }

  std::vector<fs::path> paths;
  const char* home = std::getenv("HOME");
  const char* xdg = std::getenv("XDG_CONFIG_HOME");
  if (xdg != nullptr && *xdg != '\0') {
    paths.push_back(fs::path(xdg) / "git" / "config");
  } else if (home != nullptr && *home != '\0') {
    paths.push_back(fs::path(home) / ".config" / "git" / "config");
  }
  if (home != nullptr && *home != '\0') {
    paths.push_back(fs::path(home) / ".gitconfig");
  }
  return paths;
}

Config::Layer Config::loadLayer(const fs::path& path) {
  Layer layer;
  layer.path = path;
  layer.lines = readLines(path);
  parseLayer(layer);
  return layer;
}

void Config::parseLayer(Layer& layer) {
  layer.headers.clear();
  layer.entries.clear();
  LineParser parser(layer.path, layer.lines);

  for (size_t i = 0; i < layer.lines.size(); ++i) {
    const std::string& line = layer.lines[i];
    size_t pos = line.find_first_not_of(" \t\r");
    if (pos == std::string::npos || line[pos] == '#' || line[pos] == ';') {
      continue;
    }
    if (line[pos] == '[') {
      auto [section, subsection] = parser.parseHeader(i, pos);
      layer.headers.push_back(SectionHeader{section, subsection, i});
      continue;
    }
    if (layer.headers.empty() || !std::isalpha(static_cast<unsigned char>(line[pos]))) {
      parser.fail(i);
    }

    const SectionHeader& header = layer.headers.back();
    Entry entry{header.section, header.subsection, "", "", false, layer.headers.size() - 1, i, i};
    size_t end = effectiveLength(line);
    while (pos < end && isKeyChar(line[pos])) {
      entry.key += static_cast<char>(std::tolower(static_cast<unsigned char>(line[pos++])));
    }
    while (pos < end && isBlank(line[pos])) {
      ++pos;
    }
    if (pos < end && line[pos] == '=') {
      entry.hasValue = true;
      entry.lastLine = parser.parseValue(i, pos + 1, entry.value);
    } else if (pos < end && line[pos] != '#' && line[pos] != ';') {
      parser.fail(i);
    }
    layer.entries.push_back(entry);
    i = entry.lastLine;
  }
}

Config::Layer& Config::local() {
  return layers[localIndex];
}

const Config::Layer& Config::local() const {
  return layers[localIndex];
}

const fs::path& Config::getLocalPath() const {
  return local().path;
}

std::vector<std::string> Config::getAll(const std::string& name) const {
  ConfigKey key = ConfigKey::parse(name);
  std::vector<std::string> values;
  for (const auto& layer : layers) {
    for (const auto& entry : layer.entries) {
      if (entry.section == key.section && entry.subsection == key.subsection && entry.key == key.key) {
        values.push_back(entry.value);
      }
    }
  }
  return values;
}

std::optional<std::string> Config::get(const std::string& name) const {
  std::vector<std::string> values = getAll(name);
  if (values.empty()) {
    return std::nullopt;
  }
  return values.back();
}

std::string Config::getOr(const std::string& name, const std::string& fallback) const {
  return get(name).value_or(fallback);
}

std::optional<bool> Config::getBool(const std::string& name) const {
  ConfigKey key = ConfigKey::parse(name);
  const Entry* last = nullptr;
  for (const auto& layer : layers) {
    for (const auto& entry : layer.entries) {
      if (entry.section == key.section && entry.subsection == key.subsection && entry.key == key.key) {
        last = &entry;
      }
    }
  }
  if (last == nullptr) {
    return std::nullopt;
  }
  if (!last->hasValue) {
    return true;
  }
  std::string value = lowercase(last->value);
  if (value == "true" || value == "yes" || value == "on" || value == "1") {
    return true;
  }
  if (value == "false" || value == "no" || value == "off" || value == "0" || value.empty()) {
    return false;
  }
  throw ConfigError("bad boolean config value '" + last->value + "' for '" + name + "'");
}

std::vector<std::string> Config::subsections(const std::string& section) const {
  std::string wanted = lowercase(section);
  std::vector<std::string> names;
  for (const auto& layer : layers) {
    for (const auto& header : layer.headers) {
      bool isNew = std::find(names.begin(), names.end(), header.subsection) == names.end();
      if (header.section == wanted && !header.subsection.empty() && isNew) {
        names.push_back(header.subsection);
      }
    }
  }
  return names;
}

std::vector<const Config::Entry*> Config::localMatches(const ConfigKey& key) const {
  std::vector<const Entry*> matches;
  for (const auto& entry : local().entries) {
    if (entry.section == key.section && entry.subsection == key.subsection && entry.key == key.key) {
      matches.push_back(&entry);
    }
  }
  return matches;
}

void Config::insertEntry(const ConfigKey& key, const std::string& value) {
  Layer& layer = local();
  std::string line = formatEntry(key.displayKey, value);

  std::optional<size_t> headerIndex;
  for (size_t i = 0; i < layer.headers.size(); ++i) {
    if (layer.headers[i].section == key.section && layer.headers[i].subsection == key.subsection) {
      headerIndex = i;
    }
  }

  if (!headerIndex) {
    layer.lines.push_back(formatHeader(key.displaySection, key.subsection));
    layer.lines.push_back(line);
    return;
  }

  size_t insertAfter = layer.headers[*headerIndex].line;
  for (const auto& entry : layer.entries) {
    if (entry.header == *headerIndex) {
      insertAfter = std::max(insertAfter, entry.lastLine);
    }
  }
  layer.lines.insert(layer.lines.begin() + static_cast<long>(insertAfter + 1), line);
}

void Config::eraseLines(std::vector<std::pair<size_t, size_t>> ranges) {
  std::sort(ranges.begin(), ranges.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  auto& lines = local().lines;
  for (const auto& [first, last] : ranges) {
    lines.erase(lines.begin() + static_cast<long>(first), lines.begin() + static_cast<long>(last + 1));
  }
}

void Config::persistLocal() {
  Layer& layer = local();
  std::string content;
  for (const auto& line : layer.lines) {
    content += line;
    content += '\n';
  }
  writeFileAtomically(layer.path, content);
  parseLayer(layer);
}

void Config::set(const std::string& name, const std::string& value) {
  ConfigKey key = ConfigKey::parse(name);
  auto matches = localMatches(key);
  if (matches.size() > 1) {
    throw ConfigError("cannot overwrite multiple values with a single value\n"
                      "       Use a regexp, --add or --replace-all to change " + name + ".");
  }
  if (matches.empty()) {
    insertEntry(key, value);
  } else {
    const Entry& existing = *matches.front();
    auto& lines = local().lines;
    lines.erase(lines.begin() + static_cast<long>(existing.firstLine) + 1,
                lines.begin() + static_cast<long>(existing.lastLine) + 1);
    lines[existing.firstLine] = formatEntry(key.displayKey, value);
  }
  persistLocal();
}

void Config::add(const std::string& name, const std::string& value) {
  insertEntry(ConfigKey::parse(name), value);
  persistLocal();
}

bool Config::unset(const std::string& name) {
  ConfigKey key = ConfigKey::parse(name);
  auto matches = localMatches(key);
  if (matches.size() > 1) {
    throw ConfigError(name + " has multiple values");
  }
  if (matches.empty()) {
    return false;
  }
  return unsetMatching(name, [](const std::string&) { return true; }) > 0;
}

size_t Config::unsetAll(const std::string& name) {
  return unsetMatching(name, [](const std::string&) { return true; });
}

size_t Config::unsetMatching(const std::string& name, const std::function<bool(const std::string&)>& matches) {
  ConfigKey key = ConfigKey::parse(name);
  std::vector<std::pair<size_t, size_t>> ranges;
  for (const Entry* entry : localMatches(key)) {
    if (matches(entry->value)) {
      ranges.emplace_back(entry->firstLine, entry->lastLine);
    }
  }
  if (ranges.empty()) {
    return 0;
  }
  eraseLines(ranges);
  parseLayer(local());
  pruneEmptySection(key);
  persistLocal();
  return ranges.size();
}

size_t Config::replaceMatching(const std::string& name, const std::string& value,
                               const std::function<bool(const std::string&)>& matches) {
  ConfigKey key = ConfigKey::parse(name);
  std::vector<const Entry*> targets;
  for (const Entry* entry : localMatches(key)) {
    if (matches(entry->value)) {
      targets.push_back(entry);
    }
  }
  if (targets.empty()) {
    return 0;
  }
  auto& lines = local().lines;
  for (auto it = targets.rbegin(); it != targets.rend(); ++it) {
    const Entry& entry = **it;
    lines.erase(lines.begin() + static_cast<long>(entry.firstLine) + 1,
                lines.begin() + static_cast<long>(entry.lastLine) + 1);
    lines[entry.firstLine] = formatEntry(key.displayKey, value);
  }
  size_t replaced = targets.size();
  persistLocal();
  return replaced;
}

void Config::pruneEmptySection(const ConfigKey& key) {
  Layer& layer = local();
  std::vector<std::pair<size_t, size_t>> ranges;
  for (size_t i = 0; i < layer.headers.size(); ++i) {
    const SectionHeader& header = layer.headers[i];
    if (header.section != key.section || header.subsection != key.subsection) {
      continue;
    }
    size_t blockEnd = i + 1 < layer.headers.size() ? layer.headers[i + 1].line - 1 : layer.lines.size() - 1;
    bool onlyBlank = true;
    for (size_t line = header.line + 1; line <= blockEnd && line < layer.lines.size(); ++line) {
      if (layer.lines[line].find_first_not_of(" \t\r") != std::string::npos) {
        onlyBlank = false;
        break;
      }
    }
    std::string headerLine = layer.lines[header.line];
    size_t close = headerLine.find(']');
    bool headerHasTrailingContent = close == std::string::npos
        || headerLine.find_first_not_of(" \t\r", close + 1) != std::string::npos;
    if (onlyBlank && !headerHasTrailingContent) {
      ranges.emplace_back(header.line, blockEnd);
    }
  }
  if (!ranges.empty()) {
    eraseLines(ranges);
  }
}

std::vector<ConfigEntryInfo> Config::list() const {
  std::vector<ConfigEntryInfo> result;
  for (const auto& layer : layers) {
    for (const auto& entry : layer.entries) {
      std::string name = entry.section;
      if (!entry.subsection.empty()) {
        name += "." + entry.subsection;
      }
      name += "." + entry.key;
      result.push_back(ConfigEntryInfo{name, entry.value, entry.hasValue, layer.path, layer.commandLine});
    }
  }
  return result;
}

bool Config::removeSection(const std::string& sectionName) {
  ConfigKey target = ConfigKey::parseSection(sectionName);
  Layer& layer = local();
  std::vector<std::pair<size_t, size_t>> ranges;
  for (size_t i = 0; i < layer.headers.size(); ++i) {
    const SectionHeader& header = layer.headers[i];
    if (header.section != target.section || header.subsection != target.subsection) {
      continue;
    }
    size_t blockEnd = i + 1 < layer.headers.size() ? layer.headers[i + 1].line - 1 : layer.lines.size() - 1;
    ranges.emplace_back(header.line, blockEnd);
  }
  if (ranges.empty()) {
    return false;
  }
  eraseLines(ranges);
  persistLocal();
  return true;
}

bool Config::renameSection(const std::string& oldName, const std::string& newName) {
  ConfigKey from = ConfigKey::parseSection(oldName);
  ConfigKey to = ConfigKey::parseSection(newName);
  Layer& layer = local();
  bool renamed = false;
  for (const auto& header : layer.headers) {
    if (header.section == from.section && header.subsection == from.subsection) {
      layer.lines[header.line] = formatHeader(to.displaySection, to.subsection);
      renamed = true;
    }
  }
  if (renamed) {
    persistLocal();
  }
  return renamed;
}
