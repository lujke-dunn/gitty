#include "commands/push_command.h"
#include "commands/command_option.h"
#include "core/database.h"
#include "core/object_parser.h"
#include "core/object_walker.h"
#include "core/pack.h"
#include "core/refs.h"
#include "core/rev_walk.h"
#include "core/revision.h"
#include "core/transport.h"
#include <iomanip>
#include <iostream>
#include <set>
#include <sstream>

namespace {
  constexpr size_t kAbbrevLength = 7;
  constexpr int kSummaryWidth = 2 * kAbbrevLength + 3;
  constexpr int kRejectedExitCode = 1;

  class PushRefError : public std::runtime_error {
    public:
      explicit PushRefError(const std::string& message) : std::runtime_error(message) {}
  };

  bool startsWith(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
  }

  std::string abbreviate(const std::string& oid) {
    return oid.substr(0, kAbbrevLength);
  }

  bool isRejected(PushCommand::UpdateStatus status) {
    using Status = PushCommand::UpdateStatus;
    return status == Status::RejectNonFastForward || status == Status::RejectFetchFirst ||
           status == Status::RejectAlreadyExists || status == Status::RejectStale ||
           status == Status::RemoteRejected;
  }

  bool succeeded(PushCommand::UpdateStatus status) {
    return status == PushCommand::UpdateStatus::Ok || status == PushCommand::UpdateStatus::UpToDate;
  }

  std::string peelToCommit(const Database& database, std::string oid, std::vector<std::string>* tagChain = nullptr) {
    for (int depth = 0; depth < 64; ++depth) {
      RawObject object = database.read(oid);
      if (object.type != "tag") {
        return object.type == "commit" ? oid : "";
      }
      if (tagChain) tagChain->push_back(oid);
      oid = parseTag(object.content).object;
    }
    return "";
  }

  void writeHint(const std::string& text) {
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
      std::cerr << "hint: " << line << std::endl;
    }
  }
}

PushCommand::PushCommand() {
  addOption(std::make_unique<BoolOption>("-f", "--force", &force, "force updates"));
  addOption(std::make_unique<CallbackOption>(
      "", "--force-with-lease", "require old value of ref to be at this value", ArgumentMode::Optional,
      [this](const std::optional<std::string>& value) {
        if (!value || value->empty()) {
          leaseAll = true;
          return;
        }
        size_t colon = value->find(':');
        Lease lease;
        lease.refName = value->substr(0, colon);
        if (colon != std::string::npos) {
          lease.expected = value->substr(colon + 1);
        }
        leases.push_back(lease);
      },
      [this] {
        leaseAll = false;
        leases.clear();
      },
      "<refname>:<expect>"));
  addOption(std::make_unique<BoolOption>("-u", "--set-upstream", &setUpstream, "set upstream for git pull/status"));
  addOption(std::make_unique<BoolOption>("-d", "--delete", &deleteRefs, "delete refs"));
  addOption(std::make_unique<BoolOption>("", "--tags", &pushTags, "push tags (can't be used with --all or --mirror)"));
  addOption(std::make_unique<BoolOption>("-n", "--dry-run", &dryRun, "dry run"));
  addOption(std::make_unique<BoolOption>("-v", "--verbose", &verbose, "be more verbose"));
  addOption(std::make_unique<BoolOption>("-q", "--quiet", &quiet, "be more quiet"));
}

std::string PushCommand::shortRefName(const std::string& refName) {
  for (const char* prefix : {"refs/heads/", "refs/tags/", "refs/remotes/"}) {
    if (startsWith(refName, prefix)) {
      return refName.substr(std::string(prefix).size());
    }
  }
  return refName;
}

bool PushCommand::isFastForward(const Database& database, const std::string& oldOid, const std::string& newOid) {
  try {
    std::string from = peelToCommit(database, oldOid);
    std::string to = peelToCommit(database, newOid);
    return !from.empty() && !to.empty() && isAncestor(database, from, to);
  } catch (const std::exception&) {
    return false;
  }
}

