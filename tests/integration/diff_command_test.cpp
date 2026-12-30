#include <gtest/gtest.h>
#include "test_repo.h"
#include "commands/add_command.h"
#include "commands/commit_command.h"
#include "commands/diff_command.h"
#include "commands/init_command.h"
#include "core/config.h"
#include "core/object_util.h"
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

std::string numbered(int from, int to) {
  std::string text;
  for (int i = from; i <= to; i++) {
    text += std::to_string(i) + "\n";
  }
  return text;
}

std::string shortOid(const std::string& content) {
  return ObjectUtils::hashObject("blob", content).substr(0, 7);
}

}

class DiffCommandTest : public ::testing::Test {
  protected:
    TestRepo repo;
    fs::path root;
    std::unique_ptr<ScopedCwd> cwd;
    std::unique_ptr<ScopedEnv> home;
    std::unique_ptr<ScopedEnv> ceiling;
    std::unique_ptr<ScopedEnv> columns;

    void SetUp() override {
      root = repo.getPath();
      fs::create_directories(root / "home");
      home = std::make_unique<ScopedEnv>("HOME", (root / "home").string());
      ceiling = std::make_unique<ScopedEnv>("GIT_CEILING_DIRECTORIES", root.parent_path().string());
      columns = std::make_unique<ScopedEnv>("COLUMNS", std::nullopt);
      testing::internal::CaptureStdout();
      InitCommand(root.string()).execute();
      testing::internal::GetCapturedStdout();
      cwd = std::make_unique<ScopedCwd>(root);
    }

    void TearDown() override {
      cwd.reset();
    }

    static void add(std::vector<std::string> paths) {
      paths.insert(paths.begin(), "add");
      AddCommand command;
      ASSERT_EQ(runCommand(command, paths), 0);
    }

    static void commit(const std::string& message) {
      CommitCommand command;
      testing::internal::CaptureStdout();
      int result = runCommand(command, {"commit", "-m", message, "--author", "Test User <test@example.com>"});
      testing::internal::GetCapturedStdout();
      ASSERT_EQ(result, 0);
    }

    void commitFiles(const std::vector<std::pair<std::string, std::string>>& files, const std::string& message) {
      std::vector<std::string> paths;
      for (const auto& [path, content] : files) {
        repo.writeFile(path, content);
        paths.push_back(path);
      }
      add(paths);
      commit(message);
    }

    static std::string diff(std::vector<std::string> arguments, int* exitCode = nullptr) {
      arguments.insert(arguments.begin(), "diff");
      DiffCommand command;
      testing::internal::CaptureStdout();
      int result = runCommand(command, arguments);
      std::string output = testing::internal::GetCapturedStdout();
      if (exitCode) {
        *exitCode = result;
      }
      return output;
    }
};

TEST_F(DiffCommandTest, BareDiffShowsSingleChangeInLongFileAsOneHunk) {
  std::string before = numbered(1, 40);
  commitFiles({{"f", before}}, "initial");
  std::string after = numbered(1, 19) + "changed\n" + numbered(21, 40);
  repo.writeFile("f", after);

  std::string expected = "diff --git a/f b/f\n"
                         "index " + shortOid(before) + ".." + shortOid(after) + " 100644\n"
                         "--- a/f\n"
                         "+++ b/f\n"
                         "@@ -17,7 +17,7 @@\n"
                         " 17\n 18\n 19\n-20\n+changed\n 21\n 22\n 23\n";
  EXPECT_EQ(diff({}), expected);
  EXPECT_EQ(diff({"f"}), expected);
}

TEST_F(DiffCommandTest, BareDiffCoversAllTrackedFilesAndIgnoresUntracked) {
  commitFiles({{"a", "a\n"}, {"b", "b\n"}, {"c", "c\n"}}, "initial");
  repo.writeFile("a", "A\n");
  repo.writeFile("c", "C\n");
  repo.writeFile("untracked", "u\n");
  EXPECT_EQ(diff({"--name-only"}), "a\nc\n");
}

