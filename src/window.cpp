// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// The window: draws the rows on show and turns keys and clicks into Editor calls.
// Plain Win32, with Direct2D and DirectWrite for the text. Nothing runs when idle.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <dlgs.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>

#include "editor.h"
#include "markdown.h"
#include "version.h"
#include "willow_file.h"

#ifdef _MSC_VER
// The current look of Windows for the scroll bar, the find box and the messages.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

using namespace willow;
using std::string;
using std::string_view;
using std::wstring;

namespace {

// ---- Small helpers ----------------------------------------------------------

wstring wide(string_view s) {
    wstring w(s.size(), 0);
    w.resize(s.empty() ? 0 : MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size())));
    return w;
}

string narrow(std::wstring_view w) {
    string s(w.size() * 3, 0);
    s.resize(w.empty() ? 0 : WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr));
    return s;
}

template <class T>
class Com {
public:
    Com() = default;
    Com(Com&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    Com& operator=(Com&& o) noexcept {
        std::swap(p_, o.p_);
        return *this;
    }
    ~Com() { reset(); }
    void reset() {
        if (p_) p_->Release();
        p_ = nullptr;
    }
    T** put() {
        reset();
        return &p_;
    }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }

private:
    T* p_ = nullptr;
};

bool down(int key) { return GetKeyState(key) < 0; }

enum Command {
    kNew = 100, kOpen, kSave, kSaveAs, kExport, kExit,
    kUndo, kRedo, kCut, kCopy, kCopyOpml, kPaste, kSelectAll, kFind, kFindNext, kFindPrevious,
    kDone, kNote, kIndent, kOutdent, kUp, kDown, kFold, kUnfold, kFoldAll, kUnfoldAll, kZoomIn, kZoomOut, kSidebar, kKeys, kAbout,
    kDelete, kDuplicate, kUpper, kLower, kFont, kLarger, kSmaller, kNormalSize, kMarkdown, kBold, kItalic, kLink,
    kDateTime, kDate, kTime,
    kRecent = 1000, kRecentEnd = 1010,  // the last is their separator
};

constexpr float kMargin = 16, kIndentWidth = 24, kBullet = 30, kRowGap = 5, kBar = 30;
constexpr float kSideRow = 28, kSideTop = 8;
const wchar_t kClass[] = L"WillowTree";

// ---- Settings, in one registry key --------------------------------------------
// Read once at the start, written when something changes or on closing.

struct Place {
    RECT rc;  // the window when it is not maximized, in screen coordinates
    DWORD maximized;
};

const wchar_t* settingsKey() {
    static const wstring key = [] {
        wchar_t other[200];  // the window test uses a key of its own
        DWORD n = GetEnvironmentVariableW(L"WILLOWTREE_KEY", other, 200);
        return wstring(n && n < 200 ? other : L"Software\\Willow Tree");
    }();
    return key.c_str();
}

template <class T>
bool readSetting(const wchar_t* name, DWORD type, T& value) {
    T got;
    DWORD n = sizeof got;
    if (RegGetValueW(HKEY_CURRENT_USER, settingsKey(), name, type, nullptr, &got, &n) != ERROR_SUCCESS || n != sizeof got) return false;
    value = got;
    return true;
}

template <class T>
void writeSetting(const wchar_t* name, DWORD type, const T& value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey(), name, type, &value, sizeof value);
}

std::vector<wstring> readRecent() {
    std::vector<wstring> list;
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, settingsKey(), L"Recent", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS) return list;
    std::vector<wchar_t> all(bytes / 2 + 2);
    bytes = DWORD(all.size() * 2);
    if (RegGetValueW(HKEY_CURRENT_USER, settingsKey(), L"Recent", RRF_RT_REG_MULTI_SZ, nullptr, all.data(), &bytes) != ERROR_SUCCESS) return list;
    for (const wchar_t* p = all.data(); *p && list.size() < 10; p += list.back().size() + 1) list.push_back(p);
    return list;
}

// Puts a file at the top of the list, or takes it off.
void changeRecent(const wstring& path, bool add) {
    std::vector<wstring> list = readRecent();
    std::erase_if(list, [&](const wstring& p) { return CompareStringOrdinal(p.c_str(), -1, path.c_str(), -1, TRUE) == CSTR_EQUAL; });
    if (add) list.insert(list.begin(), path);
    if (list.size() > 10) list.resize(10);
    wstring all;
    for (auto& p : list) all += p + L'\0';
    all += L'\0';
    RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey(), L"Recent", REG_MULTI_SZ, all.data(), DWORD(all.size() * 2));
}

// One row, laid out for drawing.
struct Look {
    const void *textKey = nullptr, *noteKey = nullptr;
    size_t textLen = 0, noteLen = 0;
    uint32_t flags = 0;
    uint64_t version = 0;
    float x = 0, width = 0;
    bool header = false;
    Com<IDWriteTextLayout> text, note;
    float noteTop = 0, height = 0;
    std::vector<Span> textSpans, noteSpans;
    bool inked = false;  // the colours are put in when it is first drawn
};

class Window {
public:
    int run(HINSTANCE instance, int show, const wchar_t* file);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);
    LRESULT findBoxKey(HWND box, UINT msg, WPARAM wp, LPARAM lp);

private:
    HWND hwnd_ = nullptr, findBox_ = nullptr;
    HFONT boxFont_ = nullptr;
    float dpi_ = 96;
    Com<ID2D1Factory> d2d_;
    Com<IDWriteFactory> dwrite_;
    Com<IDWriteTextFormat> textFormat_, noteFormat_, headFormat_, barFormat_, sideFormat_;
    Com<ID2D1HwndRenderTarget> target_;
    Com<ID2D1SolidColorBrush> brush_, inks_[11];  // a colour for each Style; empty for those without
    std::unordered_map<ItemId, Look> looks_;

    Editor ed_;
    std::filesystem::path path_;
    std::vector<Notice> notices_;
    wstring bar_;  // the message at the bottom, if any

    // The field being edited: the text or the note of ed_.cursor().
    wstring buf_;
    bool inNote_ = false, dirty_ = false;
    size_t caret_ = 0, anchor_ = 0;
    uint64_t version_ = 1;
    bool markdown_ = true;  // show Markdown in colours

    // The font of the outline. The sidebar and the bars keep theirs, like menus.
    wstring fontName_ = L"Segoe UI";
    DWORD fontSize_ = 1125;  // hundredths of a point
    int larger_ = 0;         // points added with Ctrl+= and the like; not kept
    float scale_ = 1;        // against the 15 units the spacing was made for
    float line_ = 20, middle_ = 11;  // height of a line, and where its bullet goes
    float sizeWheel_ = 0;
    ULONGLONG lastTyped_ = 0;
    float goalX_ = -1;

    bool blocks_ = false;  // whole items are selected, from one sibling to another
    ItemId blockAnchor_ = 0, blockFocus_ = 0;

    size_t topRow_ = 0;
    float topOffset_ = 0;
    float sideWheel_ = 0;
    wstring shownTitle_;

    Place place_{};  // as read at the start
    bool hadPlace_ = false;
    RECT opened_{};  // where this window appeared

    // The sidebar: a second view of the tree with folds of its own. Row 0 is Home.
    struct SideRow { ItemId id; int depth; };
    bool side_ = true, sideStale_ = true;
    float sideWidth_ = 256;
    bool sideDrag_ = false;
    HWND sideBar_ = nullptr;
    std::vector<SideRow> sideRows_;
    std::unordered_set<ItemId> sideOpen_;
    uint64_t sideShape_ = 0;
    ItemId sideZoom_ = 0;
    int sideTop_ = 0, sidePage_ = 1;

    // Geometry, in units of 1/96 inch.
    float width() const { RECT r; GetClientRect(hwnd_, &r); return r.right * 96 / dpi_; }
    float fullHeight() const { RECT r; GetClientRect(hwnd_, &r); return r.bottom * 96 / dpi_; }
    bool overEdge(float x, float y) const { return side_ && std::abs(x - left() - 1) < 4 && y < bottom(); }
    float left() const { return side_ ? std::min(sideWidth_, std::floor(width() / 2)) : 0; }
    float top() const { return (ed_.zoom() ? 26.f : 0.f) + (findOpen() ? 34.f : 0.f); }
    float bottom() const { return fullHeight() - (bar_.empty() ? 0 : kBar); }
    bool findOpen() const { return findBox_ && IsWindowVisible(findBox_); }

    void createWindow(HINSTANCE instance);
    void savePlace();
    void createMenu();
    void fillMenu(HMENU menu);
    void openRecent(size_t index);
    void newWindow(const wstring& file);
    void createFonts();
    void createTextFonts();
    void textFontChanged();
    void chooseFont();
    void resizeText(int step);
    void changeCase(DWORD how);
    void toggleMark(const wchar_t* mark);
    void makeLink();
    void insertNow(bool date, bool time);
    std::vector<Span> applyStyles(IDWriteTextLayout* l, const wstring& text, bool note);
    void contextMenu(LPARAM at);
    bool createTarget();
    Com<IDWriteTextLayout> layout(std::wstring_view s, IDWriteTextFormat* format, float w);
    Look& look(ItemId id);
    void paint();
    void drawRow(ItemId id, float y);
    void drawArrow(float x, float y, bool folded);
    void drawSide();
    void updateSide();
    void scrollSide(int to);
    void clickSide(float x, float y);
    void goTo(ItemId id);
    void drawField(IDWriteTextLayout* l, float x, float y, bool active, D2D1_COLOR_F color);
    void changed(bool follow = true);
    void updateScrollBar();
    void updateTitle();
    void scrollBy(float dy);
    void scrollToCaret();
    float caretInRow(float* height, float* x = nullptr);

    void load(ItemId id, bool note, size_t at);
    void loadEnd(ItemId id, bool note = false) { load(id, note, SIZE_MAX); }
    void commit();
    IDWriteTextLayout* field() { Look& l = look(ed_.cursor()); return inNote_ ? l.note.get() : l.text.get(); }

    void type(std::wstring_view s);
    void eraseSelection();
    void moveCaret(size_t to, bool extend);
    size_t step(size_t from, bool forward, bool word);
    void vertical(bool downwards, bool extend);
    void lineEdge(bool end, bool extend);
    void page(bool downwards);
    void range(ItemId& first, ItemId& last) const;
    void selectBlocks(ItemId anchor, ItemId focus);
    void extendBlocks(bool downwards);

    bool key(WPARAM vk);
    bool blockKey(WPARAM vk);
    void command(int id);
    void enter();
    void backspace();
    void forwardDelete();
    void zoomOut();

    void setClipboard(const string& text, const string& outline);
    string getClipboard(UINT format);
    void copy(bool cut);
    void paste();
    void showFind();
    void placeFind();
    void hideFind();
    void findNext(bool backwards);

    struct Hit { size_t row; float y; };
    Hit hitRow(float y);
    void mouseDown(float x, float y, bool twice);
    void mouseMove(float x, float y);
    size_t hitText(IDWriteTextLayout* l, float x, float y);

    bool modified() const { return dirty_ || ed_.modified(); }
    bool mayDiscard();
    void show(Outline o, const std::filesystem::path& path);
    bool openFile(std::filesystem::path path);
    void openDialog();
    bool save(bool askName);
    void exportOpml();
    bool askPath(bool saving, const wchar_t* filter, const wchar_t* extension, std::filesystem::path& path);
    void fail(const wchar_t* what, const string& why);
};

Window* g = nullptr;
WNDPROC editProc = nullptr;

