// Plain tests with no framework. Prints what failed; exit code 0 means all passed.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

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
    millionItems();
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
