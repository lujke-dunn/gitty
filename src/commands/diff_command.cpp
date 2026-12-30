#include "commands/diff_command.h"
#include "core/index.h"
#include "core/object_util.h"
#include "core/refs.h"
#include "core/revision.h"
#include "core/tree_reader.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr int kRegularMode = 0100644;
constexpr int kExecutableMode = 0100755;
constexpr int kSymlinkMode = 0120000;
constexpr int kGitlinkMode = 0160000;
constexpr std::size_t kAbbrevLength = 7;
constexpr int kDefaultStatWidth = 80;

const char* const kZeroOid = "0000000000000000000000000000000000000000";
const char* const kMetaColor = "\033[1m";
const char* const kFragColor = "\033[36m";
const char* const kOldColor = "\033[31m";
const char* const kNewColor = "\033[32m";
const char* const kWhitespaceColor = "\033[41m";
const char* const kResetColor = "\033[m";

bool isSpace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

bool isBlankLine(std::string_view line) {
  return std::all_of(line.begin(), line.end(), isSpace);
}

std::string modeString(int mode) {
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "%06o", mode);
  return buffer;
}

std::string readFileBytes(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error("unable to read " + path.string());
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  return buffer.str();
}

std::size_t decimalWidth(std::size_t value) {
  std::size_t width = 1;
  while (value >= 10) {
    value /= 10;
    width++;
  }
  return width;
}

int countTrailingBlankLines(const std::string& content) {
  int count = 0;
  if (content.empty()) {
    return count;
  }
  long ptr = static_cast<long>(content.size()) - 1;
  if (content[ptr] == '\n') {
    ptr--;
  }
  while (0 < ptr) {
    long previousEol = ptr;
    while (0 <= previousEol && content[previousEol] != '\n') {
      previousEol--;
    }
    std::string_view line(content.data() + previousEol + 1, ptr - previousEol);
    if (!isBlankLine(line)) {
      break;
    }
    count++;
    ptr = previousEol - 1;
  }
  return count;
}

long countLines(const std::string& content) {
  long count = 0;
  bool completeLine = false;
  for (char c : content) {
    if (c == '\n') {
      count++;
      completeLine = true;
    } else {
      completeLine = false;
    }
  }
  if (!content.empty() && !completeLine) {
    count++;
  }
  return count;
}

int terminalColumns() {
  if (const char* columns = std::getenv("COLUMNS")) {
    int value = std::atoi(columns);
    if (value > 0) {
      return value;
    }
  }
  struct winsize size {};
  if (isatty(STDOUT_FILENO) && ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0) {
    return size.ws_col;
  }
  return kDefaultStatWidth;
}

std::string toLower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
  return text;
}

std::size_t parseContext(const std::string& value) {
  if (value.empty() || !std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c); })) {
    throw OptionError("expects a numerical value");
  }
  return static_cast<std::size_t>(std::stoul(value));
}

class PagerSession {
  private:
    FILE* pipe = nullptr;
    int savedStdout = -1;

  public:
    explicit PagerSession(const std::string& command) {
      if (command.empty() || command == "cat") {
        return;
      }
      setenv("LESS", "FRX", 0);
      setenv("LV", "-c", 0);
      std::cout.flush();
      std::fflush(stdout);
      pipe = popen(command.c_str(), "w");
      if (!pipe) {
        return;
      }
      savedStdout = dup(STDOUT_FILENO);
      dup2(fileno(pipe), STDOUT_FILENO);
    }

    ~PagerSession() {
      if (!pipe) {
        return;
      }
      std::cout.flush();
      std::fflush(stdout);
      dup2(savedStdout, STDOUT_FILENO);
      close(savedStdout);
      pclose(pipe);
    }

    PagerSession(const PagerSession&) = delete;
    PagerSession& operator=(const PagerSession&) = delete;
};

}