void PushCommand::resolveDestination(const std::vector<std::string>& arguments, std::vector<std::string>& refspecTexts) {
  Refs refs(gitPath);
  std::string branch = refs.getCurrentBranch();

  if (arguments.empty()) {
    std::optional<std::string> chosen;
    if (!branch.empty()) {
      chosen = config->get("branch." + branch + ".pushRemote");
    }
    if (!chosen) chosen = config->get("remote.pushDefault");
    if (!chosen && !branch.empty()) chosen = config->get("branch." + branch + ".remote");
    remoteName = chosen.value_or("origin");
    if (!config->get("remote." + remoteName + ".url")) {
      throw std::runtime_error("No configured push destination.\n"
                               "Either specify the URL from the command-line or configure a remote repository using\n\n"
                               "    gitty remote add <name> <url>\n\n"
                               "and then push using the remote name\n\n"
                               "    gitty push <name>\n");
    }
  } else {
    remoteName = arguments[0];
    refspecTexts.assign(arguments.begin() + 1, arguments.end());
  }

  if (auto url = config->get("remote." + remoteName + ".url")) {
    namedRemote = true;
    remoteUrl = config->get("remote." + remoteName + ".pushurl").value_or(*url);
    for (const auto& fetch : config->getAll("remote." + remoteName + ".fetch")) {
      try {
        trackingRefspecs.push_back(Refspec::parse(fetch));
      } catch (const RefspecError&) {
      }
    }
    return;
  }

  std::error_code error;
  bool looksLikeUrl = remoteName.find('/') != std::string::npos || remoteName.find(':') != std::string::npos ||
                      fs::is_directory(remoteName, error);
  if (!looksLikeUrl) {
    throw std::runtime_error("'" + remoteName + "' does not appear to be a git repository\n"
                             "fatal: Could not read from remote repository.\n\n"
                             "Please make sure you have the correct access rights\n"
                             "and the repository exists.");
  }
  remoteUrl = remoteName;
  namedRemote = false;
}

std::vector<std::string> PushCommand::defaultRefspecs() const {
  if (auto configured = config->getAll("remote." + remoteName + ".push"); namedRemote && !configured.empty()) {
    return configured;
  }

  Refs refs(gitPath);
  std::string branch = refs.getCurrentBranch();
  if (branch.empty()) {
    throw std::runtime_error("You are not currently on a branch.\n"
                             "To push the history leading to the current (detached HEAD)\n"
                             "state now, use\n\n"
                             "    gitty push " + remoteName + " HEAD:<name-of-remote-branch>\n");
  }

  std::string localRef = "refs/heads/" + branch;
  auto upstreamRemote = config->get("branch." + branch + ".remote");
  auto upstreamMerge = config->get("branch." + branch + ".merge");
  bool triangular = remoteName != upstreamRemote.value_or("origin");

  if (triangular || (setUpstream && !upstreamMerge)) {
    return {localRef + ":" + localRef};
  }
  if (!upstreamMerge || upstreamRemote.value_or("") != remoteName) {
    throw std::runtime_error("The current branch " + branch + " has no upstream branch.\n"
                             "To push the current branch and set the remote as upstream, use\n\n"
                             "    gitty push --set-upstream " + remoteName + " " + branch + "\n");
  }
  if (*upstreamMerge != localRef) {
    throw std::runtime_error("The upstream branch of your current branch does not match\n"
                             "the name of your current branch.  To push to the upstream branch\n"
                             "on the remote, use\n\n"
                             "    gitty push " + remoteName + " HEAD:" + shortRefName(*upstreamMerge) + "\n\n"
                             "To push to the branch of the same name on the remote, use\n\n"
                             "    gitty push " + remoteName + " HEAD\n");
  }
  return {localRef + ":" + *upstreamMerge};
}

std::string PushCommand::expandDestination(const std::string& destination, const std::string& localRef,
                                           const RefAdvertisement& advertisement) const {
  if (startsWith(destination, "refs/")) {
    return destination;
  }
  for (const auto& candidate : {"refs/" + destination, "refs/tags/" + destination, "refs/heads/" + destination,
                                "refs/remotes/" + destination}) {
    if (advertisement.find(candidate)) {
      return candidate;
    }
  }
  if (startsWith(localRef, "refs/heads/")) {
    return "refs/heads/" + destination;
  }
  if (startsWith(localRef, "refs/tags/")) {
    return "refs/tags/" + destination;
  }
  throw PushRefError("The destination you provided is not a full refname (i.e.,\n"
                     "starting with \"refs/\") and it does not match an existing ref on the remote: '" +
                     destination + "'");
}

