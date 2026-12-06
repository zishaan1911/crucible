cmake_minimum_required(VERSION 3.20)
project(cppc LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(cppc_lib STATIC
    src/common/source_manager.cpp
    src/common/diagnostics.cpp
    src/preprocess/preprocessor.cpp
    src/lex/lexer.cpp
    src/ast/ast_clone.cpp
    src/ast/ast_printer.cpp
    src/parse/parser.cpp
    src/sema/type.cpp
    src/sema/symbol_table.cpp
    src/sema/mangler.cpp
    src/sema/sema.cpp
    src/ir/ir.cpp
    src/ir/ir_builder.cpp
    src/ir/ir_optimizer.cpp
    src/ir/ir_printer.cpp
    src/ir/ir_verifier.cpp
    src/codegen/regalloc.cpp
    src/codegen/x64_emitter.cpp
    src/codegen/driver.cpp
)

target_include_directories(cppc_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(cppc_lib PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

target_compile_definitions(cppc_lib PUBLIC
    CPPC_RUNTIME_C_PATH="${CMAKE_SOURCE_DIR}/runtime/cppc_rt.c"
    CPPC_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/include"
)

add_executable(cppc
    src/main.cpp
)
target_link_libraries(cppc PRIVATE cppc_lib)
target_compile_options(cppc PRIVATE -Wall -Wextra -Wpedantic)
if(MINGW)
    target_link_options(cppc PRIVATE -static -static-libgcc -static-libstdc++)
endif()

enable_testing()

add_executable(cppc_unit_tests
    tests/unit/test_main.cpp
)
target_link_libraries(cppc_unit_tests PRIVATE cppc_lib)
target_include_directories(cppc_unit_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests)
target_compile_options(cppc_unit_tests PRIVATE -Wall -Wextra -Wpedantic)

add_test(NAME cppc_unit_tests COMMAND cppc_unit_tests)

add_executable(cppc_e2e_tests
    tests/e2e/run_e2e.cpp
)
add_dependencies(cppc_e2e_tests cppc)
target_compile_definitions(cppc_e2e_tests PRIVATE
    CPPC_EXE_PATH="$<TARGET_FILE:cppc>"
    CPPC_E2E_DIR="${CMAKE_SOURCE_DIR}/tests/e2e/cases"
)
target_compile_options(cppc_e2e_tests PRIVATE -Wall -Wextra -Wpedantic)

add_test(NAME cppc_e2e_tests COMMAND cppc_e2e_tests)
