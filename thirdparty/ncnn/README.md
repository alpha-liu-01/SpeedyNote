# ncnn, as SpeedyNote uses it

From <https://github.com/Tencent/ncnn> at 7e36d25cb153092ba87a60530455c7376fedf452 (October 2026). BSD 3-Clause, see
`LICENSE.txt`, which also has the licences of the parts from others.

It calculates the network that reads handwriting (`source/ocr/LineReader.cpp`). Here are only those of its files that a
build for one of our systems needs, unchanged. `options.cmake` is ours: on the processor, with one thread, 32 bit floating
point, and only the layers of that network. So every ARM processor runs the same code and gives the same text.

`tools/reader/take_ncnn.sh` takes them from a newer version.
