// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
#include "outline.h"

#include <algorithm>
#include <stdexcept>

namespace willow {

std::string_view TextPool::add(std::string_view s) {
    if (s.empty()) return {"", 0};
    constexpr size_t kBlock = 1 << 20;
    if (s.size() > left_) {
        if (s.size() > kBlock / 4) {  // large text gets a block of its own
            blocks_.push_back(std::make_unique_for_overwrite<char[]>(s.size()));
            std::memcpy(blocks_.back().get(), s.data(), s.size());
            return {blocks_.back().get(), s.size()};
        }
        blocks_.push_back(std::make_unique_for_overwrite<char[]>(kBlock));
        at_ = blocks_.back().get();
        left_ = kBlock;
    }
    char* p = at_;
    std::memcpy(p, s.data(), s.size());
    at_ += s.size();
    left_ -= s.size();
    return {p, s.size()};
}

Outline::Outline() {
    blocks_.push_back(std::make_unique<Item[]>(size_t(1) << kShift));
    used_ = 1;
    extras_.emplace_back();
}

ItemId Outline::create() {
    if (used_ == UINT32_MAX) throw std::length_error("too many items");
    ItemId id = used_++;
    if ((id >> kShift) == blocks_.size())
        blocks_.push_back(std::make_unique<Item[]>(size_t(1) << kShift));
    return id;
}

void Outline::link(ItemId id, ItemId parent, ItemId prev) {
    Item& item = (*this)[id];
    Item& up = (*this)[parent];
    item.parent = parent;
    item.prev = prev;
    item.next = prev ? (*this)[prev].next : up.first;
    (prev ? (*this)[prev].next : up.first) = id;
    (item.next ? (*this)[item.next].prev : up.last) = id;
}

void Outline::unlink(ItemId id) {
    Item& item = (*this)[id];
    Item& up = (*this)[item.parent];
    (item.prev ? (*this)[item.prev].next : up.first) = item.next;
    (item.next ? (*this)[item.next].prev : up.last) = item.prev;
    item.parent = item.prev = item.next = 0;
}

ItemId Outline::append(ItemId parent) {
    ItemId id = create();
    link(id, parent, (*this)[parent].last);
    return id;
}

Extra& Outline::extraOf(ItemId id) {
    Item& item = (*this)[id];
    if (!item.extra) {
        item.extra = uint32_t(extras_.size());
        extras_.emplace_back();
    }
    return extras_[item.extra];
}

static std::string_view checkedLength(std::string_view s) {
    if (s.size() > UINT32_MAX) throw std::length_error("text too long");
    return s;
}

void Outline::setText(ItemId id, std::string_view text) {
    std::string fixed;
    if (!isCleanUtf8(text)) text = fixed = cleanUtf8(text);
    if (text.find_first_of("\r\n") != text.npos) {
        std::string line;
        line.reserve(text.size());
        for (size_t i = 0; i < text.size(); i++) {
            if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
            line += text[i] == '\n' || text[i] == '\r' ? ' ' : text[i];
        }
        fixed = std::move(line);
        text = fixed;
    }
    text = pool_.add(checkedLength(text));
    (*this)[id].textPtr = text.data();
    (*this)[id].textLen = uint32_t(text.size());
}

void Outline::setNote(ItemId id, std::string_view note) {
    if (note.empty() && !(*this)[id].extra) return;
    std::string fixed;
    if (!isCleanUtf8(note)) note = fixed = cleanUtf8(note);
    if (note.find('\r') != note.npos) {
        std::string lines;
        lines.reserve(note.size());
        for (size_t i = 0; i < note.size(); i++) {
            if (note[i] != '\r') lines += note[i];
            else if (i + 1 == note.size() || note[i + 1] != '\n') lines += '\n';
        }
        fixed = std::move(lines);
        note = fixed;
    }
    extraOf(id).note = pool_.add(note);
}

void Outline::setAttrs(ItemId id, std::string_view attrs) {
    if (attrs.empty() && !(*this)[id].extra) return;
    extraOf(id).attrs = pool_.add(attrs);
}

void Outline::restoreText(ItemId id, std::string_view stored) {
    (*this)[id].textPtr = stored.data();
    (*this)[id].textLen = uint32_t(stored.size());
}

void Outline::restoreNote(ItemId id, std::string_view stored) { extraOf(id).note = stored; }

ItemId Outline::following(ItemId id, ItemId top) const {
    if ((*this)[id].first) return (*this)[id].first;
    while (id != top && !(*this)[id].next) id = (*this)[id].parent;
    return id == top ? 0 : (*this)[id].next;
}

// ---- UTF-8 ----------------------------------------------------------------

// Length of the valid, XML-allowed character at p, or 0.
static int goodCharacter(const unsigned char* p, const unsigned char* end) {
    unsigned c = *p;
    if (c < 0x80) return c >= 0x20 || c == '\t' || c == '\n' || c == '\r';
    auto tail = [&](int i) { return p + i < end && (p[i] & 0xC0) == 0x80; };
    if (c >= 0xC2 && c <= 0xDF) return tail(1) ? 2 : 0;
    if (c >= 0xE0 && c <= 0xEF) {
        if (!tail(1) || !tail(2)) return 0;
        unsigned u = (c & 15) << 12 | (p[1] & 63) << 6 | (p[2] & 63);
        return u >= 0x800 && (u < 0xD800 || u > 0xDFFF) && u < 0xFFFE ? 3 : 0;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if (!tail(1) || !tail(2) || !tail(3)) return 0;
        unsigned u = (c & 7) << 18 | (p[1] & 63) << 12 | (p[2] & 63) << 6 | (p[3] & 63);
        return u >= 0x10000 && u <= 0x10FFFF ? 4 : 0;
    }
    return 0;
}

// Start of the first bad character, or end.
static const unsigned char* firstBad(const unsigned char* p, const unsigned char* end) {
    constexpr uint64_t kHigh = 0x8080808080808080, k20 = 0x2020202020202020;
    while (p < end) {
        if (end - p >= 8) {  // eight plain ASCII characters at a time
            uint64_t w;
            std::memcpy(&w, p, 8);
            if (!((w | (w - k20)) & kHigh)) {
                p += 8;
                continue;
            }
        }
        int n = goodCharacter(p, end);
        if (!n) return p;
        p += n;
    }
    return end;
}

bool isCleanUtf8(std::string_view s) {
    auto p = reinterpret_cast<const unsigned char*>(s.data());
    return firstBad(p, p + s.size()) == p + s.size();
}

std::string cleanUtf8(std::string_view s, size_t* repaired) {
    static const uint16_t k1252[32] = {
        0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0, 0x017D, 0, 0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013,
        0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};
    std::string out;
    out.reserve(s.size() + s.size() / 16);
    auto p = reinterpret_cast<const unsigned char*>(s.data()), end = p + s.size();
    size_t bad = 0;
    while (p < end) {
        const unsigned char* stop = firstBad(p, end);
        out.append(reinterpret_cast<const char*>(p), stop - p);
        p = stop;
        if (p == end) break;
        bad++;
        unsigned c = *p;
        // U+FFFE and U+FFFF are proper UTF-8 but XML forbids them: drop all three bytes.
        if (c == 0xEF && end - p >= 3 && p[1] == 0xBF && (p[2] == 0xBE || p[2] == 0xBF)) {
            p += 3;
            continue;
        }
        p++;
        if (c < 0x80) continue;  // a control character
        unsigned u = c < 0xA0 ? k1252[c - 0x80] : c;
        if (!u) continue;
        if (u < 0x800) {
            out += char(0xC0 | u >> 6);
        } else {
            out += char(0xE0 | u >> 12);
            out += char(0x80 | (u >> 6 & 63));
        }
        out += char(0x80 | (u & 63));
    }
    if (repaired) *repaired += bad;
    return out;
}

}  // namespace willow
