#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/remote.h"
#include <fstream>

namespace fs = std::filesystem;

TEST(RefspecTest, ParsesForceAndPattern) {
    Refspec spec = Refspec::parse("+refs/heads/*:refs/remotes/origin/*");
    EXPECT_TRUE(spec.force);
    EXPECT_TRUE(spec.pattern);
    EXPECT_EQ(spec.source, "refs/heads/*");
    EXPECT_EQ(spec.destination, "refs/remotes/origin/*");
    EXPECT_EQ(spec.toString(), "+refs/heads/*:refs/remotes/origin/*");
}

TEST(RefspecTest, ParsesNonPatternAndSourceOnly) {
    Refspec exact = Refspec::parse("refs/heads/main:refs/heads/release");
    EXPECT_FALSE(exact.force);
    EXPECT_FALSE(exact.pattern);
    EXPECT_EQ(exact.destination, "refs/heads/release");

    Refspec sourceOnly = Refspec::parse("main");
    EXPECT_EQ(sourceOnly.source, "main");
    EXPECT_TRUE(sourceOnly.destination.empty());

    Refspec deletion = Refspec::parse(":refs/heads/gone");
    EXPECT_TRUE(deletion.source.empty());
    EXPECT_EQ(deletion.destination, "refs/heads/gone");
}

TEST(RefspecTest, RejectsInvalidRefspecs) {
    EXPECT_THROW(Refspec::parse("refs/heads/*:refs/remotes/origin/main"), RefspecError);
    EXPECT_THROW(Refspec::parse("refs/heads/*/*:refs/x/*/*"), RefspecError);
    EXPECT_THROW(Refspec::parse("refs/heads/a..b:refs/x"), RefspecError);
    EXPECT_THROW(Refspec::parse(""), RefspecError);
    EXPECT_FALSE(Refspec::tryParse("bad name:x").has_value());
}

TEST(RefspecTest, GlobMatchingMapsBothDirections) {
    Refspec spec = Refspec::defaultFetch("origin");
    EXPECT_TRUE(spec.matchesSource("refs/heads/feature/x"));
    EXPECT_FALSE(spec.matchesSource("refs/tags/v1"));
    EXPECT_EQ(spec.mapToDestination("refs/heads/feature/x"), "refs/remotes/origin/feature/x");
    EXPECT_EQ(spec.mapToSource("refs/remotes/origin/main"), "refs/heads/main");
    EXPECT_FALSE(spec.mapToSource("refs/remotes/other/main").has_value());
    EXPECT_TRUE(spec.matchesDestination("refs/remotes/origin/main"));
}

TEST(RefspecTest, PatternWithSuffix) {
    Refspec spec = Refspec::parse("refs/heads/*-dev:refs/remotes/o/*");
    EXPECT_EQ(spec.mapToDestination("refs/heads/topic-dev"), "refs/remotes/o/topic");
    EXPECT_FALSE(spec.mapToDestination("refs/heads/topic").has_value());
}

TEST(RefspecTest, ExactMatching) {
    Refspec spec = Refspec::parse("refs/heads/main:refs/remotes/o/main");
    EXPECT_EQ(spec.mapToDestination("refs/heads/main"), "refs/remotes/o/main");
    EXPECT_FALSE(spec.mapToDestination("refs/heads/mainline").has_value());
}

TEST(RemoteUrlTest, ClassifiesUrlForms) {
    RemoteUrl https = RemoteUrl::parse("https://user@example.com:8443/repo.git");
    EXPECT_EQ(https.scheme, UrlScheme::Https);
    EXPECT_EQ(https.user, "user");
    EXPECT_EQ(https.host, "example.com");
    EXPECT_EQ(https.port, "8443");
    EXPECT_EQ(https.path, "/repo.git");
    EXPECT_TRUE(https.isHttpFamily());

    EXPECT_EQ(RemoteUrl::parse("http://example.com/r").scheme, UrlScheme::Http);
    EXPECT_EQ(RemoteUrl::parse("git://example.com/r").scheme, UrlScheme::Git);
    EXPECT_EQ(RemoteUrl::parse("git+ssh://example.com/r").scheme, UrlScheme::Ssh);

    RemoteUrl ssh = RemoteUrl::parse("ssh://git@host:2222/path/r.git");
    EXPECT_EQ(ssh.scheme, UrlScheme::Ssh);
    EXPECT_EQ(ssh.user, "git");
    EXPECT_EQ(ssh.host, "host");
    EXPECT_EQ(ssh.port, "2222");
    EXPECT_FALSE(ssh.scpLike);

    RemoteUrl scp = RemoteUrl::parse("git@github.com:me/x.git");
    EXPECT_EQ(scp.scheme, UrlScheme::Ssh);
    EXPECT_TRUE(scp.scpLike);
    EXPECT_EQ(scp.user, "git");
    EXPECT_EQ(scp.host, "github.com");
    EXPECT_EQ(scp.path, "me/x.git");

    RemoteUrl ipv6 = RemoteUrl::parse("ssh://[::1]:22/r");
    EXPECT_EQ(ipv6.host, "::1");
    EXPECT_EQ(ipv6.port, "22");

    RemoteUrl file = RemoteUrl::parse("file:///srv/repo.git");
    EXPECT_EQ(file.scheme, UrlScheme::File);
    EXPECT_EQ(file.path, "/srv/repo.git");
    EXPECT_TRUE(file.isLocalFilesystem());

    EXPECT_EQ(RemoteUrl::parse("/srv/repo.git").scheme, UrlScheme::Local);
    EXPECT_EQ(RemoteUrl::parse("../sibling").scheme, UrlScheme::Local);
    EXPECT_EQ(RemoteUrl::parse("./dir:with/colon").scheme, UrlScheme::Local);
    EXPECT_EQ(RemoteUrl::parse("ftp://example.com/r").scheme, UrlScheme::Unknown);
}

class RemoteModelTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path configPath;

    void SetUp() override {
        configPath = fs::path(repo.getPath()) / "config";
    }

    Config write(const std::string& content) {
        std::ofstream(configPath) << content;
        return Config(configPath);
    }
};

TEST_F(RemoteModelTest, ReadsMultipleFetchRefspecsAndPushUrls) {
    Config config = write("[remote \"origin\"]\n"
                          "\turl = https://example.com/a.git\n"
                          "\tpushurl = ssh://p1\n"
                          "\tpushurl = ssh://p2\n"
                          "\tfetch = +refs/heads/main:refs/remotes/origin/main\n"
                          "\tfetch = +refs/heads/dev:refs/remotes/origin/dev\n"
                          "\tpush = refs/heads/main:refs/heads/release\n"
                          "\ttagOpt = --no-tags\n");
    Remote remote = Remote::fromConfig(config, "origin");
    EXPECT_EQ(remote.getUrl(), "https://example.com/a.git");
    EXPECT_EQ(remote.getPushUrls(), (std::vector<std::string>{"ssh://p1", "ssh://p2"}));
    ASSERT_EQ(remote.getFetchRefspecs().size(), 2u);
    EXPECT_EQ(remote.trackingRefFor("refs/heads/dev"), "refs/remotes/origin/dev");
    EXPECT_FALSE(remote.trackingRefFor("refs/heads/other").has_value());
    ASSERT_EQ(remote.getPushRefspecs().size(), 1u);
    EXPECT_EQ(remote.getTagOpt(), "--no-tags");
    EXPECT_TRUE(remote.isHTTPS());
}

TEST_F(RemoteModelTest, InsteadOfUsesLongestPrefix) {
    Config config = write("[url \"https://github.com/\"]\n"
                          "\tinsteadOf = gh:\n"
                          "[url \"https://github.com/org/\"]\n"
                          "\tinsteadOf = gh:org/\n"
                          "[url \"ssh://git@github.com/\"]\n"
                          "\tpushInsteadOf = gh:\n"
                          "[remote \"o\"]\n"
                          "\turl = gh:org/x\n");
    EXPECT_EQ(Remote::rewriteUrl(config, "gh:me/y"), "https://github.com/me/y");
    EXPECT_EQ(Remote::rewriteUrl(config, "gh:org/x"), "https://github.com/org/x");
    EXPECT_EQ(Remote::rewriteUrl(config, "https://other"), "https://other");
    Remote remote = Remote::fromConfig(config, "o");
    EXPECT_EQ(remote.getUrl(), "https://github.com/org/x");
    EXPECT_EQ(remote.getPushUrls(), std::vector<std::string>{"ssh://git@github.com/org/x"});
}

TEST_F(RemoteModelTest, MissingRemoteAndNullSafety) {
    Config config = write("");
    EXPECT_THROW(Remote::fromConfig(config, "origin"), std::runtime_error);
    Remote adHoc = Remote::resolve(config, "https://example.com/r.git");
    EXPECT_FALSE(adHoc.isConfigured());
    EXPECT_EQ(adHoc.getUrl(), "https://example.com/r.git");
    EXPECT_TRUE(Remote::configuredNames(config).empty());
}

TEST_F(RemoteModelTest, NameValidation) {
    EXPECT_TRUE(Remote::isValidName("origin"));
    EXPECT_TRUE(Remote::isValidName("my-remote.2"));
    EXPECT_FALSE(Remote::isValidName("bad name"));
    EXPECT_FALSE(Remote::isValidName("a..b"));
    EXPECT_FALSE(Remote::isValidName(""));
}

TEST_F(RemoteModelTest, ServiceUrlFollowsSmartHttpLayout) {
    EXPECT_EQ(Remote("o", "https://example.com/r.git/").getServiceUrl("git-upload-pack"),
              "https://example.com/r.git/info/refs?service=git-upload-pack");
    EXPECT_EQ(Remote("o", "https://example.com/r").getServiceUrl("git-receive-pack"),
              "https://example.com/r/info/refs?service=git-receive-pack");
    EXPECT_THROW(Remote("o", "git@host:r").getServiceUrl("git-upload-pack"), std::runtime_error);
}
