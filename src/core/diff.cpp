#include "core/diff.h"
#include <algorithm>
#include <climits>
#include <unordered_map>

namespace diff {

namespace {

constexpr long kMaxEqualityLimit = 1024;
constexpr long kSimilarScanWindow = 100;
constexpr long kKeepDiscardedRun = 4;
constexpr long kSnakeCount = 20;
constexpr long kHeuristicMinCost = 256;
constexpr long kMaxCostMin = 256;
constexpr long kHeuristicFactor = 4;
constexpr long kLineMax = LONG_MAX;

constexpr int kMaxIndent = 200;
constexpr int kMaxBlanks = 20;
constexpr int kStartOfFilePenalty = 1;
constexpr int kEndOfFilePenalty = 21;
constexpr int kTotalBlankWeight = -30;
constexpr int kPostBlankWeight = 6;
constexpr int kRelativeIndentPenalty = -4;
constexpr int kRelativeIndentWithBlankPenalty = 10;
constexpr int kRelativeOutdentPenalty = 24;
constexpr int kRelativeOutdentWithBlankPenalty = 17;
constexpr int kRelativeDedentPenalty = 23;
constexpr int kRelativeDedentWithBlankPenalty = 17;
constexpr int kIndentWeight = 60;
constexpr long kIndentHeuristicMaxSliding = 100;

constexpr std::size_t kFunctionNameLimit = 80;

bool isSpace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

bool isAlpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

long bogoSqrt(long n) {
  long result = 1;
  for (; n > 0; n >>= 2) {
    result <<= 1;
  }
  return result;
}

int indentOf(const std::string& line) {
  int indent = 0;
  for (char c : line) {
    if (!isSpace(c)) {
      return indent;
    }
    if (c == ' ') {
      indent += 1;
    } else if (c == '\t') {
      indent += 8 - indent % 8;
    }
    if (indent >= kMaxIndent) {
      return kMaxIndent;
    }
  }
  return -1;
}

struct FileRecords {
  long count = 0;
  std::vector<int> classes;
  std::vector<int> indents;
  std::vector<char> changedStorage;
  char* changed = nullptr;
  std::vector<long> reducedIndex;
  std::vector<int> reducedClasses;
  long reducedCount = 0;
  long dataStart = 0;
  long dataEnd = -1;

  void init(long n) {
    count = n;
    classes.assign(n, 0);
    indents.assign(n, 0);
    changedStorage.assign(n + 2, 0);
    changed = changedStorage.data() + 1;
  }
};

struct SplitPoint {
  long i1 = 0;
  long i2 = 0;
  bool minLow = false;
  bool minHigh = false;
};

class MyersEngine {
  private:
    FileRecords& first;
    FileRecords& second;
    std::vector<long> diagonals;
    long* forward = nullptr;
    long* backward = nullptr;
    long maxCost = kMaxCostMin;

