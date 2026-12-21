// Minimal INI document that keeps the file text as it is.
//
// The whole file stays in memory as UTF-16 text. Reads scan it, writes splice it.
// Comments, blank lines, unknown sections and unknown keys survive every write,
// which is what lets an app and the NeonTools Hub edit the same file.
//
// Syntax: [section], key=value, full-line comments start with ; or #.
// An inline comment starts at a ; that follows a space or tab.
// Section and key names compare case-insensitively. The first occurrence wins.
#pragma once
#include <windows.h>

struct IniDoc {
    wchar_t* text;   // null-terminated, never null after IniInit
    int len;         // characters, without the terminator
    int cap;         // allocated characters, including the terminator
    bool bom;        // the file started with a UTF-8 BOM; it is written back the same way
};

enum IniLoadResult {
    INI_OK,
    INI_MISSING,        // file does not exist; the document is empty
    INI_READ_ERROR,     // file exists but could not be read, or is over 1 MB
    INI_BAD_ENCODING,   // file is not valid UTF-8
};

void IniInit(IniDoc* doc);
void IniFree(IniDoc* doc);

// Replaces the document with the file content. On any result other than INI_OK the document is empty.
IniLoadResult IniLoadFile(IniDoc* doc, const wchar_t* path);

// Replaces the document with UTF-8 bytes (BOM tolerated). Returns false on invalid UTF-8.
bool IniLoadUtf8(IniDoc* doc, const char* bytes, int count);

// Replaces the document with UTF-16 text.
bool IniLoadText(IniDoc* doc, const wchar_t* text);

// Writes UTF-8 to a temporary file next to path, then replaces path in one step.
bool IniSaveFile(const IniDoc* doc, const wchar_t* path);

// Copies the trimmed value (without inline comment) into out. Returns false if the key is absent.
// A value longer than cch - 1 characters is cut.
bool IniGet(const IniDoc* doc, const wchar_t* section, const wchar_t* key, wchar_t* out, int cch);

// Sets a value. Replaces the value of an existing key and keeps its inline comment.
// Adds the key at the end of an existing section, or adds the section at the end of the file.
bool IniSet(IniDoc* doc, const wchar_t* section, const wchar_t* key, const wchar_t* value);
