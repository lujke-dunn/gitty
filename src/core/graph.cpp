#include "core/graph.h"
#include "core/output.h"
#include <array>
#include <utility>

namespace {
  constexpr std::array<const char*, 12> kColumnColors = {
      ansi::kRed,     ansi::kGreen,     ansi::kYellow,     ansi::kBlue,     ansi::kMagenta,     ansi::kCyan,
      ansi::kBoldRed, ansi::kBoldGreen, ansi::kBoldYellow, ansi::kBoldBlue, ansi::kBoldMagenta, ansi::kBoldCyan};
  constexpr int kColumnColorsMax = static_cast<int>(kColumnColors.size());
  constexpr std::array<char, 3> kMergeChars = {'/', '|', '\\'};
}

CommitGraph::CommitGraph(InterestingPredicate interesting, bool color)
    : interesting(std::move(interesting)), useColor(color), defaultColumnColor(kColumnColorsMax - 1) {}

void CommitGraph::setState(State next) {
  prevState = state;
  state = next;
}

void CommitGraph::writeColumn(Line& line, const Column& column, char c) const {
  bool colored = useColor && column.color < kColumnColorsMax;
  if (colored) line.text += kColumnColors[column.color];
  line.text += c;
  if (colored) line.text += ansi::kReset;
  line.width += 1;
}

void CommitGraph::addChars(Line& line, char c, int count) const {
  if (count <= 0) return;
  line.text.append(static_cast<size_t>(count), c);
  line.width += count;
}

void CommitGraph::padHorizontally(Line& line) const {
  if (line.width < width) addChars(line, ' ', width - line.width);
}

int CommitGraph::findNewColumn(const std::string& target) const {
  for (size_t i = 0; i < newColumns.size(); ++i) {
    if (newColumns[i].commit == target) return static_cast<int>(i);
  }
  return -1;
}

int CommitGraph::findCommitColor(const std::string& target) const {
  for (const auto& column : columns) {
    if (column.commit == target) return column.color;
  }
  return defaultColumnColor;
}

void CommitGraph::incrementColumnColor() {
  defaultColumnColor = (defaultColumnColor + 1) % kColumnColorsMax;
}

int CommitGraph::numDashedParents() const {
  return numParents + mergeLayout - 3;
}

int CommitGraph::numExpansionRows() const {
  return numDashedParents() * 2;
}

bool CommitGraph::needsPreCommitLine() const {
  return numParents >= 3 && commitIndex < static_cast<int>(columns.size()) - 1 && expansionRow < numExpansionRows();
}

bool CommitGraph::isMappingCorrect() const {
  for (int i = 0; i < mappingSize; ++i) {
    int target = mapping[i];
    if (target < 0) continue;
    if (target == i / 2) continue;
    return false;
  }
  return true;
}

void CommitGraph::insertIntoNewColumns(const std::string& target, int index) {
  int i = findNewColumn(target);
  int mappingIndex;
  if (i < 0) {
    i = static_cast<int>(newColumns.size());
    newColumns.push_back(Column{target, findCommitColor(target)});
  }

  if (numParents > 1 && index > -1 && mergeLayout == -1) {
    int dist = index - i;
    int shift = dist > 1 ? 2 * dist - 3 : 1;
    mergeLayout = dist > 0 ? 0 : 1;
    edgesAdded = numParents + mergeLayout - 2;
    mappingIndex = width + (mergeLayout - 1) * shift;
    width += 2 * mergeLayout;
  } else if (edgesAdded > 0 && width >= 2 && i == mapping[width - 2]) {
    mappingIndex = width - 2;
    edgesAdded = -1;
  } else {
    mappingIndex = width;
    width += 2;
  }
  mapping[mappingIndex] = i;
}

void CommitGraph::updateColumns() {
  std::swap(columns, newColumns);
  newColumns.clear();

  int numColumns = static_cast<int>(columns.size());
  int maxNewColumns = numColumns + numParents;
  mappingSize = 2 * maxNewColumns;
  mapping.assign(static_cast<size_t>(mappingSize) + 2, -1);
  if (oldMapping.size() < mapping.size()) oldMapping.resize(mapping.size(), -1);

  width = 0;
  prevEdgesAdded = edgesAdded;
  edgesAdded = 0;

  bool seenThis = false;
  bool isCommitInColumns = true;
  for (int i = 0; i <= numColumns; ++i) {
    std::string columnCommit;
    if (i == numColumns) {
      if (seenThis) break;
      isCommitInColumns = false;
      columnCommit = commit;
    } else {
      columnCommit = columns[i].commit;
    }

    if (columnCommit == commit) {
      seenThis = true;
      commitIndex = i;
      mergeLayout = -1;
      for (const auto& parent : parents) {
        if (numParents > 1 || !isCommitInColumns) incrementColumnColor();
        insertIntoNewColumns(parent, i);
      }
      if (numParents == 0) width += 2;
    } else {
      insertIntoNewColumns(columnCommit, -1);
    }
  }

  while (mappingSize > 1 && mapping[mappingSize - 1] < 0) --mappingSize;
}

