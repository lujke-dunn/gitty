#include "commands/log_command.h"
#include "core/database.h"
#include "core/object_parser.h"
#include "core/refs.h"
#include <ctime>
#include <iostream>
#include <sstream>

namespace {
  long timezoneOffsetSeconds(const std::string& timezone) {
    if (timezone.size() != 5 || (timezone[0] != '+' && timezone[0] != '-')) {
      return 0;
    }
    long hours = std::stol(timezone.substr(1, 2));
    long minutes = std::stol(timezone.substr(3, 2));
    long offset = hours * 3600 + minutes * 60;
    return timezone[0] == '-' ? -offset : offset;
  }
}

LogCommand::LogCommand() {}

std::string LogCommand::formatDate(const Signature& signature) {
  time_t shifted = static_cast<time_t>(signature.timestamp + timezoneOffsetSeconds(signature.timezone));
  std::tm parts{};
  gmtime_r(&shifted, &parts);

  char buffer[80];
  strftime(buffer, sizeof(buffer), "%a %b %e %H:%M:%S %Y", &parts);
  std::string formatted = buffer;
  size_t doubleSpace = formatted.find("  ");
  if (doubleSpace != std::string::npos) {
    formatted.erase(doubleSpace, 1);
  }
  return formatted + " " + signature.timezone;
}

void LogCommand::printCommit(const std::string& commitSha, const CommitData& commit) {
  Signature author = parseSignature(commit.author);

  std::cout << "commit " << commitSha << std::endl;
  if (commit.parents.size() > 1) {
    std::cout << "Merge:";
    for (const auto& parent : commit.parents) {
      std::cout << " " << parent.substr(0, 7);
    }
    std::cout << std::endl;
  }
  std::cout << "Author: " << author.name << " <" << author.email << ">" << std::endl;
  std::cout << "Date:   " << formatDate(author) << std::endl;
  std::cout << std::endl;

  std::istringstream messageStream(commit.message);
  std::string messageLine;
  while (std::getline(messageStream, messageLine)) {
    std::cout << "    " << messageLine << std::endl;
  }
  std::cout << std::endl;
}

int LogCommand::execute() {
  Refs refs(gitPath);
  std::string currentCommit = refs.getHeadCommit();

  if (currentCommit.empty()) {
    std::string branch = refs.getCurrentBranch();
    std::cerr << "fatal: your current branch '" << branch << "' does not have any commits yet" << std::endl;
    return 128;
  }

  try {
    Database database(dbPath);
    while (!currentCommit.empty()) {
      CommitData commit = parseCommit(database.readTyped(currentCommit, "commit").content);
      printCommit(currentCommit, commit);
      currentCommit = commit.parents.empty() ? "" : commit.parents.front();
    }
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << std::endl;
    return 1;
  }
}
