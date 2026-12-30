#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/database.h"
#include "core/object_util.h"
#include "core/refs.h"
#include "core/revision.h"
#include <fstream>
#include <map>

namespace fs = std::filesystem;

class RevisionTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path gitDir;
    std::unique_ptr<Database> database;
    std::unique_ptr<Refs> refs;
    std::string tree;
    int counter = 0;

    std::string root, second, side, merge, tip;

    void SetUp() override {
        gitDir = repo.initGitDir();
        database = std::make_unique<Database>(gitDir / "objects");
        refs = std::make_unique<Refs>(gitDir);
        tree = database->writeObject("tree", "");

        root = commit({});
        second = commit({root});
        side = commit({root});
        merge = commit({second, side});
        tip = commit({merge});
        refs->updateRef("refs/heads/master", tip);
    }

    std::string commit(const std::vector<std::string>& parents) {
        std::string content = "tree " + tree + "\n";
        for (const auto& parent : parents) content += "parent " + parent + "\n";
        std::string ident = "T <t@example.com> " + std::to_string(1700000000 + counter++) + " +0000";
        content += "author " + ident + "\ncommitter " + ident + "\n\ncommit " + std::to_string(counter) + "\n";
        return database->writeObject("commit", content);
    }

    std::string annotatedTag(const std::string& target, const std::string& type, const std::string& name) {
        std::string content = "object " + target + "\ntype " + type + "\ntag " + name +
                              "\ntagger T <t@example.com> 1 +0000\n\nmsg\n";
        return database->writeObject("tag", content);
    }

    std::string resolve(const std::string& revision) const {
        return RevisionResolver(gitDir).resolve(revision);
    }

    std::string errorFor(const std::string& revision) const {
        try {
            resolve(revision);
        } catch (const RevisionError& error) {
            return error.what();
        }
        return "";
    }
};

TEST_F(RevisionTest, ResolvesHeadAndAt) {
    EXPECT_EQ(resolve("HEAD"), tip);
    EXPECT_EQ(resolve("@"), tip);
}

TEST_F(RevisionTest, ResolvesFullAndShortOids) {
    EXPECT_EQ(resolve(second), second);
    EXPECT_EQ(resolve(second.substr(0, 4)), second);
    EXPECT_EQ(resolve(second.substr(0, 12)), second);
    std::string upper = second;
    for (auto& c : upper) c = static_cast<char>(std::toupper(c));
    EXPECT_EQ(resolve(upper), second);
}

TEST_F(RevisionTest, ShortOidBelowFourCharactersIsUnknown) {
    EXPECT_EQ(errorFor(second.substr(0, 3)),
              "ambiguous argument '" + second.substr(0, 3) + "': unknown revision or path not in the working tree.");
}

TEST_F(RevisionTest, AmbiguousShortOidIsReported) {
    std::map<std::string, std::string> byPrefix;
    std::string collision;
    for (int i = 0; collision.empty(); ++i) {
        std::string oid = database->writeObject("blob", "blob " + std::to_string(i));
        std::string prefix = oid.substr(0, 4);
        if (byPrefix.count(prefix)) collision = prefix;
        byPrefix[prefix] = oid;
    }
    EXPECT_EQ(errorFor(collision), "short object ID " + collision + " is ambiguous");
}

TEST_F(RevisionTest, ResolvesBranchesTagsRemotesAndFullRefNames) {
    refs->updateRef("refs/heads/feature/x.y", second);
    refs->updateRef("refs/tags/light", root);
    refs->updateRef("refs/remotes/origin/main", side);
    refs->updateSymbolicRef("refs/remotes/origin/HEAD", "refs/remotes/origin/main");

    EXPECT_EQ(resolve("master"), tip);
    EXPECT_EQ(resolve("feature/x.y"), second);
    EXPECT_EQ(resolve("heads/feature/x.y"), second);
    EXPECT_EQ(resolve("refs/heads/feature/x.y"), second);
    EXPECT_EQ(resolve("light"), root);
    EXPECT_EQ(resolve("tags/light"), root);
    EXPECT_EQ(resolve("origin/main"), side);
    EXPECT_EQ(resolve("remotes/origin/main"), side);
    EXPECT_EQ(resolve("origin"), side);
}

TEST_F(RevisionTest, TagsTakePrecedenceOverBranchesWithTheSameName) {
    refs->updateRef("refs/tags/dup", root);
    refs->updateRef("refs/heads/dup", second);
    EXPECT_EQ(resolve("dup"), root);
}

