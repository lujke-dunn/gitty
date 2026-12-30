#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/database.h"
#include "core/entry.h"
#include "core/object_parser.h"
#include "core/object_util.h"
#include "core/tree.h"
#include "core/tree_builder.h"
#include "core/tree_reader.h"

namespace fs = std::filesystem;
using namespace std::string_literals;

namespace {
    const std::string kTreeOid = "88e38705fdbd3608cddbe904b67c731f3234c451";
    const std::string kParentA = "2fb7e6b97a594fa7f9ccb927849e95c7c70e39f5";
    const std::string kParentB = "3fb7e6b97a594fa7f9ccb927849e95c7c70e39f6";
}

TEST(ObjectParserTest, ParseTreeRoundTripsTreeBuilderOutput) {
    std::string blobA = ObjectUtils::hashObject("blob", "a");
    std::string blobB = ObjectUtils::hashObject("blob", "b");
    std::unique_ptr<Tree> root = TreeBuilder().build({
        Entry("z.txt", blobA, 0100644),
        Entry("run.sh", blobB, 0100755),
        Entry("dir/inner.txt", blobA, 0100644),
    });
    root->traverse([](Tree& tree) { tree.setOid(ObjectUtils::hashObject("tree", tree.getContent())); });

    std::vector<TreeEntry> entries = parseTree(root->getContent());
    ASSERT_EQ(entries.size(), 3u);
    EXPECT_EQ(entries[0].name, "dir");
    EXPECT_TRUE(entries[0].isTree());
    EXPECT_EQ(entries[0].mode, 040000);
    EXPECT_EQ(entries[1].name, "run.sh");
    EXPECT_EQ(entries[1].mode, 0100755);
    EXPECT_EQ(entries[1].oid, blobB);
    EXPECT_EQ(entries[2].name, "z.txt");
    EXPECT_EQ(entries[2].oid, blobA);
}

TEST(ObjectParserTest, ParseTreeHandlesNamesWithSpaces) {
    std::string content = "100644 my file.txt\0"s + ObjectUtils::fromHex(kTreeOid);
    auto entries = parseTree(content);
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].name, "my file.txt");
    EXPECT_EQ(entries[0].oid, kTreeOid);
}

TEST(ObjectParserTest, ParseTreeRejectsTruncatedEntries) {
    EXPECT_THROW(parseTree("100644 name\0abc"s), std::runtime_error);
    EXPECT_THROW(parseTree("100644 name"), std::runtime_error);
    EXPECT_TRUE(parseTree("").empty());
}

TEST(ObjectParserTest, ParseCommitWithMultipleParentsAndMultilineMessage) {
    std::string content =
        "tree " + kTreeOid + "\n"
        "parent " + kParentA + "\n"
        "parent " + kParentB + "\n"
        "author A U Thor <a@example.com> 1700000000 +0100\n"
        "committer C O Mitter <c@example.com> 1700000001 -0500\n"
        "\n"
        "Subject line\n\nBody line\n";
    CommitData commit = parseCommit(content);
    EXPECT_EQ(commit.tree, kTreeOid);
    ASSERT_EQ(commit.parents.size(), 2u);
    EXPECT_EQ(commit.parents[0], kParentA);
    EXPECT_EQ(commit.parents[1], kParentB);
    EXPECT_EQ(commit.author, "A U Thor <a@example.com> 1700000000 +0100");
    EXPECT_EQ(commit.committer, "C O Mitter <c@example.com> 1700000001 -0500");
    EXPECT_EQ(commit.message, "Subject line\n\nBody line\n");
}

TEST(ObjectParserTest, ParseCommitSkipsContinuationHeaders) {
    std::string content =
        "tree " + kTreeOid + "\n"
        "author A <a@x> 1 +0000\n"
        "committer A <a@x> 1 +0000\n"
        "gpgsig -----BEGIN PGP SIGNATURE-----\n"
        " parent " + kParentA + "\n"
        " -----END PGP SIGNATURE-----\n"
        "\n"
        "msg\n";
    CommitData commit = parseCommit(content);
    EXPECT_TRUE(commit.parents.empty());
    EXPECT_EQ(commit.message, "msg\n");
}

TEST(ObjectParserTest, ParseCommitRequiresTree) {
    EXPECT_THROW(parseCommit("author A <a@x> 1 +0000\n\nmsg\n"), std::runtime_error);
}

TEST(ObjectParserTest, ParseTag) {
    std::string content =
        "object " + kParentA + "\n"
        "type commit\n"
        "tag v1.0\n"
        "tagger T <t@x> 5 +0000\n"
        "\n"
        "release\n";
    TagData tag = parseTag(content);
    EXPECT_EQ(tag.object, kParentA);
    EXPECT_EQ(tag.type, "commit");
    EXPECT_EQ(tag.tag, "v1.0");
    EXPECT_EQ(tag.tagger, "T <t@x> 5 +0000");
    EXPECT_EQ(tag.message, "release\n");
}

TEST(ObjectParserTest, ParseSignature) {
    Signature signature = parseSignature("Jane Q Public <jane@example.com> 1512742583 -0730");
    EXPECT_EQ(signature.name, "Jane Q Public");
    EXPECT_EQ(signature.email, "jane@example.com");
    EXPECT_EQ(signature.timestamp, 1512742583);
    EXPECT_EQ(signature.timezone, "-0730");
    EXPECT_THROW(parseSignature("no email here"), std::runtime_error);
}

TEST(ObjectParserTest, FlattenTreeReadsNestedTreesFromDatabase) {
    TestRepo repo;
    Database database(repo.initGitDir() / "objects");
    std::string blob = database.writeObject("blob", "nested");
    std::unique_ptr<Tree> root = TreeBuilder().build({Entry("a/b/c.txt", blob, 0100644), Entry("top", blob, 0100644)});
    root->traverse([&](Tree& tree) { database.store(tree); });

    auto files = flattenTree(database, root->getOid());
    ASSERT_EQ(files.size(), 2u);
    EXPECT_EQ(files.at("a/b/c.txt").oid, blob);
    EXPECT_EQ(files.at("top").name, "top");
}
