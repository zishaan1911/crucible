#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string quote_win_arg(const std::string& arg) {
    if (arg.empty()) return "\"\"";
    bool needs_quotes = false;
    for (char c : arg) {
        if (c == ' ' || c == '\t' || c == '"') {
            needs_quotes = true;
            break;
        }
    }
    if (!needs_quotes) return arg;

    std::string out = "\"";
    size_t backslashes = 0;
    for (char c : arg) {
        if (c == '\\') {
            ++backslashes;
        } else if (c == '"') {
            out.append(backslashes * 2 + 1, '\\');
            out.push_back('"');
            backslashes = 0;
        } else {
            out.append(backslashes, '\\');
            backslashes = 0;
            out.push_back(c);
        }
    }
    out.append(backslashes * 2, '\\');
    out.push_back('"');
    return out;
}

std::string read_pipe(HANDLE h) {
    std::string result;
    char buf[4096];
    DWORD read = 0;
    while (ReadFile(h, buf, sizeof(buf), &read, nullptr) && read > 0) {
        result.append(buf, read);
    }
    return result;
}

std::string normalize_newlines(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
            out.push_back('\n');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

struct ProcResult {
    int exit_code = -1;
    std::string out;
    std::string err;
};

ProcResult run_proc(const std::string& exe, const std::vector<std::string>& args) {
    ProcResult res;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE out_r = nullptr, out_w = nullptr;
    HANDLE err_r = nullptr, err_w = nullptr;
    if (!CreatePipe(&out_r, &out_w, &sa, 0)) return res;
    if (!CreatePipe(&err_r, &err_w, &sa, 0)) {
        CloseHandle(out_r);
        CloseHandle(out_w);
        return res;
    }
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

    std::ostringstream cmd;
    cmd << quote_win_arg(exe);
    for (const auto& a : args) cmd << " " << quote_win_arg(a);
    std::string cmd_str = cmd.str();

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = out_w;
    si.hStdError = err_w;

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessA(nullptr, cmd_str.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr,
                             &si, &pi);
    CloseHandle(out_w);
    CloseHandle(err_w);

    if (!ok) {
        CloseHandle(out_r);
        CloseHandle(err_r);
        res.err = "CreateProcessA failed for " + exe;
        return res;
    }

    res.out = normalize_newlines(read_pipe(out_r));
    res.err = normalize_newlines(read_pipe(err_r));
    CloseHandle(out_r);
    CloseHandle(err_r);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    res.exit_code = static_cast<int>(code);
    return res;
}

struct TestSpec {
    bool expect_compile_error = false;
    bool has_exit = false;
    int expected_exit = 0;
    bool has_stdout = false;
    std::string expected_stdout;
};

TestSpec parse_spec(const fs::path& cpp_path) {
    TestSpec spec;
    std::ifstream in(cpp_path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("// EXPECT_COMPILE_ERROR", 0) == 0) {
            spec.expect_compile_error = true;
        } else if (line.rfind("// EXPECT_EXIT:", 0) == 0) {
            spec.has_exit = true;
            spec.expected_exit = std::stoi(line.substr(15));
        } else if (line.rfind("// EXPECT_STDOUT_LINE:", 0) == 0) {
            spec.has_stdout = true;
            std::string val = line.substr(22);
            if (!val.empty() && val[0] == ' ') val.erase(0, 1);
            spec.expected_stdout += val + "\n";
        }
    }
    return spec;
}

}  // namespace

int main() {
    const std::string cppc_exe = CPPC_EXE_PATH;
    const fs::path cases_dir = CPPC_E2E_DIR;
    const fs::path tmp_dir = fs::temp_directory_path() / "cppc_e2e";
    fs::create_directories(tmp_dir);

    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(cases_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".cpp") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end(), [&](const fs::path& a, const fs::path& b) {
        return fs::relative(a, cases_dir).generic_string() <
               fs::relative(b, cases_dir).generic_string();
    });

    if (files.empty()) {
        std::cerr << "No E2E test cases found in " << cases_dir << "\n";
        return 1;
    }

    int passed = 0;
    int failed = 0;

    for (size_t idx = 0; idx < files.size(); ++idx) {
        const auto& f = files[idx];
        TestSpec spec = parse_spec(f);
        std::string name = fs::relative(f, cases_dir).generic_string();
        fs::path out_exe =
            tmp_dir / (std::to_string(idx) + "_" + f.stem().string() + ".exe");
        std::error_code ec;
        fs::remove(out_exe, ec);

        if (spec.expect_compile_error) {
            ProcResult comp = run_proc(cppc_exe, {f.string(), "-o", out_exe.string()});
            if (comp.exit_code == 0) {
                std::cerr << "[FAIL] " << name << ": expected compile error, but succeeded\n";
                ++failed;
            } else if (comp.err.find("error:") == std::string::npos) {
                std::cerr << "[FAIL] " << name << ": compile failed without 'error:' diagnostic\n";
                ++failed;
            } else {
                std::cout << "[PASS] " << name << " (compile error rejected)\n";
                ++passed;
            }
            continue;
        }

        const char* opt_flags[2] = {"-O0", "-O1"};
        bool all_ok = true;
        for (const char* opt : opt_flags) {
            std::string opt_tag = (std::string(opt) == "-O1") ? "_O1" : "_O0";
            fs::path opt_exe =
                tmp_dir / (std::to_string(idx) + "_" + f.stem().string() + opt_tag + ".exe");
            fs::remove(opt_exe, ec);
            ProcResult comp = run_proc(cppc_exe, {opt, f.string(), "-o", opt_exe.string()});
            if (comp.exit_code != 0) {
                std::cerr << "[FAIL] " << name << " (" << opt << "): compile failed:\n"
                          << comp.err << "\n";
                all_ok = false;
                break;
            }
            ProcResult run = run_proc(opt_exe.string(), {});
            fs::remove(opt_exe, ec);

            if (spec.has_exit && run.exit_code != spec.expected_exit) {
                std::cerr << "[FAIL] " << name << " (" << opt << "): expected exit "
                          << spec.expected_exit << ", got " << run.exit_code << "\n";
                all_ok = false;
                break;
            }
            if (spec.has_stdout && run.out != spec.expected_stdout) {
                std::cerr << "[FAIL] " << name << " (" << opt << "): stdout mismatch.\nExpected:\n"
                          << spec.expected_stdout << "Actual:\n"
                          << run.out << "\n";
                all_ok = false;
                break;
            }
        }
        if (all_ok) {
            std::cout << "[PASS] " << name << " (-O0, -O1)\n";
            ++passed;
        } else {
            ++failed;
        }
    }

    std::cout << "\nE2E Summary: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
