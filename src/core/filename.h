// File name patterns ([saving] filename_pattern).
#pragma once
#include <windows.h>

struct NameTokens {
    SYSTEMTIME time;          // local time of the capture
    const wchar_t* mode;      // "region", "window" or "fullscreen"
    int monitor;              // 1-based
};

// Expands {yyyy} {MM} {dd} {HH} {mm} {ss} {ms} {n} {mode} {monitor}. Token names are
// case-sensitive ({MM} is the month, {mm} the minute). Unknown {words} stay as typed.
// n is the counter value for {n}. Returns false if the result does not fit in cch.
bool ExpandPattern(const wchar_t* pattern, const NameTokens* t, int n, wchar_t* out, int cch);

bool PatternHasCounter(const wchar_t* pattern);

// "yyyy-MM" subfolder name for [saving] subfolder_by_date.
void DateSubfolder(const SYSTEMTIME* t, wchar_t out[8]);
