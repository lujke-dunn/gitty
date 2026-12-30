#include "commands/commit_command.h"
#include "commands/command_option.h"
#include "core/blob.h"
#include "core/commit.h"
#include "core/diff_output.h"
#include "core/entry.h"
#include "core/object_util.h"
#include "core/refs.h"
#include "core/tree.h"
#include "core/tree_builder.h"
#include "core/tree_reader.h"
#include "core/workspace.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <queue>
#include <regex>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace {
  constexpr const char* kAutoCommentCandidates = "#;@!$%^&|:";

  mode_t fileModeOf(const fs::path& path) {
    auto perms = fs::status(path).permissions();
    return (perms & fs::perms::owner_exec) != fs::perms::none ? 0100755 : 0100644;
  }

  std::string shellQuote(const std::string& text) {
    std::string quoted = "'";
    for (char c : text) {
      if (c == '\'') {
        quoted += "'\\''";
      } else {
        quoted += c;
      }
    }
    return quoted + "'";
  }

  std::string paddedLabel(const std::string& label) {
    std::string padded = label + ":";
    while (padded.size() < 12) {
      padded += ' ';
    }
    return padded;
  }

  std::string implicitIdentityAdvice() {
    bool hasGlobalConfig = false;
    for (const auto& path : Config::globalConfigPaths()) {
      std::error_code ignored;
      if (fs::exists(path, ignored)) {
        hasGlobalConfig = true;
      }
    }
    if (hasGlobalConfig) {
      return "Your name and email address were configured automatically based\n"
             "on your username and hostname. Please check that they are accurate.\n"
             "You can suppress this message by setting them explicitly:\n"
             "\n"
             "    git config --global user.name \"Your Name\"\n"
             "    git config --global user.email you@example.com\n"
             "\n"
             "After doing this, you may fix the identity used for this commit with:\n"
             "\n"
             "    git commit --amend --reset-author\n";
    }
    return "Your name and email address were configured automatically based\n"
           "on your username and hostname. Please check that they are accurate.\n"
           "You can suppress this message by setting them explicitly. Run the\n"
           "following command and follow the instructions in your editor to edit\n"
           "your configuration file:\n"
           "\n"
           "    git config --global --edit\n"
           "\n"
           "After doing this, you may fix the identity used for this commit with:\n"
           "\n"
           "    git commit --amend --reset-author\n";
  }

  struct ParsedIdent {
    std::string name;
    std::string email;
  };

  std::optional<ParsedIdent> splitIdent(const std::string& text) {
    size_t open = text.find('<');
    if (open == std::string::npos) {
      return std::nullopt;
    }
    size_t close = text.find('>', open);
    if (close == std::string::npos) {
      return std::nullopt;
    }
    return ParsedIdent{Author::stripCrud(text.substr(0, open)), Author::stripCrud(text.substr(open + 1, close - open - 1))};
  }

  class EditorError : public std::runtime_error {
    public:
      explicit EditorError(const std::string& editor)
        : std::runtime_error("There was a problem with the editor '" + editor + "'.") {}
  };

  std::string readStream(std::istream& in) {
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
  }
}

CommitCommand::CommitCommand()
  : stageAll(false), amend(false), allowEmpty(false), allowEmptyMessage(false), quiet(false), resetAuthor(false) {
  addOption(std::make_unique<MultiStringOption>("-m", "--message", &messages, "commit message"));
  addOption(std::make_unique<StringOption>("-F", "--file", &messageFile, "read message from file"));
  addOption(std::make_unique<StringOption>("", "--author", &authorOverride, "override author for commit"));
  addOption(std::make_unique<StringOption>("", "--date", &dateOverride, "override date for commit"));
  addOption(std::make_unique<BoolOption>("-a", "--all", &stageAll, "commit all changed files"));
  addOption(std::make_unique<BoolOption>("", "--amend", &amend, "amend previous commit"));
  addOption(std::make_unique<BoolOption>("", "--allow-empty", &allowEmpty, "allow an empty commit"));
  addOption(std::make_unique<BoolOption>("", "--allow-empty-message", &allowEmptyMessage,
                                         "allow a commit with an empty message"));
  addOption(std::make_unique<BoolOption>("", "--reset-author", &resetAuthor,
                                         "the commit is authored by me now (used with -C/-c/--amend)"));
  addOption(std::make_unique<BoolOption>("-q", "--quiet", &quiet, "suppress summary after successful commit"));
}

