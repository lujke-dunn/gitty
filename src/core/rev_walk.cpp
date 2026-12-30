#include "core/rev_walk.h"
#include "core/refs.h"
#include "core/revision.h"
#include <algorithm>
#include <functional>
#include <queue>
#include <regex>
#include <set>
#include <unordered_set>

namespace {
  constexpr int kSeen = 1 << 0;
  constexpr int kUninteresting = 1 << 1;
  constexpr int kTreesame = 1 << 2;
  constexpr int kProcessed = 1 << 3;
  constexpr int kHidden = 1 << 4;
  constexpr int kSlop = 5;

  std::int64_t committerTime(const CommitData& data) {
    try {
      return parseSignature(data.committer).timestamp;
    } catch (const std::exception&) {
      return 0;
    }
  }

  class DateQueue {
    public:
      explicit DateQueue(CommitStore& store) : store(store) {}

      void push(const std::string& oid) {
        entries.emplace(Key{-store.commitTime(oid), sequence++}, oid);
      }

      std::string pop() {
        auto it = entries.begin();
        std::string oid = it->second;
        entries.erase(it);
        return oid;
      }

      bool empty() const { return entries.empty(); }

      template <typename Predicate>
      bool any(Predicate predicate) const {
        for (const auto& [key, oid] : entries) {
          if (predicate(oid)) return true;
        }
        return false;
      }

    private:
      struct Key {
        std::int64_t negativeDate;
        std::uint64_t sequence;
        bool operator<(const Key& other) const {
          if (negativeDate != other.negativeDate) return negativeDate < other.negativeDate;
          return sequence < other.sequence;
        }
      };

      CommitStore& store;
      std::map<Key, std::string> entries;
      std::uint64_t sequence = 0;
  };

  std::string normalizePath(std::string path) {
    while (path.rfind("./", 0) == 0) path = path.substr(2);
    while (!path.empty() && path.back() == '/') path.pop_back();
    if (path == ".") path.clear();
    return path;
  }

  std::regex compilePattern(const std::string& pattern, const RevWalkOptions& options) {
    std::string source = pattern;
    if (options.fixedStrings) {
      static const std::regex special(R"([.^$|()\[\]{}*+?\\])");
      source = std::regex_replace(pattern, special, R"(\$&)");
    }
    auto flags = options.extendedRegexp || options.fixedStrings ? std::regex::extended : std::regex::basic;
    if (options.ignoreCase) flags |= std::regex::icase;
    return std::regex(source, flags);
  }

  std::string identityWithoutDate(const std::string& line) {
    size_t close = line.rfind('>');
    if (close == std::string::npos) return line;
    return line.substr(0, close + 1);
  }

  bool matchesAnyLine(const std::regex& pattern, const std::string& text) {
    size_t start = 0;
    while (start <= text.size()) {
      size_t end = text.find('\n', start);
      std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
      if (std::regex_search(line, pattern)) return true;
      if (end == std::string::npos) break;
      start = end + 1;
    }
    return false;
  }

  bool anyMatches(const std::vector<std::regex>& patterns, const std::string& text) {
    for (const auto& pattern : patterns) {
      if (matchesAnyLine(pattern, text)) return true;
    }
    return false;
  }

  bool allMatch(const std::vector<std::regex>& patterns, const std::string& text) {
    for (const auto& pattern : patterns) {
      if (!matchesAnyLine(pattern, text)) return false;
    }
    return true;
  }

  struct WalkState {
    CommitStore& store;
    const RevWalkOptions& options;
    std::unordered_map<std::string, int> flags;
    std::unordered_map<std::string, std::vector<std::string>> followed;

    int& flagsOf(const std::string& oid) { return flags[oid]; }
    bool has(const std::string& oid, int flag) const {
      auto it = flags.find(oid);
      return it != flags.end() && (it->second & flag);
    }

