// Logging to a file beside the DLL and to the debugger.
//
// An internal tool has no console, and a crash usually takes the process with
// it, so the log is flushed on every line. That costs throughput and buys the
// only record of what the last frame was doing.
#pragma once

#include <string>

namespace ron::core {

enum class LogLevel { Debug, Info, Warn, Error };

// Opens the log file. Safe to call more than once; later calls are ignored.
void LogInit(const std::wstring& filePath);
void LogShutdown();

void LogWrite(LogLevel level, const std::string& message);
void LogFormat(LogLevel level, const char* format, ...);

// Formats a Win32 error code as "123 (The handle is invalid.)".
std::string FormatWin32Error(unsigned long error);

}  // namespace ron::core

#define RON_LOG_DEBUG(...) ::ron::core::LogFormat(::ron::core::LogLevel::Debug, __VA_ARGS__)
#define RON_LOG_INFO(...) ::ron::core::LogFormat(::ron::core::LogLevel::Info, __VA_ARGS__)
#define RON_LOG_WARN(...) ::ron::core::LogFormat(::ron::core::LogLevel::Warn, __VA_ARGS__)
#define RON_LOG_ERROR(...) ::ron::core::LogFormat(::ron::core::LogLevel::Error, __VA_ARGS__)
