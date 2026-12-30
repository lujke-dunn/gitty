#include "commands/diff_command.h"
#include "core/index.h"
#include "core/object_util.h"
#include "core/refs.h"
#include "core/revision.h"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>

namespace {

constexpr int kRegularMode = 0100644;
constexpr int kExecutableMode = 0100755;
constexpr int kSymlinkMode = 0120000;
constexpr int kGitlinkMode = 0160000;

std::string readFileBytes(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error("unable to read " + path.string());
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  return buffer.str();
}

std::size_t parseContext(const std::string& value) {
  if (value.empty() || !std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c); })) {
    throw OptionError("expects a numerical value");
  }
  return static_cast<std::size_t>(std::stoul(value));
}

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
        auto when = parseColorWhen(value.value_or("always"));
        if (!when) {
          throw std::runtime_error("invalid color value: " + *value);
        }
        colorWhen = when;
      },
      [this] { colorWhen = ColorWhen::Never; }, "<when>"));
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

std::map<std::string, DiffCommand::Side> DiffCommand::indexSides() const {
  std::map<std::string, Side> sides;
  Index index(gitPath, rootPath);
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
  side.oid = ObjectUtils::hashObject("blob", readWorktreeContent(side));
  return side;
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
    return diff::sidesFromTree(readTree("HEAD"));
  };

  std::vector<FilePair> pairs;
  bool renamesApply = false;
  if (revisionArgs.empty()) {
    if (cached) {
      pairs = diff::pairUp(filter(headOrEmpty()), filter(indexSides()));
      renamesApply = true;
    } else {
      auto index = filter(indexSides());
      pairs = diff::pairUp(index, worktreeFor(index));
    }
  } else if (revisionArgs.size() == 1 && revisionArgs[0].find("..") != std::string::npos) {
    const std::string& range = revisionArgs[0];
    auto dots = range.find("..");
    std::string left = range.substr(0, dots);
    std::string right = range.substr(dots + 2);
    pairs = diff::pairUp(filter(diff::sidesFromTree(readTree(left.empty() ? "HEAD" : left))),
                   filter(diff::sidesFromTree(readTree(right.empty() ? "HEAD" : right))));
    renamesApply = true;
  } else if (revisionArgs.size() == 1) {
    auto tree = filter(diff::sidesFromTree(readTree(revisionArgs[0])));
    if (cached) {
      pairs = diff::pairUp(tree, filter(indexSides()));
    } else {
      pairs = diff::pairUp(tree, worktreeFor(filter(indexSides())));
    }
    renamesApply = true;
  } else if (revisionArgs.size() == 2) {
    pairs = diff::pairUp(filter(diff::sidesFromTree(readTree(revisionArgs[0]))), filter(diff::sidesFromTree(readTree(revisionArgs[1]))));
    renamesApply = true;
  } else {
    throw std::runtime_error("usage: gitty diff [<options>] [<commit> [<commit>]] [--] [<path>...]");
  }

  if (renamesApply && detectRenames) {
    diff::detectExactRenames(pairs);
  }
  diff::sortPairs(pairs);
  return pairs;
}

std::string DiffCommand::readWorktreeContent(const Side& side) const {
  fs::path full = rootPath / side.worktreePath;
  if (side.mode == kSymlinkMode) {
    return fs::read_symlink(full).string();
  }
  return readFileBytes(full);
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

  diff::OutputOptions outputOptions;
  outputOptions.diff = diffOptions;
  outputOptions.color = OutputSettings::useColor(config.get(), "diff", colorWhen);
  diff::Writer writer(*database, outputOptions, [this](const Side& side) { return readWorktreeContent(side); });
  std::ostringstream out;
  switch (format) {
    case OutputFormat::Patch:
      for (const auto& pair : pairs) {
        writer.writePatch(out, pair);
      }
      break;
    case OutputFormat::Stat:
      writer.writeStat(out, pairs, true);
      break;
    case OutputFormat::ShortStat:
      writer.writeStat(out, pairs, false);
      break;
    case OutputFormat::NumStat:
      writer.writeNumStat(out, pairs);
      break;
    case OutputFormat::NameOnly:
      writer.writeNames(out, pairs, false);
      break;
    case OutputFormat::NameStatus:
      writer.writeNames(out, pairs, true);
      break;
    case OutputFormat::Quiet:
      break;
  }

  std::string text = out.str();
  if (!text.empty()) {
    setupPager("diff");
    std::cout << text;
    std::cout.flush();
  }
  return exitCode && !pairs.empty() ? 1 : 0;
}
