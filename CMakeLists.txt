cmake_minimum_required(VERSION 3.14)
project(a_git_clone VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 20)

find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)
find_package(CURL REQUIRED)

add_library(gitty_core STATIC
        src/commands/command_factory.cpp
        src/commands/init_command.cpp
        src/commands/commit_command.cpp
        src/commands/add_command.cpp
        src/commands/remote_command.cpp
        src/commands/push_command.cpp
        src/commands/branch_command.cpp
        src/commands/command_option.cpp
        src/commands/cli.cpp
        src/commands/config_command.cpp
        src/core/command.cpp
        src/core/workspace.cpp
        src/core/blob.cpp
        src/core/database.cpp
        src/core/config.cpp
        src/core/entry.cpp
        src/core/tree.cpp
        src/core/tree_builder.cpp
        src/core/remote.cpp
        src/core/author.cpp
        src/core/commit.cpp
        src/core/index.cpp
        src/core/ignore.cpp
        src/core/pathspec.cpp
        src/core/object_util.cpp
        src/core/object_walker.cpp
        src/core/pack_file.cpp
        src/core/pack_format.cpp
        src/core/mapped_file.cpp
        src/core/pack_index.cpp
        src/core/pack_reader.cpp
        src/core/index_pack.cpp
        src/core/git_protocol.cpp
        src/core/pkt_line.cpp
        src/core/subprocess.cpp
        src/core/credential.cpp
        src/core/transport.cpp
        src/core/http_transport.cpp
        src/core/local_transport.cpp
        src/core/refspec.cpp
        src/core/diff_output.cpp
        src/core/refs.cpp
        src/core/lock_file.cpp
        src/core/loose_object_store.cpp
        src/core/object_parser.cpp
        src/core/repository.cpp
        src/core/revision.cpp
        src/core/tree_reader.cpp
        src/core/reflog.cpp
        src/core/worktree_update.cpp
        src/core/date.cpp
        src/core/output.cpp
        src/core/rev_walk.cpp
        src/core/graph.cpp
        src/core/pretty.cpp
        src/commands/checkout_command.cpp
        src/commands/log_command.cpp
        src/commands/status_command.cpp
        src/commands/diff_command.cpp
        src/core/diff.cpp
)
target_include_directories(gitty_core PUBLIC include)
target_compile_definitions(gitty_core PRIVATE GITTY_VERSION="${PROJECT_VERSION}")
target_link_libraries(gitty_core
        OpenSSL::SSL
        OpenSSL::Crypto
        ZLIB::ZLIB
        CURL::libcurl
)

add_executable(gitty src/main.cpp)
target_link_libraries(gitty gitty_core)

enable_testing()

include(FetchContent)
FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.14.0
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(gitty_tests
        tests/helpers/test_repo.cpp
        tests/integration/init_test.cpp
        tests/integration/add_test.cpp
        tests/unit/index_test.cpp
        tests/unit/commit_test.cpp
        tests/integration/commit_command_test.cpp
        tests/integration/log_test.cpp
        tests/integration/log_compat_test.cpp
        tests/integration/foundation_test.cpp
        tests/unit/object_layer_test.cpp
        tests/unit/object_parser_test.cpp
        tests/unit/lock_file_test.cpp
        tests/unit/repository_test.cpp
        tests/unit/config_test.cpp
        tests/unit/refs_test.cpp
        tests/unit/revision_test.cpp
        tests/unit/remote_test.cpp
        tests/helpers/cli_helper.cpp
        tests/integration/cli_test.cpp
        tests/integration/option_forms_test.cpp
        tests/integration/config_command_test.cpp
        tests/integration/init_cli_test.cpp
        tests/integration/remote_command_test.cpp
        tests/unit/pack_format_test.cpp
        tests/integration/pack_git_test.cpp
        tests/unit/ignore_test.cpp
        tests/integration/status_test.cpp
        tests/unit/author_test.cpp
        tests/integration/commit_workflow_test.cpp
        tests/integration/branch_command_test.cpp
        tests/integration/checkout_test.cpp
        tests/unit/diff_test.cpp
        tests/integration/diff_command_test.cpp
        tests/unit/rev_walk_test.cpp
        tests/unit/log_support_test.cpp
        tests/unit/protocol_test.cpp
        tests/integration/push_test.cpp
)
target_link_libraries(gitty_tests
        gitty_core
        GTest::gtest_main
        OpenSSL::Crypto
)
target_include_directories(gitty_tests PRIVATE include tests/helpers)
target_compile_definitions(gitty_tests PRIVATE GITTY_TEST_SUPPORT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/support")

include(GoogleTest)
gtest_discover_tests(gitty_tests)