    void markParentsUninteresting(const std::string& oid) {
      std::vector<std::string> pending = {oid};
      while (!pending.empty()) {
        std::string current = pending.back();
        pending.pop_back();
        for (const auto& parent : store.commit(current).parents) {
          int& parentFlags = flagsOf(parent);
          if (parentFlags & kUninteresting) continue;
          parentFlags |= kUninteresting;
          if (parentFlags & kProcessed) pending.push_back(parent);
        }
      }
    }
  };
}

CommitStore::CommitStore(const Database& database) : database(database) {}

const CommitStore::Entry& CommitStore::get(const std::string& oid) {
  auto it = cache.find(oid);
  if (it != cache.end()) return *it->second;
  auto entry = std::make_unique<Entry>();
  entry->data = parseCommit(database.readTyped(oid, "commit").content);
  entry->commitTime = committerTime(entry->data);
  return *cache.emplace(oid, std::move(entry)).first->second;
}

RevWalk::RevWalk(const Database& database) : store(database) {}

const std::vector<TreeEntry>& RevWalk::treeEntries(const std::string& treeOid) {
  auto it = treeCache.find(treeOid);
  if (it != treeCache.end()) return it->second;
  auto entries = parseTree(store.getDatabase().readTyped(treeOid, "tree").content);
  return treeCache.emplace(treeOid, std::move(entries)).first->second;
}

std::optional<std::pair<int, std::string>> RevWalk::entryAt(const std::string& treeOid, const std::string& path) {
  if (path.empty()) return std::make_pair(040000, treeOid);
  std::string current = treeOid;
  size_t start = 0;
  while (true) {
    size_t slash = path.find('/', start);
    std::string component = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    const auto& entries = treeEntries(current);
    auto found = std::find_if(entries.begin(), entries.end(), [&](const TreeEntry& e) { return e.name == component; });
    if (found == entries.end()) return std::nullopt;
    if (slash == std::string::npos) return std::make_pair(found->mode, found->oid);
    if (!found->isTree()) return std::nullopt;
    current = found->oid;
    start = slash + 1;
  }
}

bool RevWalk::treesSameForPaths(const std::string& treeA, const std::string& treeB, const std::vector<std::string>& paths) {
  if (treeA == treeB) return true;
  for (const auto& path : paths) {
    auto left = treeA.empty() ? std::nullopt : entryAt(treeA, path);
    auto right = treeB.empty() ? std::nullopt : entryAt(treeB, path);
    if (left != right) return false;
  }
  return true;
}

