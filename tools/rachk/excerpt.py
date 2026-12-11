#!/usr/bin/env python3
"""The evaluation helpers the compact engine (Firm_MCU/RA/lean.c) calls in rcheevos, copied out
of rcheevos's value.c and memref.c into Firm_MCU/RA/rc_eval.c for the MCU module, which no
longer links rcheevos (devdocs/15, phase 4). The PC check links rcheevos itself, so the MCU runs
byte-for-byte copies of what the PC checked.

  python tools/rachk/excerpt.py            writes Firm_MCU/RA/rc_eval.c
  python tools/rachk/excerpt.py --check    exits 1 if rc_eval.c differs from a fresh extraction
"""
import os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
RA = os.path.normpath(os.path.join(HERE, '..', '..', 'Firm_MCU', 'RA'))

# (file, the definitions to copy, in this order): statics and the exported functions lean.c calls
WANTED = [
    ('rcheevos/value.c', ['rc_typed_value_convert', 'rc_typed_value_convert_into', 'rc_typed_value_negate',
                          'rc_typed_value_add', 'rc_typed_value_multiply', 'rc_typed_value_divide',
                          'rc_typed_value_modulus', 'rc_typed_value_combine', 'rc_typed_value_compare_floats',
                          'rc_typed_value_compare']),
    ('rcheevos/memref.c', ['rc_build_float', 'rc_transform_memref_float', 'rc_transform_memref_float_be',
                           'rc_transform_memref_double32', 'rc_transform_memref_double32_be',
                           'rc_transform_memref_mbf32', 'rc_transform_memref_mbf32_le', 'rc_bits_set',
                           'rc_transform_memref_value', 'rc_memref_masks', 'rc_memref_mask',
                           'rc_memref_shared_sizes', 'rc_memref_shared_size', 'rc_peek_value']),
]

HEADER = '''/*
 * rcheevos v12.5.0's evaluation helpers, copied out of value.c and memref.c by
 * tools/rachk/excerpt.py (do not edit here: run it again). The compact engine (lean.c) calls
 * these; the MCU module no longer links rcheevos itself (devdocs/15, phase 4), while the PC check
 * links rcheevos, so these are byte-for-byte what the PC checked. run.py checks they still are.
 * rcheevos is MIT: RA/LICENSE.
 */

#include "rc_internal.h"
#include <string.h>
#include <math.h>
#include <float.h>

'''


def definitions(src):
    """{name: text} of every top-level function or array definition in a C file."""
    out = {}
    i = 0
    n = len(src)
    while i < n:
        # a definition starts at column 0 with a type, and its name is the identifier before '(' or '['
        m = re.compile(r'^(?:static\s+)?(?:const\s+)?[A-Za-z_][\w\s\*]*?\b([A-Za-z_]\w*)\s*(\(|\[)', re.M).search(src, i)
        if not m:
            break
        start = m.start()
        name = m.group(1)
        if m.group(2) == '(':
            # a prototype ends with ';' before any '{'
            j = src.find('{', m.end())
            k = src.find(';', m.end())
            if j < 0 or (0 <= k < j):
                i = max(k, m.end()) + 1
                continue
        else:
            j = src.find('{', m.end())
            if j < 0:
                break
        depth = 0
        k = j
        while k < n:
            c = src[k]
            if c == '{':
                depth += 1
            elif c == '}':
                depth -= 1
                if depth == 0:
                    break
            k += 1
        end = k + 1
        if m.group(2) == '[':
            end = src.find(';', end) + 1
        out[name] = src[start:end]
        i = end
    return out


def extract():
    parts = [HEADER]
    for f, names in WANTED:
        src = open(os.path.join(RA, f), encoding='utf-8').read()
        defs = definitions(src)
        parts.append('/* ---- from %s ---- */\n\n' % f)
        for name in names:
            if name not in defs:
                sys.exit('%s: %s not found' % (f, name))
            parts.append(defs[name].rstrip() + '\n\n')
    return ''.join(parts)


def main():
    path = os.path.join(RA, 'rc_eval.c')
    text = extract()
    if '--check' in sys.argv:
        have = open(path, encoding='utf-8').read() if os.path.exists(path) else ''
        if have != text:
            print('rc_eval.c differs from rcheevos: run tools/rachk/excerpt.py')
            return 1
        print('rc_eval.c is rcheevos\'s')
        return 0
    open(path, 'w', encoding='utf-8', newline='\n').write(text)
    print('wrote %s (%d bytes)' % (path, len(text)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
