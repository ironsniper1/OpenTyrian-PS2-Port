#!/usr/bin/env python3
"""Build a bootable PlayStation 2 disc image without any other tools.

    make_ps2_iso.py opentyrian.elf data opentyrian.iso

Writes a plain ISO 9660 level 1 image: SYSTEM.CNF and the executable in the
root directory, and the game data in DATA.
"""
import os
import re
import struct
import sys

SECTOR = 2048
BOOT_NAME = "OTYR_021.00"  # Loaders expect the form of a product code.
DATE7 = bytes([126, 1, 1, 0, 0, 0, 0])
DATE17 = b"2026010100000000\0"


def both16(n):
    return struct.pack("<H", n) + struct.pack(">H", n)


def both32(n):
    return struct.pack("<I", n) + struct.pack(">I", n)


def sectors(size):
    return (size + SECTOR - 1) // SECTOR


def pad(data):
    return data + bytes(-len(data) % SECTOR)


def record(name, lba, size, is_dir):
    body = (b"\0" + both32(lba) + both32(size) + DATE7 +
            bytes([2 if is_dir else 0, 0, 0]) + both16(1) + bytes([len(name)]) + name)
    if len(name) % 2 == 0:
        body += b"\0"
    return bytes([len(body) + 1]) + body


def directory(own, parent, entries):
    """Records may not cross sector boundaries."""
    out = b""
    for rec in [record(b"\0", *own, True), record(b"\1", *parent, True)] + entries:
        if len(out) % SECTOR + len(rec) > SECTOR:
            out = pad(out)
        out += rec
    return pad(out)


def path_table(order, root_lba, data_lba):
    lba = lambda n: struct.pack(order + "I", n)
    num = lambda n: struct.pack(order + "H", n)
    return (bytes([1, 0]) + lba(root_lba) + num(1) + b"\0\0" +
            bytes([4, 0]) + lba(data_lba) + num(1) + b"DATA")


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    elf_path, data_dir, iso_path = sys.argv[1:]

    if not os.path.isdir(data_dir):
        sys.exit("error: no directory '%s' with the Tyrian 2.1 data files (see README.md)" % data_dir)

    data_files = []
    for name in sorted(os.listdir(data_dir), key=str.upper):
        path = os.path.join(data_dir, name)
        if not os.path.isfile(path):
            continue
        if re.search(r"\.(exe|com|bat|zip|sav|cfg)$", name, re.I):
            continue  # of no use to the game
        if not re.fullmatch(r"[^\s./\\:;*?\"<>|]{1,8}(\.[^\s./\\:;*?\"<>|]{1,3})?", name.upper()):
            print("skipping '%s': not an 8.3 name" % name)
            continue
        with open(path, "rb") as f:
            data_files.append((name.upper(), f.read()))

    if "TYRIAN1.LVL" not in (name for name, _ in data_files):
        sys.exit("error: '%s' does not contain the Tyrian 2.1 data files" % data_dir)

    with open(elf_path, "rb") as f:
        elf = f.read()

    cnf = ("BOOT2 = cdrom0:\\%s;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n" % BOOT_NAME).encode()

    iso_name = lambda name: ((name if "." in name else name + ".") + ";1").encode()

    def data_directory(lba_of):
        return [record(iso_name(name), lba_of[i], len(content), False)
                for i, (name, content) in enumerate(data_files)]

    # Sizes do not depend on positions, so lay out with dummy positions first.
    data_dir_size = len(directory((0, 0), (0, 0), data_directory([0] * len(data_files))))

    path_le, path_be = 18, 19
    root_lba = 20
    data_lba = root_lba + 1
    cnf_lba = data_lba + sectors(data_dir_size)
    elf_lba = cnf_lba + 1
    next_lba = elf_lba + sectors(len(elf))
    lbas = []
    for _, content in data_files:
        lbas.append(next_lba)
        next_lba += max(1, sectors(len(content)))
    # Drives read ahead past the last file.
    total = (next_lba + 150 + 15) // 16 * 16

    root = (root_lba, SECTOR)
    root_records = [
        record(b"DATA", data_lba, data_dir_size, True),
        record(iso_name(BOOT_NAME), elf_lba, len(elf), False),
        record(b"SYSTEM.CNF;1", cnf_lba, len(cnf), False),
    ]
    table_size = len(path_table("<", root_lba, data_lba))

    pvd = b"\1CD001\1\0"
    pvd += b"PLAYSTATION".ljust(32) + b"OPENTYRIAN".ljust(32) + bytes(8)
    pvd += both32(total) + bytes(32) + both16(1) + both16(1) + both16(SECTOR)
    pvd += both32(table_size) + struct.pack("<II", path_le, 0) + struct.pack(">II", path_be, 0)
    pvd += record(b"\0", *root, True)
    pvd += b"OPENTYRIAN".ljust(128) + b" " * 128 + b" " * 128 + b"PLAYSTATION".ljust(128)
    pvd += b" " * 37 * 3
    pvd += DATE17 + DATE17 + b"0" * 16 + b"\0" + DATE17
    pvd += b"\1\0"

    with open(iso_path, "wb") as f:
        def put(lba, data):
            f.seek(lba * SECTOR)
            f.write(pad(data))

        put(16, pvd)
        put(17, b"\xffCD001\1")
        put(path_le, path_table("<", root_lba, data_lba))
        put(path_be, path_table(">", root_lba, data_lba))
        put(root_lba, directory(root, root, root_records))
        put(data_lba, directory((data_lba, data_dir_size), root, data_directory(lbas)))
        put(cnf_lba, cnf)
        put(elf_lba, elf)
        for lba, (_, content) in zip(lbas, data_files):
            put(lba, content)
        f.truncate(total * SECTOR)

    print("%s: %d files, %.1f MiB" % (iso_path, len(data_files) + 2, total * SECTOR / 1048576))


if __name__ == "__main__":
    main()
