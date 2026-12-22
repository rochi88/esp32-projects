#!/usr/bin/env python3
"""Turn a TFLite-Micro C array source (e.g. person_detect_model_data.cc from
espressif/esp-tflite-micro, Apache-2.0) into a raw .tflite flatbuffer.

The firmware embeds model/person_detect.tflite via EMBED_FILES, so swapping in
a retrained model is just: produce a .tflite, drop it in model/, rebuild.

Usage: extract_model.py <model_data.cc> <out.tflite>
"""
import re
import sys


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    src = open(sys.argv[1], encoding="utf-8").read()
    body = src[src.index("= {") + 3 : src.index("};")]
    data = bytes(int(h, 16) for h in re.findall(r"0x([0-9a-fA-F]{2})", body))
    m = re.search(r"_len\s*=\s*(\d+)", src)
    if m and int(m.group(1)) != len(data):
        print(f"length mismatch: parsed {len(data)}, declared {m.group(1)}", file=sys.stderr)
        return 1
    if data[4:8] != b"TFL3":
        print("not a TFLite flatbuffer (missing TFL3 identifier)", file=sys.stderr)
        return 1
    open(sys.argv[2], "wb").write(data)
    print(f"wrote {len(data)} bytes to {sys.argv[2]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
