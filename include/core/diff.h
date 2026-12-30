#ifndef DIFF_H
#define DIFF_H

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace diff {

constexpr std::size_t kDefaultContext = 3;
constexpr std::size_t kBinaryProbeLength = 8000;

struct DiffOptions {
  std::size_t context = kDefaultContext;
  bool indentHeuristic = true;
  bool minimal = false;
  bool functionNames = true;
};

enum class EditType { Equal, Delete, Insert };

struct Edit {
  EditType type;
  std::size_t oldIndex;
  std::size_t newIndex;
};

struct Change {
  std::size_t oldStart;
  std::size_t oldCount;
  std::size_t newStart;
  std::size_t newCount;
};

struct Hunk {
  std::size_t oldStart;
  std::size_t oldCount;
  std::size_t newStart;
  std::size_t newCount;
  std::string functionName;
  std::vector<Edit> edits;
};

std::vector<std::string> splitLines(std::string_view text);
bool isBinary(std::string_view content);
bool hasNewline(std::string_view line);

std::vector<Change> diffLines(const std::vector<std::string>& oldLines, const std::vector<std::string>& newLines,
                              const DiffOptions& options = {});
std::vector<Edit> editScript(const std::vector<std::string>& oldLines, const std::vector<std::string>& newLines,
                             const DiffOptions& options = {});
std::vector<Edit> editScript(const std::vector<Change>& changes, std::size_t oldSize, std::size_t newSize);

std::vector<Hunk> buildHunks(const std::vector<Change>& changes, const std::vector<std::string>& oldLines,
                             const std::vector<std::string>& newLines, const DiffOptions& options = {});
std::vector<Hunk> buildHunks(const std::vector<std::string>& oldLines, const std::vector<std::string>& newLines,
                             const DiffOptions& options = {});

std::string formatRange(std::size_t start, std::size_t count);
std::string formatHunkHeader(const Hunk& hunk);
std::string formatLine(char prefix, std::string_view line);
std::string formatHunks(const std::vector<Hunk>& hunks, const std::vector<std::string>& oldLines,
                        const std::vector<std::string>& newLines);
std::string unifiedDiff(std::string_view oldText, std::string_view newText, const DiffOptions& options = {});

}

#endif