// Gives .willow files their icon once Windows opens them with this program. Which program
// opens them is the user's choice ("Open with"); this only adds the icon to that record.
void markFileIcon() {
    std::vector<wchar_t> exe(32768);
    GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
    wstring icon = wstring(exe.data()) + L",-2";
    bool changed = false;
    for (const wchar_t* record : {L"Applications\\willow.exe", L"willow_auto_file"}) {
        wstring key = wstring(L"Software\\Classes\\") + record;
        auto read = [&](const wchar_t* under) {
            wchar_t value[2048];
            DWORD n = sizeof value;
            return RegGetValueW(HKEY_CURRENT_USER, (key + under).c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value, &n) == ERROR_SUCCESS ? wstring(value) : wstring();
        };
        wstring opens = read(L"\\shell\\open\\command"), now = read(L"\\DefaultIcon");
        if (opens.empty()) continue;
        bool ours = StrStrIW(now.c_str(), L"\\willow.exe,") != nullptr;
        if (!StrStrIW(opens.c_str(), L"\\willow.exe")) {  // another program took over
            if (ours) RegDeleteTreeW(HKEY_CURRENT_USER, (key + L"\\DefaultIcon").c_str()), changed = true;
            continue;
        }
        if (!now.empty() && !(ours && GetFileAttributesW(now.substr(0, now.rfind(L',')).c_str()) == INVALID_FILE_ATTRIBUTES)) continue;
        changed |= RegSetKeyValueW(HKEY_CURRENT_USER, (key + L"\\DefaultIcon").c_str(), nullptr, REG_SZ, icon.c_str(), DWORD((icon.size() + 1) * 2)) == ERROR_SUCCESS;
    }
    if (changed) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

// ---- Setting up -------------------------------------------------------------

void Window::createMenu() {
    struct Entry { int id; const wchar_t* text; };
    auto popup = [](std::initializer_list<Entry> entries) {
        HMENU m = CreatePopupMenu();
        for (auto& e : entries) AppendMenuW(m, e.id ? MF_STRING : MF_SEPARATOR, e.id, e.text);
        return m;
    };
    HMENU bar = CreateMenu();
    auto add = [&](const wchar_t* name, HMENU m) { AppendMenuW(bar, MF_POPUP, UINT_PTR(m), name); };
    add(L"&File", popup({{kNew, L"&New\tCtrl+N"}, {kOpen, L"&Open or import...\tCtrl+O"}, {}, {kSave, L"&Save\tCtrl+S"},
                         {kSaveAs, L"Save &as...\tCtrl+Shift+S"}, {kExport, L"&Export OPML...\tCtrl+E"}, {}, {kExit, L"E&xit"}}));
    add(L"&Edit", popup({{kUndo, L"&Undo\tCtrl+Z"}, {kRedo, L"&Redo\tCtrl+Y"}, {}, {kCut, L"Cu&t\tCtrl+X"}, {kCopy, L"&Copy\tCtrl+C"},
                         {kCopyOpml, L"Copy as &OPML\tCtrl+Shift+C"}, {kPaste, L"&Paste\tCtrl+V"}, {kSelectAll, L"Select &all\tCtrl+A"}, {},
                         {kBold, L"&Bold\tCtrl+B"}, {kItalic, L"&Italic\tCtrl+I"}, {kLink, L"Lin&k\tCtrl+K"}, {},
                         {kUpper, L"Uppe&rcase\tCtrl+Shift+U"}, {kLower, L"&Lowercase\tCtrl+U"}, {},
                         {kDateTime, L"Insert &date and time\tF5"}, {kDate, L"Insert dat&e\tShift+F5"}, {kTime, L"Insert ti&me\tAlt+Shift+F5"}, {},
                         {kFind, L"&Find...\tCtrl+F"}, {kFindNext, L"Find &next\tF3"}, {kFindPrevious, L"Find pre&vious\tShift+F3"}}));
    add(L"&Item", popup({{kDone, L"&Complete\tCtrl+Enter"}, {kNote, L"&Note\tShift+Enter"}, {kDuplicate, L"&Duplicate\tCtrl+D"}, {}, {kIndent, L"&Indent\tTab"}, {kOutdent, L"&Outdent\tShift+Tab"},
                         {kUp, L"Move &up\tCtrl+Shift+Up"}, {kDown, L"Move &down\tCtrl+Shift+Down"}, {}, {kFold, L"&Fold\tCtrl+Up"}, {kUnfold, L"Unfo&ld\tCtrl+Down"},
                         {kFoldAll, L"Fold all\tAlt+Shift+Up"}, {kUnfoldAll, L"Unfold all\tAlt+Shift+Down"}, {}, {kZoomIn, L"&Zoom in\tCtrl+]"}, {kZoomOut, L"Zoom ou&t\tCtrl+["}}));
    add(L"&View", popup({{kSidebar, L"&Sidebar\tF9"}, {}, {kFont, L"&Font..."}, {kLarger, L"&Larger text\tCtrl+="}, {kSmaller, L"S&maller text\tCtrl+-"},
                         {kNormalSize, L"&Normal text size\tCtrl+0"}, {}, {kMarkdown, L"Markdown &colours"}}));
    add(L"&Help", popup({{kKeys, L"&Keyboard shortcuts\tF1"}, {kAbout, L"&About\tF12"}}));
    SetMenu(hwnd_, bar);
}

void Window::createFonts() {
    auto make = [&](Com<IDWriteTextFormat>& f, float size, DWRITE_FONT_WEIGHT weight) {
        dwrite_->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", f.put());
    };
    createTextFonts();
    make(barFormat_, 13, DWRITE_FONT_WEIGHT_NORMAL);
    barFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    make(sideFormat_, 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
    sideFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    Com<IDWriteInlineObject> dots;
    dwrite_->CreateEllipsisTrimmingSign(sideFormat_.get(), dots.put());
    DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    sideFormat_->SetTrimming(&trimming, dots.get());
}

void Window::createTextFonts() {
    wstring family = L"Segoe UI";
    auto weight = DWRITE_FONT_WEIGHT_NORMAL;
    auto stretch = DWRITE_FONT_STRETCH_NORMAL;
    if (fontName_ != family) {
        // The dialog lists "Segoe UI Light"; to DirectWrite that is the light weight of Segoe UI.
        Com<IDWriteGdiInterop> gdi;
        Com<IDWriteFont> font;
        Com<IDWriteFontFamily> of;
        Com<IDWriteLocalizedStrings> names;
        wchar_t name[200];
        LOGFONTW f{};
        f.lfWeight = FW_NORMAL;
        f.lfCharSet = DEFAULT_CHARSET;
        lstrcpynW(f.lfFaceName, fontName_.c_str(), LF_FACESIZE);
        dwrite_->GetGdiInterop(gdi.put());
        if (SUCCEEDED(gdi->CreateFontFromLOGFONT(&f, font.put())) && SUCCEEDED(font->GetFontFamily(of.put())) &&
            SUCCEEDED(of->GetFamilyNames(names.put())) && SUCCEEDED(names->GetString(0, name, 200)))
            family = name, weight = font->GetWeight(), stretch = font->GetStretch();
    }
    scale_ = std::max(6.f, fontSize_ / 100.f + larger_) * 96 / 72 / 15;
    auto make = [&](Com<IDWriteTextFormat>& f, float size, DWRITE_FONT_WEIGHT w) {
        dwrite_->CreateTextFormat(family.c_str(), nullptr, w, DWRITE_FONT_STYLE_NORMAL, stretch, size * scale_, L"", f.put());
    };
    make(textFormat_, 15, weight);
    make(noteFormat_, 13, weight);
    make(headFormat_, 21, std::max(weight, DWRITE_FONT_WEIGHT_SEMI_BOLD));
    DWRITE_LINE_METRICS m{};
    UINT32 n;
    layout(L"x", textFormat_.get(), 100)->GetLineMetrics(&m, 1, &n);
    line_ = m.height;
    middle_ = m.baseline - 15 * scale_ * 0.35f;  // half the height of a capital
}

void Window::textFontChanged() {
    createTextFonts();
    looks_.clear();
    scrollBy(0);
    changed(false);
}

void Window::resizeText(int step) {
    int to = step ? std::clamp(larger_ + step, -10, 20) : 0;
    if (to == larger_ || (step < 0 && fontSize_ / 100.f + to < 6)) return;
    larger_ = to;
    textFontChanged();
}

// Leaves only the font and the size in Windows' own dialog, as in Papyre.
UINT_PTR CALLBACK fontDialog(HWND h, UINT m, WPARAM, LPARAM) {
    if (m != WM_INITDIALOG) return 0;
    RECT style;
    GetWindowRect(GetDlgItem(h, cmb2), &style);
    for (int id : {int(stc1), int(cmb1)}) {
        RECT r;
        HWND c = GetDlgItem(h, id);
        GetWindowRect(c, &r);
        SetWindowPos(c, nullptr, 0, 0, style.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
    }
    for (int id : {int(cmb2), int(cmb5)}) {
        HWND list = GetDlgItem(h, id);
        ShowWindow(GetWindow(list, GW_HWNDPREV), SW_HIDE);  // its label
        ShowWindow(list, SW_HIDE);
    }
    return 0;
}

void Window::chooseFont() {
    LOGFONTW f{};
    HDC dc = GetDC(hwnd_);
    f.lfHeight = -MulDiv(int(fontSize_), GetDeviceCaps(dc, LOGPIXELSY), 7200);
    ReleaseDC(hwnd_, dc);
    f.lfWeight = FW_NORMAL;
    f.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(f.lfFaceName, fontName_.c_str(), LF_FACESIZE);
    CHOOSEFONTW c{};
    c.lStructSize = sizeof c;
    c.hwndOwner = hwnd_;
    c.lpLogFont = &f;
    c.lpfnHook = fontDialog;
    c.Flags = CF_SCREENFONTS | CF_SCALABLEONLY | CF_INITTOLOGFONTSTRUCT | CF_NOVERTFONTS | CF_NOSCRIPTSEL | CF_FORCEFONTEXIST | CF_ENABLEHOOK;
    if (!ChooseFontW(&c)) return;
    fontName_ = f.lfFaceName;
    fontSize_ = DWORD(c.iPointSize) * 10;
    textFontChanged();
    RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey(), L"Font", REG_SZ, fontName_.c_str(), DWORD((fontName_.size() + 1) * 2));
    writeSetting(L"FontSize", REG_DWORD, fontSize_);
}

bool Window::createTarget() {
    if (target_) return true;
    RECT r;
    GetClientRect(hwnd_, &r);
    auto props = D2D1::RenderTargetProperties();
    props.dpiX = props.dpiY = dpi_;
    HRESULT hr = d2d_->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(r.right, r.bottom)), target_.put());
    if (FAILED(hr)) return false;
    // Papyre's colours, in the order of Style. 0: that of the text around it.
    static constexpr UINT32 colours[] = {0, 0xA8400F, 0, 0, 0, 0x767676, 0x0B62A8, 0x4F7A4F, 0x767676, 0x7B3FA0, 0x7B3FA0};
    static_assert(std::size(colours) == std::size(decltype(inks_){}));
    for (size_t i = 0; i < std::size(colours); i++)
        if (colours[i]) target_->CreateSolidColorBrush(D2D1::ColorF(colours[i]), inks_[i].put());
    return SUCCEEDED(target_->CreateSolidColorBrush(D2D1::ColorF(0), brush_.put()));
}

