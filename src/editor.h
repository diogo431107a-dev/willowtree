// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
//
// Everything that can be done to an outline, without any window: the visible
// rows, editing with undo, folding, zooming, finding and pasting.
// Positions inside text are UTF-8 byte offsets.
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "outline.h"

namespace willow {

class Editor {
public:
    Editor();
    void open(Outline o);  // takes over the outline and its fold, zoom and cursor

    const Outline& outline() const { return o_; }
    Outline& outline() { return o_; }

    // The rows on show, top to bottom. When zoomed, the first is the zoomed item.
    const std::vector<ItemId>& rows() const { return rows_; }
    size_t rowOf(ItemId id) const;  // rows().size() if it is not on show
    int depthOf(ItemId id) const;   // 0 for the outermost rows
    ItemId zoom() const { return o_.zoom; }
    uint64_t shape() const { return shape_; }  // changes whenever items appear, move or go

    ItemId cursor() const { return o_.cursor; }
    void setCursor(ItemId id) { o_.cursor = id; }

    bool modified() const { return at_ != savedAt_; }
    void markSaved() { savedAt_ = at_; }
    void markUnsaved() { savedAt_ = SIZE_MAX; }  // for an import, which has no file yet

    void setText(ItemId id, std::string_view text);
    void setNote(ItemId id, std::string_view note);

    // Enter. Returns the item to go to.
    ItemId split(ItemId id, size_t at);
    // Joins an item to the row above. Returns where the two texts met, or npos if it can't.
    size_t joinUp(ItemId id);

    // These act on the siblings from `first` to `last`. They return false if there is nothing to do.
    bool indent(ItemId first, ItemId last);
    bool outdent(ItemId first, ItemId last);
    bool moveUp(ItemId first, ItemId last);
    bool moveDown(ItemId first, ItemId last);
    bool remove(ItemId first, ItemId last);
    bool duplicate(ItemId first, ItemId last);  // right below, with everything under them
    void toggleComplete(ItemId first, ItemId last);

    void setFolded(ItemId id, bool folded);
    void setAllFolded(bool folded);
    void zoomTo(ItemId id);    // 0 shows everything
    void reveal(ItemId id);    // unfolds and zooms out until it is on show

    // Pastes a whole outline after an item, or in its place if it is empty. Returns the last new item.
    ItemId paste(ItemId after, const Outline& from);

    bool canUndo() const { return at_ > 0; }
    bool canRedo() const { return at_ < steps_.size(); }
    bool undo();
    bool redo();

    // The next item holding all the words, after `from` or before it, going round at the end.
    // Ignores case and accents. 0 if there is none.
    ItemId find(std::string_view words, ItemId from, bool backwards = false) const;

    std::string asText(ItemId first, ItemId last) const;

private:
    static constexpr ItemId kDetached = UINT32_MAX;
    struct Change {
        enum Type : uint8_t { Text, Note, Flags, Place } type;
        ItemId id;
        std::string_view oldText, newText;
        uint32_t oldA = 0, oldB = 0, newA = 0, newB = 0;  // flags, or parent and previous sibling
    };
    struct Step {
        std::vector<Change> changes;
        ItemId cursorBefore = 0, cursorAfter = 0;
    };

    Outline o_;
    std::vector<ItemId> rows_;
    mutable size_t rowHint_ = 0;
    bool rowsStale_ = false;
    uint64_t shape_ = 0;
    std::vector<Step> steps_;
    size_t at_ = 0, savedAt_ = 0;

    void begin();
    void end(ItemId cursor);
    void record(Change c);
    void place(ItemId id, ItemId parent, ItemId prev);
    void applyPlace(ItemId id, ItemId parent, ItemId prev);
    void apply(const Change& c, bool forward);
    bool onShow(ItemId id) const;
    bool attached(ItemId id) const;
    void visibleUnder(ItemId id, std::vector<ItemId>& out) const;
    void rebuildRows();
    void touch(ItemId id);
    bool isHeader(ItemId id) const { return id == 0 || id == o_.zoom; }
};

// Lower case without accents, for comparing.
std::string searchKey(std::string_view s);

// Builds an outline from pasted text: OPML if it looks like it, otherwise one
// item per line with the indentation as levels.
Outline outlineFromPaste(std::string_view text);

uint32_t minutesNow();

}  // namespace willow
