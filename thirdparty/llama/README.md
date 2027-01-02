# llama.cpp, as SpeedyNote uses it

From <https://github.com/ggml-org/llama.cpp>, version in `VERSION`. MIT licence, see `LICENSE.txt`.

It calculates the large network that reads handwriting and formulas when somebody asks for "Read thoroughly"
(`source/thorough`). Here is ggml with its code for processors, Vulkan and Metal, `llama`, and `mtmd` for pictures.

Of the networks that llama.cpp knows, only PaddleOCR-VL is here. Changed by us:

- `tools/thorough/trim_llama.py` leaves out the files of the other networks, their entries in `src/llama-model.cpp` and
  `mtmd/mtmd-graph.cpp`, and the code for processors that we don't build for (SpacemiT, KleidiAI).
- `left-out-text.cpp` and `left-out-pictures.cpp` are ours. They stand for the functions of those networks that the rest still
  names. If a newer llama.cpp names others, the linker says which.
- `tools/thorough/windows-arm.patch`: versions for the processors of Windows on ARM.
- `CMakeLists.txt` is ours.

`tools/thorough/take_llama.sh` takes a newer version. For CUDA or ROCm, which aren't here, give CMake a whole copy:
`-DSPEEDYNOTE_LLAMA_SOURCE=<folder> -DGGML_CUDA=ON`.
