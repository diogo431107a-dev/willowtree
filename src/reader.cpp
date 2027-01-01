// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// A forgiving XML reader that builds the outline directly, without an XML tree
// in between. It uses no recursion, so depth is not limited.
#include <algorithm>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

#include "willow_file.h"
#include "xml_text.h"

namespace willow {
namespace {

using std::string;
using std::string_view;

bool isSpace(char c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; }

void addUtf8(string& out, uint32_t u) {
    bool allowed = u >= 0x20 ? u <= 0x10FFFF && !(u >= 0xD800 && u <= 0xDFFF) && u != 0xFFFE && u != 0xFFFF
                             : u == '\t' || u == '\n' || u == '\r';
    if (!allowed) return;
    if (u < 0x80) {
        out += char(u);
    } else if (u < 0x800) {
        out += char(0xC0 | u >> 6);
        out += char(0x80 | (u & 63));
    } else if (u < 0x10000) {
        out += char(0xE0 | u >> 12);
        out += char(0x80 | (u >> 6 & 63));
        out += char(0x80 | (u & 63));
    } else {
        out += char(0xF0 | u >> 18);
        out += char(0x80 | (u >> 12 & 63));
        out += char(0x80 | (u >> 6 & 63));
        out += char(0x80 | (u & 63));
    }
}

// The five XML entities, plus the HTML ones that turn up in text saved from web pages.
uint32_t namedEntity(string_view name) {
    static const std::unordered_map<string_view, uint32_t> table = [] {
        std::unordered_map<string_view, uint32_t> t = {
            {"amp", '&'},       {"lt", '<'},        {"gt", '>'},        {"quot", '"'},
            {"apos", '\''},     {"ndash", 0x2013},  {"mdash", 0x2014},  {"lsquo", 0x2018},
            {"rsquo", 0x2019},  {"ldquo", 0x201C},  {"rdquo", 0x201D},  {"bull", 0x2022},
            {"hellip", 0x2026}, {"euro", 0x20AC},   {"trade", 0x2122},  {"sbquo", 0x201A},
            {"bdquo", 0x201E},  {"minus", 0x2212},  {"oelig", 0x153},   {"OElig", 0x152}};
        // U+00A0 to U+00FF, in order.
        static const char* const latin[] = {
            "nbsp",   "iexcl",  "cent",   "pound",  "curren", "yen",    "brvbar", "sect",
            "uml",    "copy",   "ordf",   "laquo",  "not",    "shy",    "reg",    "macr",
            "deg",    "plusmn", "sup2",   "sup3",   "acute",  "micro",  "para",   "middot",
            "cedil",  "sup1",   "ordm",   "raquo",  "frac14", "frac12", "frac34", "iquest",
            "Agrave", "Aacute", "Acirc",  "Atilde", "Auml",   "Aring",  "AElig",  "Ccedil",
            "Egrave", "Eacute", "Ecirc",  "Euml",   "Igrave", "Iacute", "Icirc",  "Iuml",
            "ETH",    "Ntilde", "Ograve", "Oacute", "Ocirc",  "Otilde", "Ouml",   "times",
            "Oslash", "Ugrave", "Uacute", "Ucirc",  "Uuml",   "Yacute", "THORN",  "szlig",
            "agrave", "aacute", "acirc",  "atilde", "auml",   "aring",  "aelig",  "ccedil",
            "egrave", "eacute", "ecirc",  "euml",   "igrave", "iacute", "icirc",  "iuml",
            "eth",    "ntilde", "ograve", "oacute", "ocirc",  "otilde", "ouml",   "divide",
            "oslash", "ugrave", "uacute", "ucirc",  "uuml",   "yacute", "thorn",  "yuml"};
        static_assert(std::size(latin) == 96);
        for (uint32_t i = 0; i < 96; i++) t[latin[i]] = 0xA0 + i;
        return t;
    }();
    auto it = table.find(name);
    return it == table.end() ? 0 : it->second;
}

// Decodes entities. In attributes a raw line break or tab counts as a space, as
// XML requires. An '&' that starts nothing known stays as it is.
void decode(string_view s, bool attribute, string& out) {
    for (size_t i = 0; i < s.size(); i++) {
        size_t from = i;  // copy everything up to the next special character at once
        while (i < s.size() && s[i] != '&' && s[i] != '\r' && !(attribute && (s[i] == '\n' || s[i] == '\t'))) i++;
        out.append(s, from, i - from);
        if (i == s.size()) break;
        char c = s[i];
        if (c == '&') {
            size_t semi = s.substr(i, 12).find(';');
            if (semi != s.npos && semi > 1) {
                string_view name = s.substr(i + 1, semi - 1);
                uint32_t u = 0;
                bool known = false;
                if (name[0] == '#') {
                    bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
                    string_view digits = name.substr(hex ? 2 : 1);
                    known = !digits.empty();
                    for (char d : digits) {
                        int v = d >= '0' && d <= '9'          ? d - '0'
                                : hex && d >= 'a' && d <= 'f' ? d - 'a' + 10
                                : hex && d >= 'A' && d <= 'F' ? d - 'A' + 10
                                                              : -1;
                        if (v < 0) known = false;
                        else u = std::min<uint32_t>(u * (hex ? 16 : 10) + v, 0x110000);
                    }
                } else {
                    u = namedEntity(name);
                    known = u != 0;
                }
                if (known) {
                    addUtf8(out, u);
                    i += semi;
                    continue;
                }
            }
            out += c;
        } else if (c == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') continue;
            out += attribute ? ' ' : '\n';
        } else {
            out += ' ';
        }
    }
}

// Makes any string usable as an XML name.
string safeName(string_view name) {
    string out;
    bool colon = false;
    auto p = reinterpret_cast<const unsigned char*>(name.data()), end = p + name.size();
    while (p < end) {
        unsigned c = *p;
        int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        bool start, rest;
        if (n == 1) {
            start = (c | 32) - 'a' < 26u || c == '_';
            rest = start || c - '0' < 10u || c == '-' || c == '.';
            if (c == ':' && !colon && !out.empty() && p + 1 < end) rest = colon = true;
        } else {
            unsigned u = c & (0xFF >> (n + 1));
            for (int i = 1; i < n && p + i < end; i++) u = u << 6 | (p[i] & 63);
            auto in = [u](unsigned a, unsigned b) { return u >= a && u <= b; };
            start = (in(0xC0, 0x2FF) && u != 0xD7 && u != 0xF7) || (in(0x370, 0x1FFF) && u != 0x37E) ||
                    in(0x200C, 0x200D) || in(0x2070, 0x218F) || in(0x2C00, 0x2FEF) ||
                    in(0x3001, 0xD7FF) || in(0xF900, 0xFDCF) || in(0xFDF0, 0xFFFD) ||
                    in(0x10000, 0xEFFFF);
            rest = start || u == 0xB7 || in(0x300, 0x36F) || in(0x203F, 0x2040);
        }
        bool first = out.empty() || out.back() == ':';
        if (first && !start && rest && c != ':') out += '_';
        if (first ? start || rest : rest) out.append(reinterpret_cast<const char*>(p), n);
        else out += '_';
        p += n;
    }
    return out.empty() ? "_" : out;
}

}  // namespace

string toUtf8(string data, size_t& repaired, bool xml) {
    auto byte = [&](size_t i) { return i < data.size() ? (unsigned char)data[i] : 0u; };
    int wide = 0;  // 1 little-endian UTF-16, 2 big-endian
    size_t skip = 0;
    if (byte(0) == 0xFF && byte(1) == 0xFE) wide = 1, skip = 2;
    else if (byte(0) == 0xFE && byte(1) == 0xFF) wide = 2, skip = 2;
    else if (byte(0) == '<' && byte(1) == 0 && data.size() > 1) wide = 1;
    else if (byte(0) == 0 && byte(1) == '<') wide = 2;
    if (wide) {
        string out;
        out.reserve(data.size());
        auto unit = [&](size_t i) {
            return wide == 1 ? byte(i) | byte(i + 1) << 8 : byte(i) << 8 | byte(i + 1);
        };
        for (size_t i = skip; i + 1 < data.size(); i += 2) {
            uint32_t u = unit(i);
            if (u >= 0xD800 && u < 0xDC00 && i + 3 < data.size()) {
                uint32_t low = unit(i + 2);
                if (low >= 0xDC00 && low < 0xE000) {
                    u = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00);
                    i += 2;
                }
            }
            size_t before = out.size();
            addUtf8(out, u);
            if (out.size() == before) repaired++;
        }
        return out;
    }
    if (byte(0) == 0xEF && byte(1) == 0xBB && byte(2) == 0xBF) data.erase(0, 3);
    string head = data.substr(0, 200);
    for (char& c : head)
        if (c >= 'A' && c <= 'Z') c += 32;
    head.resize(std::min(head.size(), head.find("?>")));
    bool western = xml && (head.find("iso-8859-1") != head.npos || head.find("windows-1252") != head.npos ||
                           head.find("latin1") != head.npos);
    if (western) {  // every byte above 127 is one character
        string out;
        out.reserve(data.size() + data.size() / 16);
        for (size_t i = 0; i < data.size();) {
            size_t plain = i;
            while (i < data.size() && (unsigned char)data[i] < 0x80) i++;
            out.append(data, plain, i - plain);
            if (i < data.size()) out += cleanUtf8(string_view(data).substr(i++, 1));
        }
        data = std::move(out);
    }
    if (!isCleanUtf8(data)) data = cleanUtf8(data, &repaired);
    return data;
}

