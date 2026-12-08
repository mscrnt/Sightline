#!/usr/bin/env python3
"""Rewrite generated ELF assembly for a Windows PE assembler.

The architecture-dependent differences, measured on the toolchains rather than
assumed:

  1. PE32/i386 decorates C symbols with a leading underscore
     (`i686-w64-mingw32-gcc -dM -E` reports `__USER_LABEL_PREFIX__` as `_`;
     `nm` on a trivial object shows `_g_ModelHitEntries`). The two .s inputs
     this build assembles - tools/native/modelhit_pool.s and the generated
     segments.s - are written with undecorated ELF names, so every symbol
     they define would miss the C references that need them.

  2. PE32+/x86-64 does not decorate C symbols. Its output therefore keeps the
     ELF symbol spelling; only the ELF-only section is removed.

  3. `.section .note.GNU-stack,"",@progbits` is ELF-only and the PE assembler
     rejects it outright ("junk at end of line").

Rewriting here keeps both generators emitting one ELF-shaped output, so the
Linux build is untouched and there is no second copy of the layout to drift.
"""
import argparse
import re
import sys

IDENT = r'[A-Za-z_][A-Za-z0-9_]*'
RE_GLOBL = re.compile(r'^(\s*\.globl\s+)(' + IDENT + r')\s*$')
RE_LABEL = re.compile(r'^(' + IDENT + r'):\s*$')
# `.set name, other + 0x10` and `.set name, 0x8004a5c` both occur.
RE_SET = re.compile(r'^(\s*\.set\s+)(' + IDENT + r')(\s*,\s*)(.*)$')
RE_RHS = re.compile(r'^(' + IDENT + r')\b')


def convert(text, arch='x86'):
    if arch not in ('x86', 'x64'):
        raise ValueError('unsupported PE architecture: ' + arch)
    out = []
    for line in text.splitlines():
        if '.note.GNU-stack' in line:
            continue
        if arch == 'x64':
            out.append(line)
            continue
        m = RE_GLOBL.match(line)
        if m:
            out.append('%s_%s' % (m.group(1), m.group(2)))
            continue
        m = RE_LABEL.match(line)
        if m:
            out.append('_%s:' % m.group(1))
            continue
        m = RE_SET.match(line)
        if m:
            rhs = m.group(4)
            # Only an identifier on the right-hand side is a symbol; a bare
            # 0x... absolute must be left exactly as it is.
            rhs = RE_RHS.sub(lambda r: '_' + r.group(1), rhs)
            out.append('%s_%s%s%s' % (m.group(1), m.group(2), m.group(3), rhs))
            continue
        out.append(line)
    return '\n'.join(out) + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--arch', choices=('x86', 'x64'), default='x86')
    parser.add_argument('input')
    parser.add_argument('output')
    args = parser.parse_args()
    with open(args.input, 'r') as f:
        text = f.read()
    with open(args.output, 'w') as f:
        f.write(convert(text, args.arch))
    return 0


if __name__ == '__main__':
    sys.exit(main())
