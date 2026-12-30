#include "commands/remote_command.h"
#include "commands/command_factory.h"
#include "core/refs.h"
#include <algorithm>
#include <iostream>
#include <regex>
#include <set>

namespace {
  constexpr int kMissingRemoteExitCode = 2;
  constexpr int kRemoteExistsExitCode = 3;

  const std::vector<std::string> kAddUsage = {
      "remote add [<options>] <name> <url>"};
  const std::vector<std::string> kRemoveUsage = {"remote remove <name>"};
  const std::vector<std::string> kRenameUsage = {"remote rename <old> <new>"};
  const std::vector<std::string> kSetUrlUsage = {
      "remote set-url [--push] <name> <newurl> [<oldurl>]",
      "remote set-url --add <name> <newurl>",
      "remote set-url --delete <name> <url>"};
  const std::vector<std::string> kGetUrlUsage = {"remote get-url [--push] [--all] <name>"};
  const std::vector<std::string> kShowUsage = {"remote show [<options>] <name>"};

  std::string padRight(const std::string& text, size_t width) {
    return text.size() >= width ? text : text + std::string(width - text.size(), ' ');
  }

  std::string shortBranch(const std::string& ref) {
    const std::string prefix = "refs/heads/";
    return ref.rfind(prefix, 0) == 0 ? ref.substr(prefix.size()) : ref;
  }

  std::string replaceRemotePrefix(const std::string& text, const std::string& oldName, const std::string& newName) {
    std::string from = "refs/remotes/" + oldName + "/";
    std::string to = "refs/remotes/" + newName + "/";
    std::string result = text;
    size_t position = result.find(from);
    if (position != std::string::npos) {
      result.replace(position, from.size(), to);
    }
    return result;
  }

  std::regex compilePattern(const std::string& pattern) {
    try {
      return std::regex(pattern, std::regex::extended);
    } catch (const std::regex_error&) {
      throw std::runtime_error("invalid pattern: " + pattern);
    }
  }
}

RemoteCommand::RemoteCommand() {
  setSpec({"remote", "Manage set of tracked repositories", usageLines()});
  addOption(std::make_unique<BoolOption>("-v", "--verbose", &verbose,
                                         "be verbose; must be placed before a subcommand"));
}

std::vector<std::string> RemoteCommand::usageLines() {
  return {"remote [-v | --verbose]",
          "remote add [-t <branch>] [-m <master>] [-f] [--tags | --no-tags] <name> <url>",
          "remote rename <old> <new>",
          "remote remove <name>",
          "remote [-v | --verbose] show [-n] <name>",
          "remote get-url [--push] [--all] <name>",
          "remote set-url [--push] <name> <newurl> [<oldurl>]",
          "remote set-url --add <name> <newurl>",
          "remote set-url --delete <name> <url>"};
}

void RemoteCommand::requireRemote(const std::string& name, bool withColon) const {
  if (!Remote::isConfigured(*config, name)) {
    std::string message = withColon ? "error: No such remote: '" + name + "'" : "error: No such remote '" + name + "'";
    throw CommandExit(kMissingRemoteExitCode, message);
  }
}

void RemoteCommand::validateName(const std::string& name) const {
  if (!Remote::isValidName(name)) {
    throw std::runtime_error("'" + name + "' is not a valid remote name");
  }
}

int RemoteCommand::listRemotes() {
  for (const auto& name : Remote::configuredNames(*config)) {
    if (!verbose) {
      std::cout << name << "\n";
      continue;
    }
    Remote remote = Remote::resolve(*config, name);
    if (remote.getUrls().empty()) {
      std::cout << name << "\t\n";
    } else {
      std::cout << name << "\t" << remote.getUrls().front() << " (fetch)\n";
    }
    for (const auto& url : remote.getPushUrls()) {
      std::cout << name << "\t" << url << " (push)\n";
    }
  }
  std::cout << std::flush;
  return 0;
}

