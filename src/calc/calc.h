/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#pragma once

#include "i18n/i18n.h"
#include "settings/settings.h"
#include "tools/math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace calc {

struct Row {
    std::wstring title;
    std::wstring subtitle;
    std::wstring copyText;
    std::wstring customGlyph;
    uint32_t glyphColor = 0;
    bool canRunAsAdmin = false;
};



struct Unit {
    const wchar_t* symbol;  // as shown
    const wchar_t* kind;
    double factor;  // to the kind's base unit
    double offset;
    bool usual;  // among those shown when no target is asked for
    const wchar_t* names;  // lowercase, '|'-separated; the symbol is one too
};

// KB, MB, GB, TB count in 1024s, as File Explorer does.
inline constexpr Unit kUnits[] = {
    {L"mm", L"Length", 0.001, 0, true, L"millimeter|millimeters|millimetre|millimetres"},
    {L"cm", L"Length", 0.01, 0, true, L"centimeter|centimeters|centimetre|centimetres"},
    {L"m", L"Length", 1, 0, true, L"meter|meters|metre|metres"},
    {L"km", L"Length", 1000, 0, true, L"kilometer|kilometers|kilometre|kilometres"},
    {L"in", L"Length", 0.0254, 0, true, L"inch|inches|\""},
    {L"ft", L"Length", 0.3048, 0, true, L"foot|feet|'"},
    {L"yd", L"Length", 0.9144, 0, false, L"yard|yards"},
    {L"mi", L"Length", 1609.344, 0, true, L"mile|miles"},
    {L"nmi", L"Length", 1852, 0, false, L"nautical mile|nautical miles"},

    {L"mg", L"Mass", 1e-6, 0, false, L"milligram|milligrams"},
    {L"g", L"Mass", 0.001, 0, true, L"gram|grams|gramme|grammes"},
    {L"kg", L"Mass", 1, 0, true, L"kilo|kilos|kilogram|kilograms"},
    {L"t", L"Mass", 1000, 0, false, L"tonne|tonnes|ton|tons"},
    {L"oz", L"Mass", 0.028349523125, 0, true, L"ounce|ounces"},
    {L"lb", L"Mass", 0.45359237, 0, true, L"lbs|pound|pounds"},
    {L"st", L"Mass", 6.35029318, 0, false, L"stone|stones"},

    {L"\u00B0C", L"Temperature", 1, 273.15, true, L"c|\u2103|celsius"},
    {L"\u00B0F", L"Temperature", 5.0 / 9, 459.67 * 5.0 / 9, true, L"f|\u2109|fahrenheit"},
    {L"K", L"Temperature", 1, 0, true, L"kelvin|kelvins"},

    {L"m/s", L"Speed", 1, 0, true, L"mps"},
    {L"km/h", L"Speed", 1 / 3.6, 0, true, L"kmh|kph|kmph"},
    {L"mph", L"Speed", 0.44704, 0, true, L"mi/h"},
    {L"kn", L"Speed", 1852.0 / 3600, 0, true, L"kt|knot|knots"},
    {L"ft/s", L"Speed", 0.3048, 0, false, L""},

    {L"mm\u00B2", L"Area", 1e-6, 0, false, L"mm2|sq mm"},
    {L"cm\u00B2", L"Area", 1e-4, 0, true, L"cm2|sq cm"},
    {L"m\u00B2", L"Area", 1, 0, true, L"m2|sq m|sqm"},
    {L"km\u00B2", L"Area", 1e6, 0, true, L"km2|sq km"},
    {L"a", L"Area", 100, 0, false, L"are|ares"},
    {L"ha", L"Area", 1e4, 0, true, L"hectare|hectares"},
    {L"ac", L"Area", 4046.8564224, 0, true, L"acre|acres"},
    {L"in\u00B2", L"Area", 0.00064516, 0, false, L"in2|sq in"},
    {L"ft\u00B2", L"Area", 0.09290304, 0, true, L"ft2|sq ft|sqft"},
    {L"yd\u00B2", L"Area", 0.83612736, 0, false, L"yd2|sq yd"},
    {L"mi\u00B2", L"Area", 2589988.110336, 0, false, L"mi2|sq mi"},

    {L"ml", L"Volume", 0.001, 0, true, L"milliliter|milliliters|millilitre|millilitres|cc|cm\u00B3|cm3"},
    {L"l", L"Volume", 1, 0, true, L"liter|liters|litre|litres"},
    {L"m\u00B3", L"Volume", 1000, 0, true, L"m3|cubic meter|cubic meters|cubic metre|cubic metres"},
    {L"gal", L"Volume", 3.785411784, 0, true, L"gallon|gallons"},
    {L"qt", L"Volume", 0.946352946, 0, false, L"quart|quarts"},
    {L"pt", L"Volume", 0.473176473, 0, false, L"pint|pints"},
    {L"cup", L"Volume", 0.2365882365, 0, true, L"cups"},
    {L"fl oz", L"Volume", 0.0295735295625, 0, true, L"floz|fluid ounce|fluid ounces"},
    {L"tbsp", L"Volume", 0.01478676478125, 0, false, L"tablespoon|tablespoons"},
    {L"tsp", L"Volume", 0.00492892159375, 0, false, L"teaspoon|teaspoons"},

    {L"bit", L"Data", 0.125, 0, false, L"bits"},
    {L"B", L"Data", 1, 0, true, L"byte|bytes"},
    {L"KB", L"Data", 1024, 0, true, L"kib|kilobyte|kilobytes"},
    {L"MB", L"Data", 1048576, 0, true, L"mib|megabyte|megabytes"},
    {L"GB", L"Data", 1073741824, 0, true, L"gib|gigabyte|gigabytes"},
    {L"TB", L"Data", 1099511627776, 0, true, L"tib|terabyte|terabytes"},
    {L"PB", L"Data", 1125899906842624, 0, false, L"pib|petabyte|petabytes"},
    {L"Kbit", L"Data", 125, 0, false, L"kbits|kilobit|kilobits"},
    {L"Mbit", L"Data", 125000, 0, false, L"mbits|megabit|megabits"},
    {L"Gbit", L"Data", 125000000, 0, false, L"gbits|gigabit|gigabits"},

    {L"KB/s", L"Data rate", 1024, 0, false, L""},
    {L"MB/s", L"Data rate", 1048576, 0, true, L""},
    {L"Mbps", L"Data rate", 125000, 0, true, L"mbit/s"},
    {L"Gbps", L"Data rate", 125000000, 0, true, L"gbit/s"},

    {L"ms", L"Time", 0.001, 0, false, L"millisecond|milliseconds"},
    {L"s", L"Time", 1, 0, true, L"sec|secs|second|seconds"},
    {L"min", L"Time", 60, 0, true, L"mins|minute|minutes"},
    {L"h", L"Time", 3600, 0, true, L"hr|hrs|hour|hours"},
    {L"d", L"Time", 86400, 0, true, L"day|days"},
    {L"wk", L"Time", 604800, 0, true, L"week|weeks"},
    {L"yr", L"Time", 31557600, 0, false, L"year|years"},

    {L"Pa", L"Pressure", 1, 0, false, L"pascal|pascals"},
    {L"kPa", L"Pressure", 1000, 0, true, L""},
    {L"MPa", L"Pressure", 1e6, 0, false, L""},
    {L"bar", L"Pressure", 1e5, 0, true, L"bars"},
    {L"atm", L"Pressure", 101325, 0, true, L"atmosphere|atmospheres"},
    {L"psi", L"Pressure", 6894.757293168, 0, true, L""},
    {L"mmHg", L"Pressure", 133.322387415, 0, true, L"torr"},

    {L"J", L"Energy", 1, 0, true, L"joule|joules"},
    {L"kJ", L"Energy", 1000, 0, true, L""},
    {L"cal", L"Energy", 4.184, 0, false, L"calorie|calories"},
    {L"kcal", L"Energy", 4184, 0, true, L""},
    {L"Wh", L"Energy", 3600, 0, false, L""},
    {L"kWh", L"Energy", 3.6e6, 0, true, L""},

    {L"W", L"Power", 1, 0, true, L"watt|watts"},
    {L"kW", L"Power", 1000, 0, true, L"kilowatt|kilowatts"},
    {L"hp", L"Power", 745.69987158227022, 0, true, L"horsepower"},

    {L"\u00B0", L"Angle", 1, 0, true, L"deg|degree|degrees"},
    {L"rad", L"Angle", 57.29577951308232, 0, true, L"radian|radians"},
    {L"grad", L"Angle", 0.9, 0, false, L"gon|gradian|gradians"},
    {L"turn", L"Angle", 360, 0, false, L"turns|rev"},

    {L"Hz", L"Frequency", 1, 0, true, L"hertz"},
    {L"kHz", L"Frequency", 1e3, 0, true, L""},
    {L"MHz", L"Frequency", 1e6, 0, true, L""},
    {L"GHz", L"Frequency", 1e9, 0, true, L""},
};

