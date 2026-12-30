#ifndef CONFIG_H
#define CONFIG_H

#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class ConfigError : public std::runtime_error {
  public:
    explicit ConfigError(const std::string& message);
};

struct ConfigKey {
  std::string section;
  std::string subsection;
  std::string key;
  std::string displaySection;
  std::string displayKey;

  static ConfigKey parse(const std::string& name);
  static ConfigKey parseSection(const std::string& name);
};

struct ConfigEntryInfo {
  std::string name;
  std::string value;
  bool hasValue;
  fs::path origin;
  bool fromCommandLine;
};

class Config {
  private:
    struct SectionHeader {
      std::string section;
      std::string subsection;
      size_t line;
    };

    struct Entry {
      std::string section;
      std::string subsection;
      std::string key;
      std::string value;
      bool hasValue;
      size_t header;
      size_t firstLine;
      size_t lastLine;
    };

    struct Layer {
      fs::path path;
      std::vector<std::string> lines;
      std::vector<SectionHeader> headers;
      std::vector<Entry> entries;
      bool commandLine = false;
    };

    std::vector<Layer> layers;
    size_t localIndex = 0;

    static Layer loadLayer(const fs::path& path);
    static void parseLayer(Layer& layer);

    Layer& local();
    const Layer& local() const;
    std::vector<const Entry*> localMatches(const ConfigKey& key) const;
    void insertEntry(const ConfigKey& key, const std::string& value);
    void eraseLines(std::vector<std::pair<size_t, size_t>> ranges);
    void persistLocal();
    void pruneEmptySection(const ConfigKey& key);

  public:
    explicit Config(const fs::path& localPath, const std::vector<fs::path>& lowerPriorityPaths = {});

    static Config forRepository(const fs::path& gitDir);
    static std::vector<fs::path> globalConfigPaths();
    static void addCommandLineOverride(const std::string& assignment);

    Config& withCommandLineOverrides();

    const fs::path& getLocalPath() const;

    std::optional<std::string> get(const std::string& name) const;
    std::string getOr(const std::string& name, const std::string& fallback) const;
    std::vector<std::string> getAll(const std::string& name) const;
    std::optional<bool> getBool(const std::string& name) const;
    std::vector<std::string> subsections(const std::string& section) const;
    std::vector<ConfigEntryInfo> list() const;

    void set(const std::string& name, const std::string& value);
    void add(const std::string& name, const std::string& value);
    bool unset(const std::string& name);
    size_t unsetAll(const std::string& name);
    size_t unsetMatching(const std::string& name, const std::function<bool(const std::string&)>& matches);
    size_t replaceMatching(const std::string& name, const std::string& value,
                           const std::function<bool(const std::string&)>& matches);
    bool removeSection(const std::string& sectionName);
    bool renameSection(const std::string& oldName, const std::string& newName);
};

#endif
