/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#pragma once

#define WIN32_LEAN_AND_MEAN

#include <algorithm>
#include <atomic>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "platform/module.h"

// <search-text>
namespace searchtext {
inline std::wstring Lower(std::wstring s) {
    // Keep the usual ASCII query cheap. towlower in the default C locale
    // leaves uppercase Cyrillic (and other non-ASCII names) unchanged.
    bool unicode = false;
    for (auto& c : s) {
        if (c >= L'A' && c <= L'Z')
            c += L'a' - L'A';
        else if (c >= 0x80)
            unicode = true;
    }
    if (!unicode || s.size() > static_cast<size_t>(INT_MAX))
        return s;
    const int length = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, s.data(), static_cast<int>(s.size()),
                                     nullptr, 0, nullptr, nullptr, 0);
    if (length <= 0)
        return s;
    std::wstring lower(static_cast<size_t>(length), L'\0');
    if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, s.data(), static_cast<int>(s.size()), lower.data(),
                      length, nullptr, nullptr, 0) != length)
        return s;
    return lower;
}

}  // namespace searchtext
// </search-text>

namespace everything {

// Window class of Everything's IPC listener.
inline constexpr wchar_t kIpcWindowClass[] = L"EVERYTHING_TASKBAR_NOTIFICATION";

// WM_COPYDATA dwData values for the two query messages.
inline constexpr DWORD kCopyDataQueryW = 2;
inline constexpr DWORD kCopyDataQuery2W = 18;

// Search flags. Worth spelling out rather than trusting memory: match-path is
// 0x4, while 0x2 is match-whole-word. Confusing the two does not fail, it
// silently changes what every query means.
inline constexpr DWORD kMatchCase = 0x00000001;
inline constexpr DWORD kMatchWholeWord = 0x00000002;
inline constexpr DWORD kMatchPath = 0x00000004;
inline constexpr DWORD kRegex = 0x00000008;

// max_results sentinel.
inline constexpr DWORD kAllResults = 0xFFFFFFFF;

// Item flags in a reply.
inline constexpr DWORD kItemFolder = 0x00000001;
inline constexpr DWORD kItemDrive = 0x00000002;

// QUERY2 request flags. Only the subset below is supported, and that is
// deliberate: the official header lists the fields inside the data blob in an
// order that disagrees with their bit order for EXTENSION, TYPE_NAME and the
// highlighted variants. For every flag named here the two orders agree, so
// the blob can be walked in ascending bit order without guessing. Adding one
// of the others means re-establishing the order against a live reply first.
inline constexpr DWORD kReqName = 0x00000001;
inline constexpr DWORD kReqPath = 0x00000002;
inline constexpr DWORD kReqFullPath = 0x00000004;
inline constexpr DWORD kReqSize = 0x00000010;
inline constexpr DWORD kReqDateCreated = 0x00000020;
inline constexpr DWORD kReqDateModified = 0x00000040;
inline constexpr DWORD kReqDateAccessed = 0x00000080;
inline constexpr DWORD kReqAttributes = 0x00000100;
inline constexpr DWORD kReqRunCount = 0x00000400;
inline constexpr DWORD kReqDateRun = 0x00000800;

inline constexpr DWORD kReqSupported =
    kReqName | kReqPath | kReqFullPath | kReqSize | kReqDateCreated |
    kReqDateModified | kReqDateAccessed | kReqAttributes | kReqRunCount |
    kReqDateRun;

// Only request fields used by the file panel. Everything owns ordering.
inline constexpr DWORD kDefaultRequestFlags = kReqName | kReqPath | kReqSize |
                                              kReqDateModified |
                                              kReqAttributes;

// Public QUERY2 sort values. The preference comes from Everything itself.
inline constexpr DWORD kSortNameAscending = 1;
inline constexpr DWORD kSortDateModifiedDescending = 14;
inline constexpr DWORD kSortRunCountDescending = 20;

inline std::atomic<uint64_t> g_sortPreferenceSession{1};
inline void RefreshSortPreferences() { g_sortPreferenceSession.fetch_add(1); }
namespace preferences {
inline bool ValidSort(DWORD value) {
    return value >= 1 && value <= 26;
}
inline std::optional<DWORD> ReadValue(HWND hwnd, WPARAM property, LPARAM parameter = 0) {
    DWORD_PTR result = 0;
    if (!hwnd || !SendMessageTimeoutW(hwnd, WM_USER, property, parameter, SMTO_BLOCK | SMTO_ABORTIFHUNG, 30, &result))
        return std::nullopt;
    return static_cast<DWORD>(result);
}
inline std::wstring SortToken(std::wstring text) {
    std::wstring token;
    for (wchar_t c : searchtext::Lower(std::move(text))) {
        if (c != L' ' && c != L'-' && c != L'_' && c != L'\t')
            token += c;
    }
    return token;
}
inline std::optional<DWORD> ParseSort(const std::wstring& text, bool ascending) {
    const auto token = SortToken(text);
    static constexpr const wchar_t* names[] = {L"name",
                                               L"path",
                                               L"size",
                                               L"extension",
                                               L"type",
                                               L"datecreated",
                                               L"datemodified",
                                               L"attributes",
                                               L"filelistfilename",
                                               L"runcount",
                                               L"daterecentlychanged",
                                               L"dateaccessed",
                                               L"daterun"};
    for (size_t i = 0; i < ARRAYSIZE(names); ++i)
        if (token == names[i])
            return static_cast<DWORD>(i * 2 + 1 + (ascending ? 0 : 1));
    // Everything 1.4 documented these INI values before property-name strings.
    static constexpr DWORD legacy[] = {1, 3, 7, 9, 13, 11, 23, 15, 21, 19, 25, 17};
    unsigned index = 0;
    if (token.empty() || token.size() > 2)
        return std::nullopt;
    for (wchar_t c : token) {
        if (c < L'0' || c > L'9')
            return std::nullopt;
        index = index * 10 + c - L'0';
    }
    if (index >= ARRAYSIZE(legacy))
        return std::nullopt;
    return legacy[index] + (ascending ? 0 : 1);
}
inline std::optional<DWORD> ReadIniSort(const std::wstring& file) {
    wchar_t sort[128]{}, direction[8]{};
    const auto length = GetPrivateProfileStringW(L"Everything", L"sort", L"", sort, ARRAYSIZE(sort), file.c_str());
    if (!length || length >= ARRAYSIZE(sort) - 1)
        return std::nullopt;
    GetPrivateProfileStringW(L"Everything", L"sort_ascending", L"1", direction, ARRAYSIZE(direction), file.c_str());
    if (wcscmp(direction, L"0") && wcscmp(direction, L"1"))
        return std::nullopt;
    return ParseSort(sort, direction[0] == L'1');
}
inline std::optional<std::wstring> InstanceSuffix(HWND server) {
    wchar_t cls[256]{};
    GetClassNameW(server, cls, ARRAYSIZE(cls));
    const std::wstring_view name(cls), prefix = L"EVERYTHING_TASKBAR_NOTIFICATION_(";
    if (name == L"EVERYTHING_TASKBAR_NOTIFICATION")
        return std::wstring{};
    if (!name.starts_with(prefix) || name.back() != L')')
        return std::nullopt;
    const auto instance = name.substr(prefix.size(), name.size() - prefix.size() - 1);
    if (instance.empty() || instance.find_first_of(L"\\/:*?\"<>|") != instance.npos)
        return std::nullopt;
    return L"-" + std::wstring(instance);
}
inline std::wstring SettingsFile(HWND server) {
    DWORD pid = 0;
    GetWindowThreadProcessId(server, &pid);
    const auto instance = InstanceSuffix(server);
    if (!pid || !instance)
        return {};
    const auto& suffix = *instance;
    std::wstring folder;
    const auto appData = ReadValue(server, 404);
    if (appData && *appData == 1) {
        const DWORD required = GetEnvironmentVariableW(L"APPDATA", nullptr, 0);
        if (required && required <= 32768) {
            std::wstring roaming(required, L'\0');
            const DWORD size = GetEnvironmentVariableW(L"APPDATA", roaming.data(), required);
            if (size && size < required) {
                roaming.resize(size);
                folder = roaming + L"\\Everything";
            }
        }
    } else {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (process) {
            std::wstring image(512, L'\0');
            DWORD size = static_cast<DWORD>(image.size());
            BOOL read = QueryFullProcessImageNameW(process, 0, image.data(), &size);
            while (!read && GetLastError() == ERROR_INSUFFICIENT_BUFFER && image.size() < 32768) {
                image.resize(std::min<size_t>(image.size() * 2, 32768));
                size = static_cast<DWORD>(image.size());
                read = QueryFullProcessImageNameW(process, 0, image.data(), &size);
            }
            if (read && size < image.size() && image[0]) {
                folder.assign(image.data(), size);
                const auto slash = folder.find_last_of(L"\\/");
                if (slash == folder.npos)
                    folder.clear();
                else
                    folder.resize(slash);
            }
            CloseHandle(process);
        }
    }
    if (folder.size() > 2 && folder[1] == L':' && (folder[2] == L'\\' || folder[2] == L'/') &&
        GetDriveTypeW((folder.substr(0, 3)).c_str()) != DRIVE_REMOTE) {
        return folder + L"\\Everything" + suffix + L".ini";
    }
    return {};
}
inline DWORD RequestedSort(HWND server) {
    if (!server)
        return kSortNameAscending;
    DWORD pid = 0;
    GetWindowThreadProcessId(server, &pid);
    const auto instance = InstanceSuffix(server);
    if (!pid || !instance)
        return kSortNameAscending;
    const auto& suffix = *instance;
    const auto cls = L"EVERYTHING" + (suffix.empty() ? std::wstring{} : L"_(" + suffix.substr(1) + L")");
    // GET_SORT (510), documented in the official SDK's everything_ipc.h,
    // reads a search window. Match its PID to the selected IPC instance.
    HWND hidden = nullptr;
    for (HWND window = nullptr; (window = FindWindowExW(nullptr, window, cls.c_str(), nullptr));) {
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner != pid)
            continue;
        if (!IsWindowVisible(window)) {
            if (!hidden)
                hidden = window;
            continue;
        }
        const auto value = ReadValue(window, 510);
        if (value && ValidSort(*value))
            return *value;
        break;
    }
    if (hidden)
        if (const auto value = ReadValue(hidden, 510); value && ValidSort(*value))
            return *value;
    // No search window exists while Everything is running only in the tray.
    // Read its saved preference without creating a window or changing settings.
    const auto file = SettingsFile(server);
    if (!file.empty())
        if (auto value = ReadIniSort(file))
            return *value;
    return kSortNameAscending;
}
inline DWORD PreferredSort(HWND server) {
    const DWORD sort = RequestedSort(server);
    // The SDK documents these sorts as always fast, without an optional index.
    if (sort <= 2 || (sort >= 19 && sort <= 22) || sort >= 25)
        return sort;
    // EVERYTHING_IPC_IS_FAST_SORT. Avoid a slow broad query timing out.
    const auto fast = ReadValue(server, 410, sort);
    return fast && *fast ? sort : kSortNameAscending;
}
}  // namespace preferences

