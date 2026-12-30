#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/credential.h"
#include "core/database.h"
#include "core/git_protocol.h"
#include "core/object_util.h"
#include "core/pack.h"
#include "core/pkt_line.h"
#include "core/refspec.h"
#include "core/subprocess.h"
#include "core/transport.h"
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace {
  std::string oidOf(char c) {
    return std::string(40, c);
  }

  std::string band(char number, const std::string& payload) {
    return pktline::encode(std::string(1, number) + payload);
  }

  std::vector<pktline::Packet> readAll(const std::string& data) {
    StringByteSource source(data);
    PktLineReader reader(source);
    std::vector<pktline::Packet> packets;
    while (auto packet = reader.next()) {
      packets.push_back(*packet);
    }
    return packets;
  }
}

TEST(PktLineTest, EncodesLengthPrefixIncludingHeader) {
  EXPECT_EQ(pktline::encode("hello\n"), "000ahello\n");
  EXPECT_EQ(pktline::encodeLine("hello"), "000ahello\n");
  EXPECT_EQ(pktline::encode(""), "0004");
  EXPECT_EQ(pktline::flush(), "0000");
  EXPECT_EQ(pktline::delimiter(), "0001");
  EXPECT_EQ(pktline::responseEnd(), "0002");
}

TEST(PktLineTest, RejectsOversizedPayload) {
  EXPECT_NO_THROW(pktline::encode(std::string(pktline::kMaxPayloadLength, 'x')));
  EXPECT_THROW(pktline::encode(std::string(pktline::kMaxPayloadLength + 1, 'x')), ProtocolError);
}

TEST(PktLineTest, ReadsDataAndSpecialPackets) {
  std::string stream = pktline::encodeLine("first") + pktline::delimiter() + pktline::encode("bin") +
                       pktline::responseEnd() + pktline::flush();
  auto packets = readAll(stream);
  ASSERT_EQ(packets.size(), 5u);
  EXPECT_TRUE(packets[0].isData());
  EXPECT_EQ(packets[0].payload, "first\n");
  EXPECT_EQ(packets[0].text(), "first");
  EXPECT_EQ(packets[1].type, pktline::PacketType::Delimiter);
  EXPECT_EQ(packets[2].payload, "bin");
  EXPECT_EQ(packets[3].type, pktline::PacketType::ResponseEnd);
  EXPECT_TRUE(packets[4].isFlush());
}

TEST(PktLineTest, PreservesEmbeddedNulBytes) {
  std::string payload("a\0b\n", 4);
  auto packets = readAll(pktline::encode(payload));
  ASSERT_EQ(packets.size(), 1u);
  EXPECT_EQ(packets[0].payload, payload);
}

TEST(PktLineTest, AcceptsUppercaseHexLengths) {
  auto packets = readAll("000Ahello\n");
  ASSERT_EQ(packets.size(), 1u);
  EXPECT_EQ(packets[0].payload, "hello\n");
}

TEST(PktLineTest, RejectsMalformedInput) {
  EXPECT_THROW(readAll("zzzzdata"), ProtocolError);
  EXPECT_THROW(readAll("0003"), ProtocolError);
  EXPECT_THROW(readAll("000ahel"), ProtocolError);
  EXPECT_THROW(readAll("00"), ProtocolError);
  EXPECT_THROW(readAll("fff5"), ProtocolError);
}

TEST(PktLineTest, PushBackReturnsPacketAgain) {
  StringByteSource source(pktline::encodeLine("one") + pktline::encodeLine("two"));
  PktLineReader reader(source);
  auto first = reader.expectNext();
  reader.pushBack(first);
  EXPECT_EQ(reader.expectNext().text(), "one");
  EXPECT_EQ(reader.expectNext().text(), "two");
  EXPECT_FALSE(reader.next().has_value());
  EXPECT_THROW(reader.expectNext(), ProtocolError);
}