int RemoteCommand::addRemote(const std::vector<std::string>& arguments) {
  bool fetch = false;
  bool tags = false;
  bool noTags = false;
  std::vector<std::string> tracks;
  std::string master;
  OptionList subOptions;
  subOptions.push_back(std::make_unique<BoolOption>("-f", "--fetch", &fetch, "fetch the remote branches"));
  subOptions.push_back(std::make_unique<BoolOption>("", "--tags", &tags,
                                                    "import all tags and associated objects when fetching"));
  subOptions.push_back(std::make_unique<BoolOption>("", "--no-tags", &noTags, "do not fetch any tag at all"));
  subOptions.push_back(std::make_unique<MultiStringOption>("-t", "--track", &tracks, "branch(es) to track",
                                                           "<branch>"));
  subOptions.push_back(std::make_unique<StringOption>("-m", "--master", &master, "master branch", "<branch>"));

  auto positional = parseSubcommandOptions(subOptions, arguments, kAddUsage);
  if (positional.size() != 2) {
    throw UsageError("", formatUsage(kAddUsage, subOptions));
  }
  const std::string& name = positional[0];
  const std::string& url = positional[1];

  validateName(name);
  if (Remote::isConfigured(*config, name)) {
    throw CommandExit(kRemoteExistsExitCode, "error: remote " + name + " already exists.");
  }

  std::string prefix = "remote." + name + ".";
  config->set(prefix + "url", url);
  if (tracks.empty()) {
    config->add(prefix + "fetch", Refspec::defaultFetch(name).toString());
  } else {
    for (const auto& branch : tracks) {
      config->add(prefix + "fetch", "+refs/heads/" + branch + ":refs/remotes/" + name + "/" + branch);
    }
  }
  if (tags) {
    config->set(prefix + "tagOpt", "--tags");
  } else if (noTags) {
    config->set(prefix + "tagOpt", "--no-tags");
  }
  if (!master.empty()) {
    Refs(gitPath).updateSymbolicRef("refs/remotes/" + name + "/HEAD", "refs/remotes/" + name + "/" + master);
  }

  if (fetch) {
    std::unique_ptr<Command> fetchCommand = CommandFactory::create("fetch");
    int result = 1;
    if (fetchCommand) {
      std::vector<std::string> fetchArguments = {"fetch", name};
      std::vector<char*> argv;
      for (auto& argument : fetchArguments) {
        argv.push_back(argument.data());
      }
      result = fetchCommand->run(static_cast<int>(argv.size()), argv.data());
    }
    if (result != 0) {
      throw CommandExit(1, "error: Could not fetch " + name);
    }
  }
  return 0;
}

int RemoteCommand::removeRemote(const std::vector<std::string>& arguments) {
  OptionList subOptions;
  auto positional = parseSubcommandOptions(subOptions, arguments, kRemoveUsage);
  if (positional.size() != 1) {
    throw UsageError("", formatUsage(kRemoveUsage, subOptions));
  }
  const std::string& name = positional[0];
  requireRemote(name, true);

  for (const auto& branch : config->subsections("branch")) {
    std::string prefix = "branch." + branch + ".";
    if (config->get(prefix + "remote") == name) {
      config->unsetAll(prefix + "remote");
      config->unsetAll(prefix + "merge");
    }
    if (config->get(prefix + "pushremote") == name) {
      config->unsetAll(prefix + "pushremote");
    }
  }

  Refs refs(gitPath);
  std::string refPrefix = "refs/remotes/" + name + "/";
  for (const auto& ref : refs.list(refPrefix)) {
    try {
      refs.deleteRef(ref.name);
    } catch (const RefError&) {
    }
  }
  std::error_code ignored;
  fs::remove_all(gitPath / "refs" / "remotes" / name, ignored);

  config->removeSection("remote." + name);
  return 0;
}

int RemoteCommand::renameRemote(const std::vector<std::string>& arguments) {
  OptionList subOptions;
  auto positional = parseSubcommandOptions(subOptions, arguments, kRenameUsage);
  if (positional.size() != 2) {
    throw UsageError("", formatUsage(kRenameUsage, subOptions));
  }
  const std::string& oldName = positional[0];
  const std::string& newName = positional[1];

  requireRemote(oldName, true);
  validateName(newName);
  if (Remote::isConfigured(*config, newName)) {
    throw CommandExit(kRemoteExistsExitCode, "error: remote " + newName + " already exists.");
  }

  std::vector<std::string> fetchSpecs = config->getAll("remote." + oldName + ".fetch");
  config->renameSection("remote." + oldName, "remote." + newName);
  if (!fetchSpecs.empty()) {
    config->unsetAll("remote." + newName + ".fetch");
    for (const auto& spec : fetchSpecs) {
      config->add("remote." + newName + ".fetch", replaceRemotePrefix(spec, oldName, newName));
    }
  }

  for (const auto& branch : config->subsections("branch")) {
    std::string prefix = "branch." + branch + ".";
    if (config->get(prefix + "remote") == oldName) {
      config->set(prefix + "remote", newName);
    }
    if (config->get(prefix + "pushremote") == oldName) {
      config->set(prefix + "pushremote", newName);
    }
  }

  Refs refs(gitPath);
  std::string oldPrefix = "refs/remotes/" + oldName + "/";
  std::vector<RefEntry> symbolic;
  for (const auto& ref : refs.list(oldPrefix)) {
    if (!ref.symbolicTarget.empty()) {
      symbolic.push_back(ref);
      continue;
    }
    refs.updateRef(replaceRemotePrefix(ref.name, oldName, newName), ref.oid);
    refs.deleteRef(ref.name);
  }
  for (const auto& ref : symbolic) {
    refs.deleteRef(ref.name);
    refs.updateSymbolicRef(replaceRemotePrefix(ref.name, oldName, newName),
                           replaceRemotePrefix(ref.symbolicTarget, oldName, newName));
  }
  return 0;
}