std::vector<WalkedCommit> RevWalk::run(const RevWalkOptions& options) {
  WalkState state{store, options, {}, {}};
  compileFilters(options);

  std::vector<std::string> paths;
  for (const auto& path : options.paths) paths.push_back(normalizePath(path));
  bool pathLimited = !paths.empty();

  bool needAll = !options.exclude.empty() || options.sort != RevSort::Default || options.reverse ||
                 (pathLimited && options.rewriteParents);

  std::vector<std::string> starts;
  for (const auto& oid : options.exclude) {
    state.flagsOf(oid) |= kUninteresting;
    starts.push_back(oid);
  }
  for (const auto& oid : options.include) starts.push_back(oid);

  std::vector<std::string> initial;
  for (const auto& oid : starts) {
    int& f = state.flagsOf(oid);
    if (f & kSeen) continue;
    f |= kSeen;
    initial.push_back(oid);
  }
  std::stable_sort(initial.begin(), initial.end(), [&](const std::string& a, const std::string& b) {
    return store.commitTime(a) > store.commitTime(b);
  });

  DateQueue queue(store);
  for (const auto& oid : initial) queue.push(oid);

  auto enqueue = [&](const std::string& parent, int extraFlags) {
    int& f = state.flagsOf(parent);
    f |= extraFlags;
    if (f & kSeen) return;
    f |= kSeen;
    queue.push(parent);
  };

  auto simplify = [&](const std::string& oid) -> std::vector<std::string> {
    const CommitData& data = store.commit(oid);
    std::vector<std::string> parents = data.parents;
    if (options.firstParent && parents.size() > 1) parents.resize(1);
    if (!pathLimited) return parents;

    if (parents.empty()) {
      if (treesSameForPaths(data.tree, "", paths)) state.flagsOf(oid) |= kTreesame;
      return parents;
    }
    if (parents.size() == 1) {
      if (treesSameForPaths(data.tree, store.commit(parents[0]).tree, paths)) state.flagsOf(oid) |= kTreesame;
      return parents;
    }
    for (const auto& parent : parents) {
      if (state.has(parent, kUninteresting)) continue;
      if (treesSameForPaths(data.tree, store.commit(parent).tree, paths)) {
        state.flagsOf(oid) |= kTreesame;
        return {parent};
      }
    }
    return parents;
  };

  auto shown = [&](const std::string& oid) {
    if (state.has(oid, kUninteresting) || state.has(oid, kTreesame) || state.has(oid, kHidden)) return false;
    return passesCommitFilters(oid);
  };

  std::vector<std::string> listed;
  size_t wanted = options.maxCount ? options.skip + *options.maxCount : 0;
  size_t streamedShown = 0;
  int slop = kSlop;
  std::int64_t lastInterestingDate = 0;
  bool haveInterestingDate = false;

  while (!queue.empty()) {
    if (!needAll && options.maxCount && streamedShown >= wanted) break;
    std::string oid = queue.pop();
    int& f = state.flagsOf(oid);
    f |= kProcessed;

    if (f & kUninteresting) {
      for (const auto& parent : store.commit(oid).parents) enqueue(parent, kUninteresting);
      state.markParentsUninteresting(oid);
      bool interestingLeft = queue.any([&](const std::string& queued) { return !state.has(queued, kUninteresting); });
      if (interestingLeft) {
        slop = kSlop;
      } else if (!haveInterestingDate || store.commitTime(oid) <= lastInterestingDate) {
        if (--slop <= 0) break;
      }
      continue;
    }

    if (options.since && store.commitTime(oid) < *options.since) {
      f |= kHidden;
      continue;
    }

    auto parents = simplify(oid);
    state.followed[oid] = parents;
    for (const auto& parent : parents) enqueue(parent, 0);

    lastInterestingDate = store.commitTime(oid);
    haveInterestingDate = true;
    listed.push_back(oid);
    if (!needAll && shown(oid)) ++streamedShown;
  }

  std::vector<std::string> interesting;
  for (const auto& oid : listed) {
    if (!state.has(oid, kUninteresting)) interesting.push_back(oid);
  }

  if (options.sort != RevSort::Default) {
    std::unordered_map<std::string, int> indegree;
    for (const auto& oid : interesting) indegree[oid] = 1;
    for (const auto& oid : interesting) {
      for (const auto& parent : state.followed[oid]) {
        auto it = indegree.find(parent);
        if (it != indegree.end()) ++it->second;
      }
    }

    std::vector<std::string> sorted;
    sorted.reserve(interesting.size());
    if (options.sort == RevSort::Topo) {
      std::vector<std::string> stack;
      for (auto it = interesting.rbegin(); it != interesting.rend(); ++it) {
        if (indegree[*it] == 1) stack.push_back(*it);
      }
      while (!stack.empty()) {
        std::string oid = stack.back();
        stack.pop_back();
        for (const auto& parent : state.followed[oid]) {
          auto it = indegree.find(parent);
          if (it == indegree.end() || it->second == 0) continue;
          if (--it->second == 1) stack.push_back(parent);
        }
        indegree[oid] = 0;
        sorted.push_back(oid);
      }
    } else {
      DateQueue ready(store);
      for (const auto& oid : interesting) {
        if (indegree[oid] == 1) ready.push(oid);
      }
      while (!ready.empty()) {
        std::string oid = ready.pop();
        for (const auto& parent : state.followed[oid]) {
          auto it = indegree.find(parent);
          if (it == indegree.end() || it->second == 0) continue;
          if (--it->second == 1) ready.push(parent);
        }
        indegree[oid] = 0;
        sorted.push_back(oid);
      }
    }
    interesting = std::move(sorted);
  }

  auto rewriteParent = [&](std::string parent) -> std::optional<std::string> {
    while (true) {
      if (state.has(parent, kUninteresting)) return parent;
      if (!state.has(parent, kTreesame)) return parent;
      auto it = state.followed.find(parent);
      if (it == state.followed.end()) return parent;
      if (it->second.empty()) return std::nullopt;
      parent = it->second.front();
    }
  };

  std::vector<WalkedCommit> result;
  size_t skipped = 0;
  for (const auto& oid : interesting) {
    if (!shown(oid)) continue;
    if (skipped < options.skip) {
      ++skipped;
      continue;
    }
    if (options.maxCount && result.size() >= *options.maxCount) break;
    WalkedCommit walked;
    walked.oid = oid;
    auto followedIt = state.followed.find(oid);
    std::vector<std::string> parents = followedIt != state.followed.end() ? followedIt->second : store.commit(oid).parents;
    if (options.rewriteParents && pathLimited) {
      for (const auto& parent : parents) {
        auto rewritten = rewriteParent(parent);
        if (rewritten && std::find(walked.parents.begin(), walked.parents.end(), *rewritten) == walked.parents.end()) {
          walked.parents.push_back(*rewritten);
        }
      }
    } else {
      walked.parents = parents;
    }
    result.push_back(std::move(walked));
  }

  interestingCache.clear();
  for (const auto& [oid, f] : state.flags) {
    if (f & (kUninteresting | kTreesame | kHidden)) interestingCache[oid] = false;
  }

  if (options.reverse) std::reverse(result.begin(), result.end());
  return result;
}

