/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace tools {

inline bool CopyTextToClipboard(const std::wstring& text) {
    if (!OpenClipboard(nullptr)) {
        return false;
    }
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        void* pMem = GlobalLock(hMem);
        if (pMem) {
            memcpy(pMem, text.c_str(), bytes);
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        }
    }
    CloseClipboard();
    return true;
}

inline std::wstring FormatCleanNumber(double val) {
    if (std::isnan(val) || std::isinf(val)) {
        return L"Error";
    }
    // Check if effectively integer
    double rounded = std::round(val);
    if (std::abs(val - rounded) < 1e-9 && std::abs(val) < 1e15) {
        return std::to_wstring(static_cast<long long>(rounded));
    }
    // Decimal formatting
    wchar_t buf[64];
    swprintf_s(buf, L"%.6f", val);
    std::wstring s = buf;
    while (!s.empty() && s.back() == L'0') s.pop_back();
    if (!s.empty() && s.back() == L'.') s.pop_back();
    return s;
}

inline std::wstring ToLower(const std::wstring& str) {
    std::wstring res = str;
    for (auto& c : res) c = static_cast<wchar_t>(towlower(c));
    return res;
}

inline std::wstring Trim(const std::wstring& str) {
    size_t first = str.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return L"";
    size_t last = str.find_last_not_of(L" \t\r\n");
    return str.substr(first, (last - first + 1));
}

// ---------------------------------------------------------------------------
// 4. Math Expression Evaluator
// ---------------------------------------------------------------------------
namespace detail {

struct Token {
    enum Type { Number, Plus, Minus, Mul, Div, Mod, Percent, Pow, LParen, RParen, End, Ident } type;
    double value = 0.0;
    std::wstring text;
};

inline bool IsIdentChar(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c == L'_');
}

inline std::vector<Token> Tokenize(const std::wstring& expr) {
    std::vector<Token> tokens;
    size_t i = 0;
    size_t n = expr.size();

    while (i < n) {
        wchar_t c = expr[i];
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n') {
            i++;
            continue;
        }

        // Check for Hex prefix: 0x or 0X
        if (c == L'0' && i + 1 < n && (expr[i + 1] == L'x' || expr[i + 1] == L'X')) {
            size_t start = i + 2;
            size_t end = start;
            while (end < n && iswxdigit(expr[end])) end++;
            if (end > start) {
                std::wstring hexStr = expr.substr(start, end - start);
                wchar_t* pEnd = nullptr;
                unsigned long long val = wcstoull(hexStr.c_str(), &pEnd, 16);
                tokens.push_back({Token::Number, static_cast<double>(val), L""});
                i = end;
                continue;
            }
        }

        // Both decimal separators are accepted; grouping separators are not.
        if (iswdigit(c) || ((c == L'.' || c == L',') && i + 1 < n && iswdigit(expr[i + 1]))) {
            size_t start = i;
            while (i < n && (iswdigit(expr[i]) || expr[i] == L'.' || expr[i] == L',')) i++;
            // Scientific notation: e+10, e-5
            if (i < n && (expr[i] == L'e' || expr[i] == L'E')) {
                i++;
                if (i < n && (expr[i] == L'+' || expr[i] == L'-')) i++;
                while (i < n && iswdigit(expr[i])) i++;
            }
            std::wstring numStr = expr.substr(start, i - start);
            std::replace(numStr.begin(), numStr.end(), L',', L'.');
            wchar_t* pEnd = nullptr;
            double val = wcstod(numStr.c_str(), &pEnd);
            if (pEnd == numStr.c_str() || *pEnd || !std::isfinite(val)) return {};
            tokens.push_back({Token::Number, val, L""});
            continue;
        }

        // Operators & Parens
        if (c == L'+') { tokens.push_back({Token::Plus}); i++; continue; }
        if (c == L'-' || c == L'\u2212') { tokens.push_back({Token::Minus}); i++; continue; }
        if (c == L'*' || c == L'\u00D7' || c == L'\u00B7') { tokens.push_back({Token::Mul}); i++; continue; }
        if (c == L'x' || c == L'X') {
            // Can be multiply if preceded by a number or closing paren, and followed by whitespace or number
            if (!tokens.empty() && (tokens.back().type == Token::Number || tokens.back().type == Token::RParen)) {
                tokens.push_back({Token::Mul});
                i++;
                continue;
            }
        }
        if (c == L'/' || c == L'\u00F7') { tokens.push_back({Token::Div}); i++; continue; }
        if (c == L'%') { tokens.push_back({Token::Mod}); i++; continue; }
        if (c == L'\u03C0') { tokens.push_back({Token::Number, 3.14159265358979323846}); i++; continue; }
        if (c == L'\u221A') { tokens.push_back({Token::Ident, 0.0, L"sqrt"}); i++; continue; }
        if (c == L'^') { tokens.push_back({Token::Pow}); i++; continue; }
        if (c == L'(') { tokens.push_back({Token::LParen}); i++; continue; }
        if (c == L')') { tokens.push_back({Token::RParen}); i++; continue; }

        // Identifiers / function names / constants
        if (IsIdentChar(c)) {
            size_t start = i;
            while (i < n && IsIdentChar(expr[i])) i++;
            std::wstring word = ToLower(expr.substr(start, i - start));
            if (word == L"pi") {
                tokens.push_back({Token::Number, 3.14159265358979323846, L""});
            } else if (word == L"e") {
                tokens.push_back({Token::Number, 2.71828182845904523536, L""});
            } else {
                tokens.push_back({Token::Ident, 0.0, word});
            }
            continue;
        }

        // Unrecognized character -> cannot parse
        return {};
    }

    tokens.push_back({Token::End});
    // Keep binary remainder (10 % 3), but allow postfix percentages (10% * 7).
    // A following operand selects remainder; an operator/end selects percent.
    for (size_t j = 0; j + 1 < tokens.size(); ++j) {
        if (tokens[j].type != Token::Mod) continue;
        const auto next = tokens[j + 1].type;
        if (next != Token::Number && next != Token::Ident && next != Token::LParen)
            tokens[j].type = Token::Percent;
    }
    return tokens;
}

