#pragma once

#include <string>

namespace newpy {

// Runs the built-in NewPy Debug Adapter Protocol (DAP) server over stdio.
int run_dap_server(const std::string& self_exe);

} // namespace newpy
