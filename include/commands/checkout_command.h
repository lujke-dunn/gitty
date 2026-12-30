#ifndef CHECKOUT_COMMAND_H
#define CHECKOUT_COMMAND_H

#include "command.h"
#include "core/object_parser.h"
#include <map>
#include <string>

class CheckoutCommand : public Command {
  private:
    bool createBranch;

    void checkoutBranch(const std::string& branch);
    void checkoutCommit(const std::string& revision, const std::string& commitOid);
    void createAndCheckout(const std::string& branch);

    void updateWorkspace(const std::map<std::string, TreeEntry>& files);
    void updateIndex(const std::map<std::string, TreeEntry>& files);
    void switchTo(const std::string& commitOid);

  public:
    CheckoutCommand();
    int execute() override;
};

#endif
