#ifndef PUSH_COMMAND_H
#define PUSH_COMMAND_H

#include "command.h"
#include "../core/git_protocol.h"
#include "../core/refspec.h"
#include <optional>
#include <string>
#include <vector>

class Database;
class Transport;

class PushCommand : public Command {
  public:
    enum class UpdateStatus {
      Pending,
      UpToDate,
      Ok,
      RejectNonFastForward,
      RejectFetchFirst,
      RejectAlreadyExists,
      RejectStale,
      RemoteRejected,
    };

    struct PlannedUpdate {
      std::string source;
      std::string localRef;
      std::string remoteRef;
      std::string newOid;
      std::string oldOid;
      bool force = false;
      bool forcedUpdate = false;
      UpdateStatus status = UpdateStatus::Pending;
      std::string remoteReason;

      bool isDelete() const { return protocol::isZeroOid(newOid); }
    };

  private:
    struct Lease {
      std::string refName;
      std::optional<std::string> expected;
    };

    bool force = false;
    bool leaseAll = false;
    std::vector<Lease> leases;
    bool setUpstream = false;
    bool deleteRefs = false;
    bool pushTags = false;
    bool dryRun = false;
    bool verbose = false;
    bool quiet = false;

    std::string remoteName;
    std::string remoteUrl;
    bool namedRemote = false;
    std::vector<Refspec> trackingRefspecs;

    void resolveDestination(const std::vector<std::string>& arguments, std::vector<std::string>& refspecTexts);
    std::vector<std::string> defaultRefspecs() const;
    std::vector<PlannedUpdate> planUpdates(const std::vector<std::string>& refspecTexts,
                                           const RefAdvertisement& advertisement) const;
    void addUpdatesForRefspec(const Refspec& refspec, const RefAdvertisement& advertisement,
                              std::vector<PlannedUpdate>& updates) const;
    std::string expandDestination(const std::string& destination, const std::string& localRef,
                                  const RefAdvertisement& advertisement) const;
    void classify(PlannedUpdate& update, const Database& database) const;
    std::string buildPack(const std::vector<PlannedUpdate>& updates, const RefAdvertisement& advertisement,
                          const Database& database, size_t& objectCount) const;
    std::optional<std::string> trackingRefFor(const std::string& remoteRef) const;
    std::optional<std::string> leaseExpectation(const std::string& remoteRef) const;
    void updateTrackingRefs(const std::vector<PlannedUpdate>& updates);
    void configureUpstream(const std::vector<PlannedUpdate>& updates);
    void printSummary(const std::vector<PlannedUpdate>& updates, const std::string& displayUrl) const;
    void printRejectionHints(const std::vector<PlannedUpdate>& updates) const;

  public:
    PushCommand();
    int execute() override;

    static bool isFastForward(const Database& database, const std::string& oldOid, const std::string& newOid);
    static std::string shortRefName(const std::string& refName);
};

#endif