DiffCommand::DiffCommand() {
  auto setFormat = [this](OutputFormat value) {
    return [this, value](const std::optional<std::string>&) { format = value; };
  };
  auto setContext = [this](const std::optional<std::string>& value) {
    if (value) {
      diffOptions.context = parseContext(*value);
    }
  };
  addOption(std::make_unique<BoolOption>("", "--cached", &cached, "compare the index with a commit"));
  addOption(std::make_unique<BoolOption>("", "--staged", &cached, "synonym for --cached"));
  addOption(std::make_unique<CallbackOption>("-p", "--patch", "generate patch", ArgumentMode::None,
                                             setFormat(OutputFormat::Patch)));
  addOption(std::make_unique<CallbackOption>("-u", "", "synonym for -p", ArgumentMode::None,
                                             setFormat(OutputFormat::Patch)));
  addOption(std::make_unique<CallbackOption>("-U", "--unified", "generate diffs with <n> lines context",
                                             ArgumentMode::Optional, setContext, nullptr, "<n>"));
  addOption(std::make_unique<CallbackOption>("", "--stat", "output diffstat", ArgumentMode::None,
                                             setFormat(OutputFormat::Stat)));
  addOption(std::make_unique<CallbackOption>("", "--numstat", "machine friendly --stat", ArgumentMode::None,
                                             setFormat(OutputFormat::NumStat)));
  addOption(std::make_unique<CallbackOption>("", "--shortstat", "output only the last line of --stat",
                                             ArgumentMode::None, setFormat(OutputFormat::ShortStat)));
  addOption(std::make_unique<CallbackOption>("", "--name-only", "show only names of changed files",
                                             ArgumentMode::None, setFormat(OutputFormat::NameOnly)));
  addOption(std::make_unique<CallbackOption>("", "--name-status", "show only names and status of changed files",
                                             ArgumentMode::None, setFormat(OutputFormat::NameStatus)));
  addOption(std::make_unique<CallbackOption>("-q", "--quiet", "disable all output of the program", ArgumentMode::None,
                                             [this](const std::optional<std::string>&) {
                                               format = OutputFormat::Quiet;
                                               exitCode = true;
                                             }));
  addOption(std::make_unique<BoolOption>("", "--exit-code", &exitCode,
                                         "exit with 1 if there were differences, 0 otherwise"));
  addOption(std::make_unique<CallbackOption>(
      "", "--color", "show colored diff", ArgumentMode::Optional,
      [this](const std::optional<std::string>& value) {
        std::string when = toLower(value.value_or("always"));
        if (when == "always" || when == "true" || when == "yes" || when == "on") {
          colorMode = ColorMode::Always;
        } else if (when == "never" || when == "false" || when == "no" || when == "off") {
          colorMode = ColorMode::Never;
        } else if (when == "auto") {
          colorMode = ColorMode::Auto;
        } else {
          throw std::runtime_error("invalid color value: " + *value);
        }
      },
      [this] { colorMode = ColorMode::Never; }, "<when>"));
  addOption(std::make_unique<CallbackOption>("-M", "--find-renames", "detect renames", ArgumentMode::Optional,
                                             [this](const std::optional<std::string>&) { detectRenames = true; },
                                             nullptr, "<n>"));
  addOption(std::make_unique<CallbackOption>("", "--renames", "detect renames", ArgumentMode::None,
                                             [this](const std::optional<std::string>&) { detectRenames = true; },
                                             [this] { detectRenames = false; }));
  addOption(std::make_unique<CallbackOption>("", "--minimal", "produce the smallest possible diff",
                                             ArgumentMode::None,
                                             [this](const std::optional<std::string>&) { diffOptions.minimal = true; },
                                             [this] { diffOptions.minimal = false; }));
  addOption(std::make_unique<CallbackOption>(
      "", "--indent-heuristic", "heuristic to shift diff hunk boundaries for easy reading", ArgumentMode::None,
      [this](const std::optional<std::string>&) { diffOptions.indentHeuristic = true; },
      [this] { diffOptions.indentHeuristic = false; }));
}

std::vector<std::string> DiffCommand::pathspecs() const {
  std::vector<std::string> specs;
  for (const auto& path : pathArgs) {
    specs.push_back(toRepoRelative(path));
  }
  return specs;
}

bool DiffCommand::matchesPathspec(const std::string& path, const std::vector<std::string>& specs) const {
  if (specs.empty()) {
    return true;
  }
  for (const auto& spec : specs) {
    if (spec.empty() || path == spec) {
      return true;
    }
    if (path.size() > spec.size() && path.compare(0, spec.size(), spec) == 0 && path[spec.size()] == '/') {
      return true;
    }
  }
  return false;
}

void DiffCommand::classifyArguments() {
  RevisionResolver resolver(gitPath);
  auto resolves = [&](const std::string& revision) {
    if (revision.find("..") != std::string::npos) {
      auto dots = revision.find("..");
      std::string left = revision.substr(0, dots);
      std::string right = revision.substr(dots + 2);
      if (!right.empty() && right[0] == '.') {
        throw std::runtime_error("symmetric difference ranges (A...B) are not supported");
      }
      try {
        resolver.resolveTree(left.empty() ? "HEAD" : left);
        resolver.resolveTree(right.empty() ? "HEAD" : right);
        return true;
      } catch (const std::exception&) {
        return false;
      }
    }
    try {
      resolver.resolveTree(revision);
      return true;
    } catch (const std::exception&) {
      return false;
    }
  };

  std::vector<std::string> arguments = std::move(revisionArgs);
  revisionArgs.clear();
  std::vector<std::string> extraPaths;
  for (const auto& argument : arguments) {
    if (extraPaths.empty() && resolves(argument)) {
      if (!sawDashDash && fs::exists(fs::current_path() / argument)) {
        throw std::runtime_error("ambiguous argument '" + argument +
                                 "': both revision and filename\nUse '--' to separate paths from revisions, "
                                 "like this:\n'git <command> [<revision>...] -- [<file>...]'");
      }
      revisionArgs.push_back(argument);
      continue;
    }
    if (sawDashDash) {
      throw std::runtime_error("bad revision '" + argument + "'");
    }
    if (!fs::exists(fs::symlink_status(fs::current_path() / argument))) {
      throw std::runtime_error("ambiguous argument '" + argument +
                               "': unknown revision or path not in the working tree.\nUse '--' to separate paths "
                               "from revisions, like this:\n'git <command> [<revision>...] -- [<file>...]'");
    }
    extraPaths.push_back(argument);
  }
  pathArgs.insert(pathArgs.begin(), extraPaths.begin(), extraPaths.end());
}

