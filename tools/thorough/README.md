# The network that reads thoroughly

"Read thoroughly" reads formulas, and handwriting that the quick way gets wrong. It is a program of its own, `speedynote-thorough`
(`source/thorough`), which SpeedyNote starts when it is needed. If the system stops it because memory gets short, the app and the
notebook stay. It calculates with llama.cpp (`thirdparty/llama`).

The network is not part of the program. SpeedyNote fetches it once, after asking: 900 MB in two files.

It is **PaddleOCR-VL-1.8** by PaddlePaddle, [Apache 2.0](https://www.apache.org/licenses/LICENSE-2.0), made smaller and not trained further.

| File | From `PaddlePaddle/PaddleOCR-VL-1.8-GGUF` (sha256) | Size | sha256 of the file |
|---|---|---|---|
| `large-text-1.gguf` | `PaddleOCR-VL-1.8-GGUF.gguf`, `01583c92c074f87c87b6b79f40097848fdc79c752eb312dd77dfed4af61414ac` | 300,221,984 | `fbce17d05967a45dac61e902fc4f05b6a1f15579d2e7df0630bd29d0f1460fa2` |
| `large-pictures-1.gguf` | `PaddleOCR-VL-1.8-GGUF-mmproj.gguf`, `7562bdda11508e21e988791409a01b2e65a7e7dd97d8ecd5baec475ec76ab567` | 597,566,080 | `17f1c8b426921d7dfe88e9c58385d4767d444ba934ec18cb73e0ded53f128c5f` |

## Made like this

With `llama-quantize` of llama.cpp, version in `thirdparty/llama/VERSION`:

```sh
llama-quantize PaddleOCR-VL-1.8-GGUF.gguf large-text-1.gguf Q4_K_M
llama-quantize PaddleOCR-VL-1.8-GGUF-mmproj.gguf large-pictures-1.gguf Q8_0
```

The files are in the release "models" of this repository and at ModelScope. `source/ocr/ReaderFiles.cpp` has the addresses, sizes
and checksums. **A file is never replaced:** a better one is called `…-2.gguf`.

## Trying it

`SPEEDYNOTE_MODEL_FOLDER=<folder>` uses files that are already there. `SPEEDYNOTE_THOROUGH_PROGRAM=<file>` uses another program.

```sh
speedynote-thorough --devices                                    # what it can run on
speedynote --test-thorough                                       # everything around it, without the files
OCR_THOROUGH="speedynote-thorough;large-text-1.gguf;large-pictures-1.gguf" speedynote --bench-ocr <pages>   # how well it reads
```

## Graphics chips

| | |
|---|---|
| Processor, Metal (Mac) | always |
| Vulkan | `-DSPEEDYNOTE_THOROUGH_VULKAN=ON`, as in our packages. Needs Vulkan's headers and loader, and shaderc with its parts, which CMake fetches if `GGML_VULKAN_SHADERC_SOURCE_DIR` doesn't say where they are |
| CUDA, ROCm | `-DSPEEDYNOTE_LLAMA_SOURCE=<a whole copy of llama.cpp> -DGGML_CUDA=ON` or `-DGGML_HIP=ON`. For those who build SpeedyNote themselves. In one try an NVIDIA card read a full page in 1.5 s with CUDA and in 4 s with Vulkan. ROCm is **not tested** |
| Android | `android/build-phone-parts.sh`, see below |

The app tries each chip once with a small picture. It takes the fastest one that reads it right.

## Phones

`android/build-phone-parts.sh` makes what the Android package (64 bit) needs, and checks every download:

- **Graphics chip, Snapdragon 865 and newer:** Turnip, the driver of Mesa, built from its source. Qualcomm's own driver is slower at
  this than the processor. Only the program that reads opens Turnip (`source/thorough/PhoneVulkan.cpp`), what the app draws keeps the
  phone's driver. The chip looks at the picture, the processor writes the text. Chips without 16-bit storage (Adreno 610 to 640, 680)
  can't be used. `android/turnip-adreno-825.patch` can go once a Mesa release has that chip.
- **NPU, Snapdragon 8 Gen 2, 8 Gen 3, 8 Elite, 8 Elite Gen 5:** llama.cpp's parts from its own release, as building them needs
  Qualcomm's tools. A program that an app starts doesn't find the phone's NPU library, `source/thorough/PhoneNpu.cpp` goes the way that
  Android has for that. Smaller chips (8s, 7, 6) lack 16-bit floating point in their NPU and write nonsense, so they aren't on the
  list in `LargeModel.cpp`. llama.cpp is working on that (pull request 29740).
- With less than 6 GB of memory, and on all other phones, the processor does it. A free driver for Mali (malisx2 0.8.1) was tried on
  a Mali-G68: the tablet's kernel refused its work.

Six lines: Nothing Phone 3 (Snapdragon 8s Gen 4) processor 12.7 s, graphics chip 4.6 s. OnePlus Ace 5 (8 Gen 3) processor 14.9 s,
graphics chip 5.4 s, NPU 0.9 s.

To look at it: `SPEEDYNOTE_THOROUGH_LOG=1` says what is found and why not, `SPEEDYNOTE_ANY_NPU=1` ignores the list.

## A newer llama.cpp

`take_llama.sh` takes one. The release in `android/build-phone-parts.sh` has to be the same one. Afterwards: `--test-thorough`, and the bench on the same pages as before.
