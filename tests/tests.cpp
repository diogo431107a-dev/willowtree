// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// Plain tests with no framework. Prints what failed; exit code 0 means all passed.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>

#include "../src/editor.h"
#include "../src/markdown.h"
#include "../src/willow_file.h"

using namespace willow;
using std::string;

static int checks = 0, failures = 0;
#define CHECK(x) (++checks, (x) ? void() : (++failures, void(std::printf("FAILED line %d: %s\n", __LINE__, #x))))
#define CHECK_EQ(a, b)                                                                                        \
    do {                                                                                                      \
        ++checks;                                                                                             \
        string got_(a), want_(b);                                                                              \
        if (got_ != want_)                                                                                      \
            ++failures, std::printf("FAILED line %d\n  got:  %s\n  want: %s\n", __LINE__, got_.c_str(), want_.c_str()); \
    } while (0)

// The tree as indented text, with notes after a bar.
static string show(const Outline& o) {
    string s;
    for (ItemId id = o[0].first; id; id = o.following(id)) {
        for (ItemId up = o[id].parent; up; up = o[up].parent) s += '-';
        s += string(o[id].text());
        if (!o.note(id).empty()) s += "|" + string(o.note(id));
        if (o[id].flags & kComplete) s += " [done]";
        if (o[id].flags & kCollapsed) s += " [folded]";
        s += '\n';
    }
    return s;
}

static bool noticed(const ReadResult& r, const string& part) {
    for (auto& n : r.notices)
        if (n.what.find(part) != string::npos) return true;
    return false;
}

static string body(const string& inside) { return "<opml version=\"2.0\"><body>" + inside + "</body></opml>"; }

static void plainFile() {
    auto r = readOutline(R"(<?xml version="1.0" encoding="UTF-8"?>
<opml version="2.0">
<head><title>Scratch &amp; more</title><flavor>dynalist</flavor></head>
<body>
  <outline text="Chapter ideas" created="2027-01-01T09:10Z">
    <outline text="Opening scene" _note="First line&#10;Second line" />
    <outline text="Name the river" complete="true" changed="2027-01-02T16:45Z" collapsed="true"/>
  </outline>
  <outline text="Ação, coração &#233; 😀"/>
</body>
</opml>)");
    CHECK_EQ(show(r.outline),
             "Chapter ideas\n-Opening scene|First line\nSecond line\n-Name the river [done] [folded]\n"
             "Ação, coração é 😀\n");
    CHECK_EQ(r.outline.title, "Scratch & more");
    CHECK(r.notices.empty());
    CHECK_EQ(formatDate(r.outline[1].created), "2027-01-01T09:10Z");
    CHECK_EQ(formatDate(r.outline[3].changed), "2027-01-02T16:45Z");
}

static void roundTrip() {
    Outline o;
    o.title = "a < b & \"c\"";
    ItemId a = o.append(0);
    o.setText(a, "vector<a> and <T> &amp; \"quotes\" 'single'  two spaces\tand a tab");
    o.setNote(a, "one\r\ntwo\rthree\n\n  indented\tend ");
    ItemId b = o.append(a);
    o.setText(b, "line\nbreak \x01\x02 and bad byte \xE7");
    o[b].flags = kComplete | kCollapsed;
    o[b].created = 30000000;
    o[b].changed = 30000001;
    ItemId c = o.append(0);
    o.cursor = b;
    o.zoom = a;
    CHECK_EQ(o[b].text(), "line break  and bad byte ç");
    CHECK_EQ(o.note(a), "one\ntwo\nthree\n\n  indented\tend ");

    string first = outlineToString(o, Format::Willow);
    auto r = readOutline(first);
    CHECK(r.notices.empty());
    CHECK_EQ(show(r.outline), show(o));
    CHECK_EQ(r.outline.title, o.title);
    CHECK(r.outline.cursor == b && r.outline.zoom == a);
    CHECK(r.outline[b].created == 30000000 && r.outline[b].changed == 30000001);
    CHECK(r.outline[c].textLen == 0);
    CHECK_EQ(outlineToString(r.outline, Format::Willow), first);

    string opml = outlineToString(o, Format::Opml);
    CHECK(opml.find("<flavor>dynalist</flavor>") != string::npos);
    for (const char* local : {"collapsed", "created", "changed", "willow"}) CHECK(opml.find(local) == string::npos);
    CHECK(opml.find("one&#10;two") != string::npos);

    string part = outlineToString(o, Format::Opml, a);
    CHECK_EQ(show(readOutline(part).outline),
             string(o[a].text()) + "|" + string(o.note(a)) + "\n-line break  and bad byte ç [done]\n");
}

