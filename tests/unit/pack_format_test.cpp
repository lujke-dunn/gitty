#include <gtest/gtest.h>
#include "test_repo.h"
#include "core/database.h"
#include "core/index_pack.h"
#include "core/object_util.h"
#include "core/pack_format.h"
#include "core/pack_index.h"
#include "core/pack_reader.h"
#include <fstream>

namespace fs = std::filesystem;
using namespace std::string_literals;

namespace {
    std::string deltaVarint(uint64_t value) {
        std::string out;
        do {
            auto byte = static_cast<uint8_t>(value & 0x7f);
            value >>= 7;
            if (value) byte |= 0x80;
            out += static_cast<char>(byte);
        } while (value);
        return out;
    }

    std::string copyOp(uint32_t offset, uint32_t size) {
        std::string args;
        uint8_t opcode = 0x80;
        for (int i = 0; i < 4; ++i) {
            uint8_t byte = (offset >> (8 * i)) & 0xff;
            if (byte) { opcode |= (1 << i); args += static_cast<char>(byte); }
        }
        for (int i = 0; i < 3; ++i) {
            uint8_t byte = (size >> (8 * i)) & 0xff;
            if (byte) { opcode |= (1 << (4 + i)); args += static_cast<char>(byte); }
        }
        return std::string(1, static_cast<char>(opcode)) + args;
    }

    std::string insertOp(const std::string& text) {
        return std::string(1, static_cast<char>(text.size())) + text;
    }

    std::string ofsDistance(uint64_t distance) {
        std::string bytes(1, static_cast<char>(distance & 0x7f));
        distance >>= 7;
        while (distance) {
            --distance;
            bytes.insert(bytes.begin(), static_cast<char>(0x80 | (distance & 0x7f)));
            distance >>= 7;
        }
        return bytes;
    }

    struct SyntheticPack {
        std::string bytes;
        std::vector<uint64_t> offsets;
    };

    class PackBuilder {
        std::string body;
        std::vector<uint64_t> offsets;
        uint32_t count = 0;
    public:
        uint64_t addBase(int type, const std::string& content) {
            uint64_t offset = 12 + body.size();
            body += PackFormat::encodeEntryHeader(type, content.size());
            body += ObjectUtils::compress(content);
            offsets.push_back(offset);
            ++count;
            return offset;
        }
        uint64_t addOfsDelta(uint64_t baseOffset, const std::string& delta) {
            uint64_t offset = 12 + body.size();
            body += PackFormat::encodeEntryHeader(PackFormat::kOfsDelta, delta.size());
            body += ofsDistance(offset - baseOffset);
            body += ObjectUtils::compress(delta);
            offsets.push_back(offset);
            ++count;
            return offset;
        }
        uint64_t addRefDelta(const std::string& baseHex, const std::string& delta) {
            uint64_t offset = 12 + body.size();
            body += PackFormat::encodeEntryHeader(PackFormat::kRefDelta, delta.size());
            body += ObjectUtils::fromHex(baseHex);
            body += ObjectUtils::compress(delta);
            offsets.push_back(offset);
            ++count;
            return offset;
        }
        SyntheticPack finish() const {
            std::string out = "PACK";
            PackFormat::appendBigEndian32(out, 2);
            PackFormat::appendBigEndian32(out, count);
            out += body;
            out += PackFormat::sha1Raw(reinterpret_cast<const uint8_t*>(out.data()), out.size());
            return {out, offsets};
        }
    };

    void writeBytes(const fs::path& path, const std::string& bytes) {
        std::ofstream file(path, std::ios::binary);
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }

