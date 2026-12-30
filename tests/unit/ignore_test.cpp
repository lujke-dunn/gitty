#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/config.h"
#include "core/ignore.h"
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

struct WildCase {
    const char* pattern;
    const char* text;
    bool pathname;
    bool expected;
};

TEST(WildmatchTest, MatchesGitWildmatchSemantics) {
    const WildCase cases[] = {
        {"foo", "foo", true, true},
        {"bar", "foo", true, false},
        {"", "", true, true},
        {"???", "foo", true, true},
        {"??", "foo", true, false},
        {"*", "foo", true, true},
        {"f*", "foo", true, true},
        {"*f", "foo", true, false},
        {"*foo*", "foo", true, true},
        {"*ob*a*r*", "foobar", true, true},
        {"*ab", "aaaaaaabababab", true, true},
        {"foo\\*", "foo*", true, true},
        {"foo\\*bar", "foobar", true, false},
        {"f\\\\oo", "f\\oo", true, true},
        {"*[al]?", "ball", true, true},
        {"[ten]", "ten", true, false},
        {"**[!te]", "ten", true, true},
        {"**[!ten]", "ten", true, false},
        {"t[a-g]n", "ten", true, true},
        {"t[!a-g]n", "ten", true, false},
        {"t[!a-g]n", "ton", true, true},
        {"t[^a-g]n", "ton", true, true},
        {"a[]]b", "a]b", true, true},
        {"a[]-]b", "a-b", true, true},
        {"a[]-]b", "a]b", true, true},
        {"a[]-]b", "aab", true, false},
        {"a[]a-]b", "aab", true, true},
        {"]", "]", true, true},
        {"foo*bar", "foo/baz/bar", true, false},
        {"foo**bar", "foo/baz/bar", true, false},
        {"foo**bar", "foobazbar", true, true},
        {"foo/**/bar", "foo/baz/bar", true, true},
        {"foo/**/**/bar", "foo/baz/bar", true, true},
        {"foo/**/bar", "foo/b/a/z/bar", true, true},
        {"foo/**/bar", "foo/bar", true, true},
        {"foo/**", "foo/bar/baz", true, true},
        {"foo/**", "foo", true, false},
        {"**/foo", "foo", true, true},
        {"**/foo", "a/b/foo", true, true},
        {"**/bar*", "deep/foo/bar/baz", true, false},
        {"**/bar/*", "deep/foo/bar/baz", true, true},
        {"**/bar/*", "deep/foo/bar/baz/", true, false},
        {"**/bar/**", "deep/foo/bar/baz/", true, true},
        {"**/bar/*", "deep/foo/bar", true, false},
        {"**/bar/**", "deep/foo/bar/", true, true},
        {"*/bar/**", "foo/bar/baz/x", true, true},
        {"*/bar/**", "deep/foo/bar/baz/x", true, false},
        {"**/bar/*/*", "deep/foo/bar/baz/x", true, true},
        {"foo?bar", "foo/bar", true, false},
        {"foo[/]bar", "foo/bar", true, false},
        {"foo*bar", "foo/bar", false, true},
        {"*.c", "src/main.c", false, true},
        {"*.c", "src/main.c", true, false},
        {"[[:alpha:]][[:digit:]][[:upper:]]", "a1B", true, true},
        {"[[:digit:][:upper:][:space:]]", "a", true, false},
        {"[[:digit:][:upper:][:space:]]", "A", true, true},
        {"[[:digit:][:upper:][:space:]]", "1", true, true},
        {"[[:space:]]", " ", true, true},
        {"[[:xdigit:]]", "f", true, true},
        {"[[:xdigit:]]", "g", true, false},
        {"[a-c[:digit:]x-z]", "5", true, true},
        {"[a-c[:digit:]x-z]", "y", true, true},
        {"[a-c[:digit:]x-z]", "q", true, false},
        {"[\\-^]", "]", true, false},
        {"[\\-^]", "-", true, true},
        {"[\\]]", "]", true, true},
        {"[\\]]", "\\]", true, false},
        {"\\#foo", "#foo", true, true},
        {"\\!foo", "!foo", true, true},
        {"-*-*-*-*-*-*-12-*-*-*-m-*-*-*", "-adobe-courier-bold-o-normal--12-120-75-75-m-70-iso8859-1", true, true},
        {"-*-*-*-*-*-*-12-*-*-*-m-*-*-*", "-adobe-courier-bold-o-normal--12-120-75-75-X-70-iso8859-1", true, false},
        {"XXX/*/*/*/*/*/*/12/*/*/*/m/*/*/*", "XXX/adobe/courier/bold/o/normal//12/120/75/75/m/70/iso8859/1", true, true},
        {"**/*a*b*g*n*t", "abcd/abcdefg/abcdefghijk/abcdefghijklmnop.txt", true, true},
        {"**/*a*b*g*n*t", "abcd/abcdefg/abcdefghijk/abcdefghijklmnop.txtz", true, false},
    };
    for (const auto& c : cases) {
        EXPECT_EQ(wildmatch(c.pattern, c.text, c.pathname ? kWildmatchPathname : kWildmatchNone), c.expected)
            << "pattern '" << c.pattern << "' text '" << c.text << "' pathname " << c.pathname;
    }
}

