#include "test_framework.hpp"

#include "ast/ast_printer.hpp"
#include "codegen/regalloc.hpp"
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
#include "sema/mangler.hpp"
#include "sema/sema.hpp"

#include <sstream>

using namespace cppc;

CPPC_TEST(source_manager_line_col) {
    SourceManager sm;
    uint32_t id = sm.add_virtual_file("test.cpp", "int main() {\r\n  return 42;\r\n}\r\n");
    LineCol lc1 = sm.get_line_col(id, 0);
    CPPC_ASSERT_EQ(lc1.line, 1u);
    CPPC_ASSERT_EQ(lc1.col, 1u);

    // Line 2 starts after "int main() {\n" -> 13 chars
    LineCol lc2 = sm.get_line_col(id, 15);
    CPPC_ASSERT_EQ(lc2.line, 2u);
    CPPC_ASSERT_EQ(lc2.col, 3u);
    CPPC_ASSERT_EQ(sm.get_line_text(id, 2), std::string("  return 42;"));
}

CPPC_TEST(diagnostics_formatting) {
    SourceManager sm;
    uint32_t id = sm.add_virtual_file("bad.cpp", "int x = foo + 1;\n");
    DiagnosticEngine diags(sm);
    diags.error(SourceSpan{id, 8, 11}, "use of undeclared identifier 'foo'");
    CPPC_ASSERT(diags.has_errors());
    CPPC_ASSERT_EQ(diags.error_count(), 1u);

    std::ostringstream os;
    diags.print_all(os);
    std::string out = os.str();
    CPPC_ASSERT(out.find("bad.cpp:1:9: error: use of undeclared identifier 'foo'") != std::string::npos);
    CPPC_ASSERT(out.find("^~~") != std::string::npos);
}

CPPC_TEST(lexer_tokens_and_literals) {
    SourceManager sm;
    uint32_t id = sm.add_virtual_file(
        "lex.cpp",
        "// comment\n"
        "int a = 0x2A + 0b1010 + 1'000; /* block */ bool b = true;\n"
        "a <<= 2; a != b; a <=> b;\n");
    DiagnosticEngine diags(sm);
    Lexer lex(sm, id, diags);
    auto toks = lex.tokenize_all();
    CPPC_ASSERT(!diags.has_errors());
    CPPC_ASSERT_EQ(static_cast<int>(toks[0].kind), static_cast<int>(TokenKind::KwInt));
    CPPC_ASSERT_EQ(toks[1].lexeme, std::string("a"));
    CPPC_ASSERT_EQ(toks[3].int_value, 42ull);
    CPPC_ASSERT_EQ(toks[5].int_value, 10ull);
    CPPC_ASSERT_EQ(toks[7].int_value, 1000ull);
    CPPC_ASSERT_EQ(static_cast<int>(toks[9].kind), static_cast<int>(TokenKind::KwBool));
    CPPC_ASSERT_EQ(static_cast<int>(toks[12].kind), static_cast<int>(TokenKind::KwTrue));
    CPPC_ASSERT_EQ(static_cast<int>(toks[15].kind), static_cast<int>(TokenKind::LessLessEq));
    CPPC_ASSERT_EQ(static_cast<int>(toks[19].kind), static_cast<int>(TokenKind::BangEq));
    CPPC_ASSERT_EQ(static_cast<int>(toks[23].kind), static_cast<int>(TokenKind::Spaceship));
}

CPPC_TEST(parser_precedence_and_control_flow) {
    SourceManager sm;
    uint32_t id = sm.add_virtual_file("p.cpp",
                                      "int foo(int a, int b) {\n"
                                      "  int x = 1 + 2 * 3;\n"
                                      "  if (x > 5) return a ? b : 0;\n"
                                      "  else return -x;\n"
                                      "}\n");
    DiagnosticEngine diags(sm);
    Lexer lex(sm, id, diags);
    Parser parser(lex.tokenize_all(), diags);
    auto tu = parser.parse_translation_unit();
    CPPC_ASSERT(!diags.has_errors());
    CPPC_ASSERT_EQ(tu->functions.size(), 1u);
    std::string ast_dump = ASTPrinter::to_string(*tu);
    CPPC_ASSERT(ast_dump.find("FunctionDecl int foo") != std::string::npos);
    CPPC_ASSERT(ast_dump.find("TernaryExpr") != std::string::npos);
}

