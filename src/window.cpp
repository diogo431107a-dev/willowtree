// The window: draws the rows on show and turns keys and clicks into Editor calls.
// Plain Win32, with Direct2D and DirectWrite for the text. Nothing runs when idle.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>

#include "editor.h"
#include "willow_file.h"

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
    kDone, kNote, kIndent, kOutdent, kUp, kDown, kFold, kUnfold, kFoldAll, kUnfoldAll, kZoomIn, kZoomOut, kSidebar,
};

constexpr float kMargin = 16, kIndentWidth = 24, kBullet = 30, kRowGap = 5, kBar = 30;
constexpr float kSideWidth = 256, kSideRow = 28, kSideTop = 8;
const wchar_t kClass[] = L"WillowTree";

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
    Com<ID2D1SolidColorBrush> brush_;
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
    ULONGLONG lastTyped_ = 0;
    float goalX_ = -1;

    bool blocks_ = false;  // whole items are selected, from one sibling to another
    ItemId blockAnchor_ = 0, blockFocus_ = 0;

    size_t topRow_ = 0;
    float topOffset_ = 0;
    float sideWheel_ = 0;
    wstring shownTitle_;

    // The sidebar: a second view of the tree with folds of its own. Row 0 is Home.
    struct SideRow { ItemId id; int depth; };
    bool side_ = true, sideStale_ = true;
    HWND sideBar_ = nullptr;
    std::vector<SideRow> sideRows_;
    std::unordered_set<ItemId> sideOpen_;
    uint64_t sideShape_ = 0;
    ItemId sideZoom_ = 0;
    int sideTop_ = 0, sidePage_ = 1;

    // Geometry, in units of 1/96 inch.
    float width() const { RECT r; GetClientRect(hwnd_, &r); return r.right * 96 / dpi_; }
    float fullHeight() const { RECT r; GetClientRect(hwnd_, &r); return r.bottom * 96 / dpi_; }
    float left() const { return side_ ? std::min(kSideWidth, std::floor(width() / 3)) : 0; }
    float top() const { return (ed_.zoom() ? 26.f : 0.f) + (findOpen() ? 34.f : 0.f); }
    float bottom() const { return fullHeight() - (bar_.empty() ? 0 : kBar); }
    bool findOpen() const { return findBox_ && IsWindowVisible(findBox_); }

    void createMenu();
    void createFonts();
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
    void openFile(const std::filesystem::path& path);
    void openDialog();
    bool save(bool askName);
    void exportOpml();
    bool askPath(bool saving, const wchar_t* filter, const wchar_t* extension, std::filesystem::path& path);
    void fail(const wchar_t* what, const string& why);
};

Window* g = nullptr;
WNDPROC editProc = nullptr;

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
    add(L"&File", popup({{kNew, L"&New window\tCtrl+N"}, {kOpen, L"&Open or import...\tCtrl+O"}, {}, {kSave, L"&Save\tCtrl+S"},
                         {kSaveAs, L"Save &as...\tCtrl+Shift+S"}, {kExport, L"&Export OPML...\tCtrl+E"}, {}, {kExit, L"E&xit"}}));
    add(L"&Edit", popup({{kUndo, L"&Undo\tCtrl+Z"}, {kRedo, L"&Redo\tCtrl+Y"}, {}, {kCut, L"Cu&t\tCtrl+X"}, {kCopy, L"&Copy\tCtrl+C"},
                         {kCopyOpml, L"Copy as &OPML\tCtrl+Shift+C"}, {kPaste, L"&Paste\tCtrl+V"}, {kSelectAll, L"Select &all\tCtrl+A"}, {},
                         {kFind, L"&Find...\tCtrl+F"}, {kFindNext, L"Find &next\tF3"}, {kFindPrevious, L"Find pre&vious\tShift+F3"}}));
    add(L"&Item", popup({{kDone, L"&Complete\tCtrl+Enter"}, {kNote, L"&Note\tShift+Enter"}, {}, {kIndent, L"&Indent\tTab"}, {kOutdent, L"&Outdent\tShift+Tab"},
                         {kUp, L"Move &up\tCtrl+Shift+Up"}, {kDown, L"Move &down\tCtrl+Shift+Down"}, {}, {kFold, L"&Fold\tCtrl+Up"}, {kUnfold, L"Unfo&ld\tCtrl+Down"},
                         {kFoldAll, L"Fold all\tAlt+Shift+Up"}, {kUnfoldAll, L"Unfold all\tAlt+Shift+Down"}, {}, {kZoomIn, L"&Zoom in\tCtrl+]"}, {kZoomOut, L"Zoom ou&t\tCtrl+["}}));
    add(L"&View", popup({{kSidebar, L"&Sidebar\tF9"}}));
    CheckMenuItem(bar, kSidebar, MF_CHECKED);
    SetMenu(hwnd_, bar);
}