// One color per kind, on the row's icon; a kind from the settings gets one
// of the same by its name.
inline uint32_t KindColor(const std::wstring& kind) {
    static const std::pair<const wchar_t*, uint32_t> kColors[] = {
        {L"Length", 0xFF4FA3F7},    {L"Mass", 0xFFF2994A},      {L"Temperature", 0xFFEB5757},
        {L"Speed", 0xFFBB6BD9},     {L"Area", 0xFF27AE60},      {L"Volume", 0xFF2DB7B7},
        {L"Data", 0xFF6C7BF2},      {L"Data rate", 0xFF9B8CF2}, {L"Time", 0xFFE2B93B},
        {L"Pressure", 0xFFB08968},  {L"Energy", 0xFFF2C94C},    {L"Power", 0xFFEF7AB0},
        {L"Angle", 0xFF9AA5B1},     {L"Frequency", 0xFF56CCF2}, {L"Base Radix", 0xFF8FA0B5},
    };
    for (const auto& [name, color] : kColors) {
        if (kind == name) {
            return color;
        }
    }
    uint32_t hash = 2166136261u;
    for (wchar_t ch : kind) {
        hash = (hash ^ static_cast<uint32_t>(towlower(ch))) * 16777619u;
    }
    return kColors[hash % std::size(kColors)].second;
}

