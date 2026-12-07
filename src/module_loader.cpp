#include "module_loader.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "toolchain.hpp"
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace newpy {

namespace fs = std::filesystem;

static std::string read_file_text(const fs::path& p, const SourceLoc& loc) {
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        throw CompileError(loc, "cannot open module file '" + p.string() + "'");
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static std::vector<fs::path> get_env_search_dirs() {
    std::vector<fs::path> out;
    const char* raw = std::getenv("NEWPY_PATH");
    if (!raw || !raw[0]) return out;
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    std::string s(raw);
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find(sep, start);
        std::string item = (pos == std::string::npos) ? s.substr(start) : s.substr(start, pos - start);
        if (!item.empty()) {
            out.emplace_back(item);
        }
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    return out;
}

static fs::path try_resolve_in_dir(const fs::path& base_dir, const std::vector<std::string>& mod_path) {
    if (base_dir.empty() || !fs::exists(base_dir)) return {};
    fs::path rel;
    for (const auto& seg : mod_path) {
        rel /= seg;
    }
    fs::path cand_file = base_dir / rel;
    cand_file += ".np";
    if (fs::exists(cand_file) && fs::is_regular_file(cand_file)) {
        return fs::weakly_canonical(cand_file);
    }
    fs::path cand_init = base_dir / rel / "init.np";
    if (fs::exists(cand_init) && fs::is_regular_file(cand_init)) {
        return fs::weakly_canonical(cand_init);
    }
    fs::path cand_dunder = base_dir / rel / "__init__.np";
    if (fs::exists(cand_dunder) && fs::is_regular_file(cand_dunder)) {
        return fs::weakly_canonical(cand_dunder);
    }
    return {};
}

static fs::path resolve_module_path(
    const std::vector<std::string>& mod_path,
    const std::vector<fs::path>& search_dirs,
    const SourceLoc& loc
) {
    for (const auto& dir : search_dirs) {
        fs::path hit = try_resolve_in_dir(dir, mod_path);
        if (!hit.empty()) return hit;
    }

    std::string dotted;
    fs::path rel;
    for (size_t i = 0; i < mod_path.size(); ++i) {
        if (i > 0) dotted += ".";
        dotted += mod_path[i];
        rel /= mod_path[i];
    }
    throw CompileError(loc, "cannot find module '" + dotted + "' (looked for '" + rel.string() + ".np' or '" + (rel / "init.np").string() + "')");
}

static std::string join_mod_name(const std::vector<std::string>& path) {
    std::string out;
    for (size_t i = 0; i < path.size(); ++i) {
        if (i > 0) out += ".";
        out += path[i];
    }
    return out;
}

ModuleGraph load_module_graph(
    const fs::path& entry_path,
    const std::vector<fs::path>& extra_search_dirs
) {
    ModuleGraph graph;
    fs::path entry_canon = fs::weakly_canonical(entry_path);
    fs::path entry_dir = entry_canon.parent_path();
    std::vector<fs::path> env_dirs = get_env_search_dirs();
    fs::path exe_dir = get_executable_dir();
    fs::path std_dir_1 = fs::weakly_canonical(exe_dir / "std");
    fs::path std_dir_2 = exe_dir.has_parent_path() ? fs::weakly_canonical(exe_dir.parent_path() / "std") : fs::path{};

    std::unordered_map<std::string, int> loaded_ids;
    std::unordered_set<std::string> visiting;

    auto visit = [&](auto& self, const fs::path& file_canon, const std::string& mod_name, const SourceLoc& import_loc) -> int {
        std::string key = file_canon.string();
        auto lit = loaded_ids.find(key);
        if (lit != loaded_ids.end()) {
            return lit->second;
        }
        if (visiting.count(key)) {
            throw CompileError(import_loc, "circular import detected involving '" + file_canon.string() + "'");
        }

        visiting.insert(key);
        std::string src = read_file_text(file_canon, import_loc);
        graph.sources[key] = src;

        Lexer lexer(src, key);
        auto tokens = lexer.tokenize();
        Parser parser(std::move(tokens));
        Program prog = parser.parse_program();

        fs::path mod_dir = file_canon.parent_path();
        std::vector<fs::path> search_dirs;
        search_dirs.push_back(mod_dir);
        search_dirs.push_back(entry_dir);
        for (const auto& d : extra_search_dirs) search_dirs.push_back(d);
        for (const auto& d : env_dirs) search_dirs.push_back(d);
        search_dirs.push_back(exe_dir / "std");
        if (exe_dir.has_parent_path()) {
            search_dirs.push_back(exe_dir.parent_path() / "std");
        }

        for (auto& s : prog.statements) {
            if (auto* imp = std::get_if<ImportStmt>(&s->node)) {
                fs::path target = resolve_module_path(imp->module_path, search_dirs, s->loc);
                imp->resolved_module_id = self(self, target, join_mod_name(imp->module_path), s->loc);
            } else if (auto* fimp = std::get_if<FromImportStmt>(&s->node)) {
                fs::path target = resolve_module_path(fimp->module_path, search_dirs, s->loc);
                fimp->resolved_module_id = self(self, target, join_mod_name(fimp->module_path), s->loc);
            }
        }

        visiting.erase(key);
        int id = static_cast<int>(graph.modules.size());
        loaded_ids[key] = id;

        LoadedModule lm;
        lm.id = id;
        lm.name = mod_name;
        lm.filepath = key;
        lm.is_stdlib = (mod_dir == std_dir_1) || (!std_dir_2.empty() && mod_dir == std_dir_2);
        lm.ast = std::move(prog);
        graph.modules.push_back(std::move(lm));
        return id;
    };

    visit(visit, entry_canon, entry_canon.stem().string(), SourceLoc{entry_canon.string(), 1, 1});
    return graph;
}

} // namespace newpy
