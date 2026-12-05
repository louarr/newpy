#pragma once

#include <string>

namespace newpy {

// Formats NewPy source code using the built-in indentation/block formatter.
std::string format_newpy_source(const std::string& src);

// Runs the built-in NewPy Language Server Protocol (LSP) server over stdio.
int run_lsp_server(const std::string& self_exe);

} // namespace newpy
