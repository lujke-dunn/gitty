#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/config.h"
#include "core/date.h"
#include "core/graph.h"
#include "core/output.h"
#include "core/pretty.h"
#include <fstream>
#include <unistd.h>

TEST(DateFormatTest, FormatsEveryStyleInTheGivenTimezone) {
    const std::int64_t when = 1700000600;
    const std::string zone = "-0530";
    EXPECT_EQ(formatDate(when, zone, DateMode::parse("default")), "Tue Nov 14 16:53:20 2023 -0530");
    EXPECT_EQ(formatDate(when, zone, DateMode::parse("iso")), "2023-11-14 16:53:20 -0530");
    EXPECT_EQ(formatDate(when, zone, DateMode::parse("iso-strict")), "2023-11-14T16:53:20-05:30");
    EXPECT_EQ(formatDate(when, "+0000", DateMode::parse("iso-strict")), "2023-11-14T22:23:20Z");
    EXPECT_EQ(formatDate(when, zone, DateMode::parse("rfc")), "Tue, 14 Nov 2023 16:53:20 -0530");
    EXPECT_EQ(formatDate(when, zone, DateMode::parse("short")), "2023-11-14");
    EXPECT_EQ(formatDate(when, zone, DateMode::parse("raw")), "1700000600 -0530");
    EXPECT_EQ(formatDate(when, zone, DateMode::parse("unix")), "1700000600");
    EXPECT_EQ(formatDate(when, zone, DateMode::parse("format:%Y/%m %H")), "2023/11 16");
}

TEST(DateFormatTest, DefaultFormatDoesNotPadDayOfMonth) {
    EXPECT_EQ(formatDate(1704153600, "+0000", DateMode{}), "Tue Jan 2 00:00:00 2024 +0000");
}

TEST(DateFormatTest, UnknownStyleIsRejected) {
    EXPECT_THROW(DateMode::parse("bogus"), DateError);
}

TEST(DateFormatTest, RelativeDatesFollowGitThresholds) {
    const std::int64_t now = 2000000000;
    EXPECT_EQ(formatRelativeDate(now - 1, now), "1 second ago");
    EXPECT_EQ(formatRelativeDate(now - 89, now), "89 seconds ago");
    EXPECT_EQ(formatRelativeDate(now - 90, now), "2 minutes ago");
    EXPECT_EQ(formatRelativeDate(now - 3 * 3600, now), "3 hours ago");
    EXPECT_EQ(formatRelativeDate(now - 86400, now), "24 hours ago");
    EXPECT_EQ(formatRelativeDate(now - 2 * 86400, now), "2 days ago");
    EXPECT_EQ(formatRelativeDate(now - 20 * 86400, now), "3 weeks ago");
    EXPECT_EQ(formatRelativeDate(now - 100 * 86400, now), "3 months ago");
    EXPECT_EQ(formatRelativeDate(now - 400 * 86400, now), "1 year, 1 month ago");
    EXPECT_EQ(formatRelativeDate(now - 3000 * 86400, now), "8 years ago");
    EXPECT_EQ(formatRelativeDate(now + 10, now), "in the future");
}

TEST(DateParseTest, AcceptsUnixAndIsoDates) {
    const std::int64_t now = 1800000000;
    EXPECT_EQ(parseApproxidate("1700000000", now), 1700000000);
    EXPECT_EQ(parseApproxidate("@1700000000", now), 1700000000);
    EXPECT_EQ(parseApproxidate("2023-11-14T10:00:00Z", now), 1699956000);
    EXPECT_EQ(parseApproxidate("2023-11-14 10:00:05 +0200", now), 1699948805);
    EXPECT_EQ(parseApproxidate("Tue, 14 Nov 2023 16:53:20 -0530", now), 1700000600);
    EXPECT_EQ(parseApproxidate("Tue Nov 14 16:53:20 2023 -0530", now), 1700000600);
}

TEST(DateParseTest, AcceptsRelativeDates) {
    const std::int64_t now = 1800000000;
    EXPECT_EQ(parseApproxidate("now", now), now);
    EXPECT_EQ(parseApproxidate("yesterday", now), now - 86400);
    EXPECT_EQ(parseApproxidate("2 days ago", now), now - 2 * 86400);
    EXPECT_EQ(parseApproxidate("3 weeks ago", now), now - 21 * 86400);
    EXPECT_EQ(parseApproxidate("1 month ago", now), now - 30 * 86400);
    EXPECT_FALSE(parseApproxidate("not a date", now).has_value());
}

