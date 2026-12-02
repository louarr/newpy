#pragma once

#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace newpy {

struct SourceLoc {
    std::string file;
    int line = 1;
    int col = 1;

    std::string to_string() const {
        return file + ":" + std::to_string(line) + ":" + std::to_string(col);
    }
};

struct CompileError : public std::runtime_error {
    SourceLoc loc;
    std::string raw_message;

    CompileError(const SourceLoc& loc_, const std::string& msg)
        : std::runtime_error(loc_.to_string() + ": error: " + msg),
          loc(loc_),
          raw_message(msg) {}
};

struct CompileErrorList : public std::runtime_error {
    std::vector<CompileError> errors;

    explicit CompileErrorList(std::vector<CompileError> errs)
        : std::runtime_error(errs.empty() ? "compilation failed" : errs[0].what()),
          errors(std::move(errs)) {}
};

inline std::string format_compile_error(const CompileError& err, const std::string& source) {
    std::ostringstream out;
    out << "error: " << err.raw_message << "\n";
    out << "  --> " << err.loc.to_string();

    if (source.empty() || err.loc.line < 1) {
        return out.str();
    }

    // Extract 1-based line err.loc.line
    int cur_line = 1;
    size_t pos = 0;
    size_t line_start = 0;
    bool found = false;
    size_t line_end = source.size();

    while (pos <= source.size()) {
        if (cur_line == err.loc.line) {
            line_start = pos;
            found = true;
            while (pos < source.size() && source[pos] != '\n') {
                ++pos;
            }
            line_end = pos;
            break;
        }
        if (pos == source.size()) break;
        if (source[pos] == '\n') {
            ++cur_line;
        }
        ++pos;
    }

    if (!found) {
        return out.str();
    }

    if (line_end > line_start && source[line_end - 1] == '\r') {
        --line_end;
    }
    std::string raw_line = source.substr(line_start, line_end - line_start);

    // Expand tabs to 4 spaces and adjust col (1-based)
    std::string display_line;
    int target_col = err.loc.col < 1 ? 1 : err.loc.col;
    int display_col = 0;
    for (size_t i = 0; i < raw_line.size(); ++i) {
        if (static_cast<int>(i) + 1 == target_col) {
            display_col = static_cast<int>(display_line.size());
        }
        if (raw_line[i] == '\t') {
            display_line += "    ";
        } else {
            display_line.push_back(raw_line[i]);
        }
    }
    if (target_col > static_cast<int>(raw_line.size())) {
        display_col = static_cast<int>(display_line.size()) + (target_col - static_cast<int>(raw_line.size()) - 1);
    }

    std::string lnum = std::to_string(err.loc.line);
    std::string pad(lnum.size(), ' ');
    std::string caret_pad(static_cast<size_t>(display_col), ' ');

    out << "\n"
        << " " << pad << " |\n"
        << " " << lnum << " | " << display_line << "\n"
        << " " << pad << " | " << caret_pad << "^";
    return out.str();
}

inline size_t edit_distance(const std::string& a, const std::string& b) {
    const size_t m = a.size(), n = b.size();
    std::vector<size_t> prev(n + 1), cur(n + 1);
    for (size_t j = 0; j <= n; ++j) prev[j] = j;
    for (size_t i = 1; i <= m; ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= n; ++j) {
            size_t cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            size_t del = prev[j] + 1;
            size_t ins = cur[j - 1] + 1;
            size_t sub = prev[j - 1] + cost;
            cur[j] = (del < ins ? (del < sub ? del : sub) : (ins < sub ? ins : sub));
        }
        prev.swap(cur);
    }
    return prev[n];
}

inline std::string suggest_closest(const std::string& target, const std::vector<std::string>& candidates) {
    if (target.size() < 2) return {};
    size_t max_dist = target.size() <= 4 ? 1 : 2;
    size_t best_dist = max_dist + 1;
    std::string best;
    for (const auto& c : candidates) {
        if (c == target || c.empty()) continue;
        size_t d = edit_distance(target, c);
        if (d < best_dist) {
            best_dist = d;
            best = c;
        }
    }
    if (!best.empty()) {
        return " (did you mean '" + best + "'?)";
    }
    return {};
}

} // namespace newpy