// Runs as a menu opens, so nothing has to be kept up to date while typing.
void Window::fillMenu(HMENU menu) {
    auto can = [&](UINT id, bool yes) { EnableMenuItem(menu, id, yes ? MF_ENABLED : MF_GRAYED); };
    bool chosen = blocks_ || caret_ != anchor_;
    can(kUndo, dirty_ || ed_.canUndo());
    can(kRedo, !dirty_ && ed_.canRedo());
    can(kCut, chosen);
    can(kCopy, chosen);
    can(kDelete, chosen);
    can(kUpper, !blocks_ && chosen);
    can(kLower, !blocks_ && chosen);
    for (UINT id : {kBold, kItalic, kLink, kDateTime, kDate, kTime}) can(id, !blocks_);
    can(kDuplicate, ed_.cursor() != ed_.zoom());
    can(kPaste, IsClipboardFormatAvailable(CF_UNICODETEXT));
    can(kZoomIn, ed_.zoom() != ed_.cursor());
    can(kZoomOut, ed_.zoom() != 0);
    CheckMenuItem(menu, kSidebar, side_ ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(menu, kMarkdown, markdown_ ? MF_CHECKED : MF_UNCHECKED);

    if (GetMenuState(menu, kExit, MF_BYCOMMAND) == UINT(-1)) return;
    for (UINT id = kRecent; id <= kRecentEnd; id++) DeleteMenu(menu, id, MF_BYCOMMAND);
    UINT id = kRecent;
    for (auto& path : readRecent()) {
        wchar_t part[61];
        wstring text = PathCompactPathExW(part, path.c_str(), 60, 0) ? part : path, shown;
        for (wchar_t c : text) shown += c == L'&' ? L"&&" : wstring(1, c);
        UINT n = id - kRecent + 1;
        shown = (n < 10 ? L"&" + std::to_wstring(n) : L"1&0") + L"  " + shown;
        InsertMenuW(menu, kExit, MF_BYCOMMAND | MF_STRING, id++, shown.c_str());
    }
    if (id > kRecent) InsertMenuW(menu, kExit, MF_BYCOMMAND | MF_SEPARATOR, kRecentEnd, nullptr);
}

// Opens where the last window was, shifted if another window is exactly there.
void Window::createWindow(HINSTANCE instance) {
    hadPlace_ = readSetting(L"Window", RRF_RT_REG_BINARY, place_);
    RECT r = place_.rc;
    LONG w = r.right - r.left, h = r.bottom - r.top;
    if (w < 100 || h < 50 || w > 32767 || h > 32767) hadPlace_ = false;

    if (hadPlace_) {
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT& area = mi.rcWork;
        RECT strip{r.left + 40, r.top + 5, r.right - 40, r.top + 25};  // enough of the title bar to drag it back
        if (!MonitorFromRect(&strip, MONITOR_DEFAULTTONULL)) {
            w = std::min(w, area.right - area.left), h = std::min(h, area.bottom - area.top);
            r.left = std::clamp(r.left, area.left, area.right - w), r.top = std::clamp(r.top, area.top, area.bottom - h);
        }
        auto taken = [&] {
            for (HWND other = nullptr; (other = FindWindowExW(nullptr, other, kClass, nullptr)) != nullptr;) {
                WINDOWPLACEMENT p{};
                p.length = sizeof p;
                RECT at;
                if (GetWindowRect(other, &at) && at.left == r.left && at.top == r.top) return true;
                // One that is maximized or minimized comes back to its normal place.
                if (GetWindowPlacement(other, &p) && p.showCmd != SW_SHOWNORMAL &&
                    p.rcNormalPosition.left + area.left - mi.rcMonitor.left == r.left &&
                    p.rcNormalPosition.top + area.top - mi.rcMonitor.top == r.top) return true;
            }
            return false;
        };
        int step = GetSystemMetrics(SM_CYCAPTION) + GetSystemMetrics(SM_CYSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
        for (int i = 0; i < 100 && taken(); i++) {
            r.left += step, r.top += step;
            if (r.left + 200 > area.right || r.top + 100 > area.bottom) r.left = area.left, r.top = area.top;
        }
        CreateWindowExW(WS_EX_ACCEPTFILES, kClass, L"Willow Tree", WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN, r.left, r.top, w, h,
                        nullptr, nullptr, instance, nullptr);
    } else {
        auto px = [&](int v) { return int(v * dpi_ / 96); };
        CreateWindowExW(WS_EX_ACCEPTFILES, kClass, L"Willow Tree", WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                        px(1100), px(700), nullptr, nullptr, instance, nullptr);
        // Keep the whole window above the taskbar on small screens.
        RECT area;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
        GetWindowRect(hwnd_, &r);
        w = std::min(r.right - r.left, area.right - area.left), h = std::min(r.bottom - r.top, area.bottom - area.top);
        if (r.right > area.right || r.bottom > area.bottom)
            SetWindowPos(hwnd_, nullptr, std::min(r.left, area.right - w), std::min(r.top, area.bottom - h), w, h, SWP_NOZORDER);
    }
    if (!hwnd_) return;
    GetWindowRect(hwnd_, &opened_);
    // Another screen can have another scale.
    using GetDpi = UINT(WINAPI*)(HWND);
    if (auto get = reinterpret_cast<GetDpi>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32"), "GetDpiForWindow")))) dpi_ = float(get(hwnd_));
}

void Window::savePlace() {
    WINDOWPLACEMENT p{};
    p.length = sizeof p;
    if (!GetWindowPlacement(hwnd_, &p)) return;
    Place now{p.rcNormalPosition, p.showCmd == SW_SHOWMAXIMIZED || (p.showCmd == SW_SHOWMINIMIZED && (p.flags & WPF_RESTORETOMAXIMIZED))};
    if (p.showCmd == SW_SHOWNORMAL) {
        GetWindowRect(hwnd_, &now.rc);  // also right for a window snapped to an edge
    } else {
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
        OffsetRect(&now.rc, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    }
    // A window that was never moved keeps the old place; otherwise shifted ones would creep down the screen.
    if (hadPlace_ && EqualRect(&now.rc, &opened_)) {
        if (now.maximized == place_.maximized) return;
        now.rc = place_.rc;
    }
    writeSetting(L"Window", REG_BINARY, now);
}

int Window::run(HINSTANCE instance, int show, const wchar_t* file) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        if (m == WM_NCCREATE) g->hwnd_ = h;
        return g->hwnd_ ? g->handle(m, w, l) : DefWindowProcW(h, m, w, l);
    };
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // arrow
    auto icon = [&](int cx, int cy) { return HICON(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(cx), GetSystemMetrics(cy), LR_SHARED)); };
    wc.hIcon = icon(SM_CXICON, SM_CYICON);
    wc.hIconSm = icon(SM_CXSMICON, SM_CYSMICON);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, reinterpret_cast<void**>(d2d_.put()))) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite_.put())))) {
        MessageBoxW(nullptr, L"Direct2D could not be started on this computer.", L"Willow Tree", MB_ICONERROR);
        return 1;
    }
    DWORD value;
    wchar_t font[LF_FACESIZE]{};
    DWORD bytes = sizeof font;
    if (readSetting(L"FontSize", RRF_RT_REG_DWORD, value) && value >= 100 && value <= 100000 &&
        RegGetValueW(HKEY_CURRENT_USER, settingsKey(), L"Font", RRF_RT_REG_SZ, nullptr, font, &bytes) == ERROR_SUCCESS && *font)
        fontName_ = font, fontSize_ = value;
    createFonts();

    HDC screen = GetDC(nullptr);
    dpi_ = float(GetDeviceCaps(screen, LOGPIXELSX));
    ReleaseDC(nullptr, screen);
    if (readSetting(L"Sidebar", RRF_RT_REG_DWORD, value)) side_ = value != 0;
    if (readSetting(L"Markdown", RRF_RT_REG_DWORD, value)) markdown_ = value != 0;
    if (readSetting(L"SidebarWidth", RRF_RT_REG_DWORD, value) && value >= 120 && value <= 2000) sideWidth_ = float(value);
    createWindow(instance);
    if (!hwnd_) return 1;
    createMenu();
    sideBar_ = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT, 0, 0, 0, 0, hwnd_, nullptr, instance, nullptr);
    loadEnd(ed_.cursor());
    if (file) openFile(file);
    updateTitle();
    bool usual = show == SW_SHOWNORMAL || show == SW_SHOWDEFAULT;  // a shortcut may ask for something else
    ShowWindow(hwnd_, hadPlace_ && place_.maximized && usual ? SW_SHOWMAXIMIZED : show);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    markFileIcon();  // the window is already gone
    return int(msg.wParam);
}

// ---- Drawing ----------------------------------------------------------------

Com<IDWriteTextLayout> Window::layout(std::wstring_view s, IDWriteTextFormat* format, float w) {
    Com<IDWriteTextLayout> l;
    dwrite_->CreateTextLayout(s.data(), UINT32(s.size()), format, std::max(w, 40.f), 1e7f, l.put());
    return l;
}

// Bold, italics and the like, which can change the size of the text. Colours have to wait for
// something to draw on.
std::vector<Span> Window::applyStyles(IDWriteTextLayout* l, const wstring& text, bool note) {
    if (!markdown_) return {};
    auto spans = markdownSpans(narrow(text), note);
    for (auto& s : spans) {
        DWRITE_TEXT_RANGE range{s.at, s.length};
        if (s.style == Style::Heading || s.style == Style::Strong || s.style == Style::StrongEmphasis) l->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
        if (s.style == Style::Emphasis || s.style == Style::StrongEmphasis) l->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, range);
        if (s.style == Style::Struck) l->SetStrikethrough(TRUE, range);
        if (s.style == Style::Code || s.style == Style::Block) l->SetFontFamilyName(L"Consolas", range);
    }
    return spans;
}

Look& Window::look(ItemId id) {
    const Item& item = ed_.outline()[id];
    string_view note = ed_.outline().note(id);
    bool current = id == ed_.cursor(), header = id == ed_.zoom();
    float edge = left(), full = width() - edge;
    float x = header ? kMargin : kMargin + std::min(ed_.depthOf(id) * kIndentWidth * scale_, full / 2) + kBullet * scale_;
    float w = full - x - kMargin;
    x += edge;
    uint64_t version = current ? version_ : 0;
    if (looks_.size() > 400) looks_.clear();
    Look& l = looks_[id];
    if (l.text && l.textKey == item.textPtr && l.textLen == item.textLen && l.noteKey == note.data() && l.noteLen == note.size() &&
        l.flags == item.flags && l.version == version && l.x == x && l.width == w && l.header == header)
        return l;
    l.textKey = item.textPtr, l.textLen = item.textLen, l.noteKey = note.data(), l.noteLen = note.size();
    l.flags = item.flags, l.version = version, l.x = x, l.width = w, l.header = header;

    wstring text = current && !inNote_ ? buf_ : wide(item.text());
    l.text = layout(text, header ? headFormat_.get() : textFormat_.get(), w);
    l.inked = false;
    l.textSpans = applyStyles(l.text.get(), text, false);
    if (item.flags & kComplete) l.text->SetStrikethrough(TRUE, {0, UINT32(text.size())});
    DWRITE_TEXT_METRICS m{};
    l.text->GetMetrics(&m);
    l.noteTop = l.height = m.height;
    l.note.reset();
    if (!note.empty() || (current && inNote_)) {
        text = current && inNote_ ? buf_ : wide(note);
        l.note = layout(text, noteFormat_.get(), w);
        l.noteSpans = applyStyles(l.note.get(), text, true);
        l.note->GetMetrics(&m);
        l.height += m.height + 2;
    }
    l.height = std::ceil(l.height + (header ? 2 * kRowGap : kRowGap));  // whole units, so rows meet without a seam
    return l;
}

void Window::drawField(IDWriteTextLayout* l, float x, float y, bool active, D2D1_COLOR_F color) {
    if (active && caret_ != anchor_) {
        size_t a = std::min(caret_, anchor_), b = std::max(caret_, anchor_);
        UINT32 n = 0;
        l->HitTestTextRange(UINT32(a), UINT32(b - a), x, y, nullptr, 0, &n);
        std::vector<DWRITE_HIT_TEST_METRICS> parts(n);
        if (n && SUCCEEDED(l->HitTestTextRange(UINT32(a), UINT32(b - a), x, y, parts.data(), n, &n))) {
            brush_->SetColor(D2D1::ColorF(0xB5D5FF));
            for (auto& p : parts) target_->FillRectangle(D2D1::RectF(p.left, p.top, p.left + std::max(p.width, 3.f), p.top + p.height), brush_.get());
        }
    }
    brush_->SetColor(color);
    target_->DrawTextLayout(D2D1::Point2F(x, y), l, brush_.get(), D2D1_DRAW_TEXT_OPTIONS(4));  // 4: colour emoji
    if (active && GetFocus() == hwnd_) {
        float cx, cy;
        DWRITE_HIT_TEST_METRICS m;
        l->HitTestTextPosition(UINT32(caret_), FALSE, &cx, &cy, &m);
        brush_->SetColor(D2D1::ColorF(0x1A5FB4));
        cx = std::floor(x + cx);
        target_->FillRectangle(D2D1::RectF(cx, y + cy, cx + 1.5f, y + cy + m.height), brush_.get());
    }
}

