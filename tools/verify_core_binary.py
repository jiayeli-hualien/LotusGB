#!/usr/bin/env python3
"""Validate and stage a platform-specific LotusGB or LotusGBA core artifact."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess


PLATFORMS = {
    'linux-x86_64': ('lotusgb_libretro.so', r'ELF 64-bit.*shared object.*x86-64'),
    'steam-deck-x86_64': ('lotusgb_libretro.so', r'ELF 64-bit.*shared object.*x86-64'),
    'linux-aarch64': ('lotusgb_libretro.so', r'ELF 64-bit.*shared object.*ARM aarch64'),
    'windows-x86_64': ('lotusgb_libretro.dll', r'PE32\+.*(x86-64|x86_64)'),
    'macos-arm64': ('lotusgb_libretro.dylib', r'Mach-O 64-bit.*arm64'),
    'android-arm64': ('lotusgb_libretro.so', r'ELF 64-bit.*shared object.*ARM aarch64'),
}


def info_display_version(info_text: str) -> str:
    """Return the .info display_version, rejecting a missing/empty one."""
    match = re.search(r'^display_version\s*=\s*"([^"]+)"', info_text, re.M)
    if not match:
        raise ValueError('core info must declare a non-empty display_version')
    return match.group(1)


def expected_core_version() -> str:
    """Release version from LOTUS_CORE_VERSION (tag form ok), else ''."""
    version = os.environ.get('LOTUS_CORE_VERSION', '').strip()
    return version[len('core-v'):] if version.startswith('core-v') else version


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def android_elf_checks(path: Path) -> dict:
    """Check 16 KiB LOAD alignment and dynamic dependencies of an Android ELF."""
    data = path.read_bytes()
    if data[:4] != b'\x7fELF' or data[4] != 2 or data[5] != 1:
        raise ValueError('not a 64-bit little-endian ELF')
    phoff = struct.unpack_from('<Q', data, 32)[0]
    phentsize, phnum = struct.unpack_from('<HH', data, 54)
    loads, dynamic = [], None
    for i in range(phnum):
        off = phoff + i * phentsize
        p_type, _flags, p_offset, p_vaddr, _paddr, p_filesz, _memsz, p_align = \
            struct.unpack_from('<IIQQQQQQ', data, off)
        if p_type == 1:  # PT_LOAD
            if p_offset % 0x4000 != p_vaddr % 0x4000:
                raise ValueError(
                    'LOAD segment mapping not 16 KiB congruent: '
                    f'offset {hex(p_offset)} vaddr {hex(p_vaddr)}')
            loads.append(p_align)
        elif p_type == 2:  # PT_DYNAMIC
            dynamic = (p_offset, p_filesz, loads.copy())
    if not loads or min(loads) < 0x4000:
        raise ValueError(f'LOAD alignment below 16 KiB: {[hex(a) for a in loads]}')
    needed = []
    if dynamic is None:
        raise ValueError('missing PT_DYNAMIC segment')
    dyn_off, dyn_size, _ = dynamic
    entries = [struct.unpack_from('<qQ', data, dyn_off + i * 16)
               for i in range(dyn_size // 16)]
    # Map virtual addresses to file offsets through PT_LOAD segments.
    segments = []
    for i in range(phnum):
        off = phoff + i * phentsize
        p_type, _f, p_offset, p_vaddr, _pa, p_filesz, _ms, _al = \
            struct.unpack_from('<IIQQQQQQ', data, off)
        if p_type == 1:
            segments.append((p_vaddr, p_offset, p_filesz))
    def to_offset(vaddr):
        for va, off, size in segments:
            if va <= vaddr < va + size:
                return off + (vaddr - va)
        raise ValueError('dynamic string table outside LOAD segments')
    strtab = next((v for t, v in entries if t == 5), None)  # DT_STRTAB
    if strtab is None:
        raise ValueError('missing DT_STRTAB entry')
    base = to_offset(strtab)
    for tag, val in entries:
        if tag == 1:  # DT_NEEDED
            end = data.index(b'\0', base + val)
            needed.append(data[base + val:end].decode())
    allowed = {'libm.so', 'libdl.so', 'libc.so'}
    if not set(needed) <= allowed:
        raise ValueError(f'unexpected dynamic dependencies: {needed}')
    return {'load_alignment': hex(min(loads)), 'needed': needed}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--platform', choices=sorted(PLATFORMS), required=True)
    parser.add_argument('--product', choices=['LotusGB', 'LotusGBA'], default='LotusGB')
    parser.add_argument('--core', type=Path, required=True)
    parser.add_argument('--info', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()

    core = args.core.resolve()
    info = args.info.resolve()
    output = args.output.resolve()
    if not core.is_file() or not info.is_file():
        parser.error('core and info files must exist')
    extensions = 'gba' if args.product == 'LotusGBA' else 'gb|gbc'
    info_text = info.read_text(encoding='utf-8')
    if f'supported_extensions = "{extensions}"' not in info_text:
        parser.error(f'core info must advertise {extensions}')
    try:
        core_version = info_display_version(info_text)
    except ValueError as exc:
        parser.error(str(exc))
    expected = expected_core_version()
    if expected and core_version != expected:
        parser.error(
            f'core info display_version {core_version!r} does not match '
            f'LOTUS_CORE_VERSION {expected!r}')

    description = subprocess.check_output(['file', '-b', str(core)], text=True).strip()
    filename, expected_format = PLATFORMS[args.platform]
    stem = f'{args.product.lower()}_libretro'
    filename = stem + Path(filename).suffix
    info_name = stem + '.info'
    if not re.search(expected_format, description, re.IGNORECASE):
        parser.error(f'expected {args.platform} binary format, got: {description}')
    android_checks = None
    if args.platform == 'android-arm64':
        try:
            android_checks = android_elf_checks(core)
        except (ValueError, struct.error) as exc:
            parser.error(f'Android ELF check failed: {exc}')

    output.mkdir(parents=True, exist_ok=True)
    staged_core = output / filename
    staged_info = output / info_name
    shutil.copyfile(core, staged_core)
    shutil.copyfile(info, staged_info)
    root = Path(__file__).resolve().parent.parent
    shutil.copyfile(root / 'LICENSE', output / 'LICENSE')
    libretro_header = root / 'src/libretro/include/libretro.h'
    header_notice = libretro_header.read_text(encoding='utf-8').split('*/', 1)[0] + '*/\n'
    (output / 'THIRD_PARTY_NOTICES.txt').write_text(
        'Vendored libretro API header notice:\n\n' + header_notice,
        encoding='utf-8',
    )
    manifest = {
        'product': f'{args.product} RetroArch libretro core',
        'platform': args.platform,
        'binary': filename,
        'binary_format': description,
        'supported_extensions': extensions.split('|'),
        'core_version': core_version,
        'core_sha256': sha256(staged_core),
        'info_sha256': sha256(staged_info),
        'device_verification': 'not performed by the build workflow',
    }
    if android_checks:
        manifest['android_elf'] = android_checks
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    (output / 'SHA256SUMS').write_text(
        f'{sha256(staged_core)}  {filename}\n{sha256(staged_info)}  {info_name}\n',
        encoding='ascii',
    )
    print(f'{args.platform}: {description}')
    print(f'core_sha256={manifest["core_sha256"]}')


if __name__ == '__main__':
    main()