void PushCommand::addUpdatesForRefspec(const Refspec& refspec, const RefAdvertisement& advertisement,
                                       std::vector<PlannedUpdate>& updates) const {
  Refs refs(gitPath);
  RevisionResolver resolver(gitPath);
  bool forced = refspec.force || force;

  auto append = [&updates, &advertisement](PlannedUpdate update) {
    for (const auto& existing : updates) {
      if (existing.remoteRef == update.remoteRef) {
        return;
      }
    }
    update.oldOid = advertisement.find(update.remoteRef).value_or(protocol::kZeroOid);
    updates.push_back(std::move(update));
  };

  if (refspec.isDelete()) {
    std::string target = refspec.destination;
    if (!startsWith(target, "refs/")) {
      for (const auto& candidate : {"refs/" + target, "refs/tags/" + target, "refs/heads/" + target}) {
        if (advertisement.find(candidate)) {
          target = candidate;
          break;
        }
      }
    }
    if (!advertisement.find(target)) {
      throw PushRefError("unable to delete '" + refspec.destination + "': remote ref does not exist");
    }
    PlannedUpdate update;
    update.remoteRef = target;
    update.newOid = protocol::kZeroOid;
    update.force = forced;
    append(update);
    return;
  }

  if (refspec.pattern) {
    std::string prefix = refspec.source.substr(0, refspec.source.find('*'));
    for (const auto& ref : refs.list(prefix)) {
      if (!refspec.matchesSource(ref.name)) {
        continue;
      }
      auto destination = refspec.hasColon ? refspec.mapToDestination(ref.name) : std::optional<std::string>(ref.name);
      if (!destination || !ref.symbolicTarget.empty()) {
        continue;
      }
      PlannedUpdate update;
      update.source = ref.name;
      update.localRef = ref.name;
      update.remoteRef = *destination;
      update.newOid = ref.oid;
      update.force = forced;
      append(update);
    }
    return;
  }

  PlannedUpdate update;
  update.source = refspec.source;
  update.force = forced;
  if (refspec.source == "HEAD" || refspec.source == "@") {
    update.newOid = refs.getHeadCommit();
    std::string branch = refs.getCurrentBranch();
    if (!branch.empty()) {
      update.localRef = "refs/heads/" + branch;
    }
  } else if (auto refName = resolver.resolveRefName(refspec.source)) {
    update.localRef = *refName;
    update.newOid = refs.resolve(*refName).value_or("");
  } else {
    try {
      update.newOid = resolver.resolve(refspec.source);
    } catch (const std::exception&) {
      throw PushRefError("src refspec " + refspec.source + " does not match any");
    }
  }
  if (update.newOid.empty()) {
    throw PushRefError("src refspec " + refspec.source + " does not match any");
  }

  if (refspec.destination.empty()) {
    if (update.localRef.empty()) {
      throw PushRefError("The destination you provided is not a full refname (i.e.,\n"
                         "starting with \"refs/\"). Use '" + refspec.source + ":refs/heads/<name>'");
    }
    update.remoteRef = update.localRef;
  } else {
    update.remoteRef = expandDestination(refspec.destination, update.localRef, advertisement);
  }
  if (!Refs::isValidRefName(update.remoteRef)) {
    throw PushRefError("invalid destination ref '" + update.remoteRef + "'");
  }
  append(update);
}

std::vector<PushCommand::PlannedUpdate> PushCommand::planUpdates(const std::vector<std::string>& refspecTexts,
                                                                 const RefAdvertisement& advertisement) const {
  std::vector<PlannedUpdate> updates;
  for (const auto& text : refspecTexts) {
    Refspec refspec;
    try {
      refspec = Refspec::parsePush(text);
    } catch (const RefspecError& error) {
      throw PushRefError(error.what());
    }
    addUpdatesForRefspec(refspec, advertisement, updates);
  }
  return updates;
}

std::optional<std::string> PushCommand::trackingRefFor(const std::string& remoteRef) const {
  if (!namedRemote) {
    return std::nullopt;
  }
  return mapThroughRefspecs(trackingRefspecs, remoteRef);
}

