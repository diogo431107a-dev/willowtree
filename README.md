# Willow Tree

A small, fast, offline outliner for Windows. Load an outline into memory, change it, save it.

One program file, nothing to install, and no other files left on the computer. It opens a
million items in well under a second and uses no processor time while you think.

[Download the latest version](https://github.com/diogo431107a-dev/willowtree/releases/latest). What changed in each
one is in [CHANGELOG.md](CHANGELOG.md).

## Keys

They are the ones Yggdrasil uses.

| Keys | Action |
| --- | --- |
| Enter | New item, splitting the text at the cursor |
| Shift+Enter | Between the text and its note |
| Tab, Shift+Tab | Indent, outdent |
| Ctrl+Shift+Up, Down | Move the item with everything under it |
| Ctrl+Up, Ctrl+Down | Fold, unfold |
| Alt+Shift+Up, Down | Fold all, unfold all |
| Ctrl+], Ctrl+[ (or Alt+Right, Left) | Zoom in, zoom out |
| Ctrl+Enter | Complete |
| Ctrl+D (or Alt+M) | Duplicate the item with everything under it |
| Ctrl+B, Ctrl+I, Ctrl+K | Bold, italic, link |
| Ctrl+Shift+U, Ctrl+U | Uppercase, lowercase |
| F5 | Insert the date and time, as 2027-01-02 10:07 |
| Shift+F5 | Insert the date |
| Alt+Shift+F5 | Insert the time |
| Ctrl+=, Ctrl+-, Ctrl+0 (or Ctrl+wheel) | Larger, smaller, normal text |
| Esc, then Shift+Up, Down | Select whole items |
| Ctrl+Shift+C | Copy as OPML, ready to paste into Yggdrasil |
| Ctrl+F, F3, Shift+F3 | Find, next, previous |
| Ctrl+Z, Ctrl+Y | Undo, redo |
| F9 | Show or hide the sidebar |
| Ctrl+S | Save |
| Ctrl+N | New, in place of the current outline |
| F1 | Shows these keys |
| Ctrl+O, Ctrl+E | Open or import, export OPML |

With the mouse: the arrow folds, the dot zooms in, and a file can be dropped on the window.

The sidebar shows the whole outline. Click an item to zoom into it, or Home to see everything.
Drag its edge to change the width. Its arrows open and close items there only, without folding anything in the outline itself.

## .willow files are XML

A `.willow` file is a plain XML text file with another extension. Open it in any text editor.
Inside, it follows [OPML](https://opml.org/), one item per line:

```xml
<?xml version="1.0" encoding="UTF-8"?>
<opml version="2.0" xmlns:willow="urn:willowtree">
<head>
  <title>Scratch</title>
  <flavor>dynalist</flavor>
  <willow:position item="2" zoom="0"/>
</head>
<body>
  <outline text="Chapter ideas" created="2027-01-01T09:10Z">
    <outline text="Opening scene" _note="First line&#10;Second line"/>
    <outline text="Name the river" complete="true" changed="2027-01-02T16:45Z"/>
  </outline>
</body>
</opml>
```

| Attribute | Meaning |
| --- | --- |
| `text` | the item, always one line |
| `_note` | its note; `&#10;` is a line break |
| `complete="true"` | done |
| `collapsed="true"` | folded |
| `created`, `changed` | dates in UTC, to the minute |

`willow:position` is the item you were on and the one you were zoomed into, counted from the
top. Folds, dates and the position stay in `.willow` files and are left out of OPML exports.

## Reading other files

Any XML can be read, and reading never stops at something unknown. Unknown attributes are
kept with their item, unknown elements become items, and damaged files are read as far as
they make sense. Whatever was not recognised is listed with its line number: click the yellow bar. Only
comments and processing instructions are left out.

## Markdown

Opening or dropping a `.md` file makes an outline of it:

- Headings and nested lists become the levels, and each paragraph is an item. `- [x]` is a completed one.
- Code blocks, tables and HTML are kept as written, in the note of the item right before them.
- `*italics*` become `__italics__` and `__bold__` becomes `**bold**`, which is how Yggdrasil writes them.
- Comments and dividing lines are left out. The yellow bar lists them, along with whatever did not fit.

In the outline, the marks stay as they were typed and the text is coloured around them: `**bold**`,
`__italics__` or `*italics*`, `~~struck~~`, `` `code` ``, links, `# headings` and `> quotes`. Notes
also show lists, code blocks and tables. View > Markdown colours turns this off.

## Saving

A save writes `name.willow.tmp`, then puts it in place of the old file. No other file is
ever written: no backup, no log.

## Settings

The window's place, the font (View > Font), the sidebar and the last ten files are kept in the registry, under
`HKEY_CURRENT_USER\Software\Willow Tree`. Delete that key to start afresh.

`.willow` files get their own icon after you choose Willow Tree once under "Open with", with
"Always", and close the program.

## Building

In PowerShell, with Visual Studio or its Build Tools installed:

```powershell
.\build.ps1
.\build\willow.exe
```

`.\build.ps1 -Test` also runs the tests, and `-TestWindow` drives the real window with real keys
for about a minute, so keep your hands off the keyboard meanwhile.

Nothing else is needed; there are no libraries to install.

To release a version, describe it in `CHANGELOG.md` and set its number in `src/version.h`. Once
that reaches `main`, GitHub builds it, tests it, tags it and publishes the zip by itself.

## License

Copyright (C) 2026 Diro. Willow Tree is free software under the GNU General Public License,
version 3 or (at your option) any later version. It comes without any warranty. See
[LICENSE.txt](LICENSE.txt).
