// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
#include <algorithm>
#include <charconv>

#include "willow_file.h"
#include "xml_text.h"

namespace willow {

bool writeOutline(const Outline& o, Format format, const Sink& sink, ItemId top, ItemId last) {
    if (!last) last = top;
    const ItemId above = o[top].parent;
    const bool willow = format == Format::Willow;
    constexpr size_t kBuffer = 1 << 20;
    std::string b;
    b.reserve(kBuffer + (1 << 16));

    b += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<opml version=\"2.0\"";
    b += o.rootAttrs;
    const bool position = willow && !top && (o.cursor || o.zoom);
    if (position) {
        if (o.rootAttrs.find(" xmlns:willow=") == std::string::npos) {
            b += " xmlns:willow=\"";
            b += kWillowNamespace;
            b += '"';
        }
    }
    b += ">\n<head>\n  <title>";
    appendEscaped(b, o.title);
    // Yggdrasil reads the text as it is when it sees this, and as HTML otherwise.
    b += "</title>\n  <flavor>dynalist</flavor>\n";
    b += o.headExtra;
    if (position) {
        uint32_t n = 0, cursor = 0, zoom = 0;
        for (ItemId id = o[0].first; id; id = o.following(id)) {
            n++;
            if (id == o.cursor) cursor = n;
            if (id == o.zoom) zoom = n;
        }
        b += "  <willow:position item=\"" + std::to_string(cursor) + "\" zoom=\"" + std::to_string(zoom) +
             "\"/>\n";
    }
    b += "</head>\n<body>\n";

    auto indent = [&](size_t depth) { b.append(2 * std::min<size_t>(depth, 50), ' '); };
    size_t depth = 1;
    ItemId id = top ? top : o[0].first;
    while (id) {
        const Item& item = o[id];
        indent(depth);
        b += "<outline text=\"";
        appendEscaped(b, item.text());
        b += '"';
        if (item.extra && !o.note(id).empty()) {
            b += " _note=\"";
            appendEscaped(b, o.note(id));
            b += '"';
        }
        if (item.flags & kComplete) b += " complete=\"true\"";
        if (willow) {
            if (item.flags & kCollapsed) b += " collapsed=\"true\"";
            if (item.created) b += " created=\"" + formatDate(item.created) + '"';
            if (item.changed) b += " changed=\"" + formatDate(item.changed) + '"';
        }
        if (item.extra) b += o.attrs(id);

        if (item.first) {
            b += ">\n";
            id = item.first;
            depth++;
        } else {
            b += "/>\n";
            while (id != last && !o[id].next && o[id].parent != above) {
                id = o[id].parent;
                indent(--depth);
                b += "</outline>\n";
            }
            id = id == last ? 0 : o[id].next;
        }
        if (b.size() >= kBuffer) {
            if (!sink(b.data(), b.size())) return false;
            b.clear();
        }
    }
    b += "</body>\n</opml>\n";
    return sink(b.data(), b.size());
}

std::string outlineToString(const Outline& o, Format format, ItemId top, ItemId last) {
    std::string out;
    writeOutline(o, format, [&](const char* p, size_t n) { return out.append(p, n), true; }, top, last);
    return out;
}

// ---- Dates ------------------------------------------------------------------

static int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = unsigned(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + int64_t(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}

std::string formatDate(uint32_t minutes) {
    int64_t z = minutes / 1440 + 719468;
    int64_t era = z / 146097;
    unsigned doe = unsigned(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    unsigned y = unsigned(yoe + era * 400) + (m <= 2), t = minutes % 1440;
    std::string s = "0000-00-00T00:00Z";
    auto put = [&](size_t at, unsigned v, int digits) {
        for (int i = digits - 1; i >= 0; i--, v /= 10) s[at + i] = char('0' + v % 10);
    };
    put(0, y, 4), put(5, m, 2), put(8, d, 2), put(11, t / 60, 2), put(14, t % 60, 2);
    return s;
}

// Reads 2027-01-01T09:10Z, with optional seconds and offset, and the older
// "Fri, 01 Jan 2027 09:10:00 GMT" that OPML uses.
uint32_t parseDate(std::string_view s) {
    size_t i = 0;
    bool ok = true;
    auto spaces = [&] { while (i < s.size() && s[i] == ' ') i++; };
    auto number = [&](int most) {
        int v = 0, n = 0;
        while (n < most && i < s.size() && s[i] >= '0' && s[i] <= '9') v = v * 10 + (s[i++] - '0'), n++;
        ok &= n > 0;
        return v;
    };
    auto take = [&](char c) { return i < s.size() && s[i] == c ? (i++, true) : false; };
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, offset = 0;
    bool iso = s.size() >= 10 && s[4] == '-' && s[7] == '-';
    if (iso) {
        y = number(4), take('-'), mo = number(2), take('-'), d = number(2);
        if (!take('T')) spaces();
    } else {
        size_t comma = s.find(',');
        if (comma != s.npos) i = comma + 1;
        spaces(), d = number(2), spaces();
        static constexpr std::string_view months = "JanFebMarAprMayJunJulAugSepOctNovDec";
        size_t at = s.size() >= i + 3 ? months.find(s.substr(i, 3)) : months.npos;
        if (at == months.npos || at % 3) return 0;
        mo = int(at / 3) + 1;
        i += 3, spaces();
        y = number(4), spaces();
        if (y < 100) y += y < 70 ? 2000 : 1900;
    }
    if (i < s.size()) {
        h = number(2), ok &= take(':'), mi = number(2);
        if (take(':')) {
            number(2);
            if (take('.')) number(9);
        }
        spaces();
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
            int sign = s[i++] == '-' ? -1 : 1, oh = number(2);
            take(':');
            offset = sign * (oh * 60 + number(2));
        } else if (i < s.size()) {
            std::string_view zone = s.substr(i);
            ok &= zone == "Z" || zone == "GMT" || zone == "UT" || zone == "UTC";
        }
    }
    static constexpr int days[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (!ok || mo < 1 || mo > 12 || d < 1 || d > days[mo - 1] || h > 23 || mi > 59) return 0;
    int64_t minutes = daysFromCivil(y, unsigned(mo), unsigned(d)) * 1440 + h * 60 + mi - offset;
    return minutes > 0 && minutes < UINT32_MAX ? uint32_t(minutes) : 0;
}

}  // namespace willow
