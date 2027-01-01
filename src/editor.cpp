// Copyright (C) 2026 Diro
// Part of Willow Tree, free software under the GNU GPL, version 3 or later.
#include "editor.h"

#include <algorithm>
#include <chrono>
#include <unordered_map>

#include "willow_file.h"

namespace willow {

using std::string;
using std::string_view;

uint32_t minutesNow() {
    using namespace std::chrono;
    return uint32_t(duration_cast<minutes>(system_clock::now().time_since_epoch()).count());
}

Editor::Editor() { open(Outline()); }

void Editor::open(Outline o) {
    o_ = std::move(o);
    shape_++;
    steps_.clear();
    at_ = savedAt_ = 0;
    if (!o_[0].first) o_.append(0);  // there is always a line to type on
    if (!o_.cursor) o_.cursor = o_.zoom ? o_.zoom : o_[0].first;
    rebuildRows();
    if (!onShow(o_.cursor)) o_.cursor = rows_[0];
}

// ---- Rows -------------------------------------------------------------------

size_t Editor::rowOf(ItemId id) const {
    // Nearly always close to the last one asked for.
    size_t from = rowHint_ > 100 ? rowHint_ - 100 : 0, to = std::min(rows_.size(), rowHint_ + 100);
    for (size_t i = from; i < to; i++)
        if (rows_[i] == id) return rowHint_ = i;
    size_t i = size_t(std::find(rows_.begin(), rows_.end(), id) - rows_.begin());
    if (i < rows_.size()) rowHint_ = i;
    return i;
}

int Editor::depthOf(ItemId id) const {
    int depth = 0;
    for (; id != o_.zoom && o_[id].parent != o_.zoom; id = o_[id].parent) depth++;
    return depth;
}

bool Editor::onShow(ItemId id) const {
    if (id == o_.zoom) return id != 0;
    while (true) {
        ItemId up = o_[id].parent;
        if (up == o_.zoom) return o_[id].prev || o_[up].first == id;
        if (!up || (o_[up].flags & kCollapsed)) return false;
        id = up;
    }
}

bool Editor::attached(ItemId id) const {
    while (o_[id].parent) id = o_[id].parent;
    return o_[id].prev || o_[0].first == id;
}

void Editor::visibleUnder(ItemId id, std::vector<ItemId>& out) const {
    ItemId at = id;
    while (true) {
        out.push_back(at);
        if (o_[at].first && !(o_[at].flags & kCollapsed)) {
            at = o_[at].first;
            continue;
        }
        while (at != id && !o_[at].next) at = o_[at].parent;
        if (at == id) return;
        at = o_[at].next;
    }
}

void Editor::rebuildRows() {
    rows_.clear();
    if (o_.zoom) rows_.push_back(o_.zoom);  // shown open, even if it is folded in its own list
    for (ItemId id = o_[o_.zoom].first; id; id = o_[id].next) visibleUnder(id, rows_);
    rowsStale_ = false;
}

// ---- Changes and undo -------------------------------------------------------

void Editor::begin() {
    steps_.resize(at_);
    if (savedAt_ > at_) savedAt_ = SIZE_MAX;  // the saved state can't be reached any more
    steps_.emplace_back();
    steps_.back().cursorBefore = o_.cursor;
}

void Editor::end(ItemId cursor) {
    if (steps_.back().changes.empty()) {
        steps_.pop_back();
    } else {
        steps_.back().cursorAfter = cursor;
        at_ = steps_.size();
    }
    if (rowsStale_) rebuildRows();
    o_.cursor = cursor;
}

void Editor::record(Change c) {
    steps_.back().changes.push_back(c);
    apply(steps_.back().changes.back(), true);
}

void Editor::touch(ItemId id) { o_[id].changed = minutesNow(); }

void Editor::apply(const Change& c, bool forward) {
    switch (c.type) {
        case Change::Text: o_.restoreText(c.id, forward ? c.newText : c.oldText); break;
        case Change::Note: o_.restoreNote(c.id, forward ? c.newText : c.oldText); break;
        case Change::Flags: o_[c.id].flags = (o_[c.id].flags & kCollapsed) | (forward ? c.newA : c.oldA); break;
        case Change::Place: applyPlace(c.id, forward ? c.newA : c.oldA, forward ? c.newB : c.oldB); break;
    }
}

void Editor::place(ItemId id, ItemId parent, ItemId prev) {
    const Item& item = o_[id];
    Change c{Change::Place, id, {}, {}};
    bool inTree = item.parent || item.prev || o_[0].first == id;
    c.oldA = inTree ? item.parent : kDetached;
    c.oldB = item.prev;
    c.newA = parent;
    c.newB = prev;
    if (steps_.back().changes.size() > 16) rowsStale_ = true;  // one rebuild beats many small moves
    record(c);
}

void Editor::applyPlace(ItemId id, ItemId parent, ItemId prev) {
    shape_++;
    std::vector<ItemId> moving;
    bool inTree = o_[id].parent || o_[id].prev || o_[0].first == id;
    if (inTree) {
        if (!rowsStale_ && id != o_.zoom && onShow(id)) {
            visibleUnder(id, moving);
            size_t row = rowOf(id);
            rows_.erase(rows_.begin() + row, rows_.begin() + row + moving.size());
        }
        o_.unlink(id);
    }
    if (parent == kDetached) return;
    o_.link(id, parent, prev);
    // Where the zoomed item itself sits makes no difference to what is on show.
    if (rowsStale_ || id == o_.zoom || !onShow(id)) return;
    moving.clear();
    visibleUnder(id, moving);
    size_t row;
    if (prev) {
        std::vector<ItemId> before;
        visibleUnder(prev, before);
        row = rowOf(prev) + before.size();
    } else {
        row = parent ? rowOf(parent) + 1 : 0;
    }
    rows_.insert(rows_.begin() + row, moving.begin(), moving.end());
}

bool Editor::undo() {
    if (!at_) return false;
    Step& s = steps_[--at_];
    if (s.changes.size() > 16) rowsStale_ = true;
    for (size_t i = s.changes.size(); i-- > 0;) apply(s.changes[i], false);
    if (o_.zoom && !attached(o_.zoom)) o_.zoom = 0, rowsStale_ = true;
    if (rowsStale_) rebuildRows();
    reveal(s.cursorBefore);
    o_.cursor = s.cursorBefore;
    return true;
}

bool Editor::redo() {
    if (at_ == steps_.size()) return false;
    Step& s = steps_[at_++];
    if (s.changes.size() > 16) rowsStale_ = true;
    for (auto& c : s.changes) apply(c, true);
    if (o_.zoom && !attached(o_.zoom)) o_.zoom = 0, rowsStale_ = true;
    if (rowsStale_) rebuildRows();
    reveal(s.cursorAfter);
    o_.cursor = s.cursorAfter;
    return true;
}

// ---- Text -------------------------------------------------------------------

void Editor::setText(ItemId id, string_view text) {
    if (o_[id].text() == text) return;
    begin();
    Change c{Change::Text, id, o_[id].text(), {}};
    o_.setText(id, text);
    c.newText = o_[id].text();
    touch(id);
    record(c);
    end(id);
}

void Editor::setNote(ItemId id, string_view note) {
    if (o_.note(id) == note) return;
    begin();
    Change c{Change::Note, id, o_.note(id), {}};
    o_.setNote(id, note);
    c.newText = o_.note(id);
    touch(id);
    record(c);
    end(id);
}

ItemId Editor::split(ItemId id, size_t at) {
    begin();
    string text(o_[id].text());
    at = std::min(at, text.size());
    ItemId fresh = o_.create();
    o_[fresh].created = minutesNow();
    ItemId go = fresh;
    if (at == 0 && !text.empty() && !isHeader(id)) {
        place(fresh, o_[id].parent, o_[id].prev);  // an empty line above; stay on the text
        go = id;
    } else {
        if (at < text.size()) {
            Change cut{Change::Text, id, o_[id].text(), {}};
            o_.setText(id, string_view(text).substr(0, at));
            cut.newText = o_[id].text();
            touch(id);
            record(cut);
            o_.setText(fresh, string_view(text).substr(at));
        }
        bool inside = isHeader(id) || (o_[id].first && !(o_[id].flags & kCollapsed));
        if (inside) place(fresh, id, 0);
        else place(fresh, o_[id].parent, id);
    }
    end(go);
    return go;
}

size_t Editor::joinUp(ItemId id) {
    size_t row = rowOf(id);
    if (row == 0 || row >= rows_.size() || isHeader(id)) return string::npos;
    ItemId up = rows_[row - 1];
    setFolded(up, false);
    size_t met = o_[up].text().size();
    string note(o_.note(up)), noteBelow(o_.note(id));
    begin();
    if (o_[id].textLen) {
        Change c{Change::Text, up, o_[up].text(), {}};
        o_.setText(up, string(o_[up].text()) + string(o_[id].text()));
        c.newText = o_[up].text();
        touch(up);
        record(c);
    }
    if (!noteBelow.empty()) {
        Change c{Change::Note, up, o_.note(up), {}};
        o_.setNote(up, note.empty() ? noteBelow : note + '\n' + noteBelow);
        c.newText = o_.note(up);
        touch(up);
        record(c);
    }
    // The children follow their text: into the same place under a parent, or to the end elsewhere.
    ItemId prev = o_[id].parent == up ? id : o_[up].last;
    while (ItemId child = o_[id].first) {
        place(child, up, prev);
        prev = child;
    }
    place(id, kDetached, 0);
    end(up);
    return met;
}

// ---- Structure --------------------------------------------------------------

bool Editor::indent(ItemId first, ItemId last) {
    ItemId into = o_[first].prev;
    if (isHeader(first) || !into) return false;
    setFolded(into, false);
    begin();
    ItemId prev = o_[into].last;
    for (ItemId id = first, next; id; id = next) {
        next = id == last ? 0 : o_[id].next;
        place(id, into, prev);
        prev = id;
    }
    end(o_.cursor);
    return true;
}

bool Editor::outdent(ItemId first, ItemId last) {
    ItemId up = o_[first].parent;
    if (isHeader(first) || isHeader(up)) return false;
    begin();
    ItemId prev = up;
    for (ItemId id = first, next; id; id = next) {
        next = id == last ? 0 : o_[id].next;
        place(id, o_[up].parent, prev);
        prev = id;
    }
    end(o_.cursor);
    return true;
}

bool Editor::moveUp(ItemId first, ItemId last) {
    if (isHeader(first)) return false;
    ItemId up = o_[first].parent, before = o_[first].prev;
    if (!before && isHeader(up)) return false;
    begin();
    if (before) {
        place(before, up, last);  // moving the one neighbour is the same as moving the block
    } else {
        ItemId prev = o_[up].prev;
        for (ItemId id = first, next; id; id = next) {
            next = id == last ? 0 : o_[id].next;
            place(id, o_[up].parent, prev);
            prev = id;
        }
    }
    end(o_.cursor);
    return true;
}

bool Editor::moveDown(ItemId first, ItemId last) {
    if (isHeader(first)) return false;
    ItemId up = o_[first].parent, after = o_[last].next;
    if (!after) return outdent(first, last);
    begin();
    place(after, up, o_[first].prev);
    end(o_.cursor);
    return true;
}

bool Editor::duplicate(ItemId first, ItemId last) {
    if (isHeader(first)) return false;
    std::unordered_map<ItemId, ItemId> copies;
    std::vector<ItemId> tops;
    uint32_t now = minutesNow();
    for (ItemId top = first; top; top = top == last ? 0 : o_[top].next) {
        for (ItemId id = top; id; id = o_.following(id, top)) {
            ItemId copy = o_.create();
            o_.restoreText(copy, o_[id].text());  // both point at the same stored text
            if (o_[id].extra) {
                o_.restoreNote(copy, o_.note(id));
                o_.setAttrs(copy, o_.attrs(id));
            }
            o_[copy].flags = o_[id].flags;
            o_[copy].created = now;
            if (id == top) tops.push_back(copy);
            else o_.link(copy, copies[o_[id].parent], o_[copies[o_[id].parent]].last);
            if (o_[id].first) copies[id] = copy;
        }
    }
    ItemId parent = o_[first].parent, prev = last;
    begin();
    for (ItemId id : tops) {
        place(id, parent, prev);
        prev = id;
    }
    end(tops.front());
    return true;
}

bool Editor::remove(ItemId first, ItemId last) {
    if (isHeader(first)) return false;
    size_t row = rowOf(first);
    ItemId go = row ? rows_[row - 1] : 0;
    if (!go) go = o_[last].next;
    begin();
    for (ItemId id = first, next; id; id = next) {
        next = id == last ? 0 : o_[id].next;
        place(id, kDetached, 0);
    }
    if (!go) {
        go = o_.create();
        o_[go].created = minutesNow();
        place(go, 0, 0);
    }
    end(go);
    return true;
}

void Editor::toggleComplete(ItemId first, ItemId last) {
    bool all = true;
    for (ItemId id = first; id; id = id == last ? 0 : o_[id].next) all &= (o_[id].flags & kComplete) != 0;
    begin();
    for (ItemId id = first; id; id = id == last ? 0 : o_[id].next) {
        uint32_t was = o_[id].flags & kComplete, now = all ? 0u : uint32_t(kComplete);
        if (was == now) continue;
        Change c{Change::Flags, id, {}, {}};
        c.oldA = was;
        c.newA = now;
        touch(id);
        record(c);
    }
    end(o_.cursor);
}

// ---- Folding and zooming, which are not undone and don't count as changes ----

void Editor::setFolded(ItemId id, bool folded) {
    if (!o_[id].first) o_[id].flags &= ~kCollapsed;
    if (!o_[id].first || id == o_.zoom || ((o_[id].flags & kCollapsed) != 0) == folded) return;
    size_t row = onShow(id) ? rowOf(id) : rows_.size();
    std::vector<ItemId> under;
    o_[id].flags &= ~kCollapsed;
    if (row < rows_.size()) visibleUnder(id, under);
    if (folded) o_[id].flags |= kCollapsed;
    if (row == rows_.size()) return;
    if (folded) {
        // The cursor must not stay on a row that goes away.
        size_t at = rowOf(o_.cursor);
        if (at > row && at < row + under.size()) o_.cursor = id;
        rows_.erase(rows_.begin() + row + 1, rows_.begin() + row + under.size());
    } else {
        rows_.insert(rows_.begin() + row + 1, under.begin() + 1, under.end());
    }
}

void Editor::setAllFolded(bool folded) {
    for (ItemId id = o_[o_.zoom].first; id; id = o_.following(id, o_.zoom))
        if (o_[id].first) o_[id].flags = (o_[id].flags & ~kCollapsed) | (folded ? uint32_t(kCollapsed) : 0u);
    rebuildRows();
    while (!onShow(o_.cursor)) o_.cursor = o_[o_.cursor].parent;
}

void Editor::zoomTo(ItemId id) {
    if (id == o_.zoom) return;
    ItemId from = o_.zoom;
    o_.zoom = id;
    rebuildRows();
    if (id) o_.cursor = id;
    else reveal(o_.cursor = from);
}

void Editor::reveal(ItemId id) {
    if (!id || onShow(id)) return;
    bool inside = id == o_.zoom;
    for (ItemId up = o_[id].parent; up; up = o_[up].parent) inside |= up == o_.zoom;
    bool rebuild = false;
    if (!inside) o_.zoom = 0, rebuild = true;
    for (ItemId up = o_[id].parent; up && up != o_.zoom; up = o_[up].parent)
        if (o_[up].flags & kCollapsed) o_[up].flags &= ~kCollapsed, rebuild = true;
    if (rebuild) rebuildRows();
}

// ---- Finding, copying and pasting ---------------------------------------------

string searchKey(string_view s) {
    // U+00C0 to U+00FF without accents; 0 keeps the character.
    static const char plain[65] = "aaaaaa\0ceeeeiiii\0nooooo\0\0uuuuy\0\0aaaaaa\0ceeeeiiii\0nooooo\0\0uuuuy\0y";
    string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'A' && c <= 'Z') {
            out += char(c + 32);
        } else if (c == 0xC3 && i + 1 < s.size()) {
            unsigned char d = (unsigned char)s[++i];
            if (char p = plain[d & 63]) {
                out += p;
            } else {
                out += char(c);
                out += char(d >= 0x80 && d < 0x9F && d != 0x97 ? d + 32 : d);  // Æ to æ, Ø to ø
            }
        } else if (c == 0xCC && i + 1 < s.size()) {
            i++;  // an accent stored on its own
        } else if (c == 0xCD && i + 1 < s.size() && (unsigned char)s[i + 1] < 0xB0) {
            i++;
        } else {
            out += char(c);
        }
    }
    return out;
}

