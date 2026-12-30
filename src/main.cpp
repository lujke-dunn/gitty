#include "commands/cli.h"
#include <string>
#include <vector>

int main(int argc, char* argv[]) {
  return runCli(std::vector<std::string>(argv, argv + argc));
}
