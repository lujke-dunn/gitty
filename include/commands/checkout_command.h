#ifndef CHECKOUT_COMMAND_H
#define CHECKOUT_COMMAND_H

#include "command.h"
#include <optional>
#include <string>
#include <vector>

class CheckoutCommand : public Command {
  private:
    struct SwitchTarget {
      std::string name;
      std::string commitOid;
      std::string branch;
    };

    std::string newBranch;
    std::string resetBranch;
    bool force;
    bool quiet;
    bool detach;
    bool sawSeparator;
    std::vector<std::string> separatorArgs;

    std::optional<std::string> expandPreviousBranch(const std::string& argument) const;
    bool isTreeish(const std::string& argument) const;
    std::string abbreviate(const std::string& oid) const;
    std::string describeCommit(const std::string& commitOid) const;
    SwitchTarget resolveSwitchTarget(const std::string& argument) const;

    int checkoutPaths(const std::optional<std::string>& revision, const std::vector<std::string>& pathspecs,
                      bool reportCount);
    bool mergeWorkingTree(const std::string& newCommit, bool skipMerge);
    int switchBranches(const SwitchTarget& target);
    int createBranchAndSwitch(const std::string& branchName, bool resetExisting,
                              const std::optional<std::string>& startPoint);
    void printDetachedAdvice(const std::string& name) const;
    void recordCheckout(const std::string& oldName, const std::string& oldCommit, const std::string& newName,
                        const std::string& newCommit) const;

  public:
    CheckoutCommand();
    int execute() override;
};

#endif
