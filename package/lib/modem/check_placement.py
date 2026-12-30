#!/usr/bin/env python3
"""Check that the functions a linker script places by name ended up there.

usage: check_placement.py [-v] <linker script> <map file>

Function-level input section statements, *file.c.o(.text.fn ...), between
  __text_hot_start = .;  and  __text_hot_end = .;      -> flash hot group
  *(.sfc_code_nc*)       and  __sfc_code_nc_end__ = .; -> RAM
are looked up in the map: each .text.fn (and its .text.fn.* clones) of a
matching object must lie inside that range. When no section of that object
matches (LTO renames the objects), the function's symbols (fn, fn.isra.0, ...)
must lie inside it. A function with neither is reported (inlined, unused or
renamed) but is not an error; -v lists them. A script without these blocks passes.
"""
import fnmatch
import re
import sys

STMT = re.compile(r'^\s*(\*[^\s(]+)\(([^)]*)\)')
SYM = re.compile(r'^\s+0x([0-9a-fA-F]+)\s+(\w+) = \.')
SEC_ONE = re.compile(r'^ (\.text\.\S+)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+(\S+)')
SEC_NAME = re.compile(r'^ (\.text\.\S+)\s*$')
SEC_REST = re.compile(r'^\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+(\S+)')
FUNC = re.compile(r'^\s+0x([0-9a-fA-F]+)\s+([A-Za-z_]\w*)((?:\.(?:isra|constprop|part|lto_priv)\.\d+|\.cold)*)\s*$')

BLOCKS = (
    ('HOT', '__text_hot_start', re.compile(r'__text_hot_start\s*=\s*\.'),
     '__text_hot_end', re.compile(r'__text_hot_end\s*=\s*\.')),
    ('RAM', '__data_start__', re.compile(r'\*\(\.sfc_code_nc\*\)'),
     '__sfc_code_nc_end__', re.compile(r'__sfc_code_nc_end__\s*=\s*\.')),
)


def read_script(path):
    wanted = []
    block = None
    for line in open(path):
        if block is None:
            for b in BLOCKS:
                if b[2].search(line):
                    block = b
            continue
        if block[4].search(line):
            block = None
            continue
        m = STMT.match(line)
        if not m:
            continue
        for sec in m.group(2).split():
            if sec.startswith('.text.') and not sec.endswith('.*'):
                wanted.append((block, m.group(1), sec[len('.text.'):]))
    return wanted


def obj_name(path):
    m = re.search(r'\(([^()]+)\)$', path)
    return m.group(1) if m else path


def read_map(path):
    syms, funcs, placed, discarded = {}, {}, [], set()
    in_discarded, pending = False, None
    for line in open(path, errors='replace'):
        if line.startswith('Discarded input sections'):
            in_discarded = True
            continue
        if line.startswith('Memory Configuration'):
            in_discarded = False
            continue
        m = SYM.match(line)
        if m and not in_discarded:
            syms.setdefault(m.group(2), int(m.group(1), 16))
            continue
        m = FUNC.match(line)
        if m and not in_discarded:
            funcs.setdefault(m.group(2), []).append((m.group(2) + m.group(3), int(m.group(1), 16)))
            continue
        sec = None
        m = SEC_ONE.match(line)
        if m:
            sec = (m.group(1), int(m.group(2), 16), int(m.group(3), 16), m.group(4))
        elif pending:
            m = SEC_REST.match(line)
            if m:
                sec = (pending, int(m.group(1), 16), int(m.group(2), 16), m.group(3))
        pending = None
        if sec is None:
            m = SEC_NAME.match(line)
            if m:
                pending = m.group(1)
            continue
        name, addr, size, obj = sec
        if in_discarded:
            discarded.add((name, obj_name(obj)))
        elif size:
            placed.append((name, addr, size, obj))
    return syms, funcs, placed, discarded


def main():
    args = sys.argv[1:]
    verbose = args[:1] == ['-v']
    if verbose:
        args = args[1:]
    if len(args) != 2:
        sys.exit(__doc__)
    wanted = read_script(args[0])
    if not wanted:
        return 0
    syms, funcs, placed, discarded = read_map(args[1])
    errors, missing, ok = [], [], {}
    for block, pattern, fn in wanted:
        kind, lo_sym, _, hi_sym, _ = block
        if lo_sym not in syms or hi_sym not in syms:
            sys.exit('check_placement: %s or %s not in %s' % (lo_sym, hi_sym, args[1]))
        lo, hi = syms[lo_sym], syms[hi_sym]
        names = ('.text.' + fn, '.text.' + fn + '.*')
        hits = [p for p in placed
                if any(fnmatch.fnmatchcase(p[0], n) for n in names)
                and fnmatch.fnmatchcase(obj_name(p[3]), pattern)]
        if not hits and fn in funcs:
            for name, addr in funcs[fn]:
                if lo <= addr < hi:
                    ok[kind] = ok.get(kind, 0) + 1
                else:
                    errors.append('%s %s at 0x%08x, outside %s..%s [0x%08x, 0x%08x): %s matched no section (LTO?)'
                                  % (kind, name, addr, lo_sym, hi_sym, lo, hi, pattern))
            continue
        if not hits:
            gone = any(d[0] == names[0] and fnmatch.fnmatchcase(d[1], pattern) for d in discarded)
            missing.append('%s %s(%s)%s' % (kind, pattern, fn, ' unused' if gone else ''))
            continue
        for name, addr, size, obj in hits:
            if addr < lo or addr + size > hi:
                errors.append('%s %s at 0x%08x+0x%x (%s), outside %s..%s [0x%08x, 0x%08x)'
                              % (kind, name, addr, size, obj_name(obj), lo_sym, hi_sym, lo, hi))
            else:
                ok[kind] = ok.get(kind, 0) + 1
    for m in missing if verbose else []:
        print('check_placement: not in image: ' + m)
    for e in errors:
        print('check_placement: ERROR ' + e)
    print('check_placement: %s, %d not in image, %d misplaced'
          % (', '.join('%s %d ok' % kv for kv in sorted(ok.items())) or 'none placed',
             len(missing), len(errors)))
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