std::map<std::string, TreeEntry> DiffCommand::readTree(const std::string& revision) const {
  RevisionResolver resolver(gitPath);
  return flattenTree(*database, resolver.resolveTree(revision));
}

std::map<std::string, DiffCommand::Side> DiffCommand::treeSides(const std::map<std::string, TreeEntry>& tree) const {
  std::map<std::string, Side> sides;
  for (const auto& [path, entry] : tree) {
    if (entry.isTree()) {
      continue;
    }
    Side side;
    side.present = true;
    side.oid = entry.oid;
    side.mode = entry.mode;
    sides[path] = side;
  }
  return sides;
}

std::map<std::string, DiffCommand::Side> DiffCommand::indexSides() const {
  std::map<std::string, Side> sides;
  Index index(gitPath);
  for (const auto& [path, entry] : index.getEntries()) {
    Side side;
    side.present = true;
    side.oid = entry.oid;
    side.mode = static_cast<int>(entry.mode);
    sides[path] = side;
  }
  return sides;
}

std::optional<DiffCommand::Side> DiffCommand::worktreeSide(const std::string& path, int indexMode) const {
  fs::path full = rootPath / path;
  struct stat info {};
  if (lstat(full.c_str(), &info) != 0) {
    return std::nullopt;
  }

  Side side;
  side.present = true;
  side.fromWorktree = true;
  side.worktreePath = path;
  if (S_ISLNK(info.st_mode)) {
    side.mode = kSymlinkMode;
  } else if (S_ISREG(info.st_mode)) {
    bool trustExecutable = config ? config->getBool("core.filemode").value_or(true) : true;
    if (!trustExecutable && (indexMode == kRegularMode || indexMode == kExecutableMode)) {
      side.mode = indexMode;
    } else {
      side.mode = (info.st_mode & S_IXUSR) ? kExecutableMode : kRegularMode;
    }
  } else {
    return std::nullopt;
  }
  side.oid = ObjectUtils::hashObject("blob", readContent(side));
  return side;
}

std::vector<DiffCommand::FilePair> DiffCommand::pairUp(const std::map<std::string, Side>& oldSides,
                                                       const std::map<std::string, Side>& newSides) const {
  std::vector<FilePair> pairs;
  std::set<std::string> paths;
  for (const auto& [path, side] : oldSides) {
    paths.insert(path);
  }
  for (const auto& [path, side] : newSides) {
    paths.insert(path);
  }

  for (const auto& path : paths) {
    FilePair pair;
    pair.oldPath = path;
    pair.newPath = path;
    if (auto it = oldSides.find(path); it != oldSides.end()) {
      pair.oldSide = it->second;
    }
    if (auto it = newSides.find(path); it != newSides.end()) {
      pair.newSide = it->second;
    }
    if (pair.oldSide.mode == kGitlinkMode || pair.newSide.mode == kGitlinkMode) {
      continue;
    }
    if (pair.oldSide.present && pair.newSide.present && pair.oldSide.oid == pair.newSide.oid &&
        pair.oldSide.mode == pair.newSide.mode) {
      continue;
    }
    if (pair.oldSide.present && pair.newSide.present &&
        ((pair.oldSide.mode == kSymlinkMode) != (pair.newSide.mode == kSymlinkMode))) {
      FilePair deletion = pair;
      deletion.newSide = Side{};
      FilePair addition = pair;
      addition.oldSide = Side{};
      pairs.push_back(deletion);
      pairs.push_back(addition);
      continue;
    }
    pairs.push_back(pair);
  }
  return pairs;
}