// Lowercase, any script.
inline std::wstring Lower(std::wstring text) {
    if (!text.empty()) {
        CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    }
    return text;
}

// A unit by its symbol or any of its names, whatever the case, the spaces or
// a closing period ("min.").
inline const Unit* FindUnit(const std::wstring& name) {
    std::wstring key;
    for (wchar_t ch : Lower(tools::Trim(name))) {
        if (ch == L' ' && (key.empty() || key.back() == L' ')) {
            continue;
        }
        key += ch;
    }
    for (int pass = 0; pass < 2 && !key.empty(); ++pass) {
        for (const Unit& unit : kUnits) {
            if (key == Lower(unit.symbol)) {
                return &unit;
            }
            for (const wchar_t* name = unit.names; *name;) {
                const wchar_t* end = wcschr(name, L'|');
                const size_t length = end ? static_cast<size_t>(end - name) : wcslen(name);
                if (key.size() == length && key.compare(0, length, name, length) == 0) {
                    return &unit;
                }
                if (!end) {
                    break;
                }
                name = end + 1;
            }
        }
        if (key.back() != L'.') {
            break;
        }
        key.pop_back();
    }
    return nullptr;
}

// The user's decimal point.
inline wchar_t DecimalPoint() {
    wchar_t point[4] = {};
    return GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, point, 4) > 0 && point[0] ? point[0] : L'.';
}

