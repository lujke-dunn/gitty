#include <gtest/gtest.h>
#include "core/author.h"
#include "core/commit.h"
#include "core/config.h"
#include "test_repo.h"

TEST(AuthorTest, FormatsExplicitTimezone) {
    Author author("A U Thor", "author@example.com", 1112911993, 330);
    EXPECT_EQ(author.toString(), "A U Thor <author@example.com> 1112911993 +0530");
    Author west("W", "w@x", 1112911993, -420);
    EXPECT_EQ(west.toString(), "W <w@x> 1112911993 -0700");
    EXPECT_EQ(Author::formatTimezone(0), "+0000");
    EXPECT_EQ(Author::formatTimezone(-30), "-0030");
}

TEST(AuthorTest, FormatsGitDefaultDate) {
    EXPECT_EQ(Author("x", "y", 981169506, 60).formatDate(), "Sat Feb 3 04:05:06 2001 +0100");
    EXPECT_EQ(Author("x", "y", 1112911993, 0).formatDate(), "Thu Apr 7 22:13:13 2005 +0000");
}

TEST(AuthorTest, ParsesGitInternalDate) {
    auto date = Author::parseDate("1234567890 +0530");
    ASSERT_TRUE(date);
    EXPECT_EQ(date->timestamp, 1234567890);
    EXPECT_EQ(date->offsetMinutes, 330);
    auto at = Author::parseDate("@1234567890 -0700");
    ASSERT_TRUE(at);
    EXPECT_EQ(at->offsetMinutes, -420);
}

TEST(AuthorTest, ParsesIso8601AndRfc2822) {
    auto iso = Author::parseDate("2005-04-07T22:13:13+02:00");
    ASSERT_TRUE(iso);
    EXPECT_EQ(iso->timestamp, 1112904793);
    EXPECT_EQ(iso->offsetMinutes, 120);
    auto zulu = Author::parseDate("2005-04-07T22:13:13Z");
    ASSERT_TRUE(zulu);
    EXPECT_EQ(zulu->timestamp, 1112911993);
    EXPECT_EQ(zulu->offsetMinutes, 0);
    auto spaced = Author::parseDate("2001-02-03 04:05:06 +0100");
    ASSERT_TRUE(spaced);
    EXPECT_EQ(spaced->timestamp, 981169506);
    auto rfc = Author::parseDate("Thu, 07 Apr 2005 22:13:13 +0200");
    ASSERT_TRUE(rfc);
    EXPECT_EQ(rfc->timestamp, 1112904793);
    auto gitFormat = Author::parseDate("Sat Feb 3 04:05:06 2001 +0100");
    ASSERT_TRUE(gitFormat);
    EXPECT_EQ(gitFormat->timestamp, 981169506);
}

TEST(AuthorTest, IsoWithoutZoneUsesLocalTime) {
    std::optional<GitDate> local;
    {
        ScopedEnv tz("TZ", "UTC");
        tzset();
        local = Author::parseDate("2005-04-07 22:13:13");
    }
    tzset();
    ASSERT_TRUE(local);
    EXPECT_EQ(local->timestamp, 1112911993);
    EXPECT_EQ(local->offsetMinutes, 0);
}

TEST(AuthorTest, RejectsGarbageDates) {
    EXPECT_FALSE(Author::parseDate("garbage"));
    EXPECT_FALSE(Author::parseDate("2005-13-07T22:13:13Z"));
    EXPECT_FALSE(Author::parseDate("1234 +99"));
}

TEST(AuthorTest, RoundTripsSignatureLine) {
    Author author = Author::fromSignatureLine("Bob <bob@x> 1700000000 -0500");
    EXPECT_EQ(author.getName(), "Bob");
    EXPECT_EQ(author.getEmail(), "bob@x");
    EXPECT_EQ(author.getOffsetMinutes(), -300);
    EXPECT_EQ(author.toString(), "Bob <bob@x> 1700000000 -0500");
}

TEST(AuthorTest, StripsCrudLikeGit) {
    EXPECT_EQ(Author::stripCrud("  \"Bob, Jr.\" "), "Bob, Jr");
    EXPECT_EQ(Author::stripCrud(" <x@y> "), "x@y");
    EXPECT_EQ(Author::stripCrud("Mid<dle>Name"), "MiddleName");
}

TEST(AuthorTest, EnvironmentOverridesConfigIdentity) {
    ScopedEnv name("GIT_COMMITTER_NAME", "Env Name");
    ScopedEnv email("GIT_COMMITTER_EMAIL", "env@x");
    ScopedEnv date("GIT_COMMITTER_DATE", "1000000000 +0100");
    Identity identity = resolveIdentity(nullptr, IdentityRole::Committer);
    EXPECT_TRUE(identity.explicitlyGiven);
    EXPECT_EQ(identity.person.toString(), "Env Name <env@x> 1000000000 +0100");
}

TEST(AuthorTest, InvalidEnvironmentDateThrows) {
    ScopedEnv name("GIT_AUTHOR_NAME", "N");
    ScopedEnv email("GIT_AUTHOR_EMAIL", "e@x");
    ScopedEnv date("GIT_AUTHOR_DATE", "nonsense");
    EXPECT_THROW(resolveIdentity(nullptr, IdentityRole::Author), IdentityError);
}

TEST(CommitMessageTest, SubjectJoinsFirstParagraph) {
    EXPECT_EQ(commitSubject("first line\nsecond line\n\nbody"), "first line second line");
    EXPECT_EQ(commitSubject("\n\n  e1  \n"), "  e1");
}

TEST(CommitMessageTest, CleanupWhitespaceAndComments) {
    EXPECT_EQ(cleanupMessage("\n\nA  \n\n\n\nB\n# c\n\n", false), "A\n\nB\n# c\n");
    EXPECT_EQ(cleanupMessage("A\n# c\n; d\n", true), "A\n; d\n");
    EXPECT_EQ(cleanupMessage("A\n# c\n; d\n", true, ';'), "A\n# c\n");
    EXPECT_EQ(cleanupMessage("  \n# only\n", true), "");
}

TEST(CommitObjectTest, MultipleParentsAreWrittenInOrder) {
    Author author("A", "a@x", 1, 0);
    Commit commit("t", {"p1", "p2"}, author, "merge");
    EXPECT_EQ(commit.getContent(), "tree t\nparent p1\nparent p2\nauthor A <a@x> 1 +0000\n"
                                   "committer A <a@x> 1 +0000\n\nmerge\n");
    EXPECT_TRUE(commit.isMerge());
}
