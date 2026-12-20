#!/usr/bin/env python3
"""Packs an installed OpenSARAC (cmake --install <build> --prefix <prefix>) into a release archive.

  macOS:   OpenSARAC-<ver>-macos<min>-<arch>.zip  OpenSARAC.app (client, its dylibs in Contents/Frameworks, its own
           texts in Contents/Resources/config/lang) and
           sarac_server/ (bin, lib with its dylibs, share/opensarac/config/server)
  Linux:   OpenSARAC-<ver>-linux-<arch>.tar.gz  the install prefix (bin, lib, share)
  Windows: OpenSARAC-<ver>-windows-<arch>.zip   the install prefix (bin with the DLLs, share)

Before archiving, the staged tree is checked for the programs, the server rule files and the own texts of every
language (LANGS; without them the client shows only placeholder keys), and on Windows and Linux for libraries that are
neither in the package nor part of the system. Every archive also holds README.md, LICENSE, NOTICE.md and CHANGELOG.md at the top. A line "<sha256>  <name>" is
appended to <out>/SHA256SUMS. On macOS the dylibs outside the system are copied and their references rewritten
(otool/install_name_tool), then everything is signed ad hoc (codesign -s -); real signing is not part of this script.

Usage: package_release.py --prefix DIR --out DIR --version X.Y.Z [--platform macos|linux|windows] [--arch NAME]
                          [--macos-min MAJOR]
On macOS the bundled Homebrew libraries need the macOS version they were built on, so the package's minimum macOS
(LSMinimumSystemVersion and the <min> in the name) is the build machine's major version unless --macos-min says so.
"""
import argparse
import hashlib
import os
import platform
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import zipfile

DOCS = ('README.md', 'LICENSE', 'NOTICE.md', 'CHANGELOG.md')
LANGS = ('en.cfg', 'de.cfg')  # config/lang (core/own_texts.h)


def run(*cmd):
    return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout


# ---- macOS: dylib bundling ----

def is_system(path):
    return path.startswith('/usr/lib/') or path.startswith('/System/')


def deps_of(binary):
    """the libraries a Mach-O file loads (first line of otool -L is the file itself / its id)"""
    out = run('otool', '-L', binary).splitlines()[1:]
    return [line.strip().split(' (')[0] for line in out if line.strip()]


def rpaths_of(binary):
    lines = run('otool', '-l', binary).splitlines()
    rp = []
    for i, line in enumerate(lines):
        if line.strip() == 'cmd LC_RPATH':
            for j in range(i + 1, min(i + 4, len(lines))):
                parts = lines[j].split()
                if parts and parts[0] == 'path':
                    rp.append(parts[1])
    return rp


def resolve(ref, loader, rpaths):
    """the file behind a load command, or None for system libraries / not found"""
    if is_system(ref):
        return None
    if ref.startswith('@rpath/'):
        name = ref[len('@rpath/'):]
        for rp in rpaths:
            rp = rp.replace('@loader_path', os.path.dirname(loader)).replace('@executable_path', os.path.dirname(loader))
            cand = os.path.join(rp, name)
            if os.path.exists(cand):
                return os.path.realpath(cand)
        for base in ('/opt/homebrew/lib', '/usr/local/lib'):
            cand = os.path.join(base, name)
            if os.path.exists(cand):
                return os.path.realpath(cand)
        sys.exit(f'cannot resolve {ref} of {loader}')
    if ref.startswith('@loader_path/'):
        return os.path.realpath(os.path.join(os.path.dirname(loader), ref[len('@loader_path/'):]))
    if ref.startswith('@'):
        return None
    return os.path.realpath(ref) if os.path.exists(ref) else None


def bundle_dylibs(exe, libdir, exe_ref_prefix):
    """copy every non-system dylib exe needs (transitively) into libdir; exe refers to them as
    exe_ref_prefix/<name>, the dylibs among themselves as @loader_path/<name>"""
    os.makedirs(libdir, exist_ok=True)
    todo, done = [(exe, True)], set()
    while todo:
        f, is_exe = todo.pop()
        if f in done:
            continue
        done.add(f)
        rpaths = rpaths_of(f)
        for ref in deps_of(f):
            src = resolve(ref, f, rpaths)
            if not src:
                continue
            name = os.path.basename(ref)
            dst = os.path.join(libdir, name)
            if not os.path.exists(dst):
                shutil.copy2(src, dst)
                os.chmod(dst, 0o755)
                run('install_name_tool', '-id', f'@loader_path/{name}', dst)
                todo.append((dst, False))
            new = f'{exe_ref_prefix}/{name}' if is_exe else f'@loader_path/{name}'
            if ref != new:
                run('install_name_tool', '-change', ref, new, f)
    for f in sorted(done):
        subprocess.run(['codesign', '--force', '-s', '-', f], check=True, capture_output=True)


