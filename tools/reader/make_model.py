"""make_model.py <inference.yml> <model.ncnn.param> <model.ncnn.bin> <out> : one file of what the network reads with.

    "SNRD", version (1), then the sizes of three parts: the network's plan (text), its signs (UTF-8, one in a line), its
    weights. All numbers have 32 bits, the smallest byte first. Each part begins at a multiple of 16.
"""
import json, struct, sys


def signs(path):
    found, inside = [], False
    for line in open(path, encoding='utf8').read().split('\n'):
        if line.startswith('  character_dict:'):
            inside = True
        elif inside and line.startswith('  - '):
            sign = line[4:]
            if len(sign) > 1 and sign[0] == sign[-1] == "'":
                sign = sign[1:-1].replace("''", "'")
            elif len(sign) > 1 and sign[0] == '"':
                sign = json.loads(sign)
            found.append(sign)
        elif inside and line and not line.startswith('  '):
            inside = False
    return found + [' ']


parts = [open(sys.argv[2], 'rb').read() + b'\0', '\n'.join(signs(sys.argv[1])).encode(), open(sys.argv[3], 'rb').read()]
out = b'SNRD' + struct.pack('<4I', 1, *map(len, parts))
for part in parts:
    out += b'\0' * (-len(out) % 16) + part
open(sys.argv[4], 'wb').write(out)
print(len(signs(sys.argv[1])), 'signs,', len(out), 'bytes')