static void unknownThingsAreKept() {
    auto r = readOutline(R"(<opml version="2.0" xmlns:x="urn:x"><head><dateCreated>then</dateCreated>
<mood level="3">calm &amp; <b>bright</b></mood></head><body>
<outline text="a" heading="2" x:tag="one &lt; two" type="rss"><video src="v.mp4">A film<part/></video></outline>
<outline title="only a title"/></body></opml>)");
    CHECK_EQ(show(r.outline), "a\n-video: A film\n--part\nonly a title\n");
    CHECK(noticed(r, "attribute heading") && noticed(r, "attribute x:tag") && noticed(r, "<video>") && noticed(r, "<mood>"));
    CHECK(!noticed(r, "type") && !noticed(r, "dateCreated"));
    for (Format f : {Format::Willow, Format::Opml}) {
        string s = outlineToString(r.outline, f);
        for (const char* kept : {"heading=\"2\"", "x:tag=\"one &lt; two\"", "xmlns:x=\"urn:x\"", "src=\"v.mp4\"", "type=\"rss\"",
                                 "<mood level=\"3\">calm &amp; <b>bright</b></mood>", "<dateCreated>then</dateCreated>"})
            CHECK(s.find(kept) != string::npos);
        CHECK_EQ(outlineToString(readOutline(s).outline, f), s);
    }
    CHECK(r.notices.size() && r.notices[0].line == 2);
}

static void otherXml() {
    auto r = readOutline(R"(<?xml version="1.0"?><!DOCTYPE lei [<!ENTITY a "b">]>
<lei numero="10.406"><artigo>Art. 1&ordm; Toda pessoa &eacute; capaz.<paragrafo text="x" created="ontem">&sect; 1<![CDATA[º <raw>]]></paragrafo></artigo></lei>)");
    CHECK_EQ(show(r.outline), "lei\n-artigo: Art. 1º Toda pessoa é capaz.\n--paragrafo: x§ 1º <raw>\n");
    string s = outlineToString(r.outline, Format::Willow);
    CHECK(s.find("original-created=\"ontem\"") != string::npos);
    CHECK(s.find("numero=\"10.406\"") != string::npos);
}

static void damagedFiles() {
    auto r = readOutline("<opml><body><outline text=\"a\"><outline text=\"b\"/><outline text=\"c");
    CHECK_EQ(show(r.outline), "a\n-b\n-c\n");
    CHECK(noticed(r, "ends early"));

    r = readOutline(body("\n<outline text=\"a>\n<outline text=\"b\"/>\n</outline>\n<outline text=\"c/>\n<outline text=\"d\"/>\n"));
    CHECK_EQ(show(r.outline), "a\n-b\nc\nd\n");
    CHECK(noticed(r, "missing closing quote"));

    r = readOutline(body("<outline text='a'><outline text=b></outline></wrong></outline><outline text=\"1 < 2 & 3\" text=\"no\"/>"));
    CHECK_EQ(show(r.outline), "a\n-b\n1 < 2 & 3\n");
    CHECK(noticed(r, "closing tag") && noticed(r, "repeated"));

    r = readOutline(body("<outline text=\"a\"><video><outline text=\"b\"/></outline><outline text=\"c\"/>"));
    CHECK_EQ(show(r.outline), "a\n-video\n--b\nc\n");
    CHECK(noticed(r, "never closed"));

    for (const char* junk : {"", " ", "just text", "<", "<<<>>>", "</a>", "<!--", "<![CDATA[", "<a b", "<a =\"\"\">", "&", "<?", "<!DOCTYPE ["}) {
        auto j = readOutline(junk);
        CHECK(!j.notices.empty());
        readOutline(outlineToString(j.outline, Format::Willow));
    }
    r = readOutline("<opml><head><title>A <b>bold</b> title</title></head><body/></opml>");
    CHECK_EQ(r.outline.headExtra, "");
}

