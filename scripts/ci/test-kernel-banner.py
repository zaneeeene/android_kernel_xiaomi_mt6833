#!/usr/bin/env python3
"""Exercise mkcompile_h and HyperOS/AOSP's actual kernel banner patterns."""
import gzip
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

RELEASE = '5.10.275-FrostKernel'

HYPEROS = re.compile(
    r'\w+\s+\w+\s+([^\s]+)\s+\(([^\s@]+(?:@[^\s.]+)?)[^)]*\)'
    r'\s+\((?:[^(]*\([^)]*\))?[^)]*\)\s+([^\s]+)\s+(?:PREEMPT\s+)?(.+)'
)
INDONESIA = re.compile(
    r'Linux version (\S+) \((\S+?)\) \(.+\) (#\d+) '
    r'(?:.*?)?((Sun|Mon|Tue|Wed|Thu|Fri|Sat).+)'
)
UNAME = re.compile(r'(#\d+) (?:.*?)?((Sun|Mon|Tue|Wed|Thu|Fri|Sat).+)')
CC = 'ZyC clang version 22.0.0git (https://github.com/llvm/llvm-project abc123)'
LD = 'LLD 22.0.0 (https://github.com/llvm/llvm-project abc123)'
VERSION = '#1 SMP PREEMPT Fri Dec  4 00:00:00 UTC 2026'


def check_banner(banner):
    for regex in (HYPEROS, INDONESIA):
        match = regex.fullmatch(banner)
        assert match is not None, (regex.pattern, banner)
        assert match.group(1) == RELEASE, match.groups()
    version = banner[banner.rindex(') #') + 2:]
    assert UNAME.fullmatch(version), version


def main():
    source = Path(sys.argv[1]).resolve()
    broken = f'Linux version {RELEASE} (Zane@github-actions) ({CC}, {LD}) {VERSION}'
    assert not HYPEROS.fullmatch(broken), 'Original nested annotations must reproduce failure'
    with tempfile.TemporaryDirectory(prefix='aqua-banner-') as directory:
        root = Path(directory)
        (root / 'include/generated').mkdir(parents=True)
        (root / 'include/generated/autoconf.h').touch()
        for name, text in [('cc', CC), ('ld', LD)]:
            tool = root / name
            tool.write_text('#!/bin/sh\nprintf "%s\\n" ' + repr(text) + '\n')
            tool.chmod(0o755)
        for timestamp in ('Fri Dec  4 00:00:00 UTC 2026', 'Fri, 4 Dec 2026 00:00:00 +0000'):
            for smp, preempt in [('SMP', 'PREEMPT'), ('', '')]:
                env = dict(os.environ, KBUILD_BUILD_VERSION='1', KBUILD_BUILD_USER='Zane',
                           KBUILD_BUILD_HOST='github-actions', KBUILD_BUILD_TIMESTAMP=timestamp)
                subprocess.run(['sh', str(source / 'scripts/mkcompile_h'),
                                'include/generated/compile.h', 'arm64', smp, preempt,
                                str(root / 'cc'), str(root / 'ld')],
                               cwd=root, env=env, check=True, capture_output=True)
                header = (root / 'include/generated/compile.h').read_text()
                values = dict(re.findall(r'^#define (\w+) "(.*)"$', header, re.M))
                compiler = values['LINUX_COMPILER']
                assert compiler == (CC + ', ' + LD).translate(str.maketrans('()', '[]'))
                check_banner(f'Linux version {RELEASE} (Zane@github-actions) '
                             f'({compiler}) {values["UTS_VERSION"]}')
    if len(sys.argv) > 2:
        image = gzip.decompress(Path(sys.argv[2]).read_bytes())
        banners = re.findall(rb'Linux version 5\.10\.275[^\x00\n]*', image)
        assert len(banners) == 1, banners
        check_banner(banners[0].decode())
        print('Compiled image passes HyperOS, Indonesia fallback and uname parsers')
    print('Kernel banner regression passed: original failure and four generated headers')


if __name__ == '__main__':
    main()
