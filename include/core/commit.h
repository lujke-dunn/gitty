#ifndef COMMIT_H
#define COMMIT_H

#include "core/author.h"
#include "core/git_object.h"
#include <string>
#include <vector>

class Commit : public GitObject {
  private:
    std::string treeOid;
    std::vector<std::string> parentOids;
    Author author;
    Author committer;
    std::string message;

  public:
    Commit(const std::string& tree, const std::vector<std::string>& parents, const Author& auth, const Author& commit,
           const std::string& msg);
    Commit(const std::string& tree, const std::vector<std::string>& parents, const Author& auth, const std::string& msg);

    std::string getType() const override;
    std::string getContent() const override;

    const std::string& getTreeOid() const { return treeOid; }
    const std::vector<std::string>& getParents() const { return parentOids; }
    bool isRoot() const { return parentOids.empty(); }
    bool isMerge() const { return parentOids.size() > 1; }
    const Author& getAuthor() const { return author; }
    const Author& getCommitter() const { return committer; }
    const std::string& getMessage() const { return message; }

    std::string toString() const;
};

std::string commitSubject(const std::string& message);
std::string cleanupMessage(const std::string& message, bool stripComments, char commentChar = '#');

#endif