char CommitCommand::commentChar(const std::string& existingMessage) const {
  std::string configured = config ? config->getOr("core.commentChar", "#") : "#";
  if (configured == "auto") {
    std::set<char> used;
    std::istringstream stream(existingMessage);
    std::string line;
    while (std::getline(stream, line)) {
      size_t start = line.find_first_not_of(" \t");
      if (start != std::string::npos) {
        used.insert(line[start]);
      }
    }
    for (const char* candidate = kAutoCommentCandidates; *candidate; candidate++) {
      if (!used.count(*candidate)) {
        return *candidate;
      }
    }
    return '#';
  }
  return configured.empty() ? '#' : configured[0];
}

std::string CommitCommand::displayPath(const std::string& repoPath) const {
  std::error_code error;
  fs::path cwd = fs::weakly_canonical(fs::current_path(), error);
  fs::path target = rootPath / repoPath;
  std::string relative = target.lexically_relative(cwd).generic_string();
  if (relative.empty()) {
    return repoPath;
  }
  if (!repoPath.empty() && repoPath.back() == '/' && relative.back() != '/') {
    relative += '/';
  }
  return relative;
}

std::string CommitCommand::headDescription() const {
  Refs refs(gitPath);
  if (refs.isDetachedHead()) {
    return "HEAD detached at " + refs.getHeadCommit().substr(0, 7);
  }
  return "On branch " + refs.getCurrentBranch();
}

CommitCommand::WorkingState CommitCommand::collectState(const Index& index, const std::string& baseTreeOid) const {
  WorkingState state;
  Database database(dbPath);
  std::map<std::string, TreeEntry> base;
  if (!baseTreeOid.empty()) {
    base = flattenTree(database, baseTreeOid);
  }
  const auto& entries = index.getEntries();

  std::set<std::string> stagedPaths;
  for (const auto& [path, entry] : entries) stagedPaths.insert(path);
  for (const auto& [path, entry] : base) stagedPaths.insert(path);
  for (const auto& path : stagedPaths) {
    auto inIndex = entries.find(path);
    auto inBase = base.find(path);
    if (inBase == base.end()) {
      state.staged.push_back({"new file", path});
    } else if (inIndex == entries.end()) {
      state.staged.push_back({"deleted", path});
    } else if (inIndex->second.oid != inBase->second.oid
               || static_cast<int>(inIndex->second.mode) != inBase->second.mode) {
      state.staged.push_back({"modified", path});
    }
  }

  Workspace workspace(rootPath);
  for (const auto& [path, entry] : entries) {
    fs::path full = rootPath / path;
    std::error_code error;
    if (!fs::is_regular_file(full, error)) {
      state.unstaged.push_back({"deleted", path});
      continue;
    }
    std::string oid = ObjectUtils::hashObject("blob", workspace.readFile(path));
    if (oid != entry.oid || fileModeOf(full) != entry.mode) {
      state.unstaged.push_back({"modified", path});
    }
  }

  std::set<std::string> trackedDirectories;
  for (const auto& [path, entry] : entries) {
    for (size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', slash + 1)) {
      trackedDirectories.insert(path.substr(0, slash));
    }
  }
  std::set<std::string> seen;
  for (const auto& file : workspace.listFiles()) {
    std::string path = fs::path(file).generic_string();
    if (entries.count(path)) {
      continue;
    }
    std::string shown = path;
    for (size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', slash + 1)) {
      std::string directory = path.substr(0, slash);
      if (!trackedDirectories.count(directory)) {
        shown = directory + "/";
        break;
      }
    }
    if (seen.insert(shown).second) {
      state.untracked.push_back(shown);
    }
  }
  return state;
}

void CommitCommand::printStatus(const WorkingState& state, bool initial, bool amending) const {
  std::cout << headDescription() << "\n";
  if (initial) {
    std::cout << "\nInitial commit\n\n";
  }
  if (!state.unstaged.empty()) {
    bool anyDeleted = std::any_of(state.unstaged.begin(), state.unstaged.end(),
                                  [](const FileChange& change) { return change.label == "deleted"; });
    std::cout << "Changes not staged for commit:\n";
    std::cout << "  (use \"git " << (anyDeleted ? "add/rm" : "add") << " <file>...\" to update what will be committed)\n";
    std::cout << "  (use \"git restore <file>...\" to discard changes in working directory)\n";
    for (const auto& change : state.unstaged) {
      std::cout << "\t" << paddedLabel(change.label) << displayPath(change.path) << "\n";
    }
    std::cout << "\n";
  }
  if (!state.untracked.empty()) {
    std::cout << "Untracked files:\n";
    std::cout << "  (use \"git add <file>...\" to include in what will be committed)\n";
    for (const auto& path : state.untracked) {
      std::cout << "\t" << displayPath(path) << "\n";
    }
    std::cout << "\n";
  }
  if (amending) {
    std::cout << "No changes\n";
  } else if (!state.unstaged.empty()) {
    std::cout << "no changes added to commit (use \"git add\" and/or \"git commit -a\")\n";
  } else if (!state.untracked.empty()) {
    std::cout << "nothing added to commit but untracked files present (use \"git add\" to track)\n";
  } else if (initial) {
    std::cout << "nothing to commit (create/copy files and use \"git add\" to track)\n";
  } else {
    std::cout << "nothing to commit, working tree clean\n";
  }
  std::cout.flush();
}