CPPC_TEST(sema_positive_and_negative) {
    // Positive forward decl + recursion
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file("ok.cpp",
                                          "int bar(int x);\n"
                                          "int main() { return bar(3); }\n"
                                          "int bar(int x) { return x + 1; }\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(sema.analyze(*tu));
        CPPC_ASSERT(!diags.has_errors());
    }

    // Negative: undeclared variable, break outside loop, wrong arg count, non-lvalue assign
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file("bad.cpp",
                                          "int f(int a) { return a; }\n"
                                          "int main() {\n"
                                          "  break;\n"
                                          "  1 = 2;\n"
                                          "  f(1, 2);\n"
                                          "  return nope;\n"
                                          "}\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(!sema.analyze(*tu));
        CPPC_ASSERT(diags.error_count() >= 4u);
    }
}

CPPC_TEST(ir_builder_and_verifier) {
    SourceManager sm;
    uint32_t id = sm.add_virtual_file("ir.cpp",
                                      "int fib(int n) {\n"
                                      "  if (n <= 1) return n;\n"
                                      "  return fib(n - 1) + fib(n - 2);\n"
                                      "}\n"
                                      "int main() { return fib(6); }\n");
    DiagnosticEngine diags(sm);
    Lexer lex(sm, id, diags);
    Parser parser(lex.tokenize_all(), diags);
    auto tu = parser.parse_translation_unit();
    TypeArena types;
    Sema sema(types, diags);
    CPPC_ASSERT(sema.analyze(*tu));

    IRBuilder builder;
    IRModule mod = builder.build(*tu);
    std::string err;
    CPPC_ASSERT(IRVerifier::verify(mod, &err));
    std::string ir_text = IRPrinter::to_string(mod);
    CPPC_ASSERT(ir_text.find("define i32 @_Z3fibi") != std::string::npos);
    CPPC_ASSERT(ir_text.find("define i32 @main") != std::string::npos);
}

CPPC_TEST(ir_verifier_rejects_malformed_ir) {
    // Missing terminator
    {
        IRFunction fn;
        fn.name = "bad1";
        fn.return_type = IRType::I32;
        fn.add_block("entry");
        Instruction add;
        add.op = Opcode::Add;
        add.type = IRType::I32;
        add.dst_vreg = static_cast<int32_t>(fn.new_vreg());
        add.operands = {Operand::const_int(1), Operand::const_int(2)};
        fn.blocks[0].insts.push_back(add);
        std::string err;
        CPPC_ASSERT(!IRVerifier::verify_function(fn, &err));
    }
    // Undefined vreg
    {
        IRFunction fn;
        fn.name = "bad2";
        fn.return_type = IRType::I32;
        fn.add_block("entry");
        Instruction ret;
        ret.op = Opcode::Ret;
        ret.type = IRType::Void;
        ret.operands = {Operand::vreg(99, IRType::I32)};
        fn.blocks[0].insts.push_back(ret);
        std::string err;
        CPPC_ASSERT(!IRVerifier::verify_function(fn, &err));
    }
}

CPPC_TEST(preprocessor_object_and_func_macros) {
    SourceManager sm;
    DiagnosticEngine diags(sm);
    Preprocessor pp(sm, diags);
    auto fid = pp.preprocess_string("pp1.cpp",
                                    "#define VAL 10\n"
                                    "#define ADD(a, b) ((a) + (b))\n"
                                    "int x = ADD(VAL, 5);\n");
    CPPC_ASSERT(fid.has_value());
    CPPC_ASSERT(!diags.has_errors());
    const std::string& out = sm.get_content(*fid);
    CPPC_ASSERT(out.find("int x = ((10) + (5));") != std::string::npos);
}

