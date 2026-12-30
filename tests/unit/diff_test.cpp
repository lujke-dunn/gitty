#include <gtest/gtest.h>
#include "core/diff.h"
#include <string>
#include <vector>

namespace {

std::string numberedLines(int count) {
  std::string text;
  for (int i = 1; i <= count; i++) {
    text += std::to_string(i) + "\n";
  }
  return text;
}

std::string replaceLine(const std::string& text, int lineNumber, const std::string& replacement) {
  auto lines = diff::splitLines(text);
  lines[lineNumber - 1] = replacement;
  std::string joined;
  for (const auto& line : lines) {
    joined += line;
  }
  return joined;
}

}

TEST(DiffLibraryTest, SplitLinesPreservesTerminators) {
  auto lines = diff::splitLines("a\r\nb\nc");
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_EQ(lines[0], "a\r\n");
  EXPECT_EQ(lines[1], "b\n");
  EXPECT_EQ(lines[2], "c");
  EXPECT_TRUE(diff::splitLines("").empty());
}

TEST(DiffLibraryTest, IdenticalInputsProduceNoChanges) {
  auto lines = diff::splitLines(numberedLines(10));
  EXPECT_TRUE(diff::diffLines(lines, lines).empty());
  EXPECT_TRUE(diff::buildHunks(lines, lines).empty());
  EXPECT_EQ(diff::unifiedDiff("", ""), "");
}

TEST(DiffLibraryTest, EmptyToContentIsAllInsert) {
  EXPECT_EQ(diff::unifiedDiff("", "a\nb\n"), "@@ -0,0 +1,2 @@\n+a\n+b\n");
  auto edits = diff::editScript(std::vector<std::string>{}, diff::splitLines("a\nb\n"));
  ASSERT_EQ(edits.size(), 2u);
  EXPECT_EQ(edits[0].type, diff::EditType::Insert);
  EXPECT_EQ(edits[1].type, diff::EditType::Insert);
  EXPECT_EQ(edits[1].newIndex, 1u);
}

TEST(DiffLibraryTest, ContentToEmptyIsAllDelete) {
  EXPECT_EQ(diff::unifiedDiff("a\nb\nc\n", ""), "@@ -1,3 +0,0 @@\n-a\n-b\n-c\n");
}

TEST(DiffLibraryTest, SingleLineFilesOmitCountOfOne) {
  EXPECT_EQ(diff::unifiedDiff("a\n", "b\n"), "@@ -1 +1 @@\n-a\n+b\n");
}

TEST(DiffLibraryTest, SingleChangeInLongFileIsExactlyOneHunk) {
  std::string before = numberedLines(40);
  std::string after = replaceLine(before, 20, "changed\n");
  auto oldLines = diff::splitLines(before);
  auto newLines = diff::splitLines(after);
  auto hunks = diff::buildHunks(oldLines, newLines);
  ASSERT_EQ(hunks.size(), 1u);
  EXPECT_EQ(diff::formatHunkHeader(hunks[0]), "@@ -17,7 +17,7 @@");
  EXPECT_EQ(diff::formatHunks(hunks, oldLines, newLines),
            "@@ -17,7 +17,7 @@\n 17\n 18\n 19\n-20\n+changed\n 21\n 22\n 23\n");
}

TEST(DiffLibraryTest, ChangesWithinTwiceContextMergeIntoOneHunk) {
  std::string before = numberedLines(30);
  std::string after = replaceLine(replaceLine(before, 10, "x\n"), 16, "y\n");
  auto hunks = diff::buildHunks(diff::splitLines(before), diff::splitLines(after));
  ASSERT_EQ(hunks.size(), 1u);
  EXPECT_EQ(diff::formatHunkHeader(hunks[0]), "@@ -7,13 +7,13 @@");
}

TEST(DiffLibraryTest, ChangesFurtherApartThanTwiceContextSplit) {
  std::string before = numberedLines(30);
  std::string after = replaceLine(replaceLine(before, 10, "x\n"), 18, "y\n");
  auto hunks = diff::buildHunks(diff::splitLines(before), diff::splitLines(after));
  ASSERT_EQ(hunks.size(), 2u);
  EXPECT_EQ(diff::formatHunkHeader(hunks[0]), "@@ -7,7 +7,7 @@");
  EXPECT_EQ(diff::formatHunkHeader(hunks[1]), "@@ -15,7 +15,7 @@");
}

TEST(DiffLibraryTest, AdjacentChangesShareOneHunk) {
  std::string before = numberedLines(10);
  std::string after = replaceLine(replaceLine(before, 4, "x\n"), 6, "y\n");
  auto hunks = diff::buildHunks(diff::splitLines(before), diff::splitLines(after));
  ASSERT_EQ(hunks.size(), 1u);
  EXPECT_EQ(diff::formatHunkHeader(hunks[0]), "@@ -1,9 +1,9 @@");
}

TEST(DiffLibraryTest, ZeroContextUsesZeroLengthRanges) {
  diff::DiffOptions options;
  options.context = 0;
  EXPECT_EQ(diff::unifiedDiff("a\nb\nc\n", "a\nX\nb\nc\n", options), "@@ -1,0 +2 @@ a\n+X\n");
  EXPECT_EQ(diff::unifiedDiff("a\nb\nc\n", "a\nc\n", options), "@@ -2 +1,0 @@ a\n-b\n");

  std::string before = numberedLines(10);
  std::string after = replaceLine(replaceLine(before, 4, "x\n"), 6, "y\n");
  auto hunks = diff::buildHunks(diff::splitLines(before), diff::splitLines(after), options);
  ASSERT_EQ(hunks.size(), 2u);
  EXPECT_EQ(diff::formatHunkHeader(hunks[0]), "@@ -4 +4 @@");
  EXPECT_EQ(diff::formatHunkHeader(hunks[1]), "@@ -6 +6 @@");
}