TEST_F(DiffCommandTest, NoChangesProducesNoOutput) {
  commitFiles({{"a", "a\n"}}, "initial");
  int exitCode = -1;
  EXPECT_EQ(diff({"--exit-code"}, &exitCode), "");
  EXPECT_EQ(exitCode, 0);
}

TEST_F(DiffCommandTest, CachedComparesHeadToIndex) {
  commitFiles({{"a", "one\n"}}, "initial");
  repo.writeFile("a", "two\n");
  EXPECT_EQ(diff({"--cached"}), "");
  add({"a"});
  std::string expected = "diff --git a/a b/a\n"
                         "index " + shortOid("one\n") + ".." + shortOid("two\n") + " 100644\n"
                         "--- a/a\n+++ b/a\n@@ -1 +1 @@\n-one\n+two\n";
  EXPECT_EQ(diff({"--cached"}), expected);
  EXPECT_EQ(diff({"--staged"}), expected);
  EXPECT_EQ(diff({}), "");
}

TEST_F(DiffCommandTest, CachedOnUnbornBranchShowsNewFiles) {
  repo.writeFile("a", "hello\n");
  add({"a"});
  EXPECT_EQ(diff({"--cached"}), "diff --git a/a b/a\n"
                                "new file mode 100644\n"
                                "index 0000000.." + shortOid("hello\n") + "\n"
                                "--- /dev/null\n+++ b/a\n@@ -0,0 +1 @@\n+hello\n");
}

TEST_F(DiffCommandTest, CachedAgainstRevision) {
  commitFiles({{"a", "1\n"}}, "first");
  commitFiles({{"a", "2\n"}}, "second");
  EXPECT_EQ(diff({"--cached", "HEAD~1", "--name-status"}), "M\ta\n");
  EXPECT_EQ(diff({"--cached", "HEAD", "--name-status"}), "");
}

TEST_F(DiffCommandTest, RevisionAgainstWorktree) {
  commitFiles({{"a", "1\n"}}, "first");
  commitFiles({{"a", "2\n"}, {"b", "b\n"}}, "second");
  repo.writeFile("a", "3\n");
  EXPECT_EQ(diff({"HEAD~1", "--name-status"}), "M\ta\nA\tb\n");
  EXPECT_EQ(diff({"HEAD~1", "--", "a"}), "diff --git a/a b/a\n"
                                         "index " + shortOid("1\n") + ".." + shortOid("3\n") + " 100644\n"
                                         "--- a/a\n+++ b/a\n@@ -1 +1 @@\n-1\n+3\n");
}

TEST_F(DiffCommandTest, TreeToTreeWithTwoRevisionsAndRange) {
  commitFiles({{"a", "1\n"}, {"gone", "x\n"}}, "first");
  fs::remove(root / "gone");
  add({"gone"});
  commitFiles({{"a", "2\n"}, {"new", "n\n"}}, "second");
  repo.writeFile("a", "worktree change\n");

  std::string twoRevisions = diff({"HEAD~1", "HEAD", "--name-status"});
  EXPECT_EQ(twoRevisions, "M\ta\nD\tgone\nA\tnew\n");
  EXPECT_EQ(diff({"HEAD~1..HEAD", "--name-status"}), twoRevisions);
  EXPECT_EQ(diff({"HEAD~1..", "--name-status"}), twoRevisions);
  EXPECT_EQ(diff({"HEAD~1", "HEAD", "--", "gone"}), "diff --git a/gone b/gone\n"
                                                    "deleted file mode 100644\n"
                                                    "index " + shortOid("x\n") + "..0000000\n"
                                                    "--- a/gone\n+++ /dev/null\n@@ -1 +0,0 @@\n-x\n");
}

