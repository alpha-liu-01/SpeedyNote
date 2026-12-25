# Notebooks for upgrade tests

`v3/` was written by SpeedyNote **1.6.3** itself, not by hand and not by a newer version:

- `pages.snb`: pages of `paper.pdf`, of a second, bundled PDF, and blank ones. Two layers, a marker, an
  image, a text box, one in the old layout, a highlight with all three kinds of links, a note, a bookmark.
- `canvas.snb`: the same on an edgeless canvas, with four tiles.

`speedynote --test-bundle-save` opens them, saves them and checks that nothing is missing.
`speedynote --test-notebook-format` checks how they are upgraded. **Don't
regenerate or edit them.** For a new format, add a folder next to `v3/`, written by the last version that
used the old one. Only synthetic content, never anyone's notes or documents.
