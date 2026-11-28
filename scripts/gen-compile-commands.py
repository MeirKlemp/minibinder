#!/usr/bin/env python3
"""Generate compile_commands.json covering both halves of minibinder.

clangd needs one database for two very different builds:

  driver/      built by the kernel's Kbuild with gcc.  The real flags are
               recorded in the .cmd files Kbuild leaves behind, so they are
               recovered with the kernel's own gen_compile_commands.py.
               That script resolves the relative source paths in a .cmd file
               against its -d argument, which for an out-of-tree module is
               the module directory, NOT the kernel tree.

  everything   g++ (libminibinder/, samples/: C++) or gcc (libminibinder_old/,
  else         tests/, samples_old/: C), with the flags common.mk and the per-directory
               Makefiles define.  There is no .cmd trail to recover, so the
               entries are synthesised from the same include paths.

Run via "make cc".  Re-run when include paths or kernel flags change; not
needed for ordinary edits.
"""

import glob
import json
import os
import subprocess
import sys
import tempfile

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KDIR = os.path.abspath(sys.argv[1] if len(sys.argv) > 1
                       else os.path.join(TOP, '..', '..', 'linux'))

GEN = os.path.join(KDIR, 'scripts', 'clang-tools', 'gen_compile_commands.py')
DRIVER = os.path.join(TOP, 'driver')

entries = []

# ---- driver -------------------------------------------------------------
if not os.path.exists(GEN):
    sys.exit('error: %s not found (set KDIR=/path/to/linux)' % GEN)
if not glob.glob(os.path.join(DRIVER, '.*.o.cmd')):
    sys.exit('error: no .cmd files in driver/ -- run "make driver" first')

with tempfile.NamedTemporaryFile(suffix='.json') as tmp:
    subprocess.run([sys.executable, GEN, '-d', DRIVER, '-o', tmp.name, DRIVER],
                   check=True)
    # keep only files inside this project; the kernel's own module-common.c
    # is pulled in by the module link and does not belong in our database
    entries += [e for e in json.load(open(tmp.name))
                if e['file'].startswith(TOP + os.sep)]

# ---- userspace ----------------------------------------------------------
# mirrors WARNINGS/CFLAGS/CXXFLAGS/CXXSTD/CPPFLAGS in common.mk and the
# CPPFLAGS each directory's Makefile adds
flags = ['-Wall', '-Wextra', '-O2', '-g', '-I%s/include' % TOP]
lib = ['-I%s/libminibinder/include' % TOP]
old = ['-I%s/libminibinder_old/include' % TOP]

cxx = ['g++', '-std=c++20'] + flags + lib
c_old = ['gcc'] + flags + old

for pattern, cmd in (('libminibinder/*.cpp', cxx),
                     ('libminibinder_old/*.c', c_old),
                     ('tests/*.c', c_old),
                     ('samples/*.cpp', cxx),
                     ('samples_old/*.c', c_old)):
    for src in sorted(glob.glob(os.path.join(TOP, pattern))):
        entries.append({
            'directory': TOP,
            'file': src,
            'command': ' '.join(cmd + ['-c', '-o',
                                       os.path.splitext(src)[0] + '.o', src]),
        })

out = os.path.join(TOP, 'compile_commands.json')
with open(out, 'w') as fh:
    json.dump(entries, fh, indent=1)

print('%s: %d entries' % (os.path.relpath(out, TOP), len(entries)))
for e in entries:
    print('  ', os.path.relpath(e['file'], TOP))