TEST_F(DiffCommandTest, PathspecsAreRelativeToCwd) {
  commitFiles({{"src/lib/a.c", "a\n"}, {"src/b.c", "b\n"}, {"top", "t\n"}}, "initial");
  repo.writeFile("src/lib/a.c", "A\n");
  repo.writeFile("src/b.c", "B\n");
  repo.writeFile("top", "T\n");

  ScopedCwd inSource(root / "src");
  EXPECT_EQ(diff({"--name-only", "--", "lib"}), "src/lib/a.c\n");
  EXPECT_EQ(diff({"--name-only", "."}), "src/b.c\nsrc/lib/a.c\n");
  EXPECT_EQ(diff({"--name-only", "../top"}), "top\n");
  EXPECT_EQ(diff({"--name-only"}), "src/b.c\nsrc/lib/a.c\ntop\n");
}

TEST_F(DiffCommandTest, DeletedWorktreeFileShowsDeletion) {
  commitFiles({{"a", "line\n"}}, "initial");
  fs::remove(root / "a");
  EXPECT_EQ(diff({}), "diff --git a/a b/a\n"
                      "deleted file mode 100644\n"
                      "index " + shortOid("line\n") + "..0000000\n"
                      "--- a/a\n+++ /dev/null\n@@ -1 +0,0 @@\n-line\n");
}

TEST_F(DiffCommandTest, ModeChangeOnlyShowsModeHeaders) {
  commitFiles({{"run.sh", "echo\n"}}, "initial");
  fs::permissions(root / "run.sh", fs::perms::owner_exec, fs::perm_options::add);
  EXPECT_EQ(diff({}), "diff --git a/run.sh b/run.sh\nold mode 100644\nnew mode 100755\n");
  EXPECT_EQ(diff({"--name-status"}), "M\trun.sh\n");
}

TEST_F(DiffCommandTest, BinaryFilesAreSummarised) {
  commitFiles({{"bin", std::string("a\0b", 3)}}, "initial");
  repo.writeFile("bin", std::string("a\0c", 3));
  EXPECT_EQ(diff({}), "diff --git a/bin b/bin\n"
                      "index " + shortOid(std::string("a\0b", 3)) + ".." + shortOid(std::string("a\0c", 3)) +
                      " 100644\nBinary files a/bin and b/bin differ\n");
  EXPECT_EQ(diff({"--stat"}), " bin | Bin 3 -> 3 bytes\n 1 file changed, 0 insertions(+), 0 deletions(-)\n");
  EXPECT_EQ(diff({"--numstat"}), "-\t-\tbin\n");
}

TEST_F(DiffCommandTest, MissingNewlineAndCrlfArePreserved) {
  commitFiles({{"a", "x\r\ny\r\n"}, {"b", "end"}}, "initial");
  repo.writeFile("a", "x\r\nz\r\n");
  repo.writeFile("b", "end\n");
  std::string output = diff({});
  EXPECT_NE(output.find("@@ -1,2 +1,2 @@\n x\r\n-y\r\n+z\r\n"), std::string::npos);
  EXPECT_NE(output.find("@@ -1 +1 @@\n-end\n\\ No newline at end of file\n+end\n"), std::string::npos);
}

TEST_F(DiffCommandTest, UnifiedContextOptions) {
  commitFiles({{"f", numbered(1, 30)}}, "initial");
  repo.writeFile("f", numbered(1, 14) + "x\n" + numbered(16, 30));
  EXPECT_NE(diff({"-U0"}).find("@@ -15 +15 @@\n-15\n+x\n"), std::string::npos);
  EXPECT_NE(diff({"--unified=1"}).find("@@ -14,3 +14,3 @@\n 14\n-15\n+x\n 16\n"), std::string::npos);
  EXPECT_NE(diff({"-U10"}).find("@@ -5,21 +5,21 @@\n"), std::string::npos);
}