namespace {

const std::unordered_set<string_view> kKnownAttributes = {
    "title",   "type",   "isComment", "isBreakpoint", "category", "xmlUrl",
    "htmlUrl", "url",    "language",  "description",  "version"};
const std::unordered_set<string_view> kKnownHead = {
    "dateCreated", "dateModified", "ownerName",  "ownerEmail",   "ownerId",    "docs",
    "windowTop",   "windowLeft",   "windowBottom", "windowRight", "source"};

class Reader {
public:
    explicit Reader(string data) {
        size_t repaired = 0;
        data_ = toUtf8(std::move(data), repaired);
        if (repaired) {
            notice("Characters that were not valid and had to be converted or removed");
            result_.notices.back().count = repaired;
            result_.notices.back().line = 0;
        }
    }

    ReadResult run() {
        s_ = data_;
        while (at_ < s_.size()) {
            size_t lt = s_.find('<', at_);
            if (lt == s_.npos) lt = s_.size();
            if (lt > at_) characters(s_.substr(at_, lt - at_), false);
            at_ = lt;
            if (at_ < s_.size()) markup();
        }
        if (!stack_.empty()) notice("The file ends early; everything up to there was read");
        while (!stack_.empty()) pop();
        finish();
        return std::move(result_);
    }

private:
    enum class Kind { Opml, Head, HeadElement, Body, Item };
    struct Frame {
        string_view name;
        Kind kind;
        ItemId id = 0;
        bool plain = false;  // an <outline>, as opposed to an unknown element made into an item
        string text;         // characters found directly inside
    };
    struct Attribute {
        string_view name, raw;
    };

