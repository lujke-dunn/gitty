#ifndef INDEX_H
#define INDEX_H

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <vector>

namespace fs = std::filesystem;

class LockFile;

class IndexCorruptError : public std::runtime_error {
  private:
    std::string reason;

  public:
    explicit IndexCorruptError(const std::string& reason);
    const std::string& getReason() const { return reason; }
};

struct IndexTimestamp {
  uint32_t sec = 0;
  uint32_t nsec = 0;

  bool operator==(const IndexTimestamp& other) const = default;
  bool operator<(const IndexTimestamp& other) const {
    return sec != other.sec ? sec < other.sec : nsec < other.nsec;
  }
};

struct IndexEntry {
  static constexpr uint16_t kAssumeValidFlag = 0x8000;
  static constexpr uint16_t kExtendedFlag = 0x4000;
  static constexpr uint16_t kStageMask = 0x3000;
  static constexpr uint16_t kStageShift = 12;
  static constexpr uint16_t kSkipWorktreeFlag = 0x4000;
  static constexpr uint16_t kIntentToAddFlag = 0x2000;

  std::string path;
  std::string oid;
  mode_t mode = 0;

  uint32_t ctime_sec = 0;
  uint32_t ctime_nsec = 0;
  uint32_t mtime_sec = 0;
  uint32_t mtime_nsec = 0;
  uint32_t dev = 0;
  uint32_t ino = 0;
  uint32_t uid = 0;
  uint32_t gid = 0;
  uint32_t size = 0;

  uint16_t flags = 0;
  uint16_t extendedFlags = 0;

  IndexEntry() = default;
  IndexEntry(const std::string& p, const std::string& o, mode_t m) : path(p), oid(o), mode(m) {}

  static IndexEntry fromStat(const std::string& path, const std::string& oid, const struct stat& st);
  static mode_t modeFromStat(const struct stat& st);

  void updateStat(const struct stat& st);
  bool matchesStat(const struct stat& st) const;
  int stage() const { return (flags & kStageMask) >> kStageShift; }
  IndexTimestamp mtime() const { return {mtime_sec, mtime_nsec}; }
};

class Index {
  private:
    fs::path indexPath;
    fs::path workTree;
    std::map<std::string, IndexEntry> entries;
    std::vector<IndexEntry> unmerged;
    std::optional<IndexTimestamp> fileTimestamp;
    std::unique_ptr<LockFile> lock;
    bool dirty = false;
    std::set<std::string> upToDate;

    void load();
    void parse(const std::string& data);
    std::string serialize() const;
    void persist();
    void writeTo(LockFile& target);
    void smudgeRacyEntries(const IndexTimestamp& writeTime);
    void discardConflictingEntries(const std::string& path);

  public:
    explicit Index(const fs::path& gitPath, const fs::path& workTree = {});
    ~Index();
    Index(Index&& other) noexcept;
    Index& operator=(Index&& other) noexcept;

    void add(const std::string& path, const std::string& oid, mode_t mode);
    void add(const IndexEntry& entry);
    void remove(const std::string& path);
    void clear();

    bool isStaged(const std::string& path) const;
    const IndexEntry* find(const std::string& path) const;
    bool isTrackedDirectory(const std::string& directory) const;
    const std::map<std::string, IndexEntry>& getEntries() const;
    const std::vector<IndexEntry>& getUnmergedEntries() const;

    void lockForUpdate();
    bool tryLockForUpdate();
    void writeUpdates();
    void releaseLock();
    bool isLocked() const { return static_cast<bool>(lock); }
    bool hasPendingChanges() const { return dirty; }

    bool isRacy(const IndexEntry& entry) const;
    void refreshStat(const std::string& path, const struct stat& st);

    const fs::path& getPath() const { return indexPath; }
};

#endif