TEST(IgnorePatternTest, ParsesCommentsBlankAndEscapes) {
    EXPECT_FALSE(IgnorePattern::parse("# comment", "").has_value());
    EXPECT_FALSE(IgnorePattern::parse("", "").has_value());
    EXPECT_FALSE(IgnorePattern::parse("   ", "").has_value());

    auto hash = IgnorePattern::parse("\\#file", "");
    ASSERT_TRUE(hash.has_value());
    EXPECT_FALSE(hash->negated);
    EXPECT_TRUE(hash->matches("#file", false));

    auto bang = IgnorePattern::parse("\\!important", "");
    ASSERT_TRUE(bang.has_value());
    EXPECT_FALSE(bang->negated);
    EXPECT_TRUE(bang->matches("!important", false));

    auto negated = IgnorePattern::parse("!keep.log", "");
    ASSERT_TRUE(negated.has_value());
    EXPECT_TRUE(negated->negated);
}

TEST(IgnorePatternTest, TrailingSpacesTrimmedUnlessEscaped) {
    auto trimmed = IgnorePattern::parse("name  ", "");
    ASSERT_TRUE(trimmed.has_value());
    EXPECT_TRUE(trimmed->matches("name", false));

    auto escaped = IgnorePattern::parse("name\\ ", "");
    ASSERT_TRUE(escaped.has_value());
    EXPECT_TRUE(escaped->matches("name ", false));
    EXPECT_FALSE(escaped->matches("name", false));

    auto crlf = IgnorePattern::parse("dos\r", "");
    ASSERT_TRUE(crlf.has_value());
    EXPECT_TRUE(crlf->matches("dos", false));
}

TEST(IgnorePatternTest, BasenamePatternsMatchAtAnyDepth) {
    auto pattern = IgnorePattern::parse("*.o", "");
    EXPECT_TRUE(pattern->matches("main.o", false));
    EXPECT_TRUE(pattern->matches("src/lib/main.o", false));
    EXPECT_FALSE(pattern->matches("main.c", false));
}

TEST(IgnorePatternTest, SlashAnchorsPattern) {
    auto leading = IgnorePattern::parse("/root.txt", "");
    EXPECT_TRUE(leading->matches("root.txt", false));
    EXPECT_FALSE(leading->matches("sub/root.txt", false));

    auto middle = IgnorePattern::parse("doc/frotz", "");
    EXPECT_TRUE(middle->matches("doc/frotz", false));
    EXPECT_FALSE(middle->matches("a/doc/frotz", false));
}

TEST(IgnorePatternTest, TrailingSlashMatchesDirectoriesOnly) {
    auto pattern = IgnorePattern::parse("build/", "");
    EXPECT_TRUE(pattern->matches("build", true));
    EXPECT_TRUE(pattern->matches("src/build", true));
    EXPECT_FALSE(pattern->matches("build", false));
}

TEST(IgnorePatternTest, PatternsAreRelativeToTheirGitignoreDirectory) {
    auto pattern = IgnorePattern::parse("/gen", "src");
    EXPECT_TRUE(pattern->matches("src/gen", false));
    EXPECT_FALSE(pattern->matches("gen", false));
    EXPECT_FALSE(pattern->matches("src/x/gen", false));
    EXPECT_FALSE(pattern->matches("srcx/gen", false));
}

TEST(IgnorePatternTest, DoubleStarForms) {
    auto leading = IgnorePattern::parse("**/logs", "");
    EXPECT_TRUE(leading->matches("logs", true));
    EXPECT_TRUE(leading->matches("a/b/logs", true));

    auto trailing = IgnorePattern::parse("abc/**", "");
    EXPECT_TRUE(trailing->matches("abc/x/y", false));
    EXPECT_FALSE(trailing->matches("abc", true));

    auto middle = IgnorePattern::parse("a/**/b", "");
    EXPECT_TRUE(middle->matches("a/b", false));
    EXPECT_TRUE(middle->matches("a/x/y/b", false));
}

TEST(IgnoreListTest, LastMatchingPatternWins) {
    IgnoreList list = IgnoreList::fromText("*.log\n!keep.log\n");
    const IgnorePattern* ignored = list.lastMatch("x.log", false);
    ASSERT_NE(ignored, nullptr);
    EXPECT_FALSE(ignored->negated);
    const IgnorePattern* kept = list.lastMatch("keep.log", false);
    ASSERT_NE(kept, nullptr);
    EXPECT_TRUE(kept->negated);
    EXPECT_EQ(list.lastMatch("x.txt", false), nullptr);
}