void DiffCommand::findExactRenames(std::vector<FilePair>& pairs) const {
  std::vector<std::size_t> deletions;
  std::vector<std::size_t> additions;
  for (std::size_t i = 0; i < pairs.size(); i++) {
    if (pairs[i].oldSide.present && !pairs[i].newSide.present) {
      deletions.push_back(i);
    } else if (!pairs[i].oldSide.present && pairs[i].newSide.present) {
      additions.push_back(i);
    }
  }
  if (deletions.empty() || additions.empty()) {
    return;
  }

  auto basename = [](const std::string& path) {
    auto slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
  };

  std::set<std::size_t> usedDeletions;
  for (std::size_t additionIndex : additions) {
    FilePair& addition = pairs[additionIndex];
    std::optional<std::size_t> match;
    for (std::size_t deletionIndex : deletions) {
      if (usedDeletions.count(deletionIndex)) {
        continue;
      }
      const FilePair& deletion = pairs[deletionIndex];
      if (deletion.oldSide.oid != addition.newSide.oid ||
          (deletion.oldSide.mode == kSymlinkMode) != (addition.newSide.mode == kSymlinkMode)) {
        continue;
      }
      if (!match || (basename(deletion.oldPath) == basename(addition.newPath) &&
                     basename(pairs[*match].oldPath) != basename(addition.newPath))) {
        match = deletionIndex;
      }
    }
    if (!match) {
      continue;
    }
    usedDeletions.insert(*match);
    addition.oldPath = pairs[*match].oldPath;
    addition.oldSide = pairs[*match].oldSide;
    addition.renamed = true;
  }

  std::vector<FilePair> remaining;
  for (std::size_t i = 0; i < pairs.size(); i++) {
    if (!usedDeletions.count(i)) {
      remaining.push_back(std::move(pairs[i]));
    }
  }
  pairs = std::move(remaining);
}

std::vector<DiffCommand::FilePair> DiffCommand::collectPairs() {
  classifyArguments();
  auto specs = pathspecs();

  auto filter = [&](std::map<std::string, Side> sides) {
    for (auto it = sides.begin(); it != sides.end();) {
      it = matchesPathspec(it->first, specs) ? std::next(it) : sides.erase(it);
    }
    return sides;
  };

  auto worktreeFor = [&](const std::map<std::string, Side>& index) {
    std::map<std::string, Side> sides;
    for (const auto& [path, side] : index) {
      if (side.mode == kGitlinkMode) {
        continue;
      }
      if (auto worktree = worktreeSide(path, side.mode)) {
        sides[path] = *worktree;
      }
    }
    return sides;
  };

  auto headOrEmpty = [&]() {
    if (Refs(gitPath).getHeadCommit().empty()) {
      return std::map<std::string, Side>{};
    }
    return treeSides(readTree("HEAD"));
  };

  std::vector<FilePair> pairs;
  bool renamesApply = false;
  if (revisionArgs.empty()) {
    if (cached) {
      pairs = pairUp(filter(headOrEmpty()), filter(indexSides()));
      renamesApply = true;
    } else {
      auto index = filter(indexSides());
      pairs = pairUp(index, worktreeFor(index));
    }
  } else if (revisionArgs.size() == 1 && revisionArgs[0].find("..") != std::string::npos) {
    const std::string& range = revisionArgs[0];
    auto dots = range.find("..");
    std::string left = range.substr(0, dots);
    std::string right = range.substr(dots + 2);
    pairs = pairUp(filter(treeSides(readTree(left.empty() ? "HEAD" : left))),
                   filter(treeSides(readTree(right.empty() ? "HEAD" : right))));
    renamesApply = true;
  } else if (revisionArgs.size() == 1) {
    auto tree = filter(treeSides(readTree(revisionArgs[0])));
    if (cached) {
      pairs = pairUp(tree, filter(indexSides()));
    } else {
      pairs = pairUp(tree, worktreeFor(filter(indexSides())));
    }
    renamesApply = true;
  } else if (revisionArgs.size() == 2) {
    pairs = pairUp(filter(treeSides(readTree(revisionArgs[0]))), filter(treeSides(readTree(revisionArgs[1]))));
    renamesApply = true;
  } else {
    throw std::runtime_error("usage: gitty diff [<options>] [<commit> [<commit>]] [--] [<path>...]");
  }

  if (renamesApply && detectRenames) {
    findExactRenames(pairs);
  }
  std::stable_sort(pairs.begin(), pairs.end(),
                   [](const FilePair& a, const FilePair& b) { return a.newPath < b.newPath; });
  return pairs;
}

std::string DiffCommand::readContent(const Side& side) const {
  if (!side.present) {
    return {};
  }
  if (side.fromWorktree) {
    fs::path full = rootPath / side.worktreePath;
    if (side.mode == kSymlinkMode) {
      return fs::read_symlink(full).string();
    }
    return readFileBytes(full);
  }
  return database->readTyped(side.oid, "blob").content;
}