#pragma pack(push, 1)
struct QueryHeaderW {
    DWORD reply_hwnd;              // truncated HWND; 32 bits suffice on x64
    DWORD reply_copydata_message;  // dwData Everything uses on the reply
    DWORD search_flags;
    DWORD offset;
    DWORD max_results;
    // followed by the null-terminated search string
};

struct ListHeaderW {
    DWORD totfolders;
    DWORD totfiles;
    DWORD totitems;
    DWORD numfolders;
    DWORD numfiles;
    DWORD numitems;
    DWORD offset;
    // followed by numitems ItemW, then the string pool
};

struct ItemW {
    DWORD flags;
    DWORD filename_offset;  // byte offset from the start of ListHeaderW
    DWORD path_offset;
};

struct Query2HeaderW {
    DWORD reply_hwnd;
    DWORD reply_copydata_message;
    DWORD search_flags;
    DWORD offset;
    DWORD max_results;
    DWORD request_flags;
    DWORD sort_type;
    // followed by the null-terminated search string
};

struct List2HeaderW {
    DWORD totitems;
    DWORD numitems;
    DWORD offset;
    DWORD request_flags;  // what Everything actually honoured
    DWORD sort_type;      // may differ from what was asked for
    // followed by numitems Item2, then the per-item data blobs
};

