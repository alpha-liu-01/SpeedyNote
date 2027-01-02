#!/usr/bin/env python3
"""trim_llama.py : leaves out of thirdparty/llama what belongs to other networks than PaddleOCR-VL, and to processors
that we don't build for. take_llama.sh runs it. It stops if llama.cpp looks different from what it knows."""
import pathlib, re, shutil, sys

root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else 'thirdparty/llama')

# Those of PaddleOCR-VL, and what they or the code for all networks use
TEXT = {'models.h', 'paddleocr.cpp', 'ernie4-5.cpp'}
PICTURES = {'models.h', 'paddleocr.cpp'}


def only(file, function, case, rest):
    """In the one switch of a function: only this case and the default"""
    path = root / file
    text = path.read_text()
    start = text.index(function)
    begin = text.index('        case ', start)
    end = text.index('        default:', begin)
    found = re.findall(rf'        case {case}:\n{rest}', text[begin:end])
    if len(found) != 1:
        sys.exit(f'{file}: not one {case}, but {len(found)}')
    path.write_text(text[:begin] + '        // (SpeedyNote: the other networks are left out, see tools/thorough/trim_llama.py)\n' + found[0] + text[end:])


def keep(folder, names):
    missing = names - {f.name for f in (root / folder).iterdir()}
    if missing:
        sys.exit(f'{folder}: where is {missing}?')
    for file in (root / folder).iterdir():
        if file.name not in names:
            file.unlink()


only('src/llama-model.cpp', 'static llama_model * llama_model_mapping(', 'LLM_ARCH_PADDLEOCR', r'            return new \w+\(params\);\n')
only('mtmd/mtmd-graph.cpp', 'std::unique_ptr<mtmd_graph> mtmd_get_graph_builder(', 'PROJECTOR_TYPE_PADDLEOCR',
     r'            \{\n                builder = [^\n]*\n            \} break;\n')
keep('src/models', TEXT)
keep('mtmd/models', PICTURES)
keep('mtmd/debug', {'mtmd-debug.h'})
for folder in ('spacemit', 'kleidiai'):  # both only with an option that we don't use
    shutil.rmtree(root / 'ggml/src/ggml-cpu' / folder)