    string data_;
    string_view s_;
    size_t at_ = 0;
    size_t lineAt_ = 0;
    uint64_t line_ = 1;
    std::vector<Frame> stack_;
    std::vector<Attribute> attributes_;
    std::unordered_map<string, size_t> noticeIndex_;
    std::vector<std::pair<string, string>> rootAttributes_;
    std::unordered_set<string> prefixes_;
    bool sawRoot_ = false;
    uint64_t cursor_ = 0, zoom_ = 0;
    string scratch_, kept_;
    ReadResult result_;

    Outline& outline() { return result_.outline; }

    void notice(const string& what) {
        auto [it, isNew] = noticeIndex_.try_emplace(what, result_.notices.size());
        if (isNew) {
            size_t to = std::min(at_, s_.size());
            if (to > lineAt_) {
                line_ += std::count(s_.begin() + lineAt_, s_.begin() + to, '\n');
                lineAt_ = to;
            }
            result_.notices.push_back({what, 0, line_});
        }
        result_.notices[it->second].count++;
    }

    void characters(string_view raw, bool literal) {
        if (std::all_of(raw.begin(), raw.end(), isSpace)) {
            // Space between words of mixed text still separates them.
            if (!stack_.empty() && !stack_.back().text.empty()) stack_.back().text += ' ';
            return;
        }
        if (stack_.empty()) {
            notice("Text outside any element, left out");
            return;
        }
        if (literal) stack_.back().text += raw;
        else decode(raw, false, stack_.back().text);
    }

