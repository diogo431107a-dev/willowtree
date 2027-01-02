// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// Drives the real window with real key presses and mouse clicks, then reads the
// saved file. It takes over the keyboard for about a minute.
//   window_test willow.exe folder-for-files-and-pictures
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "../src/willow_file.h"

using namespace willow;
namespace fs = std::filesystem;
using std::string;

static int checks = 0, failures = 0;
static fs::path exe, dir, file;
static PROCESS_INFORMATION app{};
static HWND window = nullptr;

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

static void expect(const char* what, const string& got, const string& want) {
    checks++;
    if (got == want) return;
    failures++;
    std::printf("FAILED %s\n  got:\n%s\n  want:\n%s\n", what, got.c_str(), want.c_str());
}

static double ms() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t), QueryPerformanceFrequency(&f);
    return double(t.QuadPart) * 1000 / double(f.QuadPart);
}

static void settle() {
    // Until it answers at once: the first emoji, for one, takes a while to load its font.
    DWORD_PTR r;
    double from;
    do {
        Sleep(30);
        from = ms();
        SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_NORMAL, 60000, &r);
    } while (ms() - from > 3);
}

static double start(const fs::path& open) {
    double from = ms();
    std::wstring line = L"\"" + exe.wstring() + L"\" \"" + open.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &app)) std::puts("Could not start the program"), std::exit(1);
    window = nullptr;
    for (int i = 0; i < 6000 && !window; i++) {
        Sleep(5);
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"WillowTree", nullptr)) != nullptr;) {
            DWORD pid;
            GetWindowThreadProcessId(h, &pid);
            if (pid == app.dwProcessId && IsWindowVisible(h)) window = h;
        }
    }
    if (!window) std::puts("The window never appeared"), std::exit(1);
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    double took = ms() - from;
    SetForegroundWindow(window);
    settle();
    return took;
}

static void stop() {
    PostMessageW(window, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(app.hProcess, 5000) != WAIT_OBJECT_0) {
        failures++;
        std::puts("FAILED the program did not close");
        TerminateProcess(app.hProcess, 1);
    }
    CloseHandle(app.hProcess), CloseHandle(app.hThread);
}

enum { Ctrl = 1, Shift = 2, Alt = 4 };
static void key(WORD vk, int with = 0) {
    std::vector<INPUT> in;
    auto add = [&](WORD k, bool up) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = k;
        i.ki.wScan = WORD(MapVirtualKeyW(k, MAPVK_VK_TO_VSC));
        bool extended = (k >= VK_PRIOR && k <= VK_DOWN) || k == VK_DELETE;
        i.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
        in.push_back(i);
    };
    if (with & Ctrl) add(VK_CONTROL, false);
    if (with & Shift) add(VK_SHIFT, false);
    if (with & Alt) add(VK_MENU, false);
    add(vk, false), add(vk, true);
    if (with & Alt) add(VK_MENU, true);
    if (with & Shift) add(VK_SHIFT, true);
    if (with & Ctrl) add(VK_CONTROL, true);
    SendInput(UINT(in.size()), in.data(), sizeof(INPUT));
    settle();
}

static void type(const wchar_t* s) {
    for (; *s; s++) {
        INPUT in[2]{};
        for (auto& i : in) i.type = INPUT_KEYBOARD, i.ki.wScan = *s, i.ki.dwFlags = KEYEVENTF_UNICODE;
        in[1].ki.dwFlags |= KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
    }
    settle();
}

static void click(int x, int y) {  // in units of 1/96 inch inside the window
    HDC dc = GetDC(window);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(window, dc);
    POINT p{x * dpi / 96, y * dpi / 96};
    ClientToScreen(window, &p);
    SetCursorPos(p.x, p.y);
    INPUT in[2]{};
    in[0].type = in[1].type = INPUT_MOUSE;
    in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, in, sizeof(INPUT));
    settle();
}

