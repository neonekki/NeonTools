/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#pragma once

#include <string>
#include <vector>

namespace picostart {

struct WebShortcut {
    std::wstring prefix;
    std::wstring name;
    std::wstring url;
};

enum class CustomCommandShell { Cmd, PowerShell, PowerShell7, Custom };

struct CustomCommand {
    std::wstring name;
    std::wstring icon;
    std::wstring command;
    std::wstring shellExecutable;
    std::wstring shellArguments = L"-c {command}";
    CustomCommandShell shell = CustomCommandShell::Cmd;
    bool hideTerminal = false;
};

struct CustomConversion {
    std::wstring fromUnit;
    std::wstring toUnit;
    std::wstring formula;
    std::wstring category;
    bool reciprocal = false;
};

// Defaults match the upstream mod's sensible fresh-install values.
struct Settings {
    std::wstring defaultSearchUrl = L"https://duckduckgo.com/?q={q}";
    std::vector<WebShortcut> webShortcuts;
    std::vector<CustomCommand> customCommands;
    std::vector<CustomConversion> unitConversions;
    std::vector<std::wstring> excludedPaths;
    int searchDebounceMs = 0;
    int menuWidth = 660;
    int menuHeight = 660;
    std::wstring textColor = L"auto";
    int textScale = 100;
    bool showKeyHints = true;
    bool filterNoisyPaths = true;
    bool learnFavorites = true;
    bool hideFilesPanel = false;
    bool useCustomMenuSize = false;
    bool filePreview = true;
    bool animatePreview = true;
    bool onlineCards = false;
    bool recordRunHistory = false;
    // Jet black theme (PicoStart); not copied from Start Menu Styler.
    bool jetBlackTheme = true;
    unsigned hotkeyModifiers = 0x0001;  // MOD_ALT
    unsigned hotkeyVk = 0x20;           // VK_SPACE (Alt+Space); Win+S also registered
};

Settings Defaults();
bool Validate(Settings& s, std::wstring* error);
std::wstring ConfigDirectory();  // %APPDATA%\PicoStart
std::wstring ConfigPath();       // ...\config.json

bool LoadSettings(Settings& out, std::wstring* error = nullptr);
bool SaveSettings(const Settings& in, std::wstring* error = nullptr);

}  // namespace picostart
