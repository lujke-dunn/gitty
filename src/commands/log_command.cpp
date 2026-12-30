#include "commands/log_command.h"
#include "core/database.h"
#include "core/diff_output.h"
#include "core/graph.h"
#include "core/refs.h"
#include "core/revision.h"
#include <algorithm>
#include <cctype>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
  const char* kSeparatorHint =
      "Use '--' to separate paths from revisions, like this:\n'git <command> [<revision>...] -- [<file>...]'";

  bool startsWith(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
  }

  bool allDigits(const std::string& text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
  }

  std::optional<size_t> parseLimit(const std::string& value) {
    if (allDigits(value)) return static_cast<size_t>(std::stoull(value));
    if (value.size() > 1 && value[0] == '-' && allDigits(value.substr(1))) return std::nullopt;
    throw std::runtime_error("'" + value + "': not an integer");
  }

  size_t parseCount(const std::string& value) {
    if (!allDigits(value)) throw std::runtime_error("'" + value + "': not an integer");
    return static_cast<size_t>(std::stoull(value));
  }

  class GraphWriter {
    public:
      GraphWriter(CommitGraph* graph, std::string& out) : graph(graph), out(out) {}

      void showCommit() {
        if (!graph) return;
        if (graph->isCommitFinished()) {
          out += graph->paddingLine();
          return;
        }
        while (!graph->isCommitFinished()) {
          bool shown = false;
          out += graph->nextLine(&shown);
          if (shown) return;
          out += "\n";
        }
      }

      void showOneline() {
        if (graph) out += graph->nextLine();
      }

      void showPadding() {
        if (graph) out += graph->paddingLine();
      }

      void showRemainder() {
        if (!graph || graph->isCommitFinished()) return;
        while (true) {
          out += graph->nextLine();
          if (graph->isCommitFinished()) break;
          out += "\n";
        }
      }

      void showMessage(const std::string& message) {
        size_t start = 0;
        while (start < message.size()) {
          size_t newline = message.find('\n', start);
          if (newline == std::string::npos) {
            out += message.substr(start);
            break;
          }
          out += message.substr(start, newline - start + 1);
          start = newline + 1;
          if (start < message.size()) showOneline();
        }
        if (!graph) return;
        bool terminated = !message.empty() && message.back() == '\n';
        if (!graph->isCommitFinished()) {
          if (!terminated) out += "\n";
          showRemainder();
          if (terminated) out += "\n";
        }
      }

    private:
      CommitGraph* graph;
      std::string& out;
  };
}

void LogCommand::addFlag(const std::string& shortFlag, const std::string& longFlag, const std::string& help,
                         std::function<void()> enable, std::function<void()> disable) {
  addOption(std::make_unique<CallbackOption>(
      shortFlag, longFlag, help, ArgumentMode::None, [enable](const std::optional<std::string>&) { enable(); },
      std::move(disable)));
}

void LogCommand::addValue(const std::string& shortFlag, const std::string& longFlag, const std::string& help,
                          std::function<void(const std::string&)> handler, const std::string& valueName) {
  addOption(std::make_unique<CallbackOption>(
      shortFlag, longFlag, help, ArgumentMode::Required,
      [handler](const std::optional<std::string>& value) { handler(value.value_or("")); }, nullptr, valueName));
}

