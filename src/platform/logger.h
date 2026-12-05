/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#pragma once

namespace picostart {

enum class LogLevel { Error = 0, Warn = 1, Info = 2, Debug = 3 };

void SetLogLevel(LogLevel level);
LogLevel GetLogLevel();

// Level-based logger. Writes to %APPDATA%\PicoStart\picostart.log and OutputDebugStringW.
void Log(LogLevel level, const wchar_t* fmt, ...);

}  // namespace picostart
