# The letters that handwriting becomes

"Make text" turns handwriting into a text box. Its letters look written, too, unless somebody wants others. So that they
look the same on every device, two fonts are in every package. They are only loaded when something is drawn with them
(`source/text/HandFonts`).

| File | For | From | Changed | SHA-256 |
|---|---|---|---|---|
| `Caveat.ttf`, 0.4 MB | Latin and Cyrillic letters | [googlefonts/caveat](https://github.com/googlefonts/caveat), version 2.000 | Nothing | `0bdb6b660482d31531b3945849fba5916b3ef8695da7024a9e6b9ee3c4157988` |
| `Yozai.ttf`, 10.6 MB (6 MB in a package) | Chinese, simplified and traditional, Japanese, and signs that the other one doesn't have | [lxgw/yozai-font](https://github.com/lxgw/yozai-font), Yozai-Regular, version 0.868 (`25071998a0fe6a72f54c235e714986d259633e5ff670b1a2b5e264387f3316ac`) | Cut by `tools/fonts/cut.py`: only the characters of GB 2312 and Big5, no hints | `b276957b838d365010264647bebb701bce0d36eea2d60f0b6835e82792e19af2` |

Both are under the SIL Open Font License 1.1 ([Caveat](Caveat-OFL.txt), [Yozai](Yozai-OFL.txt)): they may be in a program, also in a sold one, and
changed. They may not be sold by themselves, and a changed Yozai may not have "Y.Oz" or "YOz" in its name.

## Your own

Under Settings, Appearance, "Your fonts and styles", the button "Add" takes font files (`.ttf`, `.otf` or `.ttc`) and ZIP files with fonts in them, as most
sites give them. They can be used at once, and are removed in the same place. This works on every system.

On a computer they can also be put by hand into the folder `fonts` where SpeedyNote keeps its data, next to `styles`. They are there after the next start:

| System | Folder |
|---|---|
| Linux | `~/.local/share/SpeedyNote/App/fonts/` |
| Linux, Flatpak | `~/.var/app/org.speedynote.SpeedyNote/data/SpeedyNote/App/fonts/` |
| Windows | `%APPDATA%\SpeedyNote\App\fonts\` |
| Mac | `~/Library/Application Support/SpeedyNote/App/fonts/` |

They are then in the list of fonts of every text box. Under Settings, Language, "Letters that look written", one of them can take the place of Caveat. Yozai
stands in for Chinese signs that they don't have. A file that can't be read is left out. Another device needs the same font,
or it takes one of its own.

## How they are used

Text boxes name only the first font. The second one stands in where that has no sign. An app without these
fonts takes another one, and the text stays what it is.