TEST(IgnoreListTest, SkipsByteOrderMark) {
    IgnoreList list = IgnoreList::fromText("\xEF\xBB\xBF*.tmp\n");
    EXPECT_NE(list.lastMatch("a.tmp", false), nullptr);
}

class IgnoreRulesTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path root;
    fs::path gitDir;
    std::unique_ptr<ScopedEnv> home;
    std::unique_ptr<ScopedEnv> xdg;

    void SetUp() override {
        root = repo.getPath();
        gitDir = repo.initGitDir();
        fs::create_directories(root / "home");
        home = std::make_unique<ScopedEnv>("HOME", (root / "home").string());
        xdg = std::make_unique<ScopedEnv>("XDG_CONFIG_HOME", std::nullopt);
    }
};

TEST_F(IgnoreRulesTest, NestedGitignoreOverridesParent) {
    repo.writeFile(".gitignore", "*.log\n");
    repo.writeFile("sub/.gitignore", "!important.log\n");
    IgnoreRules rules(root, gitDir);
    EXPECT_TRUE(rules.isIgnored("x.log", false));
    EXPECT_TRUE(rules.isIgnored("sub/x.log", false));
    EXPECT_FALSE(rules.isIgnored("sub/important.log", false));
    EXPECT_TRUE(rules.isIgnored("important.log", false));
}

TEST_F(IgnoreRulesTest, CannotReincludeFileWhenParentDirectoryExcluded) {
    repo.writeFile(".gitignore", "build/\n!build/keep.txt\n");
    IgnoreRules rules(root, gitDir);
    EXPECT_TRUE(rules.isIgnored("build/keep.txt", false));
    EXPECT_EQ(rules.excludedAncestorOrSelf("build/keep.txt", false).value_or(""), "build");
}

TEST_F(IgnoreRulesTest, ReincludeWorksWhenOnlyContentsExcluded) {
    repo.writeFile(".gitignore", "build/*\n!build/keep.txt\n");
    IgnoreRules rules(root, gitDir);
    EXPECT_FALSE(rules.isIgnored("build/keep.txt", false));
    EXPECT_TRUE(rules.isIgnored("build/other.txt", false));
}

TEST_F(IgnoreRulesTest, InfoExcludeIsHonoured) {
    fs::create_directories(gitDir / "info");
    std::ofstream(gitDir / "info" / "exclude") << "secret.txt\n";
    IgnoreRules rules(root, gitDir);
    EXPECT_TRUE(rules.isIgnored("secret.txt", false));
    EXPECT_TRUE(rules.isIgnored("a/secret.txt", false));
}

TEST_F(IgnoreRulesTest, GitignoreTakesPrecedenceOverInfoExclude) {
    fs::create_directories(gitDir / "info");
    std::ofstream(gitDir / "info" / "exclude") << "*.txt\n";
    repo.writeFile(".gitignore", "!notes.txt\n");
    IgnoreRules rules(root, gitDir);
    EXPECT_FALSE(rules.isIgnored("notes.txt", false));
    EXPECT_TRUE(rules.isIgnored("other.txt", false));
}

TEST_F(IgnoreRulesTest, DefaultExcludesFileUsesXdgLocation) {
    repo.writeFile("home/.config/git/ignore", "*.swp\n");
    IgnoreRules rules(root, gitDir);
    EXPECT_TRUE(rules.isIgnored("file.swp", false));

    ScopedEnv xdgSet("XDG_CONFIG_HOME", (root / "xdg").string());
    repo.writeFile("xdg/git/ignore", "*.bak\n");
    IgnoreRules xdgRules(root, gitDir);
    EXPECT_TRUE(xdgRules.isIgnored("file.bak", false));
    EXPECT_FALSE(xdgRules.isIgnored("file.swp", false));
}

TEST_F(IgnoreRulesTest, ConfiguredExcludesFileExpandsHome) {
    repo.writeFile("home/my-ignore", "*.cache\n");
    std::ofstream(gitDir / "config") << "[core]\n\texcludesFile = ~/my-ignore\n";
    Config config = Config::forRepository(gitDir);
    IgnoreRules rules(root, gitDir, &config);
    EXPECT_TRUE(rules.isIgnored("x.cache", false));
}

TEST_F(IgnoreRulesTest, InfoExcludeBeatsCoreExcludesFile) {
    repo.writeFile("home/.config/git/ignore", "*.txt\n");
    fs::create_directories(gitDir / "info");
    std::ofstream(gitDir / "info" / "exclude") << "!a.txt\n";
    IgnoreRules rules(root, gitDir);
    EXPECT_FALSE(rules.isIgnored("a.txt", false));
    EXPECT_TRUE(rules.isIgnored("b.txt", false));
}