    // Moves past `end`, or to the end of the file. Returns what was in between.
    string_view skipPast(size_t from, string_view end) {
        size_t stop = s_.find(end, from);
        if (stop == s_.npos) {
            notice("The file ends early; everything up to there was read");
            at_ = s_.size();
            return s_.substr(std::min(from, s_.size()));
        }
        at_ = stop + end.size();
        return s_.substr(from, stop - from);
    }

    void markup() {
        string_view rest = s_.substr(at_);
        char c = rest.size() > 1 ? rest[1] : 0;
        if (rest.starts_with("<!--")) {
            notice("Comments, left out");
            skipPast(at_ + 4, "-->");
        } else if (rest.starts_with("<![CDATA[")) {
            characters(skipPast(at_ + 9, "]]>"), true);
        } else if (c == '?') {
            if (!rest.starts_with("<?xml ")) notice("Processing instructions, left out");
            skipPast(at_ + 2, "?>");
        } else if (rest.starts_with("<!DOCTYPE")) {
            size_t bracket = rest.find_first_of("[>");
            if (bracket != rest.npos && rest[bracket] == '[') skipPast(at_, "]");
            skipPast(at_, ">");
        } else if (c == '/') {
            string_view name = skipPast(at_ + 2, ">");
            while (!name.empty() && isSpace(name.back())) name.remove_suffix(1);
            closeTag(name);
        } else if (((c | 32) >= 'a' && (c | 32) <= 'z') || c == '_' || (unsigned char)c >= 0x80) {
            openTag();
        } else {
            notice("A '<' that starts no element, kept as text");
            characters("<", true);
            at_++;
        }
    }

    void closeTag(string_view name) {
        size_t i = stack_.size();
        while (i > 0 && stack_[i - 1].name != name) i--;
        if (i == 0) {
            notice("A closing tag without an opening one, ignored");
            return;
        }
        if (i != stack_.size()) notice("An element that was never closed, closed where its parent ends");
        while (stack_.size() >= i) pop();
    }

    void openTag() {
        size_t i = at_ + 1, n = s_.size();
        auto nameEnd = [&](size_t k) {
            while (k < n && !isSpace(s_[k]) && s_[k] != '>' && s_[k] != '/' && s_[k] != '=' &&
                   s_[k] != '<' && s_[k] != '"' && s_[k] != '\'')
                k++;
            return k;
        };
        size_t end = nameEnd(i);
        string_view name = s_.substr(i, end - i);
        i = end;
        attributes_.clear();
        bool closed = false;
        while (true) {
            while (i < n && isSpace(s_[i])) i++;
            if (i >= n) break;  // the end of the file is reported when the stack is emptied
            if (s_[i] == '>') {
                i++;
                break;
            }
            if (s_[i] == '/') {
                closed = i + 1 < n && s_[i + 1] == '>';
                i += closed ? 2 : 1;
                if (closed) break;
                continue;
            }
            if (s_[i] == '<') {
                notice("A tag that was never finished, read as far as possible");
                break;
            }
            end = nameEnd(i);
            if (end == i) {  // a stray quote or equals sign
                notice("Unreadable characters inside a tag, left out");
                i++;
                continue;
            }
            Attribute a{s_.substr(i, end - i), {}};
            i = end;
            while (i < n && isSpace(s_[i])) i++;
            if (i < n && s_[i] == '=') {
                i++;
                while (i < n && isSpace(s_[i])) i++;
                if (i < n && (s_[i] == '"' || s_[i] == '\'')) {
                    char quote = s_[i++];
                    size_t stop = std::min(s_.find(quote, i), n);
                    a.raw = s_.substr(i, stop - i);
                    size_t cut = unfinished(a.raw);
                    if (cut != a.raw.npos) {
                        at_ = i;
                        notice("A missing closing quote, closed at the end of its line");
                        a.raw = a.raw.substr(0, cut);
                        i += cut;
                        while (!a.raw.empty() && isSpace(a.raw.back())) a.raw.remove_suffix(1);
                        if (a.raw.ends_with('>')) {  // the value swallowed the end of its own tag
                            a.raw.remove_suffix(1);
                            closed = a.raw.ends_with('/');
                            if (closed) a.raw.remove_suffix(1);
                            attributes_.push_back(a);
                            break;
                        }
                    } else {
                        i = std::min(stop + 1, n);
                    }
                } else {
                    size_t from = i;
                    while (i < n && !isSpace(s_[i]) && s_[i] != '>' && s_[i] != '<') i++;
                    a.raw = s_.substr(from, i - from);
                }
            }
            attributes_.push_back(a);
        }
        dropRepeats();
        open(name);
        at_ = i;
        if (closed) pop();
    }