ItemId Editor::find(string_view words, ItemId from, bool backwards) const {
    std::vector<string> wanted;
    string key = searchKey(words);
    for (size_t i = 0; i < key.size();) {
        size_t space = std::min(key.find(' ', i), key.size());
        if (space > i) wanted.push_back(key.substr(i, space - i));
        i = space + 1;
    }
    if (wanted.empty()) return 0;
    auto matches = [&](ItemId id) {
        string text = searchKey(o_[id].text());
        if (o_[id].extra) text += '\n' + searchKey(o_.note(id));
        return std::all_of(wanted.begin(), wanted.end(), [&](auto& w) { return text.find(w) != string::npos; });
    };
    // Going round once visits every item, `from` itself last.
    auto next = [&](ItemId id) {
        if (!backwards) {
            ItemId n = o_.following(id);
            return n ? n : o_[0].first;
        }
        if (ItemId n = id ? o_[id].prev : 0) {
            while (o_[n].last) n = o_[n].last;
            return n;
        }
        ItemId n = o_[id].parent;
        while (!n && o_[n].last) {  // from the very top to the very end
            n = o_[n].last;
            while (o_[n].last) n = o_[n].last;
        }
        return n;
    };
    ItemId start = from ? from : o_[0].first;
    for (ItemId id = next(start);; id = next(id)) {
        if (matches(id)) return id;
        if (id == start) return 0;
    }
}