    SplitPoint split(long off1, long lim1, long off2, long lim2, bool needMinimal) {
      const int* ha1 = first.reducedClasses.data();
      const int* ha2 = second.reducedClasses.data();
      long* kvdf = forward;
      long* kvdb = backward;
      long dmin = off1 - lim2;
      long dmax = lim1 - off2;
      long fmid = off1 - off2;
      long bmid = lim1 - lim2;
      bool odd = ((fmid - bmid) & 1) != 0;
      long fmin = fmid;
      long fmax = fmid;
      long bmin = bmid;
      long bmax = bmid;
      SplitPoint result;

      kvdf[fmid] = off1;
      kvdb[bmid] = lim1;

      for (long cost = 1;; cost++) {
        bool gotSnake = false;

        if (fmin > dmin) {
          kvdf[--fmin - 1] = -1;
        } else {
          ++fmin;
        }
        if (fmax < dmax) {
          kvdf[++fmax + 1] = -1;
        } else {
          --fmax;
        }

        for (long d = fmax; d >= fmin; d -= 2) {
          long i1 = kvdf[d - 1] >= kvdf[d + 1] ? kvdf[d - 1] + 1 : kvdf[d + 1];
          long previous = i1;
          long i2 = i1 - d;
          while (i1 < lim1 && i2 < lim2 && ha1[i1] == ha2[i2]) {
            i1++;
            i2++;
          }
          if (i1 - previous > kSnakeCount) {
            gotSnake = true;
          }
          kvdf[d] = i1;
          if (odd && bmin <= d && d <= bmax && kvdb[d] <= i1) {
            return {i1, i2, true, true};
          }
        }

        if (bmin > dmin) {
          kvdb[--bmin - 1] = kLineMax;
        } else {
          ++bmin;
        }
        if (bmax < dmax) {
          kvdb[++bmax + 1] = kLineMax;
        } else {
          --bmax;
        }

        for (long d = bmax; d >= bmin; d -= 2) {
          long i1 = kvdb[d - 1] < kvdb[d + 1] ? kvdb[d - 1] : kvdb[d + 1] - 1;
          long previous = i1;
          long i2 = i1 - d;
          while (i1 > off1 && i2 > off2 && ha1[i1 - 1] == ha2[i2 - 1]) {
            i1--;
            i2--;
          }
          if (previous - i1 > kSnakeCount) {
            gotSnake = true;
          }
          kvdb[d] = i1;
          if (!odd && fmin <= d && d <= fmax && i1 <= kvdf[d]) {
            return {i1, i2, true, true};
          }
        }

        if (needMinimal) {
          continue;
        }

        if (gotSnake && cost > kHeuristicMinCost) {
          long best = 0;
          for (long d = fmax; d >= fmin; d -= 2) {
            long distance = d > fmid ? d - fmid : fmid - d;
            long i1 = kvdf[d];
            long i2 = i1 - d;
            long value = (i1 - off1) + (i2 - off2) - distance;
            if (value > kHeuristicFactor * cost && value > best && off1 + kSnakeCount <= i1 && i1 < lim1 &&
                off2 + kSnakeCount <= i2 && i2 < lim2) {
              for (long k = 1; ha1[i1 - k] == ha2[i2 - k]; k++) {
                if (k == kSnakeCount) {
                  best = value;
                  result.i1 = i1;
                  result.i2 = i2;
                  break;
                }
              }
            }
          }
          if (best > 0) {
            result.minLow = true;
            result.minHigh = false;
            return result;
          }

          best = 0;
          for (long d = bmax; d >= bmin; d -= 2) {
            long distance = d > bmid ? d - bmid : bmid - d;
            long i1 = kvdb[d];
            long i2 = i1 - d;
            long value = (lim1 - i1) + (lim2 - i2) - distance;
            if (value > kHeuristicFactor * cost && value > best && off1 < i1 && i1 <= lim1 - kSnakeCount &&
                off2 < i2 && i2 <= lim2 - kSnakeCount) {
              for (long k = 0; ha1[i1 + k] == ha2[i2 + k]; k++) {
                if (k == kSnakeCount - 1) {
                  best = value;
                  result.i1 = i1;
                  result.i2 = i2;
                  break;
                }
              }
            }
          }
          if (best > 0) {
            result.minLow = false;
            result.minHigh = true;
            return result;
          }
        }

        if (cost >= maxCost) {
          long forwardBest = -1;
          long forwardBest1 = -1;
          for (long d = fmax; d >= fmin; d -= 2) {
            long i1 = std::min(kvdf[d], lim1);
            long i2 = i1 - d;
            if (lim2 < i2) {
              i1 = lim2 + d;
              i2 = lim2;
            }
            if (forwardBest < i1 + i2) {
              forwardBest = i1 + i2;
              forwardBest1 = i1;
            }
          }

          long backwardBest = kLineMax;
          long backwardBest1 = kLineMax;
          for (long d = bmax; d >= bmin; d -= 2) {
            long i1 = std::max(off1, kvdb[d]);
            long i2 = i1 - d;
            if (i2 < off2) {
              i1 = off2 + d;
              i2 = off2;
            }
            if (i1 + i2 < backwardBest) {
              backwardBest = i1 + i2;
              backwardBest1 = i1;
            }
          }

          if ((lim1 + lim2) - backwardBest < forwardBest - (off1 + off2)) {
            return {forwardBest1, forwardBest - forwardBest1, true, false};
          }
          return {backwardBest1, backwardBest - backwardBest1, false, true};
        }
      }
    }

