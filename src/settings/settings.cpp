/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#include "settings/settings.h"

#include "platform/logger.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace picostart {
namespace {

std::wstring NarrowToWide(const std::string& s) {
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string WideToNarrow(const std::wstring& s) {
    if (s.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

void EscapeJson(std::ostringstream& o, const std::wstring& w) {
    const std::string s = WideToNarrow(w);
    o << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"':
                o << "\\\"";
                break;
            case '\\':
                o << "\\\\";
                break;
            case '\n':
                o << "\\n";
                break;
            case '\r':
                o << "\\r";
                break;
            case '\t':
                o << "\\t";
                break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    o << buf;
                } else {
                    o << c;
                }
        }
    }
    o << '"';
}

bool ReadFileUtf8(const std::wstring& path, std::string* out) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    *out = ss.str();
    if (out->size() >= 3 && static_cast<unsigned char>((*out)[0]) == 0xEF &&
        static_cast<unsigned char>((*out)[1]) == 0xBB && static_cast<unsigned char>((*out)[2]) == 0xBF) {
        out->erase(0, 3);
    }
    return true;
}

bool WriteFileUtf8(const std::wstring& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(out);
}

// Minimal field extractors for our own config (not a full JSON parser).
bool FindBool(const std::string& json, const char* key, bool* value) {
    const std::string needle = std::string("\"") + key + "\"";
    auto at = json.find(needle);
    if (at == std::string::npos)
        return false;
    at = json.find(':', at + needle.size());
    if (at == std::string::npos)
        return false;
    at = json.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string::npos)
        return false;
    if (json.compare(at, 4, "true") == 0) {
        *value = true;
        return true;
    }
    if (json.compare(at, 5, "false") == 0) {
        *value = false;
        return true;
    }
    return false;
}

bool FindInt(const std::string& json, const char* key, int* value) {
    const std::string needle = std::string("\"") + key + "\"";
    auto at = json.find(needle);
    if (at == std::string::npos)
        return false;
    at = json.find(':', at + needle.size());
    if (at == std::string::npos)
        return false;
    at = json.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string::npos)
        return false;
    char* end = nullptr;
    long v = strtol(json.c_str() + at, &end, 10);
    if (end == json.c_str() + at)
        return false;
    *value = static_cast<int>(v);
    return true;
}

bool FindString(const std::string& json, const char* key, std::wstring* value) {
    const std::string needle = std::string("\"") + key + "\"";
    auto at = json.find(needle);
    if (at == std::string::npos)
        return false;
    at = json.find(':', at + needle.size());
    if (at == std::string::npos)
        return false;
    at = json.find('"', at + 1);
    if (at == std::string::npos)
        return false;
    ++at;
    std::string raw;
    for (size_t i = at; i < json.size(); ++i) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            raw.push_back(json[i + 1]);
            ++i;
            continue;
        }
        if (json[i] == '"')
            break;
        raw.push_back(json[i]);
    }
    *value = NarrowToWide(raw);
    return true;
}

}  // namespace

Settings Defaults() {
    Settings s;
    s.webShortcuts = {
        {L"yt", L"YouTube", L"https://www.youtube.com/results?search_query={q}"},
        {L"gh", L"GitHub", L"https://github.com/search?q={q}"},
        {L"w", L"Wikipedia", L"https://en.wikipedia.org/wiki/Special:Search?search={q}"},
        {L"r", L"Reddit", L"https://www.reddit.com/search/?q={q}"},
    };
    s.excludedPaths = {
        L"\\node_modules\\",
        L"\\.git\\",
        L"\\.gradle\\",
        L"\\appdata\\local\\temp\\",
        L"\\appdata\\local\\packages\\",
        L"\\__pycache__\\",
        L"\\.venv\\",
        L"\\site-packages\\",
        L"\\.cache\\",
        L"\\build\\intermediates\\",
        L"\\obj\\debug\\",
        L"\\obj\\release\\",
        L"\\windows\\winsxs\\",
        L"\\windows\\servicing\\",
    };
    return s;
}

bool Validate(Settings& s, std::wstring* error) {
    auto fail = [&](const wchar_t* msg) {
        if (error)
            *error = msg;
        return false;
    };
    s.searchDebounceMs = std::clamp(s.searchDebounceMs, 0, 1000);
    s.menuWidth = std::clamp(s.menuWidth, 320, 3840);
    s.menuHeight = std::clamp(s.menuHeight, 240, 2160);
    s.textScale = std::clamp(s.textScale ? s.textScale : 100, 80, 150);
    if (s.defaultSearchUrl.find(L"{q}") == std::wstring::npos)
        return fail(L"defaultSearchUrl must contain {q}");
    if (s.hotkeyVk == 0 || s.hotkeyVk == 0x7B)  // F12 reserved
        return fail(L"invalid hotkeyVk");
    return true;
}

