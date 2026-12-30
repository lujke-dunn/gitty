#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/database.h"
#include "core/object_util.h"
#include "core/refs.h"
#include "core/rev_walk.h"
#include "core/revision.h"
#include <map>

namespace fs = std::filesystem;

class RevWalkTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path gitDir;
    std::unique_ptr<Database> database;
    std::map<std::string, std::string> names;

    void SetUp() override {
        gitDir = repo.initGitDir();
        database = std::make_unique<Database>(gitDir / "objects");
    }

    std::string blob(const std::string& content) {
        return database->writeObject("blob", content);
    }

    std::string tree(const std::map<std::string, std::string>& files) {
        std::map<std::string, std::map<std::string, std::string>> subdirectories;
        std::map<std::string, std::pair<std::string, std::string>> entries;
        for (const auto& [path, content] : files) {
            size_t slash = path.find('/');
            if (slash == std::string::npos) {
                entries[path] = {"100644", blob(content)};
            } else {
                subdirectories[path.substr(0, slash)][path.substr(slash + 1)] = content;
            }
        }
        for (const auto& [name, children] : subdirectories) entries[name] = {"40000", tree(children)};
        std::string content;
        for (const auto& [name, entry] : entries) {
            content += entry.first + " " + name + std::string(1, '\0') + ObjectUtils::fromHex(entry.second);
        }
        return database->writeObject("tree", content);
    }

    std::string commit(const std::string& name, const std::vector<std::string>& parents, std::int64_t time,
                       const std::map<std::string, std::string>& files = {}, const std::string& author = "Alice <alice@example.com>") {
        std::string content = "tree " + tree(files) + "\n";
        for (const auto& parent : parents) content += "parent " + names.at(parent) + "\n";
        content += "author " + author + " " + std::to_string(time) + " +0000\n";
        content += "committer Committer <c@example.com> " + std::to_string(time) + " +0000\n\n" + name + "\n";
        std::string oid = database->writeObject("commit", content);
        names[name] = oid;
        return oid;
    }

    std::string nameOf(const std::string& oid) const {
        for (const auto& [name, value] : names) {
            if (value == oid) return name;
        }
        return oid;
    }

    std::vector<std::string> walk(RevWalkOptions options) {
        RevWalk walker(*database);
        std::vector<std::string> result;
        for (const auto& walked : walker.run(options)) result.push_back(nameOf(walked.oid));
        return result;
    }

    RevWalkOptions from(std::vector<std::string> include, std::vector<std::string> exclude = {}) {
        RevWalkOptions options;
        for (const auto& name : include) options.include.push_back(names.at(name));
        for (const auto& name : exclude) options.exclude.push_back(names.at(name));
        return options;
    }

    void buildMergeHistory() {
        commit("root", {}, 100);
        commit("main1", {"root"}, 200);
        commit("side1", {"root"}, 300);
        commit("main2", {"main1"}, 400);
        commit("side2", {"side1"}, 500);
        commit("merge", {"main2", "side2"}, 600);
        commit("tip", {"merge"}, 700);
    }

    using Names = std::vector<std::string>;
};

TEST_F(RevWalkTest, LinearHistoryIsNewestFirst) {
    commit("a", {}, 100);
    commit("b", {"a"}, 200);
    commit("c", {"b"}, 300);
    EXPECT_EQ(walk(from({"c"})), (Names{"c", "b", "a"}));
}

TEST_F(RevWalkTest, DefaultOrderInterleavesBranchesByCommitDate) {
    buildMergeHistory();
    EXPECT_EQ(walk(from({"tip"})), (Names{"tip", "merge", "side2", "main2", "side1", "main1", "root"}));
}

TEST_F(RevWalkTest, EqualDatesKeepDiscoveryOrder) {
    commit("root", {}, 100);
    commit("left", {"root"}, 200);
    commit("right", {"root"}, 200);
    commit("merge", {"left", "right"}, 300);
    EXPECT_EQ(walk(from({"merge"})), (Names{"merge", "left", "right", "root"}));
}

TEST_F(RevWalkTest, TopoOrderShowsSideBranchContiguously) {
    buildMergeHistory();
    RevWalkOptions options = from({"tip"});
    options.sort = RevSort::Topo;
    EXPECT_EQ(walk(options), (Names{"tip", "merge", "side2", "side1", "main2", "main1", "root"}));
}

TEST_F(RevWalkTest, TopoOrderNeverShowsParentBeforeChildDespiteClockSkew) {
    commit("root", {}, 500);
    commit("child", {"root"}, 100);
    commit("grandchild", {"child"}, 50);
    RevWalkOptions options = from({"grandchild"});
    options.sort = RevSort::Topo;
    EXPECT_EQ(walk(options), (Names{"grandchild", "child", "root"}));
}

TEST_F(RevWalkTest, StartingFromSeveralTipsVisitsSharedHistoryOnce) {
    buildMergeHistory();
    EXPECT_EQ(walk(from({"main2", "side2"})), (Names{"side2", "main2", "side1", "main1", "root"}));
}

