// File system locations. Known folders come from SHGetKnownFolderPath, so OneDrive and
// folder redirection are respected. Nothing is hardcoded to C:\Users.
#pragma once
#include <windows.h>

// Computes all paths once. settingsOverride (may be null) replaces
// %APPDATA%\PicoShot\settings.ini; the log then lives next to it. Returns false if
// the AppData folder cannot be resolved.
bool PathsInit(const wchar_t* settingsOverride);

const wchar_t* PathExeDir();        // folder of the running exe, no trailing backslash
const wchar_t* PathSettingsDir();   // folder holding settings.ini
const wchar_t* PathSettingsFile();  // settings.ini
const wchar_t* PathLogFile();       // picoshot.log next to settings.ini
const wchar_t* PathStateFile();     // state.ini next to settings.ini: what PicoShot remembers
                                    // between captures (last mode). Not a setting.
bool PathSettingsOverridden();

// Expands %PICTURES% (the Pictures known folder) and environment variables.
bool PathExpandFolder(const wchar_t* in, wchar_t* out, int cch);

// Creates a folder and its parents. True if it exists afterwards.
bool PathEnsureDir(const wchar_t* dir);