void CommitGraph::update(const std::string& next, const std::vector<std::string>& nextParents) {
  commit = next;
  parents.clear();
  for (const auto& parent : nextParents) {
    if (interesting && !interesting(parent)) continue;
    parents.push_back(parent);
  }
  numParents = static_cast<int>(parents.size());
  prevCommitIndex = commitIndex;
  updateColumns();
  expansionRow = 0;

  if (state != State::Padding) {
    state = State::Skip;
  } else if (needsPreCommitLine()) {
    state = State::PreCommit;
  } else {
    state = State::Commit;
  }
}

void CommitGraph::outputPaddingLine(Line& line) {
  for (const auto& column : newColumns) {
    writeColumn(line, column, '|');
    addChars(line, ' ', 1);
  }
}

void CommitGraph::outputSkipLine(Line& line) {
  line.text += "...";
  line.width += 3;
  if (needsPreCommitLine()) {
    setState(State::PreCommit);
  } else {
    setState(State::Commit);
  }
}

void CommitGraph::outputPreCommitLine(Line& line) {
  bool seenThis = false;
  for (int i = 0; i < static_cast<int>(columns.size()); ++i) {
    const Column& column = columns[i];
    if (column.commit == commit) {
      seenThis = true;
      writeColumn(line, column, '|');
      addChars(line, ' ', expansionRow);
    } else if (seenThis && expansionRow == 0) {
      if (prevState == State::PostMerge && prevCommitIndex < i) {
        writeColumn(line, column, '\\');
      } else {
        writeColumn(line, column, '|');
      }
    } else if (seenThis && expansionRow > 0) {
      writeColumn(line, column, '\\');
    } else {
      writeColumn(line, column, '|');
    }
    addChars(line, ' ', 1);
  }

  ++expansionRow;
  if (!needsPreCommitLine()) setState(State::Commit);
}

void CommitGraph::drawOctopusMerge(Line& line) {
  int dashedParents = numDashedParents();
  for (int i = 0; i < dashedParents; ++i) {
    int j = mapping[(commitIndex + i + 2) * 2];
    const Column& column = newColumns[j];
    writeColumn(line, column, '-');
    writeColumn(line, column, i == dashedParents - 1 ? '.' : '-');
  }
}

void CommitGraph::outputCommitLine(Line& line) {
  bool seenThis = false;
  int numColumns = static_cast<int>(columns.size());
  for (int i = 0; i <= numColumns; ++i) {
    std::string columnCommit;
    if (i == numColumns) {
      if (seenThis) break;
      columnCommit = commit;
    } else {
      columnCommit = columns[i].commit;
    }

    if (columnCommit == commit) {
      seenThis = true;
      line.text += '*';
      line.width += 1;
      if (numParents > 2) drawOctopusMerge(line);
    } else if (seenThis && edgesAdded > 1) {
      writeColumn(line, columns[i], '\\');
    } else if (seenThis && edgesAdded == 1) {
      if (prevState == State::PostMerge && prevEdgesAdded > 0 && prevCommitIndex < i) {
        writeColumn(line, columns[i], '\\');
      } else {
        writeColumn(line, columns[i], '|');
      }
    } else if (prevState == State::Collapsing && 2 * i + 1 < static_cast<int>(oldMapping.size()) &&
               oldMapping[2 * i + 1] == i && 2 * i < static_cast<int>(mapping.size()) && mapping[2 * i] < i) {
      writeColumn(line, columns[i], '/');
    } else {
      writeColumn(line, columns[i], '|');
    }
    addChars(line, ' ', 1);
  }

  if (numParents > 1) {
    setState(State::PostMerge);
  } else if (isMappingCorrect()) {
    setState(State::Padding);
  } else {
    setState(State::Collapsing);
  }
}