TEST_F(RevWalkTest, ExclusionHidesReachableCommits) {
    buildMergeHistory();
    EXPECT_EQ(walk(from({"tip"}, {"main2"})), (Names{"tip", "merge", "side2", "side1"}));
}

TEST_F(RevWalkTest, TwoDotRangeFromRevisionArgument) {
    buildMergeHistory();
    RevWalkOptions options;
    Refs refs(gitDir);
    refs.updateRef("refs/heads/main", names["main2"]);
    refs.updateRef("refs/heads/side", names["side2"]);
    RevisionResolver resolver(gitDir);
    addRevisionArgument(options, "main..side", resolver, *database);
    EXPECT_EQ(walk(options), (Names{"side2", "side1"}));
}

TEST_F(RevWalkTest, CaretArgumentExcludes) {
    buildMergeHistory();
    Refs refs(gitDir);
    refs.updateRef("refs/heads/side", names["side2"]);
    RevWalkOptions options;
    RevisionResolver resolver(gitDir);
    addRevisionArgument(options, names["tip"], resolver, *database);
    addRevisionArgument(options, "^side", resolver, *database);
    EXPECT_EQ(walk(options), (Names{"tip", "merge", "main2", "main1"}));
}

TEST_F(RevWalkTest, SymmetricDifferenceExcludesMergeBase) {
    buildMergeHistory();
    Refs refs(gitDir);
    refs.updateRef("refs/heads/main", names["main2"]);
    refs.updateRef("refs/heads/side", names["side2"]);
    RevWalkOptions options;
    RevisionResolver resolver(gitDir);
    addRevisionArgument(options, "main...side", resolver, *database);
    EXPECT_EQ(walk(options), (Names{"side2", "main2", "side1", "main1"}));
}

TEST_F(RevWalkTest, FirstParentFollowsOnlyMainline) {
    buildMergeHistory();
    RevWalkOptions options = from({"tip"});
    options.firstParent = true;
    EXPECT_EQ(walk(options), (Names{"tip", "merge", "main2", "main1", "root"}));
}

TEST_F(RevWalkTest, MaxCountSkipAndReverse) {
    buildMergeHistory();
    RevWalkOptions options = from({"tip"});
    options.skip = 1;
    options.maxCount = 3;
    EXPECT_EQ(walk(options), (Names{"merge", "side2", "main2"}));
    options.reverse = true;
    EXPECT_EQ(walk(options), (Names{"main2", "side2", "merge"}));
}

TEST_F(RevWalkTest, MergeFiltersSelectByParentCount) {
    buildMergeHistory();
    RevWalkOptions merges = from({"tip"});
    merges.minParents = 2;
    EXPECT_EQ(walk(merges), (Names{"merge"}));
    RevWalkOptions noMerges = from({"tip"});
    noMerges.maxParents = 1;
    EXPECT_EQ(walk(noMerges), (Names{"tip", "side2", "main2", "side1", "main1", "root"}));
}

TEST_F(RevWalkTest, AuthorAndGrepFilters) {
    commit("first", {}, 100, {}, "Alice <alice@example.com>");
    commit("second fix", {"first"}, 200, {}, "Bob <bob@example.com>");
    commit("third fix", {"second fix"}, 300, {}, "Alice <alice@example.com>");

    RevWalkOptions byAuthor = from({"third fix"});
    byAuthor.authorPatterns = {"alice@"};
    EXPECT_EQ(walk(byAuthor), (Names{"third fix", "first"}));

    RevWalkOptions byGrep = from({"third fix"});
    byGrep.grepPatterns = {"^s.* fix$"};
    EXPECT_EQ(walk(byGrep), (Names{"second fix"}));

    RevWalkOptions both = from({"third fix"});
    both.authorPatterns = {"Alice"};
    both.grepPatterns = {"FIX"};
    both.ignoreCase = true;
    EXPECT_EQ(walk(both), (Names{"third fix"}));
}

TEST_F(RevWalkTest, SinceAndUntilFilterByCommitterDate) {
    commit("a", {}, 100);
    commit("b", {"a"}, 200);
    commit("c", {"b"}, 300);
    RevWalkOptions options = from({"c"});
    options.since = 150;
    options.until = 250;
    EXPECT_EQ(walk(options), (Names{"b"}));
}

TEST_F(RevWalkTest, PathLimitingShowsOnlyCommitsTouchingPath) {
    commit("add", {}, 100, {{"src/a.txt", "1"}, {"other.txt", "x"}});
    commit("unrelated", {"add"}, 200, {{"src/a.txt", "1"}, {"other.txt", "y"}});
    commit("change", {"unrelated"}, 300, {{"src/a.txt", "2"}, {"other.txt", "y"}});
    commit("remove", {"change"}, 400, {{"other.txt", "y"}});

    RevWalkOptions file = from({"remove"});
    file.paths = {"src/a.txt"};
    EXPECT_EQ(walk(file), (Names{"remove", "change", "add"}));

    RevWalkOptions directory = from({"remove"});
    directory.paths = {"src/"};
    EXPECT_EQ(walk(directory), (Names{"remove", "change", "add"}));

    RevWalkOptions other = from({"remove"});
    other.paths = {"other.txt"};
    EXPECT_EQ(walk(other), (Names{"unrelated", "add"}));
}

