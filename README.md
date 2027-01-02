# SpeedyNote

<div align="center">

<img src="https://i.imgur.com/tesbk4U.png" width="200" alt="SpeedyNote Logo">

**A blazing-fast, cross-platform note-taking app for stylus users**

*Built for students who need iPad-quality annotation on budget hardware*

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](https://www.gnu.org/licenses/gpl-3.0)
[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20Linux%20%7C%20macOS%20%7C%20Android%20%7C%20iPadOS-brightgreen)]()
[![Qt](https://img.shields.io/badge/Qt-6.x-41CD52?logo=qt)]()

<a href="https://flathub.org/en/apps/org.speedynote.SpeedyNote"><img src="https://flathub.org/assets/badges/flathub-badge-i-en.png" alt="Get it on Flathub" height="54"></a>
&nbsp;&nbsp;
<a href="https://hellogithub.com/repository/alpha-liu-01/SpeedyNote"><img src="https://abroad.hellogithub.com/v1/widgets/recommend.svg?rid=e86680d007424ab59d68d5e787ad5c12&claim_uid=e5oCIWstjbEUv9D" alt="Featured｜HelloGitHub" height="54"></a>

[English](#features) • [中文](./docs/zh_Hans/README_zh_Hans.md)

</div>

---

> **This page describes SpeedyNote 2.0, which isn't released yet.** For now there is [1.6.3](https://github.com/alpha-liu-01/SpeedyNote/releases/tag/v1.6.3), which is also what Flathub has.

## Why SpeedyNote?

| The Problem                                        | SpeedyNote's Solution                                         |
| -------------------------------------------------- | ------------------------------------------------------------- |
| OneNote doesn't support PDF annotation             | Full PDF support with fast rendering                          |
| Xournal++ is painfully slow on large PDFs          | 360Hz input on a Celeron N4000 (1.1GHz)                       |
| GoodNotes/Notability cost $10+ and require iPad    | Free & open source, runs on $50 tablets                       |
| Most note apps are mobile-only or desktop-only     | Same experience on Windows, Linux, macOS, Android & iPadOS    |

---

## Features

### Performance First

- **360Hz stylus polling** on low-end hardware (tested: Celeron N4000 @ 1.1GHz)
- **Instant PDF loading** - large documents open in seconds, not minutes
- **Small memory footprint** - native C++ with no Electron bloat
- **ARM64 native builds** - optimized for Snapdragon laptops and Rockchip Chromebooks

### Writing and Drawing

- **Pressure-sensitive ink** with pen, marker and highlighter, always sharp because strokes are vectors
- **Shapes** - draw a line, arrow, circle or box and hold the pen still, or pull one open
- **Eraser** that takes whole strokes or cuts them, and a **lasso** for ink, text and pictures
- **Layers** (SAI2-style) - add, delete, reorder, merge
- **Laser pointer**, touch gestures, palm rejection, and writing with a finger if you have no pen

### Notebooks, Canvases and PDFs

- **Notebooks** with pages, **canvases** without edges, and **PDFs** to write on, with their links and headings
- **Overview of all pages** - move, copy, duplicate and delete them, or add pages from another PDF
- **One page, two pages, or two notebooks side by side**
- **PDF export** of everything, with a map and sheets for large canvases

### Text and Formulas

- **Text right on the page** - headings, lists, boxes to tick, links, Markdown while you type
- **On the lines of the paper**, like handwriting
- **LaTeX formulas** that stay sharp at every size
- **Notes** on words, highlights and places, which can be pinned beside the page

### Find and Keep

- **Folders on your disk**, colour marks, recent notebooks
- **Search** in PDFs, text, notes and handwriting
- **Tidy up** handwriting, or make text of it - and go back to your ink at any time
- **Handwriting recognition** on the device - Latin letters, Chinese and Japanese, also mixed in one line
- **Saves while you write**, and a **history** brings back earlier versions of a page or notebook
- **Merging and WebDAV sync** of notes from several devices, on the [command line](#sync) (experimental)

### At Home on Every Device

- **Phone, tablet and computer** - tools in a tray on any side, or a row of pens
- **Looks like your system** - Material, Windows, GNOME or Apple style, with its colours, light or dark
- **Dark paper** that keeps a blue blue. Exported PDFs look as on paper

---

## Screenshots

![Notes on a PDF](docs/pictures/pdf.png)

| Notebooks and folders | Handwriting |
| --------------------- | ----------- |
| ![Notebooks and folders](docs/pictures/notebooks.png) | ![Handwriting on squared paper](docs/pictures/handwriting.png) |
| **Text and formulas, dark paper** | **Canvas without edges** |
| ![Text and formulas on dark paper](docs/pictures/text.png) | ![A canvas without edges](docs/pictures/canvas.png) |
| **Two notebooks side by side** | **On a phone** |
| ![Two notebooks side by side](docs/pictures/side-by-side.png) | ![SpeedyNote on a phone](docs/pictures/phone.png) |

---

## Getting Started

### System Requirements

| Platform    | Minimum                  | Recommended      |
| ----------- | ------------------------ | ---------------- |
| **Windows** | Windows 10 1809, 64-bit ¹ | Windows 11       |
| **macOS**   | macOS 12                 | macOS 15+        |
| **Linux**   | Any with Flatpak ²       | Any with Flatpak |
| **Android** | Android 9 (API 28)       | Android 13+      |
| **iPadOS**  | iPadOS 16.0              | iPadOS 17+       |

¹ For Windows 7 and 32-bit Windows, use [SpeedyNote 1.6.3](https://github.com/alpha-liu-01/SpeedyNote/releases/tag/v1.6.3).  
² To build it from source, the distribution needs Qt 6.9 or newer.

**Hardware:** Any x86_64 or ARM64 CPU. Tested on Intel Core i5 470UM (2010), Celeron N4000, Snapdragon 7c Gen 2, Rockchip RK3399, Apple M4

### Installation

#### Windows / macOS / Linux

Download the latest release from **[GitHub Releases](https://github.com/alpha-liu-01/SpeedyNote/releases)** or the official website.

| Platform      | Package                           |
| ------------- | --------------------------------- |
| Windows       | `.exe` installer                  |
| macOS         | `.dmg` disk image |
| Arch Linux    | `yay -S speedynote`               |
| Android       | `.apk` package                    |

#### iPadOS

**Option 1: Sileo** (jailbroken iPads) - Add the SpeedyNote APT repository and install via Sileo  
**Option 2: TrollStore** - Download the `.ipa` from [GitHub Releases](https://github.com/alpha-liu-01/SpeedyNote/releases) and install via TrollStore  
**Option 3: Build from source** - See [iPadOS Build Guide](./docs/build_docs/IOS_BUILD_GUIDE.md)

> iPadOS builds require a jailbroken device or TrollStore. App Store distribution is not available at this time.

---

## Building From Source

### Prerequisites

| Platform | Requirements                                                                 |
| -------- | ---------------------------------------------------------------------------- |
| All      | CMake 3.16+, C++17 compiler                                                  |
| Windows  | MSYS2 with clang64/clangarm64 toolchain                                      |
| macOS    | Xcode Command Line Tools, Homebrew                                           |
| Linux    | Qt 6.9+ dev packages with the private headers, MuPDF (see [Linux guide](./docs/build_docs/SpeedyNote_Linux_Build_en.md)) |
| Android  | Docker (see [Android Build Guide](./docs/build_docs/ANDROID_BUILD_GUIDE.md)) |
| iPadOS   | macOS, Xcode 15+, Qt 6.9.3 for iOS (see [iPadOS Build Guide](./docs/build_docs/IOS_BUILD_GUIDE.md)) |

### Quick Build

```bash
# Clone the repository
git clone https://github.com/alpha-liu-01/SpeedyNote.git
cd SpeedyNote

# Windows clean build (packaging-ready)
./compile.ps1

# Windows incremental development build
./compile.ps1 -dirty

# macOS
./compile-mac.sh

# Linux
./compile.sh
# Or build packages: ./build-package.sh
```

### Detailed Build Guides

- [Windows Build Guide](./docs/build_docs/SpeedyNote_Windows_Build_en.md)
- [macOS Build Guide](./docs/build_docs/SpeedyNote_Darwin_Build_en.md)
- [Android Build Guide](./docs/build_docs/ANDROID_BUILD_GUIDE.md)
- [iPadOS Build Guide](./docs/build_docs/IOS_BUILD_GUIDE.md)

---

## File Formats

| Format  | Description              | Use Case                        |
| ------- | ------------------------ | ------------------------------- |
| `.snb`  | A folder with the pages  | Your notebooks                  |
| `.snbx` | Compressed bundle (ZIP)  | Sharing, backup                 |

**Note:** The legacy `.spn` format from v0.x is not supported.

---

## Command Line Interface (Desktop)

SpeedyNote includes a powerful CLI for batch operations on Windows, macOS and Linux. Perfect for scripting, automation, and syncing notes between devices.

### Quick Start

```bash
# Export all notebooks to PDF
speedynote export-pdf ~/Notes/ -o ~/PDFs/

# Backup notebooks to .snbx packages
speedynote export-snbx ~/Notes/ -o ~/Backup/

# Import .snbx packages
speedynote import ~/Downloads/*.snbx -d ~/Notes/
```

### Commands

| Command       | Description                        |
| ------------- | ---------------------------------- |
| `export-pdf`  | Export notebooks to PDF format     |
| `export-snbx` | Export notebooks to .snbx packages |
| `import`      | Import .snbx packages as notebooks |
| `history`     | List or restore earlier versions of a notebook |
| `text`        | Print what the handwriting in a notebook says |
| `sync`        | Merge what sync programs left, and sync with a WebDAV server |

Without a folder, the commands work with your notes folder, as it is set in the launcher (`Documents/SpeedyNote` if you never changed it). A notebook in it can be named as it is there, for example `Physics/Optics`.

### Export to PDF

```bash
speedynote export-pdf [OPTIONS] [input]... -o <output>
```

| Option               | Description                               |
| -------------------- | ----------------------------------------- |
| `-o, --output`       | Output file (single) or directory (batch) |
| `--dpi <N>`          | Export resolution (default: 150)          |
| `--pages <RANGE>`    | Page range, e.g., "1-10,15,20-25"         |
| `--canvas <LAYOUT>`  | Edgeless canvas: `page`, `sheets` or `auto` (default) |
| `--sheet-size <SIZE>` | Size of these sheets: `A4` to `A0`, or `auto` (default) |
| `--no-metadata`      | Don't preserve PDF metadata               |
| `--no-outline`       | Don't preserve PDF bookmarks              |
| `--annotations-only` | Export strokes only (blank background)    |
| `--overwrite`        | Overwrite existing files                  |
| `--recursive`        | Search directories recursively            |
| `--dry-run`          | Preview without creating files            |

**Examples:**

```bash
# Single notebook to PDF
speedynote export-pdf ~/Notes/Lecture.snb -o ~/Desktop/lecture.pdf

# All notebooks in the notes folder
speedynote export-pdf -o ~/PDFs/

# All notebooks in another folder at 300 DPI
speedynote export-pdf ~/Notes/ -o ~/PDFs/ --dpi 300

# Export only annotations (no background)
speedynote export-pdf ~/Notes/*.snb -o ~/PDFs/ --annotations-only

# Preview what would be exported
speedynote export-pdf ~/Notes/ -o ~/PDFs/ --dry-run

# An edgeless canvas on A3 sheets
speedynote export-pdf ~/Notes/Map.snb -o ~/map.pdf --canvas sheets --sheet-size A3
```

An edgeless canvas becomes one page at full size. If it is larger than 200 x 200 inches, which not
every viewer can open, it becomes an overview and sheets of paper (A1, B1, …) that link to each other.

### Export to SNBX

```bash
speedynote export-snbx [OPTIONS] [input]... -o <output>
```

| Option         | Description                               |
| -------------- | ----------------------------------------- |
| `-o, --output` | Output file (single) or directory (batch) |
| `--no-pdf`     | Don't embed source PDF (smaller files)    |
| `--overwrite`  | Overwrite existing files                  |
| `--recursive`  | Search directories recursively            |
| `--dry-run`    | Preview without creating files            |

**Examples:**

```bash
# Backup of the whole notes folder
speedynote export-snbx -o ~/Backup/

# Backup of another folder, with embedded PDFs
speedynote export-snbx ~/Notes/ -o ~/Backup/

# Backup without PDFs (smaller)
speedynote export-snbx ~/Notes/ -o ~/Backup/ --no-pdf

# Single notebook
speedynote export-snbx ~/Notes/Project.snb -o ~/Desktop/project.snbx
```

### Import SNBX Packages

```bash
speedynote import [OPTIONS] <input>... [-d <dest>]
```

| Option             | Description                                     |
| ------------------ | ----------------------------------------------- |
| `-d, --dest`       | Destination directory (default: the notes folder) |
| `--add-to-library` | Add imported notebooks to the launcher timeline |
| `--overwrite`      | Overwrite existing notebooks                    |
| `--recursive`      | Search directories recursively                  |
| `--dry-run`        | Preview without importing                       |

**Examples:**

```bash
# Import packages into the notes folder
speedynote import ~/Downloads/*.snbx

# Import and add to library (shows in launcher)
speedynote import ~/Downloads/*.snbx -d ~/Notes/ --add-to-library

# Import from a directory
speedynote import ~/Backup/ -d ~/Notes/ --recursive --add-to-library
```

> **Note:** On Android, imported notebooks are automatically added to the library. On desktop, use `--add-to-library` to make them appear in the launcher timeline if they don't go into the notes folder.

### History

SpeedyNote keeps earlier versions of your notebooks on the device you write on. They are in the app under **History...**, and here:

```bash
# List the versions of a notebook, or of its third page
speedynote history Physics
speedynote history ~/Notes/Physics.snb --page 3

# Go back to one of them (close SpeedyNote first)
speedynote history ~/Notes/Physics.snb --page 3 --restore 2026-12-24T18:30:05
```

| Option             | Description                                                |
| ------------------ | ---------------------------------------------------------- |
| `--page <page>`    | Only this page: its number, or its id if it was deleted    |
| `--restore <time>` | Go back to the version of this time, as in the list        |
| `--json`           | Output results as JSON                                     |

### Text

```bash
# What does my handwriting say?
speedynote text Physics > physics.txt
speedynote text ~/Notes/Physics.snb --page 3
```

Pages that haven't been read yet are read for this, which takes a while. The notebook isn't changed.

| Option            | Description                                     |
| ----------------- | ----------------------------------------------- |
| `--page <number>` | Only this page                                  |
| `--known`         | Only what has been read already                 |
| `--json`          | Output results as JSON, with the place of each line |

### Sync

If you write in the same notebook on two devices, sync programs like Syncthing, Nextcloud, Dropbox or OneDrive keep both versions of a page as "conflict files". This merges them, so that the page has what you wrote on both:

```bash
speedynote sync            # the notes folder
speedynote sync ~/Notes    # another one
```

SpeedyNote can also sync by itself, with any WebDAV server (Nextcloud, ownCloud, Synology and many others):

```bash
speedynote sync ~/Notes --server https://cloud.example.org/remote.php/dav/files/ann/Notes/ \
    --user ann --password-file ~/.config/speedynote-password
```

A sync program can also split a notebook in two, for example if you rename it on one device while you write in it on the other. `sync` puts it back together, ten minutes after the last change. If a notebook is there twice and nothing is missing in either, it only says so, as that may be a copy you made: `--join` makes one of them.

Run it on each device as often as you like, for example every few minutes. A notebook that is open in SpeedyNote is left for the next time.

| Option                   | Description                                                      |
| ------------------------ | ---------------------------------------------------------------- |
| `--server <url>`         | A folder on a WebDAV server                                      |
| `--user <name>`          | Your name on the server                                          |
| `--password-file <file>` | A file with the password, that only you can read (`chmod 600`). Or set `SPEEDYNOTE_SYNC_PASSWORD`. |
| `--bring-back`           | Get back notebooks that were deleted on one side                 |
| `--add-to-library`       | Show notebooks that are new on this device in the launcher       |
| `--join`                 | Bring together a notebook that is there more than once           |
| `--allow-http`           | Also send the password without encryption                        |
| `--dry-run`              | Only say what would be done                                      |
| `--verbose`              | Name all notebooks, also those without changes                   |
| `--json`                 | Output results as JSON                                           |

Both versions of whatever is merged go into the history of the notebook. Notebooks that were deleted on one side are never deleted on the other: `sync` only tells you.

### Common Options

These options work with the export and import commands:

| Option          | Description                            |
| --------------- | -------------------------------------- |
| `--verbose`     | Show detailed progress                 |
| `--json`        | Output results as JSON (for scripting) |
| `--fail-fast`   | Stop on first error                    |
| `-h, --help`    | Show help for command                  |
| `-v, --version` | Show version                           |

### Exit Codes

| Code | Meaning                           |
| ---- | --------------------------------- |
| 0    | All operations succeeded          |
| 1    | Some files failed or were skipped |
| 2    | All files failed                  |
| 3    | Invalid arguments                 |
| 5    | Cancelled (Ctrl+C)                |

### Scripting Example

```bash
#!/bin/bash
# Sync notes from tablet to PC via SSH

TABLET="user@tablet:/storage/emulated/0/Notes"
LOCAL="$HOME/Notes"
BACKUP="$HOME/Backup"

# Pull new .snbx files from tablet
rsync -av "$TABLET/*.snbx" "$BACKUP/incoming/"

# Import to local library
speedynote import "$BACKUP/incoming/" -d "$LOCAL" --json | \
  jq '.status == "success"' && rm "$BACKUP/incoming/"*.snbx

# Export updated notes as PDF for reference
speedynote export-pdf "$LOCAL" -o "$HOME/PDFs/" --dpi 150
```

---

## Supported Languages

SpeedyNote supports multiple languages:

- English
- 简体中文 (Simplified Chinese)
- Español (Spanish) (Machine translated)
- Français (French) (Machine translated)
- German (Machine translated)
- Brazilian Portuguese (Machine translated)

> Contributions for additional translations are welcome!

---

## Contributing

Contributions are welcome! Please feel free to:

- Report bugs via [GitHub Issues](https://github.com/alpha-liu-01/SpeedyNote/issues)
- Suggest features
- Add translations
- Submit pull requests

---

## License

SpeedyNote is licensed under the **GNU General Public License v3.0**.

- Free to use, modify, and distribute
- Source code always available
- Commercial use allowed (Play Store version)
- Derivative works must also be GPL v3

See [LICENSE](./LICENSE) for details.

### Third-Party Libraries

| Library           | License | Usage                |
| ----------------- | ------- | -------------------- |
| Qt 6              | LGPL v3 | UI framework         |
| MuPDF             | AGPL v3 | PDF rendering/export |
| MicroTeX          | MIT     | Formulas             |
| miniz             | MIT     | ZIP compression      |
| Caveat, Yozai     | OFL 1.1 | The letters that handwriting becomes, see [their page](./resources/fonts/README.md) |
| ncnn              | BSD 3-Clause | Runs the network that reads handwriting |
| PP-OCRv6          | Apache 2.0 | That network, by PaddlePaddle |
| Lists of words    | CC BY-SA 4.0 | From FrequencyWords (film subtitles) and Wikipedia, for reading handwriting, see [their page](./tools/words/README.md) |
| llama.cpp         | MIT     | Runs the large network for "Read thoroughly" |
| PaddleOCR-VL      | Apache 2.0 | That network, by PaddlePaddle. Not in the packages, fetched after asking |
| shaderc, glslang, SPIRV-Tools, SPIRV-Headers | Apache 2.0 and others | Programs for graphics chips, for "Read thoroughly" |
| Mesa (Turnip)     | MIT     | Graphics driver for "Read thoroughly" on phones, only in the Android package |

The icons are listed in [LICENSES.md](./resources/themes/LICENSES.md).
The small network that finds lines of handwriting was trained with the letters, notes and drawings of many people who shared them: see [tools/inklines](./tools/inklines/README.md#what-it-was-trained-with).

---

## Support the Project

If SpeedyNote helps you, consider:

- [Buy me a coffee](https://buymeacoffee.com/alphaliu01)
- Starring this repository
- Purchasing the Android version on Google Play
- Reporting bugs and suggesting improvements
- [Contributing translations](./docs/TRANSLATION_GUIDE.md)

---

<div align="center">

**Made for students who deserve better tools**

*SpeedyNote 2.0*

</div>
