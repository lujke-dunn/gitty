#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/blob.h"
#include "core/database.h"
#include "core/object_util.h"
#include <fstream>
#include <map>
#include <random>

namespace fs = std::filesystem;
using namespace std::string_literals;

namespace {
    std::string randomBytes(size_t size, unsigned seed) {
        std::mt19937 generator(seed);
        std::uniform_int_distribution<int> byte(0, 255);
        std::string data(size, '\0');
        for (auto& c : data) c = static_cast<char>(byte(generator));
        return data;
    }

    class FakeObjectSource : public ObjectSource {
    public:
        std::map<std::string, RawObject> objects;

        bool contains(const std::string& oid) const override { return objects.count(oid) > 0; }

        std::optional<RawObject> read(const std::string& oid) const override {
            auto it = objects.find(oid);
            if (it == objects.end()) return std::nullopt;
            return it->second;
        }

        void collectOidsWithPrefix(const std::string& prefix, std::set<std::string>& out) const override {
            for (const auto& [oid, object] : objects) {
                if (oid.rfind(prefix, 0) == 0) out.insert(oid);
            }
        }
    };
}

class ObjectLayerTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path objectsPath;

    void SetUp() override {
        objectsPath = repo.initGitDir() / "objects";
    }
};

TEST_F(ObjectLayerTest, CompressRoundTrip) {
    std::string data = "hello\0world"s;
    EXPECT_EQ(ObjectUtils::decompress(ObjectUtils::compress(data)), data);
    EXPECT_EQ(ObjectUtils::decompress(ObjectUtils::compress("")), "");
}

TEST_F(ObjectLayerTest, DecompressRejectsGarbageAndTruncatedStreams) {
    EXPECT_THROW(ObjectUtils::decompress("definitely not zlib"), std::runtime_error);
    std::string compressed = ObjectUtils::compress(randomBytes(10000, 1));
    EXPECT_THROW(ObjectUtils::decompress(compressed.substr(0, compressed.size() / 2)), std::runtime_error);
}

TEST_F(ObjectLayerTest, HexHelpers) {
    std::string binary = "\x00\x01\xab\xff"s;
    EXPECT_EQ(ObjectUtils::toHex(binary), "0001abff");
    EXPECT_EQ(ObjectUtils::fromHex("0001ABff"), binary);
    EXPECT_THROW(ObjectUtils::fromHex("zz"), std::runtime_error);
    EXPECT_TRUE(ObjectUtils::isFullOid(std::string(40, 'a')));
    EXPECT_FALSE(ObjectUtils::isFullOid(std::string(39, 'a')));
    EXPECT_FALSE(ObjectUtils::isFullOid(std::string(40, 'g')));
}

TEST_F(ObjectLayerTest, HashMatchesGitBlobHash) {
    EXPECT_EQ(ObjectUtils::hashObject("blob", "hello world\n"), "3b18e512dba79e4c8300dd08aeb37f8e728b8dad");
    EXPECT_EQ(ObjectUtils::hashObject("blob", ""), "e69de29bb2d1d6434b8b29ae775ad8c2e48c5391");
}

TEST_F(ObjectLayerTest, LargeObjectRoundTripsThroughDatabase) {
    std::string big = randomBytes(3 * 1024 * 1024 + 17, 42);
    Database database(objectsPath);
    std::string oid = database.writeObject("blob", big);

    RawObject object = database.read(oid);
    EXPECT_EQ(object.type, "blob");
    EXPECT_EQ(object.content.size(), big.size());
    EXPECT_EQ(object.content, big);

    auto [type, content] = ObjectUtils::parseObject(ObjectUtils::readObject(objectsPath, oid));
    EXPECT_EQ(type, "blob");
    EXPECT_EQ(content, big);
}