struct Item2 {
    DWORD flags;
    DWORD data_offset;  // byte offset from the start of List2HeaderW
};
#pragma pack(pop)

struct Result {
    std::wstring name;
    std::wstring path;
    bool isFolder = false;
    ULONGLONG size = 0;
    FILETIME dateModified{};
    DWORD attributes = 0;
    DWORD runCount = 0;
};

// Is Everything running and listening? A named instance listens under the
// class name with its name appended in brackets, as voidtools' es.exe looks
// for it with -instance -- and Everything 1.5 alpha runs as the instance
// "1.5a" unless told otherwise, so for most 1.5a users the plain name finds
// nothing. The plain name first, then 1.5a, then any other instance.
inline HWND FindIpcWindow() {
    if (HWND hwnd = FindWindowW(kIpcWindowClass, nullptr)) {
        return hwnd;
    }
    if (HWND hwnd = FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION_(1.5a)", nullptr)) {
        return hwnd;
    }
    static const wchar_t kInstancePrefix[] = L"EVERYTHING_TASKBAR_NOTIFICATION_(";
    for (HWND hwnd = FindWindowExW(nullptr, nullptr, nullptr, nullptr); hwnd;
         hwnd = FindWindowExW(nullptr, hwnd, nullptr, nullptr)) {
        wchar_t name[128] = {};
        if (GetClassNameW(hwnd, name, ARRAYSIZE(name)) &&
            _wcsnicmp(name, kInstancePrefix, ARRAYSIZE(kInstancePrefix) - 1) == 0) {
            return hwnd;
        }
    }
    return nullptr;
}

