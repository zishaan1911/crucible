#include "ast/ast_printer.hpp"
#include "codegen/driver.hpp"
#include "codegen/x64_emitter.hpp"
#include "common/diagnostics.hpp"
#include "common/source_manager.hpp"
#include "ir/ir_builder.hpp"
#include "ir/ir_optimizer.hpp"
#include "ir/ir_printer.hpp"
#include "ir/ir_verifier.hpp"
#include "lex/lexer.hpp"
#include "parse/parser.hpp"
#include "preprocess/preprocessor.hpp"
#include "sema/sema.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct CliOptions {
    std::string input_path;
    std::string output_path;
    std::vector<std::string> include_dirs;
    bool emit_pp = false;
    bool emit_ast = false;
    bool emit_ir = false;
    bool emit_asm = false;
    bool compile_to_asm = false;  // -S
    bool compile_to_obj = false;  // -c
    int opt_level = 0;
};

void print_usage(std::ostream& os) {
    os << "Usage: cppc [options] <input.cpp>\n"
       << "Options:\n"
       << "  -o <file>      Write output to <file>\n"
       << "  -I <dir>       Add directory to include search path\n"
       << "  -E, --emit-pp  Run preprocessor only and print output\n"
       << "  -S             Emit assembly (.s) instead of linking\n"
       << "  -c             Emit object file (.o) instead of linking\n"
       << "  -O0 / -O1      Optimization level (default -O0)\n"
       << "  --emit-ast     Print AST to stdout and exit\n"
       << "  --emit-ir      Print IR to stdout and exit\n"
       << "  --emit-asm     Print assembly to stdout and exit\n"
       << "  -h, --help     Show this help\n";
}

bool parse_args(int argc, char** argv, CliOptions& opts) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(std::cout);
            return false;
        } else if (arg == "-E" || arg == "--emit-pp") {
            opts.emit_pp = true;
        } else if (arg == "--emit-ast") {
            opts.emit_ast = true;
        } else if (arg == "--emit-ir") {
            opts.emit_ir = true;
        } else if (arg == "--emit-asm") {
            opts.emit_asm = true;
        } else if (arg == "-S") {
            opts.compile_to_asm = true;
        } else if (arg == "-c") {
            opts.compile_to_obj = true;
        } else if (arg == "-O0") {
            opts.opt_level = 0;
        } else if (arg == "-O1") {
            opts.opt_level = 1;
        } else if (arg == "-I") {
            if (i + 1 >= argc) {
                std::cerr << "cppc: error: missing directory after '-I'\n";
                return false;
            }
            opts.include_dirs.push_back(argv[++i]);
        } else if (arg.rfind("-I", 0) == 0 && arg.size() > 2) {
            opts.include_dirs.push_back(arg.substr(2));
        } else if (arg == "-o") {
            if (i + 1 >= argc) {
                std::cerr << "cppc: error: missing filename after '-o'\n";
                return false;
            }
            opts.output_path = argv[++i];
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "cppc: error: unknown option '" << arg << "'\n";
            return false;
        } else if (opts.input_path.empty()) {
            opts.input_path = arg;
        } else {
            std::cerr << "cppc: error: multiple input files are not supported yet\n";
            return false;
        }
    }
    if (opts.input_path.empty()) {
        std::cerr << "cppc: error: no input file specified\n";
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    CliOptions opts;
    if (!parse_args(argc, argv, opts)) {
        return (argc > 1 && (std::string(argv[1]) == "-h" || std::string(argv[1]) == "--help"))
                   ? 0
                   : 1;
    }

    cppc::SourceManager sm;
    cppc::DiagnosticEngine diags(sm);
    cppc::Preprocessor pp(sm, diags, opts.include_dirs);
    auto file_id = pp.preprocess_file(opts.input_path);
    if (diags.has_errors()) {
        diags.print_all(std::cerr);
        return 1;
    }
    if (!file_id.has_value()) {
        std::cerr << "cppc: error: could not open file '" << opts.input_path << "'\n";
        return 1;
    }
    if (opts.emit_pp) {
        std::cout << sm.get_content(*file_id);
        return 0;
    }

    cppc::Lexer lexer(sm, *file_id, diags);
    auto tokens = lexer.tokenize_all();
    if (diags.has_errors()) {
        diags.print_all(std::cerr);
        return 1;
    }

    cppc::Parser parser(std::move(tokens), diags);
    auto tu = parser.parse_translation_unit();
    if (diags.has_errors() || !tu) {
        diags.print_all(std::cerr);
        return 1;
    }

    if (opts.emit_ast) {
        cppc::ASTPrinter::print(*tu, std::cout);
        return 0;
    }

    cppc::TypeArena types;
    cppc::Sema sema(types, diags);
    if (!sema.analyze(*tu) || diags.has_errors()) {
        diags.print_all(std::cerr);
        return 1;
    }

    cppc::IRBuilder ir_builder;
    cppc::IRModule ir_mod = ir_builder.build(*tu);

    std::string ir_err;
    if (!cppc::IRVerifier::verify(ir_mod, &ir_err)) {
        std::cerr << "cppc: internal IR verification error: " << ir_err << "\n";
        return 1;
    }

    if (opts.opt_level >= 1) {
        cppc::IROptimizer::optimize(ir_mod);
        if (!cppc::IRVerifier::verify(ir_mod, &ir_err)) {
            std::cerr << "cppc: post-opt IR verification error: " << ir_err << "\n";
            return 1;
        }
    }

    if (opts.emit_ir) {
        cppc::IRPrinter::print(ir_mod, std::cout);
        return 0;
    }

    std::string asm_text = cppc::X64Emitter::emit_module(ir_mod, opts.opt_level);
    if (opts.emit_asm) {
        std::cout << asm_text;
        return 0;
    }

    namespace fs = std::filesystem;
    std::string out_path = opts.output_path;
    if (out_path.empty()) {
        fs::path stem = fs::path(opts.input_path).stem();
        if (opts.compile_to_asm) out_path = stem.string() + ".s";
        else if (opts.compile_to_obj) out_path = stem.string() + ".o";
        else out_path = "a.exe";
    }

    if (opts.compile_to_asm) {
        std::ofstream out(out_path, std::ios::binary);
        if (!out) {
            std::cerr << "cppc: error: could not write '" << out_path << "'\n";
            return 1;
        }
        out << asm_text;
        return 0;
    }

    std::string link_err;
    auto res = cppc::Driver::assemble_and_link(asm_text, out_path, opts.compile_to_obj, &link_err);
    if (res.exit_code != 0) {
        std::cerr << "cppc: assembler/linker error:\n" << link_err << "\n";
        return 1;
    }

    return 0;
}
