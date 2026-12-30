#ifndef DIFF_COMMAND
#define DIFF_COMMAND

#include "command.h"
#include <map>
#include <string>
#include <vector>

class DiffCommand : public Command {
private:

    struct Edit {
        enum Type { INSERT, DELETE, EQUAL };
        Type        type;
        std::string line;
        int         oldLine;
        int         newLine;
    };

    struct Hunk {
        int oldStart;
        int oldCount;
        int newStart;
        int newCount;
        std::vector<Edit> edits;
    };

    std::vector<Hunk> groupIntoHunks(const std::vector<Edit>& edits, int contextLines = 3);

    struct DiffResult {
        int editDistance;
        std::map<int, std::map<int, int>> editDistanceHistory;
    };

    DiffResult myersCore(const std::vector<std::string>& oldLines, std::vector<std::string>& newLines);

    std::vector<Edit> myersDiff(const std::vector<std::string> &oldLines, std::vector<std::string> &newLines);

    std::vector<Edit> characterDiff(const std::vector<std::string>& oldStr, const std::vector<std::string>& newStr);

    void printUnifiedDiff(const std::vector<Edit>& edits, const std::string& indexFileName, const std::string& workspaceFileName);

    void recordEditOperation(std::vector<Edit>& edits, int& currentOldIndex, int& currentNewIndex, int previousOldIndex, const std::vector<std::string>& oldLines, const std::vector<std::string>& newLines);

    void recordMatchingLines(std::vector<Edit>& edits, int& currentOldIndex, int& currentNewIndex, int targetOldIndex, int targetNewIndex, const std::vector<std::string>& oldLines);

public:
    DiffCommand();
    int execute() override;

};

#endif