    std::string readBytes(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
}

TEST(PackFormatTest, ApplyDeltaCopiesAndInserts) {
    std::string base = "hello, packed world";
    std::string delta = deltaVarint(base.size()) + deltaVarint(17) + copyOp(0, 7) + insertOp("there") +
                        copyOp(13, 5);
    EXPECT_EQ(PackFormat::applyDelta(base, delta), "hello, there worl");
}

TEST(PackFormatTest, ApplyDeltaRejectsMalformedInput) {
    std::string base = "abcdef";
    EXPECT_THROW(PackFormat::applyDelta(base, deltaVarint(5) + deltaVarint(1) + insertOp("x")),
                 PackFormat::CorruptPackError);
    EXPECT_THROW(PackFormat::applyDelta(base, deltaVarint(6) + deltaVarint(2) + insertOp("x")),
                 PackFormat::CorruptPackError);
    EXPECT_THROW(PackFormat::applyDelta(base, deltaVarint(6) + deltaVarint(4) + copyOp(4, 4)),
                 PackFormat::CorruptPackError);
    EXPECT_THROW(PackFormat::applyDelta(base, deltaVarint(6) + deltaVarint(1) + "\0"s),
                 PackFormat::CorruptPackError);
    EXPECT_THROW(PackFormat::applyDelta(base, deltaVarint(6) + deltaVarint(1) + insertOp("xy")),
                 PackFormat::CorruptPackError);
    EXPECT_THROW(PackFormat::applyDelta(base, deltaVarint(6)), PackFormat::CorruptPackError);
}

TEST(PackFormatTest, CopyWithZeroSizeMeansSixtyFourKilobytes) {
    std::string base(0x10000 + 10, 'z');
    base[5] = 'a';
    std::string delta = deltaVarint(base.size()) + deltaVarint(0x10000) + "\x80"s;
    std::string target = PackFormat::applyDelta(base, delta);
    ASSERT_EQ(target.size(), 0x10000u);
    EXPECT_EQ(target[5], 'a');
}

TEST(PackFormatTest, EntryHeaderRoundTrip) {
    for (uint64_t size : {0ull, 15ull, 16ull, 127ull, 4096ull, 1ull << 33}) {
        std::string encoded = PackFormat::encodeEntryHeader(PackFormat::kBlob, size);
        auto header = PackFormat::parseEntryHeader(reinterpret_cast<const uint8_t*>(encoded.data()), encoded.size(), 12);
        EXPECT_EQ(header.type, PackFormat::kBlob);
        EXPECT_EQ(header.size, size);
        EXPECT_EQ(header.headerLength, encoded.size());
    }
}

TEST(PackFormatTest, OfsDeltaOffsetDecoding) {
    for (uint64_t distance : {1ull, 127ull, 128ull, 16511ull, 16512ull, 1000000ull}) {
        std::string encoded = PackFormat::encodeEntryHeader(PackFormat::kOfsDelta, 3) + ofsDistance(distance);
        uint64_t entryOffset = distance + 100;
        auto header = PackFormat::parseEntryHeader(reinterpret_cast<const uint8_t*>(encoded.data()), encoded.size(),
                                                   entryOffset);
        EXPECT_EQ(header.baseOffset, 100u) << distance;
    }
    std::string bad = PackFormat::encodeEntryHeader(PackFormat::kOfsDelta, 3) + ofsDistance(50);
    EXPECT_THROW(PackFormat::parseEntryHeader(reinterpret_cast<const uint8_t*>(bad.data()), bad.size(), 20),
                 PackFormat::CorruptPackError);
}

TEST(PackFormatTest, InflateExactValidatesSize) {
    std::string compressed = ObjectUtils::compress("twelve bytes");
    const auto* bytes = reinterpret_cast<const uint8_t*>(compressed.data());
    size_t consumed = 0;
    EXPECT_EQ(PackFormat::inflateExact(bytes, compressed.size(), 12, &consumed), "twelve bytes");
    EXPECT_EQ(consumed, compressed.size());
    std::string padded = compressed + "trailing";
    EXPECT_EQ(PackFormat::inflateExact(reinterpret_cast<const uint8_t*>(padded.data()), padded.size(), 12, &consumed),
              "twelve bytes");
    EXPECT_EQ(consumed, compressed.size());
    EXPECT_THROW(PackFormat::inflateExact(bytes, compressed.size(), 11), PackFormat::CorruptPackError);
    EXPECT_THROW(PackFormat::inflateExact(bytes, compressed.size(), 13), PackFormat::CorruptPackError);
    EXPECT_THROW(PackFormat::inflateExact(bytes, compressed.size() - 3, 12), PackFormat::CorruptPackError);
}

TEST(PackObjectCacheTest, EvictsLeastRecentlyUsed) {
    PackObjectCache cache(100, 3);
    auto make = [](const std::string& text) { return std::make_shared<const RawObject>(RawObject{"blob", text}); };
    cache.put(1, make("a"));
    cache.put(2, make("b"));
    cache.put(3, make("c"));
    ASSERT_NE(cache.get(1), nullptr);
    cache.put(4, make("d"));
    EXPECT_EQ(cache.get(2), nullptr);
    EXPECT_NE(cache.get(1), nullptr);
    EXPECT_NE(cache.get(3), nullptr);
    EXPECT_NE(cache.get(4), nullptr);
    cache.put(5, make(std::string(20, 'x')));
    cache.put(6, make(std::string(20, 'y')));
    EXPECT_LE(cache.bytes(), 100u);
    cache.put(7, make(std::string(30, 'z')));
    EXPECT_EQ(cache.get(7), nullptr);
}

class SyntheticPackTest : public ::testing::Test {
protected:
    TestRepo repo;
    fs::path objects;
    fs::path packDir;

