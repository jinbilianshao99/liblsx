#!/usr/bin/env python3
"""Maintainers only: regenerate examples/TEST_CASES.md from concrete LSX_TEST declarations."""
from pathlib import Path
import re

root = Path(__file__).resolve().parent.parent
pattern = re.compile(r'^\s*LSX_TEST\(\s*(\w+)\s*,\s*(\w+)\s*\)')
rows = []
seen = set()
for source in sorted((root / 'examples').glob('test_*.cpp')):
    cases = []
    for n, line in enumerate(source.read_text(encoding='utf-8').splitlines(), 1):
        found = pattern.match(line)
        if not found:
            continue
        name = '.'.join(found.groups())
        if name in seen:
            raise ValueError('Duplicate LSX_TEST: ' + name)
        seen.add(name)
        cases.append('- [§{}§]({}#L{})'.format(name, source.name, n).replace('§', chr(96)))
    if not cases:
        raise ValueError('No cases in ' + source.name)
    rows.extend(['## {} · {} 项'.format(source.name, len(cases)), ''] + cases + [''])

description = '''# 全部断言用例索引

共 {} 个不同的 §LSX_TEST§ 名称，含条件编译的 Linux、Windows 用例。**这是源码索引，不是实跑数量或覆盖率。**
运行 §lsx_tests --list§ 查看目标实际编入的用例，§lsx_tests test_memory.cpp§ 选模块，也可以复制下面的名称精确运行。
例如 §lsx_tests ByteRing.DeterministicReferenceModel§。

- [软件、回环、模拟和真实硬件的覆盖边界](../docs/coverage/README.md)
- 可选依赖使用独立程序：[SQLite](optional/sqlite_regression.cpp) · [配置服务](optional/config_server_regression.cpp)
- 用例由 §scripts/test-index.py§ 生成；新增或移动断言后在源码根运行 §python3 scripts/test-index.py§。

'''.format(len(seen)).replace('§', chr(96))
(root / 'examples' / 'TEST_CASES.md').write_text(description + '\n'.join(rows), encoding='utf-8')