TEST(CapabilitiesTest, ParsesFlagsAndValues) {
  Capabilities caps = Capabilities::parse("report-status side-band-64k  agent=git/2.45.0 object-format=sha1\n");
  EXPECT_TRUE(caps.has("report-status"));
  EXPECT_TRUE(caps.has("side-band-64k"));
  EXPECT_FALSE(caps.has("side-band"));
  EXPECT_EQ(caps.value("agent"), "git/2.45.0");
  EXPECT_EQ(caps.value("object-format"), "sha1");
  EXPECT_EQ(caps.value("report-status"), "");
  EXPECT_FALSE(caps.value("quiet").has_value());
  EXPECT_EQ(caps.all().size(), 4u);
}

TEST(RefAdvertisementTest, ParsesServiceHeaderRefsCapabilitiesAndPeeledTags) {
  std::string data = pktline::encodeLine("# service=git-receive-pack") + pktline::flush() +
                     pktline::encode(oidOf('a') + " refs/heads/main" + std::string(1, '\0') +
                                     "report-status delete-refs side-band-64k\n") +
                     pktline::encodeLine(oidOf('b') + " refs/tags/v1") +
                     pktline::encodeLine(oidOf('c') + " refs/tags/v1^{}") + pktline::flush();
  StringByteSource source(data);
  PktLineReader reader(source);
  readServiceHeader(reader, "git-receive-pack");
  RefAdvertisement advertisement = parseRefAdvertisement(reader);

  ASSERT_EQ(advertisement.refs.size(), 2u);
  EXPECT_EQ(advertisement.refs[0].name, "refs/heads/main");
  EXPECT_EQ(advertisement.refs[0].oid, oidOf('a'));
  EXPECT_EQ(advertisement.refs[1].peeled, oidOf('c'));
  EXPECT_EQ(advertisement.find("refs/tags/v1"), oidOf('b'));
  EXPECT_FALSE(advertisement.find("refs/heads/other").has_value());
  EXPECT_TRUE(advertisement.capabilities.has("delete-refs"));
  EXPECT_TRUE(advertisement.capabilities.has("side-band-64k"));
}

TEST(RefAdvertisementTest, EmptyRepositoryAdvertisesOnlyCapabilities) {
  std::string data = pktline::encode(protocol::kZeroOid + " capabilities^{}" + std::string(1, '\0') + "report-status\n") +
                     pktline::flush();
  StringByteSource source(data);
  PktLineReader reader(source);
  RefAdvertisement advertisement = parseRefAdvertisement(reader);
  EXPECT_TRUE(advertisement.refs.empty());
  EXPECT_TRUE(advertisement.capabilities.has("report-status"));
}

TEST(RefAdvertisementTest, ReportsServerErrorsAndWrongService) {
  StringByteSource errorSource(pktline::encodeLine("ERR access denied"));
  PktLineReader errorReader(errorSource);
  try {
    parseRefAdvertisement(errorReader);
    FAIL() << "expected RemoteError";
  } catch (const RemoteError& error) {
    EXPECT_NE(std::string(error.what()).find("access denied"), std::string::npos);
  }

  StringByteSource wrongSource(pktline::encodeLine("# service=git-upload-pack") + pktline::flush());
  PktLineReader wrongReader(wrongSource);
  EXPECT_THROW(readServiceHeader(wrongReader, "git-receive-pack"), ProtocolError);

  StringByteSource garbageSource(pktline::encodeLine("not a ref line"));
  PktLineReader garbageReader(garbageSource);
  EXPECT_THROW(parseRefAdvertisement(garbageReader), ProtocolError);
}

TEST(SidebandTest, DemultiplexesDataAndProgress) {
  std::string data = band(1, "abc") + band(2, "Resolving deltas\r") + band(1, "def") + band(2, "done\n") +
                     pktline::flush();
  StringByteSource source(data);
  PktLineReader reader(source);
  std::string progress;
  std::string received = readSidebandData(reader, [&progress](std::string_view text) { progress.append(text); });
  EXPECT_EQ(received, "abcdef");
  EXPECT_EQ(progress, "Resolving deltas\rdone\n");
}

