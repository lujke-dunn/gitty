#ifndef BRANCH_COMMAND_H
#define BRANCH_COMMAND_H

#include "commands/command.h"
#include "core/refs.h"
#include <string>
#include <vector>

class BranchCommand : public Command {
  private:
    bool deleteFlag;
    bool forceDeleteFlag;
    bool moveFlag;
    bool forceMoveFlag;
    bool copyFlag;
    bool forceCopyFlag;
    bool forceFlag;
    bool verboseFlag;
    bool listFlag;
    bool showCurrentFlag;
    bool allFlag;
    bool remotesFlag;
    bool quietFlag;

    int listBranches();
    int deleteBranches(bool force);
    int moveOrCopy(bool copy, bool force);
    int createBranch();
    int printUsage() const;
    bool isAncestor(const std::string& ancestor, const std::string& descendant) const;
    bool refSyntaxAdvice() const;
    void printInvalidName(const std::string& name) const;
    std::string worktreeInUseMessage(const std::string& verb, const std::string& name) const;

  public:
    BranchCommand();
    int execute() override;
};

#endif