TEST_F(RevisionTest, PackedRefsAreResolved) {
    std::ofstream(gitDir / "packed-refs") << side << " refs/heads/packed\n";
    EXPECT_EQ(resolve("packed"), side);
}

TEST_F(RevisionTest, AnnotatedTagsPeelToCommitsWhenNeeded) {
    std::string tagOid = annotatedTag(second, "commit", "v1");
    std::string tagOfTag = annotatedTag(tagOid, "tag", "v1-again");
    refs->updateRef("refs/tags/v1", tagOid);
    refs->updateRef("refs/tags/v1-again", tagOfTag);

    EXPECT_EQ(resolve("v1"), tagOid);
    EXPECT_EQ(resolve("v1^{}"), second);
    EXPECT_EQ(resolve("v1-again^{}"), second);
    EXPECT_EQ(resolve("v1^{commit}"), second);
    EXPECT_EQ(resolve("v1~1"), root);
    EXPECT_EQ(resolve("v1^"), root);
    EXPECT_EQ(RevisionResolver(gitDir).resolveCommit("v1-again"), second);
    EXPECT_EQ(resolve("v1^{tree}"), tree);
    EXPECT_EQ(resolve("v1^{tag}"), tagOid);
}

TEST_F(RevisionTest, TildeAndCaretNavigation) {
    EXPECT_EQ(resolve("HEAD~"), merge);
    EXPECT_EQ(resolve("HEAD~1"), merge);
    EXPECT_EQ(resolve("HEAD^"), merge);
    EXPECT_EQ(resolve("HEAD^1"), merge);
    EXPECT_EQ(resolve("HEAD~2"), second);
    EXPECT_EQ(resolve("HEAD~3"), root);
    EXPECT_EQ(resolve("HEAD^0"), tip);
    EXPECT_EQ(resolve("HEAD~0"), tip);
    EXPECT_EQ(resolve(merge + "^2"), side);
}

TEST_F(RevisionTest, ChainedSuffixes) {
    EXPECT_EQ(resolve("HEAD^^"), second);
    EXPECT_EQ(resolve("HEAD~1^2"), side);
    EXPECT_EQ(resolve("HEAD^1^2~1"), root);
    EXPECT_EQ(resolve("master~1^2^"), root);
    EXPECT_EQ(resolve(tip.substr(0, 7) + "~2~1"), root);
    EXPECT_EQ(resolve("HEAD^{commit}~1"), merge);
}

TEST_F(RevisionTest, TreeResolution) {
    EXPECT_EQ(RevisionResolver(gitDir).resolveTree("HEAD"), tree);
    EXPECT_EQ(resolve("HEAD^{tree}"), tree);
}

TEST_F(RevisionTest, ErrorsMirrorGitWording) {
    auto unknown = [](const std::string& revision) {
        return "ambiguous argument '" + revision + "': unknown revision or path not in the working tree.";
    };
    EXPECT_EQ(errorFor("nosuch"), unknown("nosuch"));
    EXPECT_EQ(errorFor("HEAD~4"), unknown("HEAD~4"));
    EXPECT_EQ(errorFor("HEAD^2"), unknown("HEAD^2"));
    EXPECT_EQ(errorFor(merge + "^3"), unknown(merge + "^3"));
    EXPECT_EQ(errorFor("HEAD~x"), unknown("HEAD~x"));
    EXPECT_EQ(errorFor("~1"), unknown("~1"));
    EXPECT_EQ(errorFor("HEAD^{blob}"), unknown("HEAD^{blob}"));
    EXPECT_EQ(errorFor(std::string(40, '0')), unknown(std::string(40, '0')));
}

TEST_F(RevisionTest, UnbornHeadIsUnknown) {
    refs->setHeadToBranch("unborn");
    EXPECT_EQ(errorFor("HEAD"), "ambiguous argument 'HEAD': unknown revision or path not in the working tree.");
}

TEST_F(RevisionTest, AgreesWithRealGitRevParse) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not on PATH";
    for (const std::string revision : {"HEAD", "HEAD~2", "HEAD^1^2", "master~3", "HEAD^{tree}"}) {
        std::string expected = repo.runGit("rev-parse '" + revision + "'");
        EXPECT_EQ(resolve(revision) + "\n", expected) << revision;
    }
}