// A number at the start of text: "." or "," as the decimal point (in
// "1,000.5" the last one is), thousands grouped by spaces ("1 000"), the
// other mark ("1,000" in English) or several of one ("1.000.000"), an
// exponent ("1e3"). How many characters it took, or 0.
inline size_t ParseNumber(const std::wstring& text, double* value, std::string* normalized = nullptr) {
    size_t i = 0;
    std::wstring span;  // digits and marks, spaces left out
    if (i < text.size() && (text[i] == L'-' || text[i] == L'+')) {
        span += text[i++];
    }
    auto threeDigits = [&](size_t at) {
        return at + 3 <= text.size() && iswdigit(text[at]) && iswdigit(text[at + 1]) && iswdigit(text[at + 2]) &&
               (at + 3 == text.size() || !iswdigit(text[at + 3]));
    };
    bool digits = false;
    while (i < text.size()) {
        const wchar_t ch = text[i];
        if (ch >= L'0' && ch <= L'9') {
            span += ch;
            digits = true;
            ++i;
        } else if ((ch == L'.' || ch == L',') && i + 1 < text.size() && iswdigit(text[i + 1])) {
            span += ch;
            ++i;
        } else if ((ch == L' ' || ch == 0xA0 || ch == 0x202F || ch == L'\'') && digits && threeDigits(i + 1)) {
            ++i;  // a thousands group
        } else {
            break;
        }
    }
    if (!digits) {
        return 0;
    }
    // Which mark is the decimal point.
    const size_t lastDot = span.rfind(L'.'), lastComma = span.rfind(L',');
    wchar_t point = 0;
    if (lastDot != std::wstring::npos && lastComma != std::wstring::npos) {
        point = lastDot > lastComma ? L'.' : L',';
    } else if (lastDot != std::wstring::npos || lastComma != std::wstring::npos) {
        const wchar_t mark = lastDot != std::wstring::npos ? L'.' : L',';
        const size_t at = span.rfind(mark);
        const bool several = span.find(mark) != at;
        const bool groupLike = span.size() - at - 1 == 3 && mark != DecimalPoint();
        point = several || groupLike ? 0 : mark;
    }
    std::string ascii;
    for (wchar_t ch : span) {
        if (ch == point) {
            ascii += '.';
        } else if (ch != L'.' && ch != L',') {
            ascii += static_cast<char>(ch);
        }
    }
    // An exponent: e, a sign, digits.
    if (i < text.size() && (text[i] == L'e' || text[i] == L'E')) {
        size_t j = i + 1;
        std::string exponent = "e";
        if (j < text.size() && (text[j] == L'-' || text[j] == L'+')) {
            exponent += static_cast<char>(text[j++]);
        }
        const size_t digitsAt = j;
        while (j < text.size() && iswdigit(text[j])) {
            exponent += static_cast<char>(text[j++]);
        }
        if (j > digitsAt) {
            ascii += exponent;
            i = j;
        }
    }
    *value = strtod(ascii.c_str(), nullptr);
    if (normalized) *normalized = std::move(ascii);
    return i;
}

// Scientific notation, as 9.9e4: up to 6 significant digits.
inline std::wstring Scientific(double value) {
    if (value == 0 || std::isnan(value) || std::isinf(value)) {
        return value == 0 ? L"0" : L"Error";
    }
    int exponent = static_cast<int>(std::floor(std::log10(std::fabs(value))));
    double mantissa = value / std::pow(10.0, exponent);
    wchar_t text[64];
    swprintf_s(text, L"%.6g", mantissa);
    if (std::fabs(wcstod(text, nullptr)) >= 10) {  // rounded up to 10
        mantissa /= 10;
        ++exponent;
        swprintf_s(text, L"%.6g", mantissa);
    }
    std::wstring result = text;
    std::replace(result.begin(), result.end(), L'.', DecimalPoint());
    return result + L"e" + std::to_wstring(exponent);
}

// A result as people write it: whole numbers whole, others to 7 significant
// digits, the user's decimal point; scientific when too large or small for
// that.
inline std::wstring Format(double value) {
    if (std::isnan(value) || std::isinf(value)) {
        return L"Error";
    }
    const double magnitude = std::fabs(value);
    if (magnitude != 0 && (magnitude >= 1e15 || magnitude < 1e-4)) {
        return Scientific(value);
    }
    wchar_t text[64];
    if (value == std::round(value)) {
        swprintf_s(text, L"%.0f", value);
    } else {
        swprintf_s(text, L"%.7g", value);
    }
    std::wstring result = text;
    std::replace(result.begin(), result.end(), L'.', DecimalPoint());
    return result;
}

