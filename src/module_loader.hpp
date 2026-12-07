#pragma once

#include "ast.hpp"
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace newpy {

struct LoadedModule {
    int id = 0;
    std::string name;
    std::string filepath;
    bool is_stdlib = false;
    Program ast;
};

struct ModuleGraph {
    // Topological order: imported dependencies first, entry module last
    std::vector<LoadedModule> modules;
    // Filepath -> source text (for Rust-style multi-file diagnostics)
    std::unordered_map<std::string, std::string> sources;

    int entry_module_id() const {
        return static_cast<int>(modules.size()) - 1;
    }
};

ModuleGraph load_module_graph(
    const std::filesystem::path& entry_path,
    const std::vector<std::filesystem::path>& extra_search_dirs = {}
);

} // namespace newpy