void CommitGraph::outputPostMergeLine(Line& line) {
  bool seenThis = false;
  const Column* parentColumn = nullptr;
  int numColumns = static_cast<int>(columns.size());
  const std::string& firstParent = parents.front();

  for (int i = 0; i <= numColumns; ++i) {
    std::string columnCommit;
    if (i == numColumns) {
      if (seenThis) break;
      columnCommit = commit;
    } else {
      columnCommit = columns[i].commit;
    }

    if (columnCommit == commit) {
      seenThis = true;
      int index = mergeLayout;
      for (int j = 0; j < numParents; ++j) {
        int parentColumnIndex = findNewColumn(parents[j]);
        char c = kMergeChars[index];
        writeColumn(line, newColumns[parentColumnIndex], c);
        if (index == 2) {
          if (edgesAdded > 0 || j < numParents - 1) addChars(line, ' ', 1);
        } else {
          ++index;
        }
      }
      if (edgesAdded == 0) addChars(line, ' ', 1);
    } else if (seenThis) {
      writeColumn(line, columns[i], edgesAdded > 0 ? '\\' : '|');
      addChars(line, ' ', 1);
    } else {
      writeColumn(line, columns[i], '|');
      if (mergeLayout != 0 || i != commitIndex - 1) {
        if (parentColumn) {
          writeColumn(line, *parentColumn, '_');
        } else {
          addChars(line, ' ', 1);
        }
      }
    }

    if (i < numColumns && columnCommit == firstParent) parentColumn = &columns[i];
  }

  if (isMappingCorrect()) {
    setState(State::Padding);
  } else {
    setState(State::Collapsing);
  }
}

void CommitGraph::outputCollapsingLine(Line& line) {
  bool usedHorizontal = false;
  int horizontalEdge = -1;
  int horizontalEdgeTarget = -1;

  std::swap(mapping, oldMapping);
  if (mapping.size() < oldMapping.size()) mapping.resize(oldMapping.size(), -1);
  for (int i = 0; i < mappingSize; ++i) mapping[i] = -1;

  for (int i = 0; i < mappingSize; ++i) {
    int target = oldMapping[i];
    if (target < 0) continue;

    if (target * 2 == i) {
      mapping[i] = target;
    } else if (mapping[i - 1] < 0) {
      mapping[i - 1] = target;
      if (horizontalEdge == -1) {
        horizontalEdge = i;
        horizontalEdgeTarget = target;
        for (int j = target * 2 + 3; j < i - 2; j += 2) mapping[j] = target;
      }
    } else if (mapping[i - 1] == target) {
    } else {
      mapping[i - 2] = target;
      if (horizontalEdge == -1) {
        horizontalEdgeTarget = target;
        horizontalEdge = i - 1;
        for (int j = target * 2 + 3; j < i - 2; j += 2) mapping[j] = target;
      }
    }
  }

  for (int i = 0; i < mappingSize; ++i) oldMapping[i] = mapping[i];

  if (mapping[mappingSize - 1] < 0) --mappingSize;

  for (int i = 0; i < mappingSize; ++i) {
    int target = mapping[i];
    if (target < 0) {
      addChars(line, ' ', 1);
    } else if (target * 2 == i) {
      writeColumn(line, newColumns[target], '|');
    } else if (target == horizontalEdgeTarget && i != horizontalEdge - 1) {
      if (i != target * 2 + 3) mapping[i] = -1;
      usedHorizontal = true;
      writeColumn(line, newColumns[target], '_');
    } else {
      if (usedHorizontal && i < horizontalEdge) mapping[i] = -1;
      writeColumn(line, newColumns[target], '/');
    }
  }

  if (isMappingCorrect()) setState(State::Padding);
}

std::string CommitGraph::nextLine(bool* shownCommitLine) {
  Line line;
  bool shown = false;
  if (commit.empty()) {
    if (shownCommitLine) *shownCommitLine = false;
    return "";
  }

  switch (state) {
    case State::Padding:
      outputPaddingLine(line);
      break;
    case State::Skip:
      outputSkipLine(line);
      break;
    case State::PreCommit:
      outputPreCommitLine(line);
      break;
    case State::Commit:
      outputCommitLine(line);
      shown = true;
      break;
    case State::PostMerge:
      outputPostMergeLine(line);
      break;
    case State::Collapsing:
      outputCollapsingLine(line);
      break;
  }

  padHorizontally(line);
  if (shownCommitLine) *shownCommitLine = shown;
  return line.text;
}

std::string CommitGraph::paddingLine() {
  if (state != State::Commit) return nextLine();

  Line line;
  for (const auto& column : columns) {
    writeColumn(line, column, '|');
    if (column.commit == commit && numParents > 2) {
      addChars(line, ' ', (numParents - 2) * 2);
    } else {
      addChars(line, ' ', 1);
    }
  }
  padHorizontally(line);
  prevState = State::Padding;
  return line.text;
}