def macos_layout(prefix, stage, version, macos_min):
    app = os.path.join(stage, 'OpenSARAC.app', 'Contents')
    os.makedirs(os.path.join(app, 'MacOS'))
    exe = os.path.join(app, 'MacOS', 'opensarac')
    shutil.copy2(os.path.join(prefix, 'bin', 'opensarac'), exe)
    with open(os.path.join(app, 'Info.plist'), 'wb') as fp:
        plistlib.dump({'CFBundleName': 'OpenSARAC', 'CFBundleDisplayName': 'OpenSARAC',
                       'CFBundleIdentifier': 'org.opensarac.client', 'CFBundleExecutable': 'opensarac',
                       'CFBundlePackageType': 'APPL', 'CFBundleShortVersionString': version,
                       'CFBundleVersion': version, 'LSMinimumSystemVersion': f'{macos_min}.0',
                       'NSHighResolutionCapable': True}, fp)
    bundle_dylibs(exe, os.path.join(app, 'Frameworks'), '@executable_path/../Frameworks')
    # the own on-screen texts per language (core/own_texts.h: ../Resources/config/lang next to the program)
    shutil.copytree(os.path.join(prefix, 'share', 'opensarac', 'config', 'lang'),
                    os.path.join(app, 'Resources', 'config', 'lang'))
    subprocess.run(['codesign', '--force', '-s', '-', os.path.join(stage, 'OpenSARAC.app')], check=True,
                   capture_output=True)
    srv = os.path.join(stage, 'sarac_server')
    os.makedirs(os.path.join(srv, 'bin'))
    sexe = os.path.join(srv, 'bin', 'sarac_server')
    shutil.copy2(os.path.join(prefix, 'bin', 'sarac_server'), sexe)
    bundle_dylibs(sexe, os.path.join(srv, 'lib'), '@executable_path/../lib')
    shutil.copytree(os.path.join(prefix, 'share', 'opensarac'), os.path.join(srv, 'share', 'opensarac'))


def check_stage(stage, plat):  # A302
    """Required files of the staged package; exits with the list of the missing ones."""
    exe = '.exe' if plat == 'windows' else ''
    if plat == 'macos':
        app = 'OpenSARAC.app/Contents'
        need = [f'{app}/MacOS/opensarac', f'{app}/Info.plist', 'sarac_server/bin/sarac_server']
        need += [f'{app}/Resources/config/lang/{n}' for n in LANGS]
        share = 'sarac_server/share/opensarac/config'
    else:
        need = [f'bin/opensarac{exe}', f'bin/sarac_server{exe}']
        share = 'share/opensarac/config'
    need += [f'{share}/lang/{n}' for n in LANGS] + [f'{share}/server/prices.cfg']
    need += list(DOCS)
    missing = [n for n in need if not os.path.isfile(os.path.join(stage, n)) or
               os.path.getsize(os.path.join(stage, n)) == 0]
    if missing:
        sys.exit('package incomplete, missing: ' + ', '.join(missing))
    if plat == 'windows':
        check_windows_dlls(os.path.join(stage, 'bin'))
    elif plat == 'linux':
        check_linux_libs(stage)


# ---- what the programs load: anything that is neither in the package nor part of the system stops the packaging ----

# Windows 10 and later; everything else has to lie beside the programs
WINDOWS_DLLS = {'advapi32', 'bcrypt', 'cfgmgr32', 'comctl32', 'comdlg32', 'crypt32', 'cryptbase', 'dbghelp', 'dnsapi', 'dwmapi',
                'gdi32', 'hid', 'imm32', 'iphlpapi', 'kernel32', 'mswsock', 'ncrypt', 'ntdll', 'ole32', 'oleaut32',
                'powrprof', 'psapi', 'rpcrt4', 'secur32', 'setupapi', 'shell32', 'shlwapi', 'user32', 'userenv',
                'uxtheme', 'version', 'winhttp', 'winmm', 'ws2_32'}
# Linux: the libraries README.md asks for, and the C/C++ runtime
LINUX_LIBS = {'libc.so.6', 'libm.so.6', 'libpthread.so.0', 'libdl.so.2', 'librt.so.1', 'libgcc_s.so.1', 'libstdc++.so.6',
              'ld-linux-x86-64.so.2', 'ld-linux-aarch64.so.1', 'libssl.so.3', 'libcrypto.so.3', 'libsqlite3.so.0'}
LINUX_GLIBC = (2, 38)  # named in README.md


def pe_imports(path):
    """(machine, imported DLL names) of a PE file, delay-loaded ones included"""
    with open(path, 'rb') as fp:
        d = fp.read()
    pe = struct.unpack_from('<I', d, 0x3C)[0]
    if d[:2] != b'MZ' or d[pe:pe + 4] != b'PE\0\0':
        sys.exit(f'{path} is not a PE file')
    machine, nsec = struct.unpack_from('<HH', d, pe + 4)
    opt_size = struct.unpack_from('<H', d, pe + 20)[0]
    opt = pe + 24
    dirs = opt + (112 if struct.unpack_from('<H', d, opt)[0] == 0x20B else 96)
    secs = [struct.unpack_from('<IIII', d, opt + opt_size + 40 * i + 8) for i in range(nsec)]

    def off(rva):
        for vsize, va, rsize, raw in secs:
            if va <= rva < va + max(vsize, rsize):
                return rva - va + raw
        sys.exit(f'{path}: bad address {rva:#x}')

    names = set()
    for index, size, field in ((1, 20, 12), (13, 32, 4)):  # import table, delay import table
        rva = struct.unpack_from('<I', d, dirs + 8 * index)[0]
        p = off(rva) if rva else None
        while p is not None:
            name = struct.unpack_from('<I', d, p + field)[0]
            if not name:
                break
            o = off(name)
            names.add(d[o:d.index(b'\0', o)].decode('ascii').lower())
            p += size
    return machine, names