string Editor::asText(ItemId first, ItemId last) const {
    string out;
    for (ItemId top = first; top; top = top == last ? 0 : o_[top].next) {
        int depth = 0;
        for (ItemId id = top; id;) {
            out.append(depth, '\t').append(o_[id].text()) += '\n';
            string_view note = o_.note(id);
            while (!note.empty()) {
                size_t end = std::min(note.find('\n'), note.size());
                out.append(depth + 1, '\t').append(note.substr(0, end)) += '\n';
                note.remove_prefix(std::min(end + 1, note.size()));
            }
            if (o_[id].first) {
                id = o_[id].first;
                depth++;
                continue;
            }
            while (id != top && !o_[id].next) id = o_[id].parent, depth--;
            id = id == top ? 0 : o_[id].next;
        }
    }
    return out;
}

Outline outlineFromPaste(string_view text) {
    size_t start = text.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
    if (start != text.npos && text[start] == '<' && text.substr(start, 2000).find("<opml") != text.npos)
        return readOutline(string(text.substr(start))).outline;
    Outline o;
    std::vector<std::pair<size_t, ItemId>> levels;  // indentation and item
    while (!text.empty()) {
        size_t end = std::min(text.find('\n'), text.size());
        string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
        size_t width = 0;
        while (!line.empty() && (line[0] == ' ' || line[0] == '\t')) {
            width += line[0] == '\t' ? 4 : 1;
            line.remove_prefix(1);
        }
        if (line.empty()) continue;
        for (string_view bullet : {"- ", "* ", "\xE2\x80\xA2 ", "\xE2\x80\xA2\t"})
            if (line.starts_with(bullet)) {
                line.remove_prefix(bullet.size());
                break;
            }
        while (!levels.empty() && levels.back().first >= width) levels.pop_back();
        ItemId id = o.append(levels.empty() ? 0 : levels.back().second);
        o.setText(id, line);
        o[id].created = minutesNow();
        levels.emplace_back(width, id);
    }
    return o;
}

