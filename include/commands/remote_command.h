#ifndef REMOTE_COMMAND_H
#define REMOTE_COMMAND_H

#include "commands/command.h"
#include "core/remote.h"
#include <string>
#include <vector>

class RemoteCommand : public Command {
  private:
    bool verbose = false;

    void requireRemote(const std::string& name, bool withColon) const;
    void validateName(const std::string& name) const;

    int listRemotes();
    int addRemote(const std::vector<std::string>& arguments);
    int removeRemote(const std::vector<std::string>& arguments);
    int renameRemote(const std::vector<std::string>& arguments);
    int setUrl(const std::vector<std::string>& arguments);
    int getUrl(const std::vector<std::string>& arguments);
    int showRemote(const std::vector<std::string>& arguments);
    void showOne(const std::string& name);

  protected:
    bool stopsAtFirstPositional() const override { return true; }

  public:
    RemoteCommand();
    static std::vector<std::string> usageLines();
    int execute() override;
};

#endif