// Official SDK INC_RUN_COUNTW message: Everything owns file run history.
inline std::atomic<bool> g_recordRunHistory{false};
inline void RecordFileOpen(const std::wstring& path) {
    if (!g_recordRunHistory.load(std::memory_order_relaxed))
        return;
    if (path.size() < 3 || path.size() > 32767 || (path[1] != L':' && !path.starts_with(L"\\\\")))
        return;
    HWND server = FindIpcWindow();
    if (!server)
        return;
    const auto settings = preferences::SettingsFile(server);
    if (settings.empty() || GetPrivateProfileIntW(L"Everything", L"run_history_enabled", 0, settings.c_str()) != 1)
        return;
    COPYDATASTRUCT data{24, static_cast<DWORD>((path.size() + 1) * sizeof(wchar_t)),
                        const_cast<wchar_t*>(path.c_str())};
    DWORD_PTR result = 0;
    SendMessageTimeoutW(server, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_BLOCK | SMTO_ABORTIFHUNG, 100,
                        &result);
}

namespace detail {

// A bounds-checked walk over a reply buffer. Once a read runs past the end
// the cursor latches failed, so a truncated or mismatched reply yields no
// results instead of reading whatever happens to follow it in memory.
class Cursor {
   public:
    Cursor(const BYTE* base, size_t size, size_t pos)
        : base_(base), size_(size), pos_(pos), ok_(pos <= size) {}

    bool ok() const { return ok_; }

    template <typename T>
    bool Read(T* out) {
        if (!ok_ || pos_ + sizeof(T) > size_) {
            ok_ = false;
            return false;
        }
        memcpy(out, base_ + pos_, sizeof(T));
        pos_ += sizeof(T);
        return true;
    }

    // A length-prefixed, null-terminated wide string: a DWORD character count
    // excluding the terminator, then count+1 characters.
    bool ReadString(std::wstring* out) {
        DWORD chars = 0;
        if (!Read(&chars)) {
            return false;
        }
        // Cap the count before it is multiplied: a corrupt length could
        // otherwise wrap the size computation and slip past the bounds check.
        if (chars > (1u << 20)) {
            ok_ = false;
            return false;
        }
        size_t bytes = (static_cast<size_t>(chars) + 1) * sizeof(wchar_t);
        if (pos_ + bytes > size_) {
            ok_ = false;
            return false;
        }
        out->assign(reinterpret_cast<const wchar_t*>(base_ + pos_), chars);
        pos_ += bytes;
        return true;
    }