std::string CommitCommand::editorTemplate(const WorkingState& state, bool initial, const Author& author,
                                          const Identity& committer, bool showDate, char comment) const {
  std::string c(1, comment);
  std::ostringstream out;
  out << "\n";
  out << c << " Please enter the commit message for your changes. Lines starting\n";
  out << c << " with '" << c << "' will be ignored, and an empty message aborts the commit.\n";
  out << c << "\n";
  bool showAuthor = author.ident() != committer.person.ident();
  if (showAuthor) {
    out << c << " Author:    " << author.ident() << "\n";
  }
  if (showDate) {
    out << c << " Date:      " << author.formatDate() << "\n";
  }
  if (!committer.explicitlyGiven) {
    out << c << " Committer: " << committer.person.ident() << "\n";
  }
  if (showAuthor || showDate || !committer.explicitlyGiven) {
    out << c << "\n";
  }
  out << c << " " << headDescription() << "\n";
  if (initial) {
    out << c << "\n" << c << " Initial commit\n" << c << "\n";
  }
  auto section = [&](const std::string& title, const std::vector<FileChange>& changes) {
    if (changes.empty()) return;
    out << c << " " << title << ":\n";
    for (const auto& change : changes) {
      out << c << "\t" << paddedLabel(change.label) << displayPath(change.path) << "\n";
    }
    out << c << "\n";
  };
  section("Changes to be committed", state.staged);
  section("Changes not staged for commit", state.unstaged);
  if (!state.untracked.empty()) {
    out << c << " Untracked files:\n";
    for (const auto& path : state.untracked) {
      out << c << "\t" << displayPath(path) << "\n";
    }
    out << c << "\n";
  }
  return out.str();
}

std::string CommitCommand::runEditor(const std::string& initialContent) {
  fs::path messagePath = gitPath / "COMMIT_EDITMSG";
  {
    std::ofstream file(messagePath, std::ios::binary | std::ios::trunc);
    file << initialContent;
  }
  std::string editor = getEditor();
  if (editor != ":") {
    std::string command = "sh -c " + shellQuote(editor + " \"$@\"") + " " + shellQuote(editor) + " "
                        + shellQuote(messagePath.string());
    std::cout.flush();
    if (std::system(command.c_str()) != 0) {
      throw EditorError(editor);
    }
  }
  std::ifstream file(messagePath, std::ios::binary);
  return readStream(file);
}

std::string CommitCommand::readMessageFile() const {
  if (messageFile == "-") {
    return readStream(std::cin);
  }
  fs::path path = messageFile;
  if (path.is_relative()) {
    path = fs::current_path() / path;
  }
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error("could not read log file '" + messageFile + "': " + std::strerror(ENOENT));
  }
  return readStream(file);
}

std::string CommitCommand::findAuthorByNickname(const Database& database) const {
  Refs refs(gitPath);
  std::regex pattern;
  try {
    pattern = std::regex(authorOverride, std::regex::icase);
  } catch (const std::regex_error&) {
    pattern = std::regex(std::regex_replace(authorOverride, std::regex(R"([.^$|()\[\]{}*+?\\])"), R"(\$&)"),
                         std::regex::icase);
  }

  using QueueEntry = std::pair<long long, std::string>;
  std::priority_queue<QueueEntry> queue;
  std::set<std::string> visited;
  auto push = [&](const std::string& oid) {
    if (oid.empty() || !visited.insert(oid).second) return;
    try {
      CommitData data = parseCommit(database.readTyped(oid, "commit").content);
      queue.push({static_cast<long long>(parseSignature(data.committer).timestamp), oid});
    } catch (const std::exception&) {
    }
  };
  push(refs.getHeadCommit());
  for (const auto& ref : refs.list("refs/")) {
    push(ref.oid);
  }
  while (!queue.empty()) {
    std::string oid = queue.top().second;
    queue.pop();
    CommitData data = parseCommit(database.readTyped(oid, "commit").content);
    Signature signature = parseSignature(data.author);
    std::string ident = signature.name + " <" + signature.email + ">";
    if (std::regex_search(ident, pattern)) {
      return ident;
    }
    for (const auto& parent : data.parents) {
      push(parent);
    }
  }
  throw std::runtime_error("--author '" + authorOverride + "' is not 'Name <email>' and matches no existing author");
}