TEST(SidebandTest, FatalBandThrowsRemoteError) {
  std::string data = band(1, "abc") + band(3, "pack exceeds maximum allowed size\n") + pktline::flush();
  StringByteSource source(data);
  PktLineReader reader(source);
  try {
    readSidebandData(reader, nullptr);
    FAIL() << "expected RemoteError";
  } catch (const RemoteError& error) {
    EXPECT_EQ(std::string(error.what()), "remote error: pack exceeds maximum allowed size");
  }
}

TEST(SidebandTest, UnknownBandIsProtocolError) {
  StringByteSource source(band(9, "x") + pktline::flush());
  PktLineReader reader(source);
  EXPECT_THROW(readSidebandData(reader, nullptr), ProtocolError);
}

TEST(SidebandTest, ProgressWriterPrefixesEachLine) {
  std::ostringstream out;
  {
    RemoteProgressWriter writer(out);
    writer.write("hook says hi\nCounting: 50%\r");
    writer.write("Counting: 100%\rpartial");
  }
  EXPECT_EQ(out.str(), "remote: hook says hi\nremote: Counting: 50%\rremote: Counting: 100%\rremote: partial\n");
}

TEST(ReportStatusTest, ParsesOkAndRejectedRefs) {
  std::string data = pktline::encodeLine("unpack ok") + pktline::encodeLine("ok refs/heads/main") +
                     pktline::encodeLine("ng refs/heads/locked pre-receive hook declined") +
                     pktline::encodeLine("ng refs/heads/bare") + pktline::flush();
  StringByteSource source(data);
  PktLineReader reader(source);
  ReportStatus report = parseReportStatus(reader);

  EXPECT_TRUE(report.unpackOk);
  ASSERT_EQ(report.refs.size(), 3u);
  ASSERT_NE(report.find("refs/heads/main"), nullptr);
  EXPECT_TRUE(report.find("refs/heads/main")->ok);
  EXPECT_FALSE(report.find("refs/heads/locked")->ok);
  EXPECT_EQ(report.find("refs/heads/locked")->reason, "pre-receive hook declined");
  EXPECT_EQ(report.find("refs/heads/bare")->reason, "failed");
  EXPECT_EQ(report.find("refs/heads/none"), nullptr);
}

TEST(ReportStatusTest, ParsesUnpackFailure) {
  std::string data = pktline::encodeLine("unpack index-pack abnormal exit") +
                     pktline::encodeLine("ng refs/heads/main unpacker error") + pktline::flush();
  StringByteSource source(data);
  PktLineReader reader(source);
  ReportStatus report = parseReportStatus(reader);
  EXPECT_FALSE(report.unpackOk);
  EXPECT_EQ(report.unpackError, "index-pack abnormal exit");
  EXPECT_EQ(report.find("refs/heads/main")->reason, "unpacker error");
}

TEST(ReportStatusTest, RejectsGarbage) {
  StringByteSource source(pktline::encodeLine("hello"));
  PktLineReader reader(source);
  EXPECT_THROW(parseReportStatus(reader), ProtocolError);
}

TEST(ReceivePackRequestTest, PutsCapabilitiesOnFirstCommandOnly) {
  std::vector<RefUpdate> updates{{oidOf('a'), oidOf('b'), "refs/heads/main"},
                                 {oidOf('c'), protocol::kZeroOid, "refs/heads/old"}};
  std::string request = buildReceivePackRequest(updates, {"report-status", "side-band-64k"}, std::string("PACKDATA"));
  auto expected = pktline::encode(oidOf('a') + " " + oidOf('b') + " refs/heads/main" + std::string(1, '\0') +
                                  "report-status side-band-64k\n") +
                  pktline::encodeLine(oidOf('c') + " " + protocol::kZeroOid + " refs/heads/old") + "0000PACKDATA";
  EXPECT_EQ(request, expected);
  EXPECT_TRUE(updates[1].isDelete());
  EXPECT_FALSE(updates[0].isDelete());
}