static void picture(const char* name) {
    RECT r;
    GetWindowRect(window, &r);
    int w = r.right - r.left, h = r.bottom - r.top;
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(dc, bitmap);
    BitBlt(dc, 0, 0, w, h, screen, r.left, r.top, SRCCOPY);
    GdiFlush();
    BITMAPFILEHEADER head{0x4D42, DWORD(54 + w * h * 4), 0, 0, 54};
    std::ofstream f(dir / (string(name) + ".bmp"), std::ios::binary);
    f.write(reinterpret_cast<char*>(&head), sizeof head);
    f.write(reinterpret_cast<char*>(&bi.bmiHeader), sizeof bi.bmiHeader);
    f.write(static_cast<char*>(bits), std::streamsize(w) * h * 4);
    DeleteObject(bitmap), DeleteDC(dc), ReleaseDC(nullptr, screen);
}

static string title() {
    wchar_t w[300];
    GetWindowTextW(window, w, 300);
    string s;
    for (wchar_t* p = w; *p; p++) s += *p < 128 ? char(*p) : '?';
    string folder = dir.string() + "\\";  // the title shows the whole path
    if (size_t at = s.find(folder); at != string::npos) s.erase(at, folder.size());
    return s;
}

static string saved() {
    key('S', Ctrl);
    expect("title after saving", title(), "test.willow - Willow Tree");
    ReadResult r;
    loadFile(file, r);
    return show(r.outline);
}

static void write(const fs::path& path, const string& body) {
    std::ofstream(path, std::ios::binary) << "<opml version=\"2.0\"><body>" + body + "</body></opml>";
}

static string clipboard() {
    string s;
    if (!OpenClipboard(nullptr)) return s;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        for (auto p = static_cast<const wchar_t*>(GlobalLock(h)); *p; p++)
            if (*p != '\r') s += *p < 128 ? char(*p) : '*';
        GlobalUnlock(h);
    }
    CloseClipboard();
    return s;
}