Author CommitCommand::resolveAuthor(const Database& database, const std::optional<CommitData>& headCommit) const {
  std::optional<Author> author;
  if (amend && !resetAuthor && headCommit) {
    author = Author::fromSignatureLine(headCommit->author);
  } else if (authorOverride.empty()) {
    author = resolveIdentity(config.get(), IdentityRole::Author).person;
  } else {
    GitDate date{std::time(nullptr), 0};
    date.offsetMinutes = Author::localOffsetMinutes(date.timestamp);
    if (const char* rawDate = std::getenv("GIT_AUTHOR_DATE")) {
      auto parsed = Author::parseDate(rawDate);
      if (!parsed) {
        throw std::runtime_error(std::string("invalid date format: ") + rawDate);
      }
      date = *parsed;
    }
    author = Author("", "", date.timestamp, date.offsetMinutes);
  }

  if (!authorOverride.empty()) {
    auto parsed = splitIdent(authorOverride);
    if (!parsed) {
      parsed = splitIdent(findAuthorByNickname(database));
    }
    if (parsed->name.empty()) {
      throw std::runtime_error("empty ident name (for <" + parsed->email + ">) not allowed");
    }
    author = author->withIdentity(parsed->name, parsed->email);
  }

  if (!dateOverride.empty()) {
    auto parsed = Author::parseDate(dateOverride);
    if (!parsed) {
      throw std::runtime_error("invalid date format: " + dateOverride);
    }
    author = author->withDate(*parsed);
  }
  return *author;
}

void CommitCommand::stageTrackedChanges(Database& database) {
  Index index(gitPath, rootPath);
  index.lockForUpdate();
  Workspace workspace(rootPath);
  std::vector<std::string> removed;
  std::vector<std::pair<std::string, mode_t>> modified;
  for (const auto& [path, entry] : index.getEntries()) {
    fs::path full = rootPath / path;
    std::error_code error;
    if (!fs::is_regular_file(full, error)) {
      removed.push_back(path);
      continue;
    }
    mode_t mode = fileModeOf(full);
    if (ObjectUtils::hashObject("blob", workspace.readFile(path)) != entry.oid || mode != entry.mode) {
      modified.emplace_back(path, mode);
    }
  }
  for (const auto& [path, mode] : modified) {
    Blob blob(workspace.readFile(path));
    database.store(blob);
    index.add(path, blob.getOid(), mode);
  }
  for (const auto& path : removed) {
    index.remove(path);
  }
  index.writeUpdates();
}

std::string CommitCommand::writeTree(Database& database, const Index& index) const {
  std::vector<Entry> entries;
  for (const auto& [path, indexEntry] : index.getEntries()) {
    entries.emplace_back(indexEntry.path, indexEntry.oid, indexEntry.mode);
  }
  std::unique_ptr<Tree> root = TreeBuilder().build(entries);
  root->traverse([&](Tree& tree) { database.store(tree); });
  return root->getOid();
}

void CommitCommand::printSummary(const Database& database, const std::string& oid, const std::string& treeOid,
                                 const std::vector<std::string>& parents, const std::string& message,
                                 const Author& author, const Identity& committer, bool showDate) const {
  Refs refs(gitPath);
  std::string where = refs.isDetachedHead() ? "detached HEAD" : refs.getCurrentBranch();
  bool root = parents.empty();
  std::cout << "[" << where;
  if (root) {
    std::cout << " (root-commit)";
  }
  std::cout << " " << oid.substr(0, 7) << "] " << commitSubject(message) << "\n";
  if (author.ident() != committer.person.ident()) {
    std::cout << " Author: " << author.ident() << "\n";
  }
  if (showDate) {
    std::cout << " Date: " << author.formatDate() << "\n";
  }
  if (!committer.explicitlyGiven) {
    std::cout << " Committer: " << committer.person.ident() << "\n" << implicitIdentityAdvice();
  }
  std::string parentTree = root ? "" : parseCommit(database.readTyped(parents.front(), "commit").content).tree;
  std::vector<diff::FilePair> pairs = diff::diffTrees(database, parentTree, treeOid);
  diff::Writer writer(database, diff::OutputOptions{});
  writer.writeStat(std::cout, pairs, false);
  writer.writeSummary(std::cout, pairs);
  std::cout.flush();
}

