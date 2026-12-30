#ifndef ADD_COMMAND_H
#define ADD_COMMAND_H

#include "commands/command.h"
#include <string>
#include <vector>

class AddCommand : public Command {
  private:
    bool all;
    bool update;
    bool force;
    bool dryRun;
    bool verbose;

  public:
    AddCommand();
    int execute() override;
};

#endif