void Window::createFonts() {
    auto make = [&](Com<IDWriteTextFormat>& f, float size, DWRITE_FONT_WEIGHT weight) {
        dwrite_->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", f.put());
    };
    make(textFormat_, 15, DWRITE_FONT_WEIGHT_NORMAL);
    make(noteFormat_, 13, DWRITE_FONT_WEIGHT_NORMAL);
    make(headFormat_, 21, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    make(barFormat_, 13, DWRITE_FONT_WEIGHT_NORMAL);
    barFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    make(sideFormat_, 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
    sideFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    Com<IDWriteInlineObject> dots;
    dwrite_->CreateEllipsisTrimmingSign(sideFormat_.get(), dots.put());
    DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    sideFormat_->SetTrimming(&trimming, dots.get());
}

bool Window::createTarget() {
    if (target_) return true;
    RECT r;
    GetClientRect(hwnd_, &r);
    auto props = D2D1::RenderTargetProperties();
    props.dpiX = props.dpiY = dpi_;
    HRESULT hr = d2d_->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(r.right, r.bottom)), target_.put());
    if (FAILED(hr)) return false;
    return SUCCEEDED(target_->CreateSolidColorBrush(D2D1::ColorF(0), brush_.put()));
}

int Window::run(HINSTANCE instance, int show, const wchar_t* file) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        if (m == WM_NCCREATE) g->hwnd_ = h;
        return g->hwnd_ ? g->handle(m, w, l) : DefWindowProcW(h, m, w, l);
    };
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // arrow
    wc.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, reinterpret_cast<void**>(d2d_.put()))) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite_.put())))) {
        MessageBoxW(nullptr, L"Direct2D could not be started on this computer.", L"Willow Tree", MB_ICONERROR);
        return 1;
    }
    createFonts();

    HDC screen = GetDC(nullptr);
    dpi_ = float(GetDeviceCaps(screen, LOGPIXELSX));
    ReleaseDC(nullptr, screen);
    auto px = [&](int v) { return int(v * dpi_ / 96); };
    CreateWindowExW(WS_EX_ACCEPTFILES, kClass, L"Willow Tree", WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                    px(1100), px(700), nullptr, nullptr, instance, nullptr);
    if (!hwnd_) return 1;
    // Keep the whole window above the taskbar on small screens.
    RECT area, place;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    GetWindowRect(hwnd_, &place);
    LONG w = std::min(place.right - place.left, area.right - area.left), h = std::min(place.bottom - place.top, area.bottom - area.top);
    if (place.right > area.right || place.bottom > area.bottom)
        SetWindowPos(hwnd_, nullptr, std::min(place.left, area.right - w), std::min(place.top, area.bottom - h), w, h, SWP_NOZORDER);
    createMenu();
    sideBar_ = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT, 0, 0, 0, 0, hwnd_, nullptr, instance, nullptr);
    loadEnd(ed_.cursor());
    if (file) openFile(file);
    updateTitle();
    ShowWindow(hwnd_, show);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return int(msg.wParam);
}

// ---- Drawing ----------------------------------------------------------------

Com<IDWriteTextLayout> Window::layout(std::wstring_view s, IDWriteTextFormat* format, float w) {
    Com<IDWriteTextLayout> l;
    dwrite_->CreateTextLayout(s.data(), UINT32(s.size()), format, std::max(w, 40.f), 1e7f, l.put());
    return l;
}

