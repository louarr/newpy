#pragma once

#include <string>

namespace newpy {

// Runs the built-in NewPy Language Server Protocol (LSP) server over stdio.
int run_lsp_server(const std::string& self_exe);

} // namespace newpy
