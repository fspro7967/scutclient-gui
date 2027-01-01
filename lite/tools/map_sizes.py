#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""按目标文件汇总 GNU ld 链接映射里的代码和数据大小，用来查体积花在哪里。用法: map_sizes.py <map>"""
import collections
import re
import sys

text = open(sys.argv[1], encoding="utf-8", errors="replace").read()
text = text.partition("Linker script and memory map")[2]
sizes = collections.Counter()
for m in re.finditer(r"^ \.(text|data|rdata|bss)\S*\s+0x([0-9a-f]+)\s+0x([0-9a-f]+) (.+)$", text, re.M):
    if int(m[2], 16):
        sizes[m[1], re.sub(r".*/", "", m[4])] += int(m[3], 16)
for (section, name), size in sizes.most_common(30):
    print(f"{size:8} .{section:6} {name}")