TEST(OutputTest, ParsesColorSpecifications) {
    EXPECT_EQ(ansi::parseColor("red"), "\033[31m");
    EXPECT_EQ(ansi::parseColor("bold red"), "\033[1;31m");
    EXPECT_EQ(ansi::parseColor("red blue"), "\033[31;44m");
    EXPECT_EQ(ansi::parseColor("brightgreen"), "\033[92m");
    EXPECT_EQ(ansi::parseColor("reset"), "\033[m");
    EXPECT_EQ(ansi::parseColor("208"), "\033[38;5;208m");
    EXPECT_EQ(ansi::parseColor("#ff0080"), "\033[38;2;255;0;128m");
    EXPECT_EQ(ansi::parseColor("normal"), "");
    EXPECT_FALSE(ansi::parseColor("chartreuse").has_value());
}

TEST(OutputTest, ParsesColorWhen) {
    EXPECT_EQ(parseColorWhen("always"), ColorWhen::Always);
    EXPECT_EQ(parseColorWhen("never"), ColorWhen::Never);
    EXPECT_EQ(parseColorWhen("false"), ColorWhen::Never);
    EXPECT_EQ(parseColorWhen("auto"), ColorWhen::Auto);
    EXPECT_EQ(parseColorWhen("true"), ColorWhen::Auto);
    EXPECT_FALSE(parseColorWhen("sometimes").has_value());
}

TEST(OutputTest, ColorDecisionHonoursOverrideThenConfig) {
    TestRepo repo;
    auto gitDir = repo.initGitDir();
    std::ofstream(gitDir / "config") << "[color]\n\tui = always\n\tdiff = never\n";
    ScopedEnv global("GIT_CONFIG_GLOBAL", "/dev/null");
    Config config(gitDir / "config");
    EXPECT_TRUE(OutputSettings::useColor(&config, "diff", ColorWhen::Always));
    EXPECT_FALSE(OutputSettings::useColor(&config, "diff", std::nullopt));
    EXPECT_TRUE(OutputSettings::useColor(&config, "branch", std::nullopt));
    EXPECT_FALSE(OutputSettings::useColor(nullptr, "", ColorWhen::Never));
}

TEST(OutputTest, NoPagerWhenStdoutIsNotATerminal) {
    if (isatty(1)) GTEST_SKIP() << "stdout is a terminal";
    EXPECT_FALSE(OutputSettings::pagerCommand(nullptr, "log").has_value());
}

TEST(PrettyTest, ParsesFormatNames) {
    EXPECT_EQ(PrettyOptions::parse("oneline")->style, PrettyStyle::Oneline);
    EXPECT_TRUE(PrettyOptions::parse("oneline")->useTerminator);
    EXPECT_EQ(PrettyOptions::parse("fuller")->style, PrettyStyle::Fuller);
    auto format = PrettyOptions::parse("format:%h");
    EXPECT_EQ(format->style, PrettyStyle::User);
    EXPECT_FALSE(format->useTerminator);
    auto bare = PrettyOptions::parse("%h %s");
    EXPECT_EQ(bare->userFormat, "%h %s");
    EXPECT_TRUE(bare->useTerminator);
    EXPECT_FALSE(PrettyOptions::parse("nonsense").has_value());
}

TEST(PrettyTest, SplitsSubjectAndBody) {
    auto parts = splitMessage("\nfirst line  \nsecond line\n\n\nbody one\nbody two\n");
    EXPECT_EQ(parts.subject, "first line second line");
    EXPECT_EQ(parts.body, "body one\nbody two\n");
}

TEST(GraphTest, DrawsMergeAndCollapse) {
    CommitGraph graph(nullptr, false);
    std::vector<std::string> lines;
    auto drain = [&]() {
        bool shown = false;
        while (!shown) lines.push_back(graph.nextLine(&shown));
        while (!graph.isCommitFinished()) lines.push_back(graph.nextLine());
    };
    graph.update("merge", {"main", "side"});
    drain();
    graph.update("side", {"base"});
    drain();
    graph.update("main", {"base"});
    drain();
    graph.update("base", {});
    drain();
    EXPECT_EQ(lines, (std::vector<std::string>{"*   ", "|\\  ", "| * ", "* | ", "|/  ", "* "}));
}
