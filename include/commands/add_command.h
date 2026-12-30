#ifndef ADD_COMMAND_H
#define ADD_COMMAND_H

#include "commands/command.h"
#include "core/index.h"
#include <string>
#include <vector>

class AddCommand : public Command {
  private:
    struct Selection {
      std::vector<std::string> toStage;
      std::vector<std::string> toRemove;
    };

    Selection select(const std::string& pathspec, const std::vector<std::string>& workspaceFiles, const Index& index) const;

  public:
    AddCommand();
    int execute() override;
};

#endif
