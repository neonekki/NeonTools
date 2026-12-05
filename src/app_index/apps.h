/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#pragma once

#include "app_index/winsettings.h"
#include "everything/everything_ipc.h"
#include "platform/logger.h"
#include "settings/settings.h"

#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace apps {

namespace detail {
struct PidlDeleter {
    void operator()(ITEMIDLIST* p) const noexcept {
        if (p)
            CoTaskMemFree(p);
    }
};
}  // namespace detail

using UniquePidl = std::unique_ptr<ITEMIDLIST, detail::PidlDeleter>;

struct App {
    std::wstring name;
    std::wstring nameLower;
    std::wstring targetPath;
    std::wstring targetPathLower;
    std::wstring shortcutPath;
    std::wstring linkTarget;
    std::wstring exeNameLower;
    std::wstring acronym;
    std::vector<std::wstring> words;
    std::vector<std::wstring> aliases;
    UniquePidl pidl;
    bool isSetting = false;
    std::wstring area;
    std::wstring areaLower;
    std::wstring settingArguments;
};

struct Match {
    const App* app = nullptr;
    int score = 0;
    int rank = 0;
};

using UsageCounts = std::unordered_map<std::wstring, int>;

constexpr size_t kUsageKept = 300;
constexpr int kUsageCap = 1000;

inline int UsageCount(const UsageCounts* usage, const std::wstring& key) {
    if (!usage)
        return 0;
    auto found = usage->find(key);
    return found == usage->end() ? 0 : std::clamp(found->second, 0, kUsageCap);
}

inline void RecordUsage(UsageCounts* usage, const std::wstring& key) {
    if (usage)
        (*usage)[key] = std::min(UsageCount(usage, key) + 1, kUsageCap);
}

inline int UsageBonus(const UsageCounts* usage, const std::wstring& nameLower) {
    const int count = UsageCount(usage, nameLower);
    return count ? std::min(9, static_cast<int>(std::lround(3.0 * std::log2(1.0 + count)))) : 0;
}

inline int MatchTier(int score) {
    return score < 10 ? 0 : score < 30 ? 1 : score < 80 ? 2 : score < 120 ? 3 : 4;
}

inline std::wstring ToLower(std::wstring s) {
    return searchtext::Lower(std::move(s));
}

inline void MergeUsage(UsageCounts& usage, std::wstring name, int count) {
    if (count <= 0 || name.empty())
        return;
    auto& saved = usage[ToLower(std::move(name))];
    saved = std::min(kUsageCap, saved + std::min(count, kUsageCap));
}

inline std::wstring UsagePath() {
    return picostart::ConfigDirectory() + L"\\app_usage.txt";
}

inline UsageCounts LoadUsage() {
    UsageCounts usage;
    std::ifstream in(UsagePath(), std::ios::binary);
    if (!in)
        return usage;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty())
            continue;
        const auto tab = line.find('\t');
        if (tab == std::string::npos)
            continue;
        int count = 0;
        try {
            count = std::stoi(line.substr(0, tab));
        } catch (...) {
            continue;
        }
        std::wstring name;
        name.reserve(line.size() - tab);
        for (size_t i = tab + 1; i < line.size(); ++i)
            name.push_back(static_cast<unsigned char>(line[i]));
        MergeUsage(usage, std::move(name), count);
    }
    return usage;
}

inline void SaveUsage(const UsageCounts& usage) {
    CreateDirectoryW(picostart::ConfigDirectory().c_str(), nullptr);
    std::vector<std::pair<int, std::wstring>> sorted;
    for (const auto& [name, count] : usage) {
        if (count > 0 && !name.empty())
            sorted.emplace_back(std::min(count, kUsageCap), name);
    }
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    if (sorted.size() > kUsageKept)
        sorted.resize(kUsageKept);
    std::ofstream out(UsagePath(), std::ios::binary | std::ios::trunc);
    if (!out)
        return;
    for (const auto& [count, name] : sorted) {
        out << count << '\t';
        for (wchar_t c : name) {
            if (c < 128)
                out.put(static_cast<char>(c));
            else {
                char buf[8];
                const int n = WideCharToMultiByte(CP_UTF8, 0, &c, 1, buf, 8, nullptr, nullptr);
                if (n > 0)
                    out.write(buf, n);
            }
        }
        out.put('\n');
    }
}

inline bool FixedLocalPath(const std::wstring& path) {
    if (path.size() < 3 || path[1] != L':' || path[2] != L'\\')
        return false;
    const wchar_t root[] = {path[0], L':', L'\\', 0};
    return GetDriveTypeW(root) == DRIVE_FIXED;
}

