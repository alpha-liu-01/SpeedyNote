# Recorded gestures

One folder for each device, one file for each gesture, made by people with their fingers. A file has
the events as Qt reported them on that device, before SpeedyNote corrected anything, and below each
event what the view did (`= view ...`) and what the tool got (`= tool ...`).

`speedynote --test-input-recordings` plays them and expects the same as before.

**If that changed on purpose:** `speedynote --play-input tests/input` says what is different, and
`speedynote --play-input tests/input --accept` notes today's results in the files. The commit says why.

**A new recording:** build with `-DENABLE_INPUT_RECORDER=ON`, then `speedynote --record-input <folder>`.
On Android and iOS such a build is only the recorder, so give it an application id of its own. It asks for one
gesture after the other. Play the files once with `--accept` before adding them: where a coasting page was stopped
depends on when the device painted its last frame, and that is a few pixels off in a test.

Only positions, times and pressure, on empty pages. The recordings of handwriting are not in here, as
one could read what was written.