class Parser {
   public:
    explicit Parser(std::vector<Token> t) : tokens(std::move(t)), pos(0) {}

    bool Parse(double& result) {
        if (tokens.empty() || tokens.front().type == Token::End) return false;
        try {
            result = ParseExpression();
            return Current().type == Token::End && !std::isnan(result) && !std::isinf(result);
        } catch (...) {
            return false;
        }
    }

   private:
    const std::vector<Token> tokens;
    size_t pos;
    unsigned depth = 0;
    class DepthGuard {
        unsigned& value;
       public:
        explicit DepthGuard(unsigned& current) : value(current) {
            if (value >= 128) throw false;
            ++value;
        }
        ~DepthGuard() { --value; }
    };

    const Token& Current() const {
        return (pos < tokens.size()) ? tokens[pos] : tokens.back();
    }

    void Consume() {
        if (pos < tokens.size()) pos++;
    }

    // Expression = Term (('+' | '-') Term)*
    double ParseExpression() {
        double left = ParseTerm();
        while (true) {
            if (Current().type == Token::Plus) {
                Consume();
                left += ParseTerm();
            } else if (Current().type == Token::Minus) {
                Consume();
                left -= ParseTerm();
            } else {
                break;
            }
        }
        return left;
    }

    // Term = Power (('*' | '/' | '%') Power)*
    double ParseTerm() {
        double left = ParsePower();
        while (true) {
            if (Current().type == Token::Mul) {
                Consume();
                left *= ParsePower();
            } else if (Current().type == Token::Div) {
                Consume();
                double right = ParsePower();
                if (std::abs(right) < 1e-15) throw false;
                left /= right;
            } else if (Current().type == Token::Mod) {
                Consume();
                double right = ParsePower();
                if (std::abs(right) < 1e-15) throw false;
                left = std::fmod(left, right);
            } else {
                break;
            }
        }
        return left;
    }

    // Power = Factor ('^' Factor)*
    double ParsePower() {
        DepthGuard guard(depth);
        double left = ParseFactor();
        if (Current().type == Token::Pow) {
            Consume();
            double right = ParsePower(); // right associative
            left = std::pow(left, right);
        }
        return left;
    }

    // Factor = ('+' | '-')? Primary
    double ParseFactor() {
        DepthGuard guard(depth);
        if (Current().type == Token::Plus) {
            Consume();
            return ParseFactor();
        }
        if (Current().type == Token::Minus) {
            Consume();
            return -ParseFactor();
        }
        double value = ParsePrimary();
        if (Current().type == Token::Percent) {
            Consume();
            value /= 100.0;
        }
        return value;
    }