    // A value that runs on into the next line's tag has lost its closing quote.
    static size_t unfinished(string_view raw) {
        for (size_t nl = raw.find('\n'); nl != raw.npos; nl = raw.find('\n', nl + 1)) {
            size_t k = nl;
            while (k < raw.size() && isSpace(raw[k])) k++;
            string_view rest = raw.substr(k);
            if (rest.starts_with("<outline") || rest.starts_with("</")) return nl;
        }
        return raw.npos;
    }

    void dropRepeats() {
        if (attributes_.size() < 2) return;
        std::unordered_set<string_view> seen;
        bool many = attributes_.size() > 16;
        size_t kept = 0;
        for (size_t i = 0; i < attributes_.size(); i++) {
            bool repeat = false;
            if (many) repeat = !seen.insert(attributes_[i].name).second;
            else
                for (size_t k = 0; k < kept && !repeat; k++)
                    repeat = attributes_[k].name == attributes_[i].name;
            if (repeat) notice("A repeated attribute; the first one was used");
            else attributes_[kept++] = attributes_[i];
        }
        attributes_.resize(kept);
    }

    void open(string_view name) {
        Frame f;
        f.name = name;
        Frame* up = stack_.empty() ? nullptr : &stack_.back();
        if (!up && !sawRoot_ && name == "opml") {
            f.kind = Kind::Opml;
            for (auto& a : attributes_)
                if (a.name != "version") keepRootAttribute(a);
        } else if (up && up->kind == Kind::Opml && name == "head") {
            f.kind = Kind::Head;
        } else if (up && up->kind == Kind::Opml && name == "body") {
            f.kind = Kind::Body;
        } else if (up && (up->kind == Kind::Head || up->kind == Kind::HeadElement)) {
            f.kind = Kind::HeadElement;
            openHeadElement(name);
        } else {
            f.kind = Kind::Item;
            f.plain = name == "outline";
            f.id = outline().append(up && up->kind == Kind::Item ? up->id : 0);
            if (!f.plain) notice("Unknown element <" + string(name) + ">, made into items");
            readItem(f);
        }
        sawRoot_ = true;
        if (f.kind == Kind::Head || f.kind == Kind::Body)
            for (auto& a : attributes_)
                if (a.name.starts_with("xmlns:")) keepRootAttribute(a);
        stack_.push_back(std::move(f));
    }

    string_view decoded(string_view raw) {
        scratch_.clear();
        decode(raw, true, scratch_);
        return scratch_;
    }

    void keepRootAttribute(const Attribute& a) {
        string value(decoded(a.raw));
        string name = safeName(a.name);
        if (name.starts_with("xmlns:")) {
            string prefix = name.substr(6);
            if (value.empty() || prefix == "xml" || prefix == "xmlns") return;
            if (value == kWillowNamespace) return;  // written back when it is needed
        } else {
            notePrefix(name);
        }
        for (auto& [n, v] : rootAttributes_)
            if (n == name) return;
        rootAttributes_.emplace_back(name, value);
    }