CPPC_TEST(preprocessor_stringize_and_paste) {
    SourceManager sm;
    DiagnosticEngine diags(sm);
    Preprocessor pp(sm, diags);
    auto fid = pp.preprocess_string("pp2.cpp",
                                    "#define JOIN(a, b) a##b\n"
                                    "#define STR(x) #x\n"
                                    "int JOIN(my, Var) = 7;\n"
                                    "const char* s = STR(hello world);\n");
    CPPC_ASSERT(fid.has_value());
    CPPC_ASSERT(!diags.has_errors());
    const std::string& out = sm.get_content(*fid);
    CPPC_ASSERT(out.find("int myVar = 7;") != std::string::npos);
    CPPC_ASSERT(out.find("\"hello world\"") != std::string::npos);
}

CPPC_TEST(preprocessor_conditionals_and_if_expr) {
    SourceManager sm;
    DiagnosticEngine diags(sm);
    Preprocessor pp(sm, diags);
    auto fid = pp.preprocess_string("pp3.cpp",
                                    "#define VER 2\n"
                                    "#if defined(VER) && (VER == 1)\n"
                                    "int a = 1;\n"
                                    "#elif VER == 2 && !defined(MISSING)\n"
                                    "int a = 2;\n"
                                    "#else\n"
                                    "int a = 3;\n"
                                    "#endif\n"
                                    "#undef VER\n"
                                    "#ifndef VER\n"
                                    "int b = 4;\n"
                                    "#endif\n");
    CPPC_ASSERT(fid.has_value());
    CPPC_ASSERT(!diags.has_errors());
    const std::string& out = sm.get_content(*fid);
    CPPC_ASSERT(out.find("int a = 2;") != std::string::npos);
    CPPC_ASSERT(out.find("int a = 1;") == std::string::npos);
    CPPC_ASSERT(out.find("int a = 3;") == std::string::npos);
    CPPC_ASSERT(out.find("int b = 4;") != std::string::npos);
}

CPPC_TEST(preprocessor_recursion_guard) {
    SourceManager sm;
    DiagnosticEngine diags(sm);
    Preprocessor pp(sm, diags);
    auto fid = pp.preprocess_string("pp4.cpp",
                                    "#define SELF SELF + 1\n"
                                    "int x = SELF;\n");
    CPPC_ASSERT(fid.has_value());
    CPPC_ASSERT(!diags.has_errors());
    CPPC_ASSERT(sm.get_content(*fid).find("int x = SELF + 1;") != std::string::npos);
}

CPPC_TEST(preprocessor_unterminated_if_error) {
    SourceManager sm;
    DiagnosticEngine diags(sm);
    Preprocessor pp(sm, diags);
    auto fid = pp.preprocess_string("pp5.cpp",
                                    "#ifdef __CPPC__\n"
                                    "int x = 1;\n");
    CPPC_ASSERT(!fid.has_value());
    CPPC_ASSERT(diags.has_errors());
}

CPPC_TEST(types_and_sizeof) {
    TypeArena arena;
    CPPC_ASSERT_EQ(arena.char_type()->size_bytes(), 1u);
    CPPC_ASSERT_EQ(arena.short_type()->size_bytes(), 2u);
    CPPC_ASSERT_EQ(arena.int_type()->size_bytes(), 4u);
    CPPC_ASSERT_EQ(arena.long_type()->size_bytes(), 4u);
    CPPC_ASSERT_EQ(arena.long_long_type()->size_bytes(), 8u);
    CPPC_ASSERT_EQ(arena.double_type()->size_bytes(), 8u);
    CPPC_ASSERT_EQ(arena.get_pointer_type(arena.char_type())->size_bytes(), 8u);
    CPPC_ASSERT_EQ(arena.get_array_type(arena.int_type(), 5)->size_bytes(), 20u);
    const Type* ci = arena.get_const_type(arena.int_type());
    CPPC_ASSERT(ci->is_const());
    CPPC_ASSERT_EQ(ci->unqualified(), arena.int_type());
}

