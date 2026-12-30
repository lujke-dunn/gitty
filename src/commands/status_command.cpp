#include "commands/status_command.h"
#include "core/database.h"
#include "core/index.h"
#include "core/refs.h"
#include "core/tree_reader.h"
#include "core/workspace.h"
#include <iostream>
#include <sys/stat.h>

StatusCommand::StatusCommand() {}

std::map<std::string, std::string> StatusCommand::getHeadTree() {
    std::map<std::string, std::string> headFiles;
    std::string headCommit = Refs(gitPath).getHeadCommit();
    if (headCommit.empty()) {
        return headFiles;
    }
    for (const auto& [path, entry] : flattenCommitTree(Database(dbPath), headCommit)) {
        headFiles[path] = entry.oid;
    }
    return headFiles;
}

std::set<std::string> StatusCommand::getWorkspaceFiles() {
    Workspace workspace(rootPath);
    auto files = workspace.listFiles();
    return std::set<std::string>(files.begin(), files.end());
}

bool StatusCommand::fileChanged(const IndexEntry &entry) {
    fs::path filePath = rootPath / entry.path;

    struct stat st;
    if (stat(filePath.c_str(), &st) != 0) {
        return true;
    }
    return st.st_size != entry.size || st.st_mtime != entry.mtime_sec;
}

int StatusCommand::execute() {
    try {
        Refs refs(gitPath);
        std::string currentBranch = refs.getCurrentBranch();

        if (currentBranch.empty()) {
            std::cout << "HEAD detached at " << refs.getHeadCommit().substr(0, 7) << std::endl;
        } else {
            std::cout << "On branch " << currentBranch << std::endl;
        }

        Index index(gitPath);
        auto indexEntries = index.getEntries();
        auto headFiles = getHeadTree();
        auto workspaceFiles = getWorkspaceFiles();

        std::vector<std::string> staged;
        for (const auto& [path, entry] : indexEntries) {
            auto it = headFiles.find(path);
            if (it == headFiles.end() || it->second != entry.oid) {
                staged.push_back(path);
            }
        }

        std::vector<std::string> modified;
        for (const auto& [path, entry] : indexEntries) {
            if (workspaceFiles.count(path) && fileChanged(entry)) {
                modified.push_back(path);
            }
        }

        std::vector<std::string> deleted;
        for (const auto& [path, entry] : indexEntries) {
            if (!workspaceFiles.count(path)) {
                deleted.push_back(path);
            }
        }

        std::vector<std::string> untracked;
        for (const auto& path : workspaceFiles) {
            if (indexEntries.find(path) == indexEntries.end()) {
                untracked.push_back(path);
            }
        }

        if (staged.empty() && modified.empty() && deleted.empty() && untracked.empty()) {
            std::cout << "nothing to commit, working tree clean" << std::endl;
            return 0;
        }

        if (!staged.empty()) {
            std::cout << "\nChanges to be committed:" << std::endl;
            for (const auto& path : staged) {
                if (headFiles.find(path) == headFiles.end()) {
                    std::cout << "\tnew file:  " << path << std::endl;
                } else {
                    std::cout << "\tmodified:  " << path << std::endl;
                }
            }
        }

        if (!modified.empty() || !deleted.empty()) {
            std::cout << "\nChanges not staged for commit:" << std::endl;
            for (const auto& path : modified) {
                std::cout << "\tmodified:   " << path << std::endl;
            }
            for (const auto& path : deleted) {
                std::cout << "\tdeleted:    " << path << std::endl;
            }
        }

        if (!untracked.empty()) {
            std::cout << "\nUntracked files:" << std::endl;
            for (const auto& path : untracked) {
                std::cout << "\t" << path << std::endl;
            }
        }

        std::cout << std::endl;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << std::endl;
        return 1;
    }
}