static void editing() {
    write(file, "<outline text=\"a\"><outline text=\"b\"/></outline><outline text=\"c\"/>");
    std::printf("Small file: on screen after %.0f ms\n", start(file));

    key(VK_END);
    type(L"\u00E7\u00E3o \U0001F600");
    expect("title while typing", title(), "*test.willow - Willow Tree");
    expect("typing", saved(), "a\xC3\xA7\xC3\xA3o \xF0\x9F\x98\x80\n-b\nc\n");
    key(VK_BACK), key(VK_BACK);  // the emoji goes in one piece
    expect("backspace", saved(), "a\xC3\xA7\xC3\xA3o\n-b\nc\n");

    key(VK_DOWN), key(VK_END), key(VK_RETURN);
    type(L"new one");
    key(VK_TAB);
    key(VK_RETURN, Shift);
    type(L"first");
    key(VK_RETURN);
    type(L"second");
    key(VK_RETURN, Shift);
    expect("Enter, Tab and a note", saved(), "a\xC3\xA7\xC3\xA3o\n-b\n--new one|first\nsecond\nc\n");

    key(VK_LEFT, Ctrl);  // before "one"
    key(VK_RETURN);
    expect("split", saved(), "a\xC3\xA7\xC3\xA3o\n-b\n--new |first\nsecond\n--one\nc\n");
    key(VK_BACK);
    expect("join", saved(), "a\xC3\xA7\xC3\xA3o\n-b\n--new one|first\nsecond\nc\n");
    key('Z', Ctrl), key('Z', Ctrl);
    expect("undo twice", saved(), "a\xC3\xA7\xC3\xA3o\n-b\n--new one|first\nsecond\nc\n");
    key('Y', Ctrl);
    expect("redo", saved(), "a\xC3\xA7\xC3\xA3o\n-b\n--new |first\nsecond\n--one\nc\n");
    key('Z', Ctrl);

    key(VK_TAB, Shift);
    key(VK_RETURN, Ctrl);
    key(VK_UP, Ctrl | Shift);
    expect("outdent, complete, move up", saved(), "a\xC3\xA7\xC3\xA3o\n-new one|first\nsecond [done]\n-b\nc\n");

    key(VK_HOME, Ctrl);
    key(VK_UP, Ctrl);
    expect("fold", saved(), "a\xC3\xA7\xC3\xA3o [folded]\n-new one|first\nsecond [done]\n-b\nc\n");
    key(VK_DOWN, Ctrl);
    click(256 + 22, 11);
    expect("fold with the mouse", saved(), "a\xC3\xA7\xC3\xA3o [folded]\n-new one|first\nsecond [done]\n-b\nc\n");
    click(256 + 22, 11);

    key(VK_END, Ctrl);  // "c"
    key(VK_ESCAPE), key(VK_UP, Shift);
    picture("items-selected");
    key('C', Ctrl);
    expect("copied text", clipboard(), "a**o\n\tnew one\n\t\tfirst\n\t\tsecond\n\tb\nc\n");
    key('V', Ctrl);
    string twice = "a\xC3\xA7\xC3\xA3o\n-new one|first\nsecond [done]\n-b\nc\n";
    expect("paste items", saved(), twice + twice);
    key(VK_ESCAPE), key(VK_UP, Shift), key(VK_DELETE);
    expect("delete items", saved(), twice);
    key('C', Ctrl | Shift);
    checks++;
    if (clipboard().find("<outline text=\"c\"/>") == string::npos) failures++, std::printf("FAILED copy as OPML: %s\n", clipboard().c_str());

    key(VK_HOME, Ctrl);
    key(VK_DOWN), key(VK_DOWN), key(VK_DOWN), key(VK_DOWN);  // through the two lines of the note, to "b"
    type(L"x");
    expect("down through a note", saved(), "a\xC3\xA7\xC3\xA3o\n-new one|first\nsecond [done]\n-xb\nc\n");
    key(WORD(VkKeyScanW(L']') & 0xFF), Ctrl);
    key(VK_END), key(VK_RETURN);
    type(L"inside");
    picture("zoomed");
    key(WORD(VkKeyScanW(L'[') & 0xFF), Ctrl);
    expect("zoom, write, zoom out", saved(), "a\xC3\xA7\xC3\xA3o\n-new one|first\nsecond [done]\n-xb\n--inside\nc\n");

    key('F', Ctrl);
    type(L"ACAO");
    key(VK_RETURN), key(VK_ESCAPE), key(VK_END);
    type(L"!");
    expect("find", saved(), "a\xC3\xA7\xC3\xA3o!\n-new one|first\nsecond [done]\n-xb\n--inside\nc\n");
    stop();

    int files = 0;
    for (auto& e : fs::directory_iterator(dir)) files += e.path().extension() != ".bmp";
    expect("files left behind", std::to_string(files - 1), "0");
}

static void sidebar() {
    write(file, "<outline text=\"a\"><outline text=\"b\"><outline text=\"d\"/></outline></outline><outline text=\"c\"/>");
    start(file);
    click(19, 50);  // the arrow of "a"
    click(60, 78);  // "b", now below it
    type(L"!");
    key(VK_RETURN);
    type(L"inside");
    expect("zoom from the sidebar", saved(), "a\n-b!\n--inside\n--d\nc\n");
    picture("sidebar");
    click(60, 106);  // "c"; "b" stays closed, so the new item did not move it
    type(L"!");
    expect("the sidebar follows", saved(), "a\n-b!\n--inside\n--d\nc!\n");
    click(60, 22);  // Home
    type(L"!");
    expect("Home", saved(), "a!\n-b!\n--inside\n--d\nc!\n");
    key(VK_F9);
    click(22, 11);  // without the sidebar, this is the arrow of "a" in the outline
    expect("hiding the sidebar", saved(), "a! [folded]\n-b!\n--inside\n--d\nc!\n");
    key(VK_F9);
    stop();
}

static string place() {
    RECT r;
    GetWindowRect(window, &r);
    return std::to_string(r.left) + "," + std::to_string(r.top) + " " + std::to_string(r.right - r.left) + "x" + std::to_string(r.bottom - r.top);
}