void Window::drawArrow(float x, float y, bool folded) {
    brush_->SetColor(D2D1::ColorF(0x8A9099));
    auto line = [&](float x1, float y1, float x2, float y2) {
        target_->DrawLine(D2D1::Point2F(x + x1, y + y1), D2D1::Point2F(x + x2, y + y2), brush_.get(), 1.3f);
    };
    if (folded) line(-1.5f, -3.5f, 2, 0), line(2, 0, -1.5f, 3.5f);
    else line(-3.5f, -1.5f, 0, 2), line(0, 2, 3.5f, -1.5f);
}

void Window::drawRow(ItemId id, float y) {
    Look& l = look(id);
    const Item& item = ed_.outline()[id];
    bool current = id == ed_.cursor() && !blocks_, done = item.flags & kComplete;
    if (!l.header) {
        float cx = l.x - 11 * scale_, cy = y + middle_;
        if (item.first) {
            bool folded = item.flags & kCollapsed;
            if (folded) {
                brush_->SetColor(D2D1::ColorF(0xD3D8DE));
                target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 7 * scale_, 7 * scale_), brush_.get());
            }
            drawArrow(cx - 13 * scale_, cy, folded);
        }
        brush_->SetColor(D2D1::ColorF(0x5B626B));
        target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.8f * scale_, 2.8f * scale_), brush_.get());
    }
    if (!l.inked) {
        l.inked = true;
        auto ink = [&](IDWriteTextLayout* text, const std::vector<Span>& spans) {
            for (auto& s : spans)
                if (auto& colour = inks_[size_t(s.style)]) text->SetDrawingEffect(colour.get(), {s.at, s.length});
        };
        if (!done) ink(l.text.get(), l.textSpans);  // what is done stays grey
        if (l.note) ink(l.note.get(), l.noteSpans);
    }
    drawField(l.text.get(), l.x, y, current && !inNote_, D2D1::ColorF(done ? 0x9AA0A8 : 0x1F2328));
    if (l.note) drawField(l.note.get(), l.x, y + l.noteTop, current && inNote_, D2D1::ColorF(0x6B7280));
}

void Window::paint() {
    PAINTSTRUCT ps;
    BeginPaint(hwnd_, &ps);
    if (createTarget()) {
        target_->BeginDraw();
        target_->Clear(D2D1::ColorF(0xFFFFFF));
        float w = width(), edge = left(), y = top() - topOffset_, end = bottom();

        // Selected items, with everything under them, get a background.
        const Outline& o = ed_.outline();
        std::unordered_set<ItemId> chosen;
        ItemId first = 0, last = 0;
        if (blocks_) {
            range(first, last);
            for (ItemId id = first; id; id = id == last ? 0 : o[id].next) chosen.insert(id);
        }
        auto& rows = ed_.rows();
        for (size_t i = topRow_; i < rows.size() && y < end; i++) {
            ItemId id = rows[i];
            float h = look(id).height;
            if (blocks_) {
                ItemId up = id;
                while (up && o[up].parent != o[first].parent) up = o[up].parent;
                if (up && chosen.count(up)) {
                    brush_->SetColor(D2D1::ColorF(0xDCEBFF));
                    target_->FillRectangle(D2D1::RectF(edge, y, w, y + h), brush_.get());
                }
            }
            drawRow(id, y);
            y += h;
        }

        if (top() > 0) {
            brush_->SetColor(D2D1::ColorF(0xF3F4F6));
            target_->FillRectangle(D2D1::RectF(edge, 0, w, top()), brush_.get());
        }
        if (ed_.zoom()) {
            wstring trail;
            int levels = 0;
            for (ItemId up = ed_.outline()[ed_.zoom()].parent; up && levels < 6; up = ed_.outline()[up].parent, levels++) {
                wstring name = wide(ed_.outline()[up].text());
                if (name.size() > 40) name = name.substr(0, 40) + L"\x2026";
                trail = L"  \x203A  " + name + trail;
            }
            trail = L"\x2190  Home" + trail;
            auto l = layout(trail, barFormat_.get(), w);
            brush_->SetColor(D2D1::ColorF(0x1A5FB4));
            target_->DrawTextLayout(D2D1::Point2F(edge + kMargin, top() - 22), l.get(), brush_.get());
        }
        if (edge > 0) drawSide();
        if (!bar_.empty()) {
            brush_->SetColor(D2D1::ColorF(0xFFF4CC));
            target_->FillRectangle(D2D1::RectF(0, end, w, end + kBar), brush_.get());
            auto l = layout(bar_, barFormat_.get(), w);
            auto cross = layout(L"\x2715", barFormat_.get(), 40);
            brush_->SetColor(D2D1::ColorF(0x5C4A00));
            target_->DrawTextLayout(D2D1::Point2F(kMargin, end + 6), l.get(), brush_.get());
            target_->DrawTextLayout(D2D1::Point2F(w - 26, end + 6), cross.get(), brush_.get());
        }
        if (target_->EndDraw() == HRESULT(D2DERR_RECREATE_TARGET)) {
            brush_.reset();
            looks_.clear();  // they hold brushes of the old target
            target_.reset();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
    EndPaint(hwnd_, &ps);
}

// ---- The sidebar --------------------------------------------------------------

// Brings the rows, the scroll bar and the find box up to date. Cheap when nothing moved.
void Window::updateSide() {
    if (findOpen()) placeFind();
    if (left() <= 0) {
        ShowWindow(sideBar_, SW_HIDE);
        return;
    }
    const Outline& o = ed_.outline();
    bool moved = ed_.zoom() != sideZoom_;
    if (moved && ed_.zoom())
        for (ItemId up = o[ed_.zoom()].parent; up; up = o[up].parent) sideOpen_.insert(up);
    sideZoom_ = ed_.zoom();
    if (moved || sideStale_ || sideShape_ != ed_.shape()) {
        sideStale_ = false;
        sideShape_ = ed_.shape();
        sideRows_.assign(1, {0, 0});
        int depth = 0;
        for (ItemId at = o[0].first; at;) {
            sideRows_.push_back({at, depth});
            if (o[at].first && sideOpen_.count(at)) {
                at = o[at].first, depth++;
                continue;
            }
            while (at && !o[at].next) at = o[at].parent, depth--;
            if (at) at = o[at].next;
        }
    }
    sidePage_ = std::max(1, int((bottom() - kSideTop) / kSideRow));
    if (moved) {
        int row = 0;
        while (row < int(sideRows_.size()) && sideRows_[row].id != sideZoom_) row++;
        if (row < sideTop_) sideTop_ = row;
        else if (row >= sideTop_ + sidePage_) sideTop_ = row - sidePage_ / 2;
    }
    scrollSide(sideTop_);
}

void Window::scrollSide(int to) {
    int count = int(sideRows_.size());
    sideTop_ = std::clamp(to, 0, std::max(0, count - sidePage_));
    SCROLLINFO si{sizeof si, SIF_ALL, 0, count - 1, UINT(sidePage_), sideTop_, 0};
    SetScrollInfo(sideBar_, SB_CTL, &si, TRUE);
    int wide = GetSystemMetrics(SM_CXVSCROLL), x = int((left() - 1) * dpi_ / 96) - wide;
    MoveWindow(sideBar_, x, 0, wide, int(bottom() * dpi_ / 96), TRUE);
    ShowWindow(sideBar_, count > sidePage_ ? SW_SHOWNA : SW_HIDE);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Window::drawSide() {
    const Outline& o = ed_.outline();
    float edge = left(), end = bottom(), y = kSideTop;
    float right = edge - 8 - (int(sideRows_.size()) > sidePage_ ? GetSystemMetrics(SM_CXVSCROLL) * 96 / dpi_ : 0);
    for (size_t i = sideTop_; i < sideRows_.size() && y < end; i++, y += kSideRow) {
        auto [id, depth] = sideRows_[i];
        if (id == ed_.zoom()) {
            brush_->SetColor(D2D1::ColorF(0xE9ECEF));
            target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(8, y, right, y + kSideRow), 4, 4), brush_.get());
        }
        float x = 28 + std::min(depth * 12.f, edge / 2);
        if (id && o[id].first) drawArrow(x - 9, y + kSideRow / 2, !sideOpen_.count(id));
        // No row is wide enough for more than the first few words.
        wstring text = !id ? L"Home" : id == ed_.cursor() && !inNote_ ? buf_.substr(0, 200) : wide(o[id].text().substr(0, 200));
        bool done = id && o[id].flags & kComplete;
        if (text.empty()) text = L"Untitled", done = true;
        auto l = layout(text, sideFormat_.get(), right - x - 4);
        if (id == ed_.zoom()) l->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, {0, UINT32(text.size())});
        brush_->SetColor(D2D1::ColorF(done ? 0x9AA0A8 : 0x3F4650));
        target_->DrawTextLayout(D2D1::Point2F(x, y + 4), l.get(), brush_.get(), D2D1_DRAW_TEXT_OPTIONS(4));
    }
    brush_->SetColor(D2D1::ColorF(0xE1E4E8));
    target_->FillRectangle(D2D1::RectF(edge - 1, 0, edge, end), brush_.get());
}

void Window::clickSide(float x, float y) {
    int row = sideTop_ + int(std::floor((y - kSideTop) / kSideRow));
    if (y < kSideTop || row >= int(sideRows_.size())) return;
    auto [id, depth] = sideRows_[row];
    float textX = 28 + std::min(depth * 12.f, left() / 2);
    if (id && ed_.outline()[id].first && x >= textX - 18 && x < textX) {
        if (!sideOpen_.erase(id)) sideOpen_.insert(id);
        sideStale_ = true;
        return updateSide();
    }
    goTo(id);
}

// Zooms into an item, or shows everything for 0.
void Window::goTo(ItemId id) {
    commit();
    ed_.zoomTo(id);
    loadEnd(ed_.rows().front());
    topRow_ = 0, topOffset_ = 0;
    changed();
}

// ---- Scrolling --------------------------------------------------------------

void Window::updateScrollBar() {
    SCROLLINFO si{sizeof si, SIF_ALL | SIF_DISABLENOSCROLL, 0, int(ed_.rows().size()) - 1, 0, 0, 0};
    si.nPage = UINT(std::max(1.f, (bottom() - top()) / (25 * scale_)));
    si.nMax += int(si.nPage) - 1;  // the last row can reach the top
    si.nPos = int(topRow_);
    SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
}