inline bool LocalTargetExists(const std::wstring& path) {
    return FixedLocalPath(path) && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

inline bool IsShellShortcut(std::wstring_view path) {
    return path.size() >= 4 &&
           (path.ends_with(L".lnk") || path.ends_with(L".LNK"));
}

inline std::wstring ResolveLnkTarget(const std::wstring& lnkPath) {
    if (!IsShellShortcut(lnkPath))
        return {};
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || !link)
        return {};
    IPersistFile* file = nullptr;
    std::wstring target;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file))) && file) {
        if (SUCCEEDED(file->Load(lnkPath.c_str(), STGM_READ))) {
            wchar_t path[MAX_PATH]{};
            WIN32_FIND_DATAW fd{};
            if (SUCCEEDED(link->GetPath(path, MAX_PATH, &fd, SLGP_UNCPRIORITY)) && path[0])
                target = path;
        }
        file->Release();
    }
    link->Release();
    return target;
}

inline std::wstring ResolveAppParsingPath(const std::wstring& parse) {
    return parse;
}

inline std::wstring ExtractExeName(const std::wstring& path) {
    if (path.empty())
        return {};
    std::wstring p = path;
    const auto q = p.find(L' ');
    if (p.front() == L'"') {
        const auto end = p.find(L'"', 1);
        if (end != std::wstring::npos)
            p = p.substr(1, end - 1);
    } else if (q != std::wstring::npos) {
        p = p.substr(0, q);
    }
    const auto slash = p.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? p : p.substr(slash + 1);
    const auto dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos)
        name.resize(dot);
    return ToLower(std::move(name));
}

inline void PopulateAppAliases(App& a) {
    if (a.exeNameLower.empty()) {
        if (a.nameLower == L"command prompt")
            a.exeNameLower = L"cmd";
        else if (a.nameLower.find(L"powershell") != std::wstring::npos)
            a.exeNameLower = L"powershell";
        else if (a.nameLower == L"terminal" || a.nameLower == L"windows terminal")
            a.exeNameLower = L"wt";
        else if (a.nameLower == L"task manager")
            a.exeNameLower = L"taskmgr";
        else if (a.nameLower == L"registry editor")
            a.exeNameLower = L"regedit";
        else if (a.nameLower == L"calculator")
            a.exeNameLower = L"calc";
        else if (a.nameLower == L"control panel")
            a.exeNameLower = L"control";
        else if (a.nameLower == L"file explorer")
            a.exeNameLower = L"explorer";
        else if (a.nameLower == L"notepad")
            a.exeNameLower = L"notepad";
        else if (a.nameLower == L"paint")
            a.exeNameLower = L"mspaint";
    }
    if (!a.exeNameLower.empty() && a.exeNameLower != a.nameLower)
        a.aliases.push_back(a.exeNameLower);
    if (a.exeNameLower == L"cmd" || a.nameLower == L"command prompt")
        a.aliases.insert(a.aliases.end(), {L"cmd", L"command", L"prompt"});
    else if (a.exeNameLower == L"calc" || a.nameLower == L"calculator")
        a.aliases.insert(a.aliases.end(), {L"calc", L"calculator", L"math"});
    else if (a.nameLower == L"settings")
        a.aliases.insert(a.aliases.end(), {L"settings", L"control", L"preferences"});
}

inline void SplitAltNames(std::vector<std::wstring>& aliases, const wchar_t* alt) {
    if (!alt || !alt[0])
        return;
    std::wstring cur;
    for (const wchar_t* p = alt; ; ++p) {
        if (*p == L';' || *p == L'\0') {
            while (!cur.empty() && (cur.front() == L' ' || cur.front() == L'\t'))
                cur.erase(cur.begin());
            while (!cur.empty() && (cur.back() == L' ' || cur.back() == L'\t'))
                cur.pop_back();
            if (!cur.empty())
                aliases.push_back(ToLower(cur));
            cur.clear();
            if (!*p)
                break;
        } else {
            cur.push_back(*p);
        }
    }
}

inline int DamerauLevenshteinDistance(const std::wstring& s1, const std::wstring& s2, int maxDist = 2) {
    int len1 = static_cast<int>(s1.size());
    int len2 = static_cast<int>(s2.size());
    if (std::abs(len1 - len2) > maxDist)
        return maxDist + 1;
    if (len1 == 0)
        return len2;
    if (len2 == 0)
        return len1;
    constexpr int kMaxDim = 40;
    if (len1 >= kMaxDim || len2 >= kMaxDim)
        return maxDist + 1;
    int d[kMaxDim + 1][kMaxDim + 1];
    for (int i = 0; i <= len1; ++i)
        d[i][0] = i;
    for (int j = 0; j <= len2; ++j)
        d[0][j] = j;
    for (int i = 1; i <= len1; ++i) {
        int rowMin = 999;
        for (int j = 1; j <= len2; ++j) {
            int cost = (s1[i - 1] == s2[j - 1]) ? 0 : 1;
            d[i][j] = std::min({d[i - 1][j] + 1, d[i][j - 1] + 1, d[i - 1][j - 1] + cost});
            if (i > 1 && j > 1 && s1[i - 1] == s2[j - 2] && s1[i - 2] == s2[j - 1])
                d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 1);
            if (d[i][j] < rowMin)
                rowMin = d[i][j];
        }
        if (rowMin > maxDist)
            return maxDist + 1;
    }
    return d[len1][len2];
}

