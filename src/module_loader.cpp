#include "module_loader.hpp"
#include "lexer.hpp"
#include "parser.hpp"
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

static fs::path resolve_module_path(
    const std::vector<std::string>& mod_path,
    const fs::path& importer_dir,
    const fs::path& entry_dir,
    const SourceLoc& loc
) {
    fs::path rel;
    for (size_t i = 0; i < mod_path.size(); ++i) {
        if (i + 1 < mod_path.size()) {
            rel /= mod_path[i];
        } else {
            rel /= (mod_path[i] + ".np");
        }
    }

    fs::path cand1 = importer_dir / rel;
    if (fs::exists(cand1) && fs::is_regular_file(cand1)) {
        return fs::weakly_canonical(cand1);
    }
    fs::path cand2 = entry_dir / rel;
    if (fs::exists(cand2) && fs::is_regular_file(cand2)) {
        return fs::weakly_canonical(cand2);
    }

    std::string dotted;
    for (size_t i = 0; i < mod_path.size(); ++i) {
        if (i > 0) dotted += ".";
        dotted += mod_path[i];
    }
    throw CompileError(loc, "cannot find module '" + dotted + "' (looked for '" + rel.string() + "')");
}

static std::string join_mod_name(const std::vector<std::string>& path) {
    std::string out;
    for (size_t i = 0; i < path.size(); ++i) {
        if (i > 0) out += ".";
        out += path[i];
    }
    return out;
}

ModuleGraph load_module_graph(const fs::path& entry_path) {
    ModuleGraph graph;
    fs::path entry_canon = fs::weakly_canonical(entry_path);
    fs::path entry_dir = entry_canon.parent_path();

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
        for (auto& s : prog.statements) {
            if (auto* imp = std::get_if<ImportStmt>(&s->node)) {
                fs::path target = resolve_module_path(imp->module_path, mod_dir, entry_dir, s->loc);
                imp->resolved_module_id = self(self, target, join_mod_name(imp->module_path), s->loc);
            } else if (auto* fimp = std::get_if<FromImportStmt>(&s->node)) {
                fs::path target = resolve_module_path(fimp->module_path, mod_dir, entry_dir, s->loc);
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
        lm.ast = std::move(prog);
        graph.modules.push_back(std::move(lm));
        return id;
    };

    visit(visit, entry_canon, entry_canon.stem().string(), SourceLoc{entry_canon.string(), 1, 1});
    return graph;
}

} // namespace newpy