static void mouse(DWORD flags, int x, int y) {
    POINT p{x, y};
    ClientToScreen(window, &p);
    SetCursorPos(p.x, p.y);
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi.dwFlags = flags;
    if (flags) SendInput(1, &i, sizeof i);
    settle();
}

// Entries of a menu as it stands when it opens: a minus in front of those greyed out.
static string menu(int which) {
    HMENU m = GetSubMenu(GetMenu(window), which);
    SendMessageW(window, WM_INITMENUPOPUP, WPARAM(m), which);
    string s;
    for (int i = 0; i < GetMenuItemCount(m); i++) {
        wchar_t w[300]{};
        GetMenuStringW(m, UINT(i), w, 300, MF_BYPOSITION);
        if (!*w) continue;
        if (GetMenuState(m, UINT(i), MF_BYPOSITION) & MF_GRAYED) s += '-';
        for (wchar_t* p = w; *p && *p != '\t'; p++) s += char(*p);
        s += ';';
    }
    return s;
}

static void settings() {
    write(file, "<outline text=\"a\"><outline text=\"b\"/></outline>");
    start(file);
    SetWindowPos(window, nullptr, 40, 30, 700, 500, SWP_NOZORDER);
    string first = place();
    PROCESS_INFORMATION app1 = app;
    stop();
    start(file);
    expect("the window comes back to its place", place(), first);
    HWND window1 = window;
    app1 = app;
    start(file);
    RECT a, b;
    GetWindowRect(window1, &a), GetWindowRect(window, &b);
    expect("a second window is shifted", b.left > a.left && b.top > a.top && b.right - b.left == 700 ? "shifted" : place(), "shifted");
    picture("two-windows");
    stop();  // never moved, so its place is not kept
    window = window1, app = app1;
    SetForegroundWindow(window);
    ShowWindow(window, SW_MAXIMIZE);
    settle();
    stop();
    start(file);
    expect("maximized comes back", IsZoomed(window) ? "maximized" : "normal", "maximized");
    ShowWindow(window, SW_RESTORE);
    settle();
    expect("and restores to the same place", place(), first);

    mouse(MOUSEEVENTF_LEFTDOWN, 256, 300), mouse(0, 230, 300), mouse(0, 200, 300), mouse(MOUSEEVENTF_LEFTUP, 200, 300);
    stop();
    start(file);
    click(200 + 22, 11);  // the arrow of "a", now further left
    expect("sidebar width is kept", saved(), "a [folded]\n-b\n");
    key(VK_F9);
    stop();
    start(file);
    click(22, 11);
    expect("hidden sidebar stays hidden", saved(), "a\n-b\n");
    key(VK_F9);

    expect("edit menu", menu(1).substr(0, 24), "-&Undo;-&Redo;-Cu&t;-&Co");
    type(L"x");
    expect("edit menu after typing", menu(1).substr(0, 23), "&Undo;-&Redo;-Cu&t;-&Co");
    key('S', Ctrl);
    fs::path other = dir / "other & more.willow";
    write(other, "<outline text=\"o\"/>");
    stop();
    start(other);
    string files = menu(0);
    checks++;
    size_t one = files.find("other && more.willow;"), two = files.find("test.willow;");
    if (one == string::npos || two == string::npos || one > two) failures++, std::printf("FAILED recent files: %s\n", files.c_str());
    SendMessageW(window, WM_COMMAND, 1001, 0);
    settle();
    expect("opening a recent file", title(), "test.willow - Willow Tree");
    stop();
    fs::remove(other);
}