LogCommand::LogCommand() {
  auto& walk = walkOptions;
  addOption(std::make_unique<NumberOption>("limit the number of commits to output",
                                           [&walk](const std::string& value) { walk.maxCount = parseLimit(value); }));
  addValue("-n", "--max-count", "limit the number of commits to output",
           [&walk](const std::string& value) { walk.maxCount = parseLimit(value); }, "<number>");
  addValue("", "--skip", "skip number commits before starting to show the commit output",
           [&walk](const std::string& value) { walk.skip = parseCount(value); }, "<number>");
  addFlag("", "--oneline", "shorthand for --pretty=oneline --abbrev-commit", [this] {
    oneline = true;
    prettySpec = "oneline";
    abbrevCommit = true;
  });
  addOption(std::make_unique<CallbackOption>(
      "", "--pretty", "pretty-print the contents of the commit logs", ArgumentMode::Optional,
      [this](const std::optional<std::string>& value) { prettySpec = value.value_or("medium"); }, nullptr,
      "<format>"));
  addValue("", "--format", "pretty-print the contents of the commit logs in a given format",
           [this](const std::string& value) { prettySpec = value; }, "<format>");
  addFlag("", "--abbrev-commit", "show a prefix that names the object uniquely", [this] { abbrevCommit = true; },
          [this] { abbrevCommit = false; });
  addValue("", "--date", "date format", [this](const std::string& value) { dateSpec = value; }, "<format>");
  addOption(std::make_unique<CallbackOption>(
      "", "--decorate", "print out ref names of any commits that are shown", ArgumentMode::Optional,
      [this](const std::optional<std::string>& value) { decorateSpec = value.value_or("short"); },
      [this] { decorateSpec = "no"; }, "<style>"));
  addFlag("", "--graph", "draw a text-based graphical representation of the commit history", [this] { graph = true; });
  addFlag("", "--topo-order", "show no parents before all of its children are shown",
          [&walk] { walk.sort = RevSort::Topo; });
  addFlag("", "--date-order", "show no parents before all of its children, in commit timestamp order",
          [&walk] { walk.sort = RevSort::Date; });
  addFlag("", "--reverse", "output the commits in reverse order", [&walk] { walk.reverse = true; });
  addFlag("", "--first-parent", "follow only the first parent commit upon seeing a merge commit",
          [&walk] { walk.firstParent = true; });
  addFlag("", "--all", "pretend as if all the refs are listed on the command line", [this] { all = true; });
  addValue("", "--author", "limit to commits with author matching the pattern",
           [&walk](const std::string& value) { walk.authorPatterns.push_back(value); }, "<pattern>");
  addValue("", "--committer", "limit to commits with committer matching the pattern",
           [&walk](const std::string& value) { walk.committerPatterns.push_back(value); }, "<pattern>");
  addValue("", "--grep", "limit to commits with a log message matching the pattern",
           [&walk](const std::string& value) { walk.grepPatterns.push_back(value); }, "<pattern>");
  addFlag("-i", "--regexp-ignore-case", "match the limiting patterns without regard to case",
          [&walk] { walk.ignoreCase = true; });
  addFlag("-E", "--extended-regexp", "consider the limiting patterns to be extended regular expressions",
          [&walk] { walk.extendedRegexp = true; });
  addFlag("-F", "--fixed-strings", "consider the limiting patterns to be fixed strings",
          [&walk] { walk.fixedStrings = true; });
  addFlag("-P", "--perl-regexp", "not supported by gitty", [] {
    throw std::runtime_error("option '--perl-regexp' (-P) is not supported; use -E or -F instead");
  });
  addFlag("", "--all-match", "limit to commits that match all given --grep", [&walk] { walk.allMatch = true; });
  addFlag("", "--invert-grep", "limit to commits whose message does not match --grep",
          [&walk] { walk.invertGrep = true; });
  addValue("", "--since", "show commits more recent than a specific date",
           [this](const std::string& value) { sinceSpec = value; }, "<date>");
  addValue("", "--after", "show commits more recent than a specific date",
           [this](const std::string& value) { sinceSpec = value; }, "<date>");
  addValue("", "--until", "show commits older than a specific date",
           [this](const std::string& value) { untilSpec = value; }, "<date>");
  addValue("", "--before", "show commits older than a specific date",
           [this](const std::string& value) { untilSpec = value; }, "<date>");
  addFlag("", "--merges", "print only merge commits", [&walk] { walk.minParents = 2; },
          [&walk] { walk.maxParents = 1; });
  addValue("", "--min-parents", "show only commits which have at least that many parent commits",
           [&walk](const std::string& value) { walk.minParents = parseCount(value); }, "<number>");
  addValue("", "--max-parents", "show only commits which have at most that many parent commits",
           [&walk](const std::string& value) { walk.maxParents = parseLimit(value); }, "<number>");
  addFlag("-p", "--patch", "generate patch", [this] { showPatch = true; });
  addFlag("-u", "", "synonym for -p", [this] { showPatch = true; });
  addOption(std::make_unique<CallbackOption>(
      "-U", "--unified", "generate diffs with <n> lines context", ArgumentMode::Optional,
      [this](const std::optional<std::string>& value) {
        showPatch = true;
        if (value) {
          if (!allDigits(*value)) throw OptionError("expects a numerical value");
          diffOptions.context = static_cast<size_t>(std::stoull(*value));
        }
      },
      nullptr, "<n>"));
  addFlag("", "--stat", "generate diffstat", [this] { showStat = true; });
  addFlag("", "--numstat", "machine friendly --stat", [this] { showNumStat = true; });
  addFlag("", "--shortstat", "output only the last line of --stat", [this] { showShortStat = true; });
  addFlag("", "--name-only", "show only names of changed files", [this] { showNameOnly = true; });
  addFlag("", "--name-status", "show only names and status of changed files", [this] { showNameStatus = true; });
  addOption(std::make_unique<CallbackOption>(
      "", "--color", "show colored output", ArgumentMode::Optional,
      [this](const std::optional<std::string>& value) {
        auto when = parseColorWhen(value.value_or("always"));
        if (!when) throw std::runtime_error("invalid color value: " + *value);
        colorWhen = when;
      },
      [this] { colorWhen = ColorWhen::Never; }, "<when>"));
}

