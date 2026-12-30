#include "commands/commit_command.h"
#include "commands/command_option.h"
#include "core/author.h"
#include "core/commit.h"
#include "core/database.h"
#include "core/entry.h"
#include "core/index.h"
#include "core/refs.h"
#include "core/tree.h"
#include "core/tree_builder.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

namespace fs = std::filesystem;

namespace {
  constexpr const char* kEditorTemplate =
      "\n"
      "# Please enter the commit message for your changes. Lines starting\n"
      "# with '#' will be ignored, and an empty message aborts the commit.\n";

  std::string trimBlanks(const std::string& text) {
    size_t start = text.find_first_not_of(" \t");
    if (start == std::string::npos) {
      return "";
    }
    size_t end = text.find_last_not_of(" \t");
    return text.substr(start, end - start + 1);
  }

  std::string stripTrailingWhitespace(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == ' ' || text.back() == '\t')) {
      text.pop_back();
    }
    return text;
  }

  std::string firstLine(const std::string& message) {
    return message.substr(0, message.find('\n'));
  }
}

CommitCommand::CommitCommand() {
  addOption(std::make_unique<StringOption>(
    "-m", "--message", &message, "Commit message"
  ));

  addOption(std::make_unique<StringOption>(
    "", "--author", &authorOverride, "Override author (format: \"Name <email>\")"
  ));
}

std::string CommitCommand::getMessageFromEditor() {
  fs::path commitMsgFile = gitPath / "COMMIT_EDITMSG";
  {
    std::ofstream msgFile(commitMsgFile);
    msgFile << kEditorTemplate;
  }

  std::string command = getEditor() + " \"" + commitMsgFile.string() + "\"";
  if (system(command.c_str()) != 0) {
    throw std::runtime_error("there was a problem with the editor '" + getEditor() + "'");
  }

  std::ifstream readFile(commitMsgFile);
  std::string msg;
  std::string line;
  while (std::getline(readFile, line)) {
    if (!line.empty() && line[0] == '#') continue;
    msg += line + "\n";
  }
  return stripTrailingWhitespace(msg);
}

Author CommitCommand::getAuthor() {
  if (!authorOverride.empty()) {
    size_t start = authorOverride.find('<');
    size_t end = authorOverride.find('>', start == std::string::npos ? 0 : start);
    if (start == std::string::npos || end == std::string::npos) {
      throw std::runtime_error("--author '" + authorOverride + "' is not 'Name <email>' and matches no existing author");
    }
    std::string name = trimBlanks(authorOverride.substr(0, start));
    std::string email = trimBlanks(authorOverride.substr(start + 1, end - start - 1));
    return Author(name, email);
  }

  std::string name = getConfigValue("user", "name");
  std::string email = getConfigValue("user", "email");
  if (name.empty() || email.empty()) {
    throw std::runtime_error("please configure user.name and user.email");
  }
  return Author(name, email);
}

std::string CommitCommand::getParentCommit() {
  return Refs(gitPath).getHeadCommit();
}

std::string CommitCommand::describeHead() {
  Refs refs(gitPath);
  return refs.isDetachedHead() ? "detached HEAD" : refs.getCurrentBranch();
}

void CommitCommand::updateHead(const std::string& commitOid) {
  Refs(gitPath).advanceHead(commitOid);
}

std::string CommitCommand::writeTree(const std::map<std::string, IndexEntry>& stagedEntries) {
  std::vector<Entry> entries;
  entries.reserve(stagedEntries.size());
  for (const auto& [path, indexEntry] : stagedEntries) {
    entries.emplace_back(indexEntry.path, indexEntry.oid, indexEntry.mode);
  }

  Database database(dbPath);
  std::unique_ptr<Tree> root = TreeBuilder().build(entries);
  root->traverse([&](Tree& tree) { database.store(tree); });
  return root->getOid();
}

int CommitCommand::execute() {
  std::string commitMessage = message.empty() ? getMessageFromEditor() : message;
  if (commitMessage.empty()) {
    std::cerr << "Aborting commit due to empty commit message." << std::endl;
    return 1;
  }

  Index index(gitPath);
  const auto& stagedEntries = index.getEntries();
  if (stagedEntries.empty()) {
    std::cerr << "nothing to commit (use \"git add\" to track files)" << std::endl;
    return 1;
  }

  std::string treeOid = writeTree(stagedEntries);
  std::string parent = getParentCommit();
  Author author = getAuthor();

  Commit commit(treeOid, parent, author, commitMessage);
  Database(dbPath).store(commit);
  updateHead(commit.getOid());

  std::cout << "[" << describeHead();
  if (parent.empty()) {
    std::cout << " (root-commit)";
  }
  std::cout << " " << commit.getOid().substr(0, 7) << "] " << firstLine(commitMessage) << std::endl;
  return 0;
}
