// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// The outline in memory: a tree of items plus the text they point to.
#pragma once
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace willow {

using ItemId = uint32_t;  // 0 is the invisible root; it is also used for "none"

// Text never moves once added, so an item (or an undo step) can keep pointing at it.
class TextPool {
public:
    std::string_view add(std::string_view s);

private:
    std::vector<std::unique_ptr<char[]>> blocks_;
    char* at_ = nullptr;
    size_t left_ = 0;
};

enum ItemFlags : uint32_t { kComplete = 1, kCollapsed = 2 };

struct Item {
    const char* textPtr = "";
    uint32_t textLen = 0;
    ItemId parent = 0, first = 0, last = 0, prev = 0, next = 0;
    uint32_t extra = 0;    // index into the extras; 0 means no note and no kept attributes
    uint32_t created = 0;  // minutes since 1970, UTC; 0 means unknown
    uint32_t changed = 0;
    uint32_t flags = 0;

    std::string_view text() const { return {textPtr, textLen}; }
};

struct Extra {
    std::string_view note;
    std::string_view attrs;  // unknown attributes, ready to write:  name="value" name="value"
};

class Outline {
public:
    Outline();
    Outline(Outline&&) = default;
    Outline& operator=(Outline&&) = default;

    std::string title;
    std::string headExtra;  // unknown <head> elements, ready to write, one per line
    std::string rootAttrs;  // extra attributes of <opml>, mostly namespaces, ready to write
    ItemId cursor = 0;      // last position; 0 means none
    ItemId zoom = 0;

    Item& operator[](ItemId id) { return blocks_[id >> kShift][id & kMask]; }
    const Item& operator[](ItemId id) const { return blocks_[id >> kShift][id & kMask]; }

    uint32_t count() const { return used_ - 1; }

    ItemId create();                                     // not in the tree yet
    void link(ItemId id, ItemId parent, ItemId prev);    // prev 0: as the first child
    void unlink(ItemId id);                              // takes its children along
    ItemId append(ItemId parent);                        // create and link as the last child
    void setText(ItemId id, std::string_view text);  // any input; stored as one clean line
    void setNote(ItemId id, std::string_view note);  // any input; lines separated by \n
    void setAttrs(ItemId id, std::string_view attrs);
    // For undo: point back at text that is already stored here.
    void restoreText(ItemId id, std::string_view stored);
    void restoreNote(ItemId id, std::string_view stored);
    std::string_view note(ItemId id) const { return extras_[(*this)[id].extra].note; }
    std::string_view attrs(ItemId id) const { return extras_[(*this)[id].extra].attrs; }

    // The item after this one in reading order, staying inside `top`. 0 at the end.
    ItemId following(ItemId id, ItemId top = 0) const;

private:
    // Items live in fixed blocks, so adding one never copies the others.
    static constexpr uint32_t kShift = 12, kMask = (1u << kShift) - 1;
    std::vector<std::unique_ptr<Item[]>> blocks_;
    uint32_t used_ = 0;
    std::vector<Extra> extras_;
    TextPool pool_;

    Extra& extraOf(ItemId id);
};

// Returns UTF-8 holding only characters that XML allows. Bytes that are not
// UTF-8 are read as Windows-1252. `repaired` counts what had to be changed.
std::string cleanUtf8(std::string_view s, size_t* repaired = nullptr);
bool isCleanUtf8(std::string_view s);

}  // namespace willow