DiffCommand::LoadedPair DiffCommand::load(const FilePair& pair) const {
  LoadedPair loaded;
  loaded.oldContent = readContent(pair.oldSide);
  loaded.newContent = readContent(pair.newSide);
  loaded.binary = diff::isBinary(loaded.oldContent) || diff::isBinary(loaded.newContent);
  if (loaded.binary) {
    loaded.deleted = loaded.oldContent.size();
    loaded.added = loaded.newContent.size();
    return loaded;
  }
  if (loaded.oldContent == loaded.newContent) {
    return loaded;
  }
  loaded.oldLines = diff::splitLines(loaded.oldContent);
  loaded.newLines = diff::splitLines(loaded.newContent);
  loaded.changes = diff::diffLines(loaded.oldLines, loaded.newLines, diffOptions);
  for (const auto& change : loaded.changes) {
    loaded.deleted += change.oldCount;
    loaded.added += change.newCount;
  }
  return loaded;
}

std::string DiffCommand::abbreviate(const std::string& oid) const {
  if (oid == kZeroOid) {
    return oid.substr(0, kAbbrevLength);
  }
  for (std::size_t length = kAbbrevLength; length < oid.size(); length++) {
    std::string prefix = oid.substr(0, length);
    auto matches = database->findOidsWithPrefix(prefix);
    matches.erase(oid);
    if (matches.empty()) {
      return prefix;
    }
  }
  return oid;
}

std::string DiffCommand::color(const char* code) const {
  return useColor ? code : "";
}

std::string DiffCommand::quotePath(const std::string& path) {
  bool needsQuoting = false;
  for (unsigned char c : path) {
    if (c < 0x20 || c == '"' || c == '\\' || c >= 0x7f) {
      needsQuoting = true;
      break;
    }
  }
  if (!needsQuoting) {
    return path;
  }

  std::string quoted = "\"";
  for (unsigned char c : path) {
    switch (c) {
      case '\a': quoted += "\\a"; break;
      case '\b': quoted += "\\b"; break;
      case '\t': quoted += "\\t"; break;
      case '\n': quoted += "\\n"; break;
      case '\v': quoted += "\\v"; break;
      case '\f': quoted += "\\f"; break;
      case '\r': quoted += "\\r"; break;
      case '"': quoted += "\\\""; break;
      case '\\': quoted += "\\\\"; break;
      default:
        if (c < 0x20 || c >= 0x7f) {
          char buffer[8];
          std::snprintf(buffer, sizeof(buffer), "\\%03o", c);
          quoted += buffer;
        } else {
          quoted += static_cast<char>(c);
        }
    }
  }
  return quoted + "\"";
}

std::string DiffCommand::renameDisplayName(const std::string& from, const std::string& to) {
  std::string quotedFrom = quotePath(from);
  std::string quotedTo = quotePath(to);
  if (quotedFrom != from || quotedTo != to) {
    return quotedFrom + " => " + quotedTo;
  }

  long lengthA = static_cast<long>(from.size());
  long lengthB = static_cast<long>(to.size());
  auto at = [](const std::string& text, long index) { return index < static_cast<long>(text.size()) ? text[index] : '\0'; };

  long prefix = 0;
  for (long i = 0; i < lengthA && i < lengthB && from[i] == to[i]; i++) {
    if (from[i] == '/') {
      prefix = i + 1;
    }
  }

  long suffix = 0;
  long adjust = prefix ? 1 : 0;
  long oldIndex = lengthA;
  long newIndex = lengthB;
  while (prefix - adjust <= oldIndex && prefix - adjust <= newIndex && at(from, oldIndex) == at(to, newIndex)) {
    if (at(from, oldIndex) == '/') {
      suffix = lengthA - oldIndex;
    }
    oldIndex--;
    newIndex--;
  }

  long middleA = std::max(0L, lengthA - prefix - suffix);
  long middleB = std::max(0L, lengthB - prefix - suffix);
  std::string name;
  if (prefix + suffix) {
    name += from.substr(0, prefix) + "{";
  }
  name += from.substr(prefix, middleA) + " => " + to.substr(prefix, middleB);
  if (prefix + suffix) {
    name += "}" + from.substr(lengthA - suffix);
  }
  return name;
}

void DiffCommand::writeAddedLine(std::ostream& out, const std::string& line) const {
  std::string_view text(line);
  bool trailingNewline = !text.empty() && text.back() == '\n';
  if (trailingNewline) {
    text.remove_suffix(1);
  }
  long length = static_cast<long>(text.size());

  long trailingWhitespace = -1;
  for (long i = length - 1; i >= 0; i--) {
    if (!isSpace(text[i])) {
      break;
    }
    trailingWhitespace = i;
  }
  if (trailingWhitespace == -1) {
    trailingWhitespace = length;
  }

  out << kNewColor << '+' << kResetColor;
  long written = 0;
  for (long i = 0; i < trailingWhitespace; i++) {
    if (text[i] == ' ') {
      continue;
    }
    if (text[i] != '\t') {
      break;
    }
    if (written < i) {
      out << kWhitespaceColor << text.substr(written, i - written) << kResetColor << text[i];
    } else {
      out << text.substr(written, i - written + 1);
    }
    written = i + 1;
  }

  if (trailingWhitespace - written > 0) {
    out << kNewColor << text.substr(written, trailingWhitespace - written) << kResetColor;
  }
  if (trailingWhitespace != length) {
    out << kWhitespaceColor << text.substr(trailingWhitespace) << kResetColor;
  }
  if (trailingNewline) {
    out << '\n';
  } else {
    out << "\n\\ No newline at end of file" << kResetColor << "\n";
  }
}