CPPC_TEST(sema_const_refs_and_pointers) {
    // Valid const ref + pointer + alias
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file("ok.cpp",
                                          "using i64 = long long;\n"
                                          "int main() {\n"
                                          "  int x = 5;\n"
                                          "  int& r = x;\n"
                                          "  const int& cr = 10;\n"
                                          "  const int* p = &x;\n"
                                          "  i64 sz = sizeof(x);\n"
                                          "  return r + cr + *p + (int)sz;\n"
                                          "}\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(sema.analyze(*tu));
    }

    // Invalid: bind non-const ref to rvalue, assign through const ptr, discard const
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file("bad.cpp",
                                          "int main() {\n"
                                          "  const int c = 1;\n"
                                          "  int* p = &c;\n"
                                          "  int& r = 42;\n"
                                          "  return 0;\n"
                                          "}\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(!sema.analyze(*tu));
        CPPC_ASSERT(diags.error_count() >= 2u);
    }
}

CPPC_TEST(sema_switch_and_globals) {
    // Valid globals, string literal, switch/case
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file("sw_ok.cpp",
                                          "extern \"C\" int printf(const char* f, ...);\n"
                                          "int g_count = 3;\n"
                                          "const char* g_msg = \"hi\";\n"
                                          "int main() {\n"
                                          "  switch (g_count) {\n"
                                          "    case 1: return 10;\n"
                                          "    case 3: printf(\"%s\", g_msg); break;\n"
                                          "    default: return 0;\n"
                                          "  }\n"
                                          "  return 1;\n"
                                          "}\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(sema.analyze(*tu));

        IRBuilder builder;
        IRModule mod = builder.build(*tu);
        std::string err;
        CPPC_ASSERT(IRVerifier::verify(mod, &err));
    }

    // Invalid: duplicate case, continue outside loop inside switch
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file("sw_bad.cpp",
                                          "int main() {\n"
                                          "  switch (1) {\n"
                                          "    case 1: continue;\n"
                                          "    case 1: break;\n"
                                          "  }\n"
                                          "  return 0;\n"
                                          "}\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(!sema.analyze(*tu));
        CPPC_ASSERT(diags.error_count() >= 2u);
    }
}

CPPC_TEST(mangler_names_and_overloads) {
    TypeArena arena;
    CPPC_ASSERT_EQ(Mangler::mangle_function({}, "main", {}, false), std::string("main"));
    CPPC_ASSERT_EQ(Mangler::mangle_function({}, "printf", {arena.get_pointer_type(arena.char_type())},
                                            true, true),
                   std::string("printf"));
    CPPC_ASSERT_EQ(Mangler::mangle_function({}, "foo", {}, false), std::string("_Z3foov"));
    CPPC_ASSERT_EQ(Mangler::mangle_function({"math", "vec"}, "dot",
                                            {arena.double_type(), arena.double_type()}, false),
                   std::string("_ZN4math3vec3dotEdd"));
    CPPC_ASSERT_EQ(Mangler::mangle_global({"a", "b"}, "val", false), std::string("_ZN1a1b3valE"));
}

CPPC_TEST(sema_namespaces_and_overloads) {
    SourceManager sm;
    uint32_t id = sm.add_virtual_file("ns_ok.cpp",
                                      "namespace a::b {\n"
                                      "  using num = int;\n"
                                      "  num f(num x) { return x + 1; }\n"
                                      "  double f(double x) { return x * 2.0; }\n"
                                      "}\n"
                                      "int main() {\n"
                                      "  using namespace a::b;\n"
                                      "  num v = f(4);\n"
                                      "  double d = a::b::f(2.5);\n"
                                      "  return v + (int)d;\n"
                                      "}\n");
    DiagnosticEngine diags(sm);
    Lexer lex(sm, id, diags);
    Parser parser(lex.tokenize_all(), diags);
    auto tu = parser.parse_translation_unit();
    TypeArena types;
    Sema sema(types, diags);
    CPPC_ASSERT(sema.analyze(*tu));
    CPPC_ASSERT(!diags.has_errors());
}

