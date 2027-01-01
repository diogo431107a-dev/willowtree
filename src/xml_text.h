// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// Shared by the readers and the writer.
#pragma once
#include <string>
#include <string_view>

namespace willow {

inline constexpr std::string_view kWillowNamespace = "urn:willowtree";

// Escapes text for a double-quoted attribute or for element content.
inline void appendEscaped(std::string& out, std::string_view s) {
    size_t from = 0;
    for (size_t i = 0; i < s.size(); i++) {
        const char* as;
        switch (s[i]) {
            case '&': as = "&amp;"; break;
            case '<': as = "&lt;"; break;
            case '>': as = "&gt;"; break;
            case '"': as = "&quot;"; break;
            case '\n': as = "&#10;"; break;
            case '\t': as = "&#9;"; break;
            case '\r': as = "&#13;"; break;
            default: continue;
        }
        out.append(s, from, i - from);
        out += as;
        from = i + 1;
    }
    out.append(s, from);
}

// Any file as clean UTF-8 without a byte order mark. `repaired` counts what had to be changed.
// An encoding named at the start of the text counts only in XML.
std::string toUtf8(std::string data, size_t& repaired, bool xml = true);

}  // namespace willow
