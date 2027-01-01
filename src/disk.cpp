// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// The only code that touches the disk.
#include "willow_file.h"

#include <algorithm>

#include "markdown.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace willow {
namespace {

#ifdef _WIN32

std::string lastError() {
    DWORD code = GetLastError();
    wchar_t* wide = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, code, 0, reinterpret_cast<wchar_t*>(&wide), 0, nullptr);
    while (n && (wide[n - 1] == L'\n' || wide[n - 1] == L'\r' || wide[n - 1] == L' ')) n--;
    std::string s(size_t(n) * 3, 0);
    s.resize(n ? WideCharToMultiByte(CP_UTF8, 0, wide, int(n), s.data(), int(s.size()), nullptr, nullptr) : 0);
    LocalFree(wide);
    return s.empty() ? "Windows error " + std::to_string(code) : s;
}

class File {
public:
    File(const std::filesystem::path& path, bool write)
        : h_(CreateFileW(path.c_str(), write ? GENERIC_WRITE : GENERIC_READ, write ? 0 : FILE_SHARE_READ, nullptr,
                         write ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
                         nullptr)) {}
    ~File() { close(); }
    bool isOpen() const { return h_ != INVALID_HANDLE_VALUE; }
    bool size(uint64_t& n) {
        LARGE_INTEGER v;
        if (!GetFileSizeEx(h_, &v)) return false;
        n = uint64_t(v.QuadPart);
        return true;
    }
    // Returns the number of bytes read, or -1.
    int64_t read(char* p, size_t n) {
        DWORD got = 0;
        return ReadFile(h_, p, DWORD(n), &got, nullptr) ? int64_t(got) : -1;
    }
    bool write(const char* p, size_t n) {
        DWORD put = 0;
        return WriteFile(h_, p, DWORD(n), &put, nullptr) && put == n;
    }
    bool flush() { return FlushFileBuffers(h_); }
    bool close() {
        HANDLE h = h_;
        h_ = INVALID_HANDLE_VALUE;
        return h == INVALID_HANDLE_VALUE || CloseHandle(h);
    }

private:
    HANDLE h_;
};

bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to) {
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

#else  // Used only to run the tests away from Windows.

std::string lastError() { return std::strerror(errno); }

class File {
public:
    File(const std::filesystem::path& path, bool write)
        : fd_(write ? ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644) : ::open(path.c_str(), O_RDONLY)) {}
    ~File() { close(); }
    bool isOpen() const { return fd_ >= 0; }
    bool size(uint64_t& n) {
        struct stat st;
        if (fstat(fd_, &st)) return false;
        n = uint64_t(st.st_size);
        return true;
    }
    int64_t read(char* p, size_t n) { return ::read(fd_, p, n); }
    bool write(const char* p, size_t n) {
        while (n) {
            ssize_t put = ::write(fd_, p, n);
            if (put <= 0) return false;
            p += put, n -= size_t(put);
        }
        return true;
    }
    bool flush() { return fsync(fd_) == 0; }
    bool close() {
        int fd = fd_;
        fd_ = -1;
        return fd < 0 || ::close(fd) == 0;
    }

private:
    int fd_;
};

bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to) {
    return std::rename(from.c_str(), to.c_str()) == 0;
}

#endif

}  // namespace

static bool isMarkdown(const std::filesystem::path& path) {
    std::string plain;
    const std::filesystem::path extension = path.extension();
    for (auto c : extension.native()) plain += char(c >= 'A' && c <= 'Z' ? c + 32 : c);
    return plain == ".md" || plain == ".markdown" || plain == ".mdown" || plain == ".mkd";
}

std::string loadFile(const std::filesystem::path& path, ReadResult& result) {
    std::string data;
    {
        File f(path, false);
        uint64_t size = 0;
        if (!f.isOpen() || !f.size(size)) return lastError();
        data.resize(size_t(size));
        size_t at = 0;
        while (at < data.size()) {
            int64_t n = f.read(data.data() + at, std::min<size_t>(data.size() - at, 1 << 26));
            if (n < 0) return lastError();
            if (n == 0) break;
            at += size_t(n);
        }
        data.resize(at);
    }
    result = isMarkdown(path) ? readMarkdown(std::move(data)) : readOutline(std::move(data));
    return {};
}

std::string saveFile(const Outline& o, const std::filesystem::path& path, Format format) {
    std::filesystem::path temp = path;
    temp += ".tmp";
    std::string error;
    {
        File f(temp, true);
        if (!f.isOpen()) return lastError();
        bool ok = writeOutline(o, format, [&](const char* p, size_t n) { return f.write(p, n); });
        if (!ok || !f.flush() || !f.close()) error = lastError();
    }
    if (error.empty() && !replaceFile(temp, path)) error = lastError();
    if (!error.empty()) {
        std::error_code ignored;
        std::filesystem::remove(temp, ignored);
    }
    return error;
}

}  // namespace willow