static void encodings() {
    string want = "Ação\n";
    CHECK_EQ(show(readOutline("<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>" + body("<outline text=\"A\xE7\xE3o\"/>")).outline), want);
    auto wrong = readOutline(body("<outline text=\"A\xE7\xE3o\"/>"));
    CHECK_EQ(show(wrong.outline), want);
    CHECK(noticed(wrong, "not valid"));
    CHECK_EQ(show(readOutline("\xEF\xBB\xBF" + body("<outline text=\"Ação\"/>")).outline), want);
    string ascii = body("<outline text=\"A&#231;&#xE3;o\"/>"), le = "\xFF\xFE", be = "\xFE\xFF";
    for (char c : ascii) le += c, le += '\0', be += '\0', be += c;
    CHECK_EQ(show(readOutline(le).outline), want);
    CHECK_EQ(show(readOutline(be).outline), want);
    CHECK_EQ(cleanUtf8("a\xED\xA0\x80" "b\xEF\xBF\xBF" "c\x93"), "aí\xC2\xA0\xE2\x82\xAC" "bc\xE2\x80\x9C");
}

static void dates() {
    CHECK_EQ(formatDate(parseDate("Fri, 01 Jan 2027 01:15:43 GMT")), "2027-01-01T01:15Z");
    CHECK_EQ(formatDate(parseDate("2026-12-31T22:15:43.120-03:00")), "2027-01-01T01:15Z");
    CHECK_EQ(formatDate(parseDate("2028-02-29")), "2028-02-29T00:00Z");
    for (const char* bad : {"", "yesterday", "2027-13-01", "2027-01-01T25:00Z", "2027-01-01T10:00Zebra", "01 Foo 2027"})
        CHECK(parseDate(bad) == 0);
}

static void deepTree() {
    Outline o;
    ItemId at = 0;
    for (int i = 0; i < 100000; i++) o.setText(at = o.append(at), "x");
    auto r = readOutline(outlineToString(o, Format::Willow));
    CHECK(r.outline.count() == 100000 && r.outline[100000].parent == 99999);
}

static void saving() {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / fs::path(u8"willow-tests-ação");
    fs::remove_all(dir);
    fs::create_directories(dir);
    fs::path file = dir / fs::path(u8"canção.willow");
    Outline o;
    o.setText(o.append(0), "first");
    CHECK_EQ(saveFile(o, file, Format::Willow), "");
    o.setText(o.append(0), "second");
    CHECK_EQ(saveFile(o, file, Format::Willow), "");
    ReadResult r;
    CHECK_EQ(loadFile(file, r), "");
    CHECK_EQ(show(r.outline), "first\nsecond\n");
    CHECK(std::distance(fs::directory_iterator(dir), fs::directory_iterator()) == 1);  // nothing left behind
    CHECK(!loadFile(dir / "missing.willow", r).empty());
    CHECK(!saveFile(o, dir / "no such folder" / "a.willow", Format::Willow).empty());
    fs::create_directories(dir / "taken.willow" / "inside");  // the replace must fail here
    CHECK(!saveFile(o, dir / "taken.willow", Format::Willow).empty());
    CHECK(!fs::exists(dir / "taken.willow.tmp"));
    fs::remove_all(dir);
}