// Worth showing in scientific notation too: large or small, and not
// already shown that way (Format).
inline bool Large(double value) {
    const double magnitude = std::fabs(value);
    return (magnitude >= 1e4 || (magnitude != 0 && magnitude < 1e-3)) && Format(value) != Scientific(value);
}

inline Row MakeRow(std::wstring title, std::wstring subtitle, std::wstring copy, const wchar_t* glyph,
                   uint32_t color = 0) {
    Row r;
    r.title = std::move(title);
    r.subtitle = std::move(subtitle);
    r.copyText = std::move(copy);
    r.customGlyph = glyph;
    r.glyphColor = color;
    r.canRunAsAdmin = false;
    return r;
}

inline constexpr wchar_t kCalcGlyph[] = L"\uE1D0";
inline constexpr wchar_t kConvertGlyph[] = L"\uE88E";
inline constexpr wchar_t kDot[] = L" \u2022 ";

// Whether a unit typed is a unit from the settings: by its name, by what it
// stands for (NormalizeUnit), or as the same unit of kUnits ("kilometre",
// "km").
inline bool SameUnit(const std::wstring& typed, const std::wstring& configured) {
    if (Lower(tools::Trim(typed)) == Lower(tools::Trim(configured)) ||
        tools::NormalizeUnit(typed) == tools::NormalizeUnit(configured)) {
        return true;
    }
    const Unit* unit = FindUnit(typed);
    return unit && unit == FindUnit(configured);
}

// A conversion from the settings that kUnits does already: one of those the
// earlier default settings had, left as it was in someone's settings. One
// changed -- a decimal MB to GB, say -- is the user's, and stays.
inline bool Known(const picostart::CustomConversion& c) {
    static const wchar_t* const kOldDefaults[][3] = {
        {L"km", L"miles", L"x*0.621371"}, {L"c", L"\u00B0f", L"x*9/5+32"}, {L"kg", L"lbs", L"x*2.20462"},
        {L"m", L"feet", L"x*3.28084"},    {L"cm", L"in", L"x/2.54"},      {L"mb", L"gb", L"x/1024"},
    };
    std::wstring formula;
    for (wchar_t ch : Lower(c.formula)) {
        if (ch != L' ') {
            formula += ch;
        }
    }
    const std::wstring from = Lower(tools::Trim(c.fromUnit)), to = Lower(tools::Trim(c.toUnit));
    for (const auto& old : kOldDefaults) {
        if (from == old[0] && to == old[1] && formula == old[2]) {
            return true;
        }
    }
    return false;
}

// Runs a formula from the settings backwards: possible when it is linear,
// as a * x + b, which three points tell.
inline bool Invert(const std::wstring& formula, double y, double* x) {
    double f0 = 0, f1 = 0, f2 = 0;
    if (!tools::EvaluateConversionFormula(formula, 0, f0) || !tools::EvaluateConversionFormula(formula, 1, f1) ||
        !tools::EvaluateConversionFormula(formula, 2, f2)) {
        return false;
    }
    const double a = f1 - f0;
    if (a == 0 || std::fabs(f2 - (f0 + 2 * a)) > 1e-9 * std::max(1.0, std::fabs(f2))) {
        return false;
    }
    *x = (y - f0) / a;
    return true;
}

// The settings' conversions of a number with the unit typed: from it, and
// back to it where reciprocal.
inline void CustomRows(double number, const std::wstring& unit, const std::vector<picostart::CustomConversion>& customs,
                       std::vector<Row>* rows) {
    for (const picostart::CustomConversion& c : customs) {
        if (Known(c)) {
            continue;
        }
        double out = 0;
        if (SameUnit(unit, c.fromUnit) && tools::EvaluateConversionFormula(c.formula, number, out)) {
            const std::wstring result = Format(out) + L" " + c.toUnit;
            rows->push_back(MakeRow(Format(number) + L" " + c.fromUnit + L" = " + result,
                                    i18n::Label(c.category) + kDot + std::wstring(i18n::Text(i18n::Key::CopyHint))+L" \u2022 "+result, result, kConvertGlyph,
                                    KindColor(c.category)));
        }
        if (c.reciprocal && SameUnit(unit, c.toUnit) && Invert(c.formula, number, &out)) {
            const std::wstring result = Format(out) + L" " + c.fromUnit;
            rows->push_back(MakeRow(Format(number) + L" " + c.toUnit + L" = " + result,
                                    i18n::Label(c.category) + kDot + std::wstring(i18n::Text(i18n::Key::CopyHint))+L" \u2022 "+result, result, kConvertGlyph,
                                    KindColor(c.category)));
        }
    }
}

