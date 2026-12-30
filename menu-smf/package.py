#!/usr/bin/env python3
"""Zips OMR-Menu-SMF for a mod manager: one DLL, its readme and the licence texts. No installer: it has no options.

  python package.py                       # the DLL from build\\windows\\x64\\release
  python package.py --dll PATH --version 1.0.0 [--archive DIR]

Output: ../dist/release/OMR-Menu-SMF-<version>.zip with
  SKSE/Plugins/OMR-Menu-SMF.dll
  SKSE/Plugins/OMR-Menu-SMF/README.txt, THIRD-PARTY.txt, LGPL-2.1.txt
  SKSE/Plugins/OMR-Menu-SMF/source.zip   everything this DLL is built from (what the LGPL header asks for): unpack, run menu-smf/build.bat
and a copy in the archive folder (OMR_ARCHIVE_DIR) when that folder exists.
"""
import argparse, io, os, re, shutil, sys, zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
NAME = 'OMR-Menu-SMF'


def exports(data):
    """Names a 64-bit DLL exports (enough to tell that this is the plugin and not something else)."""
    import struct
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    count = struct.unpack_from('<H', data, pe + 6)[0]
    opt = pe + 24
    if struct.unpack_from('<H', data, opt)[0] != 0x20B:
        return None
    rva = struct.unpack_from('<I', data, opt + 112)[0]
    first = opt + struct.unpack_from('<H', data, pe + 20)[0]
    sections = [struct.unpack_from('<IIII', data, first + i * 40 + 8) for i in range(count)]

    def offset(address):
        for size, start, _raw, raw in sections:
            if start <= address < start + max(size, 1):
                return address - start + raw
        raise ValueError('address outside the file')

    table = offset(rva)
    number, names = struct.unpack_from('<I', data, table + 24)[0], struct.unpack_from('<I', data, table + 32)[0]
    out = []
    for i in range(number):
        at = offset(struct.unpack_from('<I', data, offset(names) + 4 * i)[0])
        out.append(data[at:data.index(b'\0', at)].decode('ascii', 'replace'))
    return out


# what the DLL is built from, laid out as in the repository (xmake.lua uses ../src and ../extern)
SOURCES = ['menu-smf/xmake.lua', 'menu-smf/build.bat', 'menu-smf/package.py', 'menu-smf/README.md', 'menu-smf/src/main.cpp',
           'menu-smf/src/editor.inl', 'menu-smf/src/pages.inl', 'menu-smf/include/SKSEMenuFramework.h', 'menu-smf/licenses/THIRD-PARTY.md',
           'menu-smf/licenses/SKSEMenuFramework-header-LGPL-2.1.txt', 'src/OMR_API.h', 'extern/nlohmann/json.hpp', 'extern/nlohmann/LICENSE.MIT']


def source_zip():
    data = io.BytesIO()
    with zipfile.ZipFile(data, 'w', zipfile.ZIP_DEFLATED) as z:
        for rel in SOURCES:
            z.write(HERE.parent / rel, rel)
    return data.getvalue()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--dll', default=str(HERE / f'build/windows/x64/release/{NAME}.dll'))
    ap.add_argument('--version', default=None)
    ap.add_argument('--out', default=str(HERE.parent / 'dist/release'))
    ap.add_argument('--archive', default=os.environ.get('OMR_ARCHIVE_DIR'))
    a = ap.parse_args()
    if not a.version:
        a.version = re.search(r"set_version\('(\d+\.\d+\.\d+)'\)", (HERE / 'xmake.lua').read_text(encoding='utf-8')).group(1)
    dll = Path(a.dll)
    if not dll.is_file():
        print(f'Missing {dll}: build it first (build.bat).', file=sys.stderr)
        return 1
    try:
        found = exports(dll.read_bytes())
    except Exception as e:  # not a DLL at all
        found = None
        print(f'{dll}: {e}', file=sys.stderr)
    need = {'SKSEPlugin_Load', 'SKSEPlugin_Query', 'SKSEPlugin_Version'}
    if not found or not need.issubset(found):
        print(f'error: {dll} is not the 64-bit {NAME} plugin (exports: {found}).', file=sys.stderr)
        return 1
    files = [
        (dll, f'SKSE/Plugins/{NAME}.dll'),
        (HERE / 'README.md', f'SKSE/Plugins/{NAME}/README.txt'),
        (HERE / 'licenses/THIRD-PARTY.md', f'SKSE/Plugins/{NAME}/THIRD-PARTY.txt'),
        (HERE / 'licenses/SKSEMenuFramework-header-LGPL-2.1.txt', f'SKSE/Plugins/{NAME}/LGPL-2.1.txt'),
    ]
    missing = [str(src) for src, _ in files if not src.is_file()] + [rel for rel in SOURCES if not (HERE.parent / rel).is_file()]
    listed = {p.relative_to(HERE.parent).as_posix() for p in (HERE / 'src').iterdir() if p.is_file()}
    missing += [f'{rel} (in src/, but not in SOURCES of package.py)' for rel in sorted(listed - set(SOURCES))]
    if missing:
        print('Missing inputs:\n  ' + '\n  '.join(missing), file=sys.stderr)
        return 1
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    target = out / f'{NAME}-{a.version}.zip'
    with zipfile.ZipFile(target, 'w', zipfile.ZIP_DEFLATED) as z:
        for src, rel in files:
            z.write(src, rel)
        z.writestr(f'SKSE/Plugins/{NAME}/source.zip', source_zip())
    print(f'{target} ({target.stat().st_size // 1024} KB): ' + ', '.join(rel for _, rel in files))
    archive = Path(a.archive) if a.archive else None
    if archive and archive.is_dir():
        shutil.copy2(target, archive / target.name)
        print(f'copied to {archive / target.name}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
