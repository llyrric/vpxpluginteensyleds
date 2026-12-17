// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Log.h"

#include <cstdio>
#include <mutex>

namespace teensyfx {

static std::mutex g_logMutex;
static LogSink g_sink;

void SetLogSink(LogSink sink)
{
   std::lock_guard lock(g_logMutex);
   g_sink = std::move(sink);
}

void Log(LogLevel level, const std::string& message)
{
   std::lock_guard lock(g_logMutex);
   if (g_sink)
   {
      g_sink(level, message);
      return;
   }
   static const char* names[] = { "debug", "info", "warn", "error" };
   std::fprintf(level >= LogLevel::Warn ? stderr : stdout, "[%s] %s\n", names[static_cast<int>(level)], message.c_str());
}

} // namespace teensyfx