TEST(ReceivePackRequestTest, NegotiatesOnlyAdvertisedCapabilities) {
  Capabilities server = Capabilities::parse("report-status delete-refs ofs-delta agent=git/2");
  SendPackOptions options;
  options.quiet = true;
  std::vector<RefUpdate> deletion{{oidOf('a'), protocol::kZeroOid, "refs/heads/x"}};
  auto caps = Transport::receivePackCapabilities(server, deletion, options);
  EXPECT_EQ(caps, (std::vector<std::string>{"report-status", "delete-refs", "ofs-delta", "agent=gitty/1.0"}));

  std::vector<RefUpdate> creation{{protocol::kZeroOid, oidOf('a'), "refs/heads/x"}};
  Capabilities sideband = Capabilities::parse("report-status side-band-64k quiet delete-refs");
  EXPECT_EQ(Transport::receivePackCapabilities(sideband, creation, options),
            (std::vector<std::string>{"report-status", "side-band-64k", "quiet"}));
}

TEST(RefspecTest, ParsesPushForms) {
  Refspec plain = Refspec::parsePush("main");
  EXPECT_EQ(plain.source, "main");
  EXPECT_FALSE(plain.hasColon);
  EXPECT_FALSE(plain.force);

  Refspec mapped = Refspec::parsePush("+feature:refs/heads/other");
  EXPECT_TRUE(mapped.force);
  EXPECT_EQ(mapped.source, "feature");
  EXPECT_EQ(mapped.destination, "refs/heads/other");

  Refspec deletion = Refspec::parsePush(":gone");
  EXPECT_TRUE(deletion.isDelete());
  EXPECT_EQ(deletion.destination, "gone");

  Refspec revision = Refspec::parsePush("HEAD~1:refs/heads/x");
  EXPECT_EQ(revision.source, "HEAD~1");

  EXPECT_THROW(Refspec::parsePush(""), RefspecError);
  EXPECT_THROW(Refspec::parsePush("refs/heads/*:refs/heads/x"), RefspecError);
  EXPECT_THROW(Refspec::parsePush("a**:b**"), RefspecError);
  EXPECT_THROW(Refspec::parsePush("+:gone"), RefspecError);
}

TEST(RefspecTest, MapsPatterns) {
  Refspec fetch = Refspec::parse("+refs/heads/*:refs/remotes/origin/*");
  EXPECT_TRUE(fetch.pattern);
  EXPECT_EQ(fetch.mapToDestination("refs/heads/topic/a"), "refs/remotes/origin/topic/a");
  EXPECT_FALSE(fetch.mapToDestination("refs/tags/v1").has_value());
  EXPECT_EQ(fetch.mapToSource("refs/remotes/origin/main"), "refs/heads/main");
  EXPECT_TRUE(fetch.matchesSource("refs/heads/x"));
  EXPECT_TRUE(fetch.matchesDestination("refs/remotes/origin/x"));
  EXPECT_EQ(fetch.toString(), "+refs/heads/*:refs/remotes/origin/*");

  std::vector<Refspec> specs{Refspec::parse("refs/heads/main:refs/remotes/o/trunk"), fetch};
  EXPECT_EQ(mapThroughRefspecs(specs, "refs/heads/main"), "refs/remotes/o/trunk");
  EXPECT_EQ(mapThroughRefspecs(specs, "refs/heads/dev"), "refs/remotes/origin/dev");
  EXPECT_FALSE(mapThroughRefspecs(specs, "refs/notes/x").has_value());
}