Look& Window::look(ItemId id) {
    const Item& item = ed_.outline()[id];
    string_view note = ed_.outline().note(id);
    bool current = id == ed_.cursor(), header = id == ed_.zoom();
    float edge = left(), full = width() - edge;
    float x = header ? kMargin : kMargin + std::min(ed_.depthOf(id) * kIndentWidth, full / 2) + kBullet;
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
    if (item.flags & kComplete) l.text->SetStrikethrough(TRUE, {0, UINT32(text.size())});
    DWRITE_TEXT_METRICS m{};
    l.text->GetMetrics(&m);
    l.noteTop = l.height = m.height;
    l.note.reset();
    if (!note.empty() || (current && inNote_)) {
        l.note = layout(current && inNote_ ? buf_ : wide(note), noteFormat_.get(), w);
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
        float cx = l.x - 11, cy = y + 11;
        if (item.first) {
            bool folded = item.flags & kCollapsed;
            if (folded) {
                brush_->SetColor(D2D1::ColorF(0xD3D8DE));
                target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 7, 7), brush_.get());
            }
            drawArrow(cx - 13, cy, folded);
        }
        brush_->SetColor(D2D1::ColorF(0x5B626B));
        target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.8f, 2.8f), brush_.get());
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
    si.nPage = UINT(std::max(1.f, (bottom() - top()) / 25));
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
    float h = 20, in = blocks_ ? 0 : caretInRow(&h), space = bottom() - top();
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
    wstring name = path_.empty() ? L"Untitled" : path_.filename().wstring();
    wstring title = (modified() ? L"\x25CF " : L"") + name + L" - Willow Tree";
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
        case kNew: {
            wchar_t exe[MAX_PATH];
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            ShellExecuteW(hwnd_, nullptr, exe, nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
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
            CheckMenuItem(GetMenu(hwnd_), kSidebar, side_ ? MF_CHECKED : MF_UNCHECKED);
            changed(false);
            break;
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
        if (vk == VK_RIGHT && !shift) return command(kZoomIn), true;
        if (vk == VK_LEFT && !shift) return command(kZoomOut), true;
        if (vk == VK_UP && shift) return command(kFoldAll), true;
        if (vk == VK_DOWN && shift) return command(kUnfoldAll), true;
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
            case VK_RETURN: return command(kDone), true;
            case VK_UP: return command(shift ? kUp : kFold), true;
            case VK_DOWN: return command(shift ? kDown : kUnfold), true;
        }
        // The brackets sit on different keys on different keyboards, so ask for the character.
        UINT c = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_CHAR) & 0x7FFF;
        if (c == ']') return command(kZoomIn), true;
        if (c == '[') return command(kZoomOut), true;
    }
    if (vk == VK_F3) return command(shift ? kFindPrevious : kFindNext), true;
    if (vk == VK_F9) return command(kSidebar), true;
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
    if (!below && !l.header && x < l.x - 2 && hit.y < 24) {
        if (x > l.x - 19) {
            load(id, false, 0);
            return command(kZoomIn);
        }
        if (x > l.x - 34 && ed_.outline()[id].first) {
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

void Window::mouseMove(float x, float y) {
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

void Window::openFile(const std::filesystem::path& path) {
    ReadResult r;
    SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32514)));
    string error = loadFile(path, r);
    if (!error.empty()) return fail(L"The file could not be opened.", error);
    wstring extension = path.extension().wstring();
    for (auto& c : extension) c = wchar_t(std::towlower(c));
    bool own = extension == L".willow";
    uint32_t count = r.outline.count();
    dirty_ = false;
    looks_.clear();
    sideOpen_.clear();
    sideTop_ = 0, sideZoom_ = 0;
    version_++;
    ed_.open(std::move(r.outline));
    if (!own) ed_.markUnsaved();
    path_ = own ? path : std::filesystem::path();
    notices_ = std::move(r.notices);
    bar_.clear();
    if (!notices_.empty())
        bar_ = std::to_wstring(count) + L" items read. " + std::to_wstring(notices_.size()) +
               (notices_.size() == 1 ? L" thing was" : L" things were") + L" unfamiliar or had to be repaired. Click here for details.";
    topRow_ = 0, topOffset_ = 0;
    loadEnd(ed_.cursor());
    changed();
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
    if (askPath(false, L"Outlines\0*.willow;*.opml;*.xml\0All files\0*.*\0", nullptr, path)) openFile(path);
}

bool Window::save(bool askName) {
    commit();
    std::filesystem::path path = path_;
    if ((askName || path.empty()) && !askPath(true, L"Willow Tree outline\0*.willow\0", L"willow", path)) return false;
    SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32514)));
    if (ed_.outline().title.empty()) ed_.outline().title = narrow(path.stem().wstring());
    string error = saveFile(ed_.outline(), path, Format::Willow);
    if (!error.empty()) return fail(L"The file could not be saved. Your outline is still here, unsaved.", error), false;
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
            if (key(wp)) return 0;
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
                case SB_LINEUP: scrollBy(-40); break;
                case SB_LINEDOWN: scrollBy(40); break;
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
                scrollBy(turned * 25);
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
            if (mayDiscard()) DestroyWindow(hwnd_);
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