static void fonts() {
    write(file, "<outline text=\"Art. 1\" _note=\"note\"><outline text=\"\u00e7\u00e3o\"/></outline><outline text=\"Art. 2\" collapsed=\"true\"><outline text=\"x\"/></outline>");
    start(file);
    key(VK_DOWN), key(VK_DOWN);
    key('A', Ctrl), key('U', Ctrl | Shift);
    expect("uppercase", saved(), "Art. 1|note\n-\u00c7\u00c3O\nArt. 2 [folded]\n-x\n");
    key('U', Ctrl);
    key(VK_HOME, Ctrl), key('D', Ctrl);
    expect("duplicate", saved(), "Art. 1|note\n-\u00e7\u00e3o\nArt. 1|note\n-\u00e7\u00e3o\nArt. 2 [folded]\n-x\n");
    key('Z', Ctrl);
    key('M', Alt), key('Z', Ctrl);
    expect("undo duplicate", saved(), "Art. 1|note\n-\u00e7\u00e3o\nArt. 2 [folded]\n-x\n");
    for (int i = 0; i < 6; i++) key(VK_OEM_PLUS, Ctrl);
    picture("larger");
    key('0', Ctrl);
    click(256 + 22, 11);
    expect("normal size again", saved(), "Art. 1|note [folded]\n-\u00e7\u00e3o\nArt. 2 [folded]\n-x\n");
    click(256 + 22, 11);

    PostMessageW(window, WM_COMMAND, 135, 0);  // Font...
    HWND dialog = nullptr;
    for (int i = 0; i < 100 && !dialog; i++) {
        Sleep(50);
        dialog = FindWindowW(L"#32770", nullptr);
        DWORD pid = 0;
        if (dialog) GetWindowThreadProcessId(dialog, &pid);
        if (pid != app.dwProcessId) dialog = nullptr;
    }
    checks++;
    if (!dialog) return failures++, std::puts("FAILED no Font dialog"), stop();
    Sleep(300);
    picture("font-dialog");
    SendDlgItemMessageW(dialog, 0x470, CB_SELECTSTRING, WPARAM(-1), LPARAM(L"Georgia"));
    SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(0x470, CBN_SELCHANGE), LPARAM(GetDlgItem(dialog, 0x470)));
    SendDlgItemMessageW(dialog, 0x472, WM_SETTEXT, 0, LPARAM(L"18"));
    SendMessageW(dialog, WM_COMMAND, IDOK, 0);
    settle();
    picture("georgia");
    stop();
    auto kept = [] {
        wchar_t key[200], name[100]{};
        GetEnvironmentVariableW(L"WILLOWTREE_KEY", key, 200);
        DWORD size = 0, n = sizeof name, m = sizeof size;
        RegGetValueW(HKEY_CURRENT_USER, key, L"Font", RRF_RT_REG_SZ, nullptr, name, &n);
        RegGetValueW(HKEY_CURRENT_USER, key, L"FontSize", RRF_RT_REG_DWORD, nullptr, &size, &m);
        string s;
        for (wchar_t* p = name; *p; p++) s += char(*p);
        return s + " " + std::to_string(size);
    };
    expect("font is kept", kept(), "Georgia 1800");

    wchar_t key[200];
    GetEnvironmentVariableW(L"WILLOWTREE_KEY", key, 200);
    RegSetKeyValueW(HKEY_CURRENT_USER, key, L"Font", REG_SZ, L"Segoe UI Light", 30);
    start(file);
    picture("light");
    stop();
    RegDeleteKeyValueW(HKEY_CURRENT_USER, key, L"Font");
}

