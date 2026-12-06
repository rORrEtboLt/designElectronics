// designElectronics — small text helpers for messages with values in them.
#pragma once
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

// "Matched {0} of {1} pins" with {0}…{9} replaced by args; "{{" and "}}" give literal braces.
inline std::string fillText(const std::string& pattern, std::initializer_list<std::string> args) {
    std::vector<std::string> a(args);
    std::string out;
    for (size_t i = 0; i < pattern.size(); i++) {
        char c = pattern[i];
        if ((c == '{' || c == '}') && i + 1 < pattern.size() && pattern[i + 1] == c) { out += c; i++; continue; }
        if (c == '{' && i + 2 < pattern.size() && pattern[i + 1] >= '0' && pattern[i + 1] <= '9' && pattern[i + 2] == '}') {
            size_t k = (size_t)(pattern[i + 1] - '0');
            if (k < a.size()) out += a[k];
            i += 2;
            continue;
        }
        out += c;
    }
    return out;
}

// Number for messages, independent of the C locale ("%.2f" style).
inline std::string num(double v, int decimals = 0) {
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", decimals, v);
    std::string s = b;
    for (char& ch : s) if (ch == ',') ch = '.';
    return s;
}

// "1 part" / "3 parts": {0} in either form is n.
inline std::string pluralText(const std::string& one, const std::string& other, long long n) {
    return fillText(n == 1 ? one : other, {std::to_string(n)});
}
