#include "Log.h"

#include <cstdarg>
#include <cstdio>
#include <mutex>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace ron::core {
namespace {

std::mutex g_mutex;
FILE* g_file = nullptr;

const char* LevelName(LogLevel level) {
    switch (level) {
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info: return "INFO ";
        case LogLevel::Warn: return "WARN ";
        case LogLevel::Error: return "ERROR";
    }
    return "?????";
}

}  // namespace

void LogInit(const std::wstring& filePath) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file != nullptr) return;
    if (_wfopen_s(&g_file, filePath.c_str(), L"w") != 0) g_file = nullptr;
}

void LogShutdown() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file != nullptr) {
        std::fclose(g_file);
        g_file = nullptr;
    }
}

void LogWrite(LogLevel level, const std::string& message) {
    SYSTEMTIME now{};
    GetLocalTime(&now);

    char line[2048];
    const int written =
        std::snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] %s %s\n", now.wHour, now.wMinute,
                      now.wSecond, now.wMilliseconds, LevelName(level), message.c_str());
    if (written <= 0) return;

    std::lock_guard<std::mutex> lock(g_mutex);
    OutputDebugStringA(line);
    if (g_file != nullptr) {
        std::fputs(line, g_file);
        std::fflush(g_file);
    }
}

void LogFormat(LogLevel level, const char* format, ...) {
    char buffer[1792];
    va_list args;
    va_start(args, format);
    const int written = std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    if (written < 0) return;
    LogWrite(level, buffer);
}

std::string FormatWin32Error(unsigned long error) {
    char* text = nullptr;
    const DWORD length = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), reinterpret_cast<LPSTR>(&text), 0,
        nullptr);

    std::string message = std::to_string(error);
    if (length != 0 && text != nullptr) {
        std::string detail(text, length);
        while (!detail.empty() && (detail.back() == '\n' || detail.back() == '\r')) detail.pop_back();
        message += " (" + detail + ")";
    }
    if (text != nullptr) LocalFree(text);
    return message;
}

}  // namespace ron::core