    void notePrefix(string_view name) {
        size_t colon = name.find(':');
        if (colon != name.npos && !name.starts_with("xml:") && !name.starts_with("xmlns:"))
            prefixes_.emplace(name.substr(0, colon));
    }

    void keep(string_view rawName, string_view value) {
        string name = safeName(rawName);
        // A damaged name must not turn into one of ours once it is cleaned up.
        static const std::unordered_set<string_view> reserved = {
            "text", "_note", "complete", "_complete", "collapsed", "created", "changed", "xmlns"};
        if (reserved.count(name)) name = "original-" + name;
        notePrefix(name);
        kept_ += ' ';
        kept_ += name;
        kept_ += "=\"";
        appendEscaped(kept_, value);
        kept_ += '"';
    }

    void readItem(Frame& f) {
        Outline& o = outline();
        ItemId id = f.id;
        bool hasText = false;
        string_view title;
        kept_.clear();
        for (auto& a : attributes_) {
            string_view name = a.name;
            bool simple = a.raw.find_first_of("&\r\n\t") == a.raw.npos;
            string_view value = simple ? a.raw : decoded(a.raw);
            if (name == "text") {
                hasText = true;
                if (f.plain) o.setText(id, value);
                else f.text = value;
            } else if (name == "_note") {
                o.setNote(id, value);
            } else if (name == "complete" || name == "_complete") {
                if (value == "true" || value == "1" || value == "yes") o[id].flags |= kComplete;
                else if (value != "false" && value != "0" && value != "no" && !value.empty()) odd(name, value);
            } else if (name == "collapsed") {
                if (value == "true" || value == "1" || value == "yes") o[id].flags |= kCollapsed;
                else if (value != "false" && value != "0" && value != "no" && !value.empty()) odd(name, value);
            } else if (name == "created" || name == "changed") {
                uint32_t minutes = parseDate(value);
                if (minutes) (name == "created" ? o[id].created : o[id].changed) = minutes;
                else if (!value.empty()) odd(name, value);
            } else if (name == "xmlns") {
                // The item itself becomes an OPML outline, so this no longer applies.
            } else if (name.starts_with("xmlns:")) {
                keepRootAttribute(a);
                string fixed = safeName(name);
                for (auto& [n, v] : rootAttributes_)
                    if (n == fixed && v != value && !value.empty() && fixed != "xmlns:xml" && fixed != "xmlns:xmlns")
                        keep(fixed, value);
            } else {
                if (name == "title") title = a.raw;
                else if (!kKnownAttributes.count(name))
                    notice("Unknown attribute " + string(name) + ", kept with its item");
                keep(name, value);
            }
        }
        if (f.plain && !hasText && !title.empty()) o.setText(id, decoded(title));
        if (!kept_.empty()) o.setAttrs(id, uniqueNames(kept_));
    }

    // Names can only collide after odd characters were replaced, which is rare.
    string uniqueNames(const string& attrs) {
        std::unordered_set<string> seen;
        string out;
        size_t i = 0;
        while (i < attrs.size()) {
            size_t eq = attrs.find("=\"", i);
            size_t end = attrs.find('"', eq + 2) + 1;
            string name = attrs.substr(i + 1, eq - i - 1);
            while (!seen.insert(name).second) name += '_';
            out += ' ' + name + attrs.substr(eq, end - eq);
            i = end;
        }
        return out;
    }

    // A value we can't use in an attribute we own: keep it under another name.
    void odd(string_view name, string_view value) {
        notice("Attribute " + string(name) + " with an unexpected value, kept as original-" + string(name));
        string copy(value);
        keep("original-" + string(name), copy);
    }

