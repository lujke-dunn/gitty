#ifndef CONFIG_H
#define CONFIG_H

#include <filesystem>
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

  static ConfigKey parse(const std::string& name);
  static ConfigKey parseSection(const std::string& name);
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
    };

    std::vector<Layer> layers;

    static Layer loadLayer(const fs::path& path);
    static void parseLayer(Layer& layer);

    Layer& local();
    const Layer& local() const;
    std::vector<const Entry*> localMatches(const ConfigKey& key) const;
    void insertEntry(const ConfigKey& key, const std::string& value);
    void eraseLines(std::vector<std::pair<size_t, size_t>> ranges);
    void persistLocal();

  public:
    explicit Config(const fs::path& localPath, const std::vector<fs::path>& lowerPriorityPaths = {});

    static Config forRepository(const fs::path& gitDir);
    static std::vector<fs::path> globalConfigPaths();

    const fs::path& getLocalPath() const;

    std::optional<std::string> get(const std::string& name) const;
    std::string getOr(const std::string& name, const std::string& fallback) const;
    std::vector<std::string> getAll(const std::string& name) const;
    std::optional<bool> getBool(const std::string& name) const;
    std::vector<std::string> subsections(const std::string& section) const;

    void set(const std::string& name, const std::string& value);
    void add(const std::string& name, const std::string& value);
    bool unset(const std::string& name);
    size_t unsetAll(const std::string& name);
    bool removeSection(const std::string& sectionName);
    bool renameSection(const std::string& oldName, const std::string& newName);
};

#endif