int RemoteCommand::setUrl(const std::vector<std::string>& arguments) {
  bool push = false;
  bool add = false;
  bool remove = false;
  OptionList subOptions;
  subOptions.push_back(std::make_unique<BoolOption>("", "--push", &push, "manipulate push URLs"));
  subOptions.push_back(std::make_unique<BoolOption>("", "--add", &add, "add URL"));
  subOptions.push_back(std::make_unique<BoolOption>("", "--delete", &remove, "delete URLs"));

  auto positional = parseSubcommandOptions(subOptions, arguments, kSetUrlUsage);
  bool validCount = (add || remove) ? positional.size() == 2 : positional.size() == 2 || positional.size() == 3;
  if ((add && remove) || !validCount) {
    throw UsageError(add && remove ? "options '--add' and '--delete' cannot be used together" : "",
                     formatUsage(kSetUrlUsage, subOptions));
  }

  const std::string& name = positional[0];
  const std::string& url = positional[1];
  requireRemote(name, false);
  std::string key = "remote." + name + (push ? ".pushurl" : ".url");

  if (add) {
    config->add(key, url);
    return 0;
  }

  if (remove) {
    std::regex pattern = compilePattern(url);
    auto matches = [&pattern](const std::string& value) { return std::regex_search(value, pattern); };
    std::vector<std::string> values = config->getAll(key);
    size_t matching = static_cast<size_t>(std::count_if(values.begin(), values.end(), matches));
    if (!push && matching > 0 && matching == values.size()) {
      throw std::runtime_error("Will not delete all non-push URLs");
    }
    if (config->unsetMatching(key, matches) == 0) {
      throw std::runtime_error("could not unset '" + key + "'");
    }
    return 0;
  }

  if (positional.size() == 3) {
    std::regex pattern = compilePattern(positional[2]);
    auto matches = [&pattern](const std::string& value) { return std::regex_search(value, pattern); };
    if (config->replaceMatching(key, url, matches) == 0) {
      throw std::runtime_error("No such URL found: " + positional[2]);
    }
    return 0;
  }

  config->set(key, url);
  return 0;
}

int RemoteCommand::getUrl(const std::vector<std::string>& arguments) {
  bool push = false;
  bool all = false;
  OptionList subOptions;
  subOptions.push_back(std::make_unique<BoolOption>("", "--push", &push, "query push URLs rather than fetch URLs"));
  subOptions.push_back(std::make_unique<BoolOption>("", "--all", &all, "return all URLs"));

  auto positional = parseSubcommandOptions(subOptions, arguments, kGetUrlUsage);
  if (positional.size() != 1) {
    throw UsageError("", formatUsage(kGetUrlUsage, subOptions));
  }
  const std::string& name = positional[0];
  requireRemote(name, false);

  Remote remote = Remote::resolve(*config, name);
  const std::vector<std::string>& urls = push ? remote.getPushUrls() : remote.getUrls();
  if (urls.empty()) {
    throw std::runtime_error("no URLs configured for remote '" + name + "'");
  }
  if (all) {
    for (const auto& url : urls) {
      std::cout << url << "\n";
    }
  } else {
    std::cout << urls.front() << "\n";
  }
  std::cout << std::flush;
  return 0;
}