TEST_F(DiffCommandTest, StatOutput) {
  commitFiles({{"a", numbered(1, 10)}, {"longer/name.txt", "x\n"}}, "initial");
  repo.writeFile("a", numbered(1, 8) + "changed\n");
  repo.writeFile("longer/name.txt", "x\ny\n");
  EXPECT_EQ(diff({"--stat"}), " a               | 3 +--\n"
                              " longer/name.txt | 1 +\n"
                              " 2 files changed, 2 insertions(+), 2 deletions(-)\n");
  EXPECT_EQ(diff({"--shortstat"}), " 2 files changed, 2 insertions(+), 2 deletions(-)\n");
  EXPECT_EQ(diff({"--numstat"}), "1\t2\ta\n1\t0\tlonger/name.txt\n");
}

TEST_F(DiffCommandTest, QuietAndExitCode) {
  commitFiles({{"a", "a\n"}}, "initial");
  repo.writeFile("a", "b\n");
  int exitCode = -1;
  EXPECT_EQ(diff({"--quiet"}, &exitCode), "");
  EXPECT_EQ(exitCode, 1);
  EXPECT_NE(diff({"--exit-code"}, &exitCode), "");
  EXPECT_EQ(exitCode, 1);
  diff({}, &exitCode);
  EXPECT_EQ(exitCode, 0);
  repo.writeFile("a", "a\n");
  diff({"--quiet"}, &exitCode);
  EXPECT_EQ(exitCode, 0);
}

TEST_F(DiffCommandTest, ColorOptionsAndConfig) {
  commitFiles({{"a", "a\n"}}, "initial");
  repo.writeFile("a", "b\n");
  std::string colored = diff({"--color"});
  EXPECT_NE(colored.find("\033[1mdiff --git a/a b/a\033[m\n"), std::string::npos);
  EXPECT_NE(colored.find("\033[36m@@ -1 +1 @@\033[m\n\033[31m-a\033[m\n\033[32m+\033[m\033[32mb\033[m\n"),
            std::string::npos);
  EXPECT_EQ(diff({"--color", "--no-color"}).find('\033'), std::string::npos);
  EXPECT_EQ(diff({}).find('\033'), std::string::npos);

  Config(root / ".git" / "config").set("color.ui", "always");
  EXPECT_NE(diff({}).find('\033'), std::string::npos);
  EXPECT_EQ(diff({"--no-color"}).find('\033'), std::string::npos);
  Config(root / ".git" / "config").set("color.diff", "never");
  EXPECT_EQ(diff({}).find('\033'), std::string::npos);
}

TEST_F(DiffCommandTest, ColorHighlightsTrailingWhitespaceOnAddedLines) {
  commitFiles({{"a", "a\n"}}, "initial");
  repo.writeFile("a", "a  \n");
  EXPECT_NE(diff({"--color"}).find("\033[32m+\033[m\033[32ma\033[m\033[41m  \033[m\n"), std::string::npos);
}

TEST_F(DiffCommandTest, AmbiguousAndUnknownArgumentsFail) {
  commitFiles({{"a", "a\n"}}, "initial");
  int exitCode = 0;
  testing::internal::CaptureStderr();
  diff({"no-such-thing"}, &exitCode);
  std::string error = testing::internal::GetCapturedStderr();
  EXPECT_EQ(exitCode, 128);
  EXPECT_NE(error.find("ambiguous argument 'no-such-thing'"), std::string::npos);

  testing::internal::CaptureStderr();
  diff({"--bogus"}, &exitCode);
  error = testing::internal::GetCapturedStderr();
  EXPECT_EQ(exitCode, 129);
  EXPECT_NE(error.find("unknown option"), std::string::npos);
}

TEST_F(DiffCommandTest, ExactRenamesInCachedDiff) {
  commitFiles({{"old.txt", "content\n"}}, "initial");
  fs::rename(root / "old.txt", root / "new.txt");
  add({"old.txt", "new.txt"});
  EXPECT_EQ(diff({"--cached"}), "diff --git a/old.txt b/new.txt\n"
                                "similarity index 100%\n"
                                "rename from old.txt\n"
                                "rename to new.txt\n");
  EXPECT_EQ(diff({"--cached", "--name-status"}), "R100\told.txt\tnew.txt\n");
  EXPECT_EQ(diff({"--cached", "--no-renames", "--name-status"}), "A\tnew.txt\nD\told.txt\n");
}