def check_windows_dlls(bindir):
    have = {n.lower(): os.path.join(bindir, n) for n in os.listdir(bindir) if n.lower().endswith(('.exe', '.dll'))}
    machines, bad = {}, []
    for name, path in sorted(have.items()):
        machine, imports = pe_imports(path)
        machines[name] = machine
        for i in sorted(imports):
            if i not in have and i.rsplit('.', 1)[0] not in WINDOWS_DLLS and not i.startswith(('api-ms-win-', 'ext-ms-')):
                bad.append(f'{name} needs {i}')
    bad += [f'{n} is for another processor ({m:#x})' for n, m in machines.items() if m != machines['opensarac.exe']]
    if bad:
        sys.exit('package incomplete: ' + '; '.join(bad))


def check_linux_libs(stage):
    readelf = shutil.which('readelf') or shutil.which('llvm-readelf') or sys.exit('readelf not found')
    files = [os.path.join(stage, 'bin', n) for n in ('opensarac', 'sarac_server')]
    have = set()
    for root, _, names in os.walk(os.path.join(stage, 'lib')):
        for n in names:
            if '.so' in n:
                have.add(n)
                files.append(os.path.join(root, n))
    bad = []
    for f in files:
        name = os.path.basename(f)
        for lib in re.findall(r'\(NEEDED\).*\[(.+?)\]', run(readelf, '-dW', f)):
            if lib not in have and lib not in LINUX_LIBS:
                bad.append(f'{name} needs {lib}')
        need = max((tuple(map(int, v.split('.'))) for v in re.findall(r'GLIBC_(\d+\.\d+)', run(readelf, '-VW', f))),
                   default=(0, 0))
        if need > LINUX_GLIBC:
            bad.append(f'{name} needs glibc {need[0]}.{need[1]}')
    if bad:
        sys.exit('package incomplete: ' + '; '.join(bad))


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as fp:
        for chunk in iter(lambda: fp.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--prefix', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--version', required=True)
    ap.add_argument('--platform', default={'Darwin': 'macos', 'Windows': 'windows'}.get(platform.system(), 'linux'))
    ap.add_argument('--arch', default=platform.machine().lower().replace('amd64', 'x86_64'))
    ap.add_argument('--macos-min', default=(platform.mac_ver()[0] or '0').split('.')[0],
                    help='minimum macOS major version (default: that of this machine)')
    ap.add_argument('--docs', default='.', help='directory with README.md, LICENSE, NOTICE.md, CHANGELOG.md')
    a = ap.parse_args()

    plat = f'macos{a.macos_min}' if a.platform == 'macos' else a.platform
    base = f'OpenSARAC-{a.version}-{plat}-{a.arch}'
    os.makedirs(a.out, exist_ok=True)
    stage = os.path.join(a.out, base)
    if os.path.exists(stage):
        shutil.rmtree(stage)
    if a.platform == 'macos':
        os.makedirs(stage)
        macos_layout(a.prefix, stage, a.version, a.macos_min)
    else:
        shutil.copytree(a.prefix, stage, symlinks=True)
    for d in DOCS:
        src = os.path.join(a.docs, d)
        if not os.path.exists(src):
            sys.exit(f'missing {src}')
        shutil.copy2(src, os.path.join(stage, d))
    check_stage(stage, a.platform)

    if a.platform == 'linux':
        archive = os.path.join(a.out, base + '.tar.gz')
        with tarfile.open(archive, 'w:gz') as tf:
            tf.add(stage, arcname=base)
    elif a.platform == 'macos':  # ditto keeps the bundle's symlinks and signatures intact
        archive = os.path.join(a.out, base + '.zip')
        # without resource forks / extended attributes: no AppleDouble "._*" entries in the archive
        subprocess.run(['ditto', '-c', '-k', '--norsrc', '--noextattr', '--noacl', '--keepParent', stage, archive],
                       check=True)
    else:
        archive = os.path.join(a.out, base + '.zip')
        with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as zf:
            for root, _, names in os.walk(stage):
                for n in names:
                    p = os.path.join(root, n)
                    zf.write(p, os.path.join(base, os.path.relpath(p, stage)))
    with open(os.path.join(a.out, 'SHA256SUMS'), 'a', encoding='utf-8', newline='\n') as fp:
        fp.write(f'{sha256(archive)}  {os.path.basename(archive)}\n')
    print(archive)


if __name__ == '__main__':
    main()