// Plays the part of "Open with" in the registry, so only on GitHub's machines.
static void fileIcon() {
    if (!GetEnvironmentVariableW(L"GITHUB_ACTIONS", nullptr, 0)) return;
    const wchar_t* record = L"Software\\Classes\\willow_auto_file";
    std::wstring line = L"\"" + exe.wstring() + L"\" \"%1\"", want = exe.wstring() + L",-2";
    auto set = [](const std::wstring& key, const std::wstring& value) { RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, REG_SZ, value.c_str(), DWORD(value.size() * 2 + 2)); };
    set(std::wstring(record) + L"\\shell\\open\\command", line);
    set(L"Software\\Classes\\.willow", L"willow_auto_file");
    start(file);
    stop();
    wchar_t got[2000]{};
    DWORD n = sizeof got;
    RegGetValueW(HKEY_CURRENT_USER, (std::wstring(record) + L"\\DefaultIcon").c_str(), nullptr, RRF_RT_REG_SZ, nullptr, got, &n);
    expect("icon of .willow files", got == want ? "set" : "not set", "set");

    // What Explorer would show for the file, and for the program.
    std::ofstream f(dir / "icons.bmp", std::ios::binary);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), 160, -64, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(dc, bitmap);
    RECT all{0, 0, 160, 64};
    FillRect(dc, &all, HBRUSH(GetStockObject(WHITE_BRUSH)));
    int x = 8;
    for (const fs::path& path : {exe, file}) {
        for (UINT size : {SHGFI_LARGEICON, SHGFI_SMALLICON}) {
            SHFILEINFOW info{};
            SHGetFileInfoW(path.c_str(), 0, &info, sizeof info, SHGFI_ICON | size);
            DrawIconEx(dc, x, 16, info.hIcon, 0, 0, 0, nullptr, DI_NORMAL);
            x += 40;
        }
    }
    GdiFlush();
    BITMAPFILEHEADER head{0x4D42, 54 + 160 * 64 * 4, 0, 0, 54};
    f.write(reinterpret_cast<char*>(&head), sizeof head);
    f.write(reinterpret_cast<char*>(&bi.bmiHeader), sizeof bi.bmiHeader);
    f.write(static_cast<char*>(bits), 160 * 64 * 4);
    RegDeleteTreeW(HKEY_CURRENT_USER, record);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\.willow");
}

static void importing() {
    fs::path opml = dir / "law.opml";
    write(opml, "<outline text=\"Lei 10.406, C&#243;digo Civil\"><outline text=\"Art. 1&#186; Toda pessoa &#233; capaz de direitos e deveres na ordem civil.\" heading=\"2\"/>"
                "<outline text=\"Art. 2&#186; A personalidade civil da pessoa come&#231;a do nascimento com vida; mas a lei p&#245;e a salvo, desde a concep&#231;&#227;o, os direitos do nascituro.\" _note=\"A note under the article\"/>"
                "<outline text=\"Art. 3&#186;\" complete=\"true\"><outline text=\"I - (Revogado)\"/></outline></outline>"
                "<outline text=\"Alice in Wonderland\" collapsed=\"true\"><outline text=\"Down the Rabbit-Hole\"/></outline>");
    start(opml);
    expect("title of an import", title(), "*Untitled - Willow Tree");
    picture("import");
    PostMessageW(window, WM_CLOSE, 0, 0);  // asks about saving; answer No
    Sleep(500);
    if (HWND question = FindWindowW(L"#32770", L"Willow Tree")) SendMessageW(question, WM_COMMAND, IDNO, 0);
    else failures++, std::puts("FAILED no question about unsaved changes");
    WaitForSingleObject(app.hProcess, 5000);
    fs::remove(opml);
}

static void newFile() {
    write(file, "<outline text=\"old\"><outline text=\"under\"/></outline>");
    start(file);
    auto answer = [](int choice) {
        PostMessageW(window, WM_COMMAND, 100, 0);
        HWND question = nullptr;
        for (int i = 0; i < 100 && !question; i++) Sleep(20), question = FindWindowW(L"#32770", L"Willow Tree");
        if (question) SendMessageW(question, WM_COMMAND, WPARAM(choice), 0);
        else failures++, std::puts("FAILED New did not ask about unsaved changes");
        Sleep(200);
        settle();
    };
    auto onDisk = [] {
        ReadResult r;
        loadFile(file, r);
        return show(r.outline);
    };
    key(VK_END), type(L"er");
    answer(IDCANCEL);
    expect("New, cancelled", title(), "*test.willow - Willow Tree");
    answer(IDNO);
    expect("New without saving", title(), "Untitled - Willow Tree");
    expect("file left as it was", onDisk(), "old\n-under\n");
    stop();

    start(file);
    key(VK_END), type(L"er");
    answer(IDYES);
    expect("New after saving", title(), "Untitled - Willow Tree");
    expect("file saved first", onDisk(), "older\n-under\n");
    key('Z', Ctrl);
    expect("nothing to undo", title(), "Untitled - Willow Tree");
    type(L"fresh");
    expect("typing in the new outline", title(), "*Untitled - Willow Tree");
    expect("old file untouched", onDisk(), "older\n-under\n");
    answer(IDNO);
    key('N', Ctrl);  // nothing unsaved: no question
    expect("New with nothing unsaved", title(), "Untitled - Willow Tree");
    stop();
}