TEST(DiffCommandNamesTest, RenameDisplayNameCompressesCommonParts) {
  EXPECT_EQ(DiffCommand::renameDisplayName("a", "z"), "a => z");
  EXPECT_EQ(DiffCommand::renameDisplayName("q", "dir/q"), "q => dir/q");
  EXPECT_EQ(DiffCommand::renameDisplayName("src/a/file.c", "src/b/file.c"), "src/{a => b}/file.c");
  EXPECT_EQ(DiffCommand::renameDisplayName("src/x.c", "src/y.c"), "src/{x.c => y.c}");
}

TEST(DiffCommandNamesTest, QuotePathEscapesLikeGit) {
  EXPECT_EQ(DiffCommand::quotePath("plain/name"), "plain/name");
  EXPECT_EQ(DiffCommand::quotePath("tab\there"), "\"tab\\there\"");
  EXPECT_EQ(DiffCommand::quotePath("caf\xc3\xa9"), "\"caf\\303\\251\"");
}

class DiffGoldenTest : public ::testing::Test {
  protected:
    TestRepo repo;
    fs::path root;
    std::unique_ptr<ScopedCwd> cwd;
    std::unique_ptr<ScopedEnv> home;
    std::unique_ptr<ScopedEnv> noSystem;
    std::unique_ptr<ScopedEnv> ceiling;
    std::unique_ptr<ScopedEnv> columns;

    void SetUp() override {
      if (!TestRepo::gitAvailable()) {
        GTEST_SKIP() << "git is not installed";
      }
      root = repo.getPath();
      fs::create_directories(root / "home");
      home = std::make_unique<ScopedEnv>("HOME", (root / "home").string());
      noSystem = std::make_unique<ScopedEnv>("GIT_CONFIG_NOSYSTEM", "1");
      ceiling = std::make_unique<ScopedEnv>("GIT_CEILING_DIRECTORIES", root.parent_path().string());
      columns = std::make_unique<ScopedEnv>("COLUMNS", std::nullopt);
      fs::create_directories(root / "work");
      root = root / "work";
      git("init -q");
      git("config user.name Test");
      git("config user.email test@example.com");
      cwd = std::make_unique<ScopedCwd>(root);
    }

    void TearDown() override {
      cwd.reset();
    }

    std::string git(const std::string& arguments) {
      int exitCode = 0;
      std::string output = repo.runGit("-C work " + arguments, &exitCode);
      EXPECT_TRUE(exitCode == 0 || exitCode == 1) << arguments << ": " << output;
      return output;
    }

    void write(const std::string& path, const std::string& content) {
      repo.writeFile("work/" + path, content);
    }

    void commitAll(const std::string& message) {
      git("add -A");
      git("commit -q -m '" + message + "'");
    }

    void expectMatchesGit(const std::vector<std::string>& arguments) {
      std::string joined;
      for (const auto& argument : arguments) {
        joined += " '" + argument + "'";
      }
      std::string expected = git("diff --no-color" + joined);
      EXPECT_FALSE(expected.empty()) << "git diff" << joined;

      std::vector<std::string> command = {"diff", "--no-color"};
      command.insert(command.end(), arguments.begin(), arguments.end());
      DiffCommand diffCommand;
      testing::internal::CaptureStdout();
      runCommand(diffCommand, command);
      std::string actual = testing::internal::GetCapturedStdout();
      EXPECT_EQ(actual, expected) << "git diff" << joined;
    }
};