std::optional<std::string> PushCommand::leaseExpectation(const std::string& remoteRef) const {
  auto refMatches = [&remoteRef](const std::string& name) {
    if (name == remoteRef) {
      return true;
    }
    for (const char* prefix : {"refs/", "refs/heads/", "refs/tags/", "refs/remotes/"}) {
      if (remoteRef == prefix + name) {
        return true;
      }
    }
    return false;
  };
  auto tracked = [this, &remoteRef]() {
    std::string expected = protocol::kZeroOid;
    if (auto tracking = trackingRefFor(remoteRef)) {
      expected = Refs(gitPath).resolve(*tracking).value_or(protocol::kZeroOid);
    }
    return expected;
  };
  for (auto it = leases.rbegin(); it != leases.rend(); ++it) {
    if (!refMatches(it->refName)) {
      continue;
    }
    if (!it->expected) {
      return tracked();
    }
    if (it->expected->empty()) {
      return std::string(protocol::kZeroOid);
    }
    if (it->expected->size() == 40 && it->expected->find_first_not_of("0123456789abcdef") == std::string::npos) {
      return *it->expected;
    }
    try {
      return RevisionResolver(gitPath).resolve(*it->expected);
    } catch (const std::exception&) {
      throw std::runtime_error("cannot parse expected object name '" + *it->expected + "'");
    }
  }
  if (leaseAll) {
    return tracked();
  }
  return std::nullopt;
}

void PushCommand::classify(PlannedUpdate& update, const Database& database) const {
  if (update.isDelete()) {
    update.status = UpdateStatus::Pending;
    return;
  }
  if (update.oldOid == update.newOid) {
    update.status = UpdateStatus::UpToDate;
    return;
  }

  bool allowForce = update.force;
  std::optional<std::string> lease = update.force ? std::nullopt : leaseExpectation(update.remoteRef);
  if (lease) {
    const std::string& expected = *lease;
    if (expected != update.oldOid) {
      update.status = UpdateStatus::RejectStale;
      return;
    }
    allowForce = true;
  }

  if (protocol::isZeroOid(update.oldOid)) {
    update.status = UpdateStatus::Pending;
    return;
  }

  if (startsWith(update.remoteRef, "refs/tags/")) {
    if (!allowForce) {
      update.status = UpdateStatus::RejectAlreadyExists;
      return;
    }
    update.forcedUpdate = true;
  } else if (!database.exists(update.oldOid)) {
    if (!allowForce) {
      update.status = UpdateStatus::RejectFetchFirst;
      return;
    }
    update.forcedUpdate = true;
  } else if (!isFastForward(database, update.oldOid, update.newOid)) {
    if (!allowForce) {
      update.status = UpdateStatus::RejectNonFastForward;
      return;
    }
    update.forcedUpdate = true;
  }
  update.status = UpdateStatus::Pending;
}

std::string PushCommand::buildPack(const std::vector<PlannedUpdate>& updates, const RefAdvertisement& advertisement,
                                   const Database& database, size_t& objectCount) const {
  std::set<std::string> remoteOids;
  std::set<std::string> haves;
  for (const auto& ref : advertisement.refs) {
    for (const auto& oid : {ref.oid, ref.peeled}) {
      if (oid.empty() || !database.exists(oid)) {
        continue;
      }
      remoteOids.insert(oid);
      try {
        std::string commit = peelToCommit(database, oid);
        if (!commit.empty()) {
          haves.insert(commit);
        }
      } catch (const std::exception&) {
      }
    }
  }

  ObjectWalker walker(gitPath);
  PackWriter writer(database);
  for (const auto& update : updates) {
    if (update.status != UpdateStatus::Pending || update.isDelete() || remoteOids.count(update.newOid)) {
      continue;
    }
    std::vector<std::string> tags;
    std::string commit = peelToCommit(database, update.newOid, &tags);
    for (const auto& tag : tags) {
      if (!remoteOids.count(tag)) {
        writer.addObject(tag);
      }
    }
    if (commit.empty()) {
      std::string target = tags.empty() ? update.newOid : parseTag(database.read(tags.back()).content).object;
      if (database.read(target).type != "blob") {
        throw std::runtime_error("cannot push " + update.newOid + ": only commits, tags and blobs can be pushed");
      }
      writer.addObject(target);
      continue;
    }
    for (const auto& oid : walker.collectObjects(commit, haves)) {
      writer.addObject(oid);
    }
  }
  objectCount = writer.objectCount();
  return writer.write();
}

void PushCommand::updateTrackingRefs(const std::vector<PlannedUpdate>& updates) {
  Refs refs(gitPath);
  for (const auto& update : updates) {
    if (!succeeded(update.status)) {
      continue;
    }
    auto tracking = trackingRefFor(update.remoteRef);
    if (!tracking) {
      continue;
    }
    if (update.isDelete()) {
      if (refs.exists(*tracking)) {
        refs.deleteRef(*tracking);
      }
    } else {
      refs.updateRef(*tracking, update.newOid);
    }
  }
}