TEST(RemoteUrlCredentialsTest, ParsesAndAnonymizesCredentials) {
  RemoteUrl url = RemoteUrl::parse("https://al%40ice:p%3Ass@example.com:8443/org/repo.git");
  ASSERT_TRUE(url.isHttpFamily());
  EXPECT_EQ(url.schemeName, "https");
  EXPECT_TRUE(url.hasUser);
  EXPECT_EQ(url.user, "al@ice");
  EXPECT_EQ(url.password, "p:ss");
  EXPECT_EQ(url.hostWithPort(), "example.com:8443");
  EXPECT_EQ(url.path, "/org/repo.git");
  EXPECT_EQ(anonymizeUrl("https://al:secret@example.com/r.git"), "https://example.com/r.git");
  EXPECT_EQ(anonymizeUrl("../relative/path"), "../relative/path");

  EXPECT_TRUE(isLocalUrl("/srv/repo.git"));
  EXPECT_TRUE(isLocalUrl("../repo"));
  EXPECT_TRUE(isLocalUrl("file:///srv/repo.git"));
  EXPECT_FALSE(isLocalUrl("https://example.com/repo"));
  EXPECT_FALSE(isLocalUrl("git@example.com:org/repo.git"));
  EXPECT_EQ(percentDecode("a%20b%zz"), "a b%zz");
}

class CredentialHelperTest : public ::testing::Test {
  protected:
    TestRepo repo;
    fs::path root;
    fs::path logPath;
    std::unique_ptr<ScopedEnv> askpass;
    std::unique_ptr<ScopedEnv> prompt;
    std::unique_ptr<ScopedEnv> token;

    void SetUp() override {
      root = repo.getPath();
      logPath = root / "helper.log";
      askpass = std::make_unique<ScopedEnv>("GIT_ASKPASS", std::nullopt);
      prompt = std::make_unique<ScopedEnv>("GIT_TERMINAL_PROMPT", "0");
      token = std::make_unique<ScopedEnv>("GITHUB_TOKEN", std::nullopt);
    }

    fs::path writeScript(const std::string& name, const std::string& body) {
      fs::path path = root / name;
      std::ofstream(path) << "#!/bin/sh\n" << body;
      fs::permissions(path, fs::perms::owner_all);
      return path;
    }

    fs::path writeHelper(const std::string& name, const std::string& username, const std::string& password) {
      return writeScript(name, "echo \"action=$1\" >> '" + logPath.string() + "'\n"
                               "cat >> '" + logPath.string() + "'\n"
                               "if [ \"$1\" = get ]; then\n"
                               "  echo username=" + username + "\n"
                               "  echo password=" + password + "\n"
                               "fi\n");
    }

    Config makeConfig(const std::vector<std::string>& helpers) {
      Config config(root / "config");
      for (const auto& helper : helpers) {
        config.add("credential.helper", helper);
      }
      return config;
    }

    std::string log() {
      std::ifstream in(logPath);
      std::stringstream buffer;
      buffer << in.rdbuf();
      return buffer.str();
    }

    static Credential request() {
      Credential credential;
      credential.protocol = "https";
      credential.host = "example.com";
      credential.path = "org/repo.git";
      return credential;
    }
};

TEST_F(CredentialHelperTest, BuildsHelperCommandsLikeGit) {
  EXPECT_EQ(CredentialManager::helperCommand("store", "get"), "git credential-store get");
  EXPECT_EQ(CredentialManager::helperCommand("store --file=/x", "store"), "git credential-store --file=/x store");
  EXPECT_EQ(CredentialManager::helperCommand("/opt/helper", "erase"), "/opt/helper erase");
  EXPECT_EQ(CredentialManager::helperCommand("!f() { echo hi; }; f", "get"), "f() { echo hi; }; f get");
}