TEST_F(ObjectLayerTest, LargeObjectReadableByRealGit) {
    if (!TestRepo::gitAvailable()) GTEST_SKIP() << "git not on PATH";
    std::string big(2 * 1024 * 1024, 'x');
    std::string oid = Database(objectsPath).writeObject("blob", big);
    EXPECT_EQ(repo.runGit("cat-file -s " + oid), std::to_string(big.size()) + "\n");
}

TEST_F(ObjectLayerTest, StoreSetsOidAndReturnsIt) {
    Blob blob("content");
    std::string oid = Database(objectsPath).store(blob);
    EXPECT_EQ(oid, blob.getOid());
    EXPECT_EQ(oid, ObjectUtils::hashObject("blob", "content"));
}

TEST_F(ObjectLayerTest, WriteSkipsExistingObjectsAndLeavesNoTempFiles) {
    Database database(objectsPath);
    std::string oid = database.writeObject("blob", "same");
    fs::path path = ObjectUtils::loosePath(objectsPath, oid);
    auto firstWrite = fs::last_write_time(path);

    EXPECT_EQ(database.writeObject("blob", "same"), oid);
    EXPECT_EQ(fs::last_write_time(path), firstWrite);

    size_t files = 0;
    for (const auto& entry : fs::recursive_directory_iterator(objectsPath)) {
        if (entry.is_regular_file()) ++files;
    }
    EXPECT_EQ(files, 1u);
}

TEST_F(ObjectLayerTest, LooseObjectsAreReadOnly) {
    std::string oid = Database(objectsPath).writeObject("blob", "ro");
    auto perms = fs::status(ObjectUtils::loosePath(objectsPath, oid)).permissions();
    EXPECT_EQ(perms & fs::perms::owner_write, fs::perms::none);
}

TEST_F(ObjectLayerTest, ExistsAndMissingObject) {
    Database database(objectsPath);
    std::string oid = database.writeObject("blob", "x");
    EXPECT_TRUE(database.exists(oid));
    std::string missing(40, '0');
    EXPECT_FALSE(database.exists(missing));
    EXPECT_THROW(database.read(missing), ObjectNotFoundError);
}

TEST_F(ObjectLayerTest, ReadTypedRejectsWrongType) {
    Database database(objectsPath);
    std::string oid = database.writeObject("blob", "x");
    EXPECT_NO_THROW(database.readTyped(oid, "blob"));
    EXPECT_THROW(database.readTyped(oid, "commit"), std::runtime_error);
}

TEST_F(ObjectLayerTest, ParseObjectRejectsSizeMismatch) {
    EXPECT_THROW(ObjectUtils::parseObject("blob 5\0abc"s), std::runtime_error);
    EXPECT_THROW(ObjectUtils::parseObject("blob"), std::runtime_error);
}

TEST_F(ObjectLayerTest, FallbackSourceServesMissingLooseObjects) {
    auto source = std::make_unique<FakeObjectSource>();
    std::string packedOid = ObjectUtils::hashObject("blob", "packed");
    source->objects[packedOid] = RawObject{"blob", "packed"};

    Database database(objectsPath);
    database.addFallbackSource(std::move(source));

    EXPECT_TRUE(database.exists(packedOid));
    EXPECT_EQ(database.read(packedOid).content, "packed");
    EXPECT_EQ(database.writeObject("blob", "packed"), packedOid);
    EXPECT_FALSE(fs::exists(ObjectUtils::loosePath(objectsPath, packedOid)));
    EXPECT_EQ(database.findOidsWithPrefix(packedOid.substr(0, 6)).count(packedOid), 1u);
}

TEST_F(ObjectLayerTest, FindOidsWithPrefix) {
    Database database(objectsPath);
    std::string oid = database.writeObject("blob", "prefix me");
    auto matches = database.findOidsWithPrefix(oid.substr(0, 5));
    ASSERT_EQ(matches.size(), 1u);
    EXPECT_EQ(*matches.begin(), oid);
    EXPECT_TRUE(database.findOidsWithPrefix("ffffffff").empty() || oid.rfind("ffffffff", 0) == 0);
}
