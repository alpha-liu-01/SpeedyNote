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

The app tries each chip once with a small picture. It takes the fastest one that reads it right.

## A newer llama.cpp

`take_llama.sh` takes one. Afterwards: `--test-thorough`, and the bench on the same pages as before.
