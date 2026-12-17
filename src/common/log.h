// Plain-text log, off by default ([general] log_level). The file is opened, appended and
// closed on each line, so logging holds no handle and costs nothing while idle.
// Lines use wsprintfW formatting (%s is a wide string, %d, %u, %lu, %08lX; no floats).
#pragma once
#include <windows.h>

void LogSetLevel(int level);   // LOG_OFF, LOG_ERROR or LOG_DEBUG from settings.h
int LogGetLevel();
void LogError(const wchar_t* fmt, ...);
void LogDebug(const wchar_t* fmt, ...);