static void markdown() {
    fs::path md = dir / "notes.md";
    std::ofstream(md, std::ios::binary) << "# Willow notes\n\nA paragraph with **bold**, *italics*, ~~struck~~, `code` and [a link](https://example.com).\n\n"
        "> A quote with __bold__ in it\n\n```cpp\nint main() {\n    return 0;  // *not italics*\n}\n```\n\n## Lists\n\n- [x] done **bold**\n- [ ] not done\n  1. first\n  2. second\n\n"
        "## Table\n\n| Name | Value |\n| --- | --- |\n| one | 1 |\n\n---\n\nThe end.\n";
    start(md);
    expect("title of a Markdown import", title(), "*Untitled - Willow Tree");
    key(VK_END, Ctrl), key(VK_RETURN);
    type(L"# typed *here*");
    picture("markdown");
    SendMessageW(window, WM_COMMAND, 139, 0);  // colours off
    settle();
    picture("markdown-off");
    SendMessageW(window, WM_COMMAND, 139, 0);
    PostMessageW(window, WM_CLOSE, 0, 0);
    Sleep(500);
    if (HWND question = FindWindowW(L"#32770", L"Willow Tree")) SendMessageW(question, WM_COMMAND, IDNO, 0);
    WaitForSingleObject(app.hProcess, 5000);
    fs::remove(md);

    write(file, "<outline text=\"one two\"/>");
    start(file);
    key(VK_END), key(VK_LEFT, Ctrl | Shift), key('B', Ctrl);
    expect("bold", saved(), "one **two**\n");
    key('I', Ctrl);
    expect("bold and italic", saved(), "one **__two__**\n");
    key('I', Ctrl), key('B', Ctrl);
    expect("neither", saved(), "one two\n");
    key('K', Ctrl);
    type(L"http://a.b");
    expect("link", saved(), "one [two](http://a.b)\n");
    key('Z', Ctrl), key('Z', Ctrl);
    expect("undo the link", saved(), "one two\n");
    stop();
}

static void dates() {
    write(file, "<outline text=\"x\"/>");
    start(file);
    // What is on disk, with the time it should hold put in its place; a minute may pass in between.
    auto check = [](const char* what, const wchar_t* format, const string& before, const string& after) {
        string got = saved(), want;
        for (int back = 0; back < 2 && got != want; back++) {
            FILETIME f;
            SYSTEMTIME t;
            GetLocalTime(&t);
            SystemTimeToFileTime(&t, &f);
            ULARGE_INTEGER n{{f.dwLowDateTime, f.dwHighDateTime}};
            n.QuadPart -= back * 600000000ull;
            f.dwLowDateTime = n.LowPart, f.dwHighDateTime = n.HighPart;
            FileTimeToSystemTime(&f, &t);
            char d[32], h[32];
            std::snprintf(d, sizeof d, "%04d-%02d-%02d", t.wYear, t.wMonth, t.wDay);
            std::snprintf(h, sizeof h, "%02d:%02d", t.wHour, t.wMinute);
            want = before;
            for (const wchar_t* c = format; *c; c++) want += *c == L'd' ? string(d) : *c == L't' ? string(h) : string(1, char(*c));
            want += after;
        }
        expect(what, got, want);
    };
    key(VK_END), key(VK_F5);
    check("F5", L"d t", "x", "\n");
    key('Z', Ctrl);
    expect("undo F5", saved(), "x\n");
    key('A', Ctrl), key(VK_F5, Shift);
    check("Shift+F5 over a selection", L"d", "", "\n");
    key('Z', Ctrl);
    expect("undo Shift+F5", saved(), "x\n");
    key(VK_RETURN, Shift), key(VK_F5, Shift | Alt);
    type(L" ");
    key('E');  // would go to the menu if Alt had opened it
    check("Alt+Shift+F5 in a note", L"t", "x|", " e\n");
    key('Z', Ctrl), key('Z', Ctrl);
    expect("undo Alt+Shift+F5", saved(), "x\n");
    key(VK_END);
    for (WPARAM id : {143, 144, 145}) SendMessageW(window, WM_COMMAND, id, 0);
    check("from the menu", L"d tdt", "x", "\n");
    key(VK_ESCAPE), key(VK_F5);
    check("nothing while whole items are selected", L"d tdt", "x", "\n");
    stop();
}

