// Start with Windows: the "Pico" value (Picod.exe) under HKCU\Software\Microsoft\Windows\CurrentVersion\Run.
#pragma once

// Adds or removes the Run value. Writes only when the stored value differs. True on success.
bool StartupApply(bool enable);

bool StartupIsRegistered();