// Groups of `size` digits from the right, as 111 1111 1111.
inline std::wstring Grouped(const std::wstring& digits, size_t size) {
    std::wstring out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % size == 0) {
            out += L' ';
        }
        out += digits[i];
    }
    return out;
}

struct IntegerValue {
    uint64_t magnitude = 0;
    bool negative = false;
};

// Exact sign-and-magnitude parsing for every input base. Decimal notation is
// normalized by ParseNumber first, preserving existing locale/grouping rules.
// Fractions must resolve to whole numbers; no floating-point rounding is used.
inline bool ParseInteger(std::wstring_view text, IntegerValue* value, bool decimalNotation = false) {
    if (text.empty() || text.size() > 4096) return false;
    const bool negative = text.front() == L'-' || text.front() == L'\u2212';
    if (negative || text.front() == L'+') text.remove_prefix(1);
    if (text.empty()) return false;
    unsigned radix = 10;
    if (text.size() >= 2 && text[0] == L'0') {
        const auto mark = static_cast<wchar_t>(towlower(text[1]));
        radix = mark == L'x' ? 16 : mark == L'b' ? 2 : mark == L'o' ? 8 : 10;
        if (radix != 10) text.remove_prefix(2);
    }
    if (text.empty()) return false;
    uint64_t n = 0;
    const auto append = [&](unsigned digit) {
        if (digit >= radix || n > (std::numeric_limits<uint64_t>::max() - digit) / radix) return false;
        n = n * radix + digit;
        return true;
    };
    if (radix != 10 || !decimalNotation) {
        for (auto ch : text) {
            if (ch >= L'A' && ch <= L'F') ch += L'a' - L'A';
            const unsigned digit = ch >= L'0' && ch <= L'9' ? ch - L'0' :
                ch >= L'a' && ch <= L'f' ? ch - L'a' + 10 : 99;
            if (!append(digit)) return false;
        }
    } else {
        std::wstring digits;
        size_t at = 0;
        while (at < text.size() && text[at] >= L'0' && text[at] <= L'9') digits += text[at++];
        int fractional = 0;
        if (at < text.size() && text[at] == L'.') {
            ++at;
            while (at < text.size() && text[at] >= L'0' && text[at] <= L'9') {
                digits += text[at++];
                ++fractional;
            }
        }
        if (digits.empty()) return false;
        int exponent = 0;
        if (at < text.size() && (text[at] == L'e' || text[at] == L'E')) {
            ++at;
            const bool minus = at < text.size() && text[at] == L'-';
            if (at < text.size() && (minus || text[at] == L'+')) ++at;
            const auto start = at;
            while (at < text.size() && text[at] >= L'0' && text[at] <= L'9')
                exponent = std::min(8192, exponent * 10 + (text[at++] - L'0'));
            if (at == start) return false;
            if (minus) exponent = -exponent;
        }
        if (at != text.size()) return false;
        const auto first = digits.find_first_not_of(L'0');
        if (first == digits.npos) { *value = {}; return true; }
        digits.erase(0, first);
        int power = exponent - fractional;
        if (power < 0) {
            const auto removed = static_cast<size_t>(-power);
            if (removed > digits.size() ||
                digits.find_first_not_of(L'0', digits.size() - removed) != digits.npos) return false;
            digits.resize(digits.size() - removed);
            power = 0;
        }
        if (digits.size() + static_cast<size_t>(power) > 20) return false;
        for (auto ch : digits) if (!append(ch - L'0')) return false;
        while (power-- > 0) if (!append(0)) return false;
    }
    *value = {n, negative && n != 0};
    return true;
}