void Window::scrollBy(float dy) {
    auto& rows = ed_.rows();
    topOffset_ += dy;
    while (topOffset_ < 0 && topRow_ > 0) topOffset_ += look(rows[--topRow_]).height;
    topOffset_ = std::max(topOffset_, 0.f);
    while (topRow_ + 1 < rows.size() && topOffset_ >= look(rows[topRow_]).height) topOffset_ -= look(rows[topRow_++]).height;
    if (topRow_ + 1 >= rows.size()) topOffset_ = std::min(topOffset_, std::max(0.f, look(rows[topRow_]).height - 20));
    updateScrollBar();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// Where the caret is, measured from the top of its row.
float Window::caretInRow(float* height, float* x) {
    Look& l = look(ed_.cursor());
    float cx = 0, cy = 0;
    DWRITE_HIT_TEST_METRICS m{};
    IDWriteTextLayout* f = field();
    if (f) f->HitTestTextPosition(UINT32(caret_), FALSE, &cx, &cy, &m);
    *height = m.height;
    if (x) *x = l.x + cx;
    return cy + (inNote_ ? l.noteTop : 0);
}

void Window::scrollToCaret() {
    auto& rows = ed_.rows();
    topRow_ = std::min(topRow_, rows.size() - 1);
    size_t row = ed_.rowOf(blocks_ ? blockFocus_ : ed_.cursor());
    if (row >= rows.size()) return;
    float h = line_, in = blocks_ ? 0 : caretInRow(&h), space = bottom() - top();
    float y = -topOffset_;
    if (row < topRow_ || row > topRow_ + 300) y = row < topRow_ ? -1 : space;
    else for (size_t i = topRow_; i < row && y < space; i++) y += look(rows[i]).height;
    if (row < topRow_ || y + in < 0) {
        topRow_ = row;
        topOffset_ = in;
    } else if (y + in + h + kRowGap > space) {
        // Put the caret's line at the bottom and fill upwards from there.
        float above = space - h - kRowGap - in;
        topRow_ = row;
        while (above > 0 && topRow_ > 0) above -= look(rows[--topRow_]).height;
        topOffset_ = std::max(0.f, -above);
        while (topRow_ < row && topOffset_ >= look(rows[topRow_]).height) topOffset_ -= look(rows[topRow_++]).height;
    }
}

void Window::updateTitle() {
    wstring name = path_.empty() ? L"Untitled" : path_.wstring();
    wstring title = (modified() ? L"*" : L"") + name + L" - Willow Tree";
    if (title != shownTitle_) SetWindowTextW(hwnd_, (shownTitle_ = title).c_str());
}

void Window::changed(bool follow) {
    topRow_ = std::min(topRow_, ed_.rows().size() - 1);
    updateSide();
    if (follow) scrollToCaret();
    updateScrollBar();
    updateTitle();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// ---- The text being edited ----------------------------------------------------

void Window::commit() {
    if (!dirty_) return;
    dirty_ = false;
    if (inNote_) ed_.setNote(ed_.cursor(), narrow(buf_));
    else ed_.setText(ed_.cursor(), narrow(buf_));
}

void Window::load(ItemId id, bool note, size_t at) {
    commit();
    ed_.setCursor(id);
    inNote_ = note;
    buf_ = wide(note ? ed_.outline().note(id) : ed_.outline()[id].text());
    caret_ = anchor_ = std::min(at, buf_.size());
    blocks_ = false;
    version_++;
}

void Window::eraseSelection() {
    if (caret_ == anchor_) return;
    size_t a = std::min(caret_, anchor_), b = std::max(caret_, anchor_);
    buf_.erase(a, b - a);
    caret_ = anchor_ = a;
    dirty_ = true;
    version_++;
}

void Window::type(std::wstring_view s) {
    // A pause in typing starts a new undo step.
    ULONGLONG now = GetTickCount64();
    if (now - lastTyped_ > 1000) commit();
    lastTyped_ = now;
    eraseSelection();
    buf_.insert(caret_, s);
    caret_ = anchor_ = caret_ + s.size();
    dirty_ = true;
    version_++;
    goalX_ = -1;
    changed();
}

void Window::changeCase(DWORD how) {
    if (blocks_ || caret_ == anchor_) return;
    commit();
    size_t a = std::min(caret_, anchor_), n = std::max(caret_, anchor_) - a;
    wstring to(n, 0);
    if (!LCMapStringEx(LOCALE_NAME_USER_DEFAULT, how | LCMAP_LINGUISTIC_CASING, buf_.data() + a, int(n), to.data(), int(n), nullptr, nullptr, 0)) return;
    buf_.replace(a, n, to);
    dirty_ = true;
    version_++;
    commit();
    changed();
}

// Puts the mark around the selection, or takes it off. With nothing selected, the caret ends up inside.
void Window::toggleMark(const wchar_t* mark) {
    if (blocks_) return;
    commit();
    size_t a = std::min(caret_, anchor_), b = std::max(caret_, anchor_), n = wcslen(mark);
    if (a >= n && !buf_.compare(a - n, n, mark) && !buf_.compare(b, n, mark)) {
        buf_.erase(b, n).erase(a - n, n);
        a -= n, b -= n;
    } else if (b - a >= 2 * n && !buf_.compare(a, n, mark) && !buf_.compare(b - n, n, mark)) {
        buf_.erase(b - n, n).erase(a, n);
        b -= 2 * n;
    } else {
        buf_.insert(b, mark).insert(a, mark);
        a += n, b += n;
    }
    anchor_ = a, caret_ = b;
    goalX_ = -1;
    dirty_ = true;
    version_++;
    commit();
    changed();
}

// [text](address), leaving selected what is still to be filled in.
// As 2027-01-02 10:07, whatever the format set in Windows, in place of any selection.
void Window::insertNow(bool date, bool time) {
    if (blocks_) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t d[32] = L"", h[32] = L"";
    if (date) swprintf(d, 32, L"%04d-%02d-%02d", t.wYear, t.wMonth, t.wDay);
    if (time) swprintf(h, 32, L"%02d:%02d", t.wHour, t.wMinute);
    commit();  // an undo step of its own
    type(wstring(d) + (date && time ? L" " : L"") + h);
    commit();
    changed();
}

void Window::makeLink() {
    if (blocks_) return;
    commit();
    size_t a = std::min(caret_, anchor_), n = std::max(caret_, anchor_) - a;
    wstring chosen = buf_.substr(a, n);
    bool address = (chosen.starts_with(L"http://") || chosen.starts_with(L"https://") || chosen.starts_with(L"mailto:")) &&
                   std::none_of(chosen.begin(), chosen.end(), [](wchar_t c) { return std::iswspace(c); });
    bool text = n && !address;
    buf_.replace(a, n, text ? L"[" + chosen + L"](https://)" : L"[](" + chosen + L")");
    anchor_ = text ? a + n + 3 : a + 1;
    caret_ = text ? anchor_ + 8 : anchor_;
    goalX_ = -1;
    dirty_ = true;
    version_++;
    commit();
    changed();
}

void Window::moveCaret(size_t to, bool extend) {
    caret_ = std::min(to, buf_.size());
    if (!extend) anchor_ = caret_;
    goalX_ = -1;
    changed();
}

size_t Window::step(size_t from, bool forward, bool word) {
    if (word) {
        auto kind = [&](size_t i) { return std::iswspace(buf_[i]) ? 0 : std::iswalnum(buf_[i]) || buf_[i] == L'_' ? 1 : 2; };
        if (forward) {
            if (from < buf_.size()) for (int k = kind(from); from < buf_.size() && kind(from) == k;) from++;
            while (from < buf_.size() && kind(from) == 0) from++;
        } else {
            while (from > 0 && kind(from - 1) == 0) from--;
            if (from > 0) for (int k = kind(from - 1); from > 0 && kind(from - 1) == k;) from--;
        }
        return from;
    }
    // Clusters keep accents and emoji in one piece.
    UINT32 n = 0;
    IDWriteTextLayout* f = field();
    f->GetClusterMetrics(nullptr, 0, &n);
    std::vector<DWRITE_CLUSTER_METRICS> clusters(n);
    if (n) f->GetClusterMetrics(clusters.data(), n, &n);
    size_t at = 0;
    for (auto& c : clusters) {
        size_t next = at + c.length;
        if (forward ? from < next : from <= next) return forward ? next : at;
        at = next;
    }
    return forward ? buf_.size() : 0;
}

size_t Window::hitText(IDWriteTextLayout* l, float x, float y) {
    BOOL trailing, inside;
    DWRITE_HIT_TEST_METRICS m;
    l->HitTestPoint(x, y, &trailing, &inside, &m);
    return m.textPosition + (trailing ? m.length : 0);
}

void Window::vertical(bool downwards, bool extend) {
    float h, x, goal = goalX_;
    Look& l = look(ed_.cursor());
    caretInRow(&h, &x);
    if (goal < 0) goal = x;
    float cx, cy;
    DWRITE_HIT_TEST_METRICS m;
    IDWriteTextLayout* f = field();
    f->HitTestTextPosition(UINT32(caret_), FALSE, &cx, &cy, &m);
    DWRITE_TEXT_METRICS all;
    f->GetMetrics(&all);
    float want = downwards ? cy + h * 1.5f : cy - h * 0.5f;
    if (want > 0 && want < all.height) {
        caret_ = hitText(f, goal - l.x, want);
        if (!extend) anchor_ = caret_;
    } else if (extend) {
        selectBlocks(ed_.cursor(), ed_.cursor());
    } else {
        // On to the next field: the note, or the next row.
        auto enterField = [&](ItemId id, bool note) {
            load(id, note, 0);
            DWRITE_TEXT_METRICS t;
            field()->GetMetrics(&t);
            caret_ = anchor_ = std::min(hitText(field(), goal - look(id).x, downwards ? 3 : t.height - 3), buf_.size());
        };
        size_t row = ed_.rowOf(ed_.cursor());
        if (downwards && !inNote_ && l.note) enterField(ed_.cursor(), true);
        else if (!downwards && inNote_) enterField(ed_.cursor(), false);
        else if (downwards && row + 1 < ed_.rows().size()) enterField(ed_.rows()[row + 1], false);
        else if (!downwards && row > 0) enterField(ed_.rows()[row - 1], !ed_.outline().note(ed_.rows()[row - 1]).empty());
        else caret_ = anchor_ = downwards ? buf_.size() : 0;
    }
    goalX_ = goal;
    changed();
}

void Window::lineEdge(bool end, bool extend) {
    float cx, cy;
    DWRITE_HIT_TEST_METRICS m;
    field()->HitTestTextPosition(UINT32(caret_), FALSE, &cx, &cy, &m);
    size_t to = hitText(field(), end ? 1e6f : 0, cy + m.height / 2);
    while (end && to > caret_ && to <= buf_.size() && buf_[to - 1] == L'\n') to--;
    moveCaret(to, extend);
}

void Window::page(bool downwards) {
    float space = bottom() - top() - 40, h = 0;
    size_t row = ed_.rowOf(ed_.cursor());
    while (h < space && (downwards ? row + 1 < ed_.rows().size() : row > 0)) {
        row += downwards ? 1 : -1;
        h += look(ed_.rows()[row]).height;
    }
    load(ed_.rows()[row], false, 0);
    changed();
}

// ---- Selecting whole items ----------------------------------------------------

void Window::range(ItemId& first, ItemId& last) const {
    first = last = ed_.cursor();
    if (!blocks_) return;
    first = blockAnchor_, last = blockFocus_;
    for (ItemId id = last; id; id = ed_.outline()[id].next)  // is the anchor below the focus?
        if (id == first) return std::swap(first, last);
}

void Window::selectBlocks(ItemId anchor, ItemId focus) {
    if (anchor == ed_.zoom()) return;
    loadEnd(focus);
    blocks_ = true;
    blockAnchor_ = anchor, blockFocus_ = focus;
}

void Window::extendBlocks(bool downwards) {
    const Item& f = ed_.outline()[blockFocus_];
    ItemId to = downwards ? f.next : f.prev;
    if (to) selectBlocks(blockAnchor_, to);
    else if (f.parent && f.parent != ed_.zoom() && !downwards) selectBlocks(f.parent, f.parent);
    changed();
}

// ---- Keys and commands --------------------------------------------------------

void Window::enter() {
    eraseSelection();
    size_t at = narrow(std::wstring_view(buf_).substr(0, caret_)).size();
    commit();
    load(ed_.split(ed_.cursor(), at), false, 0);
    changed();
}

void Window::backspace() {
    bool word = down(VK_CONTROL);
    if (caret_ == anchor_ && caret_ > 0) anchor_ = word ? step(caret_, false, true) : [&] {
        size_t from = step(caret_, false, false);
        // Only the last mark of a cluster goes, except for surrogate pairs and emoji.
        return caret_ - from > 1 && buf_[caret_ - 1] >= 0x300 && buf_[caret_ - 1] < 0x370 ? caret_ - 1 : from;
    }();
    if (caret_ != anchor_) return type({});
    commit();
    if (inNote_) {  // from the start of a note back to the text
        loadEnd(ed_.cursor());
        return changed();
    }
    ItemId id = ed_.cursor();
    size_t row = ed_.rowOf(id);
    ItemId up = row ? ed_.rows()[row - 1] : 0;
    size_t met = ed_.joinUp(id);
    if (met == string::npos) return;
    dirty_ = false;
    load(up, false, wide(ed_.outline()[up].text().substr(0, met)).size());
    changed();
}

void Window::forwardDelete() {
    if (caret_ == anchor_ && caret_ < buf_.size()) anchor_ = step(caret_, true, down(VK_CONTROL));
    if (caret_ != anchor_) return type({});
    if (inNote_) return;
    commit();
    size_t row = ed_.rowOf(ed_.cursor()), at = caret_;
    if (row + 1 >= ed_.rows().size()) return;
    if (ed_.joinUp(ed_.rows()[row + 1]) == string::npos) return;
    load(ed_.cursor(), false, at);
    changed();
}

void Window::zoomOut() {
    if (!ed_.zoom()) return;
    commit();
    ItemId from = ed_.zoom();
    ed_.zoomTo(ed_.outline()[from].parent);
    ed_.reveal(from);
    loadEnd(from);
    topRow_ = ed_.rowOf(from);
    topOffset_ = 0;
    changed();
}

void Window::command(int id) {
    ItemId first, last;
    range(first, last);
    auto structure = [&](bool (Editor::*move)(ItemId, ItemId)) {
        commit();
        (ed_.*move)(first, last);
        version_++;
        changed();
    };
    auto fold = [&](bool folded) {
        commit();
        ItemId at = ed_.cursor();
        for (ItemId i = first; i; i = i == last ? 0 : ed_.outline()[i].next) ed_.setFolded(i, folded);
        if (ed_.cursor() != at) loadEnd(ed_.cursor());
        changed();
    };
    switch (id) {
        case kNew:
            if (mayDiscard()) show({}, {});
            break;
        case kOpen: openDialog(); break;
        case kSave: save(false); break;
        case kSaveAs: save(true); break;
        case kExport: exportOpml(); break;
        case kExit: PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
        case kUndo:
        case kRedo: {
            commit();
            if (!(id == kUndo ? ed_.undo() : ed_.redo())) break;
            size_t at = caret_;
            load(ed_.cursor(), false, at);
            changed();
            break;
        }
        case kCut: copy(true); break;
        case kCopy: copy(false); break;
        case kCopyOpml:
            commit();
            setClipboard(outlineToString(ed_.outline(), Format::Opml, first, last), {});
            break;
        case kPaste: paste(); break;
        case kSelectAll:
            // First all of this text, then all items beside this one.
            if (!blocks_ && std::max(anchor_, caret_) - std::min(anchor_, caret_) < buf_.size()) {
                anchor_ = 0;
                caret_ = buf_.size();
            } else {
                ItemId up = ed_.outline()[ed_.cursor()].parent;
                if (ed_.cursor() == ed_.zoom()) up = ed_.zoom();
                if (ed_.outline()[up].first) selectBlocks(ed_.outline()[up].first, ed_.outline()[up].last);
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        case kFind: showFind(); break;
        case kFindNext: findNext(false); break;
        case kFindPrevious: findNext(true); break;
        case kDone:
            commit();
            ed_.toggleComplete(first, last);
            changed();
            break;
        case kNote:
            loadEnd(ed_.cursor(), !inNote_);
            changed();
            break;
        case kIndent: structure(&Editor::indent); break;
        case kOutdent: structure(&Editor::outdent); break;
        case kUp: structure(&Editor::moveUp); break;
        case kDown: structure(&Editor::moveDown); break;
        case kFold: fold(true); break;
        case kUnfold: fold(false); break;
        case kFoldAll:
        case kUnfoldAll:
            commit();
            ed_.setAllFolded(id == kFoldAll);
            loadEnd(ed_.cursor());
            changed();
            break;
        case kZoomIn:
            if (ed_.zoom() != ed_.cursor()) goTo(ed_.cursor());
            break;
        case kZoomOut: zoomOut(); break;
        case kSidebar:
            side_ = !side_;
            writeSetting(L"Sidebar", REG_DWORD, DWORD(side_));
            changed(false);
            break;
        case kDelete:
            if (blocks_) blockKey(VK_DELETE);
            else if (caret_ != anchor_) type({});
            break;
        case kDuplicate:
            commit();
            if (!ed_.duplicate(first, last)) break;
            loadEnd(ed_.cursor());
            changed();
            break;
        case kUpper: changeCase(LCMAP_UPPERCASE); break;
        case kLower: changeCase(LCMAP_LOWERCASE); break;
        case kBold: toggleMark(L"**"); break;
        case kItalic: toggleMark(L"__"); break;
        case kLink: makeLink(); break;
        case kDateTime: insertNow(true, true); break;
        case kDate: insertNow(true, false); break;
        case kTime: insertNow(false, true); break;
        case kMarkdown:
            markdown_ = !markdown_;
            writeSetting(L"Markdown", REG_DWORD, DWORD(markdown_));
            looks_.clear();
            scrollBy(0);
            changed(false);
            break;
        case kFont: chooseFont(); break;
        case kLarger: resizeText(1); break;
        case kSmaller: resizeText(-1); break;
        case kNormalSize: resizeText(0); break;
        case kKeys:
            MessageBoxW(hwnd_,
                        L"Enter\tNew item, splitting the text\n"
                        L"Shift+Enter\tText or note\n"
                        L"Tab, Shift+Tab\tIndent, outdent\n"
                        L"Ctrl+Shift+\x2191 \x2193\tMove up, down\n"
                        L"Ctrl+\x2191 \x2193\t\tFold, unfold\n"
                        L"Alt+Shift+\x2191 \x2193\tFold all, unfold all\n"
                        L"Ctrl+] [\t\tZoom in, out (or Alt+\x2192 \x2190)\n"
                        L"Ctrl+Enter\tComplete\n"
                        L"Esc, Shift+\x2191 \x2193\tSelect whole items\n"
                        L"Ctrl+D\t\tDuplicate\n"
                        L"Ctrl+Shift+C\tCopy as OPML\n"
                        L"Ctrl+B, I, K\tBold, italic, link\n"
                        L"Ctrl+Shift+U, Ctrl+U\tUppercase, lowercase\n"
                        L"F5\t\tInsert the date and time\n"
                        L"Shift+F5\tInsert the date\n"
                        L"Alt+Shift+F5\tInsert the time\n"
                        L"Ctrl+F, F3\tFind, find next\n"
                        L"Ctrl+= \x2212 0\t\tLarger, smaller, normal text\n"
                        L"F9\t\tSidebar",
                        L"Keyboard shortcuts", MB_OK);
            break;
        case kAbout: MessageBoxW(hwnd_, L"Willow Tree " WILLOW_VERSION L"\nA small, fast, offline outliner.\n\n"
                                             L"Copyright \x00A9 2026 Diro\nFree software under the GNU GPL, version 3 or later. No warranty.\n\n"
                                             L"https://github.com/diogo431107a-dev/willowtree", L"About Willow Tree", MB_OK); break;
        default:
            if (id >= kRecent && id < kRecentEnd) openRecent(size_t(id - kRecent));
    }
}

bool Window::blockKey(WPARAM vk) {
    ItemId first, last;
    range(first, last);
    switch (vk) {
        case VK_UP: case VK_DOWN:
            if (down(VK_SHIFT)) return extendBlocks(vk == VK_DOWN), true;
            loadEnd(vk == VK_UP ? first : last);
            vertical(vk == VK_DOWN, false);
            return true;
        case VK_ESCAPE: case VK_RETURN: case VK_LEFT: case VK_RIGHT: case VK_HOME: case VK_END:
            loadEnd(blockFocus_);
            changed();
            return true;
        case VK_BACK: case VK_DELETE:
            dirty_ = false;
            if (ed_.remove(first, last)) loadEnd(ed_.cursor());
            changed();
            return true;
    }
    return false;
}

// Returns whether the key was used.
bool Window::key(WPARAM vk) {
    bool shift = down(VK_SHIFT), alt = down(VK_MENU), ctrl = down(VK_CONTROL) && !alt;  // Ctrl+Alt is AltGr
    if (down(VK_CONTROL) && alt) return false;
    if (alt) {
        if (vk == 'M' && !shift) return command(kDuplicate), true;
        if (vk == VK_RIGHT && !shift) return command(kZoomIn), true;
        if (vk == VK_LEFT && !shift) return command(kZoomOut), true;
        if (vk == VK_UP && shift) return command(kFoldAll), true;
        if (vk == VK_DOWN && shift) return command(kUnfoldAll), true;
        if (vk == VK_F5 && shift) return command(kTime), true;
        return false;
    }
    if (ctrl) {
        switch (vk) {
            case 'N': return command(kNew), true;
            case 'O': return command(kOpen), true;
            case 'S': return command(shift ? kSaveAs : kSave), true;
            case 'E': return command(kExport), true;
            case 'Z': return command(shift ? kRedo : kUndo), true;
            case 'Y': return command(kRedo), true;
            case 'X': return command(kCut), true;
            case 'C': return command(shift ? kCopyOpml : kCopy), true;
            case 'V': return command(kPaste), true;
            case 'A': return command(kSelectAll), true;
            case 'F': return command(kFind), true;
            case 'D': return command(kDuplicate), true;
            case 'B': return command(kBold), true;
            case 'I': return command(kItalic), true;
            case 'K': return command(kLink), true;
            case 'U': return command(shift ? kUpper : kLower), true;
            case VK_OEM_PLUS: case VK_ADD: return command(kLarger), true;
            case VK_OEM_MINUS: case VK_SUBTRACT: return command(kSmaller), true;
            case '0': case VK_NUMPAD0: return command(kNormalSize), true;
            case VK_INSERT: return command(kCopy), true;
            case VK_RETURN: return command(kDone), true;
            case VK_UP: return command(shift ? kUp : kFold), true;
            case VK_DOWN: return command(shift ? kDown : kUnfold), true;
        }
        // The brackets sit on different keys on different keyboards, so ask for the character.
        UINT c = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_CHAR) & 0x7FFF;
        if (c == ']') return command(kZoomIn), true;
        if (c == '[') return command(kZoomOut), true;
    }
    if (vk == VK_INSERT && shift) return command(kPaste), true;
    if (vk == VK_DELETE && shift && !ctrl) return command(kCut), true;
    if (vk == VK_F3) return command(shift ? kFindPrevious : kFindNext), true;
    if (vk == VK_F5 && !ctrl) return command(shift ? kDate : kDateTime), true;
    if (vk == VK_F9) return command(kSidebar), true;
    if (vk == VK_F1) return command(kKeys), true;
    if (vk == VK_F12) return command(kAbout), true;
    if (vk == VK_TAB) return command(shift ? kOutdent : kIndent), true;
    if (blocks_) return blockKey(vk);

    switch (vk) {
        case VK_RETURN:
            if (shift) command(kNote);
            else if (inNote_) type(L"\n");
            else enter();
            return true;
        case VK_BACK: return backspace(), true;
        case VK_DELETE: return forwardDelete(), true;
        case VK_ESCAPE:
            if (findOpen()) hideFind();
            else selectBlocks(ed_.cursor(), ed_.cursor());
            changed();
            return true;
        case VK_LEFT: case VK_RIGHT: {
            bool right = vk == VK_RIGHT;
            if (caret_ != anchor_ && !shift) return moveCaret(right ? std::max(caret_, anchor_) : std::min(caret_, anchor_), false), true;
            if (right ? caret_ < buf_.size() : caret_ > 0) return moveCaret(step(caret_, right, ctrl), shift), true;
            if (shift) return true;
            size_t row = ed_.rowOf(ed_.cursor());
            if (right && row + 1 < ed_.rows().size()) load(ed_.rows()[row + 1], false, 0);
            else if (!right && inNote_) loadEnd(ed_.cursor());
            else if (!right && row > 0) loadEnd(ed_.rows()[row - 1]);
            goalX_ = -1;
            changed();
            return true;
        }
        case VK_UP: case VK_DOWN: return vertical(vk == VK_DOWN, shift), true;
        case VK_HOME: case VK_END:
            if (ctrl) {
                load(vk == VK_HOME ? ed_.rows().front() : ed_.rows().back(), false, vk == VK_HOME ? 0 : SIZE_MAX);
                changed();
            } else {
                lineEdge(vk == VK_END, shift);
            }
            return true;
        case VK_PRIOR: case VK_NEXT: return page(vk == VK_NEXT), true;
    }
    return false;
}

// ---- Clipboard ----------------------------------------------------------------

UINT outlineFormat() {
    static UINT f = RegisterClipboardFormatW(L"Willow Tree outline");
    return f;
}

void Window::setClipboard(const string& text, const string& outline) {
    if (!OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    auto put = [](UINT format, const void* data, size_t bytes) {
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!h) return;
        std::memcpy(GlobalLock(h), data, bytes);
        GlobalUnlock(h);
        if (!SetClipboardData(format, h)) GlobalFree(h);
    };
    wstring w, source = wide(text);
    w.reserve(source.size() + source.size() / 16);
    for (wchar_t c : source) {
        if (c == L'\n') w += L'\r';
        w += c;
    }
    put(CF_UNICODETEXT, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
    if (!outline.empty()) put(outlineFormat(), outline.c_str(), outline.size() + 1);
    CloseClipboard();
}

string Window::getClipboard(UINT format) {
    string out;
    if (!IsClipboardFormatAvailable(format) || !OpenClipboard(hwnd_)) return out;
    if (HGLOBAL h = GetClipboardData(format)) {
        if (const void* p = GlobalLock(h)) {
            size_t bytes = GlobalSize(h);
            if (format == CF_UNICODETEXT) {
                auto w = static_cast<const wchar_t*>(p);
                out = narrow({w, wcsnlen(w, bytes / sizeof(wchar_t))});
            } else {
                auto s = static_cast<const char*>(p);
                out.assign(s, strnlen(s, bytes));
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

void Window::copy(bool cut) {
    if (!blocks_) {
        if (caret_ == anchor_) return;
        size_t a = std::min(caret_, anchor_), b = std::max(caret_, anchor_);
        setClipboard(narrow(std::wstring_view(buf_).substr(a, b - a)), {});
        if (cut) type({});
        return;
    }
    ItemId first, last;
    range(first, last);
    setClipboard(ed_.asText(first, last), outlineToString(ed_.outline(), Format::Willow, first, last));
    if (cut) blockKey(VK_DELETE);
}

void Window::paste() {
    string items = getClipboard(outlineFormat());
    string text = items.empty() ? getClipboard(CF_UNICODETEXT) : string();
    if (items.empty() && text.empty()) return;
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r') && !inNote_) text.pop_back();
    if (items.empty() && !blocks_ && (inNote_ || text.find('\n') == string::npos)) {
        std::erase(text, '\r');
        return type(wide(cleanUtf8(text)));
    }
    commit();
    Outline from = items.empty() ? outlineFromPaste(text) : readOutline(std::move(items)).outline;
    if (!from.count()) return;
    ItemId first, last;
    range(first, last);
    ed_.paste(last, from);
    dirty_ = false;
    loadEnd(ed_.cursor());
    changed();
}

// ---- Finding --------------------------------------------------------------------

void Window::showFind() {
    if (!findBox_) {
        findBox_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd_, nullptr, nullptr, nullptr);
        editProc = WNDPROC(SetWindowLongPtrW(findBox_, GWLP_WNDPROC, LONG_PTR(WNDPROC([](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT { return g->findBoxKey(h, m, w, l); }))));
    }
    if (boxFont_) DeleteObject(boxFont_);
    boxFont_ = CreateFontW(-int(15 * dpi_ / 96), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    SendMessageW(findBox_, WM_SETFONT, WPARAM(boxFont_), FALSE);
    placeFind();
    ShowWindow(findBox_, SW_SHOW);
    SendMessageW(findBox_, EM_SETSEL, 0, -1);
    SetFocus(findBox_);
    changed();
}

void Window::placeFind() {
    auto px = [&](float v) { return int(v * dpi_ / 96); };
    SetWindowPos(findBox_, nullptr, px(left() + kMargin), px(4), px(320), px(26), SWP_NOZORDER | SWP_NOACTIVATE);
}

void Window::hideFind() {
    ShowWindow(findBox_, SW_HIDE);
    SetFocus(hwnd_);
    changed();
}

void Window::findNext(bool backwards) {
    if (!findBox_) return showFind();
    wchar_t words[256];
    GetWindowTextW(findBox_, words, 256);
    commit();
    ItemId id = ed_.find(narrow(words), ed_.cursor(), backwards);
    if (!id) {
        MessageBeep(MB_ICONINFORMATION);
        return;
    }
    ed_.reveal(id);
    loadEnd(id);
    anchor_ = 0;  // selecting the text makes the find easy to see
    changed();
}

LRESULT Window::findBoxKey(HWND box, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_F3)) return findNext(down(VK_SHIFT)), 0;
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) return hideFind(), 0;
    if (msg == WM_KEYDOWN && wp == VK_F9) return command(kSidebar), 0;
    if (msg == WM_KEYDOWN && down(VK_CONTROL) && (wp == 'S' || wp == 'F')) return command(wp == 'S' ? kSave : kFind), 0;
    if (msg == WM_CHAR && (wp == L'\r' || wp == 27 || wp == 19 || wp == 6)) return 0;
    return CallWindowProcW(editProc, box, msg, wp, lp);
}

// ---- Mouse ----------------------------------------------------------------------

Window::Hit Window::hitRow(float y) {
    auto& rows = ed_.rows();
    float at = top() - topOffset_;
    for (size_t i = topRow_; i < rows.size() && at < bottom(); i++) {
        float h = look(rows[i]).height;
        if (y < at + h) return {i, y - at};
        at += h;
    }
    return {rows.size(), 0};
}

void Window::mouseDown(float x, float y, bool twice) {
    SetFocus(hwnd_);
    if (overEdge(x, y)) {
        sideDrag_ = true;
        SetCapture(hwnd_);
        return;
    }
    if (!bar_.empty() && y >= bottom()) {
        if (x < width() - 36 && !notices_.empty()) {
            wstring list;
            size_t shown = 0;
            for (auto& n : notices_) {
                if (++shown > 25) {
                    list += L"... and " + std::to_wstring(notices_.size() - 25) + L" more kinds\n";
                    break;
                }
                list += wide(n.what) + L"  (" + std::to_wstring(n.count) + (n.line ? L", first at line " + std::to_wstring(n.line) : L"") + L")\n";
            }
            MessageBoxW(hwnd_, list.c_str(), L"Unfamiliar or repaired while reading", MB_OK);
            return;
        }
        bar_.clear();
        return changed(false);
    }
    if (x < left()) return clickSide(x, y);
    if (y < top()) {
        if (ed_.zoom() && y >= top() - 26) zoomOut();
        return;
    }
    Hit hit = hitRow(y);
    bool below = hit.row >= ed_.rows().size();
    ItemId id = below ? ed_.rows().back() : ed_.rows()[hit.row];
    Look& l = look(id);
    if (!below && !l.header && x < l.x - 2 && hit.y < line_ + kRowGap) {
        if (x > l.x - 19 * scale_) {
            load(id, false, 0);
            return command(kZoomIn);
        }
        if (x > l.x - 34 * scale_ && ed_.outline()[id].first) {
            commit();
            ItemId at = ed_.cursor();
            ed_.setFolded(id, !(ed_.outline()[id].flags & kCollapsed));
            if (ed_.cursor() != at) loadEnd(ed_.cursor());
            return changed(false);
        }
    }
    bool note = !below && l.note && hit.y >= l.noteTop;
    float textX = x - l.x, textY = note ? hit.y - l.noteTop : hit.y;
    bool extend = down(VK_SHIFT) && id == ed_.cursor() && note == inNote_ && !blocks_;
    size_t from = anchor_;
    if (!extend) load(id, note, 0);
    size_t at = below ? buf_.size() : std::min(hitText(field(), textX, textY), buf_.size());
    caret_ = at;
    anchor_ = extend ? from : at;
    if (twice && !buf_.empty()) {
        anchor_ = at < buf_.size() ? step(at + 1, false, true) : step(at, false, true);
        size_t end = anchor_;
        while (end < buf_.size() && (std::iswalnum(buf_[end]) || buf_[end] == L'_')) end++;
        caret_ = std::max(end, std::min(anchor_ + 1, buf_.size()));
    }
    goalX_ = -1;
    SetCapture(hwnd_);
    changed(false);
}

// Right click, or the menu key with `at` -1.
void Window::contextMenu(LPARAM at) {
    POINT p{GET_X_LPARAM(at), GET_Y_LPARAM(at)};
    if (at == -1) {
        float y = top() - topOffset_, h = 0, x = 0;
        size_t row = ed_.rowOf(ed_.cursor());
        for (size_t i = topRow_; i < row && y < bottom(); i++) y += look(ed_.rows()[i]).height;
        y += caretInRow(&h, &x) + h;
        if (row < topRow_ || y > bottom()) y = top();
        p = {LONG(x * dpi_ / 96), LONG(y * dpi_ / 96)};
        ClientToScreen(hwnd_, &p);
    } else {
        POINT in = p;
        ScreenToClient(hwnd_, &in);
        float x = in.x * 96 / dpi_, y = in.y * 96 / dpi_;
        if (x < left() || y < top() || y >= bottom()) return;
        SetFocus(hwnd_);
        Hit hit = hitRow(y);
        if (hit.row < ed_.rows().size()) {
            // Inside the selection it stays; elsewhere the caret goes there first.
            ItemId id = ed_.rows()[hit.row], first, last;
            range(first, last);
            Look& l = look(id);
            bool note = l.note && hit.y >= l.noteTop, inside = false;
            size_t to = hitText(note ? l.note.get() : l.text.get(), x - l.x, hit.y - (note ? l.noteTop : 0));
            if (blocks_) {
                for (ItemId up = id; up && !inside; up = ed_.outline()[up].parent)
                    for (ItemId i = first; i && !inside; i = i == last ? 0 : ed_.outline()[i].next) inside = i == up;
            } else {
                inside = id == ed_.cursor() && note == inNote_ && to >= std::min(caret_, anchor_) && to <= std::max(caret_, anchor_);
            }
            if (!inside) {
                load(id, note, to);
                changed(false);
            }
        }
    }
    HMENU menu = CreatePopupMenu();
    struct Entry { int id; const wchar_t* text; };
    for (Entry e : {Entry{kUndo, L"&Undo"}, {kRedo, L"&Redo"}, {}, {kCut, L"Cu&t"}, {kCopy, L"&Copy"}, {kPaste, L"&Paste"}, {kDelete, L"&Delete"}, {},
                    {kSelectAll, L"Select &all"}, {kDuplicate, L"Dupl&icate"}})
        AppendMenuW(menu, e.id ? MF_STRING : MF_SEPARATOR, e.id, e.text);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
}

void Window::mouseMove(float x, float y) {
    if (sideDrag_) {
        sideWidth_ = std::floor(std::clamp(x, 120.f, std::max(120.f, width() / 2)));
        return changed(false);
    }
    Hit hit = hitRow(y);
    if (hit.row >= ed_.rows().size()) return;
    ItemId id = ed_.rows()[hit.row], start = blocks_ ? blockAnchor_ : ed_.cursor();
    if (id == start && !blocks_) {
        Look& l = look(id);
        size_t at = std::min(hitText(field(), x - l.x, hit.y - (inNote_ ? l.noteTop : 0)), buf_.size());
        if (at == caret_) return;
        caret_ = at;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    // Over another row: select whole items, as long as both have the same parent.
    while (id && ed_.outline()[id].parent != ed_.outline()[start].parent) id = ed_.outline()[id].parent;
    if (!id || (blocks_ && id == blockFocus_)) return;
    selectBlocks(start, id);
    changed(false);
}

// ---- Files ----------------------------------------------------------------------

void Window::fail(const wchar_t* what, const string& why) {
    MessageBoxW(hwnd_, (wstring(what) + L"\n\n" + wide(why)).c_str(), L"Willow Tree", MB_ICONERROR);
}

bool Window::mayDiscard() {
    if (!modified()) return true;
    wstring name = path_.empty() ? L"this outline" : path_.filename().wstring();
    int answer = MessageBoxW(hwnd_, (L"Save the changes to " + name + L"?").c_str(), L"Willow Tree", MB_YESNOCANCEL | MB_ICONQUESTION);
    return answer == IDNO || (answer == IDYES && save(false));
}

// A file in a window of its own, which is a program of its own.
void Window::newWindow(const wstring& file) {
    std::vector<wchar_t> exe(32768);
    GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
    wstring line = L"\"" + wstring(exe.data()) + L"\" \"" + file + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe.data(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return fail(L"A new window could not be opened.", "");
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hProcess), CloseHandle(pi.hThread);
}

// Opens here if nothing is unsaved, otherwise in a new window, so it never has to ask.
void Window::openRecent(size_t index) {
    auto list = readRecent();
    if (index >= list.size()) return;
    const wstring& path = list[index];
    if (CompareStringOrdinal(path.c_str(), -1, path_.c_str(), -1, TRUE) == CSTR_EQUAL) return;
    DWORD attributes = GetFileAttributesW(path.c_str()), error = GetLastError();
    if (attributes != INVALID_FILE_ATTRIBUTES && modified()) return newWindow(path);
    // Really gone, and not just on a drive that is not plugged in.
    if (!openFile(path) && attributes == INVALID_FILE_ATTRIBUTES && error == ERROR_FILE_NOT_FOUND) changeRecent(path, false);
}

// Puts an outline in place of the current one. The path is empty if it has no .willow file yet.
void Window::show(Outline o, const std::filesystem::path& path) {
    dirty_ = false;
    looks_.clear();
    sideOpen_.clear();
    sideTop_ = 0, sideZoom_ = 0;
    version_++;
    ed_.open(std::move(o));
    path_ = path;
    notices_.clear();
    bar_.clear();
    topRow_ = 0, topOffset_ = 0;
    loadEnd(ed_.cursor());
    changed();
}

bool Window::openFile(std::filesystem::path path) {
    std::error_code ignored;
    if (auto full = std::filesystem::absolute(path, ignored); !full.empty()) path = full;
    ReadResult r;
    SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32514)));
    string error = loadFile(path, r);
    if (!error.empty()) return fail(L"The file could not be opened.", error), false;
    wstring extension = path.extension().wstring();
    for (auto& c : extension) c = wchar_t(std::towlower(c));
    bool own = extension == L".willow";
    uint32_t count = r.outline.count();
    show(std::move(r.outline), own ? path : std::filesystem::path());
    if (!own) ed_.markUnsaved();
    notices_ = std::move(r.notices);
    if (!notices_.empty())
        bar_ = std::to_wstring(count) + L" items read. " + std::to_wstring(notices_.size()) +
               (notices_.size() == 1 ? L" thing was" : L" things were") + L" unfamiliar or had to be repaired. Click here for details.";
    changed();
    if (own) changeRecent(path_.wstring(), true);
    return true;
}

bool Window::askPath(bool saving, const wchar_t* filter, const wchar_t* extension, std::filesystem::path& path) {
    std::vector<wchar_t> name(4096);
    wstring start = path.wstring();
    if (start.size() < name.size()) std::copy(start.begin(), start.end(), name.begin());
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = hwnd_;
    o.lpstrFilter = filter;
    o.lpstrFile = name.data();
    o.nMaxFile = DWORD(name.size());
    o.lpstrDefExt = extension;
    // DONTADDTORECENT: leave no trace of the file elsewhere on the computer.
    o.Flags = OFN_NOCHANGEDIR | OFN_DONTADDTORECENT | (saving ? OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST : OFN_FILEMUSTEXIST);
    if (!(saving ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o))) return false;
    path = name.data();
    return true;
}

void Window::openDialog() {
    if (!mayDiscard()) return;
    std::filesystem::path path;
    if (askPath(false, L"Outlines and Markdown\0*.willow;*.opml;*.xml;*.md;*.markdown;*.mdown;*.mkd\0All files\0*.*\0", nullptr, path)) openFile(path);
}

bool Window::save(bool askName) {
    commit();
    std::filesystem::path path = path_;
    if ((askName || path.empty()) && !askPath(true, L"Willow Tree outline\0*.willow\0", L"willow", path)) return false;
    SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32514)));
    if (ed_.outline().title.empty()) ed_.outline().title = narrow(path.stem().wstring());
    string error = saveFile(ed_.outline(), path, Format::Willow);
    if (!error.empty()) return fail(L"The file could not be saved. Your outline is still here, unsaved.", error), false;
    if (path != path_) changeRecent(path.wstring(), true);
    path_ = path;
    ed_.markSaved();
    updateTitle();
    return true;
}