inline int ScoreApp(const App& app, const std::wstring& q) {
    if (q.empty())
        return -1;
    int s = -1;
    if (app.nameLower == q)
        s = 0;
    else if (!app.exeNameLower.empty() && app.exeNameLower == q)
        s = 2;
    else {
        for (const auto& al : app.aliases) {
            if (al == q) {
                s = app.isSetting ? 25 : 4;
                break;
            }
        }
    }
    if (s < 0 || (app.isSetting && s == 25)) {
        if (app.nameLower.starts_with(q))
            s = 10;
        else if (!app.exeNameLower.empty() && app.exeNameLower.starts_with(q))
            s = 15;
        else {
            for (const auto& w : app.words) {
                if (w.starts_with(q)) {
                    s = 20;
                    break;
                }
            }
            if (s < 0) {
                for (const auto& al : app.aliases) {
                    if (al.starts_with(q)) {
                        s = app.isSetting ? 29 : 25;
                        break;
                    }
                }
            }
        }
    }
    if (s < 0) {
        if (!app.acronym.empty() && app.acronym == q)
            s = 30;
        else {
            size_t namePos = app.nameLower.find(q);
            if (namePos != std::wstring::npos)
                s = 40 + static_cast<int>(std::min<size_t>(namePos, 20));
            else if (!app.targetPathLower.empty() && app.targetPathLower.find(q) != std::wstring::npos)
                s = 60;
            else {
                for (const auto& al : app.aliases) {
                    if (al.find(q) != std::wstring::npos) {
                        s = 70;
                        break;
                    }
                }
            }
        }
    }
    if (s < 0 && !app.areaLower.empty() && app.areaLower.find(q) != std::wstring::npos)
        s = 85;
    if (s < 0 && app.nameLower.size() >= 3 && q.size() >= 3) {
        const int dist = DamerauLevenshteinDistance(app.nameLower, q);
        if (dist <= 2)
            s = 100 + dist;
    }
    return s;
}

inline bool SameResult(const App& a, const App& b) {
    return a.nameLower == b.nameLower;
}

inline std::vector<Match> MatchCatalog(const std::vector<App>& catalog, const std::wstring& query, size_t limit,
                                       const UsageCounts* usage) {
    if (query.empty())
        return {};
    const auto q = ToLower(query);
    std::vector<Match> hits;
    for (const auto& app : catalog) {
        const int score = ScoreApp(app, q);
        if (score >= 0)
            hits.push_back({&app, score, score - UsageBonus(usage, app.nameLower)});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Match& a, const Match& b) {
        if (a.score != b.score && MatchTier(a.score) != MatchTier(b.score))
            return a.score < b.score;
        if (a.rank != b.rank)
            return a.rank < b.rank;
        if (a.score != b.score)
            return a.score < b.score;
        return a.app->name.size() < b.app->name.size();
    });
    int best = hits.empty() ? 0 : hits.front().score;
    for (const auto& hit : hits)
        best = std::min(best, hit.score);
    const int cutoff = best < 80 ? 80 : best + 12;
    std::vector<Match> shown;
    shown.reserve(std::min(limit, hits.size()));
    for (const auto& hit : hits) {
        if (shown.size() >= limit)
            break;
        if (hit.score >= cutoff)
            continue;
        const bool seen = std::any_of(shown.begin(), shown.end(), [&](const Match& kept) {
            return SameResult(*kept.app, *hit.app);
        });
        if (!seen)
            shown.push_back(hit);
    }
    return shown;
}

class Index {
   public:
    Index() = default;
    Index(const Index&) = delete;
    Index& operator=(const Index&) = delete;