  public:
    MyersEngine(FileRecords& a, FileRecords& b) : first(a), second(b) {
      long diagonalCount = first.reducedCount + second.reducedCount + 3;
      diagonals.assign(2 * diagonalCount, 0);
      forward = diagonals.data() + second.reducedCount + 1;
      backward = diagonals.data() + diagonalCount + second.reducedCount + 1;
      maxCost = std::max(bogoSqrt(diagonalCount), kMaxCostMin);
    }

    void compare(long off1, long lim1, long off2, long lim2, bool needMinimal) {
      const int* ha1 = first.reducedClasses.data();
      const int* ha2 = second.reducedClasses.data();
      while (off1 < lim1 && off2 < lim2 && ha1[off1] == ha2[off2]) {
        off1++;
        off2++;
      }
      while (off1 < lim1 && off2 < lim2 && ha1[lim1 - 1] == ha2[lim2 - 1]) {
        lim1--;
        lim2--;
      }

      if (off1 == lim1) {
        for (; off2 < lim2; off2++) {
          second.changed[second.reducedIndex[off2]] = 1;
        }
      } else if (off2 == lim2) {
        for (; off1 < lim1; off1++) {
          first.changed[first.reducedIndex[off1]] = 1;
        }
      } else {
        SplitPoint point = split(off1, lim1, off2, lim2, needMinimal);
        compare(off1, point.i1, off2, point.i2, point.minLow);
        compare(point.i1, lim1, point.i2, lim2, point.minHigh);
      }
    }
};

void trimEnds(FileRecords& a, FileRecords& b) {
  long limit = std::min(a.count, b.count);
  long i = 0;
  for (; i < limit; i++) {
    if (a.classes[i] != b.classes[i]) {
      break;
    }
  }
  a.dataStart = b.dataStart = i;

  long remaining = limit - i;
  long j = 0;
  for (; j < remaining; j++) {
    if (a.classes[a.count - 1 - j] != b.classes[b.count - 1 - j]) {
      break;
    }
  }
  a.dataEnd = a.count - j - 1;
  b.dataEnd = b.count - j - 1;
}

bool shouldDiscardMultiMatch(const std::vector<char>& discard, long i, long start, long end) {
  if (i - start > kSimilarScanWindow) {
    start = i - kSimilarScanWindow;
  }
  if (end - i > kSimilarScanWindow) {
    end = i + kSimilarScanWindow;
  }

  long discardedBefore = 0;
  long multiBefore = 1;
  for (long r = 1; i - r >= start; r++) {
    if (!discard[i - r]) {
      discardedBefore++;
    } else if (discard[i - r] == 2) {
      multiBefore++;
    } else {
      break;
    }
  }
  if (discardedBefore == 0) {
    return false;
  }

  long discardedAfter = 0;
  long multiAfter = 1;
  for (long r = 1; i + r <= end; r++) {
    if (!discard[i + r]) {
      discardedAfter++;
    } else if (discard[i + r] == 2) {
      multiAfter++;
    } else {
      break;
    }
  }
  if (discardedAfter == 0) {
    return false;
  }

  long discarded = discardedBefore + discardedAfter;
  long multi = multiBefore + multiAfter;
  return multi * kKeepDiscardedRun < multi + discarded;
}

void reduceRecords(FileRecords& file, const std::vector<long>& otherCounts) {
  long limit = std::min(bogoSqrt(file.count), kMaxEqualityLimit);
  std::vector<char> discard(file.count + 1, 0);
  for (long i = file.dataStart; i <= file.dataEnd; i++) {
    long matches = otherCounts[file.classes[i]];
    discard[i] = matches == 0 ? 0 : (matches >= limit ? 2 : 1);
  }

  file.reducedIndex.clear();
  file.reducedClasses.clear();
  for (long i = file.dataStart; i <= file.dataEnd; i++) {
    if (discard[i] == 1 || (discard[i] == 2 && !shouldDiscardMultiMatch(discard, i, file.dataStart, file.dataEnd))) {
      file.reducedIndex.push_back(i);
      file.reducedClasses.push_back(file.classes[i]);
    } else {
      file.changed[i] = 1;
    }
  }
  file.reducedCount = static_cast<long>(file.reducedIndex.size());
}

struct Group {
  long start;
  long end;
};

class GroupWalker {
  private:
    FileRecords& file;