TEST_F(CredentialHelperTest, SerializesAndParsesHelperProtocol) {
  Credential credential = request();
  credential.username = "bob";
  EXPECT_EQ(CredentialManager::serialize(credential, false), "protocol=https\nhost=example.com\nusername=bob\n");
  EXPECT_EQ(CredentialManager::serialize(credential, true),
            "protocol=https\nhost=example.com\npath=org/repo.git\nusername=bob\n");

  bool quit = false;
  CredentialManager::applyHelperOutput("username=carol\npassword=pw\n\nusername=ignored\n", credential, quit);
  EXPECT_EQ(credential.username, "carol");
  EXPECT_EQ(credential.password, "pw");
  EXPECT_FALSE(quit);
  CredentialManager::applyHelperOutput("quit=1\n", credential, quit);
  EXPECT_TRUE(quit);
}

TEST_F(CredentialHelperTest, FillAskHelpersAndApproveRejectBroadcast) {
  fs::path helper = writeHelper("helper.sh", "alice", "s3cret");
  Config config = makeConfig({helper.string()});
  CredentialManager manager(&config);

  Credential filled = manager.fill(request());
  EXPECT_EQ(filled.username, "alice");
  EXPECT_EQ(filled.password, "s3cret");
  EXPECT_EQ(log(), "action=get\nprotocol=https\nhost=example.com\n");

  manager.approve(filled);
  manager.reject(filled);
  std::string contents = log();
  EXPECT_NE(contents.find("action=store\nprotocol=https\nhost=example.com\nusername=alice\npassword=s3cret\n"),
            std::string::npos);
  EXPECT_NE(contents.find("action=erase\n"), std::string::npos);
}

TEST_F(CredentialHelperTest, EmptyHelperResetsListAndShellHelpersWork) {
  fs::path ignored = writeHelper("ignored.sh", "wrong", "wrong");
  Config config = makeConfig({ignored.string(), "", "!printf 'username=shell\\npassword=pw\\n'; true"});
  CredentialManager manager(&config);
  EXPECT_EQ(manager.getHelpers().size(), 1u);
  Credential filled = manager.fill(request());
  EXPECT_EQ(filled.username, "shell");
  EXPECT_EQ(filled.password, "pw");
  EXPECT_EQ(log(), "");
}

TEST_F(CredentialHelperTest, UsesAskPassForMissingFields) {
  fs::path askpassScript = writeScript("askpass.sh",
                                       "case \"$1\" in Username*) echo asked-user;; *) echo asked-pass;; esac\n");
  ScopedEnv env("GIT_ASKPASS", askpassScript.string());
  CredentialManager manager(nullptr);
  Credential filled = manager.fill(request());
  EXPECT_EQ(filled.username, "asked-user");
  EXPECT_EQ(filled.password, "asked-pass");
}

TEST_F(CredentialHelperTest, FailsWithoutPromptWhenNothingAvailable) {
  CredentialManager manager(nullptr);
  try {
    manager.fill(request());
    FAIL() << "expected CredentialError";
  } catch (const CredentialError& error) {
    EXPECT_EQ(std::string(error.what()), "could not read Username for 'https://example.com': terminal prompts disabled");
  }
}

TEST_F(CredentialHelperTest, GithubTokenIsOnlyUsedForGithubHosts) {
  ScopedEnv env("GITHUB_TOKEN", "ghp_example");
  CredentialManager manager(nullptr);
  Credential github = request();
  github.host = "github.com";
  Credential filled = manager.fill(github);
  EXPECT_EQ(filled.username, "x-access-token");
  EXPECT_EQ(filled.password, "ghp_example");
  EXPECT_THROW(manager.fill(request()), CredentialError);
}

TEST(SubprocessTest, PassesInputAndCapturesOutput) {
  std::string big(200000, 'z');
  ProcessResult result = runProcess({"cat"}, big);
  EXPECT_EQ(result.exitCode, 0);
  EXPECT_EQ(result.output, big);

  ProcessOptions options;
  options.captureStderr = true;
  options.environment["GITTY_SUBPROCESS_VALUE"] = "42";
  ProcessResult shell = runShellCommand("echo $GITTY_SUBPROCESS_VALUE; echo oops >&2; exit 3", "", options);
  EXPECT_EQ(shell.exitCode, 3);
  EXPECT_EQ(shell.output, "42\n");
  EXPECT_EQ(shell.errorOutput, "oops\n");
  EXPECT_EQ(shellQuote("it's"), "'it'\\''s'");
}