    bool Skip(size_t bytes) {
        if (!ok_ || pos_ + bytes > size_) {
            ok_ = false;
            return false;
        }
        pos_ += bytes;
        return true;
    }

   private:
    const BYTE* base_;
    size_t size_;
    size_t pos_;
    bool ok_;
};

}  // namespace detail

// Parses a QUERY2 reply.
inline bool ParseReply2(const void* data, DWORD size, std::vector<Result>* out,
                        DWORD* totalMatches) {
    if (!data || size < sizeof(List2HeaderW)) {
        return false;
    }
    const auto* base = static_cast<const BYTE*>(data);
    List2HeaderW list{};
    memcpy(&list, base, sizeof(list));

    if (totalMatches) {
        *totalMatches = list.totitems;
    }
    // Anything Everything honoured that this parser does not know the
    // position of means the blob cannot be walked safely.
    if (list.request_flags & ~kReqSupported) {
        return false;
    }
    size_t itemsEnd = sizeof(List2HeaderW) +
                      static_cast<size_t>(list.numitems) * sizeof(Item2);
    if (list.numitems > 100000 || itemsEnd > size) {
        return false;
    }

    for (DWORD i = 0; i < list.numitems; i++) {
        Item2 item{};
        memcpy(&item, base + sizeof(List2HeaderW) + i * sizeof(Item2),
               sizeof(item));

        detail::Cursor c(base, size, item.data_offset);
        Result r;
        r.isFolder = (item.flags & kItemFolder) != 0;

        // Ascending bit order, which for this flag subset is also the order
        // the fields appear in.
        std::wstring scratch;
        if ((list.request_flags & kReqName) && !c.ReadString(&r.name)) break;
        if ((list.request_flags & kReqPath) && !c.ReadString(&r.path)) break;
        if ((list.request_flags & kReqFullPath) && !c.ReadString(&scratch)) break;
        if ((list.request_flags & kReqSize) && !c.Read(&r.size)) break;
        if ((list.request_flags & kReqDateCreated) && !c.Skip(sizeof(FILETIME))) break;
        if ((list.request_flags & kReqDateModified) && !c.Read(&r.dateModified)) break;
        if ((list.request_flags & kReqDateAccessed) && !c.Skip(sizeof(FILETIME))) break;
        if ((list.request_flags & kReqAttributes) && !c.Read(&r.attributes)) break;
        if ((list.request_flags & kReqRunCount) && !c.Read(&r.runCount)) break;
        if ((list.request_flags & kReqDateRun) && !c.Skip(sizeof(FILETIME))) break;

        if (!c.ok()) {
            break;
        }
        out->push_back(std::move(r));
    }
    return true;
}

// Parses a legacy QUERYW reply.
inline bool ParseReply(const void* data, DWORD size, std::vector<Result>* out,
                       DWORD* totalMatches) {
    if (!data || size < sizeof(ListHeaderW)) {
        return false;
    }
    const auto* base = static_cast<const BYTE*>(data);
    ListHeaderW list{};
    memcpy(&list, base, sizeof(list));

    size_t itemsEnd = sizeof(ListHeaderW) +
                      static_cast<size_t>(list.numitems) * sizeof(ItemW);
    if (list.numitems > 100000 || itemsEnd > size) {
        return false;
    }
    if (totalMatches) {
        *totalMatches = list.totitems;
    }

    for (DWORD i = 0; i < list.numitems; i++) {
        ItemW it{};
        memcpy(&it, base + sizeof(ListHeaderW) + i * sizeof(ItemW), sizeof(it));
        if (it.filename_offset >= size || it.path_offset >= size) {
            return false;  // layout mismatch; refuse the whole reply
        }
        auto readString = [&](DWORD offset) -> std::wstring {
            const auto* p = reinterpret_cast<const wchar_t*>(base + offset);
            DWORD maxChars = (size - offset) / sizeof(wchar_t);
            DWORD n = 0;
            while (n < maxChars && p[n]) {
                n++;
            }
            return std::wstring(p, n);
        };
        Result r;
        r.name = readString(it.filename_offset);
        r.path = readString(it.path_offset);
        r.isFolder = (it.flags & kItemFolder) != 0;
        out->push_back(std::move(r));
    }
    return true;
}

