// Start with Windows: the "NeonTools" value (NeonTools.exe) under HKCU\Software\Microsoft\Windows\CurrentVersion\Run,
// or setup's HKLM value of the same name, which replaces it.
#pragma once

// Adds or removes the Run value. Writes only when the stored value differs. True on success.
bool StartupApply(bool enable);

bool StartupIsRegistered();
