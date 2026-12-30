#ifndef GIT_PROTOCOL_H
#define GIT_PROTOCOL_H

#include "core/pkt_line.h"
#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class RemoteError : public std::runtime_error {
  public:
    explicit RemoteError(const std::string& message);
};

namespace protocol {
  inline const std::string kZeroOid(40, '0');
  bool isZeroOid(const std::string& oid);
}

class Capabilities {
  private:
    std::vector<std::pair<std::string, std::string>> entries;

  public:
    static Capabilities parse(std::string_view text);

    bool has(std::string_view name) const;
    std::optional<std::string> value(std::string_view name) const;
    const std::vector<std::pair<std::string, std::string>>& all() const { return entries; }
    bool empty() const { return entries.empty(); }
};

struct AdvertisedRef {
  std::string name;
  std::string oid;
  std::string peeled;
};

struct RefAdvertisement {
  std::vector<AdvertisedRef> refs;
  Capabilities capabilities;

  std::optional<std::string> find(const std::string& name) const;
};

void readServiceHeader(PktLineReader& reader, const std::string& service);
RefAdvertisement parseRefAdvertisement(PktLineReader& reader);

class RemoteProgressWriter {
  private:
    std::ostream& out;
    bool atLineStart = true;

  public:
    explicit RemoteProgressWriter(std::ostream& stream);
    ~RemoteProgressWriter();

    void write(std::string_view text);
    void finish();
};

class SidebandDemuxer {
  public:
    using Sink = std::function<void(std::string_view)>;

  private:
    Sink dataSink;
    Sink progressSink;

  public:
    SidebandDemuxer(Sink data, Sink progress);

    void feed(const pktline::Packet& packet);
    void run(PktLineReader& reader);
};

std::string readSidebandData(PktLineReader& reader, const SidebandDemuxer::Sink& progress);

struct RefStatus {
  std::string refName;
  bool ok = false;
  std::string reason;
};

struct ReportStatus {
  bool unpackOk = false;
  std::string unpackError;
  std::vector<RefStatus> refs;

  const RefStatus* find(const std::string& refName) const;
};

ReportStatus parseReportStatus(PktLineReader& reader);

struct RefUpdate {
  std::string oldOid;
  std::string newOid;
  std::string refName;

  bool isDelete() const { return protocol::isZeroOid(newOid); }
};

std::string buildReceivePackRequest(const std::vector<RefUpdate>& updates,
                                    const std::vector<std::string>& capabilities,
                                    const std::optional<std::string>& packData);

#endif
