/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace picostart {

inline HMODULE GetCurrentModuleHandle() {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&GetCurrentModuleHandle), &module);
    return module;
}

}  // namespace picostart
