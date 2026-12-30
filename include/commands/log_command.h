#ifndef A_GIT_CLONE_LOG_COMMAND_H
#define A_GIT_CLONE_LOG_COMMAND_H

#include "command.h"
#include "core/object_parser.h"
#include <string>

class LogCommand : public Command {
  private:
    void printCommit(const std::string& commitSha, const CommitData& commit);
    std::string formatDate(const Signature& signature);

  public:
    LogCommand();
    int execute() override;
};

#endif
