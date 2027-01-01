#!/usr/bin/env python3
"""Minimal tests for Android ELF checks in verify_core_binary."""
import struct
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from verify_core_binary import android_elf_checks, info_display_version


def make_elf(align=0x4000, needed=b'libc.so', congruent=True,
             dynamic=True, strtab=True):
    # Layout: ELF header (64) + 2 phdrs (112) at 0, dynamic+strtab at 0x4000.
    dyn_off = 0x4000
    strings = b'\0' + needed + b'\0'
    strtab_off = dyn_off + 48
    data = bytearray(strtab_off + len(strings))
    data[:4] = b'\x7fELF'
    data[4], data[5] = 2, 1
    struct.pack_into('<Q', data, 32, 64)          # e_phoff
    struct.pack_into('<HH', data, 54, 56, 2)      # phentsize, phnum
    vaddr = 0 if congruent else 0x1000
    # PT_LOAD covering whole file
    struct.pack_into('<IIQQQQQQ', data, 64,
                     1, 5, 0, vaddr, vaddr, len(data), len(data), align)
    # PT_DYNAMIC
    struct.pack_into('<IIQQQQQQ', data, 64 + 56,
                     2 if dynamic else 0, 4, dyn_off, vaddr + dyn_off,
                     vaddr + dyn_off, 48, 48, 8)
    entries = [(5 if strtab else 14, vaddr + strtab_off),
               (1, 1), (0, 0)]  # STRTAB, NEEDED, NULL
    for i, (tag, val) in enumerate(entries):
        struct.pack_into('<qQ', data, dyn_off + i * 16, tag, val)
    data[strtab_off:strtab_off + len(strings)] = strings
    return bytes(data)


def check(data):
    with tempfile.NamedTemporaryFile(delete=False) as f:
        f.write(data)
        path = Path(f.name)
    try:
        return android_elf_checks(path)
    finally:
        path.unlink()


def expect_fail(data, label):
    try:
        check(data)
    except ValueError:
        return
    raise AssertionError(f'{label}: expected ValueError')


def main():
    result = check(make_elf())
    if result['needed'] != ['libc.so']:
        raise AssertionError(result)
    expect_fail(make_elf(align=0x1000), 'alignment below 16 KiB')
    expect_fail(make_elf(congruent=False), 'non-congruent mapping')
    expect_fail(make_elf(needed=b'libevil.so'), 'disallowed dependency')
    expect_fail(make_elf(dynamic=False), 'missing PT_DYNAMIC')
    expect_fail(make_elf(strtab=False), 'missing DT_STRTAB')
    if info_display_version('display_version = "0.1.7"\n') != '0.1.7':
        raise AssertionError('incorrect numeric display version')
    if info_display_version('display_version = "dev"\n') != 'dev':
        raise AssertionError('incorrect development display version')
    for bad in ('', 'display_version = ""\n', 'display_version = 0.1.7\n'):
        try:
            info_display_version(bad)
        except ValueError:
            pass
        else:
            raise AssertionError(f'expected ValueError for {bad!r}')
    print('verify_core_binary android ELF and info version tests passed')


if __name__ == '__main__':
    main()
