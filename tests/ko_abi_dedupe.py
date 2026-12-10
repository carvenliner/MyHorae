#!/usr/bin/env python3
"""ABI 去重校验：两个 .ko 的 __versions 符号 CRC 表完全相同 => 冗余档，应合并。

用法：python3 tests/ko_abi_dedupe.py <ko_root_dir>
ko_root_dir 下应为 <tag>/svooc_tune.ko 结构。
不同代际 / 不同页大小 / 不同 KMI 的 CRC 表必然不同，因此本检查零误报。
"""
import hashlib
import os
import struct
import sys

ENTRY_DEFAULT = 64  # struct modversion_info = unsigned long(8) + char name[56]


def symbol_crc_table(path):
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF":
        raise SystemExit(f"ERROR: {path} 不是 ELF")
    e_shoff = struct.unpack_from("<Q", data, 0x28)[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 0x3A)
    sections = [
        struct.unpack_from("<IIQQQQIIQQ", data, e_shoff + i * e_shentsize)
        for i in range(e_shnum)
    ]
    strtab_off = sections[e_shstrndx][4]

    def name_at(offset):
        end = data.index(b"\0", strtab_off + offset)
        return data[strtab_off + offset:end].decode("utf-8", "replace")

    table = {}
    for sec in sections:
        if name_at(sec[0]) != "__versions":
            continue
        stride = sec[9] or ENTRY_DEFAULT
        for i in range(sec[5] // stride):
            base = sec[4] + i * stride
            crc = struct.unpack_from("<Q", data, base)[0]
            sym = data[base + 8:base + stride].split(b"\0")[0].decode("utf-8", "replace")
            table[sym] = crc
    return table


def main(root):
    seen = {}
    dup = False
    count = 0
    for tag in sorted(os.listdir(root)):
        ko = os.path.join(root, tag, "svooc_tune.ko")
        if not os.path.isfile(ko):
            continue
        count += 1
        table = symbol_crc_table(ko)
        digest = hashlib.sha1(
            repr(sorted(table.items())).encode()
        ).hexdigest()
        if digest in seen:
            print(f"ERROR: {tag} 与 {seen[digest]} 的符号 CRC 表完全相同（冗余档，请合并）")
            dup = True
        else:
            seen[digest] = tag
        print(
            f"  {tag:16} symbols={len(table):3d} "
            f"module_layout=0x{table.get('module_layout', 0):08x}"
        )
    if dup:
        return 1
    print(f"ABI 去重通过：{count} 档互不重复")
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    sys.exit(main(sys.argv[1]))