bool LogCommand::diffRequested() const {
  return showPatch || showStat || showShortStat || showNumStat || showNameOnly || showNameStatus;
}

std::string LogCommand::commitDiff(const Database& database, const CommitData& commit, bool color) const {
  if (commit.parents.size() > 1 && !walkOptions.firstParent) {
    return "";
  }
  std::string parentTree;
  if (!commit.parents.empty()) {
    parentTree = parseCommit(database.readTyped(commit.parents.front(), "commit").content).tree;
  }
  std::vector<diff::FilePair> pairs =
      diff::filterPairs(diff::diffTrees(database, parentTree, commit.tree), walkOptions.paths);
  if (pairs.empty()) {
    return "";
  }

  diff::OutputOptions outputOptions;
  outputOptions.diff = diffOptions;
  outputOptions.color = color;
  diff::Writer writer(database, outputOptions);
  std::ostringstream out;
  if (showNameOnly || showNameStatus) {
    writer.writeNames(out, pairs, showNameStatus);
    return out.str();
  }
  bool separator = false;
  if (showNumStat) {
    writer.writeNumStat(out, pairs);
    separator = true;
  }
  if (showStat) {
    writer.writeStat(out, pairs, true);
    separator = true;
  }
  if (showShortStat) {
    writer.writeStat(out, pairs, false);
    separator = true;
  }
  if (showPatch) {
    if (separator) {
      out << "\n";
    }
    for (const auto& pair : pairs) {
      writer.writePatch(out, pair);
    }
  }
  return out.str();
}

void LogCommand::resolveRevisionsAndPaths(const RevisionResolver& resolver, const Database& database) {
  for (size_t i = 0; i < revisionArguments.size(); ++i) {
    const std::string& argument = revisionArguments[i];
    try {
      addRevisionArgument(walkOptions, argument, resolver, database);
      if (!sawDoubleDash && !isRevisionRange(argument) && argument[0] != '^' &&
          fs::exists(fs::current_path() / argument)) {
        throw std::runtime_error("ambiguous argument '" + argument + "': both revision and filename\n" + kSeparatorHint);
      }
    } catch (const RevisionError&) {
      if (sawDoubleDash) throw std::runtime_error("bad revision '" + argument + "'");
      if (!fs::exists(fs::current_path() / argument)) {
        throw std::runtime_error("ambiguous argument '" + argument +
                                 "': unknown revision or path not in the working tree.\n" + kSeparatorHint);
      }
      for (size_t j = i; j < revisionArguments.size(); ++j) {
        if (!fs::exists(fs::current_path() / revisionArguments[j])) {
          throw std::runtime_error("ambiguous argument '" + revisionArguments[j] +
                                   "': unknown revision or path not in the working tree.\n" + kSeparatorHint);
        }
        pathArguments.insert(pathArguments.begin() + static_cast<long>(j - i), revisionArguments[j]);
      }
      revisionArguments.resize(i);
      break;
    }
  }
  for (const auto& path : pathArguments) walkOptions.paths.push_back(toRepoRelative(path));
}

std::optional<bool> LogCommand::decorationMode(bool& fullNames) const {
  std::optional<std::string> spec = decorateSpec;
  if (!spec && config) spec = config->get("log.decorate");
  fullNames = false;
  if (!spec || *spec == "auto") return std::nullopt;
  if (*spec == "short" || *spec == "true" || *spec == "yes" || *spec == "on" || *spec == "1") return true;
  if (*spec == "full") {
    fullNames = true;
    return true;
  }
  if (*spec == "no" || *spec == "false" || *spec == "off" || *spec == "0") return false;
  throw std::runtime_error("invalid --decorate option: " + *spec);
}