    void SetUp() override {
        objects = repo.initGitDir() / "objects";
        packDir = objects / "pack";
    }
};

TEST_F(SyntheticPackTest, IndexesAndReadsDeltaChains) {
    std::string base = "line one\nline two\nline three\n";
    std::string second = "line one\nline 2\nline three\n";
    std::string third = "line one\nline 2\nline three\nline four\n";
    std::string fourth = "line one\nline 2\n";

    PackBuilder builder;
    uint64_t baseOffset = builder.addBase(PackFormat::kBlob, base);
    uint64_t secondOffset = builder.addOfsDelta(baseOffset, deltaVarint(base.size()) + deltaVarint(second.size()) +
                                                                copyOp(0, 14) + insertOp("2") + copyOp(17, 12));
    builder.addRefDelta(ObjectUtils::hashObject("blob", second), deltaVarint(second.size()) +
                                                                     deltaVarint(third.size()) +
                                                                     copyOp(0, second.size()) + insertOp("line four\n"));
    builder.addOfsDelta(secondOffset, deltaVarint(second.size()) + deltaVarint(fourth.size()) + copyOp(0, 16));
    builder.addBase(PackFormat::kCommit, "tree 0000000000000000000000000000000000000000\n\nmsg\n");
    SyntheticPack pack = builder.finish();

    Database database(objects);
    IndexPackResult result = indexPackData(database, pack.bytes, packDir);
    EXPECT_EQ(result.objectCount, 5u);
    EXPECT_EQ(result.deltaCount, 3u);
    EXPECT_TRUE(fs::exists(result.packPath));
    EXPECT_TRUE(fs::exists(result.indexPath));
    EXPECT_EQ(result.packPath.filename().string(), "pack-" + result.packHash + ".pack");

    Database reopened(objects);
    EXPECT_EQ(reopened.packCount(), 1u);
    for (const auto& content : {base, second, third, fourth}) {
        std::string oid = ObjectUtils::hashObject("blob", content);
        ASSERT_TRUE(reopened.exists(oid));
        RawObject object = reopened.read(oid);
        EXPECT_EQ(object.type, "blob");
        EXPECT_EQ(object.content, content);
    }

    PackObjectSource source(result.indexPath);
    EXPECT_TRUE(source.verify());
    EXPECT_EQ(source.readAtOffset(pack.offsets[3]).content, fourth);
}

TEST_F(SyntheticPackTest, RejectsCorruptedPacks) {
    PackBuilder builder;
    builder.addBase(PackFormat::kBlob, "content");
    SyntheticPack pack = builder.finish();
    Database database(objects);

    std::string badChecksum = pack.bytes;
    badChecksum.back() ^= 1;
    EXPECT_THROW(indexPackData(database, badChecksum, packDir), PackFormat::CorruptPackError);

    std::string badSignature = pack.bytes;
    badSignature[0] = 'X';
    EXPECT_THROW(indexPackData(database, badSignature, packDir), PackFormat::CorruptPackError);

    PackBuilder missingBase;
    missingBase.addRefDelta(ObjectUtils::hashObject("blob", "absent"), deltaVarint(6) + deltaVarint(1) + insertOp("x"));
    IndexPackOptions fix;
    fix.fixThin = true;
    EXPECT_THROW(indexPackData(database, missingBase.finish().bytes, packDir, fix), PackFormat::CorruptPackError);
    EXPECT_FALSE(fs::exists(packDir) && !fs::is_empty(packDir));
}

TEST_F(SyntheticPackTest, FixThinAppendsLocalBases) {
    Database database(objects);
    std::string localContent = "local base object\n";
    std::string localOid = database.writeObject("blob", localContent);
    std::string derived = "local base object\nplus more\n";

    PackBuilder builder;
    builder.addRefDelta(localOid, deltaVarint(localContent.size()) + deltaVarint(derived.size()) +
                                      copyOp(0, localContent.size()) + insertOp("plus more\n"));
    SyntheticPack pack = builder.finish();

    EXPECT_THROW(indexPackData(database, pack.bytes, packDir), PackFormat::CorruptPackError);

    IndexPackOptions options;
    options.fixThin = true;
    IndexPackResult result = indexPackData(database, pack.bytes, packDir, options);
    EXPECT_EQ(result.objectCount, 2u);
    EXPECT_EQ(result.thinBasesAppended, 1u);

    fs::remove(ObjectUtils::loosePath(objects, localOid));
    Database reopened(objects);
    EXPECT_EQ(reopened.read(localOid).content, localContent);
    EXPECT_EQ(reopened.read(ObjectUtils::hashObject("blob", derived)).content, derived);
    EXPECT_TRUE(PackObjectSource(result.indexPath).verify());
}

TEST_F(SyntheticPackTest, UnpackObjectsWritesLooseObjects) {
    std::string base = "unpack me please";
    PackBuilder builder;
    uint64_t baseOffset = builder.addBase(PackFormat::kBlob, base);
    builder.addOfsDelta(baseOffset, deltaVarint(base.size()) + deltaVarint(9) + copyOp(0, 9));
    Database database(objects);
    UnpackResult result = unpackObjectsData(database, builder.finish().bytes);
    EXPECT_EQ(result.objectCount, 2u);
    EXPECT_EQ(result.deltaCount, 1u);
    EXPECT_TRUE(fs::exists(ObjectUtils::loosePath(objects, ObjectUtils::hashObject("blob", "unpack me"))));
    EXPECT_EQ(database.read(ObjectUtils::hashObject("blob", base)).content, base);
}

TEST_F(SyntheticPackTest, IndexV2LargeOffsetsAndV1RoundTrip) {
    std::vector<PackIndexEntry> entries;
    std::vector<uint64_t> offsets = {12, 0x7fffffffull, 0x80000000ull, 0x123456789ull, 4000};
    for (size_t i = 0; i < offsets.size(); ++i) {
        std::string oid = ObjectUtils::fromHex(ObjectUtils::hashObject("blob", std::to_string(i)));
        entries.push_back({oid, offsets[i], static_cast<uint32_t>(i * 7)});
    }
    std::string checksum(20, '\x42');
    fs::create_directories(packDir);
    writeBytes(packDir / "big.idx", PackIndex::serializeV2(entries, checksum));

    PackIndex index(packDir / "big.idx");
    EXPECT_EQ(index.getVersion(), 2u);
    ASSERT_EQ(index.size(), entries.size());
    EXPECT_TRUE(index.verify());
    EXPECT_EQ(index.packChecksum(), checksum);
    for (const auto& entry : entries) {
        auto position = index.findPosition(entry.oid);
        ASSERT_TRUE(position.has_value());
        EXPECT_EQ(index.offsetAt(*position), entry.offset);
        EXPECT_EQ(index.crcAt(*position), entry.crc32);
    }
    std::string raw = readBytes(packDir / "big.idx");
    EXPECT_EQ(raw.size(), 8 + 1024 + entries.size() * 28 + 2 * 8 + 40);

    entries.erase(entries.begin() + 3);
    writeBytes(packDir / "v1.idx", PackIndex::serializeV1(entries, checksum));
    PackIndex v1(packDir / "v1.idx");
    EXPECT_EQ(v1.getVersion(), 1u);
    EXPECT_TRUE(v1.verify());
    for (const auto& entry : entries) {
        EXPECT_EQ(v1.findOffset(entry.oid), entry.offset);
        EXPECT_FALSE(v1.crcAt(*v1.findPosition(entry.oid)).has_value());
    }
    EXPECT_FALSE(v1.findOffset(ObjectUtils::fromHex(ObjectUtils::hashObject("blob", "missing"))).has_value());

    std::string hex = ObjectUtils::toHex(entries[0].oid);
    std::set<std::string> matches;
    v1.collectOidsWithPrefix(hex.substr(0, 5), matches);
    EXPECT_EQ(matches.count(hex), 1u);
    matches.clear();
    v1.collectOidsWithPrefix(hex.substr(0, 1), matches);
    for (const auto& match : matches) EXPECT_EQ(match[0], hex[0]);
    EXPECT_GE(matches.size(), 1u);
}

TEST_F(SyntheticPackTest, CorruptIndexIsRejected) {
    fs::create_directories(packDir);
    writeBytes(packDir / "short.idx", "\xfftOc\0\0\0\2"s);
    EXPECT_THROW(PackIndex(packDir / "short.idx"), PackFormat::CorruptPackError);
}