CPPC_TEST(struct_layout_and_padding) {
    TypeArena arena;
    StructType* st = arena.create_struct_type("Padded", {}, false);
    st->fields().push_back(FieldInfo{"a", arena.char_type(), 0, Access::Public});
    st->fields().push_back(FieldInfo{"b", arena.int_type(), 0, Access::Public});
    st->fields().push_back(FieldInfo{"c", arena.char_type(), 0, Access::Public});
    st->fields().push_back(FieldInfo{"d", arena.double_type(), 0, Access::Public});
    st->compute_layout();
    // a@0(1), pad(3), b@4(4), c@8(1), pad(7), d@16(8) => size 24, align 8
    CPPC_ASSERT_EQ(st->fields()[0].offset, 0u);
    CPPC_ASSERT_EQ(st->fields()[1].offset, 4u);
    CPPC_ASSERT_EQ(st->fields()[2].offset, 8u);
    CPPC_ASSERT_EQ(st->fields()[3].offset, 16u);
    CPPC_ASSERT_EQ(st->size_bytes(), 24u);
    CPPC_ASSERT_EQ(st->align_bytes(), 8u);
}

CPPC_TEST(sema_class_access_control) {
    SourceManager sm;
    uint32_t id = sm.add_virtual_file("cls_bad.cpp",
                                      "class Box {\n"
                                      "  int secret;\n"
                                      "public:\n"
                                      "  Box(int s) : secret(s) {}\n"
                                      "  int get() const { return secret; }\n"
                                      "};\n"
                                      "int main() {\n"
                                      "  const Box b(5);\n"
                                      "  int x = b.get();\n"
                                      "  return b.secret + x;\n"
                                      "}\n");
    DiagnosticEngine diags(sm);
    Lexer lex(sm, id, diags);
    Parser parser(lex.tokenize_all(), diags);
    auto tu = parser.parse_translation_unit();
    TypeArena types;
    Sema sema(types, diags);
    CPPC_ASSERT(!sema.analyze(*tu));
    CPPC_ASSERT_EQ(diags.error_count(), 1u);
}

CPPC_TEST(mangler_operators) {
    TypeArena arena;
    CPPC_ASSERT_EQ(
        Mangler::mangle_function({}, "operator+", {arena.int_type(), arena.int_type()}, false),
        std::string("_Zplii"));
    CPPC_ASSERT_EQ(Mangler::mangle_method({"std"}, "ostream", "operator<<", {arena.int_type()},
                                          false),
                   std::string("_ZN3std7ostreamlsEi"));
    CPPC_ASSERT_EQ(Mangler::mangle_method({}, "Buf", "operator[]", {arena.int_type()}, true),
                   std::string("_ZNK3BufixEi"));
    CPPC_ASSERT_EQ(Mangler::mangle_method({}, "Add", "operator()",
                                          {arena.int_type(), arena.int_type()}, false),
                   std::string("_ZN3AddclEii"));
    CPPC_ASSERT_EQ(
        Mangler::mangle_method({}, "Vec", "operator+=", {arena.double_type()}, false),
        std::string("_ZN3VecpLEd"));
    CPPC_ASSERT_EQ(
        Mangler::mangle_method({}, "Vec", "operator=", {arena.int_type()}, false),
        std::string("_ZN3VecaSEi"));
}

