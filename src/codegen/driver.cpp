#include "codegen/driver.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace cppc {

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

}  // namespace

DriverResult Driver::run_process(const std::string& exe_path,
                                 const std::vector<std::string>& args,
                                 std::string* std_out, std::string* std_err) {
    DriverResult res;

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE out_read = nullptr, out_write = nullptr;
    HANDLE err_read = nullptr, err_write = nullptr;

    if (std_out && !CreatePipe(&out_read, &out_write, &sa, 0)) {
        return res;
    }
    if (std_err && !CreatePipe(&err_read, &err_write, &sa, 0)) {
        if (out_read) CloseHandle(out_read);
        if (out_write) CloseHandle(out_write);
        return res;
    }
    if (out_read) SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    if (err_read) SetHandleInformation(err_read, HANDLE_FLAG_INHERIT, 0);

    std::ostringstream cmd;
    cmd << quote_win_arg(exe_path);
    for (const auto& a : args) {
        cmd << " " << quote_win_arg(a);
    }
    std::string cmd_str = cmd.str();

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = out_write ? out_write : GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = err_write ? err_write : GetStdHandle(STD_ERROR_HANDLE);

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessA(nullptr, cmd_str.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr,
                             &si, &pi);

    if (out_write) CloseHandle(out_write);
    if (err_write) CloseHandle(err_write);

    if (!ok) {
        if (out_read) CloseHandle(out_read);
        if (err_read) CloseHandle(err_read);
        if (std_err) {
            *std_err = "Failed to launch process: " + exe_path;
        }
        return res;
    }

    if (std_out && out_read) {
        *std_out = read_pipe(out_read);
    }
    if (std_err && err_read) {
        *std_err = read_pipe(err_read);
    }
    if (out_read) CloseHandle(out_read);
    if (err_read) CloseHandle(err_read);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    res.exit_code = static_cast<int>(exit_code);
    if (std_err) {
        res.std_err = *std_err;
    }
    return res;
}

DriverResult Driver::assemble_and_link(const std::string& asm_text, const std::string& output_path,
                                       bool emit_obj_only, std::string* error_msg) {
    namespace fs = std::filesystem;
    DWORD pid = GetCurrentProcessId();
    static unsigned long seq = 0;
    ++seq;

    fs::path tmp_dir = fs::temp_directory_path();
    fs::path asm_path =
        tmp_dir / ("cppc_" + std::to_string(pid) + "_" + std::to_string(seq) + ".s");
    {
        std::ofstream out(asm_path, std::ios::binary);
        if (!out) {
            if (error_msg) *error_msg = "Failed to write temporary assembly file: " + asm_path.string();
            return DriverResult{1, ""};
        }
        out << asm_text;
    }

    std::string gcc_out, gcc_err;
    DriverResult res;
    if (emit_obj_only) {
        res = run_process("gcc", {"-x", "assembler", "-c", asm_path.string(), "-o", output_path},
                          &gcc_out, &gcc_err);
    } else {
        std::string rt_path = CPPC_RUNTIME_C_PATH;
        {
            char exe_buf[MAX_PATH];
            DWORD len = GetModuleFileNameA(nullptr, exe_buf, MAX_PATH);
            std::error_code rt_ec;
            if (len > 0 && len < MAX_PATH) {
                fs::path rel_rt = fs::path(exe_buf).parent_path() / "runtime" / "cppc_rt.c";
                if (fs::exists(rel_rt, rt_ec) && fs::is_regular_file(rel_rt, rt_ec)) {
                    rt_path = rel_rt.string();
                }
            }
        }
        res = run_process("gcc",
                          {"-x", "assembler", asm_path.string(), "-x", "c", rt_path, "-o",
                           output_path},
                          &gcc_out, &gcc_err);
    }

    std::error_code ec;
    fs::remove(asm_path, ec);

    if (res.exit_code != 0 && error_msg) {
        *error_msg = gcc_err.empty() ? gcc_out : gcc_err;
    }
    return res;
}

}  // namespace cppc