TEST_F(RevWalkTest, PathLimitingSimplifiesMergesToTreesameParent) {
    commit("root", {}, 100, {{"f", "0"}, {"g", "0"}});
    commit("side", {"root"}, 200, {{"f", "0"}, {"g", "1"}});
    commit("main", {"root"}, 300, {{"f", "1"}, {"g", "0"}});
    commit("merge", {"main", "side"}, 400, {{"f", "1"}, {"g", "1"}});

    RevWalkOptions onF = from({"merge"});
    onF.paths = {"f"};
    EXPECT_EQ(walk(onF), (Names{"main", "root"}));

    RevWalkOptions onG = from({"merge"});
    onG.paths = {"g"};
    EXPECT_EQ(walk(onG), (Names{"side", "root"}));
}

TEST_F(RevWalkTest, PathLimitingShowsMergeThatDiffersFromAllParents) {
    commit("root", {}, 100, {{"f", "0"}});
    commit("left", {"root"}, 200, {{"f", "1"}});
    commit("right", {"root"}, 300, {{"f", "2"}});
    commit("merge", {"left", "right"}, 400, {{"f", "3"}});
    RevWalkOptions options = from({"merge"});
    options.paths = {"f"};
    EXPECT_EQ(walk(options), (Names{"merge", "right", "left", "root"}));
}

TEST_F(RevWalkTest, RewrittenParentsSkipTreesameCommits) {
    commit("root", {}, 100, {{"f", "0"}});
    commit("noise", {"root"}, 200, {{"f", "0"}, {"n", "1"}});
    commit("change", {"noise"}, 300, {{"f", "1"}, {"n", "1"}});
    RevWalkOptions options = from({"change"});
    options.paths = {"f"};
    options.rewriteParents = true;
    RevWalk walker(*database);
    auto result = walker.run(options);
    ASSERT_EQ(result.size(), 2u);
    EXPECT_EQ(result[0].parents, (std::vector<std::string>{names["root"]}));
    EXPECT_TRUE(result[1].parents.empty());
}

TEST_F(RevWalkTest, AllRefTipsPeelsTagsAndIncludesHead) {
    buildMergeHistory();
    Refs refs(gitDir);
    refs.updateRef("refs/heads/master", names["tip"]);
    std::string tag = database->writeObject("tag", "object " + names["side1"] +
                                                       "\ntype commit\ntag v1\ntagger T <t@x> 1 +0000\n\nmsg\n");
    refs.updateRef("refs/tags/v1", tag);
    auto tips = allRefTips(gitDir, *database);
    EXPECT_EQ(tips, (std::vector<std::string>{names["tip"], names["side1"]}));
}

TEST_F(RevWalkTest, MergeBaseOfDivergedBranches) {
    buildMergeHistory();
    EXPECT_EQ(mergeBase(*database, names["main2"], names["side2"]), names["root"]);
    EXPECT_EQ(mergeBase(*database, names["tip"], names["side1"]), names["side1"]);
    EXPECT_EQ(mergeBase(*database, names["main2"], names["main2"]), names["main2"]);
}

TEST_F(RevWalkTest, MergeBaseOfUnrelatedHistoriesIsEmpty) {
    commit("a", {}, 100);
    commit("b", {}, 200);
    EXPECT_FALSE(mergeBase(*database, names["a"], names["b"]).has_value());
    EXPECT_FALSE(isAncestor(*database, names["a"], names["b"]));
}

TEST_F(RevWalkTest, CrissCrossMergeHasTwoBestCommonAncestors) {
    commit("root", {}, 100);
    commit("x", {"root"}, 200);
    commit("y", {"root"}, 300);
    commit("left", {"x", "y"}, 400);
    commit("right", {"y", "x"}, 500);
    auto bases = mergeBases(*database, names["left"], names["right"]);
    EXPECT_EQ(bases, (std::vector<std::string>{names["y"], names["x"]}));
}

TEST_F(RevWalkTest, MergeBaseIgnoresRedundantOlderCandidates) {
    buildMergeHistory();
    commit("later", {"side2"}, 800);
    auto bases = mergeBases(*database, names["tip"], names["later"]);
    EXPECT_EQ(bases, (std::vector<std::string>{names["side2"]}));
}

TEST_F(RevWalkTest, IsAncestorOnBranchingHistory) {
    buildMergeHistory();
    EXPECT_TRUE(isAncestor(*database, names["root"], names["tip"]));
    EXPECT_TRUE(isAncestor(*database, names["side1"], names["merge"]));
    EXPECT_TRUE(isAncestor(*database, names["tip"], names["tip"]));
    EXPECT_FALSE(isAncestor(*database, names["tip"], names["root"]));
    EXPECT_FALSE(isAncestor(*database, names["side2"], names["main2"]));
}
