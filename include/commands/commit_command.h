#ifndef COMMIT_COMMAND_H
#define COMMIT_COMMAND_H

#include "commands/command.h"
#include "core/author.h"
#include "core/database.h"
#include "core/index.h"
#include "core/object_parser.h"
#include <optional>
#include <string>
#include <vector>

class CommitCommand : public Command {
  private:
    struct FileChange {
      std::string label;
      std::string path;
    };

    struct WorkingState {
      std::vector<FileChange> staged;
      std::vector<FileChange> unstaged;
      std::vector<std::string> untracked;
    };

    std::vector<std::string> messages;
    std::string messageFile;
    std::string authorOverride;
    std::string dateOverride;
    bool stageAll;
    bool amend;
    bool allowEmpty;
    bool allowEmptyMessage;
    bool quiet;
    bool resetAuthor;

    char commentChar(const std::string& existingMessage) const;
    std::string displayPath(const std::string& repoPath) const;
    std::string headDescription() const;
    WorkingState collectState(const Index& index, const std::string& baseTreeOid) const;
    void printStatus(const WorkingState& state, bool initial, bool amending) const;
    std::string editorTemplate(const WorkingState& state, bool initial, const Author& author, const Identity& committer,
                               bool showDate, char comment) const;
    std::string runEditor(const std::string& initialContent);
    std::string readMessageFile() const;
    std::string findAuthorByNickname(const Database& database) const;
    Author resolveAuthor(const Database& database, const std::optional<CommitData>& headCommit) const;
    void stageTrackedChanges(Database& database);
    std::string writeTree(Database& database, const Index& index) const;
    void printSummary(const Database& database, const std::string& oid, const std::string& treeOid,
                      const std::vector<std::string>& parents, const std::string& message, const Author& author,
                      const Identity& committer, bool showDate) const;

  public:
    CommitCommand();
    int execute() override;
};

#endif
