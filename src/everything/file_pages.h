/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#pragma once

#include "everything/everything_ipc.h"

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>


namespace filefilter {
// Everything owns ranking, history and sorting. This layer only retains the
// user's path exclusions while preserving the provider's order.
inline constexpr DWORD kDefaultPool = 200;
inline std::wstring ToLower(std::wstring s) {
    return searchtext::Lower(std::move(s));
}
namespace detail {
inline std::wstring TrimSlashes(std::wstring_view s) {
    while (!s.empty() && (s.front() == L'\\' || s.front() == L'/'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == L'\\' || s.back() == L'/'))
        s.remove_suffix(1);
    return std::wstring(s);
}

// Checks if an item belongs to any excluded noisy path pattern.
// Handles directory paths with or without trailing slashes, full item paths,
// and skips penalization if the user explicitly typed the keyword in their query.
inline bool IsNoise(const std::wstring& pathLower,
                    const std::wstring& nameLower,
                    bool isFolder,
                    const std::wstring& qLower,
                    const std::vector<std::wstring>* customNoise = nullptr) {
    if (!customNoise || customNoise->empty())
        return false;

    // Normalised directory path with trailing backslash
    std::wstring dir = pathLower;
    if (dir.empty() || dir.back() != L'\\') {
        dir.push_back(L'\\');
    }

    // Normalised full item path with trailing backslash for directories
    std::wstring full = dir + nameLower;
    if (isFolder) {
        full.push_back(L'\\');
    }

    for (const auto& n : *customNoise) {
        if (n.empty())
            continue;

        // If the query explicitly targets this noise pattern, don't penalize it
        std::wstring raw = TrimSlashes(n);
        if (!raw.empty() && qLower.find(raw) != std::wstring::npos) {
            continue;
        }

        // Direct substring check on dir or full item path
        if (dir.find(n) != std::wstring::npos || full.find(n) != std::wstring::npos) {
            return true;
        }
        // Match with path delimiters around raw pattern
        if (!raw.empty()) {
            std::wstring bounded = L"\\" + raw + L"\\";
            if (dir.find(bounded) != std::wstring::npos || full.find(bounded) != std::wstring::npos) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace detail
inline size_t Filter(std::vector<everything::Result>* pool,
                     const std::wstring& query,
                     size_t limit,
                     const std::vector<std::wstring>* excludedPaths = nullptr) {
    if (!pool || pool->empty())
        return 0;
    const auto q = ToLower(query);
    const auto noise = [&](const everything::Result& item) {
        return detail::IsNoise(ToLower(item.path), ToLower(item.name), item.isFolder, q, excludedPaths);
    };
    std::erase_if(*pool, noise);
    if (pool->size() > limit)
        pool->resize(limit);
    return pool->size();
}
// A broad result page can contain only excluded folders. Ask Everything to
// exclude simple directory patterns on the first-page fallback; multi-folder
// exclusions remain local to avoid making every query expensive.
inline std::wstring WithExclusions(const std::wstring& query, const std::vector<std::wstring>* excludedPaths) {
    if (!excludedPaths || excludedPaths->empty()) {
        return query;
    }
    const std::wstring q = ToLower(query);
    std::wstring out = query;
    for (const auto& n : *excludedPaths) {
        std::wstring raw = detail::TrimSlashes(n);
        if (raw.empty() || raw.find(L'\\') != std::wstring::npos || q.find(raw) != std::wstring::npos) {
            continue;
        }
        std::wstring term;
        for (wchar_t c : n) {
            if (c != L'"')
                term.push_back(c);
        }
        out += L" !path:\"" + term + L"\"";
    }
    return out;
}

}  // namespace filefilter

// <file-result-pages>
// Keep only one provider page ahead of the rows the user requested.
// Later pages append; they never reorder a previously displayed result.
namespace filepages {
class Session {
   public:
    void Reset(std::wstring query, bool filter, std::vector<std::wstring> excluded) {
        query_ = std::move(query);
        providerQuery_ = query_;
        excluded_ = std::move(excluded);
        filter_ = filter;
        offset_ = total_ = 0;
        next_ = 0;
        skipped_ = 0;
        first_ = true;
        done_ = false;
        pending_.clear();
        seen_.clear();
    }
    template <class Fetch, class Current>
    bool Take(size_t wanted, std::vector<everything::Result>* added, Fetch fetch, Current current) {
        static const std::vector<std::wstring> noNoise;
        const auto* noise = filter_ ? &excluded_ : &noNoise;
        unsigned pages = 0;
        while (added->size() < wanted && current()) {
            if (next_ == pending_.size()) {
                if (done_ || pages++ == 4)
                    break;
                std::vector<everything::Result> page;
                DWORD total = 0;
                if (!fetch(providerQuery_, filefilter::kDefaultPool, offset_, &page, &total) || !current())
                    return false;
                if (page.size() > filefilter::kDefaultPool)
                    return false;
                DWORD count = static_cast<DWORD>(page.size());
                const size_t clean = filefilter::Filter(&page, query_, page.size(), noise);
                if (first_ && clean < std::min(wanted, size_t(filefilter::kDefaultPool)) && total > count) {
                    const auto filtered = filefilter::WithExclusions(query_, noise);
                    if (filtered != providerQuery_) {
                        std::vector<everything::Result> alternative;
                        DWORD alternativeTotal = 0;
                        if (!current())
                            return false;
                        if (fetch(filtered, filefilter::kDefaultPool, 0, &alternative, &alternativeTotal) &&
                            current()) {
                            const auto raw = alternative.size();
                            if (raw > filefilter::kDefaultPool)
                                return false;
                            if (filefilter::Filter(&alternative, query_, raw, noise) > clean) {
                                providerQuery_ = filtered;
                                page = std::move(alternative);
                                count = static_cast<DWORD>(raw);
                                total = alternativeTotal;
                            }
                        }
                    }
                }
                first_ = false;
                total_ = total;
                skipped_ += count - page.size();
                const uint64_t end = uint64_t(offset_) + count;
                done_ = !count || end >= total || end > MAXDWORD;
                offset_ = static_cast<DWORD>(std::min(end, uint64_t(MAXDWORD)));
                pending_ = std::move(page);
                next_ = 0;
                continue;
            }
            auto item = std::move(pending_[next_++]);
            if (seen_.insert(item.path + L"\\" + item.name).second)
                added->push_back(std::move(item));
            else
                ++skipped_;
        }
        return current();
    }
    bool More() const { return next_ < pending_.size() || !done_; }
    DWORD Total() const {
        // Everything counts matches before our exclusions and deduplication.
        // Refine the total as pages arrive; at EOF the emitted count is exact,
        // even if the provider's index changed during pagination.
        const uint64_t shown = seen_.size();
        const uint64_t estimate = total_ > skipped_ ? uint64_t(total_) - skipped_ : 0;
        const uint64_t total = More() ? std::max(shown, estimate) : shown;
        return static_cast<DWORD>(std::min(total, uint64_t(MAXDWORD)));
    }

   private:
    std::wstring query_, providerQuery_;
    std::vector<std::wstring> excluded_;
    std::vector<everything::Result> pending_;
    std::set<std::wstring> seen_;
    DWORD offset_ = 0, total_ = 0;
    size_t next_ = 0;
    uint64_t skipped_ = 0;
    bool filter_ = false, first_ = true, done_ = false;
};
}  // namespace filepages
