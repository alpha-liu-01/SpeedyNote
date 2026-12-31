# MicroTeX, as SpeedyNote uses it

From <https://github.com/NanoMichael/MicroTeX> at 0e3707f6dafebb121d98b53c64364d16fefe481d. MIT license, see `LICENSE`.
The licences of the fonts are in `fonts/licences`.

It turns LaTeX into boxes. What draws them is ours: `source/text/Formula.cpp`. There, a lock is around all of it, as
MicroTeX keeps much in static variables.

Left out: its backends (Cairo, GDI, Qt, Skia), the samples, the program part (`latex.cpp`), and the Cyrillic and Greek
fonts for text with all that read their XML files. So tinyxml2 isn't needed. Letters that the fonts don't have come
from the fonts of the system. Greek letters in formulas are among those of the fonts.

Changed, as a formula can come from somebody else's notebook:

- `utils/budget.h`: limits for steps, depth and columns, counted in `parser.cpp`, `formula.cpp`, `atom_matrix.cpp`
  and `macro_impl.cpp`, `box_factory.cpp`.
- No commands that would change the next formulas, too: `\newcommand`, `\newenvironment`, `\definecolor`,
  `\newcolumntype`, `\arrayrulecolor`, `\cornersize`, `\magnification`, `\DeclareMathSizes`, `\externalFont`, `\debug`
  and the like (`macro_def.cpp`).
- Repaired, found with random formulas and the checks of the compiler (`docs/private/beta1_phase4/fuzz`): empty
  arguments (`parser.cpp`, `formula.cpp`), letters that a font doesn't have (`font_info.cpp`, `fonts.cpp`), the search
  in `indexed_arr.h`, `&` and `\multicolumn` within a group (`parser.cpp`, `macro_impl.h`), tables whose
  `\multicolumn`, `\multirow`, `\hdotsfor` or `\hline` go beyond them, and small matrices (`atom_matrix.cpp`), sizes that
  are no number (`render.cpp`).
- A matrix that isn't finished gives back its memory (`macro_impl.h`). While one types, that is after each key.
- `Formula(Strict, latex)` says when something can't be read, also a `{` without its end or a missing argument.
- `\color` colours the rest of its group, as in LaTeX, not only the next sign (`macro_impl.h`).
- `SymbolAtom::get()` gives a copy, and `Formula::_forget_()` drops the ready-made formulas: some commands change the
  type of what they get.