// A whole number in other bases: 2047 = 0x7FF = 0b111 1111 1111 = 0o3777.
// A minus sign is retained in each base rather than implying a bit width.
inline void RadixRows(IntegerValue number, std::vector<Row>* rows) {
    const auto n = static_cast<unsigned long long>(number.magnitude);
    wchar_t hex[32], oct[32];
    swprintf_s(hex, L"%llX", n);
    swprintf_s(oct, L"%llo", n);
    std::wstring bin;
    for (unsigned long long v = n; v || bin.empty(); v >>= 1) {
        bin.insert(bin.begin(), (v & 1) ? L'1' : L'0');
    }
    const std::wstring sign = number.negative && n ? L"-" : L"";
    const std::wstring hexCopy = sign + L"0x" + hex;
    const std::wstring hexText = sign + L"0x" + (wcslen(hex) > 8 ? Grouped(hex, 4) : hex);
    rows->push_back(MakeRow(sign + std::to_wstring(n) + L" = " + hexText + L" (Hex) = " + sign + L"0b" + Grouped(bin, 4) + L" (Bin) = " + sign + L"0o" + oct +
                                L" (Oct)",
                            std::wstring(i18n::Text(i18n::Key::BaseRadix)) + kDot + std::wstring(i18n::Text(i18n::Key::CopyHint))+L" \u2022 "+hexCopy,
                            hexCopy, kConvertGlyph, KindColor(L"Base Radix")));
}

// Asks for other bases: "hex", "to binary", "in oct".
inline bool BaseWords(std::wstring text) {
    text = Lower(tools::Trim(text));
    for (const wchar_t* lead : {L"to ", L"in ", L"as "}) {
        if (text.starts_with(lead)) {
            text = tools::Trim(text.substr(wcslen(lead)));
        }
    }
    for (const wchar_t* word : {L"hex", L"hexadecimal", L"bin", L"binary", L"oct", L"octal", L"base", L"bases", L"radix"}) {
        if (text == word) {
            return true;
        }
    }
    return false;
}

// A number with a unit, and maybe a target: "100 km", "100 km to mi".
inline bool ConversionRows(double number, const std::wstring& text, const std::vector<picostart::CustomConversion>& customs,
                           std::vector<Row>* rows) {
    const Unit* from = nullptr;
    const Unit* to = nullptr;
    std::wstring unitText = text;
    const std::wstring lower = Lower(text);
    for (const wchar_t* separator : {L" to ", L" in ", L" into ", L" as ", L"->", L"\u2192", L"="}) {
        for (size_t at = lower.find(separator); at != std::wstring::npos && !to;
             at = lower.find(separator, at + 1)) {
            const Unit* left = FindUnit(text.substr(0, at));
            const Unit* right = FindUnit(text.substr(at + wcslen(separator)));
            if (left && right && wcscmp(left->kind, right->kind) == 0) {
                from = left;
                to = right;
                unitText = tools::Trim(text.substr(0, at));
            }
        }
    }
    if (!from) {
        from = FindUnit(text);
    }
    const size_t before = rows->size();
    if (from) {
        const double base = number * from->factor + from->offset;
        const std::wstring source = Format(number) + L" " + from->symbol;
        const uint32_t color = KindColor(from->kind);
        std::vector<std::wstring> results;
        for (const Unit& unit : kUnits) {
            if (to ? &unit != to : (!unit.usual || &unit == from || wcscmp(unit.kind, from->kind) != 0)) {
                continue;
            }
            results.push_back(Format((base - unit.offset) / unit.factor) + L" " + unit.symbol);
        }
        if (results.size() > 1) {
            // All of them on one line first.
            std::wstring all = source;
            for (const std::wstring& result : results) {
                all += L" = " + result;
            }
            rows->push_back(MakeRow(all, i18n::Label(from->kind) + std::wstring(kDot) + i18n::Text(i18n::Key::CopyHint), all,
                                    kConvertGlyph, color));
        }
        for (const std::wstring& result : results) {
            rows->push_back(MakeRow(source + L" = " + result,
                                    i18n::Label(from->kind) + std::wstring(kDot) + std::wstring(i18n::Text(i18n::Key::CopyHint))+L" \u2022 "+result, result,
                                    kConvertGlyph, color));
        }
    }
    if (!to) {
        CustomRows(number, unitText, customs, rows);
    }
    return rows->size() > before;
}

