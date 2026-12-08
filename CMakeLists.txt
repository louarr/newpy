cmake_minimum_required(VERSION 3.20)
project(newpy LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Runtime static library linked into compiled NewPy executables
add_library(newpy_rt STATIC
    runtime/newpy_rt.c
    runtime/newpy_net.c
    runtime/newpy_tls.c
    runtime/newpy_re.c
    runtime/newpy_db.c
    runtime/newpy_crypto.c
    runtime/newpy_webview.c
    runtime/newpy_gui.c
    runtime/newpy_gui_dock.c
    runtime/newpy_gui_propgrid.c
    runtime/newpy_htmllite.c
    runtime/newpy_canvas.c
    runtime/newpy_codeedit.c
    runtime/newpy_codeedit_lex.c
    runtime/newpy_scintilla.c
    runtime/newpy_subprocess.c
    runtime/newpy_py.c
    runtime/newpy_zip.c
    runtime/newpy_tui.c
    runtime/newpy_pdf.c
    runtime/newpy_image.c
    runtime/newpy_ndarray.c
    runtime/newpy_com.c
)
set_property(TARGET newpy_rt PROPERTY POSITION_INDEPENDENT_CODE ON)

if(MSVC)
    target_compile_options(newpy_rt PRIVATE /W3 /O2 /MD /Gy)
else()
    target_compile_options(newpy_rt PRIVATE -Wall -Wextra -O2)
endif()

# NewPy compiler executable
add_executable(newpyc
    src/lexer.cpp
    src/parser.cpp
    src/module_loader.cpp
    src/typechecker.cpp
    src/typechecker_stmt.cpp
    src/typechecker_expr.cpp
    src/typechecker_calls.cpp
    src/codegen.cpp
    src/codegen_stmt.cpp
    src/codegen_expr.cpp
    src/codegen_builtins.cpp
    src/toolchain.cpp
    src/lsp.cpp
    src/dap.cpp
    src/main.cpp
)

target_include_directories(newpyc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(MSVC)
    target_compile_options(newpyc PRIVATE /W4 /EHsc /permissive- /Zc:__cplusplus /utf-8)
    target_compile_definitions(newpyc PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(newpyc PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Ensure runtime library is built alongside compiler and copied next to newpyc
add_dependencies(newpyc newpy_rt)
add_custom_command(TARGET newpyc POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:newpy_rt>
        $<TARGET_FILE_DIR:newpyc>/$<TARGET_FILE_NAME:newpy_rt>
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/std
        $<TARGET_FILE_DIR:newpyc>/std
    COMMENT "Copying newpy_rt library and std modules next to newpyc"
)

add_custom_target(sync_std ALL
    DEPENDS newpyc
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/std
        $<TARGET_FILE_DIR:newpyc>/std
    COMMENT "Syncing std modules next to newpyc"
)