int LogCommand::execute() {
  revisionArguments = argumentsBeforeSeparator();
  pathArguments = argumentsAfterSeparator();
  sawDoubleDash = sawSeparator();
  Database database(dbPath);
  RevisionResolver resolver(gitPath);
  Refs refs(gitPath);

  resolveRevisionsAndPaths(resolver, database);
  if (all) {
    for (const auto& tip : allRefTips(gitPath, database)) walkOptions.include.push_back(tip);
  }
  if (revisionArguments.empty() && !all) {
    std::string head = refs.getHeadCommit();
    if (head.empty()) {
      std::cerr << "fatal: your current branch '" << refs.getCurrentBranch() << "' does not have any commits yet"
                << std::endl;
      return 128;
    }
    walkOptions.include.push_back(head);
  }

  std::int64_t now = currentTime();
  if (sinceSpec) {
    auto parsed = parseApproxidate(*sinceSpec, now);
    walkOptions.since = parsed.value_or(now);
  }
  if (untilSpec) {
    auto parsed = parseApproxidate(*untilSpec, now);
    walkOptions.until = parsed.value_or(now);
  }

  PrettyOptions pretty;
  if (prettySpec) {
    auto parsed = PrettyOptions::parse(*prettySpec);
    if (!parsed) throw std::runtime_error("invalid --pretty format: " + *prettySpec);
    pretty = *parsed;
  } else if (config) {
    if (auto configured = config->get("format.pretty")) {
      if (auto parsed = PrettyOptions::parse(*configured)) pretty = *parsed;
    }
  }
  pretty.abbrevCommit = abbrevCommit.value_or(oneline || (config && config->getBool("log.abbrevCommit").value_or(false)));

  std::optional<std::string> dateText = dateSpec;
  if (!dateText && config) dateText = config->get("log.date");
  if (dateText) {
    try {
      pretty.dateMode = DateMode::parse(*dateText);
    } catch (const DateError&) {
      throw std::runtime_error("unknown date format " + *dateText);
    }
  }

  if (graph) {
    if (walkOptions.reverse) throw std::runtime_error("options '--graph' and '--reverse' cannot be used together");
    walkOptions.rewriteParents = true;
    if (walkOptions.sort == RevSort::Default) walkOptions.sort = RevSort::Topo;
  }

  setupPager("log");

  pretty.color = OutputSettings::useColor(config.get(), "diff", colorWhen);
  bool fullNames = false;
  auto decorate = decorationMode(fullNames);
  pretty.decorate = decorate.value_or(isTerminal(1));
  bool needDecorations = pretty.decorate || (pretty.style == PrettyStyle::User &&
                                             (pretty.userFormat.find("%d") != std::string::npos ||
                                              pretty.userFormat.find("%D") != std::string::npos));
  std::optional<Decorations> decorations;
  if (needDecorations) decorations = Decorations::load(gitPath, database, fullNames);

  RevWalk walker(database);
  std::vector<WalkedCommit> commits = walker.run(walkOptions);
  CommitFormatter formatter(database, decorations ? &*decorations : nullptr, pretty);

  std::optional<CommitGraph> commitGraph;
  if (graph) {
    commitGraph.emplace([&walker](const std::string& oid) { return walker.isInteresting(oid); }, pretty.color);
  }

  bool shownOne = false;
  bool missingNewline = false;
  bool emptyFormat = pretty.style == PrettyStyle::User && pretty.userFormat.empty();
  for (const auto& walked : commits) {
    std::string out;
    GraphWriter writer(commitGraph ? &*commitGraph : nullptr, out);
    const CommitData& data = walker.commits().commit(walked.oid);
    const std::vector<std::string>& parents =
        walkOptions.rewriteParents && !walkOptions.paths.empty() ? walked.parents : data.parents;
    if (commitGraph) commitGraph->update(walked.oid, walked.parents);

    if (shownOne && !pretty.useTerminator) {
      if (!missingNewline) writer.showPadding();
      out += "\n";
    }

    writer.showCommit();

    if (pretty.style != PrettyStyle::User) {
      out += formatter.commitLine(walked.oid);
      if (pretty.style == PrettyStyle::Oneline) {
        out += " ";
      } else {
        out += "\n";
        writer.showOneline();
      }
    }

    std::string message = formatter.message(walked.oid, data, parents);
    missingNewline = message.empty() || message.back() != '\n';
    writer.showMessage(message);

    if (pretty.useTerminator && !emptyFormat) {
      if (!missingNewline) writer.showPadding();
      out += "\n";
    }
    if (diffRequested()) {
      std::string diffText = commitDiff(database, data, pretty.color);
      if (!diffText.empty()) {
        bool separate = pretty.style != PrettyStyle::Oneline && !emptyFormat;
        if (separate) {
          writer.showPadding();
          out += showPatch && (showStat || showNumStat || showShortStat) ? "---\n" : "\n";
        }
        size_t start = 0;
        while (start < diffText.size()) {
          size_t end = diffText.find('\n', start);
          writer.showPadding();
          out += diffText.substr(start, end - start + 1);
          start = end + 1;
        }
      }
    }
    shownOne = true;
    std::cout << out;
  }
  std::cout.flush();
  return 0;
}