// Not a sum, though it would work out as one: a name, as of a file -- a
// resolution (1920x1080), a date (2024-01-01, 01.02.2024), a span of years
// (2024-2025).
inline bool LooksLikeName(const std::wstring& text) {
    for (size_t i = 1; i + 1 < text.size(); ++i) {
        if ((text[i] == L'x' || text[i] == L'X') && iswdigit(text[i - 1]) && iswdigit(text[i + 1])) {
            return true;
        }
    }
    if (text.find_first_not_of(L"0123456789-./") != std::wstring::npos) {
        return false;
    }
    const size_t marks = std::count_if(text.begin(), text.end(), [](wchar_t ch) { return ch == L'-' || ch == L'.' || ch == L'/'; });
    if (marks >= 2) {
        return true;
    }
    const size_t dash = text.find(L'-');
    return marks == 1 && dash == 4 && (text.size() - dash - 1 == 2 || text.size() - dash - 1 == 4);
}

// The rows for what was typed, when it is something to work out; none when
// it is not.
inline std::vector<Row> Rows(const std::wstring& input,
                             const std::vector<picostart::CustomConversion>& unitConversions = {}) {
    std::vector<Row> rows;
    const std::wstring arg = tools::Trim(input);
    if (arg.find_first_of(L"0123456789") == std::wstring::npos) {
        return rows;  // "e", "pi": words, not sums
    }
    IntegerValue integer;
    if (ParseInteger(arg, &integer)) {
        RadixRows(integer, &rows);
        return rows;
    }
    auto unsignedArg = std::wstring_view(arg);
    if (!unsignedArg.empty() && (unsignedArg.front() == L'-' || unsignedArg.front() == L'+' || unsignedArg.front() == L'\u2212'))
        unsignedArg.remove_prefix(1);
    // Do not reinterpret a malformed/overflowing based literal as a rounded
    // floating-point expression. Based arithmetic still uses the calculator.
    if (unsignedArg.size() >= 2 && unsignedArg.front() == L'0' &&
        std::wstring_view(L"xXbBoO").find(unsignedArg[1]) != std::wstring_view::npos &&
        unsignedArg.find_first_of(L"+-*/^()%") == std::wstring_view::npos) return rows;
    double number = 0;
    std::string normalized;
    const size_t used = ParseNumber(arg, &number, &normalized);
    const std::wstring rest = tools::Trim(arg.substr(used));
    if (used && (used == arg.size() || BaseWords(rest))) {
        if ((used != arg.size() || !LooksLikeName(arg)) &&
            ParseInteger(std::wstring(normalized.begin(), normalized.end()), &integer, true)) RadixRows(integer, &rows);
        return rows;
    }
    const std::vector<picostart::CustomConversion>& customs = unitConversions;
    if (used && used < arg.size()) {
        // A one-letter unit right after the number is a name: 3d, 4k, 5g.
        const bool spaced = arg[used] == L' ';
        if ((spaced || rest.size() > 1) && ConversionRows(number, rest, customs, &rows)) {
            return rows;
        }
    }
    double value = 0;
    if (used < arg.size() && !LooksLikeName(arg) && tools::EvaluateMath(arg, value)) {  // a sum, not a number alone
        rows.push_back(MakeRow(L"= " + Format(value), arg + kDot + i18n::Text(i18n::Key::CopyResultHint), Format(value),
                               kCalcGlyph));
        if (Large(value)) {
            rows.push_back(MakeRow(L"= " + Scientific(value),
                                   std::wstring(i18n::Text(i18n::Key::Scientific)) + kDot + std::wstring(i18n::Text(i18n::Key::CopyHint))+L" \u2022 "+Scientific(value),
                                   Scientific(value), kCalcGlyph));
        }
    }
    return rows;
}

}  // namespace calc