void RemoteCommand::showOne(const std::string& name) {
  Remote remote = Remote::resolve(*config, name);
  std::cout << "* remote " << name << "\n";
  std::cout << "  Fetch URL: " << (remote.getUrls().empty() ? "(no URL)" : remote.getUrls().front()) << "\n";
  if (remote.getPushUrls().empty()) {
    std::cout << "  Push  URL: (no URL)\n";
  }
  for (const auto& url : remote.getPushUrls()) {
    std::cout << "  Push  URL: " << url << "\n";
  }
  std::cout << "  HEAD branch: (not queried)\n";

  std::set<std::string> remoteBranches;
  if (!remote.getFetchRefspecs().empty()) {
    for (const auto& ref : Refs(gitPath).list("refs/remotes/")) {
      for (const auto& spec : remote.getFetchRefspecs()) {
        if (auto source = spec.mapToSource(ref.name)) {
          remoteBranches.insert(shortBranch(*source));
          break;
        }
      }
    }
  }
  if (!remoteBranches.empty()) {
    std::cout << (remoteBranches.size() == 1 ? "  Remote branch:" : "  Remote branches:") << " (status not queried)\n";
    for (const auto& branch : remoteBranches) {
      std::cout << "    " << branch << "\n";
    }
  }

  struct PullInfo {
    std::string branch;
    std::string merge;
    bool rebase;
  };
  std::vector<PullInfo> pulls;
  for (const auto& branch : config->subsections("branch")) {
    std::string prefix = "branch." + branch + ".";
    auto merge = config->get(prefix + "merge");
    if (config->get(prefix + "remote") != name || !merge) {
      continue;
    }
    bool rebase = false;
    try {
      rebase = config->getBool(prefix + "rebase").value_or(false);
    } catch (const ConfigError&) {
      rebase = true;
    }
    pulls.push_back({branch, shortBranch(*merge), rebase});
  }
  std::sort(pulls.begin(), pulls.end(), [](const PullInfo& a, const PullInfo& b) { return a.branch < b.branch; });
  if (!pulls.empty()) {
    size_t width = 0;
    bool anyRebase = false;
    for (const auto& pull : pulls) {
      width = std::max(width, pull.branch.size());
      anyRebase = anyRebase || pull.rebase;
    }
    std::cout << (pulls.size() == 1 ? "  Local branch configured for 'git pull':\n"
                                    : "  Local branches configured for 'git pull':\n");
    for (const auto& pull : pulls) {
      std::cout << "    " << padRight(pull.branch, width) << " "
                << (pull.rebase ? "rebases onto remote " : anyRebase ? " merges with remote " : "merges with remote ") << pull.merge << "\n";
    }
  }

  const auto& pushSpecs = remote.getPushRefspecs();
  if (pushSpecs.empty()) {
    std::cout << "  Local ref configured for 'git push' (status not queried):\n"
              << "    (matching) pushes to (matching)\n";
  } else {
    size_t width = 0;
    for (const auto& spec : pushSpecs) {
      width = std::max(width, spec.source.size());
    }
    std::cout << (pushSpecs.size() == 1 ? "  Local ref configured for 'git push' (status not queried):\n"
                                        : "  Local refs configured for 'git push' (status not queried):\n");
    for (const auto& spec : pushSpecs) {
      std::string destination = spec.destination.empty() ? spec.source : spec.destination;
      std::cout << "    " << padRight(spec.source, width) << (spec.force ? " forces to " : " pushes to ")
                << destination << "\n";
    }
  }
  std::cout << std::flush;
}

int RemoteCommand::showRemote(const std::vector<std::string>& arguments) {
  bool noQuery = false;
  OptionList subOptions;
  subOptions.push_back(std::make_unique<BoolOption>("-n", "", &noQuery, "do not query remotes"));
  auto positional = parseSubcommandOptions(subOptions, arguments, kShowUsage);
  if (positional.empty()) {
    throw UsageError("", formatUsage(kShowUsage, subOptions));
  }
  for (const auto& name : positional) {
    showOne(name);
  }
  return 0;
}

int RemoteCommand::execute() {
  if (positionalArgs.empty()) {
    return listRemotes();
  }

  const std::string& subcommand = positionalArgs[0];
  std::vector<std::string> rest(positionalArgs.begin() + 1, positionalArgs.end());

  if (subcommand == "add") return addRemote(rest);
  if (subcommand == "remove" || subcommand == "rm") return removeRemote(rest);
  if (subcommand == "rename") return renameRemote(rest);
  if (subcommand == "set-url") return setUrl(rest);
  if (subcommand == "get-url") return getUrl(rest);
  if (subcommand == "show") return showRemote(rest);

  usageError("unknown subcommand: `" + subcommand + "'");
}
