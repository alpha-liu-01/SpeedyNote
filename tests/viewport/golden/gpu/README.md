# Frames of the GPU canvas

One digest per frame that `speedynote --test-gpu-golden` draws, at DPR 1 and 2. The
suite compares each frame with the CPU canvas, within a tolerance. These files catch
what that lets pass: any change of the GPU canvas, down to a single pixel.

- **Where it works:** only on the device, Qt and fonts they were recorded with, which is
  the image of `tools/cross/cross.sh gpu-test` (Mesa's software drivers). The first line
  of a file names the device. On any other, the suite says so and compares nothing.
- **After an intended change:** record them again and say why in the commit message.
  Use `cross.sh gpu-record`, which runs the suite with `SPEEDYNOTE_GEN_GOLDEN=1`.
- **After the image was rebuilt** (another Mesa, Qt, font or compiler): record them
  first at the last commit that passed, then compare your change.
- **To see what changed:** a frame that differs is written to `SPEEDYNOTE_GPU_GOLDEN_OUT`.
  Run the recorded commit with `SPEEDYNOTE_GPU_GOLDEN_KEEP=1` for the frame it was.
- **"frames are not compared with earlier ones"** in the log of `gpu-golden` means that the image has
  another driver than the records. The suite passes all the same: look for it now and then.