CPPC_TEST(inheritance_layout_and_vtable) {
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file(
            "inh_ok.cpp",
            "struct Base {\n"
            "  int a;\n"
            "  virtual int foo() const { return a; }\n"
            "  virtual int bar() const { return a + 1; }\n"
            "};\n"
            "struct Derived : public Base {\n"
            "  int b;\n"
            "  int foo() const override { return a + b; }\n"
            "  virtual int baz() const { return b; }\n"
            "};\n"
            "int main() { Derived d; return d.foo(); }\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(sema.analyze(*tu));
        const StructType* base_st = tu->structs[0]->resolved_type;
        const StructType* der_st = tu->structs[1]->resolved_type;
        CPPC_ASSERT(base_st != nullptr && der_st != nullptr);
        CPPC_ASSERT(base_st->has_vptr());
        CPPC_ASSERT_EQ(base_st->vptr_offset(), 0u);
        CPPC_ASSERT_EQ(base_st->fields()[0].offset, 8u);
        CPPC_ASSERT_EQ(base_st->size_bytes(), 16u);
        CPPC_ASSERT_EQ(base_st->vtable().size(), 2u);
        CPPC_ASSERT_EQ(base_st->vtable_symbol(), std::string("_ZTV4Base"));

        CPPC_ASSERT(der_st->has_vptr());
        CPPC_ASSERT_EQ(der_st->vptr_offset(), 0u);
        CPPC_ASSERT_EQ(der_st->fields()[0].offset, 16u);
        CPPC_ASSERT_EQ(der_st->vtable().size(), 3u);
        CPPC_ASSERT_EQ(der_st->vtable_symbol(), std::string("_ZTV7Derived"));
    }
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file(
            "inh_bad_override.cpp",
            "struct Base { virtual int f() const { return 1; } };\n"
            "struct Derived : public Base {\n"
            "  int nope() const override { return 2; }\n"
            "};\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(!sema.analyze(*tu));
        CPPC_ASSERT_EQ(diags.error_count(), 1u);
    }
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file(
            "inh_abstract.cpp",
            "struct Abs { virtual int f() const = 0; };\n"
            "int main() { Abs a; return 0; }\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(!sema.analyze(*tu));
        CPPC_ASSERT_EQ(diags.error_count(), 1u);
    }
}

CPPC_TEST(templates_deduction_and_instantiation) {
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file(
            "tmpl_ok.cpp",
            "template <typename T>\n"
            "T max_val(T a, T b) { return a > b ? a : b; }\n"
            "template <typename T, int N>\n"
            "struct FixedArray {\n"
            "  T data[N];\n"
            "  int size() const { return N; }\n"
            "};\n"
            "template <typename T>\n"
            "struct Box {\n"
            "  T value;\n"
            "};\n"
            "int main() {\n"
            "  int x = max_val(3, 7);\n"
            "  double y = max_val<double>(2, 3.5);\n"
            "  FixedArray<int, 4> arr;\n"
            "  Box<Box<int>> nested;\n"
            "  nested.value.value = x + arr.size() + (int)y;\n"
            "  return nested.value.value;\n"
            "}\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        CPPC_ASSERT(!diags.has_errors());
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(sema.analyze(*tu));
        CPPC_ASSERT_EQ(tu->instantiated_functions.size(), 2u);
        CPPC_ASSERT_EQ(tu->instantiated_structs.size(), 3u);
    }
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file(
            "tmpl_bad_deduce.cpp",
            "template <typename T>\n"
            "T max_val(T a, T b) { return a > b ? a : b; }\n"
            "int main() { return (int)max_val(1, 2.5); }\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(!sema.analyze(*tu));
        CPPC_ASSERT_EQ(diags.error_count(), 1u);
    }
}

CPPC_TEST(modern_cpp_auto_enum_lambda) {
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file(
            "modern_ok.cpp",
            "enum Unscoped { U_ZERO, U_FIVE = 5 };\n"
            "enum class Scoped : int { A = 1, B = 2 };\n"
            "auto add(int a, int b) { return a + b; }\n"
            "int main() {\n"
            "  auto x = U_FIVE;\n"
            "  const auto& rx = x;\n"
            "  auto* px = &x;\n"
            "  Scoped s = Scoped::B;\n"
            "  int arr[3] = {1, 2, 3};\n"
            "  int sum = 0;\n"
            "  for (auto& v : arr) { v += 1; }\n"
            "  auto fn = [&, rx](int extra) { sum += add(*px, extra) + (int)s + rx; };\n"
            "  fn(4);\n"
            "  return sum;\n"
            "}\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        CPPC_ASSERT(!diags.has_errors());
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(sema.analyze(*tu));
    }
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file(
            "modern_bad_enum.cpp",
            "enum class Scoped { A = 1 };\n"
            "int main() { int x = Scoped::A; return x; }\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(!sema.analyze(*tu));
        CPPC_ASSERT_EQ(diags.error_count(), 1u);
    }
    {
        SourceManager sm;
        uint32_t id = sm.add_virtual_file(
            "modern_bad_capture.cpp",
            "int main() {\n"
            "  int secret = 7;\n"
            "  auto bad = []() { return secret; };\n"
            "  (void)bad;\n"
            "  return 0;\n"
            "}\n");
        DiagnosticEngine diags(sm);
        Lexer lex(sm, id, diags);
        Parser parser(lex.tokenize_all(), diags);
        auto tu = parser.parse_translation_unit();
        TypeArena types;
        Sema sema(types, diags);
        CPPC_ASSERT(!sema.analyze(*tu));
        CPPC_ASSERT_EQ(diags.error_count(), 1u);
    }
}

