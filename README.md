# gitty

A git clone written in C++20.

## Dependencies

- CMake 3.14+
- OpenSSL, zlib, libcurl (on macOS: `brew install cmake openssl`; zlib and curl ship with the system)

GoogleTest is downloaded automatically the first time you configure.

## Build

```bash
cmake -S . -B build
cmake --build build -j
```

This produces two binaries in `build/`:

- `gitty` – the CLI (`./build/gitty init`, `./build/gitty add <file>`, ...)
- `gitty_tests` – the test suite

If the build ever gets into a weird state, `rm -rf build` and run the two commands again.

## Test

```bash
ctest --test-dir build --output-on-failure
```

Run a subset of tests directly with a gtest filter:

```bash
./build/gitty_tests --gtest_filter='LogCommandTest.*'
```

New test files need to be added to the `gitty_tests` target in `CMakeLists.txt`.