    void openHeadElement(string_view name) {
        bool top = stack_.back().kind == Kind::Head;
        if (!top && insideOurs()) return;
        if (top && ours(name)) {
            if (name == "willow:position")
                for (auto& a : attributes_) {
                    uint64_t v = 0;
                    for (char c : a.raw)
                        if (c >= '0' && c <= '9' && v < UINT32_MAX) v = v * 10 + (c - '0');
                    if (a.name == "item") cursor_ = v;
                    if (a.name == "zoom") zoom_ = v;
                }
            return;
        }
        if (top && !kKnownHead.count(name))
            notice("Unknown element <" + string(name) + "> in the head, kept");
        string& out = outline().headExtra;
        flushHeadText();
        if (top) out += "  ";
        string tag = safeName(name);
        notePrefix(tag);
        out += '<' + tag;
        kept_.clear();
        for (auto& a : attributes_) {
            string value(decoded(a.raw));
            if (a.name == "xmlns" || a.name.starts_with("xmlns:")) {
                if (!value.empty() && a.name != "xmlns:xml" && a.name != "xmlns:xmlns") keep(a.name, value);
            } else {
                keep(a.name, value);
            }
        }
        out += uniqueNames(kept_) + '>';
    }

    // Head elements the program writes itself, so they are not kept as foreign ones.
    // Folds are read from each item, not from expansionState, which only counts lines.
    static bool ours(string_view name) {
        return name == "title" || name == "flavor" || name == "expansionState" ||
               name == "vertScrollState" || name == "willow:position";
    }

    bool insideOurs() const {
        for (size_t i = 1; i < stack_.size(); i++)
            if (stack_[i - 1].kind == Kind::Head) return ours(stack_[i].name);
        return false;
    }

    void flushHeadText() {
        Frame& f = stack_.back();
        if (f.kind != Kind::HeadElement) return;
        if (!insideOurs()) appendEscaped(outline().headExtra, f.text);
        f.text.clear();
    }

    static string oneLine(string_view s) {
        string out;
        for (char c : s) {
            if (!isSpace(c)) out += c;
            else if (!out.empty() && out.back() != ' ') out += ' ';
        }
        while (!out.empty() && out.back() == ' ') out.pop_back();
        return out;
    }

    void pop() {
        Frame& f = stack_.back();
        Outline& o = outline();
        if (f.kind == Kind::HeadElement) {
            if (insideOurs()) {
                if (f.name == "title" && stack_[stack_.size() - 2].kind == Kind::Head) o.title = oneLine(f.text);
            } else {
                flushHeadText();
                o.headExtra += "</" + safeName(f.name) + '>';
                if (stack_[stack_.size() - 2].kind == Kind::Head) o.headExtra += '\n';
            }
        } else if (f.kind == Kind::Item) {
            if (!f.plain) {
                string text(f.name), inside = oneLine(f.text);
                if (!inside.empty()) text += ": " + inside;
                o.setText(f.id, text);
            } else if (!f.text.empty()) {
                string inside = oneLine(f.text);
                if (!inside.empty()) {
                    notice("Text between tags, added to its item");
                    if (!o[f.id].textLen) o.setText(f.id, inside);
                    else {
                        string note(o.note(f.id));
                        o.setNote(f.id, note.empty() ? inside : note + '\n' + inside);
                    }
                }
            }
        } else {
            string inside = oneLine(f.text);
            if (!inside.empty()) {
                notice("Text between tags, made into an item");
                o.setText(o.append(0), inside);
            }
        }
        stack_.pop_back();
    }

    void finish() {
        Outline& o = outline();
        // Every prefix in use needs a declaration, or other programs refuse the file.
        for (auto& p : prefixes_) {
            string name = "xmlns:" + p;
            bool found = false;
            for (auto& [n, v] : rootAttributes_) found |= n == name;
            if (!found) rootAttributes_.emplace_back(name, "urn:unknown:" + p);
        }
        for (auto& [n, v] : rootAttributes_) {
            o.rootAttrs += ' ' + n + "=\"";
            appendEscaped(o.rootAttrs, v);
            o.rootAttrs += '"';
        }
        // Items are numbered in reading order, so a position is simply an id.
        if (cursor_ <= o.count()) o.cursor = ItemId(cursor_);
        if (zoom_ <= o.count()) o.zoom = ItemId(zoom_);
        if (!sawRoot_) notice("No XML was found in this file");
    }
};

}  // namespace

ReadResult readOutline(string data) { return Reader(std::move(data)).run(); }

}  // namespace willow
