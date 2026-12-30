#ifndef GRAPH_H
#define GRAPH_H

#include <functional>
#include <string>
#include <vector>

class CommitGraph {
  public:
    using InterestingPredicate = std::function<bool(const std::string&)>;

    CommitGraph(InterestingPredicate interesting, bool color);

    void update(const std::string& commit, const std::vector<std::string>& parents);
    std::string nextLine(bool* shownCommitLine = nullptr);
    std::string paddingLine();
    bool isCommitFinished() const { return state == State::Padding; }
    bool hasCommit() const { return !commit.empty(); }

  private:
    enum class State { Padding, Skip, PreCommit, Commit, PostMerge, Collapsing };

    struct Column {
      std::string commit;
      int color = 0;
    };

    struct Line {
      std::string text;
      int width = 0;
    };

    InterestingPredicate interesting;
    bool useColor;

    std::string commit;
    std::vector<std::string> parents;
    int numParents = 0;
    int width = 0;
    int expansionRow = 0;
    State state = State::Padding;
    State prevState = State::Padding;
    int commitIndex = 0;
    int prevCommitIndex = 0;
    int mergeLayout = 0;
    int edgesAdded = 0;
    int prevEdgesAdded = 0;
    std::vector<Column> columns;
    std::vector<Column> newColumns;
    std::vector<int> mapping;
    std::vector<int> oldMapping;
    int mappingSize = 0;
    int defaultColumnColor;

    void setState(State next);
    void updateColumns();
    void insertIntoNewColumns(const std::string& commit, int index);
    int findNewColumn(const std::string& commit) const;
    int findCommitColor(const std::string& commit) const;
    void incrementColumnColor();
    bool needsPreCommitLine() const;
    bool isMappingCorrect() const;
    int numDashedParents() const;
    int numExpansionRows() const;

    void writeColumn(Line& line, const Column& column, char c) const;
    void addChars(Line& line, char c, int count) const;
    void padHorizontally(Line& line) const;

    void outputPaddingLine(Line& line);
    void outputSkipLine(Line& line);
    void outputPreCommitLine(Line& line);
    void outputCommitLine(Line& line);
    void outputPostMergeLine(Line& line);
    void outputCollapsingLine(Line& line);
    void drawOctopusMerge(Line& line);
};

#endif
