# Viewport golden frames (R1)

Pixel-exact frames of fixed synthetic scenes, used to prove that the R1 split of
`DocumentViewport` changes nothing visible.

- Test: `speedynote --test-viewport-golden` (debug-output builds), at DPR 1 and
  again with `QT_SCALE_FACTOR=2`. Scenes are defined in
  `source/core/ViewportGoldenTests.h`. Files are `<scene>@<dpr>x.png`.
- Regenerate: `SPEEDYNOTE_GEN_GOLDEN=1 speedynote --test-viewport-golden`. Only do
  this for an intended visual change, and say why in the commit message.
- Baselines generated at `r1-base` (commit after `35bd35c`) on Linux,
  `QT_QPA_PLATFORM=offscreen`, Qt 6.10, MuPDF 1.27.
- Text boxes use system fonts, so the baselines are machine-specific. On another
  machine, regenerate at the same commit first, then compare after your change.
  `SPEEDYNOTE_GOLDEN_DIR` points the test at another directory.
- On a mismatch the actual frame and a diff image (differing pixels in magenta)
  are written to `<temp>/speedynote-golden/`.
- Content is synthetic only (generated strokes, objects and PDFs); safe to commit.