class PackWriterTest : public ::testing::Test {
  protected:
    TestRepo repo;
    fs::path objects;
    std::unique_ptr<Database> database;

    void SetUp() override {
      objects = repo.initGitDir() / "objects";
      database = std::make_unique<Database>(objects);
    }

    static std::string varint(size_t value) {
      std::string out;
      do {
        unsigned char byte = value & 0x7F;
        value >>= 7;
        if (value) byte |= 0x80;
        out.push_back(static_cast<char>(byte));
      } while (value);
      return out;
    }

    std::string indexPack(const std::string& pack) {
      fs::path packPath = fs::path(repo.getPath()) / "out.pack";
      std::ofstream(packPath, std::ios::binary) << pack;
      int exitCode = 0;
      std::string output = repo.runGit("index-pack out.pack && git verify-pack -v out.idx", &exitCode);
      EXPECT_EQ(exitCode, 0) << output;
      return output;
    }
};

TEST_F(PackWriterTest, WritesValidHeaderAndTrailer) {
  std::string blob = database->writeObject("blob", "hello\n");
  std::string tree = database->writeObject("tree", std::string("100644 a\0", 9) + ObjectUtils::fromHex(blob));
  PackWriter writer(*database);
  EXPECT_TRUE(writer.addObject(blob));
  EXPECT_TRUE(writer.addObject(tree));
  EXPECT_FALSE(writer.addObject(blob));
  EXPECT_EQ(writer.objectCount(), 2u);

  std::string pack = writer.write();
  EXPECT_EQ(pack.substr(0, 4), "PACK");
  EXPECT_EQ(pack.substr(4, 8), std::string("\0\0\0\2\0\0\0\2", 8));
  std::string body = pack.substr(0, pack.size() - 20);
  EXPECT_EQ(ObjectUtils::toHex(pack.substr(pack.size() - 20)), ObjectUtils::sha1Hex(body));
  EXPECT_EQ(writer.checksum(), ObjectUtils::sha1Hex(body));
  EXPECT_EQ(static_cast<unsigned char>(pack[12]) >> 4 & 0x7, static_cast<int>(PackObjectType::Tree));

  if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
  std::string output = indexPack(pack);
  EXPECT_NE(output.find(blob + " blob"), std::string::npos);
  EXPECT_NE(output.find(tree + " tree"), std::string::npos);
}

TEST_F(PackWriterTest, EmptyPackIsValid) {
  PackWriter writer(*database);
  std::string pack = writer.write();
  EXPECT_EQ(pack.size(), 32u);
  EXPECT_EQ(ObjectUtils::toHex(pack.substr(12)), ObjectUtils::sha1Hex(pack.substr(0, 12)));
}

TEST_F(PackWriterTest, WritesOffsetDeltasThatGitCanResolve) {
  if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not available";
  std::string baseContent(300, 'a');
  std::string targetContent = baseContent + "tail\n";
  std::string base = database->writeObject("blob", baseContent);
  std::string target = ObjectUtils::hashObject("blob", targetContent);

  std::string delta = varint(baseContent.size()) + varint(targetContent.size());
  delta.push_back(static_cast<char>(0x80 | 0x10 | 0x20));
  delta.push_back(static_cast<char>(baseContent.size() & 0xFF));
  delta.push_back(static_cast<char>((baseContent.size() >> 8) & 0xFF));
  delta.push_back(static_cast<char>(5));
  delta += "tail\n";

  PackWriter writer(*database);
  writer.addDelta(target, base, delta);
  writer.addObject(base);
  std::string pack = writer.write();

  std::string output = indexPack(pack);
  EXPECT_NE(output.find(target + " blob"), std::string::npos) << output;
  EXPECT_NE(output.find("chain length = 1: 1 object"), std::string::npos) << output;
}