static void large() {
    Outline o;
    ItemId law = 0, article = 0;
    for (unsigned i = 0; i < 1000000; i++) {
        ItemId id = o.append(i % 1000 == 0 ? 0 : i % 10 == 0 ? law : article ? article : law);
        if (i % 1000 == 0) law = id, article = 0;
        else if (i % 10 == 0) article = id;
        o.setText(id, "Art. " + std::to_string(i) + " " + string(i % 200, 'a') + " da lei");
    }
    saveFile(o, file, Format::Willow);
    std::printf("1 million items, %d MB: on screen after %.0f ms\n", int(fs::file_size(file) / 1000000), start(file));

    auto timed = [&](const char* what, auto action) {
        double worst = 0, sum = 0;
        for (int i = 0; i < 20; i++) {
            double from = ms();
            action(i);
            RedrawWindow(window, nullptr, nullptr, RDW_UPDATENOW);
            double took = ms() - from;
            worst = std::max(worst, took), sum += took;
        }
        std::printf("  %s: %.1f ms on average, %.1f ms at worst\n", what, sum / 20, worst);
    };
    timed("typing a character", [](int) { SendMessageW(window, WM_CHAR, 'x', 0); });
    timed("Enter", [](int) { SendMessageW(window, WM_KEYDOWN, VK_RETURN, 0); });
    timed("turning the wheel", [](int) { SendMessageW(window, WM_MOUSEWHEEL, WPARAM(MAKELONG(0, WORD(-360))), 0); });
    timed("End of the file and back", [](int i) { key(i % 2 ? VK_HOME : VK_END, Ctrl); });
    double from = ms();
    key('S', Ctrl);
    std::printf("  saving: %.0f ms\n", ms() - from);

    FILETIME a, b, k1, u1, k2, u2;
    GetProcessTimes(app.hProcess, &a, &b, &k1, &u1);
    Sleep(3000);
    GetProcessTimes(app.hProcess, &a, &b, &k2, &u2);
    auto total = [](FILETIME k, FILETIME u) { return (uint64_t(k.dwHighDateTime + u.dwHighDateTime) << 32) + k.dwLowDateTime + u.dwLowDateTime; };
    std::printf("  processor time while idle for 3 s: %.1f ms\n", double(total(k2, u2) - total(k1, u1)) / 10000);
    expect("idle", total(k2, u2) - total(k1, u1) <= 160000 ? "idle" : "busy", "idle");
    picture("large");
    stop();
    fs::remove(file);
}

int wmain(int argc, wchar_t** argv) {
    SetProcessDPIAware();
    if (argc != 3) return std::puts("window_test willow.exe folder"), 2;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    exe = fs::absolute(argv[1]), dir = fs::absolute(argv[2]);
    fs::create_directories(dir);
    file = dir / "test.willow";
    // Settings of its own, so the real ones are left alone.
    const wchar_t* testKey = L"Software\\Willow Tree test";
    RegDeleteTreeW(HKEY_CURRENT_USER, testKey);
    SetEnvironmentVariableW(L"WILLOWTREE_KEY", testKey);
    editing();
    sidebar();
    importing();
    newFile();
    markdown();
    dates();
    fonts();
    settings();
    fileIcon();
    large();
    RegDeleteTreeW(HKEY_CURRENT_USER, testKey);
    std::printf("%d window checks, %d failed\n", checks, failures);
    return failures != 0;
}
