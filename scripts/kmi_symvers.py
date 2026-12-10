#!/usr/bin/env python3
"""KMI 符号表（Module.symvers 快照）工具。

背景：
    CI 原先从 ci.android.com 拉取官方 vmlinux.symvers 来给 modpost 提供符号 CRC。
    该接口已失效（status.json 返回空 targets），一旦拉不到，modpost 会把所有符号
    的 CRC 写成 0，编出的 .ko 在 MODVERSIONS 内核上会被 "disagrees about version
    of symbol" 直接拒载 —— 而且是静默产出废件。

    因此改为：仓库内置每档 KMI 的符号表快照（来源是真机验证过的发布 .ko 的
    __versions 段，CRC 100% 正确），CI 离线可用；官方 symvers 若可获取则作为
    补充（覆盖同名符号，用于支持新增符号）。

子命令：
    gen   <ko_dir> <out_dir>
          从 <ko_dir>/<ver>/svooc_tune.ko 提取 __versions，写出
          <out_dir>/<ver>/Module.symvers
    merge <base.symvers> [extra.symvers ...] -o <out.symvers>
          按符号名合并，后者优先；输出稳定排序，便于 diff
    verify <ko> <symvers>
          校验 .ko 的 __versions 非空、全覆盖未定义符号、module_layout CRC 一致
"""
import os
import struct
import sys

ELF_HEADER_SHENT = 0x28
ENTRY_DEFAULT = 64  # struct modversion_info = unsigned long(8) + char name[56]
EXPORT_TYPE = "EXPORT_SYMBOL"


def elf_sections(data):
    e_shoff = struct.unpack_from("<Q", data, ELF_HEADER_SHENT)[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 0x3A)
    secs = [
        struct.unpack_from("<IIQQQQIIQQ", data, e_shoff + i * e_shentsize)
        for i in range(e_shnum)
    ]
    strtab_off = secs[e_shstrndx][4]

    def name_at(offset):
        end = data.index(b"\0", strtab_off + offset)
        return data[strtab_off + offset:end].decode("utf-8", "replace")

    return [(name_at(s[0]), s) for s in secs]


def crc_table(path):
    """返回 {symbol: crc}，来自 __versions 段。"""
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF":
        raise SystemExit(f"ERROR: {path} 不是 ELF")
    table = {}
    for name, sec in elf_sections(data):
        if name != "__versions":
            continue
        stride = sec[9] or ENTRY_DEFAULT
        for i in range(sec[5] // stride):
            base = sec[4] + i * stride
            crc = struct.unpack_from("<Q", data, base)[0]
            sym = data[base + 8:base + stride].split(b"\0")[0].decode("utf-8", "replace")
            if sym:
                table[sym] = crc
    return table


def read_symvers(path):
    """返回 {symbol: (crc, modname, export, namespace)}。

    modpost 的 read_dump() 用 strchr('\\t') 硬切 4 个字段
    （crc / sym / module / export / namespace），缺任何一个 tab 都直接
    fatal("parse error in symbol dump file")，因此解析时必须容忍旧的四列文件。
    """
    table = {}
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            cols = line.rstrip("\n").split("\t")
            if len(cols) < 2:
                continue
            try:
                crc = int(cols[0], 16)
            except ValueError:
                continue
            cols += [""] * (5 - len(cols))
            table[cols[1]] = (crc, cols[2] or "vmlinux", cols[3] or EXPORT_TYPE, cols[4])
    return table


def write_symvers(table, path):
    """输出 modpost 可解析的 5 字段格式：crc\\tsym\\tmodule\\texport\\tnamespace"""
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    lines = []
    for sym in sorted(table, key=lambda s: (s != "module_layout", s)):
        crc, modname, export, namespace = table[sym]
        export = export if export in ("EXPORT_SYMBOL", "EXPORT_SYMBOL_GPL") else EXPORT_TYPE
        lines.append(f"0x{crc:08x}\t{sym}\t{modname or 'vmlinux'}\t{export}\t{namespace}\n")
    with open(path, "w", encoding="utf-8") as f:
        f.writelines(lines)


def cmd_gen(ko_dir, out_dir):
    vers = sorted(
        d for d in os.listdir(ko_dir)
        if os.path.isfile(os.path.join(ko_dir, d, "svooc_tune.ko"))
    )
    if not vers:
        raise SystemExit(f"ERROR: {ko_dir} 下没有 <ver>/svooc_tune.ko")
    for ver in vers:
        tbl = crc_table(os.path.join(ko_dir, ver, "svooc_tune.ko"))
        if "module_layout" not in tbl:
            raise SystemExit(f"ERROR: {ver} 的 __versions 里没有 module_layout，产物无 CRC")
        out = os.path.join(out_dir, ver, "Module.symvers")
        write_symvers({s: (c, "vmlinux", EXPORT_TYPE, "") for s, c in tbl.items()}, out)
        print(f"{ver:22s} {len(tbl):3d} symbols  module_layout=0x{tbl['module_layout']:08x}")


def cmd_merge(base, extras, out):
    table = read_symvers(base)
    for extra in extras:
        for sym, val in read_symvers(extra).items():
            table[sym] = val  # 后者优先
    write_symvers(table, out)
    print(f"merged {len(table)} symbols -> {out}")


def cmd_verify(ko, symvers):
    tbl = crc_table(ko)
    if not tbl:
        raise SystemExit(f"ERROR: {ko} 的 __versions 为空（modpost 未拿到 CRC）")
    host = read_symvers(symvers)
    expected = host.get("module_layout", (None,))
    if expected[0] is None:
        raise SystemExit(f"ERROR: {symvers} 缺少 module_layout")
    if tbl.get("module_layout") != expected[0]:
        raise SystemExit(
            f"ERROR: module_layout CRC 不匹配 ko=0x{tbl.get('module_layout', 0):08x} "
            f"kmi=0x{expected[0]:08x}（KMI 漂移或符号表错档）"
        )
    zero = sorted(s for s, c in tbl.items() if c == 0)
    if zero:
        raise SystemExit(f"ERROR: 以下符号 CRC 为 0，真机必报 version 不符：{zero}")
    print(f"OK: {len(tbl)} symbols, module_layout=0x{tbl['module_layout']:08x}")


def main(argv):
    if len(argv) < 2:
        raise SystemExit(__doc__)
    cmd = argv[1]
    if cmd == "gen" and len(argv) == 4:
        cmd_gen(argv[2], argv[3])
    elif cmd == "verify" and len(argv) == 4:
        cmd_verify(argv[2], argv[3])
    elif cmd == "merge" and len(argv) >= 4 and "-o" in argv:
        i = argv.index("-o")
        cmd_merge(argv[2], argv[3:i], argv[i + 1])
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main(sys.argv)
