#!/usr/bin/env python3
"""Verify the BakaSU SUSFS post-exec hook is success-only and still installs
the SU session FD through BakaSU's own callback logic."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def check(exec_path, sucompat_path):
    text = Path(exec_path).read_text()
    body = text.split("static int __do_execve_file(", 1)[1]
    body = body.split("\nstatic int do_execveat_common(", 1)[0]

    call = "ksu_handle_post_execveat_sucompat(&fd, &filename, &argv, &envp, &flags, &retval);"
    assert body.count(call) == 1, body.count(call)
    success_part = body.split("execve succeeded", 1)[1]
    assert call in success_part, "post-exec hook is not on the success path"
    assert success_part.index(call) < success_part.index("putname(filename);"), \
        "post-exec hook runs after filename was freed"
    assert "ksu_install_su_fd" not in text, \
        "direct install call would disable BakaSU's guarded post-exec path"

    sucompat = Path(sucompat_path).read_text()
    match = re.search(r"int ksu_handle_post_execve_common\([^)]*\)\n\{(.*?)\n\}", sucompat, re.S)
    assert match, "BakaSU post-exec callback not found"
    callback_body = match.group(1)

    source = """#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#define likely(x) (x)
#define TIF_PROC_IN_KSU_EXECVE 1
static bool tif_flag;
static int installed;
static bool test_thread_flag(int f) { return f && tif_flag; }
static int ksu_install_su_fd(void) { return ++installed; }
int ksu_handle_post_execve_common(int *fd, const char **filename, void *argv,
                                  void *envp, int *flags, int *retval)
{
""" + callback_body + """
}
int main(void) {
    installed = 0;
    tif_flag = false;
    ksu_handle_post_execve_common(0, 0, 0, 0, 0, 0);
    assert(installed == 0);
    tif_flag = true;
    ksu_handle_post_execve_common(0, 0, 0, 0, 0, 0);
    assert(installed == 1);
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="bakasu-exec-") as directory:
        root = Path(directory)
        (root / "test.c").write_text(source)
        binary = root / "test"
        subprocess.run(["cc", "-Wno-unused-parameter", str(root / "test.c"),
                        "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
    print("BakaSU SUSFS post-exec regression passed")


if __name__ == "__main__":
    check(sys.argv[1], sys.argv[2])