// Synchronous query. Creates a hidden window, sends the request, and pumps
// until the reply arrives or the timeout expires.
class Client {
       mutable DWORD preferredSort_ = 0;
    mutable uint64_t preferredSortSession_ = 0;
public:
    // Each thread that queries has a client of its own, under a class name of
    // its own: the search thread's and the preview thread's (FolderFacts).
    explicit Client(const wchar_t* className = kReplyClass) : className_(className) {}
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    ~Client() {
        if (hwnd_) {
            DestroyWindow(hwnd_);
        }
        if (atom_) {
            UnregisterClassW(className_, picostart::GetCurrentModuleHandle());
        }
    }

    bool Init() {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &Client::WndProc;
        wc.hInstance = picostart::GetCurrentModuleHandle();
        wc.lpszClassName = className_;
        atom_ = RegisterClassExW(&wc);
        if (!atom_) {
            return false;
        }
        hwnd_ = CreateWindowExW(0, className_, L"", WS_POPUP, 0, 0, 0, 0,
                                HWND_MESSAGE, nullptr, wc.hInstance, this);
        if (!hwnd_) {
            return false;
        }

        // No message filter: Everything replies from the same integrity level
        // as Start or a higher one, which UIPI lets through, and allowing
        // lower ones would only let a sandboxed process hand us results.
        return true;
    }

    bool Query(const std::wstring& text, DWORD maxResults,
               std::vector<Result>* out, DWORD* totalMatches,
               DWORD timeoutMs = 500,
               DWORD requestFlags = kDefaultRequestFlags,
               DWORD sortType = kSortNameAscending, DWORD offset = 0) {
        HWND everything = FindIpcWindow();
        if (!everything || !hwnd_) {
            return false;
        }

        if (SendQuery2(everything, text, maxResults, requestFlags, sortType, offset) &&
            Await(timeoutMs)) {
            *out = std::move(results_);
            if (totalMatches) {
                *totalMatches = total_;
            }
            return true;
        }

        // Older Everything builds answer FALSE to QUERY2. Names and paths
        // still come back through the original message in native name order.
        if (!SendQueryLegacy(everything, text, maxResults, offset) ||
            !Await(timeoutMs)) {
            return false;
        }
        *out = std::move(results_);
        if (totalMatches) {
            *totalMatches = total_;
        }
        return true;
    }

    DWORD PreferredSort() const {
        const auto session = g_sortPreferenceSession.load();
        if (preferredSort_ && preferredSortSession_ == session) return preferredSort_;
        const HWND server = FindIpcWindow();
        if (!server) return kSortNameAscending;
        preferredSort_ = preferences::PreferredSort(server);
        preferredSortSession_ = session;
        return preferredSort_;
    }
    bool QueryPage(const std::wstring& text, DWORD maxResults, DWORD offset,
                   std::vector<Result>* out, DWORD* totalMatches,DWORD sort=kSortNameAscending) {
        return Query(text,maxResults,out,totalMatches,500,kDefaultRequestFlags,sort,offset);
    }

   private:
    static constexpr wchar_t kReplyClass[] = L"PicoStartEverythingReply";
    const wchar_t* className_ = kReplyClass;
    static constexpr DWORD kReplyIdBase = 0x45560000;  // EV, then a serial

    // Everything echoes the id as the reply's dwData. A new one per query means
    // a late reply to a query that timed out can't pass for the next one's.
    void Reset(bool query2) {
        results_.clear();
        total_ = 0;
        replied_ = false;
        expecting_ = kReplyIdBase | (++serial_ & 0xFFFF);
        expectingQuery2_ = query2;
    }

