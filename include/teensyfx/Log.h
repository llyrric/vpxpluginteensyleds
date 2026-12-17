// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - logging indirection, so the core library does not depend on VPX
// (the plugin routes it to the VPX log, the CLI tool to the console).
#pragma once

#include <functional>
#include <string>

namespace teensyfx {

enum class LogLevel { Debug, Info, Warn, Error };

using LogSink = std::function<void(LogLevel, const std::string&)>;

void SetLogSink(LogSink sink);
void Log(LogLevel level, const std::string& message);

inline void LogDebug(const std::string& m) { Log(LogLevel::Debug, m); }
inline void LogInfo(const std::string& m) { Log(LogLevel::Info, m); }
inline void LogWarn(const std::string& m) { Log(LogLevel::Warn, m); }
inline void LogError(const std::string& m) { Log(LogLevel::Error, m); }

} // namespace teensyfx