CPPC_TEST(ir_optimizer_passes) {
    SourceManager sm;
    uint32_t id = sm.add_virtual_file(
        "opt_test.cpp",
        "int main() {\n"
        "  int a = 2 + 3 * 4;\n"
        "  int b = a + 0;\n"
        "  if (false) { b = 999; }\n"
        "  int dead = b * 7;\n"
        "  return b;\n"
        "}\n");
    DiagnosticEngine diags(sm);
    Lexer lex(sm, id, diags);
    Parser parser(lex.tokenize_all(), diags);
    auto tu = parser.parse_translation_unit();
    TypeArena types;
    Sema sema(types, diags);
    CPPC_ASSERT(sema.analyze(*tu));

    IRBuilder builder;
    IRModule mod = builder.build(*tu);
    std::string err;
    CPPC_ASSERT(IRVerifier::verify(mod, &err));

    auto count_insts = [](const IRFunction& fn) {
        size_t n = 0;
        for (const auto& bb : fn.blocks) n += bb.insts.size();
        return n;
    };
    size_t before_blocks = mod.functions[0].blocks.size();
    size_t before_insts = count_insts(mod.functions[0]);

    IROptimizer::optimize(mod);
    CPPC_ASSERT(IRVerifier::verify(mod, &err));

    const IRFunction& main_fn = mod.functions[0];
    CPPC_ASSERT(main_fn.blocks.size() < before_blocks);
    CPPC_ASSERT(count_insts(main_fn) < before_insts);
    CPPC_ASSERT_EQ(main_fn.blocks.size(), 1u);
    CPPC_ASSERT_EQ(main_fn.blocks[0].insts.size(), 1u);
    CPPC_ASSERT(main_fn.blocks[0].insts[0].op == Opcode::Ret);
    CPPC_ASSERT(main_fn.blocks[0].insts[0].operands[0].kind == Operand::Kind::ConstInt);
    CPPC_ASSERT_EQ(main_fn.blocks[0].insts[0].operands[0].int_val, 14);
}

CPPC_TEST(linear_scan_regalloc) {
    SourceManager sm;
    uint32_t id = sm.add_virtual_file(
        "regalloc_test.cpp",
        "int compute(int x) {\n"
        "  int a = x + 1, b = x + 2, c = x + 3, d = x + 4;\n"
        "  int e = x + 5, f = x + 6, g = x + 7, h = x + 8, i = x + 9;\n"
        "  return a + b + c + d + e + f + g + h + i;\n"
        "}\n"
        "int main() { return compute(1); }\n");
    DiagnosticEngine diags(sm);
    Lexer lex(sm, id, diags);
    Parser parser(lex.tokenize_all(), diags);
    auto tu = parser.parse_translation_unit();
    TypeArena types;
    Sema sema(types, diags);
    CPPC_ASSERT(sema.analyze(*tu));

    IRBuilder builder;
    IRModule mod = builder.build(*tu);
    IROptimizer::optimize(mod);
    std::string err;
    CPPC_ASSERT(IRVerifier::verify(mod, &err));

    RegAllocResult ra = LinearScanRegAlloc::allocate(mod.functions[0]);
    CPPC_ASSERT(!ra.used_gprs.empty());
    bool any_allocated = false;
    bool any_spilled = false;
    for (uint32_t v = 0; v < mod.functions[0].next_vreg; ++v) {
        if (!ra.vreg_defined[v]) continue;
        if (ra.vreg_phys_reg[v] >= 0) any_allocated = true;
        else any_spilled = true;
    }
    CPPC_ASSERT(any_allocated);
    CPPC_ASSERT(any_spilled);

    std::string asm_o0 = X64Emitter::emit_module(mod, 0);
    std::string asm_o1 = X64Emitter::emit_module(mod, 1);
    auto count_substr = [](const std::string& s, const std::string& sub) {
        size_t cnt = 0;
        size_t pos = 0;
        while ((pos = s.find(sub, pos)) != std::string::npos) {
            ++cnt;
            pos += sub.size();
        }
        return cnt;
    };
    CPPC_ASSERT(asm_o1.find("rbx") != std::string::npos);
    CPPC_ASSERT(count_substr(asm_o1, "[rbp - ") < count_substr(asm_o0, "[rbp - "));
}