void PushCommand::configureUpstream(const std::vector<PlannedUpdate>& updates) {
  for (const auto& update : updates) {
    if (!succeeded(update.status) || update.isDelete() || !startsWith(update.localRef, "refs/heads/") ||
        !startsWith(update.remoteRef, "refs/heads/")) {
      continue;
    }
    std::string branch = shortRefName(update.localRef);
    config->set("branch." + branch + ".remote", remoteName);
    config->set("branch." + branch + ".merge", update.remoteRef);
    if (!quiet) {
      std::cout << "branch '" << branch << "' set up to track '" << remoteName << "/"
                << shortRefName(update.remoteRef) << "'." << std::endl;
    }
  }
}

void PushCommand::printSummary(const std::vector<PlannedUpdate>& updates, const std::string& displayUrl) const {
  std::vector<std::string> lines;
  for (const auto& update : updates) {
    bool rejected = isRejected(update.status);
    if (quiet && !rejected) continue;
    if (update.status == UpdateStatus::UpToDate && !verbose) continue;

    char flag = ' ';
    std::string summary;
    std::string reason;
    std::string from = update.localRef.empty() ? update.source : shortRefName(update.localRef);
    std::string to = shortRefName(update.remoteRef);

    switch (update.status) {
      case UpdateStatus::UpToDate:
        flag = '=';
        summary = "[up to date]";
        break;
      case UpdateStatus::RejectNonFastForward:
        flag = '!';
        summary = "[rejected]";
        reason = "non-fast-forward";
        break;
      case UpdateStatus::RejectFetchFirst:
        flag = '!';
        summary = "[rejected]";
        reason = "fetch first";
        break;
      case UpdateStatus::RejectAlreadyExists:
        flag = '!';
        summary = "[rejected]";
        reason = "already exists";
        break;
      case UpdateStatus::RejectStale:
        flag = '!';
        summary = "[rejected]";
        reason = "stale info";
        break;
      case UpdateStatus::RemoteRejected:
        flag = '!';
        summary = "[remote rejected]";
        reason = update.remoteReason;
        break;
      default:
        if (update.isDelete()) {
          flag = '-';
          summary = "[deleted]";
        } else if (protocol::isZeroOid(update.oldOid)) {
          flag = '*';
          if (startsWith(update.remoteRef, "refs/tags/")) summary = "[new tag]";
          else if (startsWith(update.remoteRef, "refs/heads/")) summary = "[new branch]";
          else summary = "[new reference]";
        } else if (update.forcedUpdate) {
          flag = '+';
          summary = abbreviate(update.oldOid) + "..." + abbreviate(update.newOid);
          reason = "forced update";
        } else {
          summary = abbreviate(update.oldOid) + ".." + abbreviate(update.newOid);
        }
        break;
    }

    std::ostringstream line;
    line << ' ' << flag << ' ' << std::left << std::setw(kSummaryWidth) << summary << ' ';
    if (update.isDelete() || from.empty()) {
      line << to;
    } else {
      line << from << " -> " << to;
    }
    if (!reason.empty()) {
      line << " (" << reason << ")";
    }
    lines.push_back(line.str());
  }

  if (lines.empty()) {
    if (!quiet) {
      std::cerr << "Everything up-to-date" << std::endl;
    }
    return;
  }
  std::cerr << "To " << displayUrl << std::endl;
  for (const auto& line : lines) {
    std::cerr << line << std::endl;
  }
}

void PushCommand::printRejectionHints(const std::vector<PlannedUpdate>& updates) const {
  std::string currentRef = "refs/heads/" + Refs(gitPath).getCurrentBranch();
  bool nonFastForwardCurrent = false;
  bool nonFastForwardOther = false;
  bool fetchFirst = false;
  bool alreadyExists = false;
  for (const auto& update : updates) {
    if (update.status == UpdateStatus::RejectNonFastForward) {
      (update.localRef == currentRef ? nonFastForwardCurrent : nonFastForwardOther) = true;
    }
    fetchFirst = fetchFirst || update.status == UpdateStatus::RejectFetchFirst;
    alreadyExists = alreadyExists || update.status == UpdateStatus::RejectAlreadyExists;
  }

  const std::string seeAlso = "See the 'Note about fast-forwards' in 'gitty push --help' for details.";
  if (nonFastForwardCurrent) {
    writeHint("Updates were rejected because the tip of your current branch is behind\n"
              "its remote counterpart. If you want to integrate the remote changes,\n"
              "use 'gitty pull' before pushing again.\n" + seeAlso);
  } else if (nonFastForwardOther) {
    writeHint("Updates were rejected because a pushed branch tip is behind its remote\n"
              "counterpart. If you want to integrate the remote changes, use 'gitty pull'\n"
              "before pushing again.\n" + seeAlso);
  } else if (fetchFirst) {
    writeHint("Updates were rejected because the remote contains work that you do not\n"
              "have locally. This is usually caused by another repository pushing to\n"
              "the same ref. If you want to integrate the remote changes, use\n"
              "'gitty pull' before pushing again.\n" + seeAlso);
  } else if (alreadyExists) {
    writeHint("Updates were rejected because the tag already exists in the remote.");
  }
}

