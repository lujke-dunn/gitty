#ifndef STATUS_COMMAND_H
#define STATUS_COMMAND_H

#include "commands/command.h"
#include <map>
#include <string>
#include <vector>

class StatusCommand : public Command {
  public:
    struct Change {
      char staged = ' ';
      char unstaged = ' ';
    };

  private:
    bool shortFormat;
    bool porcelain;
    bool porcelainV1;
    bool showBranch;
    bool showIgnored;
    bool untrackedNo;
    bool untrackedNormal;
    bool untrackedAll;
    bool untrackedFilesAll;

    std::string displayPath(const std::string& path, const std::string& prefix, bool quoteSpaces) const;

  public:
    StatusCommand();
    int execute() override;
};

#endif
