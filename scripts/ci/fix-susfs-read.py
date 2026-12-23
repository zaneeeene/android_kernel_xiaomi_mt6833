#!/usr/bin/env python3
"""Match BakaSU's 3-argument ksu_handle_sys_read hook signature.

The NonGKI SUSFS inline-hook script still emits the older 4.14-style
one-argument declaration and call in fs/read_write.c.  Current BakaSU
declares:

    int ksu_handle_sys_read(unsigned int fd,
                            char __user **buf_ptr, size_t *count_ptr)

Pass all three arguments so the hook call and definition never disagree.
"""
from pathlib import Path
import sys


def fix(text):
    old_decl = "extern __attribute__((cold)) int ksu_handle_sys_read(unsigned int fd);"
    new_decl = (
        "extern int ksu_handle_sys_read(unsigned int fd, "
        "char __user **buf_ptr, size_t *count_ptr);"
    )
    old_call = "\t\tksu_handle_sys_read(fd);"
    new_call = "\t\tksu_handle_sys_read(fd, &buf, &count);"
    assert text.count(old_decl) == 1, text.count(old_decl)
    assert text.count(old_call) == 1, text.count(old_call)
    text = text.replace(old_decl, new_decl)
    text = text.replace(old_call, new_call)
    return text


if __name__ == "__main__":
    path = Path(sys.argv[1])
    path.write_text(fix(path.read_text()))
    print("Updated BakaSU ksu_handle_sys_read hook signature:", path)
