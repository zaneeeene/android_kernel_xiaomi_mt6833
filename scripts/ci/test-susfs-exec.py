#!/usr/bin/env python3
"""Exercise the actual exec snippets and ReSukiSU callback with kernel stubs.

This userspace regression test checks descriptor lifetime, not bootability.
The caller supplies the pinned ReSukiSU sucompat.c and an integrated exec.c.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def check(exec_path, sucompat_path):
    text = Path(exec_path).read_text()
    sucompat = Path(sucompat_path).read_text()
    body = text.split("static int __do_execve_file(", 1)[1]
    body = body.split("\nstatic int do_execveat_common(", 1)[0]
    pre = re.search(r"return PTR_ERR\(filename\);\n(#ifdef CONFIG_KSU_SUSFS\n.*?\n#endif)", body, re.S)[1]
    success = re.search(r"put_files_struct\(displaced\);\n(.*?)\treturn retval;", body, re.S)[1]
    callback = sucompat.split("int ksu_handle_post_execve(", 1)[1]
    callback = "int ksu_handle_post_execve(" + callback.split("\n}\n", 1)[0] + "\n}\n"
    direct = "#define KSU_COMPAT_HAS_SUSFS_INSTALL_SU_FD_DIRECT_CALL\n" if "ksu_install_su_fd" in text else ""
    source = """#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#define CONFIG_KSU_SUSFS 1
#define likely(x) (x)
#define static_branch_likely(x) (*(x))
#define static_branch_unlikely(x) (*(x))
static bool ksu_su_compat_enabled, susfs_is_sdcard_android_data_not_decrypted;
static bool no_su, allowed;
static int installed, pre_calls;
struct filename { const char *name; };
static bool susfs_is_current_proc_no_su(void) { return no_su; }
static int ksu_install_su_fd(void) { return ++installed; }
static int ksu_handle_execveat(int *fd, struct filename **name, void *argv,
                             void *envp, int *flags) {
    ++pre_calls;
    if (!allowed || strcmp((*name)->name, "/system/bin/su")) return -EINVAL;
    (*name)->name = "/data/adb/ksud";
    return 0;
}
#define ksu_handle_execveat_sucompat ksu_handle_execveat
""" + direct + callback + """
static void run(const char *path, bool permitted, bool skip, bool enabled,
                bool early, bool exec_ok, int expected, int expected_pre) {
    struct filename storage = { path }, *filename = path ? &storage : NULL;
    bool ksu_su_exec = false;
    int fd = -100, flags = 0, argv = 0, envp = 0;
    installed = pre_calls = 0;
    allowed = permitted;
    no_su = skip;
    ksu_su_compat_enabled = enabled;
    susfs_is_sdcard_android_data_not_decrypted = early;
""" + pre + """
    if (exec_ok) {
        /* The real callback runs during successful credential commit. */
        ksu_handle_post_execve(NULL, NULL, NULL, NULL, NULL, NULL);
""" + success + """
    }
    assert(installed == expected);
    assert(pre_calls == expected_pre);
}
int main(void) {
    for (int early = 0; early < 2; ++early) {
        run("/system/bin/app_process64", true, false, true, early, true, 0, 1);
        run("/system/bin/adbd", true, false, true, early, true, 0, 1);
        run("/system/bin/su", true, false, true, early, true, 1, 1);
        run("/system/bin/su", false, false, true, early, true, 0, 1);
        run("/system/bin/su", true, false, true, early, false, 0, 1);
        run("/system/bin/su", true, true, true, early, true, 0, 0);
        run("/system/bin/su", true, false, false, early, true, 0, 0);
        run(NULL, true, false, true, early, true, 0, 0);
    }
    return 0;
}
"""
    with tempfile.TemporaryDirectory() as temp:
        src = Path(temp) / "regression.c"
        binary = Path(temp) / "regression"
        src.write_text(source)
        subprocess.run(["clang", "-Werror", "-Wno-unused-label", str(src), "-o", str(binary)], check=True)
        return subprocess.run([str(binary)], capture_output=True)


if __name__ == "__main__":
    result = check(*sys.argv[1:])
    if result.returncode:
        print(result.stderr.decode(errors="replace"), file=sys.stderr)
        raise SystemExit(1)
    print("16 exec descriptor regression cases passed.")
