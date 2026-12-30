#include "commands/remote_command.h"
#include "commands/command_option.h"
#include "core/remote.h"
#include <functional>
#include <iostream>
#include <map>

RemoteCommand::RemoteCommand() {}

void RemoteCommand::listRemotes() {
  for (const auto& name : config->subsections("remote")) {
    std::cout << name << std::endl;
  }
}

void RemoteCommand::addRemote(const std::string& name, const std::string& url) {
  if (config->get("remote." + name + ".url")) {
    std::cerr << "error: remote " << name << " already exists." << std::endl;
    return;
  }

  config->set("remote." + name + ".url", url);
  config->set("remote." + name + ".fetch", "+refs/heads/*:refs/remotes/" + name + "/*");
}

void RemoteCommand::removeRemote(const std::string& name) {
  if (!config->removeSection("remote." + name)) {
    std::cerr << "error: No such remote: '" << name << "'" << std::endl;
  }
}

void RemoteCommand::renameRemote(const std::string& oldName, const std::string& newName) {
  if (!config->get("remote." + oldName + ".url")) {
    std::cerr << "error: No such remote: '" << oldName << "'" << std::endl;
    return;
  }
  if (config->get("remote." + newName + ".url")) {
    std::cerr << "error: remote " << newName << " already exists." << std::endl;
    return;
  }

  bool hadFetch = config->get("remote." + oldName + ".fetch").has_value();
  config->renameSection("remote." + oldName, "remote." + newName);
  if (hadFetch) {
    config->unsetAll("remote." + newName + ".fetch");
    config->set("remote." + newName + ".fetch", "+refs/heads/*:refs/remotes/" + newName + "/*");
  }
}

void RemoteCommand::showRemote(const std::string& name) {
  try {
    Remote remote = Remote::fromConfig(*config, name); 

    std::cout << "* remote " << name << std::endl; 
    std::cout << "  Fetch URL:" << remote.getUrl() << std::endl;
    std::cout << "  Push  URL:" << remote.getUrl() << std::endl;

    if (!remote.getFetch().empty()) {
      std::cout << "  Remote branch: " << std::endl; 
      std::cout << "    " << remote.getFetch() << std::endl;
    }
  } catch (const std::exception& e) {
    std::cerr << "error: no such remote: " << name << std::endl;
  }
}


namespace {
  bool requireArgs(auto positionalArgs, size_t count, const std::string& usage) {
    if (positionalArgs.size() < count) {
      std::cerr << "usage: " << usage << std::endl; 
      return false;
    }
    return true;
  }
}



int RemoteCommand::execute() {
  std::map<std::string, std::function<int()>> subcommands = {
    {"add", [this]() 
      {
        if (!requireArgs(positionalArgs, 3, "remote add <name> <url>")) return 1; 
        addRemote(positionalArgs[1], positionalArgs[2]);
        return 0;
      }
    },
    {"remove", [this]() 
      {
        if (!requireArgs(positionalArgs, 2, "remote remove <name>")) return 1; 
        removeRemote(positionalArgs[1]);
        return 0; 
      }
    },
    {"rm", [this]() 
      {
        if (!requireArgs(positionalArgs, 2, "remote remove <name>")) return 1;
        removeRemote(positionalArgs[1]); 
        return 0; 
      }
    },
    {"rename", [this]() 
      {
        if (!requireArgs(positionalArgs, 3, "remote rename <old> <new>")) return 1; 
        renameRemote(positionalArgs[1], positionalArgs[2]); 
        return 0; 
      } 
    },
    {"show", [this]() 
      {
        if (!requireArgs(positionalArgs, 2, "remote show <name>")) return 1; 
        showRemote(positionalArgs[1]);
        return 0; 
      }
    }
  }; 

  if (positionalArgs.empty()) {
    listRemotes(); 
    return 0; 
  }
  
  std::string subcommand = positionalArgs[0]; 
  auto it = subcommands.find(subcommand); 

  if (it != subcommands.end()) {
      return it->second(); 
  };

  std::cerr << "error: Unknown subcommand: " << subcommand << std::endl;
  std::cerr << "usage: remote" << std::endl;
  std::cerr << "   or: remote add <name> <url>" << std::endl; 
  std::cerr << "   or: remote remove <name>" << std::endl; 
  std::cerr << "   or: remote rename <old> <new>" << std::endl; 
  std::cerr << "   or: remote show <name>" << std::endl; 
  return 1; 
}