void DiffCommand::writeHunks(std::ostream& out, const LoadedPair& loaded) const {
  auto hunks = diff::buildHunks(loaded.changes, loaded.oldLines, loaded.newLines, diffOptions);

  long blankAtEofPre = 0;
  long blankAtEofPost = 0;
  if (useColor) {
    int trailingOld = countTrailingBlankLines(loaded.oldContent);
    int trailingNew = countTrailingBlankLines(loaded.newContent);
    if (trailingNew > trailingOld) {
      blankAtEofPre = countLines(loaded.oldContent) - trailingOld + 1;
      blankAtEofPost = countLines(loaded.newContent) - trailingNew + 1;
    }
  }

  auto emit = [&](const char* set, char sign, const std::string& line) {
    std::string_view text(line);
    bool newline = diff::hasNewline(text);
    std::string_view carriageReturn;
    if (newline) {
      text.remove_suffix(1);
      if (!text.empty() && text.back() == '\r') {
        text.remove_suffix(1);
        carriageReturn = "\r";
      }
    }
    out << color(set) << sign << text << color(kResetColor) << carriageReturn << '\n';
    if (!newline) {
      out << "\\ No newline at end of file" << color(kResetColor) << '\n';
    }
  };

  for (const auto& hunk : hunks) {
    std::string range = "@@ -" + diff::formatRange(hunk.oldStart, hunk.oldCount) + " +" +
                        diff::formatRange(hunk.newStart, hunk.newCount) + " @@";
    out << color(kFragColor) << range << color(kResetColor);
    if (!hunk.functionName.empty()) {
      out << " " << color(kResetColor) << hunk.functionName << color(kResetColor);
    }
    out << '\n';

    long lineInPre = static_cast<long>(hunk.oldCount ? hunk.oldStart + 1 : hunk.oldStart);
    long lineInPost = static_cast<long>(hunk.newCount ? hunk.newStart + 1 : hunk.newStart);
    for (const auto& edit : hunk.edits) {
      switch (edit.type) {
        case diff::EditType::Equal:
          lineInPre++;
          lineInPost++;
          emit("", ' ', loaded.oldLines[edit.oldIndex]);
          break;
        case diff::EditType::Delete:
          lineInPre++;
          emit(kOldColor, '-', loaded.oldLines[edit.oldIndex]);
          break;
        case diff::EditType::Insert: {
          lineInPost++;
          const std::string& line = loaded.newLines[edit.newIndex];
          if (!useColor) {
            emit("", '+', line);
          } else if (blankAtEofPre && blankAtEofPost && blankAtEofPre <= lineInPre &&
                     blankAtEofPost <= lineInPost && isBlankLine(line)) {
            emit(kWhitespaceColor, '+', line);
          } else {
            writeAddedLine(out, line);
          }
          break;
        }
      }
    }
  }
}

void DiffCommand::writePatch(std::ostream& out, const FilePair& pair) const {
  const std::string meta = color(kMetaColor);
  const std::string reset = color(kResetColor);
  std::string nameA = quotePath("a/" + pair.oldPath);
  std::string nameB = quotePath("b/" + pair.newPath);

  out << meta << "diff --git " << nameA << " " << nameB << reset << '\n';
  const Side& oldSide = pair.oldSide;
  const Side& newSide = pair.newSide;
  if (!oldSide.present) {
    out << meta << "new file mode " << modeString(newSide.mode) << reset << '\n';
  } else if (!newSide.present) {
    out << meta << "deleted file mode " << modeString(oldSide.mode) << reset << '\n';
  } else if (oldSide.mode != newSide.mode) {
    out << meta << "old mode " << modeString(oldSide.mode) << reset << '\n';
    out << meta << "new mode " << modeString(newSide.mode) << reset << '\n';
  }
  if (pair.renamed) {
    std::string similarity = "100";
    out << meta << "similarity index " << similarity << "%" << reset << '\n';
    out << meta << "rename from " << quotePath(pair.oldPath) << reset << '\n';
    out << meta << "rename to " << quotePath(pair.newPath) << reset << '\n';
  }

  std::string oldOid = oldSide.present ? oldSide.oid : kZeroOid;
  std::string newOid = newSide.present ? newSide.oid : kZeroOid;
  if (oldOid != newOid) {
    out << meta << "index " << abbreviate(oldOid) << ".." << abbreviate(newOid);
    if (oldSide.present && newSide.present && oldSide.mode == newSide.mode) {
      out << " " << modeString(oldSide.mode);
    }
    out << reset << '\n';
  }

  if (oldOid == newOid) {
    return;
  }
  LoadedPair loaded = load(pair);
  if (loaded.oldContent == loaded.newContent) {
    return;
  }

  std::string labelA = oldSide.present ? nameA : "/dev/null";
  std::string labelB = newSide.present ? nameB : "/dev/null";
  if (loaded.binary) {
    out << "Binary files " << labelA << " and " << labelB << " differ\n";
    return;
  }

  std::string tabA = labelA.find(' ') != std::string::npos ? "\t" : "";
  std::string tabB = labelB.find(' ') != std::string::npos ? "\t" : "";
  out << meta << "--- " << labelA << tabA << reset << '\n';
  out << meta << "+++ " << labelB << tabB << reset << '\n';
  writeHunks(out, loaded);
}

