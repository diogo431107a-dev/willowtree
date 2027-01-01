// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// Reading and writing .willow files, and importing and exporting OPML.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "outline.h"

namespace willow {

// One thing the reader did not recognise or had to repair.
struct Notice {
    std::string what;
    uint64_t count = 0;
    uint64_t line = 0;  // where it was first seen; 0 if that means nothing
};

struct ReadResult {
    Outline outline;
    std::vector<Notice> notices;
};

// Reads .willow, OPML or any other XML. It never refuses: whatever can be read
// becomes items, and everything else is listed in the notices.
ReadResult readOutline(std::string data);

enum class Format {
    Willow,  // everything, including folds, dates and the last position
    Opml,    // for Yggdrasil and other programs: no local state
};

using Sink = std::function<bool(const char*, size_t)>;

// Writes the whole outline, or only the siblings from `top` to `last` with what is under them.
bool writeOutline(const Outline& o, Format format, const Sink& sink, ItemId top = 0, ItemId last = 0);
std::string outlineToString(const Outline& o, Format format, ItemId top = 0, ItemId last = 0);

// Both return an empty string on success, or what went wrong.
std::string loadFile(const std::filesystem::path& path, ReadResult& result);
// Writes a temporary file beside the target, then puts it in the target's place.
std::string saveFile(const Outline& o, const std::filesystem::path& path, Format format);

// Dates are minutes since 1970, UTC. 0 means unknown or unreadable.
uint32_t parseDate(std::string_view s);
std::string formatDate(uint32_t minutes);

}  // namespace willow