int CommitCommand::execute() {
  if (!messages.empty() && !messageFile.empty()) {
    std::cerr << "fatal: options '-m' and '-F' cannot be used together" << std::endl;
    return kFatalExitCode;
  }
  if (!positionalArgs.empty()) {
    std::cerr << "fatal: " << (stageAll ? "paths '" + positionalArgs[0] + " ...' with -a does not make sense"
                                        : "committing selected paths is not supported; stage them with 'add' first")
              << std::endl;
    return kFatalExitCode;
  }

  Refs refs(gitPath);
  Database database(dbPath);
  std::string head = refs.getHeadCommit();
  if (amend && head.empty()) {
    std::cerr << "fatal: You have nothing to amend." << std::endl;
    return kFatalExitCode;
  }

  std::optional<CommitData> headCommit;
  if (!head.empty()) {
    headCommit = parseCommit(database.readTyped(head, "commit").content);
  }

  try {
    Author author = resolveAuthor(database, headCommit);
    Identity committer = resolveIdentity(config.get(), IdentityRole::Committer);

    if (stageAll) {
      stageTrackedChanges(database);
    }
    Index index(gitPath, rootPath);
    std::string treeOid = writeTree(database, index);

    std::vector<std::string> parents;
    if (amend) {
      parents = headCommit->parents;
    } else if (!head.empty()) {
      parents.push_back(head);
    }

    std::string baseTree;
    if (amend) {
      if (!parents.empty()) {
        baseTree = parseCommit(database.readTyped(parents.front(), "commit").content).tree;
      }
    } else if (headCommit) {
      baseTree = headCommit->tree;
    }

    bool initial = head.empty();
    bool committable = baseTree.empty() ? !index.getEntries().empty() : treeOid != baseTree;
    WorkingState state = collectState(index, baseTree);
    if (!committable && !allowEmpty && !(amend && parents.size() > 1)) {
      if (amend) {
        std::cerr << "You asked to amend the most recent commit, but doing so would make\n"
                     "it empty. You can repeat your command with --allow-empty, or you can\n"
                     "remove the commit entirely with \"git reset HEAD^\".\n";
        std::cerr.flush();
      }
      printStatus(state, initial, amend);
      return 1;
    }

    bool showDate = amend || !dateOverride.empty();
    std::string rawMessage;
    bool useEditor = messages.empty() && messageFile.empty();
    if (!messages.empty()) {
      for (const auto& part : messages) {
        if (!rawMessage.empty()) {
          rawMessage += "\n";
        }
        rawMessage += part;
        if (rawMessage.empty() || rawMessage.back() != '\n') {
          rawMessage += "\n";
        }
      }
    } else if (!messageFile.empty()) {
      rawMessage = readMessageFile();
    } else if (amend) {
      rawMessage = headCommit->message;
    }

    char comment = commentChar(rawMessage);
    std::string message;
    if (useEditor) {
      std::string initialContent = rawMessage;
      if (!initialContent.empty() && initialContent.back() != '\n') {
        initialContent += "\n";
      }
      initialContent += editorTemplate(state, initial, author, committer, showDate, comment);
      message = cleanupMessage(runEditor(initialContent), true, comment);
    } else {
      message = cleanupMessage(rawMessage, false, comment);
      std::ofstream(gitPath / "COMMIT_EDITMSG", std::ios::binary | std::ios::trunc) << message;
    }

    if (message.empty() && !allowEmptyMessage) {
      std::cerr << "Aborting commit due to empty commit message." << std::endl;
      return 1;
    }

    Commit commit(treeOid, parents, author, committer.person, message);
    database.store(commit);
    refs.advanceHead(commit.getOid());

    if (!quiet) {
      printSummary(database, commit.getOid(), treeOid, parents, message, author, committer, showDate);
    }
    return 0;
  } catch (const IdentityError& error) {
    if (!error.getExplanation().empty()) {
      std::cerr << error.getExplanation() << "\n";
    }
    std::cerr << "fatal: " << error.what() << std::endl;
    return kFatalExitCode;
  } catch (const EditorError& error) {
    std::cerr << "error: " << error.what() << "\nPlease supply the message using either -m or -F option." << std::endl;
    return 1;
  }
}
