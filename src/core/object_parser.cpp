#include "core/object_parser.h"
#include "core/object_util.h"
#include <functional>
#include <stdexcept>

namespace {
  struct HeaderLine {
    std::string key;
    std::string value;
  };

  int parseOctalMode(const std::string& mode) {
    if (mode.empty() || mode.find_first_not_of("01234567") != std::string::npos) {
      throw std::runtime_error("malformed tree entry mode: " + mode);
    }
    return std::stoi(mode, nullptr, 8);
  }

  void forEachHeader(const std::string& content, std::string& message,
                     const std::function<void(const HeaderLine&)>& visit) {
    size_t pos = 0;
    while (pos < content.size()) {
      size_t end = content.find('\n', pos);
      if (end == std::string::npos) {
        end = content.size();
      }
      if (end == pos) {
        message = content.substr(pos + 1);
        return;
      }
      std::string line = content.substr(pos, end - pos);
      pos = end + 1;
      if (line[0] == ' ') {
        continue;
      }
      size_t space = line.find(' ');
      if (space == std::string::npos) {
        visit({line, ""});
      } else {
        visit({line.substr(0, space), line.substr(space + 1)});
      }
    }
    message.clear();
  }
}

std::vector<TreeEntry> parseTree(const std::string& content) {
  std::vector<TreeEntry> entries;
  size_t pos = 0;
  while (pos < content.size()) {
    size_t space = content.find(' ', pos);
    if (space == std::string::npos) {
      throw std::runtime_error("malformed tree: missing mode separator");
    }
    size_t nul = content.find('\0', space + 1);
    if (nul == std::string::npos) {
      throw std::runtime_error("malformed tree: missing name terminator");
    }
    if (nul + 1 + ObjectUtils::kRawOidLength > content.size()) {
      throw std::runtime_error("malformed tree: truncated object id");
    }

    TreeEntry entry;
    entry.mode = parseOctalMode(content.substr(pos, space - pos));
    entry.name = content.substr(space + 1, nul - space - 1);
    entry.oid = ObjectUtils::toHex(content.substr(nul + 1, ObjectUtils::kRawOidLength));
    entries.push_back(std::move(entry));

    pos = nul + 1 + ObjectUtils::kRawOidLength;
  }
  return entries;
}

CommitData parseCommit(const std::string& content) {
  CommitData commit;
  forEachHeader(content, commit.message, [&](const HeaderLine& header) {
    if (header.key == "tree") {
      commit.tree = header.value;
    } else if (header.key == "parent") {
      commit.parents.push_back(header.value);
    } else if (header.key == "author") {
      commit.author = header.value;
    } else if (header.key == "committer") {
      commit.committer = header.value;
    }
  });
  if (!ObjectUtils::isFullOid(commit.tree)) {
    throw std::runtime_error("malformed commit: missing tree");
  }
  return commit;
}

TagData parseTag(const std::string& content) {
  TagData tag;
  forEachHeader(content, tag.message, [&](const HeaderLine& header) {
    if (header.key == "object") {
      tag.object = header.value;
    } else if (header.key == "type") {
      tag.type = header.value;
    } else if (header.key == "tag") {
      tag.tag = header.value;
    } else if (header.key == "tagger") {
      tag.tagger = header.value;
    }
  });
  if (!ObjectUtils::isFullOid(tag.object)) {
    throw std::runtime_error("malformed tag: missing object");
  }
  return tag;
}

Signature parseSignature(const std::string& signatureLine) {
  size_t emailStart = signatureLine.find('<');
  size_t emailEnd = signatureLine.find('>', emailStart);
  if (emailStart == std::string::npos || emailEnd == std::string::npos) {
    throw std::runtime_error("malformed signature: " + signatureLine);
  }

  Signature signature;
  signature.name = signatureLine.substr(0, emailStart);
  while (!signature.name.empty() && signature.name.back() == ' ') {
    signature.name.pop_back();
  }
  signature.email = signatureLine.substr(emailStart + 1, emailEnd - emailStart - 1);
  signature.timestamp = 0;

  std::string rest = signatureLine.substr(emailEnd + 1);
  size_t timestampStart = rest.find_first_not_of(' ');
  if (timestampStart == std::string::npos) {
    return signature;
  }
  size_t timestampEnd = rest.find(' ', timestampStart);
  signature.timestamp = std::stoll(rest.substr(timestampStart, timestampEnd - timestampStart));
  if (timestampEnd != std::string::npos) {
    signature.timezone = rest.substr(timestampEnd + 1);
  }
  return signature;
}
