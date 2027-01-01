// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// Markdown: importing files, and finding what to colour in the text of an item.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "willow_file.h"

namespace willow {

// Headings and nested lists become the tree, paragraphs become items, and code and
// tables go into notes. Like readOutline, it never refuses anything.
ReadResult readMarkdown(std::string data);

enum class Style : uint8_t {
    Plain, Heading, Strong, Emphasis, StrongEmphasis, Struck, Link, Comment,
    Mark,   // the characters that do the marking
    Code,
    Block,  // a line of a code block or a table
};

struct Span {
    uint32_t at, length;  // in UTF-16 units, as Windows counts them
    Style style;
};

// What to colour in an item's text, or in its note, which can have whole blocks.
// As in Yggdrasil, __two underscores__ are italics; in other Markdown they are bold.
std::vector<Span> markdownSpans(std::string_view text, bool note);

}  // namespace willow