TEST(DiffLibraryTest, LargeContextCoversWholeFile) {
  diff::DiffOptions options;
  options.context = 10;
  std::string before = numberedLines(40);
  std::string after = replaceLine(before, 20, "changed\n");
  auto hunks = diff::buildHunks(diff::splitLines(before), diff::splitLines(after), options);
  ASSERT_EQ(hunks.size(), 1u);
  EXPECT_EQ(diff::formatHunkHeader(hunks[0]), "@@ -10,21 +10,21 @@");

  std::string shortFile = numberedLines(5);
  auto shortHunks = diff::buildHunks(diff::splitLines(shortFile),
                                     diff::splitLines(replaceLine(shortFile, 3, "x\n")), options);
  ASSERT_EQ(shortHunks.size(), 1u);
  EXPECT_EQ(diff::formatHunkHeader(shortHunks[0]), "@@ -1,5 +1,5 @@");
}

TEST(DiffLibraryTest, MissingTrailingNewlineIsMarked) {
  EXPECT_EQ(diff::unifiedDiff("a\nb", "a\nb\n"),
            "@@ -1,2 +1,2 @@\n a\n-b\n\\ No newline at end of file\n+b\n");
  EXPECT_EQ(diff::unifiedDiff("a", "b"),
            "@@ -1 +1 @@\n-a\n\\ No newline at end of file\n+b\n\\ No newline at end of file\n");
}

TEST(DiffLibraryTest, CrlfLinesArePreservedAndCompared) {
  EXPECT_EQ(diff::unifiedDiff("a\r\nb\r\n", "a\r\nc\r\n"), "@@ -1,2 +1,2 @@\n a\r\n-b\r\n+c\r\n");
  EXPECT_EQ(diff::unifiedDiff("a\r\n", "a\n"), "@@ -1 +1 @@\n-a\r\n+a\n");
}

TEST(DiffLibraryTest, FunctionNameComesFromPrecedingOldLine) {
  std::string before = "int main()\n{\n  a;\n  b;\n  c;\n  d;\n}\n";
  std::string after = "int main()\n{\n  a;\n  b;\n  X;\n  d;\n}\n";
  EXPECT_EQ(diff::unifiedDiff(before, after), "@@ -2,6 +2,6 @@ int main()\n {\n   a;\n   b;\n-  c;\n+  X;\n   d;\n }\n");
}

TEST(DiffLibraryTest, IndentHeuristicPrefersBlockBoundaries) {
  std::string before = "f()\n{\n  a;\n}\n\ng()\n{\n  b;\n}\n";
  std::string after = "f()\n{\n  a;\n}\n\nh()\n{\n  c;\n}\n\ng()\n{\n  b;\n}\n";
  EXPECT_EQ(diff::unifiedDiff(before, after), "@@ -3,6 +3,11 @@ f()\n   a;\n }\n \n+h()\n+{\n+  c;\n+}\n+\n g()\n {\n   b;\n");
}

TEST(DiffLibraryTest, EditScriptCoversBothSequences) {
  auto oldLines = diff::splitLines("a\nb\nc\nd\n");
  auto newLines = diff::splitLines("a\nc\nd\ne\n");
  auto edits = diff::editScript(oldLines, newLines);
  std::string rebuilt;
  std::size_t oldConsumed = 0;
  for (const auto& edit : edits) {
    if (edit.type != diff::EditType::Delete) {
      rebuilt += newLines[edit.newIndex];
    }
    if (edit.type != diff::EditType::Insert) {
      oldConsumed++;
    }
  }
  EXPECT_EQ(rebuilt, "a\nc\nd\ne\n");
  EXPECT_EQ(oldConsumed, oldLines.size());

  auto changes = diff::diffLines(oldLines, newLines);
  ASSERT_EQ(changes.size(), 2u);
  EXPECT_EQ(changes[0].oldStart, 1u);
  EXPECT_EQ(changes[0].oldCount, 1u);
  EXPECT_EQ(changes[0].newCount, 0u);
  EXPECT_EQ(changes[1].oldStart, 4u);
  EXPECT_EQ(changes[1].newStart, 3u);
  EXPECT_EQ(changes[1].newCount, 1u);
}

TEST(DiffLibraryTest, BinaryDetectionLooksForNulInFirst8000Bytes) {
  EXPECT_FALSE(diff::isBinary("plain text\n"));
  EXPECT_TRUE(diff::isBinary(std::string("a\0b", 3)));
  std::string late(8000, 'a');
  late.push_back('\0');
  EXPECT_FALSE(diff::isBinary(late));
}

TEST(DiffLibraryTest, LargeRandomishInputsStayConsistent) {
  std::string before;
  std::string after;
  for (int i = 0; i < 3000; i++) {
    before += std::to_string(i % 97) + "\n";
    if (i % 13 != 0) {
      after += std::to_string((i * 7) % 89) + "\n";
    }
  }
  auto oldLines = diff::splitLines(before);
  auto newLines = diff::splitLines(after);
  auto edits = diff::editScript(oldLines, newLines);
  std::string rebuiltNew;
  std::string rebuiltOld;
  for (const auto& edit : edits) {
    if (edit.type != diff::EditType::Delete) {
      rebuiltNew += newLines[edit.newIndex];
    }
    if (edit.type != diff::EditType::Insert) {
      rebuiltOld += oldLines[edit.oldIndex];
    }
  }
  EXPECT_EQ(rebuiltNew, after);
  EXPECT_EQ(rebuiltOld, before);
}