    // Primary = Number | '(' Expression ')' | Ident '(' Expression ')'
    double ParsePrimary() {
        const Token& cur = Current();
        if (cur.type == Token::Number) {
            double v = cur.value;
            Consume();
            return v;
        }
        if (cur.type == Token::LParen) {
            Consume();
            double v = ParseExpression();
            if (Current().type != Token::RParen) throw false;
            Consume();
            return v;
        }
        if (cur.type == Token::Ident) {
            std::wstring fn = cur.text;
            Consume();
            if (Current().type != Token::LParen) throw false;
            Consume();
            double arg = ParseExpression();
            if (Current().type != Token::RParen) throw false;
            Consume();

            if (fn == L"sqrt") {
                if (arg < 0.0) throw false;
                return std::sqrt(arg);
            } else if (fn == L"cbrt") {
                return std::cbrt(arg);
            } else if (fn == L"abs") {
                return std::abs(arg);
            } else if (fn == L"sin") {
                return std::sin(arg);
            } else if (fn == L"cos") {
                return std::cos(arg);
            } else if (fn == L"tan") {
                return std::tan(arg);
            } else if (fn == L"log" || fn == L"log10") {
                if (arg <= 0.0) throw false;
                return std::log10(arg);
            } else if (fn == L"ln") {
                if (arg <= 0.0) throw false;
                return std::log(arg);
            } else if (fn == L"round") {
                return std::round(arg);
            } else if (fn == L"floor") {
                return std::floor(arg);
            } else if (fn == L"ceil") {
                return std::ceil(arg);
            }
            throw false;
        }
        throw false;
    }
};

} // namespace detail

inline bool IsStandaloneNumber(const std::wstring& input, double& outNum) {
    std::wstring t = Trim(input);
    if (t.empty()) return false;

    wchar_t* pEnd = nullptr;
    double val = wcstod(t.c_str(), &pEnd);
    if (pEnd && *pEnd == L'\0' && pEnd != t.c_str()) {
        outNum = val;
        return true;
    }
    return false;
}

inline bool EvaluateMath(const std::wstring& input, double& outResult) {
    // Pasted search text can be arbitrarily long. Bound both parsing and the
    // recursive percentage syntax before allocating tokens or using the stack.
    if (input.size() > 4096) return false;
    static thread_local unsigned depth = 0;
    if (depth >= 64) return false;
    struct Scope {
        unsigned& value;
        explicit Scope(unsigned& current) : value(current) { ++value; }
        ~Scope() { --value; }
    } scope(depth);
    std::wstring trimmed = Trim(input);
    if (trimmed.empty()) return false;

    // Handle "X% of Y" pattern
    std::wstring lower = ToLower(trimmed);
    size_t ofPos = lower.find(L"% of ");
    if (ofPos != std::wstring::npos) {
        std::wstring part1 = Trim(trimmed.substr(0, ofPos));
        std::wstring part2 = Trim(trimmed.substr(ofPos + 5));
        double pct = 0, base = 0;
        auto evalVal = [](const std::wstring& s, double& val) -> bool {
            if (IsStandaloneNumber(s, val)) return true;
            return EvaluateMath(s, val);
        };
        if (evalVal(part1, pct) && evalVal(part2, base)) {
            outResult = (pct / 100.0) * base;
            return std::isfinite(outResult);
        }
    }

    auto tokens = detail::Tokenize(trimmed);
    if (tokens.size() <= 1) return false;

    // Ensure it contains at least one operator or function or paren, not just a standalone number
    bool hasOperator = false;
    for (const auto& t : tokens) {
        if (t.type != detail::Token::Number && t.type != detail::Token::End) {
            hasOperator = true;
            break;
        }
    }
    if (!hasOperator) return false;

    detail::Parser parser(std::move(tokens));
    return parser.Parse(outResult);
}