void RevWalk::compileFilters(const RevWalkOptions& options) {
  activeOptions = options;
  authorRegexes.clear();
  committerRegexes.clear();
  grepRegexes.clear();
  for (const auto& pattern : options.authorPatterns) authorRegexes.push_back(compilePattern(pattern, options));
  for (const auto& pattern : options.committerPatterns) committerRegexes.push_back(compilePattern(pattern, options));
  for (const auto& pattern : options.grepPatterns) grepRegexes.push_back(compilePattern(pattern, options));
}

bool RevWalk::passesCommitFilters(const std::string& oid) {
  const CommitData& data = store.commit(oid);
  std::int64_t date = store.commitTime(oid);
  const RevWalkOptions& options = activeOptions;
  if (options.until && date > *options.until) return false;
  if (options.since && date < *options.since) return false;
  size_t parentCount = data.parents.size();
  if (options.minParents && parentCount < *options.minParents) return false;
  if (options.maxParents && parentCount > *options.maxParents) return false;
  if (!authorRegexes.empty() && !anyMatches(authorRegexes, identityWithoutDate(data.author))) return false;
  if (!committerRegexes.empty() && !anyMatches(committerRegexes, identityWithoutDate(data.committer))) return false;
  if (!grepRegexes.empty()) {
    bool matched = options.allMatch ? allMatch(grepRegexes, data.message) : anyMatches(grepRegexes, data.message);
    if (matched == options.invertGrep) return false;
  }
  return true;
}

bool RevWalk::isInteresting(const std::string& oid) {
  auto it = interestingCache.find(oid);
  if (it != interestingCache.end()) return it->second;
  bool value = passesCommitFilters(oid);
  interestingCache[oid] = value;
  return value;
}

bool isRevisionRange(const std::string& argument) {
  return argument.find("..") != std::string::npos;
}

void addRevisionArgument(RevWalkOptions& options, const std::string& argument, const RevisionResolver& resolver,
                         const Database& database) {
  size_t dots = argument.find("..");
  if (dots != std::string::npos) {
    bool symmetric = argument.compare(dots, 3, "...") == 0;
    std::string left = argument.substr(0, dots);
    std::string right = argument.substr(dots + (symmetric ? 3 : 2));
    if (left.empty()) left = "HEAD";
    if (right.empty()) right = "HEAD";
    std::string leftOid = resolver.resolveCommit(left);
    std::string rightOid = resolver.resolveCommit(right);
    if (symmetric) {
      options.include.push_back(leftOid);
      options.include.push_back(rightOid);
      for (const auto& base : mergeBases(database, leftOid, rightOid)) options.exclude.push_back(base);
    } else {
      options.exclude.push_back(leftOid);
      options.include.push_back(rightOid);
    }
    return;
  }
  if (!argument.empty() && argument[0] == '^') {
    options.exclude.push_back(resolver.resolveCommit(argument.substr(1)));
    return;
  }
  options.include.push_back(resolver.resolveCommit(argument));
}