int PushCommand::execute() {
  if (verbose && quiet) {
    quiet = false;
  }

  std::vector<std::string> refspecTexts;
  resolveDestination(positionalArgs, refspecTexts);

  if (deleteRefs) {
    if (refspecTexts.empty()) {
      throw std::runtime_error("--delete doesn't make sense without any refs");
    }
    for (auto& text : refspecTexts) {
      if (text.find(':') != std::string::npos) {
        throw std::runtime_error("--delete only accepts plain target ref names");
      }
      text = ":" + text;
    }
  }
  if (refspecTexts.empty() && !pushTags) {
    refspecTexts = defaultRefspecs();
  }
  if (pushTags) {
    refspecTexts.push_back(std::string(force ? "+" : "") + "refs/tags/*:refs/tags/*");
  }

  std::unique_ptr<Transport> transport = openTransport(remoteUrl, config.get());
  std::string displayUrl = transport->displayUrl();
  if (verbose) {
    std::cerr << "Pushing to " << displayUrl << std::endl;
  }

  RefAdvertisement advertisement = transport->advertisedRefs(Service::ReceivePack);
  Database database(dbPath);

  std::vector<PlannedUpdate> updates;
  try {
    updates = planUpdates(refspecTexts, advertisement);
  } catch (const PushRefError& error) {
    std::cerr << "error: " << error.what() << std::endl;
    std::cerr << "error: failed to push some refs to '" << displayUrl << "'" << std::endl;
    return kRejectedExitCode;
  }

  std::vector<RefUpdate> commands;
  bool needsPack = false;
  for (auto& update : updates) {
    classify(update, database);
    if (update.status == UpdateStatus::Pending) {
      commands.push_back({update.oldOid, update.newOid, update.remoteRef});
      needsPack = needsPack || !update.isDelete();
    }
  }

  if (!commands.empty()) {
    if (dryRun) {
      for (auto& update : updates) {
        if (update.status == UpdateStatus::Pending) update.status = UpdateStatus::Ok;
      }
    } else {
      std::optional<std::string> pack;
      if (needsPack) {
        size_t objectCount = 0;
        pack = buildPack(updates, advertisement, database, objectCount);
        if (verbose) {
          std::cerr << "Total " << objectCount << " (delta 0), reused 0 (delta 0), pack-reused 0" << std::endl;
        }
      }

      SendPackOptions options;
      options.quiet = quiet;
      ReportStatus report = transport->sendPack(advertisement, commands, pack, options);
      if (!report.unpackOk) {
        std::cerr << "error: remote unpack failed: " << report.unpackError << std::endl;
      }
      for (auto& update : updates) {
        if (update.status != UpdateStatus::Pending) continue;
        const RefStatus* status = report.find(update.remoteRef);
        if (status && status->ok && report.unpackOk) {
          update.status = UpdateStatus::Ok;
        } else {
          update.status = UpdateStatus::RemoteRejected;
          update.remoteReason = status ? (status->ok ? "unpacker error" : status->reason)
                                       : (report.unpackOk ? "remote failed to report status" : "unpacker error");
        }
      }
      updateTrackingRefs(updates);
    }
  } else if (!dryRun) {
    updateTrackingRefs(updates);
  }

  printSummary(updates, displayUrl);

  if (setUpstream && !dryRun) {
    configureUpstream(updates);
  }

  bool anyRejected = false;
  for (const auto& update : updates) {
    anyRejected = anyRejected || isRejected(update.status);
  }
  if (anyRejected) {
    std::cerr << "error: failed to push some refs to '" << displayUrl << "'" << std::endl;
    printRejectionHints(updates);
    return kRejectedExitCode;
  }
  return 0;
}