inline bool EvaluateConversionFormula(const std::wstring& formula, double n, double& outResult) {
    std::wstring expr = Trim(formula);
    if (expr.empty()) return false;

    // Check if formula is just a numeric multiplier (e.g. "0.621371")
    wchar_t* pEnd = nullptr;
    double mult = wcstod(expr.c_str(), &pEnd);
    if (pEnd && *pEnd == L'\0' && pEnd != expr.c_str()) {
        outResult = n * mult;
        return true;
    }

    std::wstring nStr = FormatCleanNumber(n);
    if (n < 0) nStr = L"(" + nStr + L")";

    auto replaceAll = [](std::wstring& s, const std::wstring& from, const std::wstring& to) {
        size_t pos = 0;
        while ((pos = s.find(from, pos)) != std::wstring::npos) {
            s.replace(pos, from.length(), to);
            pos += to.length();
        }
    };

    replaceAll(expr, L"{n}", nStr);
    replaceAll(expr, L"{N}", nStr);
    replaceAll(expr, L"{x}", nStr);
    replaceAll(expr, L"{X}", nStr);

    for (size_t i = 0; i < expr.size(); ++i) {
        if (expr[i] == L'x' || expr[i] == L'X') {
            bool leftOk = (i == 0 || (!iswalnum(expr[i - 1]) && expr[i - 1] != L'_'));
            bool rightOk = (i + 1 == expr.size() || (!iswalnum(expr[i + 1]) && expr[i + 1] != L'_'));
            if (leftOk && rightOk) {
                expr.replace(i, 1, nStr);
                i += nStr.size() - 1;
            }
        }
    }

    return EvaluateMath(expr, outResult);
}

// ---------------------------------------------------------------------------
// 5. Standalone Number & Multi-Unit Conversions (/c)
// ---------------------------------------------------------------------------
inline std::wstring NormalizeUnit(const std::wstring& unitRaw) {
    std::wstring u = ToLower(Trim(unitRaw));
    if (u == L"c" || u == L"\u00B0c" || u == L"celsius") return L"c";
    if (u == L"f" || u == L"\u00B0f" || u == L"fahrenheit") return L"f";
    if (u == L"k" || u == L"kelvin") return L"k";
    if (u == L"km" || u == L"kilometer" || u == L"kilometers") return L"km";
    if (u == L"mi" || u == L"mile" || u == L"miles") return L"miles";
    if (u == L"m" || u == L"meter" || u == L"meters") return L"m";
    if (u == L"cm" || u == L"centimeter" || u == L"centimeters") return L"cm";
    if (u == L"mm" || u == L"millimeter" || u == L"millimeters") return L"mm";
    if (u == L"in" || u == L"inch" || u == L"inches" || u == L"\"") return L"in";
    if (u == L"ft" || u == L"foot" || u == L"feet" || u == L"'") return L"feet";
    if (u == L"yd" || u == L"yard" || u == L"yards") return L"yd";
    if (u == L"kg" || u == L"kilo" || u == L"kilogram" || u == L"kilograms") return L"kg";
    if (u == L"lb" || u == L"lbs" || u == L"pound" || u == L"pounds") return L"lbs";
    if (u == L"g" || u == L"gram" || u == L"grams") return L"g";
    if (u == L"oz" || u == L"ounce" || u == L"ounces") return L"oz";
    if (u == L"kmh" || u == L"km/h" || u == L"kph") return L"km/h";
    if (u == L"mph") return L"mph";
    if (u == L"b" || u == L"bytes" || u == L"byte") return L"bytes";
    if (u == L"kb" || u == L"kilobyte" || u == L"kilobytes") return L"kb";
    if (u == L"mb" || u == L"megabyte" || u == L"megabytes") return L"mb";
    if (u == L"gb" || u == L"gigabyte" || u == L"gigabytes") return L"gb";
    if (u == L"tb" || u == L"terabyte" || u == L"terabytes") return L"tb";
    if (u == L"s" || u == L"sec" || u == L"second" || u == L"seconds") return L"s";
    if (u == L"min" || u == L"minute" || u == L"minutes") return L"min";
    if (u == L"h" || u == L"hr" || u == L"hrs" || u == L"hour" || u == L"hours") return L"hours";
    if (u == L"d" || u == L"day" || u == L"days") return L"days";
    if (u == L"l" || u == L"liter" || u == L"liters") return L"l";
    if (u == L"gal" || u == L"gallon" || u == L"gallons") return L"gal";
    if (u == L"bar") return L"bar";
    if (u == L"psi") return L"psi";
    if (u == L"kw") return L"kw";
    if (u == L"hp") return L"hp";
    return u;
}

}  // namespace tools