std::vector<std::string> allRefTips(const fs::path& gitDir, const Database& database) {
  Refs refs(gitDir);
  std::vector<std::string> candidates;
  for (const auto& ref : refs.list("refs/")) candidates.push_back(ref.oid);
  if (auto head = refs.resolve("HEAD")) candidates.push_back(*head);

  std::vector<std::string> tips;
  std::unordered_set<std::string> seen;
  for (auto oid : candidates) {
    try {
      RawObject object = database.read(oid);
      while (object.type == "tag") {
        oid = parseTag(object.content).object;
        object = database.read(oid);
      }
      if (object.type != "commit") continue;
    } catch (const std::exception&) {
      continue;
    }
    if (seen.insert(oid).second) tips.push_back(oid);
  }
  return tips;
}

std::vector<std::string> mergeBases(const Database& database, const std::string& first,
                                    const std::vector<std::string>& others) {
  constexpr int kParent1 = 1;
  constexpr int kParent2 = 2;
  constexpr int kStale = 4;
  constexpr int kResult = 8;

  for (const auto& other : others) {
    if (other == first) return {first};
  }

  CommitStore store(database);
  std::unordered_map<std::string, int> flags;
  DateQueue queue(store);

  flags[first] |= kParent1;
  queue.push(first);
  for (const auto& other : others) {
    if (flags[other] & kParent2) continue;
    flags[other] |= kParent2;
    queue.push(other);
  }

  std::vector<std::string> results;
  auto hasNonStale = [&]() { return queue.any([&](const std::string& oid) { return !(flags[oid] & kStale); }); };

  while (hasNonStale()) {
    std::string oid = queue.pop();
    int current = flags[oid] & (kParent1 | kParent2 | kStale);
    if (current == (kParent1 | kParent2)) {
      if (!(flags[oid] & kResult)) {
        flags[oid] |= kResult;
        results.push_back(oid);
      }
      current |= kStale;
    }
    for (const auto& parent : store.commit(oid).parents) {
      if ((flags[parent] & current) == current) continue;
      flags[parent] |= current;
      queue.push(parent);
    }
  }

  const std::vector<std::string>& candidates = results;

  std::vector<std::string> reduced;
  for (size_t i = 0; i < candidates.size(); ++i) {
    bool redundant = false;
    for (size_t j = 0; j < candidates.size() && !redundant; ++j) {
      if (i == j) continue;
      std::vector<std::string> pending = {candidates[j]};
      std::unordered_set<std::string> visited;
      while (!pending.empty() && !redundant) {
        std::string oid = pending.back();
        pending.pop_back();
        if (!visited.insert(oid).second) continue;
        for (const auto& parent : store.commit(oid).parents) {
          if (parent == candidates[i]) {
            redundant = true;
            break;
          }
          pending.push_back(parent);
        }
      }
    }
    if (!redundant) reduced.push_back(candidates[i]);
  }

  std::stable_sort(reduced.begin(), reduced.end(), [&](const std::string& a, const std::string& b) {
    return store.commitTime(a) > store.commitTime(b);
  });
  return reduced;
}

std::vector<std::string> mergeBases(const Database& database, const std::string& first, const std::string& second) {
  return mergeBases(database, first, std::vector<std::string>{second});
}

std::optional<std::string> mergeBase(const Database& database, const std::string& first, const std::string& second) {
  auto bases = mergeBases(database, first, second);
  if (bases.empty()) return std::nullopt;
  return bases.front();
}

bool isAncestor(const Database& database, const std::string& ancestor, const std::string& descendant) {
  if (ancestor == descendant) return true;
  auto bases = mergeBases(database, ancestor, descendant);
  return std::find(bases.begin(), bases.end(), ancestor) != bases.end();
}
