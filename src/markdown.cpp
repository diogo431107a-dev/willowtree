// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// The inline rules come from Papyre's Markdown lexer, which follows CommonMark.
#include "markdown.h"

#include <algorithm>
#include <cstring>

#include "xml_text.h"

namespace willow {
namespace {

using std::string;
using std::string_view;

bool blank(char c) { return c == ' ' || c == '\t'; }
bool space(char c) { return blank(c) || c == '\n'; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool punctuation(char c) { return c > ' ' && c < 127 && !digit(c) && !letter(c); }

enum Kind { kSpace, kPunctuation, kWord };

Kind kindOf(unsigned u) {
    if (u < 128) return u <= ' ' ? kSpace : punctuation(char(u)) ? kPunctuation : kWord;
    if (u == 0xA0 || (u >= 0x2000 && u <= 0x200A) || u == 0x2028 || u == 0x2029 || u == 0x202F || u == 0x3000) return kSpace;
    if (u == 0xA1 || u == 0xA7 || u == 0xAB || u == 0xB6 || u == 0xB7 || u == 0xBB || u == 0xBF || (u >= 0x2010 && u <= 0x205E) ||
        (u >= 0x3001 && u <= 0x3003) || (u >= 0x3008 && u <= 0x3011)) return kPunctuation;
    return kWord;
}

Kind kindAt(string_view t, size_t i) {  // of the character that starts here
    if (i >= t.size()) return kSpace;
    unsigned char c = t[i];
    auto next = [&](size_t k) { return i + k < t.size() ? unsigned(t[i + k]) & 0x3F : 0u; };
    if (c < 0xC0) return c < 128 ? kindOf(c) : kWord;
    if (c < 0xE0) return kindOf((c & 0x1Fu) << 6 | next(1));
    if (c < 0xF0) return kindOf((c & 0x0Fu) << 12 | next(1) << 6 | next(2));
    return kWord;
}

Kind kindBefore(string_view t, size_t i) {
    if (!i) return kSpace;
    i--;
    while (i && (t[i] & 0xC0) == 0x80) i--;
    return kindAt(t, i);
}

// ---- Inside a paragraph -------------------------------------------------------

// Where a link's (address "title") ends, or 0
size_t addressEnd(string_view t, size_t i) {
    size_t n = std::min(t.size(), i + 4000);
    auto skip = [&] { while (i < n && space(t[i])) i++; };
    i++;
    skip();
    if (i < n && t[i] == '<') {
        while (++i < n && t[i] != '>' && t[i] != '\n') if (t[i] == '\\') i++;
        if (i >= n || t[i] != '>') return 0;
        i++;
    } else {
        for (int depth = 0; i < n && !space(t[i]); i++) {
            if (t[i] == '\\') i++;
            else if (t[i] == '(') depth++;
            else if (t[i] == ')' && !depth--) break;
        }
    }
    skip();
    if (i < n && (t[i] == '"' || t[i] == '\'' || t[i] == '(')) {
        char end = t[i] == '(' ? ')' : t[i];
        while (++i < n && t[i] != end) if (t[i] == '\\') i++;
        i++;
        skip();
    }
    return i < n && t[i] == ')' ? i + 1 : 0;
}

// Where an HTML tag ends, or 0
size_t tagEnd(string_view t, size_t i) {
    size_t limit = std::min(t.size(), i + 2000);
    i++;
    if (i < limit && t[i] == '/') i++;
    if (i >= limit || !letter(t[i])) return 0;
    while (i < limit && (letter(t[i]) || digit(t[i]) || t[i] == '-')) i++;
    if (i < limit && !space(t[i]) && t[i] != '>' && t[i] != '/') return 0;
    for (char quote = 0; i < limit; i++) {
        if (quote) { if (t[i] == quote) quote = 0; }
        else if (t[i] == '"' || t[i] == '\'') quote = t[i];
        else if (t[i] == '<') return 0;
        else if (t[i] == '>') return i + 1;
    }
    return 0;
}

enum : uint8_t { kBold = 1, kItalic = 2, kStruck = 4 };

struct Inline {
    std::vector<Style> styles;   // of each byte
    std::vector<uint8_t> marks;  // for * _ ~ that do something: what they do
};

// `ours` is Yggdrasil's way, where __ means italics, also inside a word.
Inline readInline(string_view t, bool ours) {
    struct Run { size_t at; int size, used; char c; bool opens, closes; };  // of * or _ or ~
    const size_t n = t.size();
    Inline result{std::vector<Style>(n), std::vector<uint8_t>(n)};
    auto& s = result.styles;
    std::vector<Run> runs;
    std::vector<size_t> brackets;
    bool noTicks[32] = {};  // no run of this many ` from here on
    bool noComment = false;
    auto fill = [&](size_t a, size_t b, Style style) { std::fill(s.begin() + a, s.begin() + b, style); };
    for (size_t i = 0; i < n;) {
        char c = t[i];
        size_t end = 0;
        if (c == '\\') {
            i += i + 1 < n && punctuation(t[i + 1]) ? 2 : 1;
        } else if (c == '`') {
            size_t size = 1;
            while (i + size < n && t[i + size] == '`') size++;
            if (size < 32 && !noTicks[size]) {
                for (size_t j = i + size; j < n && !end;) {
                    if (t[j] != '`') { j++; continue; }
                    size_t k = j;
                    while (k < n && t[k] == '`') k++;
                    if (k - j == size) end = k;
                    j = k;
                }
                noTicks[size] = !end;
            }
            if (end) fill(i, end, Style::Code);
            i = end ? end : i + size;
        } else if (c == '<') {
            if (!noComment && t.substr(i, 4) == "<!--") {
                end = t.find("-->", i + 4);
                if (end != t.npos) { fill(i, end + 3, Style::Comment); i = end + 3; continue; }
                noComment = true;
                end = 0;
            }
            size_t j = i + 1;
            bool address = false;
            while (j < n && j < i + 2000 && t[j] > ' ' && t[j] != '<' && t[j] != '>') address |= t[j] == ':' || t[j] == '@', j++;
            if (address && j < n && t[j] == '>' && letter(t[i + 1])) { fill(i, j + 1, Style::Link); i = j + 1; continue; }
            end = tagEnd(t, i);
            i = end ? end : i + 1;  // HTML stays plain, and nothing in it counts
        } else if (c == '[') {
            brackets.push_back(i && t[i - 1] == '!' && (i < 2 || t[i - 2] != '\\') ? i - 1 : i);
            i++;
        } else if (c == ']') {
            if (brackets.empty()) { i++; continue; }
            size_t open = brackets.back(), inside = open + (t[open] == '!' ? 2 : 1);
            brackets.pop_back();
            if (i + 1 < n && t[i + 1] == '(') end = addressEnd(t, i + 1);
            if (!end && i + 1 < n && t[i + 1] == '[' && i > inside) {
                size_t j = t.find_first_of("[]", i + 2);
                if (j != t.npos && t[j] == ']') end = j + 1;
            }
            if (!end && inside < i && t[inside] == '^') end = i + 1;  // a footnote
            if (end) {
                fill(open, end, Style::Link);
                while (!runs.empty() && runs.back().at >= open) runs.pop_back();
            }
            i = end ? end : i + 1;
        } else if (c == 'h' && (t.substr(i, 7) == "http://" || t.substr(i, 8) == "https://") && kindBefore(t, i) != kWord) {
            size_t j = i;
            int open = 0;  // brackets, less those closed
            while (j < n && !space(t[j]) && t[j] != '<' && t[j] != '`') open += (t[j] == '(') - (t[j] == ')'), j++;
            while (j > i && (std::strchr("?!.,:;*_~'\"]", t[j - 1]) || (t[j - 1] == ')' && open < 0))) open += t[--j] == ')';
            if (brackets.empty()) fill(i, j, Style::Link);
            i = std::max(j, i + 1);
        } else if (c == '*' || c == '_' || c == '~') {
            size_t j = i;
            while (j < n && t[j] == c) j++;
            Kind before = kindBefore(t, i), after = kindAt(t, j);
            bool left = after != kSpace && (after != kPunctuation || before != kWord);
            bool right = before != kSpace && (before != kPunctuation || after != kWord);
            Run r{i, int(std::min<size_t>(j - i, 1000)), 0, c, left, right};
            if (c == '_' && !(ours && r.size > 1)) {  // not inside snake_case
                r.opens = left && (!right || before == kPunctuation);
                r.closes = right && (!left || after == kPunctuation);
            }
            if ((c != '~' || r.size == 2) && (r.opens || r.closes)) runs.push_back(r);
            i = j;
        } else {
            i++;
        }
    }

    // Pair them up, the way CommonMark does it. `edges` turns formatting on and off.
    std::vector<size_t> open;
    struct Edge { int bold = 0, italic = 0, struck = 0; };
    std::vector<Edge> edges(runs.empty() ? 0 : n + 1);
    for (size_t k = 0; k < runs.size(); k++) {
        Run& b = runs[k];
        int whole = b.size;
        while (b.closes && b.size) {
            size_t found = open.size(), limit = open.size() > 200 ? open.size() - 200 : 0;
            for (; found > limit; found--) {
                const Run& a = runs[open[found - 1]];
                if (a.c == b.c && !((a.closes || b.opens) && (a.size + a.used + whole) % 3 == 0 &&
                                    ((a.size + a.used) % 3 || whole % 3))) break;
            }
            if (found == limit) break;
            Run& a = runs[open[found - 1]];
            int size = a.size >= 2 && b.size >= 2 ? 2 : 1;
            size_t from = a.at + a.size - size, to = b.at + b.used;
            uint8_t kind = b.c == '~' ? kStruck : size == 2 && !(ours && b.c == '_') ? kBold : kItalic;
            auto& on = edges[from + size];
            auto& off = edges[to];
            if (kind == kBold) on.bold++, off.bold--;
            else if (kind == kItalic) on.italic++, off.italic--;
            else on.struck++, off.struck--;
            for (int i = 0; i < size; i++) result.marks[from + i] = result.marks[to + i] = kind;
            a.size -= size, a.used += size;
            b.size -= size, b.used += size;
            open.resize(found - (a.size ? 0 : 1));
        }
        if (b.opens && b.size) {
            b.at += b.used;
            b.used = whole - b.size;
            open.push_back(k);
        }
    }
    Edge now;
    for (size_t i = 0; i < n && !edges.empty(); i++) {
        now.bold += edges[i].bold, now.italic += edges[i].italic, now.struck += edges[i].struck;
        if (s[i] != Style::Plain) continue;
        if (result.marks[i]) s[i] = Style::Mark;
        else if (now.struck) s[i] = Style::Struck;
        else if (now.bold) s[i] = now.italic ? Style::StrongEmphasis : Style::Strong;
        else if (now.italic) s[i] = Style::Emphasis;
    }
    return result;
}

// Rewrites *this* and _this_ as __this__, and __this__ as **this**, which is how Yggdrasil
// reads them. Also takes off the < > around addresses and the \ that is no longer needed.
string inYggdrasilsWay(string_view t) {
    if (t.find_first_of("*_<\\") == t.npos) return string(t);
    Inline in = readInline(t, false);
    string out;
    out.reserve(t.size() + 16);
    for (size_t i = 0; i < t.size(); i++) {
        char c = t[i];
        if (in.styles[i] == Style::Link && c == '<' && (!i || in.styles[i - 1] != Style::Link)) {
            size_t end = t.find('>', i);
            out.append(t, i + 1, end - i - 1);
            i = end;
        } else if (in.styles[i] == Style::Code || in.styles[i] == Style::Link) {
            out += c;
        } else if (in.marks[i] == kBold) {
            out += '*';
        } else if (in.marks[i] == kItalic) {
            out += "__";
        } else if (c == '\\' && i + 1 < t.size() && punctuation(t[i + 1])) {
            char next = t[++i];
            bool word = next == '_' && kindBefore(t, i - 1) == kWord && kindAt(t, i + 1) == kWord;
            if (!word && std::strchr("*_~`[\\", next)) out += c;  // without it, it would mean something
            out += next;
        } else {
            out += c;
        }
    }
    return out;
}

// ---- Lines --------------------------------------------------------------------

size_t runOf(string_view s, size_t i, char c) {
    size_t j = i;
    while (j < s.size() && s[j] == c) j++;
    return j - i;
}

bool restBlank(string_view s, size_t i) { return s.find_first_not_of(" \t", i) == s.npos; }

void skipBlanks(string_view s, size_t& i, size_t& column) {
    for (; i < s.size() && blank(s[i]); i++) column += s[i] == '\t' ? 4 - column % 4 : 1;
}

string_view trimmed(string_view s) {
    while (!s.empty() && blank(s.back())) s.remove_suffix(1);
    while (!s.empty() && blank(s[0])) s.remove_prefix(1);
    return s;
}

bool isRule(string_view s, size_t i) {  // three or more of - * _ and nothing else
    char c = i < s.size() ? s[i] : 0;
    if (c != '-' && c != '*' && c != '_') return false;
    int n = 0;
    for (; i < s.size(); i++) if (s[i] == c) n++; else if (!blank(s[i])) return false;
    return n >= 3;
}

bool isTableRule(string_view s) {  // |---|:--:|
    return s.find('|') != s.npos && s.find('-') != s.npos && s.find_first_not_of(" \t|:-") == s.npos;
}

size_t headingSize(string_view s, size_t i) {
    size_t size = runOf(s, i, '#');
    return size <= 6 && size && (i + size == s.size() || blank(s[i + size])) ? size : 0;
}

// Where a - * + 1. or 1) ends, or 0
size_t bulletEnd(string_view s, size_t i) {
    if (i >= s.size()) return 0;
    size_t j = i;
    if (s[i] == '-' || s[i] == '*' || s[i] == '+') {
        j++;
    } else {
        while (j < s.size() && j < i + 9 && digit(s[j])) j++;
        if (j == i || j >= s.size() || (s[j] != '.' && s[j] != ')')) return 0;
        j++;
    }
    return j == s.size() || blank(s[j]) ? j : 0;
}

bool isTask(string_view s, size_t i) {
    return i + 3 < s.size() && s[i] == '[' && std::strchr(" xX", s[i + 1]) && s[i + 1] && s[i + 2] == ']' && blank(s[i + 3]);
}

// The ` or ~ that open a code block here, or 0
size_t fenceSize(string_view s, size_t i) {
    if (i >= s.size() || (s[i] != '`' && s[i] != '~')) return 0;
    size_t size = runOf(s, i, s[i]);
    return size >= 3 && (s[i] == '~' || s.find('`', i + size) == s.npos) ? size : 0;
}

// Whether HTML that Markdown leaves alone starts here: 1 up to a blank line, 2 up to </script> and the like
int htmlStart(string_view s, size_t i, bool inParagraph) {
    size_t j = i + 1;
    bool closing = j < s.size() && s[j] == '/';
    if (closing) j++;
    string name = " ";
    while (j < s.size() && (letter(s[j]) || digit(s[j]) || s[j] == '-')) name += char(s[j++] | 32);
    name += ' ';
    if (name.size() < 3 || !letter(name[1])) return s.substr(i, 2) == "<?" || s.substr(i, 2) == "<!" ? 1 : 0;
    if (j < s.size() && !blank(s[j]) && s[j] != '>' && s[j] != '/') return 0;
    if (!closing && std::strstr(" script pre style textarea ", name.c_str())) return 2;
    if (std::strstr(" address article aside base basefont blockquote body caption center col colgroup dd details dialog dir div dl dt "
                    "fieldset figcaption figure footer form frame frameset h1 h2 h3 h4 h5 h6 head header hr html iframe legend li link "
                    "main menu menuitem nav noframes ol optgroup option p param search section summary table tbody td tfoot th thead "
                    "title tr track ul ", name.c_str())) return 1;
    if (inParagraph) return 0;
    size_t end = s.find('>', j);  // any other tag, if it's alone on its line
    return end != s.npos && restBlank(s, end + 1) ? 1 : 0;
}

bool htmlEnds(string_view s) {
    for (size_t i = s.find("</"); i != s.npos; i = s.find("</", i + 2)) {
        string name;
        for (size_t j = i + 2; j < s.size() && letter(s[j]); j++) name += char(s[j] | 32);
        if (name == "script" || name == "pre" || name == "style" || name == "textarea") return true;
    }
    return false;
}

// ---- Importing ------------------------------------------------------------------

class MarkdownReader {
public:
    explicit MarkdownReader(string data) {
        size_t repaired = 0;
        data_ = toUtf8(std::move(data), repaired, false);
        if (repaired) result_.notices.push_back({"Characters that were not valid and had to be converted or removed", repaired, 0});
    }

    ReadResult run() {
        string_view rest = data_;
        frontMatter(rest);
        while (!rest.empty()) {
            line_++;
            read(nextLine(rest));
        }
        if (block_ == Block::Fence || block_ == Block::QuotedFence) notice("A code block that was never closed");
        if (block_ == Block::Comment) notice("A comment that was never closed");
        endBlock();
        flushNote();
        return std::move(result_);
    }

private:
    enum class Block { None, Paragraph, Fence, QuotedFence, Indented, Table, Html, Comment };
    struct ListItem {
        size_t marker, text;  // columns
        ItemId id;
        string number;  // "1. ", kept because it may mean something
        bool named = false;
    };

    string data_;
    uint64_t line_ = 0;
    ReadResult result_;
    std::vector<std::pair<size_t, ItemId>> headings_;
    std::vector<ListItem> lists_;
    ItemId lastText_ = 0;  // the last item made from a paragraph

    Block block_ = Block::None;
    string raw_;            // the open block
    size_t lines_ = 0;      // of the open paragraph
    bool broken_ = false;   // its last line asks for a line break
    bool quoted_ = false;   // the open paragraph is a quote
    size_t base_ = 0;       // the column where the open block's text starts
    char fence_ = 0;
    size_t fenceSize_ = 0;
    int html_ = 0;

    ItemId noteOf_ = 0;  // notes are put together here, as they can grow line by line
    string note_;

    static string_view nextLine(string_view& rest) {
        size_t end = rest.find_first_of("\r\n"), next = end;
        string_view line = rest.substr(0, end);
        if (end != rest.npos) next += rest.substr(end, 2) == "\r\n" ? 2 : 1;
        rest.remove_prefix(std::min(next, rest.size()));
        return line;
    }

    void notice(const char* what) {
        for (auto& n : result_.notices)
            if (n.what == what) return void(n.count++);
        result_.notices.push_back({what, 1, line_});
    }

    // ---- Building the outline

    ItemId parent() const { return !lists_.empty() ? lists_.back().id : headings_.empty() ? 0 : headings_.back().second; }

    ItemId add(ItemId under, string_view text) {
        ItemId id = result_.outline.append(under);
        result_.outline.setText(id, text);
        return id;
    }

    void flushNote() {
        if (noteOf_) result_.outline.setNote(noteOf_, note_);
        noteOf_ = 0;
    }

    void addNote(ItemId id, string_view text) {
        if (id != noteOf_) {
            flushNote();
            noteOf_ = id;
            note_ = result_.outline.note(id);
        }
        if (!note_.empty()) note_ += "\n\n";
        note_ += text;
    }

    // Blocks of many lines go to the note of what comes right before them.
    void addBlock(const char* name) {
        while (!raw_.empty() && (raw_.back() == '\n' || blank(raw_.back()))) raw_.pop_back();
        ItemId up = parent(), last = result_.outline[up].last;
        if (last ? last == lastText_ : up != 0) addNote(last ? last : up, raw_);
        else addNote(lastText_ = add(up, name), raw_);
    }

    void addHeading(size_t level, string_view text) {
        if (!lists_.empty()) return void(lastText_ = add(parent(), inYggdrasilsWay(text)));
        while (!headings_.empty() && headings_.back().first >= level) headings_.pop_back();
        headings_.emplace_back(level, add(parent(), inYggdrasilsWay(text)));
    }

    void addParagraph() {
        string text = inYggdrasilsWay(raw_);
        if (!lists_.empty()) {
            ListItem& item = lists_.back();
            if (!item.named) {
                item.named = true;
                return result_.outline.setText(item.id, item.number + text);
            }
            if (!result_.outline[item.id].first) return addNote(item.id, text);
        }
        lastText_ = add(parent(), text);
    }

    void endBlock() {
        switch (block_) {
            case Block::Paragraph: addParagraph(); break;
            case Block::Fence: case Block::QuotedFence: case Block::Indented: addBlock("Code"); break;
            case Block::Table: addBlock("Table"); break;
            case Block::Html: addBlock("HTML"); break;
            case Block::Comment: case Block::None: break;
        }
        block_ = Block::None;
        raw_.clear();
    }

    // ---- Reading

    // How many of the open list items a line starting at this column is still inside.
    // Two columns are enough, although Markdown wants more after "1."
    size_t depthAt(size_t column) const {
        size_t depth = lists_.size();
        while (depth && column < std::min(lists_[depth - 1].text, lists_[depth - 1].marker + 2)) depth--;
        return depth;
    }

    void start(Block block, size_t column) {
        endBlock();
        lists_.resize(depthAt(column));
        block_ = block;
        base_ = column;
    }

    // Without the first columns, as spaces; a tab may be cut in the middle.
    static string unindented(string_view s, size_t columns) {
        size_t i = 0, column = 0;
        while (i < s.size() && blank(s[i]) && column < columns) column += s[i] == '\t' ? 4 - column % 4 : 1, i++;
        return string(column > columns ? column - columns : 0, ' ').append(s.substr(i));
    }

    void addLine(string_view s) {
        if (!raw_.empty()) raw_ += '\n';
        raw_ += s;
    }

    void addText(string_view s) {
        if (broken_ && lines_) notice("Line breaks inside a paragraph, made into spaces");
        bool slash = s.ends_with('\\') && !s.ends_with("\\\\");
        broken_ = slash || s.ends_with("  ");
        if (slash) s.remove_suffix(1);
        if (!raw_.empty() && !blank(raw_.back())) raw_ += ' ';
        raw_ += trimmed(s);
        lines_++;
    }

    void startText(string_view s, size_t column) {
        start(Block::Paragraph, column);
        lines_ = 0;
        quoted_ = false;
        addText(s);
    }

    void frontMatter(string_view& rest) {
        string_view after = rest;
        if (nextLine(after) != "---") return;
        size_t colon = after.find(':'), lines = 1;
        if (colon == after.npos || !colon || !letter(after[0]) || after.substr(0, colon).find_first_of(" \r\n") != after.npos) return;
        string all;
        while (!after.empty()) {
            string_view s = nextLine(after);
            lines++;
            if (s == "---" || s == "...") {
                line_ = 1;
                notice("Front matter, kept in a note");
                addNote(add(0, "Front matter"), all);
                line_ = lines;
                rest = after;
                return;
            }
            if (s.starts_with("title:")) {
                string_view title = trimmed(s.substr(6));
                if (title.size() > 1 && (title[0] == '"' || title[0] == '\'') && title.back() == title[0]) title = title.substr(1, title.size() - 2);
                result_.outline.title = title;
            }
            if (!all.empty()) all += '\n';
            all += s;
        }
    }

    void read(string_view s) {
        size_t i = 0, column = 0;
        skipBlanks(s, i, column);
        const bool empty = i == s.size();

        // Blocks that take whole lines, whatever is in them
        switch (block_) {
            case Block::Fence: {
                addLine(unindented(s, base_));
                size_t size = empty ? 0 : runOf(s, i, fence_);
                if (size >= fenceSize_ && restBlank(s, i + size)) endBlock();
                return;
            }
            case Block::QuotedFence:
                if (empty || s[i] != '>') { endBlock(); break; }
                addLine(s.substr(i));
                if (size_t k = s.find_first_not_of("> \t", i); k != s.npos && runOf(s, k, fence_) >= fenceSize_ && restBlank(s, k + runOf(s, k, fence_))) endBlock();
                return;
            case Block::Indented:
                if (empty || column >= base_) {
                    raw_ += '\n';
                    if (!empty) raw_ += "    " + unindented(s, base_);
                    return;
                }
                endBlock();
                break;
            case Block::Html:
                if (empty && html_ == 1) return endBlock();
                addLine(unindented(s, base_));
                if (html_ == 2 && htmlEnds(s)) endBlock();
                return;
            case Block::Comment: {
                size_t end = s.find("-->");
                if (end == s.npos) return;
                block_ = Block::None;
                if (!restBlank(s, end + 3)) startText(s.substr(end + 3), base_);
                return;
            }
            case Block::Table:
                if (!empty && s.find('|') != s.npos) return addLine(trimmed(s));
                endBlock();
                break;
            default: break;
        }
        if (empty) return endBlock();

        for (int bullets = 0;; bullets++) {
            bool inText = block_ == Block::Paragraph;
            size_t depth = depthAt(column), from = depth ? lists_[depth - 1].text : 0;
            size_t end = bullets < 100 ? bulletEnd(s, i) : 0;
            bool rule = isRule(s, i);
            bool naming = inText && !lists_.empty() && !lists_.back().named;  // it is the text of a list item
            bool same = inText && depth == lists_.size();
            if (column >= from + 4 && !(end && depth && !rule)) {
                if (inText) return addText(s.substr(i));
                start(Block::Indented, column);
                base_ = from + 4;
                raw_ = "    " + unindented(s, base_);
                return;
            }
            char c = s[i];
            if (c == '>') return quote(s, i, column);
            if (size_t size = headingSize(s, i)) {
                start(Block::None, column);
                string_view text = trimmed(s.substr(i + size));
                size_t tail = text.size();
                while (tail && text[tail - 1] == '#') tail--;
                if (!tail || blank(text[tail - 1])) text = trimmed(text.substr(0, tail));
                if (!lists_.empty() && !lists_.back().named) {  // - # Like this
                    lists_.back().named = true;
                    return result_.outline.setText(lists_.back().id, lists_.back().number + inYggdrasilsWay(text));
                }
                return addHeading(size, text);
            }
            if (same && !naming && !quoted_ && (c == '=' || c == '-') && restBlank(s, i + runOf(s, i, c))) {
                string text = std::move(raw_);
                block_ = Block::None;
                raw_.clear();
                return addHeading(c == '=' ? 1 : 2, text);
            }
            if (same && !naming && !quoted_ && lines_ == 1 && raw_.find('|') != string::npos && isTableRule(s)) {
                block_ = Block::Table;
                return addLine(trimmed(s));
            }
            if (rule) {
                notice("Dividing lines, left out");
                return start(Block::None, column);
            }
            if (size_t size = fenceSize(s, i)) {
                start(Block::Fence, column);
                fence_ = c, fenceSize_ = size;
                return addLine(s.substr(i));
            }
            if (end && !(same && (restBlank(s, end) || (digit(c) && (c != '1' || end != i + 2))))) {
                start(Block::None, column);
                size_t marker = column, number = digit(c) ? i : end;
                ListItem item{marker, 0, add(parent(), s.substr(number, end - number)), {}};
                if (digit(c)) item.number = string(s.substr(i, end - i)) + ' ';
                column += end - i;
                size_t after = column;
                i = end;
                skipBlanks(s, i, column);
                if (i == s.size() || column > after + 4) column = after + 1;  // code right after the marker, or nothing
                item.text = column;
                if (isTask(s, i)) {
                    if (s[i + 1] != ' ') result_.outline[item.id].flags |= kComplete;
                    i += 4;
                    lists_.push_back(std::move(item));
                    return restBlank(s, i) ? void() : startText(s.substr(i), column);
                }
                lists_.push_back(std::move(item));
                if (i == s.size()) return;
                continue;
            }
            if (c == '<' && s.substr(i, 4) == "<!--") {
                size_t over = s.find("-->", i + 4);
                if (over == s.npos || restBlank(s, over + 3)) {
                    notice("Comments, left out");
                    return start(over == s.npos ? Block::Comment : Block::None, column);
                }
            }
            if (c == '<') {
                if (int kind = htmlStart(s, i, inText)) {
                    notice("HTML, kept in a note as it was written");
                    start(Block::Html, column);
                    html_ = kind;
                    addLine(s.substr(i));
                    if (kind == 2 && htmlEnds(s)) endBlock();
                    return;
                }
            }
            if (c == '[' && !inText) {
                size_t over = s.find(']', i + 2);
                if (over != s.npos && over + 1 < s.size() && s[over + 1] == ':') {
                    notice(s[i + 1] == '^' ? "Footnotes, made into items" : "Addresses of links, made into items");
                    start(Block::None, column);
                    lastText_ = add(parent(), trimmed(s.substr(i)));
                    return;
                }
            }
            if (inText) return addText(s.substr(i));
            return startText(s.substr(i), column);
        }
    }

    // Each paragraph of a quote is an item that keeps its >
    void quote(string_view s, size_t i, size_t column) {
        size_t text = i;
        string marks;
        while (text < s.size() && (s[text] == '>' || blank(s[text]))) {
            if (s[text] == '>') marks += '>';
            text++;
        }
        if (text == s.size()) return start(Block::None, column);
        if (size_t size = fenceSize(s, text)) {
            start(Block::QuotedFence, column);
            fence_ = s[text], fenceSize_ = size;
            return addLine(s.substr(i));
        }
        bool fresh = bulletEnd(s, text) || headingSize(s, text);
        if (block_ == Block::Paragraph && quoted_ && !fresh) return addText(s.substr(text));
        startText(marks, column);
        quoted_ = true;
        addText(s.substr(text));
    }
};

// ---- Colouring --------------------------------------------------------------------

class Painter {
public:
    explicit Painter(string_view t) : t_(t), styles_(t.size()) {}

    void item() {
        size_t i = quoteMarks(0, t_.size());
        if (size_t size = headingSize(t_, i)) heading(i, size, t_.size());
        else spans(i, t_.size());
    }

    void note() {
        size_t text = 0;  // where the open paragraph starts
        size_t ticks = 0, lines = 0;
        char fence = 0;
        bool inText = false, table = false;
        for (size_t at = 0; at < t_.size();) {
            size_t end = std::min(t_.find('\n', at), t_.size());
            string_view s = t_.substr(at, end - at);
            size_t i = 0, column = 0;
            skipBlanks(s, i, column);
            auto close = [&] {
                if (inText) spans(text, at);
                inText = false;
            };
            if (fence) {
                paint(at, end, Style::Block);
                size_t size = runOf(s, i, fence);
                if (size >= ticks && restBlank(s, i + size)) fence = 0;
            } else if (i == s.size()) {
                close();
                table = false;
            } else if (size_t size = fenceSize(s, i)) {
                close();
                fence = s[i], ticks = size;
                paint(at, end, Style::Block);
            } else if ((table && s.find('|') != s.npos) || (column >= 4 && !inText && !bulletEnd(s, i))) {
                paint(at, end, Style::Block);
            } else if (inText && lines == 1 && isTableRule(s) && t_.substr(text, at - text).find('|') != t_.npos) {
                paint(text, end, Style::Block);
                inText = false, table = true;
            } else if (size_t hashes = headingSize(s, i)) {
                close();
                heading(at + i, hashes, end);
            } else if (isRule(s, i)) {
                close();
                paint(at + i, end, Style::Mark);
            } else {
                table = false;
                size_t from = at + i, marker = bulletEnd(s, i);
                if (s[i] == '>') {
                    close();
                    from = quoteMarks(from, end);
                } else if (marker) {
                    close();
                    size_t k = marker;
                    while (k < s.size() && blank(s[k])) k++;
                    if (isTask(s, k)) marker = k + 3;
                    paint(at + i, at + marker, Style::Mark);
                    from = at + marker;
                }
                if (!inText) text = from, lines = 0;
                inText = true;
                lines++;
            }
            at = end + 1;
        }
        if (inText) spans(text, t_.size());
    }

    std::vector<Span> result() const {
        std::vector<Span> out;
        uint32_t unit = 0;
        for (size_t i = 0; i < t_.size(); i++) {
            unsigned char c = t_[i];
            if ((c & 0xC0) == 0x80) continue;
            uint32_t units = c >= 0xF0 ? 2 : 1;
            if (styles_[i] != Style::Plain) {
                if (!out.empty() && out.back().style == styles_[i] && out.back().at + out.back().length == unit) out.back().length += units;
                else out.push_back({unit, units, styles_[i]});
            }
            unit += units;
        }
        return out;
    }

private:
    string_view t_;
    std::vector<Style> styles_;

    void paint(size_t a, size_t b, Style style) { std::fill(styles_.begin() + a, styles_.begin() + b, style); }

    void spans(size_t a, size_t b) {
        auto in = readInline(t_.substr(a, b - a), true).styles;
        std::copy(in.begin(), in.end(), styles_.begin() + a);
    }

    // Returns where the text after them starts.
    size_t quoteMarks(size_t i, size_t end) {
        size_t first = i, text = i;
        while (i < end && (t_[i] == '>' || blank(t_[i])))
            if (t_[i++] == '>') paint(first, i, Style::Mark), text = i;
        return text == first ? first : i;
    }

    void heading(size_t i, size_t size, size_t end) {
        paint(i, i + size, Style::Mark);
        paint(i + size, end, Style::Heading);
    }
};

}  // namespace

ReadResult readMarkdown(string data) { return MarkdownReader(std::move(data)).run(); }

std::vector<Span> markdownSpans(string_view text, bool note) {
    // Most text has nothing to colour, and a book pasted into one item is not worth the wait.
    if (text.size() > 200000) return {};
    if (text.find_first_of(note ? "*_~`[<#>|-+.)" : "*_~`[<#>") == text.npos && text.find("http") == text.npos &&
        (!note || text.find("    ") == text.npos)) return {};
    Painter p(text);
    note ? p.note() : p.item();
    return p.result();
}

}  // namespace willow
