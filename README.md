# Willow Tree

A small, fast, offline outliner for Windows. Load an outline into memory, change it, save it.

It is being built in steps. So far the file code works, and there is a small command line
program to try it. The window comes next.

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
they make sense. Whatever was not recognised is listed with its line number. Only
comments and processing instructions are left out.

## Saving

A save writes `name.willow.tmp`, then puts it in place of the old file. No other file is
ever written: no backup, no log, no settings.

## Building

From a Visual Studio "x64 Native Tools" command prompt:

```bat
build test
build\willowfile.exe outline.opml outline.willow
```

Nothing else is needed; there are no libraries to install.