ItemId Editor::paste(ItemId after, const Outline& from) {
    if (!from[0].first) return o_.cursor;
    // Copy everything first, still outside the tree, then place the outermost items.
    std::unordered_map<ItemId, ItemId> copies;
    std::vector<ItemId> tops;
    for (ItemId id = from[0].first; id; id = from.following(id)) {
        ItemId copy = o_.create();
        const Item& item = from[id];
        o_.setText(copy, item.text());
        if (item.extra) {
            o_.setNote(copy, from.note(id));
            o_.setAttrs(copy, from.attrs(id));
        }
        o_[copy].flags = item.flags;
        o_[copy].created = item.created;
        o_[copy].changed = item.changed;
        if (item.parent) {
            ItemId up = copies[item.parent];
            o_.link(copy, up, o_[up].last);
        } else {
            tops.push_back(copy);
        }
        if (item.first) copies[id] = copy;
    }
    // Attributes with a prefix need its declaration here too.
    for (size_t i = 0; i < from.rootAttrs.size();) {
        size_t eq = from.rootAttrs.find("=\"", i), end = from.rootAttrs.find('"', eq + 2) + 1;
        string name = from.rootAttrs.substr(i, eq + 2 - i);
        if (name.starts_with(" xmlns:") && o_.rootAttrs.find(name) == string::npos)
            o_.rootAttrs += from.rootAttrs.substr(i, end - i);
        i = end;
    }

    begin();
    bool inside = isHeader(after) || (o_[after].first && !(o_[after].flags & kCollapsed));
    bool replace = !isHeader(after) && !o_[after].textLen && !o_[after].first && o_.note(after).empty();
    ItemId parent = inside ? after : o_[after].parent, prev = inside ? 0 : after;
    for (ItemId id : tops) {
        place(id, parent, prev);
        prev = id;
    }
    if (replace) place(after, kDetached, 0);
    end(tops.back());
    return tops.back();
}

}  // namespace willow