    bool Rebuild(const std::atomic<bool>* cancel = nullptr) {
        const auto cancelled = [&] { return cancel && cancel->load(); };
        std::vector<App> fresh;

        IShellItem* folder = nullptr;
        HRESULT hr = SHCreateItemFromParsingName(L"shell:AppsFolder", nullptr, IID_PPV_ARGS(&folder));
        IEnumShellItems* e = nullptr;
        if (SUCCEEDED(hr) && folder) {
            hr = folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&e));
            folder->Release();
        }
        IShellItem* item = nullptr;
        while (e && !cancelled() && e->Next(1, &item, nullptr) == S_OK && item) {
            App a;
            LPWSTR display = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &display)) && display) {
                a.name = display;
                CoTaskMemFree(display);
            }
            LPWSTR fsPath = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &fsPath)) && fsPath) {
                if (IsShellShortcut(fsPath))
                    a.shortcutPath = fsPath;
                std::wstring resolved = ResolveLnkTarget(fsPath);
                a.targetPath = resolved.empty() ? fsPath : resolved;
                CoTaskMemFree(fsPath);
            }
            LPWSTR parse = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &parse)) && parse) {
                a.targetPath = a.targetPath.empty() ? parse : a.targetPath;
                CoTaskMemFree(parse);
            }
            ITEMIDLIST* pidl = nullptr;
            if (SUCCEEDED(SHGetIDListFromObject(item, &pidl)) && pidl)
                a.pidl.reset(pidl);
            if (!a.name.empty()) {
                a.nameLower = ToLower(a.name);
                a.targetPathLower = ToLower(a.targetPath);
                a.exeNameLower = ToLower(ExtractExeName(a.linkTarget.empty() ? a.targetPath : a.linkTarget));
                std::wistringstream ss(a.nameLower);
                std::wstring word;
                while (ss >> word) {
                    while (!word.empty() && iswpunct(word.front()))
                        word.erase(word.begin());
                    while (!word.empty() && iswpunct(word.back()))
                        word.pop_back();
                    if (!word.empty()) {
                        a.words.push_back(word);
                        a.acronym.push_back(word[0]);
                    }
                }
                PopulateAppAliases(a);
                if (a.nameLower == L"settings" || a.nameLower == L"windows settings")
                    a.isSetting = true;
                fresh.push_back(std::move(a));
            }
            item->Release();
            item = nullptr;
        }
        if (e)
            e->Release();
        if (cancelled())
            return false;

        auto prepareSetting = [](App& a) {
            a.isSetting = true;
            a.nameLower = ToLower(a.name);
            a.areaLower = ToLower(a.area);
            a.targetPathLower = ToLower(a.targetPath);
            a.exeNameLower = ToLower(ExtractExeName(a.targetPath));
            std::wistringstream words(a.nameLower);
            std::wstring word;
            while (words >> word) {
                while (!word.empty() && iswpunct(word.front()))
                    word.erase(word.begin());
                while (!word.empty() && iswpunct(word.back()))
                    word.pop_back();
                if (!word.empty()) {
                    a.words.push_back(word);
                    a.acronym.push_back(word[0]);
                }
            }
        };

        for (const auto& s : winsettings::GetSettingsList()) {
            if (cancelled())
                return false;
            App a;
            a.name = s.name;
            a.targetPath = s.command;
            a.area = s.area ? s.area : L"";
            if (s.pageGroup)
                a.settingArguments = L"pagegroup=" + std::wstring(s.pageGroup);
            SplitAltNames(a.aliases, s.altNames);
            prepareSetting(a);
            fresh.push_back(std::move(a));
        }

        std::lock_guard lock(mutex_);
        apps_ = std::move(fresh);
        picostart::Log(picostart::LogLevel::Info, L"apps index: %zu entries", apps_.size());
        return true;
    }

    size_t Count() const {
        std::lock_guard lock(mutex_);
        return apps_.size();
    }

    std::vector<Match> Search(const std::wstring& query, size_t limit, const UsageCounts* usage) const {
        std::lock_guard lock(mutex_);
        return MatchCatalog(apps_, query, limit, usage);
    }

    // Keep matched App data alive after unlock by copying into owned results.
    struct Hit {
        App app;
        int score = 0;
    };

    std::vector<Hit> SearchOwned(const std::wstring& query, size_t limit, const UsageCounts* usage) const {
        std::lock_guard lock(mutex_);
        auto matches = MatchCatalog(apps_, query, limit, usage);
        std::vector<Hit> out;
        out.reserve(matches.size());
        for (const auto& m : matches) {
            Hit hit;
            hit.app.name = m.app->name;
            hit.app.nameLower = m.app->nameLower;
            hit.app.targetPath = m.app->targetPath;
            hit.app.targetPathLower = m.app->targetPathLower;
            hit.app.shortcutPath = m.app->shortcutPath;
            hit.app.linkTarget = m.app->linkTarget;
            hit.app.exeNameLower = m.app->exeNameLower;
            hit.app.acronym = m.app->acronym;
            hit.app.words = m.app->words;
            hit.app.aliases = m.app->aliases;
            hit.app.isSetting = m.app->isSetting;
            hit.app.area = m.app->area;
            hit.app.areaLower = m.app->areaLower;
            hit.app.settingArguments = m.app->settingArguments;
            // PIDLs are owning; duplicate for activation via shell identity/path.
            hit.score = m.score;
            out.push_back(std::move(hit));
        }
        return out;
    }

   private:
    mutable std::mutex mutex_;
    std::vector<App> apps_;
};

}  // namespace apps
