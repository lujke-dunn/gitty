#include "commands/log_command.h"
#include "core/database.h"
#include "core/graph.h"
#include "core/refs.h"
#include "core/revision.h"
#include <algorithm>
#include <cctype>
#include <iostream>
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

LogCommand::LogCommand() {}

void LogCommand::parseArgs(int argc, char* argv[]) {
  arguments.assign(argv + 1, argv + argc);
  for (size_t index = 0; index < arguments.size(); ++index) {
    const std::string& argument = arguments[index];
    if (sawDoubleDash) {
      pathArguments.push_back(argument);
      continue;
    }
    if (argument == "--") {
      sawDoubleDash = true;
      continue;
    }
    if (argument.size() > 1 && argument[0] == '-') {
      parseOption(argument, index);
      continue;
    }
    revisionArguments.push_back(argument);
  }
}

std::string LogCommand::requireValue(const std::string& name, const std::string& argument, size_t& index) {
  if (argument.size() > name.size() && argument[name.size()] == '=') return argument.substr(name.size() + 1);
  if (index + 1 >= arguments.size()) throw std::runtime_error("option '" + name.substr(2) + "' requires a value");
  return arguments[++index];
}

void LogCommand::parseOption(const std::string& argument, size_t& index) {
  auto is = [&](const std::string& name) {
    return argument == name || startsWith(argument, name + "=");
  };

  if (argument.size() > 1 && argument[0] == '-' && std::isdigit(static_cast<unsigned char>(argument[1]))) {
    walkOptions.maxCount = parseLimit(argument.substr(1));
  } else if (argument == "-n") {
    if (index + 1 >= arguments.size()) throw std::runtime_error("switch `n' requires a value");
    walkOptions.maxCount = parseLimit(arguments[++index]);
  } else if (startsWith(argument, "-n")) {
    walkOptions.maxCount = parseLimit(argument.substr(2));
  } else if (is("--max-count")) {
    walkOptions.maxCount = parseLimit(requireValue("--max-count", argument, index));
  } else if (is("--skip")) {
    walkOptions.skip = parseCount(requireValue("--skip", argument, index));
  } else if (argument == "--oneline") {
    oneline = true;
    prettySpec = "oneline";
    abbrevCommit = true;
  } else if (argument == "--pretty") {
    prettySpec = "medium";
  } else if (startsWith(argument, "--pretty=")) {
    prettySpec = argument.substr(9);
  } else if (is("--format")) {
    prettySpec = requireValue("--format", argument, index);
  } else if (argument == "--abbrev-commit") {
    abbrevCommit = true;
  } else if (argument == "--no-abbrev-commit") {
    abbrevCommit = false;
  } else if (is("--date")) {
    dateSpec = requireValue("--date", argument, index);
  } else if (argument == "--decorate") {
    decorateSpec = "short";
  } else if (startsWith(argument, "--decorate=")) {
    decorateSpec = argument.substr(11);
  } else if (argument == "--no-decorate") {
    decorateSpec = "no";
  } else if (argument == "--graph") {
    graph = true;
  } else if (argument == "--topo-order") {
    walkOptions.sort = RevSort::Topo;
  } else if (argument == "--date-order") {
    walkOptions.sort = RevSort::Date;
  } else if (argument == "--reverse") {
    walkOptions.reverse = true;
  } else if (argument == "--first-parent") {
    walkOptions.firstParent = true;
  } else if (argument == "--all") {
    all = true;
  } else if (is("--author")) {
    walkOptions.authorPatterns.push_back(requireValue("--author", argument, index));
  } else if (is("--committer")) {
    walkOptions.committerPatterns.push_back(requireValue("--committer", argument, index));
  } else if (is("--grep")) {
    walkOptions.grepPatterns.push_back(requireValue("--grep", argument, index));
  } else if (argument == "-i" || argument == "--regexp-ignore-case") {
    walkOptions.ignoreCase = true;
  } else if (argument == "-E" || argument == "--extended-regexp") {
    walkOptions.extendedRegexp = true;
  } else if (argument == "-F" || argument == "--fixed-strings") {
    walkOptions.fixedStrings = true;
  } else if (argument == "--all-match") {
    walkOptions.allMatch = true;
  } else if (argument == "--invert-grep") {
    walkOptions.invertGrep = true;
  } else if (is("--since") || is("--after")) {
    sinceSpec = requireValue(is("--since") ? "--since" : "--after", argument, index);
  } else if (is("--until") || is("--before")) {
    untilSpec = requireValue(is("--until") ? "--until" : "--before", argument, index);
  } else if (argument == "--merges") {
    walkOptions.minParents = 2;
  } else if (argument == "--no-merges") {
    walkOptions.maxParents = 1;
  } else if (is("--min-parents")) {
    walkOptions.minParents = parseCount(requireValue("--min-parents", argument, index));
  } else if (is("--max-parents")) {
    walkOptions.maxParents = parseLimit(requireValue("--max-parents", argument, index));
  } else if (argument == "--color") {
    colorWhen = ColorWhen::Always;
  } else if (startsWith(argument, "--color=")) {
    auto when = parseColorWhen(argument.substr(8));
    if (!when) throw std::runtime_error("invalid color value: " + argument.substr(8));
    colorWhen = when;
  } else if (argument == "--no-color") {
    colorWhen = ColorWhen::Never;
  } else if (argument == "--no-pager" || argument == "-P") {
    noPager = true;
  } else {
    throw std::runtime_error("unrecognized argument: " + argument);
  }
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

  Pager pager;
  Pager::startForCommand(pager, config.get(), "log", noPager);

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
    shownOne = true;
    std::cout << out;
  }
  std::cout.flush();
  pager.finish();
  return 0;
}