void Window::exportOpml() {
    commit();
    std::filesystem::path path = path_;
    if (!path.empty()) path.replace_extension(L".opml");
    if (!askPath(true, L"OPML\0*.opml\0", L"opml", path)) return;
    string error = saveFile(ed_.outline(), path, Format::Opml);
    if (!error.empty()) fail(L"The export could not be written.", error);
}

// ---- Messages ---------------------------------------------------------------------

LRESULT Window::handle(UINT msg, WPARAM wp, LPARAM lp) {
    auto unit = [&](int v) { return v * 96 / dpi_; };
    switch (msg) {
        case WM_PAINT: return paint(), 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE:
            if (target_) target_->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
            if (wp != SIZE_MINIMIZED && sideBar_) updateSide(), updateScrollBar();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_DPICHANGED: {
            dpi_ = float(LOWORD(wp));
            brush_.reset();
            target_.reset();
            looks_.clear();
            auto r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            if (findOpen()) showFind();
            return 0;
        }
        case WM_SETFOCUS: case WM_KILLFOCUS: InvalidateRect(hwnd_, nullptr, FALSE); return 0;
        case WM_KEYDOWN:
            if (key(wp)) return 0;
            break;
        case WM_SYSKEYDOWN:
            key(wp);  // Windows needs it too, or it opens the menu when Alt is released
            break;
        case WM_CHAR:
            // Control characters were handled as keys.
            if (wp >= 32 && wp != 127 && !blocks_) {
                wchar_t c = wchar_t(wp);
                type({&c, 1});
            }
            return 0;
        case WM_COMMAND:
            if (HIWORD(wp) == 0 && lp == 0) return command(LOWORD(wp)), 0;
            break;
        case WM_VSCROLL: {
            SCROLLINFO si{sizeof si, SIF_TRACKPOS, 0, 0, 0, 0, 0};
            if (HWND(lp) == sideBar_ && lp) {
                GetScrollInfo(sideBar_, SB_CTL, &si);
                switch (LOWORD(wp)) {
                    case SB_LINEUP: scrollSide(sideTop_ - 1); break;
                    case SB_LINEDOWN: scrollSide(sideTop_ + 1); break;
                    case SB_PAGEUP: scrollSide(sideTop_ - sidePage_); break;
                    case SB_PAGEDOWN: scrollSide(sideTop_ + sidePage_); break;
                    case SB_THUMBTRACK: scrollSide(si.nTrackPos); break;
                }
                return 0;
            }
            float space = bottom() - top();
            switch (LOWORD(wp)) {
                case SB_LINEUP: scrollBy(-40 * scale_); break;
                case SB_LINEDOWN: scrollBy(40 * scale_); break;
                case SB_PAGEUP: scrollBy(-space * 0.9f); break;
                case SB_PAGEDOWN: scrollBy(space * 0.9f); break;
                case SB_THUMBTRACK: case SB_THUMBPOSITION:
                    GetScrollInfo(hwnd_, SB_VERT, &si);  // HIWORD(wp) only reaches 65,535
                    topRow_ = std::min(size_t(std::max(si.nTrackPos, 0)), ed_.rows().size() - 1);
                    topOffset_ = 0;
                    scrollBy(0);
                    break;
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) {
                sizeWheel_ += GET_WHEEL_DELTA_WPARAM(wp) / 120.f;
                int steps = int(sizeWheel_);
                sizeWheel_ -= steps;
                if (steps) resizeText(steps);
                return 0;
            }
            UINT lines = 3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
            if (lines > 20) lines = 20;
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd_, &p);
            float turned = -GET_WHEEL_DELTA_WPARAM(wp) / 120.f * lines;
            if (p.x >= 0 && unit(p.x) < left()) {
                // Touchpads send many small turns; keep what is less than a row.
                sideWheel_ += turned;
                int rows = int(sideWheel_);
                sideWheel_ -= rows;
                scrollSide(sideTop_ + rows);
            } else {
                scrollBy(turned * 25 * scale_);
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            static LONG lastTime = 0;
            static POINT last{};
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            LONG now = GetMessageTime();
            bool twice = UINT(now - lastTime) < GetDoubleClickTime() && std::abs(p.x - last.x) < 5 && std::abs(p.y - last.y) < 5;
            lastTime = twice ? 0 : now;
            last = p;
            return mouseDown(unit(p.x), unit(p.y), twice), 0;
        }
        case WM_MOUSEMOVE:
            if (GetCapture() == hwnd_) mouseMove(unit(GET_X_LPARAM(lp)), unit(GET_Y_LPARAM(lp)));
            return 0;
        case WM_LBUTTONUP: ReleaseCapture(); return 0;
        case WM_CAPTURECHANGED:
            if (sideDrag_) writeSetting(L"SidebarWidth", REG_DWORD, DWORD(sideWidth_));
            sideDrag_ = false;
            return 0;
        case WM_SETCURSOR: {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd_, &p);
            if (HWND(wp) != hwnd_ || LOWORD(lp) != HTCLIENT || !overEdge(unit(p.x), unit(p.y))) break;
            SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32644)));  // left and right arrows
            return TRUE;
        }
        case WM_CONTEXTMENU: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            RECT r;
            GetClientRect(hwnd_, &r);
            ScreenToClient(hwnd_, &p);
            if (HWND(wp) != hwnd_ || (lp != -1 && !PtInRect(&r, p))) break;
            return contextMenu(lp), 0;
        }
        case WM_SYSCHAR:
            if (wp == 'm' || wp == 'M') return 0;  // Alt+M was handled as a key
            break;
        case WM_INITMENUPOPUP:
            if (!HIWORD(lp)) fillMenu(HMENU(wp));
            return 0;
        case WM_ENDSESSION:
            if (wp) savePlace();
            return 0;
        case WM_DROPFILES: {
            auto drop = HDROP(wp);
            wchar_t name[4096];
            bool got = DragQueryFileW(drop, 0, name, 4096) > 0;
            DragFinish(drop);
            if (got && mayDiscard()) openFile(name);
            return 0;
        }
        case WM_QUERYENDSESSION: return mayDiscard();
        case WM_CLOSE:
            if (mayDiscard()) savePlace(), DestroyWindow(hwnd_);
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
    // Sharp text on high-resolution screens. Looked up by name so that older Windows still starts.
    using SetContext = BOOL(WINAPI*)(HANDLE);
    if (auto set = reinterpret_cast<SetContext>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32"), "SetProcessDpiAwarenessContext"))))
        set(HANDLE(-4));  // per monitor, version 2
    else SetProcessDPIAware();

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    Window window;
    g = &window;
    int code = window.run(instance, show, argc > 1 ? argv[1] : nullptr);
    LocalFree(argv);
    // The system takes the memory back at once; freeing millions of items one by one only takes time.
    ExitProcess(UINT(code));
}