CPPC_TEST(rvalue_refs_and_mangling) {
    TypeArena types;
    const Type* i = types.int_type();
    const ReferenceType* lref = types.get_reference_type(i, false);
    const ReferenceType* rref = types.get_rvalue_reference_type(i);
    CPPC_ASSERT(lref->is_lvalue_reference());
    CPPC_ASSERT(!lref->is_rvalue_reference());
    CPPC_ASSERT(rref->is_rvalue_reference());
    CPPC_ASSERT(!rref->is_lvalue_reference());
    CPPC_ASSERT_EQ(lref->to_string(), std::string("int&"));
    CPPC_ASSERT_EQ(rref->to_string(), std::string("int&&"));

    // Reference collapsing rules
    CPPC_ASSERT_EQ(types.get_reference_type(lref, true), lref);
    CPPC_ASSERT_EQ(types.get_reference_type(rref, false), lref);
    CPPC_ASSERT_EQ(types.get_reference_type(rref, true), rref);

    // Itanium ABI mangling: R for lvalue ref, O for rvalue ref
    CPPC_ASSERT_EQ(Mangler::mangle_type(lref), std::string("Ri"));
    CPPC_ASSERT_EQ(Mangler::mangle_type(rref), std::string("Oi"));

    SourceManager sm;
    uint32_t id = sm.add_virtual_file(
        "rref_sema.cpp",
        "int pick(int& x) { return 1; }\n"
        "int pick(const int& x) { return 2; }\n"
        "int pick(int&& x) { return 3; }\n"
        "int main() {\n"
        "  int a = 5;\n"
        "  const int ca = 6;\n"
        "  return pick(a) + pick(ca) + pick(static_cast<int&&>(a)) + pick(7);\n"
        "}\n");
    DiagnosticEngine diags(sm);
    Lexer lex(sm, id, diags);
    Parser parser(lex.tokenize_all(), diags);
    auto tu = parser.parse_translation_unit();
    CPPC_ASSERT(!diags.has_errors());
    Sema sema(types, diags);
    CPPC_ASSERT(sema.analyze(*tu));
    IRBuilder builder;
    IRModule mod = builder.build(*tu);
    std::string err;
    CPPC_ASSERT(IRVerifier::verify(mod, &err));
}

CPPC_TEST(static_locals_and_methods_ir) {
    SourceManager sm;
    uint32_t id = sm.add_virtual_file(
        "static_sema.cpp",
        "struct Counter {\n"
        "  static int next() {\n"
        "    static int n = 0;\n"
        "    n += 1;\n"
        "    return n;\n"
        "  }\n"
        "};\n"
        "int main() { return Counter::next() + Counter::next(); }\n");
    DiagnosticEngine diags(sm);
    Lexer lex(sm, id, diags);
    Parser parser(lex.tokenize_all(), diags);
    auto tu = parser.parse_translation_unit();
    CPPC_ASSERT(!diags.has_errors());
    TypeArena types;
    Sema sema(types, diags);
    CPPC_ASSERT(sema.analyze(*tu));
    IRBuilder builder;
    IRModule mod = builder.build(*tu);
    std::string err;
    CPPC_ASSERT(IRVerifier::verify(mod, &err));
    CPPC_ASSERT(!mod.globals.empty());
}

int main() {
    return cppc_test::run_all_tests();
}