void DiffCommand::writeStat(std::ostream& out, const std::vector<FilePair>& pairs, bool withGraph) const {
  struct StatLine {
    std::string name;
    bool binary;
    std::size_t added;
    std::size_t deleted;
  };

  std::vector<StatLine> lines;
  std::size_t totalAdded = 0;
  std::size_t totalDeleted = 0;
  for (const auto& pair : pairs) {
    LoadedPair loaded = load(pair);
    StatLine line;
    line.name = pair.renamed ? renameDisplayName(pair.oldPath, pair.newPath) : quotePath(pair.newPath);
    line.binary = loaded.binary;
    line.added = loaded.added;
    line.deleted = loaded.deleted;
    if (!loaded.binary) {
      totalAdded += loaded.added;
      totalDeleted += loaded.deleted;
    }
    lines.push_back(line);
  }

  if (withGraph) {
    long maxLength = 0;
    long maxChange = 0;
    long numberWidth = 0;
    long binaryWidth = 0;
    for (const auto& line : lines) {
      maxLength = std::max(maxLength, static_cast<long>(line.name.size()));
      if (line.binary) {
        long width = 14 + static_cast<long>(decimalWidth(line.added) + decimalWidth(line.deleted));
        binaryWidth = std::max(binaryWidth, width);
        numberWidth = 3;
        continue;
      }
      maxChange = std::max(maxChange, static_cast<long>(line.added + line.deleted));
    }
    numberWidth = std::max(numberWidth, static_cast<long>(decimalWidth(maxChange)));

    long width = terminalColumns();
    if (width < 16 + 6 + numberWidth) {
      width = 16 + 6 + numberWidth;
    }
    long graphWidth = maxChange + 4 > binaryWidth ? maxChange : binaryWidth - 4;
    long nameWidth = maxLength;
    if (nameWidth + numberWidth + 6 + graphWidth > width) {
      if (graphWidth > width * 3 / 8 - numberWidth - 6) {
        graphWidth = width * 3 / 8 - numberWidth - 6;
        if (graphWidth < 6) {
          graphWidth = 6;
        }
      }
      if (nameWidth > width - numberWidth - 6 - graphWidth) {
        nameWidth = width - numberWidth - 6 - graphWidth;
      } else {
        graphWidth = width - numberWidth - 6 - nameWidth;
      }
    }

    auto scale = [&](long value) { return value ? 1 + (value * (graphWidth - 1) / maxChange) : 0; };

    for (const auto& line : lines) {
      std::string name = line.name;
      std::string prefix;
      long length = nameWidth;
      if (nameWidth < static_cast<long>(name.size())) {
        prefix = "...";
        length = std::max(0L, length - 3);
        name = name.substr(name.size() - static_cast<std::size_t>(length));
        auto slash = name.find('/');
        if (slash != std::string::npos) {
          name = name.substr(slash);
        }
      }
      long padding = std::max(0L, length - static_cast<long>(name.size()));
      out << " " << prefix << name << std::string(padding, ' ') << " | ";

      if (line.binary) {
        out << std::string(std::max(0L, numberWidth - 3), ' ') << "Bin";
        if (line.added || line.deleted) {
          out << " " << color(kOldColor) << line.deleted << color(kResetColor) << " -> " << color(kNewColor)
              << line.added << color(kResetColor) << " bytes";
        }
        out << '\n';
        continue;
      }

      long added = static_cast<long>(line.added);
      long deleted = static_cast<long>(line.deleted);
      long addWidth = added;
      long deleteWidth = deleted;
      if (graphWidth <= maxChange) {
        long total = scale(added + deleted);
        if (total < 2 && added && deleted) {
          total = 2;
        }
        if (added < deleted) {
          addWidth = scale(added);
          deleteWidth = total - addWidth;
        } else {
          deleteWidth = scale(deleted);
          addWidth = total - deleteWidth;
        }
      }
      std::string count = std::to_string(added + deleted);
      out << std::string(std::max(0L, numberWidth - static_cast<long>(count.size())), ' ') << count;
      if (added + deleted) {
        out << " ";
      }
      if (addWidth) {
        out << color(kNewColor) << std::string(addWidth, '+') << color(kResetColor);
      }
      if (deleteWidth) {
        out << color(kOldColor) << std::string(deleteWidth, '-') << color(kResetColor);
      }
      out << '\n';
    }
  }

  if (lines.empty()) {
    return;
  }
  out << " " << lines.size() << (lines.size() == 1 ? " file changed" : " files changed");
  if (totalAdded || totalDeleted == 0) {
    out << ", " << totalAdded << (totalAdded == 1 ? " insertion(+)" : " insertions(+)");
  }
  if (totalDeleted || totalAdded == 0) {
    out << ", " << totalDeleted << (totalDeleted == 1 ? " deletion(-)" : " deletions(-)");
  }
  out << '\n';
}