TEST_F(DiffGoldenTest, SourceCodeEditsMatchGit) {
  write("main.c",
        "#include <stdio.h>\n\nint add(int a, int b)\n{\n\treturn a + b;\n}\n\n"
        "int main(void)\n{\n\tint x = add(1, 2);\n\tprintf(\"%d\\n\", x);\n\treturn 0;\n}\n");
  commitAll("initial");
  write("main.c",
        "#include <stdio.h>\n#include <stdlib.h>\n\nint add(int a, int b)\n{\n\treturn a + b;\n}\n\n"
        "int sub(int a, int b)\n{\n\treturn a - b;\n}\n\n"
        "int main(void)\n{\n\tint x = sub(add(1, 2), 1);\n\tprintf(\"%d\\n\", x);\n\treturn EXIT_SUCCESS;\n}\n");
  expectMatchesGit({});
  expectMatchesGit({"-U0"});
  expectMatchesGit({"-U1"});
  expectMatchesGit({"--unified=10"});
  expectMatchesGit({"--stat"});
  expectMatchesGit({"--numstat"});
}

TEST_F(DiffGoldenTest, ManyScatteredChangesMatchGit) {
  std::string before;
  std::string after;
  for (int i = 0; i < 400; i++) {
    std::string line = "value " + std::to_string(i % 37) + "\n";
    before += line;
    if (i % 23 == 5) {
      continue;
    }
    if (i % 31 == 7) {
      after += "inserted " + std::to_string(i) + "\n";
    }
    after += (i % 17 == 3) ? "edited " + std::to_string(i) + "\n" : line;
  }
  write("data.txt", before);
  commitAll("initial");
  write("data.txt", after);
  expectMatchesGit({});
  expectMatchesGit({"-U0"});
  expectMatchesGit({"-U5"});
  expectMatchesGit({"--stat"});
}

TEST_F(DiffGoldenTest, RepositoryWideChangesMatchGit) {
  write("keep.txt", "keep\n");
  write("gone.txt", "gone\n");
  write("dir/nested.txt", "one\ntwo\nthree\n");
  write("crlf.txt", "a\r\nb\r\n");
  write("noeol.txt", "no newline");
  write("tool.sh", "echo hi\n");
  write("image.bin", std::string("PNG\0\1\2", 6));
  write("old name.txt", "renamed content\n");
  commitAll("initial");

  fs::remove(root / "gone.txt");
  write("dir/nested.txt", "one\n2\nthree\nfour\n");
  write("crlf.txt", "a\r\nc\r\n");
  write("noeol.txt", "no newline\n");
  fs::permissions(root / "tool.sh", fs::perms::owner_exec, fs::perm_options::add);
  write("image.bin", std::string("PNG\0\1\3", 6));
  write("added.txt", "fresh\n");
  write("empty.txt", "");
  fs::rename(root / "old name.txt", root / "new name.txt");
  git("add -A");

  expectMatchesGit({"--cached"});
  expectMatchesGit({"--cached", "--stat"});
  expectMatchesGit({"--cached", "--name-status"});
  expectMatchesGit({"--cached", "--name-only"});
  expectMatchesGit({"--cached", "--no-renames"});
  expectMatchesGit({"--cached", "--", "dir"});

  commitAll("second");
  write("keep.txt", "keep\nmore\n");
  fs::remove(root / "crlf.txt");
  expectMatchesGit({});
  expectMatchesGit({"--stat"});
  expectMatchesGit({"HEAD~1"});
  expectMatchesGit({"HEAD~1", "HEAD"});
  expectMatchesGit({"HEAD~1..HEAD"});
  expectMatchesGit({"HEAD~1..HEAD", "--stat"});
  expectMatchesGit({"HEAD~1", "--", "dir", "keep.txt"});
}

TEST_F(DiffGoldenTest, LongPathsInStatMatchGit) {
  std::string longPath = "a/very/long/directory/hierarchy/that/keeps/going/and/going/file_with_a_long_name.txt";
  write(longPath, "x\n");
  write("short", "s\n");
  commitAll("initial");
  std::string many;
  for (int i = 0; i < 200; i++) {
    many += std::to_string(i) + "\n";
  }
  write(longPath, many);
  write("short", "t\n");
  expectMatchesGit({"--stat"});
}
