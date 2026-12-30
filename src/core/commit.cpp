#include "core/commit.h"
#include <sstream>

namespace {
  std::string rtrim(const std::string& text) {
    size_t end = text.find_last_not_of(" \t\r\n\v\f");
    return end == std::string::npos ? "" : text.substr(0, end + 1);
  }

  std::string ltrim(const std::string& text) {
    size_t start = text.find_first_not_of(" \t\r\n\v\f");
    return start == std::string::npos ? "" : text.substr(start);
  }
}

Commit::Commit(const std::string& tree, const std::vector<std::string>& parents, const Author& auth, const Author& commit,
               const std::string& msg)
  : treeOid(tree), parentOids(parents), author(auth), committer(commit), message(msg) {}

Commit::Commit(const std::string& tree, const std::vector<std::string>& parents, const Author& auth, const std::string& msg)
  : Commit(tree, parents, auth, auth, msg) {}

std::string Commit::getType() const {
  return "commit";
}

std::string Commit::getContent() const {
  std::ostringstream oss;
  oss << "tree " << treeOid << "\n";
  for (const auto& parent : parentOids) {
    oss << "parent " << parent << "\n";
  }
  oss << "author " << author.toString() << "\n";
  oss << "committer " << committer.toString() << "\n";
  oss << "\n";
  oss << message;
  if (!message.empty() && message.back() != '\n') {
    oss << "\n";
  }
  return oss.str();
}

std::string Commit::toString() const {
  std::ostringstream oss;
  oss << "commit " << getOid() << "\n";
  oss << "tree " << treeOid << "\n";
  for (const auto& parent : parentOids) {
    oss << "parent " << parent << "\n";
  }
  oss << "author " << author.toString() << "\n";
  oss << "committer " << committer.toString() << "\n";
  oss << "\n" << message;
  return oss.str();
}

std::string commitSubject(const std::string& message) {
  std::istringstream stream(message);
  std::string line;
  std::string subject;
  bool started = false;
  while (std::getline(stream, line)) {
    std::string trimmed = rtrim(line);
    if (ltrim(trimmed).empty()) {
      if (started) {
        break;
      }
      continue;
    }
    if (started) {
      subject += " ";
      trimmed = ltrim(trimmed);
    }
    subject += trimmed;
    started = true;
  }
  return subject;
}

std::string cleanupMessage(const std::string& message, bool stripComments, char commentChar) {
  std::istringstream stream(message);
  std::string line;
  std::string result;
  size_t pendingBlankLines = 0;
  while (std::getline(stream, line)) {
    if (stripComments && !line.empty() && line[0] == commentChar) {
      continue;
    }
    std::string trimmed = rtrim(line);
    if (trimmed.empty()) {
      pendingBlankLines++;
      continue;
    }
    if (pendingBlankLines > 0 && !result.empty()) {
      result += "\n";
    }
    pendingBlankLines = 0;
    result += trimmed + "\n";
  }
  return result;
}
