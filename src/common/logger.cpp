#include "common/logger.h"
#include "common/vfs_types.h"

#include <cstdarg>
#include <cstdio>
#include <dbghelp.h>
#include <filesystem>
#include <mutex>
#include <shlobj.h>
#include <vector>

#pragma comment(lib, "dbghelp.lib")

namespace koma {

namespace {

std::mutex g_log_mutex;
FILE* g_log_file = nullptr;
std::wstring g_log_dir;
std::wstring g_log_path;
std::wstring g_app_tag = L"KomaView";

const char* LevelToString(LogLevel lv) {
    switch (lv) {
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO ";
        case LogLevel::Warn:  return "WARN ";
        case LogLevel::Error: return "ERROR";
        case LogLevel::Fatal: return "FATAL";
    }
    return "INFO ";
}

std::wstring ResolveLogDir() {
    wchar_t exe_path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
        std::filesystem::path dir = std::filesystem::path(exe_path).parent_path() / L"logs";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (!ec) {
            // Test writability
            auto test_file = dir / L".write_test";
            FILE* f = _wfopen(test_file.c_str(), L"wb");
            if (f) {
                fclose(f);
                std::filesystem::remove(test_file, ec);
                return dir.wstring();
            }
        }
    }

    PWSTR local_app = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app)) && local_app) {
        std::filesystem::path dir = std::filesystem::path(local_app) / L"KomaView" / L"logs";
        CoTaskMemFree(local_app);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir.wstring();
    }
    return L".";
}

LONG WINAPI KomaUnhandledExceptionFilter(EXCEPTION_POINTERS* ep) {
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;

    Logger::LogFormat(LogLevel::Fatal, "CRASH",
                      "Unhandled exception! Code=0x%08lX Address=%p Thread=%lu",
                      code, addr, GetCurrentThreadId());

    // Write MiniDump for post-mortem debugging
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t dump_name[128]{};
    swprintf_s(dump_name, L"%s_crash_%04u%02u%02u_%02u%02u%02u.dmp",
               g_app_tag.c_str(), st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring dump_path = (std::filesystem::path(g_log_dir) / dump_name).wstring();

    HANDLE hFile = CreateFileW(dump_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = GetCurrentThreadId();
        mei.ExceptionPointers = ep;
        mei.ClientPointers = FALSE;
        BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), hFile,
                                    MiniDumpWithIndirectlyReferencedMemory, &mei, nullptr, nullptr);
        CloseHandle(hFile);
        Logger::LogFormat(LogLevel::Fatal, "CRASH", "MiniDump %s: %s",
                          ok ? "written" : "failed", WideToUtf8(dump_path).c_str());
    }

    Logger::Shutdown();
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

void Logger::Initialize(const std::wstring& app_tag) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file) return;

    g_app_tag = app_tag;
    g_log_dir = ResolveLogDir();
    g_log_path = (std::filesystem::path(g_log_dir) / (app_tag + L".log")).wstring();

    // Rotate previous log if > 5 MB
    std::error_code ec;
    if (std::filesystem::exists(g_log_path, ec) && std::filesystem::file_size(g_log_path, ec) > 5 * 1024 * 1024) {
        std::wstring backup = (std::filesystem::path(g_log_dir) / (app_tag + L".prev.log")).wstring();
        std::filesystem::rename(g_log_path, backup, ec);
    }

    g_log_file = _wfopen(g_log_path.c_str(), L"ab");
    SetUnhandledExceptionFilter(KomaUnhandledExceptionFilter);

    if (g_log_file) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        fprintf(g_log_file, "\n========== %s session started %04u-%02u-%02u %02u:%02u:%02u (PID=%lu) ==========\n",
                WideToUtf8(app_tag).c_str(), st.wYear, st.wMonth, st.wDay,
                st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId());
        fflush(g_log_file);
    }
}

void Logger::Shutdown() {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file) {
        fflush(g_log_file);
        fclose(g_log_file);
        g_log_file = nullptr;
    }
}

void Logger::Log(LogLevel level, const char* tag, const std::string& msg) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    DWORD tid = GetCurrentThreadId();

    char prefix[96]{};
    snprintf(prefix, sizeof(prefix), "[%02u:%02u:%02u.%03u][%s][T:%lu][%s] ",
             st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
             LevelToString(level), tid, tag ? tag : "GEN");

    std::string line = std::string(prefix) + msg + "\n";

    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file) {
        fwrite(line.data(), 1, line.size(), g_log_file);
        fflush(g_log_file); // Flush immediately so crash logs are never lost
    }
    OutputDebugStringA(line.c_str());
}

void Logger::LogFormat(LogLevel level, const char* tag, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    va_list args_copy;
    va_copy(args_copy, args);
    int needed = vsnprintf(nullptr, 0, fmt, args);
    va_end(args);

    if (needed < 0) {
        va_end(args_copy);
        return;
    }
    std::string buf(static_cast<size_t>(needed), '\0');
    vsnprintf(buf.data(), buf.size() + 1, fmt, args_copy);
    va_end(args_copy);
    Log(level, tag, buf);
}

std::wstring Logger::GetLogFilePath() {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    return g_log_path;
}

std::wstring Logger::GetLogDirectory() {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    return g_log_dir;
}

} // namespace koma