// Random damage must never crash the reader, and what it writes must read back the same.
static void randomDamage() {
    string good = outlineToString(readOutline(R"(<opml xmlns:x="urn:x"><head><title>t</title><mood a="1">m</mood></head><body>
<outline text="a &amp; é" _note="n&#10;m" x:y="1" created="2027-01-01T09:10Z"><foo bar='2'>t<!-- c --><![CDATA[<]]></foo></outline>
<outline text="b" complete="true"/></body></opml>)").outline, Format::Willow);
    good += "<?pi?><!-- c --><![CDATA[x]]><foo bar='2' y:z=\"1\">t</foo>";
    unsigned seed = 1;
    auto next = [&] { return (seed = seed * 1103515245 + 12345) >> 16 & 0x7FFF; };
    const string bytes = "<>/=\"'&; \n!?-[]:ax\xC3\xA9\xFF\x01";
    for (int i = 0; i < 20000; i++) {
        string s = good;
        for (unsigned k = next() % 6 + 1; k; k--) {
            size_t at = next() % s.size();
            switch (next() % 4) {
                case 0: s[at] = bytes[next() % bytes.size()]; break;
                case 1: s.erase(at, next() % 20); break;
                case 2: s.insert(at, 1, bytes[next() % bytes.size()]); break;
                case 3: s.insert(at, s.substr(next() % s.size(), next() % 40)); break;
            }
        }
        string once = outlineToString(readOutline(s).outline, Format::Willow);
        auto again = readOutline(once);
        if (outlineToString(again.outline, Format::Willow) != once) {
            CHECK_EQ(outlineToString(again.outline, Format::Willow), once);
            break;
        }
        if (i % 10 == 0 && std::getenv("WILLOW_DUMP"))  // for checking with another XML parser
            std::ofstream(string(std::getenv("WILLOW_DUMP")) + "/" + std::to_string(i) + ".xml", std::ios::binary) << once;
    }
    checks++;
}

static Editor editing(const string& lines) {
    Editor e;
    e.open(outlineFromPaste(lines));
    return e;
}

// The rows must always be what a fresh walk over the tree would give.
static bool rowsRight(Editor& e) {
    std::vector<ItemId> want;
    const Outline& o = e.outline();
    std::function<void(ItemId)> walk = [&](ItemId id) {
        want.push_back(id);
        if (!(o[id].flags & kCollapsed) || id == e.zoom())
            for (ItemId c = o[id].first; c; c = o[c].next) walk(c);
    };
    if (e.zoom()) walk(e.zoom());
    else for (ItemId c = o[0].first; c; c = o[c].next) walk(c);
    return want == e.rows() && e.rowOf(e.cursor()) < want.size();
}

static void editingBasics() {
    Editor e = editing("a\n\tb\n\t\tc\n\td\ne\n");
    const Outline& o = e.outline();
    ItemId a = e.rows()[0], b = e.rows()[1], c = e.rows()[2], d = e.rows()[3], last = e.rows()[4];
    const string start = show(o);
    CHECK_EQ(start, "a\n-b\n--c\n-d\ne\n");
    CHECK(e.depthOf(c) == 2 && !e.modified());

    CHECK(e.indent(last, last));
    CHECK_EQ(show(o), "a\n-b\n--c\n-d\n-e\n");
    CHECK(!e.indent(a, a) && !e.outdent(a, a) && !e.moveUp(a, a));
    CHECK(e.moveUp(d, last));
    CHECK_EQ(show(o), "a\n-d\n-e\n-b\n--c\n");
    CHECK(e.moveUp(d, last));
    CHECK_EQ(show(o), "d\ne\na\n-b\n--c\n");
    CHECK(e.moveDown(c, c));
    CHECK_EQ(show(o), "d\ne\na\n-b\n-c\n");
    CHECK(rowsRight(e) && e.modified());
    while (e.undo()) CHECK(rowsRight(e));
    CHECK_EQ(show(o), start);
    CHECK(!e.modified());

    e.setText(b, "one two");
    e.setNote(b, "n1");
    CHECK(e.split(b, 3) == e.rows()[2]);  // it has children on show, so the rest goes inside
    CHECK_EQ(show(o), "a\n-one|n1\n-- two\n--c\n-d\ne\n");
    e.setNote(e.rows()[2], "n2");
    CHECK(e.joinUp(e.rows()[2]) == 3);
    CHECK_EQ(show(o), "a\n-one two|n1\nn2\n--c\n-d\ne\n");
    CHECK(e.split(d, 0) == d);
    CHECK(e.split(last, 1) == e.rows().back());
    CHECK_EQ(show(o), "a\n-one two|n1\nn2\n--c\n-\n-d\ne\n\n");
    CHECK(rowsRight(e));

    e.setFolded(a, true);
    CHECK(e.rows().size() == 3 && rowsRight(e));
    CHECK(e.undo() && e.undo());
    CHECK(rowsRight(e));
    CHECK(e.remove(a, last));  // everything goes, and an empty line stays
    CHECK_EQ(show(o), "\n");
    CHECK(e.undo() && rowsRight(e));

    const string before = show(o);
    CHECK(e.duplicate(b, b) && o[e.cursor()].prev == b && rowsRight(e));
    CHECK(o.note(e.cursor()) == o.note(b) && o[o[e.cursor()].first].text() == o[o[b].first].text());
    CHECK(e.undo() && show(o) == before && rowsRight(e));

    e.zoomTo(b);
    CHECK(e.rows()[0] == b && e.depthOf(c) == 0 && rowsRight(e));
    CHECK(!e.outdent(c, c) && !e.remove(b, b) && e.joinUp(b) == string::npos);
    CHECK(o[e.split(b, 7)].parent == b);
    CHECK(rowsRight(e));
    e.zoomTo(0);
    CHECK(e.cursor() == b && rowsRight(e));
}

static void findAndPaste() {
    Editor e = editing("Leis\n\tCódigo Civil\n\t\tArt. 1º Da CAPACIDADE\nOutra coisa\n\tação civil\n");
    const Outline& o = e.outline();
    ItemId code = e.rows()[1], art = e.rows()[2], action = e.rows()[4];
    e.setFolded(e.rows()[0], true);
    CHECK(e.find("civil", 0) == code);
    CHECK(e.find("CIVIL acao", code) == action);
    CHECK(e.find("civil", action) == code && e.find("civil", code, true) == action);
    CHECK(e.find("civil", action, true) == code);
    CHECK(e.find("nothing", code) == 0 && e.find("  ", code) == 0);
    CHECK(e.find("capacidade", art) == art);
    e.reveal(art);
    CHECK(e.rowOf(art) == 2 && rowsRight(e));
    CHECK_EQ(searchKey("ÀÇÃO Æ ß ñ e\xCC\x81"), "acao æ ß n e");

    CHECK_EQ(e.asText(code, code), "Código Civil\n\tArt. 1º Da CAPACIDADE\n");
    string copy = outlineToString(o, Format::Opml, code, code);
    CHECK_EQ(show(readOutline(copy).outline), "Código Civil\n-Art. 1º Da CAPACIDADE\n");
    string two = outlineToString(o, Format::Opml, o[0].first, o[0].last);
    CHECK_EQ(show(readOutline(two).outline), show(o));
    ItemId child = outlineFromPaste("x").count();
    CHECK(child == 1);

    ItemId empty = e.split(action, 100);
    ItemId pasted = e.paste(empty, outlineFromPaste("<opml xmlns:k=\"urn:k\"><body><outline text=\"p\" k:z=\"1\" _note=\"n\"><outline text=\"q\"/></outline></body></opml>"));
    CHECK(e.cursor() == pasted && rowsRight(e));
    CHECK_EQ(show(o).substr(show(o).find("-ação")), "-ação civil\n-p|n\n--q\n");
    CHECK(outlineToString(o, Format::Willow).find("xmlns:k=\"urn:k\"") != string::npos);
    e.paste(e.rows()[0], outlineFromPaste("  * one\r\n      - two\r\n\r\n  * three"));
    CHECK_EQ(show(o).substr(0, 23), "Leis\n-one\n--two\n-three\n");
    CHECK(rowsRight(e));
}

// Thousands of random commands: the rows stay right, and undo and redo lead back exactly.
static void randomEditing() {
    unsigned seed = 7;
    auto next = [&](size_t n) { return size_t((seed = seed * 1103515245 + 12345) >> 16 & 0x7FFF) % n; };
    for (int round = 0; round < 60; round++) {
        Editor e = editing("a\n\tb\n\t\tc\n\td\ne\n\tf\n\t\tg\n\t\t\th\ni\n");
        const Outline& o = e.outline();
        auto text = [&] {
            string s;
            for (ItemId id = o[0].first; id; id = o.following(id))
                s += std::to_string(id) + "<" + std::to_string(o[id].parent) + string(o[id].text()) + "|" + string(o.note(id)) + std::to_string(o[id].flags & kComplete);
            return s;
        };
        std::vector<string> states{text()};
        for (int i = 0; i < 200; i++) {
            ItemId id = e.rows()[next(e.rows().size())], last = id;
            e.setCursor(id);
            if (id != e.zoom())
                while (o[last].next && next(2)) last = o[last].next;
            switch (next(16)) {
                case 0: e.setText(id, "t" + std::to_string(i)); break;
                case 1: e.setNote(id, next(2) ? "n" : ""); break;
                case 2: case 3: e.split(id, next(4)); break;
                case 4: e.joinUp(id); break;
                case 5: e.indent(id, last); break;
                case 6: e.outdent(id, last); break;
                case 7: e.moveUp(id, last); break;
                case 8: e.moveDown(id, last); break;
                case 9: if (!next(3)) e.remove(id, last); break;
                case 10: e.toggleComplete(id, last); break;
                case 11: e.setFolded(id, next(2)); break;
                case 12: e.zoomTo(next(2) ? id : 0); break;
                case 13: if (!next(4)) e.setAllFolded(next(2)); break;
                case 14: if (!next(3)) e.paste(id, outlineFromPaste("p\n\tq\nr")); break;
                case 15: if (!next(4)) e.duplicate(id, last); break;
            }
            if (!rowsRight(e)) {
                CHECK(!"rows are wrong after a command");
                return;
            }
            if (text() != states.back()) states.push_back(text());
        }
        size_t n = 0;
        std::vector<string> back{text()};
        while (e.undo()) {
            n++;
            if (!rowsRight(e)) return CHECK(!"rows are wrong after undo");
            if (text() != back.back()) back.push_back(text());
        }
        std::reverse(back.begin(), back.end());
        CHECK(back == states);
        CHECK(!e.modified());
        while (e.redo()) {
            n--;
            if (!rowsRight(e)) return CHECK(!"rows are wrong after redo");
        }
        CHECK(n == 0 && text() == states.back());
    }
}

static string imported(const string& markdown) { return show(readMarkdown(markdown).outline); }

static void markdownFiles() {
    // Headings are the levels; a level can be skipped.
    CHECK_EQ(imported("intro\n# A\ntext\nmore\n\nsecond\n### B ###\nb\n## C\nD\n===\nE\n---\ne"),
             "intro\nA\n-text more\n-second\n-B\n--b\n-C\nD\n-E\n--e\n");
    // Lists, nested as people write them, with tabs, two spaces or four.
    CHECK_EQ(imported("# L\n- a\n  - b\n    * c\n- d\n\n1. one\n  - in\n2. two\n\t- tab\n\t\t- deep\n\nafter"),
             "L\n-a\n--b\n---c\n-d\n-1. one\n--in\n-2. two\n--tab\n---deep\n-after\n");
    CHECK_EQ(imported("- [ ] open\n- [x] closed\n- - twice\n-\n  late\n- # Head"),
             "open\nclosed [done]\n\n-twice\nlate\nHead\n");
    CHECK_EQ(imported("- a\nlazy\n\n  more\n  - b\n\n  last"), "a lazy|more\n-b\n-last\n");
    CHECK_EQ(imported("in 1999.\n2. not a list\n- a list"), "in 1999. 2. not a list\na list\n");
    // Code and tables go into notes, untouched.
    CHECK_EQ(imported("Run:\n\n```sh\n# no heading\n\n  ls *\n```\nDone"), "Run:|```sh\n# no heading\n\n  ls *\n```\nDone\n");
    CHECK_EQ(imported("# T\n| a | b |\n|---|---|\n| 1 | 2 |\n\n- x\n  ```\n  y\n  ```\n- z\n\n      code\n\n    fo"),
             "T|| a | b |\n|---|---|\n| 1 | 2 |\n-x|```\ny\n```\n-z|    code\n\nfo\n");
    CHECK_EQ(imported("    first\n\n    second\n\nnext"), "Code|    first\n\n    second\nnext\n");
    CHECK_EQ(imported("> one\n> two\n>\n> - three\nlazy\n\n> ```\n> x\n> ```"), "> one two\n> - three lazy|> ```\n> x\n> ```\n");
    CHECK_EQ(imported("a\r\nb\r\n\r\n\tcode\rlast"), "a b|    code\nlast\n");
    CHECK_EQ(imported(""), "");

    // Bold and italics as Yggdrasil writes them; addresses and code stay as they are.
    CHECK_EQ(imported("*i* _i_ **b** __b__ ***both*** ~~s~~ `*c*` snake_case_name 2 * 3 * 4"),
             "__i__ __i__ **b** **b** __**both**__ ~~s~~ `*c*` snake_case_name 2 * 3 * 4\n");
    CHECK_EQ(imported("[_t_](http://a.b/_c_) <http://d.e/_f_> snake\\_case \\*no\\* 1\\. C:\\dir"),
             "[_t_](http://a.b/_c_) http://d.e/_f_ snake_case \\*no\\* 1. C:\\dir\n");

    auto r = readMarkdown("---\ntitle: \"My notes\"\ntags: x\n---\ntext  \nbroken\n\n---\n\n<!-- gone\n# gone -->\n<div>\nkept\n</div>\n\n[a]: http://b.c\n```\nopen");
    CHECK_EQ(r.outline.title, "My notes");
    CHECK_EQ(show(r.outline), "Front matter|title: \"My notes\"\ntags: x\ntext broken|<div>\nkept\n</div>\n[a]: http://b.c|```\nopen\n");
    for (auto what : {"Front matter", "Line breaks", "Dividing", "Comments", "HTML", "Addresses", "never closed"}) CHECK(noticed(r, what));
    for (auto& n : r.notices) if (n.what.starts_with("HTML")) CHECK(n.line == 12);
    CHECK(readMarkdown("# A\n\n- **b**\n\ntext").notices.empty());

    // The name decides how a file is read, and the result survives being saved.
    auto path = std::filesystem::temp_directory_path() / "willow-test.MD";
    std::ofstream(path, std::ios::binary) << "\xEF\xBB\xBF# latin1 \xC3\xA7\n- a & <b>\n";
    ReadResult f;
    CHECK_EQ(loadFile(path, f), "");
    std::filesystem::remove(path);
    CHECK_EQ(show(f.outline), "latin1 \xC3\xA7\n-a & <b>\n");
    CHECK_EQ(show(readOutline(outlineToString(f.outline, Format::Willow)).outline), show(f.outline));
}

// One letter for the style of each UTF-16 unit.
static string colours(const string& text, bool note = false) {
    size_t units = 0;
    for (unsigned char c : text) units += (c & 0xC0) == 0x80 ? 0 : c >= 0xF0 ? 2 : 1;
    string s(units, '.');
    for (auto& span : markdownSpans(text, note)) {
        CHECK(span.at + span.length <= units);
        for (uint32_t i = 0; i < span.length && span.at + i < units; i++) s[span.at + i] = ".HBIXSLCMcb"[size_t(span.style)];
    }
    return s;
}

static void markdownColours() {
    CHECK_EQ(colours("a **b** __c__ *d* _e_ ~~f~~ `g`"), "..MMBMM.MMIMM.MIM.MIM.MMSMM.ccc");
    CHECK_EQ(colours("**b __i__**"), "MMBBMMXMMMM");
    CHECK_EQ(colours("my__i__x snake_case 2*3*4 a_b_c"), "..MMIMM..............MIM.......");
    CHECK_EQ(colours("# Title"), "MHHHHHH");
    CHECK_EQ(colours("#tag 1. x - y"), ".............");
    CHECK_EQ(colours("> a *b*"), "M...MIM");
    CHECK_EQ(colours("> # a"), "M.MHH");
    CHECK_EQ(colours("\xC3\xA7 \xF0\x9F\x98\x80 **\xC3\xA3**"), ".....MMBMM");
    CHECK_EQ(colours("see [a](http://b) http://c."), "....LLLLLLLLLLLLL.LLLLLLLL.");
    CHECK_EQ(colours("a **b\nc** d\n\ne *f", true), "..MMBBBMM........");
    CHECK_EQ(colours("x\n```\n*a*\n```\n*b*", true), "..bbb.bbb.bbb.MIM");
    CHECK_EQ(colours("- [x] *a*\n1. b\n> c\n***", true), "MMMMM.MIM.MM...M...MMM");
    CHECK_EQ(colours("a|b\n-|-\n1|2\n\n    *c*", true), "bbb" "b" "bbb.bbb..bbbbbbb");
}

static void randomMarkdown() {
    const string pieces[] = {"*", "**", "_", "__", "~~", "`", "```", "[", "](", ")", "<", ">", "<!--", "-->", "- ", "1. ", "# ", "\n", "\n\n", "    ", "\t",
                             "|", "|-|", "---", "=", "\\", "http://", "a", "\xC3\xA7", "\xF0\x9F\x98\x80", "\xFF", " ", "[x] ", "<div>", "</script>", "\r"};
    unsigned seed = 7;
    auto next = [&](unsigned n) { return (seed = seed * 1103515245 + 12345) / 65536 % n; };
    for (int round = 0; round < 20000; round++) {
        string s;
        for (unsigned i = next(40); i; i--) s += pieces[next(unsigned(std::size(pieces)))];
        auto r = readMarkdown(s);
        if (round % 10 == 0) CHECK_EQ(show(readOutline(outlineToString(r.outline, Format::Willow)).outline), show(r.outline));
        s = cleanUtf8(s);
        colours(s), colours(s, true);
    }
    // Nothing may take time that grows with the square of the size.
    auto start = std::chrono::steady_clock::now();
    for (const string& piece : pieces) {
        string s;
        while (s.size() < 200000) s += piece;
        readMarkdown(s), markdownSpans(s, true);
        string t;
        while (t.size() < 200000) t += piece + "a";
        readMarkdown(t), markdownSpans(t, false);
    }
    auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    string book;
    for (int i = 0; book.size() < 50000000; i++) book += (i % 50 ? "- Art. " : "## Chapter ") + std::to_string(i) + ". Some *words* of the law, and a few more of them to fill the line.\n";
    start = std::chrono::steady_clock::now();
    auto r = readMarkdown(std::move(book));
    std::printf("Markdown: awkward text in %d ms, 50 MB with %u items in %d ms\n", int(took), r.outline.count(),
                int(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()));
}

static void millionItems() {
    Outline o;
    ItemId parents[6] = {};
    for (unsigned i = 0; i < 1000000; i++) {
        unsigned depth = i % 7 ? i % 5 : 0;
        while (depth && !parents[depth]) depth--;
        ItemId id = o.append(parents[depth]);
        parents[depth + 1 < 6 ? depth + 1 : 5] = id;
        o.setText(id, "Art. " + std::to_string(i) + ". " + string(i % 200, 'a') + " concederé & \"lei\"");
        o[id].created = 29000000 + i;
    }
    auto path = std::filesystem::temp_directory_path() / "willow-million.willow";
    auto start = std::chrono::steady_clock::now();
    auto ms = [&] {
        auto now = std::chrono::steady_clock::now();
        auto d = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
        start = now;
        return int(d);
    };
    CHECK_EQ(saveFile(o, path, Format::Willow), "");
    int save = ms();
    ReadResult r;
    CHECK_EQ(loadFile(path, r), "");
    int load = ms();
    CHECK(r.outline.count() == 1000000 && r.notices.empty());
    CHECK(outlineToString(r.outline, Format::Willow) == outlineToString(o, Format::Willow));
    std::printf("1 million items, %d MB: saved in %d ms, opened in %d ms\n",
                int(std::filesystem::file_size(path) / 1000000), save, load);
    std::filesystem::remove(path);

    Editor e;
    ms();
    e.open(std::move(r.outline));
    int open = ms();
    for (int i = 0; i < 100; i++) e.split(e.rows()[size_t(i) * 9000], 5);
    int splits = ms();
    for (int i = 0; i < 100; i++) e.undo();
    int undos = ms();
    CHECK(e.find("no such words", 0) == 0);
    std::printf("  rows listed in %d ms, 100 x Enter %d ms, 100 x undo %d ms, searched in %d ms\n", open, splits, undos, ms());
}

int main() {
    plainFile();
    roundTrip();
    unknownThingsAreKept();
    otherXml();
    damagedFiles();
    encodings();
    dates();
    deepTree();
    saving();
    randomDamage();
    editingBasics();
    findAndPaste();
    randomEditing();
    markdownFiles();
    markdownColours();
    randomMarkdown();
    millionItems();
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