void DiffCommand::writeNumStat(std::ostream& out, const std::vector<FilePair>& pairs) const {
  for (const auto& pair : pairs) {
    LoadedPair loaded = load(pair);
    if (loaded.binary) {
      out << "-\t-\t";
    } else {
      out << loaded.added << "\t" << loaded.deleted << "\t";
    }
    out << (pair.renamed ? renameDisplayName(pair.oldPath, pair.newPath) : quotePath(pair.newPath)) << '\n';
  }
}

void DiffCommand::writeNames(std::ostream& out, const std::vector<FilePair>& pairs, bool withStatus) const {
  for (const auto& pair : pairs) {
    if (!withStatus) {
      out << quotePath(pair.newPath) << '\n';
      continue;
    }
    if (pair.renamed) {
      std::string similarity = "100";
      out << "R" << similarity << "\t" << quotePath(pair.oldPath) << "\t" << quotePath(pair.newPath) << '\n';
      continue;
    }
    char status = !pair.oldSide.present ? 'A' : (!pair.newSide.present ? 'D' : 'M');
    out << status << "\t" << quotePath(pair.newPath) << '\n';
  }
}

bool DiffCommand::resolveColor() const {
  ColorMode mode = colorMode;
  if (mode == ColorMode::Auto && config) {
    auto configured = config->get("color.diff");
    if (!configured) {
      configured = config->get("color.ui");
    }
    if (configured) {
      std::string value = toLower(*configured);
      if (value == "always") {
        mode = ColorMode::Always;
      } else if (value == "false" || value == "never" || value == "no" || value == "off" || value == "0") {
        mode = ColorMode::Never;
      }
    }
  }
  if (mode == ColorMode::Auto) {
    const char* term = std::getenv("TERM");
    return isatty(STDOUT_FILENO) && !(term && std::string(term) == "dumb");
  }
  return mode == ColorMode::Always;
}

std::string DiffCommand::pagerCommand() const {
  if (!isatty(STDOUT_FILENO)) {
    return {};
  }
  if (config) {
    if (auto enabled = config->get("pager.diff")) {
      std::string value = toLower(*enabled);
      if (value == "false" || value == "no" || value == "off" || value == "0") {
        return {};
      }
      if (value != "true" && value != "yes" && value != "on" && value != "1") {
        return *enabled;
      }
    }
  }
  if (const char* gitPager = std::getenv("GIT_PAGER")) {
    return gitPager;
  }
  if (config) {
    if (auto corePager = config->get("core.pager")) {
      return *corePager;
    }
  }
  if (const char* pager = std::getenv("PAGER")) {
    return pager;
  }
  return "less";
}

int DiffCommand::execute() {
  revisionArgs = argumentsBeforeSeparator();
  pathArgs = argumentsAfterSeparator();
  sawDashDash = sawSeparator();
  database = std::make_unique<Database>(dbPath);
  std::vector<FilePair> pairs = collectPairs();

  if (format == OutputFormat::Quiet) {
    return pairs.empty() ? 0 : 1;
  }

  useColor = resolveColor();
  std::ostringstream out;
  switch (format) {
    case OutputFormat::Patch:
      for (const auto& pair : pairs) {
        writePatch(out, pair);
      }
      break;
    case OutputFormat::Stat:
      writeStat(out, pairs, true);
      break;
    case OutputFormat::ShortStat:
      writeStat(out, pairs, false);
      break;
    case OutputFormat::NumStat:
      writeNumStat(out, pairs);
      break;
    case OutputFormat::NameOnly:
      writeNames(out, pairs, false);
      break;
    case OutputFormat::NameStatus:
      writeNames(out, pairs, true);
      break;
    case OutputFormat::Quiet:
      break;
  }

  std::string text = out.str();
  if (!text.empty()) {
    std::optional<PagerSession> pager;
    std::string pagerToUse = pagerCommand();
    if (!pagerToUse.empty()) {
      pager.emplace(pagerToUse);
    }
    std::cout << text;
    std::cout.flush();
  }
  return exitCode && !pairs.empty() ? 1 : 0;
}