std::wstring ConfigDirectory() {
    wchar_t appData[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) || !appData[0])
        return {};
    return std::wstring(appData) + L"\\PicoStart";
}

std::wstring ConfigPath() {
    return ConfigDirectory() + L"\\config.json";
}

bool LoadSettings(Settings& out, std::wstring* error) {
    out = Defaults();
    const std::wstring path = ConfigPath();
    std::string json;
    if (!ReadFileUtf8(path, &json)) {
        CreateDirectoryW(ConfigDirectory().c_str(), nullptr);
        SaveSettings(out, error);
        Log(LogLevel::Info, L"settings: wrote defaults to %ls", path.c_str());
        return true;
    }
    FindBool(json, "filterNoisyPaths", &out.filterNoisyPaths);
    FindBool(json, "learnFavorites", &out.learnFavorites);
    FindBool(json, "hideFilesPanel", &out.hideFilesPanel);
    FindBool(json, "filePreview", &out.filePreview);
    FindBool(json, "animatePreview", &out.animatePreview);
    FindBool(json, "onlineCards", &out.onlineCards);
    FindBool(json, "recordRunHistory", &out.recordRunHistory);
    FindBool(json, "jetBlackTheme", &out.jetBlackTheme);
    FindBool(json, "useCustomMenuSize", &out.useCustomMenuSize);
    FindBool(json, "showKeyHints", &out.showKeyHints);
    FindInt(json, "searchDebounceMs", &out.searchDebounceMs);
    FindInt(json, "menuWidth", &out.menuWidth);
    FindInt(json, "menuHeight", &out.menuHeight);
    FindInt(json, "textScale", &out.textScale);
    int mods = static_cast<int>(out.hotkeyModifiers), vk = static_cast<int>(out.hotkeyVk);
    FindInt(json, "hotkeyModifiers", &mods);
    FindInt(json, "hotkeyVk", &vk);
    out.hotkeyModifiers = static_cast<unsigned>(mods);
    out.hotkeyVk = static_cast<unsigned>(vk);
    FindString(json, "defaultSearchUrl", &out.defaultSearchUrl);
    FindString(json, "textColor", &out.textColor);
    if (!Validate(out, error))
        return false;
    Log(LogLevel::Info, L"settings: loaded %ls", path.c_str());
    return true;
}

bool SaveSettings(const Settings& in, std::wstring* error) {
    Settings s = in;
    if (!Validate(s, error))
        return false;
    CreateDirectoryW(ConfigDirectory().c_str(), nullptr);
    std::ostringstream o;
    o << "{\n";
    o << "  \"jetBlackTheme\": " << (s.jetBlackTheme ? "true" : "false") << ",\n";
    o << "  \"learnFavorites\": " << (s.learnFavorites ? "true" : "false") << ",\n";
    o << "  \"filterNoisyPaths\": " << (s.filterNoisyPaths ? "true" : "false") << ",\n";
    o << "  \"hideFilesPanel\": " << (s.hideFilesPanel ? "true" : "false") << ",\n";
    o << "  \"filePreview\": " << (s.filePreview ? "true" : "false") << ",\n";
    o << "  \"animatePreview\": " << (s.animatePreview ? "true" : "false") << ",\n";
    o << "  \"onlineCards\": " << (s.onlineCards ? "true" : "false") << ",\n";
    o << "  \"recordRunHistory\": " << (s.recordRunHistory ? "true" : "false") << ",\n";
    o << "  \"useCustomMenuSize\": " << (s.useCustomMenuSize ? "true" : "false") << ",\n";
    o << "  \"showKeyHints\": " << (s.showKeyHints ? "true" : "false") << ",\n";
    o << "  \"searchDebounceMs\": " << s.searchDebounceMs << ",\n";
    o << "  \"menuWidth\": " << s.menuWidth << ",\n";
    o << "  \"menuHeight\": " << s.menuHeight << ",\n";
    o << "  \"textScale\": " << s.textScale << ",\n";
    o << "  \"hotkeyModifiers\": " << s.hotkeyModifiers << ",\n";
    o << "  \"hotkeyVk\": " << s.hotkeyVk << ",\n";
    o << "  \"textColor\": ";
    EscapeJson(o, s.textColor);
    o << ",\n  \"defaultSearchUrl\": ";
    EscapeJson(o, s.defaultSearchUrl);
    o << "\n}\n";
    if (!WriteFileUtf8(ConfigPath(), o.str())) {
        if (error)
            *error = L"could not write config.json";
        return false;
    }
    return true;
}

}  // namespace picostart