  public:
    explicit GroupWalker(FileRecords& f) : file(f) {}

    Group first() const {
      Group g{0, 0};
      while (file.changed[g.end]) {
        g.end++;
      }
      return g;
    }

    bool next(Group& g) const {
      if (g.end == file.count) {
        return false;
      }
      g.start = g.end + 1;
      g.end = g.start;
      while (file.changed[g.end]) {
        g.end++;
      }
      return true;
    }

    bool previous(Group& g) const {
      if (g.start == 0) {
        return false;
      }
      g.end = g.start - 1;
      g.start = g.end;
      while (file.changed[g.start - 1]) {
        g.start--;
      }
      return true;
    }

    bool slideDown(Group& g) const {
      if (g.end < file.count && file.classes[g.start] == file.classes[g.end]) {
        file.changed[g.start++] = 0;
        file.changed[g.end++] = 1;
        while (file.changed[g.end]) {
          g.end++;
        }
        return true;
      }
      return false;
    }

    bool slideUp(Group& g) const {
      if (g.start > 0 && file.classes[g.start - 1] == file.classes[g.end - 1]) {
        file.changed[--g.start] = 1;
        file.changed[--g.end] = 0;
        while (file.changed[g.start - 1]) {
          g.start--;
        }
        return true;
      }
      return false;
    }
};

struct SplitMeasurement {
  bool endOfFile;
  int indent;
  int preBlank;
  int preIndent;
  int postBlank;
  int postIndent;
};

struct SplitScore {
  int effectiveIndent = 0;
  int penalty = 0;
};

SplitMeasurement measureSplit(const FileRecords& file, long split) {
  SplitMeasurement m{};
  if (split >= file.count) {
    m.endOfFile = true;
    m.indent = -1;
  } else {
    m.endOfFile = false;
    m.indent = file.indents[split];
  }

  m.preBlank = 0;
  m.preIndent = -1;
  for (long i = split - 1; i >= 0; i--) {
    m.preIndent = file.indents[i];
    if (m.preIndent != -1) {
      break;
    }
    m.preBlank += 1;
    if (m.preBlank == kMaxBlanks) {
      m.preIndent = 0;
      break;
    }
  }

  m.postBlank = 0;
  m.postIndent = -1;
  for (long i = split + 1; i < file.count; i++) {
    m.postIndent = file.indents[i];
    if (m.postIndent != -1) {
      break;
    }
    m.postBlank += 1;
    if (m.postBlank == kMaxBlanks) {
      m.postIndent = 0;
      break;
    }
  }
  return m;
}

void addSplitScore(const SplitMeasurement& m, SplitScore& score) {
  if (m.preIndent == -1 && m.preBlank == 0) {
    score.penalty += kStartOfFilePenalty;
  }
  if (m.endOfFile) {
    score.penalty += kEndOfFilePenalty;
  }

  int postBlank = m.indent == -1 ? 1 + m.postBlank : 0;
  int totalBlank = m.preBlank + postBlank;
  score.penalty += kTotalBlankWeight * totalBlank;
  score.penalty += kPostBlankWeight * postBlank;

  int indent = m.indent != -1 ? m.indent : m.postIndent;
  bool anyBlanks = totalBlank != 0;
  score.effectiveIndent += indent;

  if (indent == -1 || m.preIndent == -1) {
    return;
  }
  if (indent > m.preIndent) {
    score.penalty += anyBlanks ? kRelativeIndentWithBlankPenalty : kRelativeIndentPenalty;
  } else if (indent < m.preIndent) {
    if (m.postIndent != -1 && m.postIndent > indent) {
      score.penalty += anyBlanks ? kRelativeOutdentWithBlankPenalty : kRelativeOutdentPenalty;
    } else {
      score.penalty += anyBlanks ? kRelativeDedentWithBlankPenalty : kRelativeDedentPenalty;
    }
  }
}

int compareScores(const SplitScore& a, const SplitScore& b) {
  int indentComparison = (a.effectiveIndent > b.effectiveIndent) - (a.effectiveIndent < b.effectiveIndent);
  return kIndentWeight * indentComparison + (a.penalty - b.penalty);
}

void compactChanges(FileRecords& file, FileRecords& other, bool indentHeuristic) {
  GroupWalker walker(file);
  GroupWalker otherWalker(other);
  Group g = walker.first();
  Group go = otherWalker.first();

  while (true) {
    if (g.end != g.start) {
      long groupSize;
      long earliestEnd;
      long endMatchingOther;
      do {
        groupSize = g.end - g.start;
        endMatchingOther = -1;

        while (walker.slideUp(g)) {
          otherWalker.previous(go);
        }
        earliestEnd = g.end;
        if (go.end > go.start) {
          endMatchingOther = g.end;
        }

        while (walker.slideDown(g)) {
          otherWalker.next(go);
          if (go.end > go.start) {
            endMatchingOther = g.end;
          }
        }
      } while (groupSize != g.end - g.start);

      bool shifted = g.end != earliestEnd;
      if (shifted && endMatchingOther != -1) {
        while (go.end == go.start) {
          walker.slideUp(g);
          otherWalker.previous(go);
        }
      } else if (shifted && indentHeuristic) {
        long shift = earliestEnd;
        if (g.end - groupSize - 1 > shift) {
          shift = g.end - groupSize - 1;
        }
        if (g.end - kIndentHeuristicMaxSliding > shift) {
          shift = g.end - kIndentHeuristicMaxSliding;
        }
        long bestShift = -1;
        SplitScore bestScore;
        for (; shift <= g.end; shift++) {
          SplitScore score;
          addSplitScore(measureSplit(file, shift), score);
          addSplitScore(measureSplit(file, shift - groupSize), score);
          if (bestShift == -1 || compareScores(score, bestScore) <= 0) {
            bestScore = score;
            bestShift = shift;
          }
        }
        while (g.end > bestShift) {
          walker.slideUp(g);
          otherWalker.previous(go);
        }
      }
    }

    if (!walker.next(g)) {
      break;
    }
    otherWalker.next(go);
  }
}

std::string functionNameOf(const std::string& line) {
  if (line.empty() || !(isAlpha(line[0]) || line[0] == '_' || line[0] == '$')) {
    return {};
  }
  std::size_t length = std::min(line.size(), kFunctionNameLimit);
  while (length > 0 && isSpace(line[length - 1])) {
    length--;
  }
  return line.substr(0, length);
}

std::string findFunctionName(const std::vector<std::string>& oldLines, std::size_t hunkStart) {
  for (std::size_t i = hunkStart; i > 0; i--) {
    const std::string& line = oldLines[i - 1];
    if (!line.empty() && (isAlpha(line[0]) || line[0] == '_' || line[0] == '$')) {
      return functionNameOf(line);
    }
  }
  return {};
}

}

std::vector<std::string> splitLines(std::string_view text) {
  std::vector<std::string> lines;
  std::size_t start = 0;
  while (start < text.size()) {
    std::size_t newline = text.find('\n', start);
    if (newline == std::string_view::npos) {
      lines.emplace_back(text.substr(start));
      break;
    }
    lines.emplace_back(text.substr(start, newline - start + 1));
    start = newline + 1;
  }
  return lines;
}

bool isBinary(std::string_view content) {
  return content.substr(0, kBinaryProbeLength).find('\0') != std::string_view::npos;
}

bool hasNewline(std::string_view line) {
  return !line.empty() && line.back() == '\n';
}

std::vector<Change> diffLines(const std::vector<std::string>& oldLines, const std::vector<std::string>& newLines,
                              const DiffOptions& options) {
  FileRecords a;
  FileRecords b;
  a.init(static_cast<long>(oldLines.size()));
  b.init(static_cast<long>(newLines.size()));

  std::unordered_map<std::string_view, int> classIds;
  std::vector<long> countsInOld;
  std::vector<long> countsInNew;
  auto classify = [&](const std::string& line, bool inOld) {
    auto [it, inserted] = classIds.emplace(line, static_cast<int>(classIds.size()));
    if (inserted) {
      countsInOld.push_back(0);
      countsInNew.push_back(0);
    }
    (inOld ? countsInOld : countsInNew)[it->second]++;
    return it->second;
  };
  for (long i = 0; i < a.count; i++) {
    a.classes[i] = classify(oldLines[i], true);
    a.indents[i] = indentOf(oldLines[i]);
  }
  for (long i = 0; i < b.count; i++) {
    b.classes[i] = classify(newLines[i], false);
    b.indents[i] = indentOf(newLines[i]);
  }

  trimEnds(a, b);
  reduceRecords(a, countsInNew);
  reduceRecords(b, countsInOld);

  MyersEngine engine(a, b);
  engine.compare(0, a.reducedCount, 0, b.reducedCount, options.minimal);

  compactChanges(a, b, options.indentHeuristic);
  compactChanges(b, a, options.indentHeuristic);

  std::vector<Change> changes;
  long i1 = 0;
  long i2 = 0;
  while (i1 < a.count || i2 < b.count) {
    if (a.changed[i1] || b.changed[i2]) {
      long start1 = i1;
      long start2 = i2;
      while (a.changed[i1]) {
        i1++;
      }
      while (b.changed[i2]) {
        i2++;
      }
      changes.push_back({static_cast<std::size_t>(start1), static_cast<std::size_t>(i1 - start1),
                         static_cast<std::size_t>(start2), static_cast<std::size_t>(i2 - start2)});
    } else {
      i1++;
      i2++;
    }
  }
  return changes;
}

std::vector<Edit> editScript(const std::vector<Change>& changes, std::size_t oldSize, std::size_t newSize) {
  std::vector<Edit> edits;
  std::size_t i1 = 0;
  std::size_t i2 = 0;
  for (const auto& change : changes) {
    for (; i1 < change.oldStart; i1++, i2++) {
      edits.push_back({EditType::Equal, i1, i2});
    }
    for (std::size_t k = 0; k < change.oldCount; k++) {
      edits.push_back({EditType::Delete, change.oldStart + k, change.newStart});
    }
    for (std::size_t k = 0; k < change.newCount; k++) {
      edits.push_back({EditType::Insert, change.oldStart + change.oldCount, change.newStart + k});
    }
    i1 = change.oldStart + change.oldCount;
    i2 = change.newStart + change.newCount;
  }
  for (; i1 < oldSize && i2 < newSize; i1++, i2++) {
    edits.push_back({EditType::Equal, i1, i2});
  }
  return edits;
}

std::vector<Edit> editScript(const std::vector<std::string>& oldLines, const std::vector<std::string>& newLines,
                             const DiffOptions& options) {
  return editScript(diffLines(oldLines, newLines, options), oldLines.size(), newLines.size());
}

std::vector<Hunk> buildHunks(const std::vector<Change>& changes, const std::vector<std::string>& oldLines,
                             const std::vector<std::string>& newLines, const DiffOptions& options) {
  std::vector<Hunk> hunks;
  const std::size_t context = options.context;
  std::size_t index = 0;
  while (index < changes.size()) {
    std::size_t last = index;
    while (last + 1 < changes.size()) {
      const Change& current = changes[last];
      const Change& next = changes[last + 1];
      if (next.oldStart - (current.oldStart + current.oldCount) > 2 * context) {
        break;
      }
      last++;
    }

    const Change& firstChange = changes[index];
    const Change& lastChange = changes[last];
    std::size_t start1 = firstChange.oldStart > context ? firstChange.oldStart - context : 0;
    std::size_t start2 = firstChange.newStart > context ? firstChange.newStart - context : 0;
    std::size_t end1 = lastChange.oldStart + lastChange.oldCount;
    std::size_t end2 = lastChange.newStart + lastChange.newCount;
    std::size_t trailing = std::min({context, oldLines.size() - end1, newLines.size() - end2});
    end1 += trailing;
    end2 += trailing;

    Hunk hunk{start1, end1 - start1, start2, end2 - start2, {}, {}};
    if (options.functionNames) {
      hunk.functionName = findFunctionName(oldLines, start1);
    }

    std::size_t i1 = start1;
    std::size_t i2 = start2;
    for (std::size_t c = index; c <= last; c++) {
      const Change& change = changes[c];
      for (; i1 < change.oldStart; i1++, i2++) {
        hunk.edits.push_back({EditType::Equal, i1, i2});
      }
      for (std::size_t k = 0; k < change.oldCount; k++) {
        hunk.edits.push_back({EditType::Delete, change.oldStart + k, change.newStart});
      }
      for (std::size_t k = 0; k < change.newCount; k++) {
        hunk.edits.push_back({EditType::Insert, change.oldStart + change.oldCount, change.newStart + k});
      }
      i1 = change.oldStart + change.oldCount;
      i2 = change.newStart + change.newCount;
    }
    for (; i1 < end1; i1++, i2++) {
      hunk.edits.push_back({EditType::Equal, i1, i2});
    }

    hunks.push_back(std::move(hunk));
    index = last + 1;
  }
  return hunks;
}

std::vector<Hunk> buildHunks(const std::vector<std::string>& oldLines, const std::vector<std::string>& newLines,
                             const DiffOptions& options) {
  return buildHunks(diffLines(oldLines, newLines, options), oldLines, newLines, options);
}

std::string formatRange(std::size_t start, std::size_t count) {
  std::string range = std::to_string(count == 0 ? start : start + 1);
  if (count != 1) {
    range += "," + std::to_string(count);
  }
  return range;
}

std::string formatHunkHeader(const Hunk& hunk) {
  std::string header = "@@ -" + formatRange(hunk.oldStart, hunk.oldCount) + " +" +
                       formatRange(hunk.newStart, hunk.newCount) + " @@";
  if (!hunk.functionName.empty()) {
    header += " " + hunk.functionName;
  }
  return header;
}

std::string formatLine(char prefix, std::string_view line) {
  std::string out(1, prefix);
  out += line;
  if (!hasNewline(line)) {
    out += "\n\\ No newline at end of file\n";
  }
  return out;
}

std::string formatHunks(const std::vector<Hunk>& hunks, const std::vector<std::string>& oldLines,
                        const std::vector<std::string>& newLines) {
  std::string out;
  for (const auto& hunk : hunks) {
    out += formatHunkHeader(hunk) + "\n";
    for (const auto& edit : hunk.edits) {
      switch (edit.type) {
        case EditType::Equal:
          out += formatLine(' ', oldLines[edit.oldIndex]);
          break;
        case EditType::Delete:
          out += formatLine('-', oldLines[edit.oldIndex]);
          break;
        case EditType::Insert:
          out += formatLine('+', newLines[edit.newIndex]);
          break;
      }
    }
  }
  return out;
}

std::string unifiedDiff(std::string_view oldText, std::string_view newText, const DiffOptions& options) {
  auto oldLines = splitLines(oldText);
  auto newLines = splitLines(newText);
  return formatHunks(buildHunks(oldLines, newLines, options), oldLines, newLines);
}

}
