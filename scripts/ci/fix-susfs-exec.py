#!/usr/bin/env python3
"""Place BakaSU's SUSFS post-exec hook on the success path only.

The current SUSFS inline hook script for 4.14 inserts the post-exec call
before ``out_free:``, but in this 4.14 exec path that label is only reached
when exec fails.  Move it to the successful exec return path, before
putname(filename), so the SU session descriptor is installed only after a
permitted exec succeeds and the filename is still valid.
"""
from pathlib import Path
import sys


def fix(text):
    error_block = """#ifdef CONFIG_KSU_SUSFS
\tif (unlikely(is_su_session))
\t\t(void)ksu_handle_post_execveat_sucompat(&fd, &filename, &argv, &envp, &flags, &retval);
#endif // #ifdef CONFIG_KSU_SUSFS

out_free:
"""
    assert text.count(error_block) == 1, text.count(error_block)
    text = text.replace(error_block, "out_free:\n")

    start = text.index("static int __do_execve_file(")
    end = text.index("\nstatic int do_execveat_common(", start)
    body = text[start:end]

    old = """\tfree_bprm(bprm);
\tkfree(pathbuf);
\tif (filename)
\t\tputname(filename);
\tif (displaced)
\t\tput_files_struct(displaced);
\treturn retval;
"""
    new = """\tfree_bprm(bprm);
\tkfree(pathbuf);
#ifdef CONFIG_KSU_SUSFS
\tif (unlikely(is_su_session))
\t\t(void)ksu_handle_post_execveat_sucompat(&fd, &filename, &argv, &envp, &flags, &retval);
#endif // #ifdef CONFIG_KSU_SUSFS
\tif (filename)
\t\tputname(filename);
\tif (displaced)
\t\tput_files_struct(displaced);
\treturn retval;
"""
    assert body.count(old) == 1, body.count(old)
    body = body.replace(old, new)
    return text[:start] + body + text[end:]


if __name__ == "__main__":
    path = Path(sys.argv[1])
    path.write_text(fix(path.read_text()))
    print("Installed success-only BakaSU SUSFS post-exec hook:", path)