    bool SendQuery2(HWND everything, const std::wstring& text,
                    DWORD maxResults, DWORD requestFlags, DWORD sortType, DWORD offset) {
        Reset(true);
        std::vector<BYTE> buffer(sizeof(Query2HeaderW) +
                                 (text.size() + 1) * sizeof(wchar_t));
        auto* q = reinterpret_cast<Query2HeaderW*>(buffer.data());
        q->reply_hwnd = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(hwnd_));
        q->reply_copydata_message = expecting_;
        q->search_flags = 0;
        q->offset = offset;
        q->max_results = maxResults;
        q->request_flags = requestFlags & kReqSupported;
        q->sort_type = sortType;
        memcpy(buffer.data() + sizeof(Query2HeaderW), text.c_str(),
               (text.size() + 1) * sizeof(wchar_t));
        return Send(everything, kCopyDataQuery2W, buffer);
    }

    bool SendQueryLegacy(HWND everything, const std::wstring& text,
                         DWORD maxResults, DWORD offset) {
        Reset(false);
        std::vector<BYTE> buffer(sizeof(QueryHeaderW) +
                                 (text.size() + 1) * sizeof(wchar_t));
        auto* q = reinterpret_cast<QueryHeaderW*>(buffer.data());
        q->reply_hwnd = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(hwnd_));
        q->reply_copydata_message = expecting_;
        q->search_flags = 0;
        q->offset = offset;
        q->max_results = maxResults;
        memcpy(buffer.data() + sizeof(QueryHeaderW), text.c_str(),
               (text.size() + 1) * sizeof(wchar_t));
        return Send(everything, kCopyDataQueryW, buffer);
    }

    bool Send(HWND everything, DWORD message, std::vector<BYTE>& buffer) {
        COPYDATASTRUCT cds{};
        cds.dwData = message;
        cds.cbData = static_cast<DWORD>(buffer.size());
        cds.lpData = buffer.data();
        DWORD_PTR result = 0;
        return SendMessageTimeoutW(everything, WM_COPYDATA,
                                   reinterpret_cast<WPARAM>(hwnd_),
                                   reinterpret_cast<LPARAM>(&cds),
                                   SMTO_ABORTIFHUNG, 500,
                                   &result) != 0;
    }

    // Everything answers with a sent (not posted) message, so this thread has
    // to be inside a message-retrieval call for the reply to be delivered.
    //
    // This used to spin on Sleep(1). That looked harmless and was not: the
    // default system timer tick is about 15.6 ms, so Sleep(1) sleeps for a
    // tick, and every query appeared to cost 15, 30 or 45 ms. A search with
    // zero matches measured 30 ms -- all of it this loop. Blocking on the
    // message queue instead removes that floor entirely.
    bool Await(DWORD timeoutMs) {
        const DWORD start = GetTickCount();
        MSG msg;
        for (;;) {
            // Drain first. The reply may already be waiting, and blocking
            // before draining would wait for the message after it.
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (replied_) {
                return true;
            }
            const DWORD elapsed = GetTickCount() - start;
            if (elapsed >= timeoutMs) {
                return false;
            }
            MsgWaitForMultipleObjectsEx(0, nullptr, timeoutMs - elapsed,
                                        QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }

    static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_CREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
            SetWindowLongPtrW(h, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return 0;
        }
        if (m == WM_COPYDATA) {
            auto* self =
                reinterpret_cast<Client*>(GetWindowLongPtrW(h, GWLP_USERDATA));
            auto* cds = reinterpret_cast<COPYDATASTRUCT*>(l);
            if (self && cds && cds->dwData == self->expecting_) {
                if (self->expectingQuery2_) {
                    ParseReply2(cds->lpData, cds->cbData, &self->results_,
                                &self->total_);
                } else {
                    ParseReply(cds->lpData, cds->cbData, &self->results_,
                               &self->total_);
                }
                self->replied_ = true;
                return TRUE;
            }
        }
        return DefWindowProcW(h, m, w, l);
    }

    ATOM atom_ = 0;
    HWND hwnd_ = nullptr;
    std::vector<Result> results_;
    DWORD total_ = 0;
    DWORD expecting_ = 0;
    DWORD serial_ = 0;
    bool expectingQuery2_ = false;
    bool replied_ = false;
};

}  // namespace everything
