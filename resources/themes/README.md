# Making a style

A style is a folder with one text file, `style.json`, and maybe some icons. It holds only values, no code, so a broken or
strange one can't harm anything. The four that come with the app (Adwaita, Plasma, WinUI 3, Material 3) are made the same way.
On a Mac and an iPad there is an Apple-like one as well.

1. Copy one of the folders here, or make a new one, with a name of its own: small letters, digits, `-` and `_`.
2. Add it under Settings, Appearance, "Your fonts and styles": a ZIP file of the folder, or the `style.json` if it has no icons. This is also how
   others get your style, and the only way on Android and iPad. Fonts that are in the ZIP file are added with it. Added again, a style with the
   same file name and `name` takes the place of the one before.

   While you work on it, a folder is easier. Put it into `styles`, where SpeedyNote keeps its data:

   | System | Folder |
   |---|---|
   | Linux | `~/.local/share/SpeedyNote/App/styles/` |
   | Windows | `%APPDATA%\SpeedyNote\App\styles\` |

3. Choose it under Settings, Appearance. What was put into the folder by hand is there after the next start.

**Everything may be left out.** What is missing comes from the style named in `basedOn`, and after that from Adwaita. A style that only changes
the accent colour is four lines long.

| Value | What it does |
|---|---|
| `format` | Always 1 |
| `name` | What the user sees |
| `basedOn` | Folder name of another style (`adwaita`, `plasma`, `winui`, `material` or one of your own) |
| `font` | List of fonts. The first one that the device has is used. |
| `fonts` | Only if the font has families of their own for these: `strong` (headings), `large` and `largeStrong` (from size 20), each a list like `font` |
| `fontSize`, `strong`, `iconSize` | 12 to 18; weight of headings, 400 to 800; 16 to 28 |
| `corners` | How round, 0 to 40: `surface` (menus, cards), `tray`, `sheet`, `button`, `field`, `item` (entries in menus), `chip`, `tile` (notebook covers), `track`, `tab` |
| `looks` | `tabs`: `pill` or `joined`. `choice`: `buttons` or `track`. `knob` (of a switch): `full`, `small` or `growing`. Yes or no: `markedStrong` (names, buttons and what is chosen are as heavy as headings), `choiceBar` (bar next to what is chosen), `outlines`, `fieldOutline`, `trackOutline`, `systemColors` (on Plasma the colours and the font of the user's colour scheme come before those of the style; a style with `colors` of its own has to say so itself) |
| `colors` | `light` and `dark`, each `#rrggbb` |
| `symbols` | Pictures that the system itself has, by its names (only on a Mac and an iPad: SF Symbols). They come before those in `icons/`. `"home": "books.vertical"`; the first one that exists: `"pencil.line\|pencil"`; with a filled form: `["bookmark", "bookmark.fill"]` |
| `shadows` | `light` and `dark`, each `low` and `high`: up to three layers of [down, blur, grow, percent black] |

| Colour | Where |
|---|---|
| `around`, `page` | Behind the pages; background of launcher and settings |
| `surface`, `bar`, `side`, `sunken` | What floats over the page; row with the tabs; sidebar; fields and tracks |
| `text`, `dim`, `outline` | Text; less important text and icons; thin lines |
| `accent`, `accentInk`, `accentText` | Filled buttons; what stands on them; accent colour as text |
| `chosen`, `chosenInk`, `tabInk` | Behind what is chosen; icon on it; its text |
| `ring`, `danger` | Around the chosen pen colour; delete |

**Icons** go into `icons/` as SVG, named as in [`material/icons`](material/icons). `name-on.svg` is the filled form for what is chosen, and may be missing, as may
any icon. `currentColor` and `#232629` are replaced by the colour of the style.

**Strong contrast:** if the user has turned that on in the system, its colours replace those of the style, and thin lines come around everything.
A style needs nothing for that.

**What a style can't change:** the size of things to tap (48), where things are, and what they do. Styles of the app can't be replaced by one with the same
folder name.
