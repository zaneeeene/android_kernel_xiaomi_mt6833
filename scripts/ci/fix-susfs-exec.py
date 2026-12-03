#!/usr/bin/env python3
"""Complete the legacy SUSFS exec hook for the pinned ReSukiSU revision.

ReSukiSU's fallback bprm_committed_creds callback otherwise installs a SU
session FD on ordinary execs when CONFIG_KSU_MANUAL_HOOK is disabled.
"""
from pathlib import Path
import sys


def fix(text):
    declaration = "extern struct static_key_true ksu_su_compat_enabled;\n"
    assert text.count(declaration) == 1
    text = text.replace(declaration, declaration + "extern int ksu_install_su_fd(void);\n")

    start = text.index("static int __do_execve_file(")
    end = text.index("\nstatic int do_execveat_common(", start)
    body = text[start:end]
    old = "\tint retval;\n"
    assert body.count(old) == 1
    body = body.replace(old, old + "#ifdef CONFIG_KSU_SUSFS\n\tbool ksu_su_exec = false;\n#endif\n")

    old = """#ifdef CONFIG_KSU_SUSFS
	if (likely(susfs_is_current_proc_no_su()))
		goto orig_flow;
	if (static_branch_likely(&ksu_su_compat_enabled)) {
		if (static_branch_unlikely(&susfs_is_sdcard_android_data_not_decrypted))
		ksu_handle_execveat(&fd, &filename, &argv, &envp, &flags);
	else
		ksu_handle_execveat_sucompat(&fd, &filename, &argv, &envp, &flags);
	}
orig_flow:
#endif"""
    new = """#ifdef CONFIG_KSU_SUSFS
	if (filename && !susfs_is_current_proc_no_su() &&
	    static_branch_likely(&ksu_su_compat_enabled)) {
		/* Only a permitted su redirect returns zero in the pinned ReSukiSU. */
		if (static_branch_unlikely(&susfs_is_sdcard_android_data_not_decrypted))
			ksu_su_exec = !ksu_handle_execveat(&fd, &filename,
						       &argv, &envp, &flags);
		else
			ksu_su_exec = !ksu_handle_execveat_sucompat(&fd, &filename,
							&argv, &envp, &flags);
	}
#endif"""
    assert body.count(old) == 1
    body = body.replace(old, new)

    old = "\tif (displaced)\n\t\tput_files_struct(displaced);\n\treturn retval;\n"
    new = """	if (displaced)
		put_files_struct(displaced);
#ifdef CONFIG_KSU_SUSFS
	/* Exec has succeeded and close-on-exec processing has finished. */
	if (ksu_su_exec)
		ksu_install_su_fd();
#endif
	return retval;
"""
    assert body.count(old) == 1
    body = body.replace(old, new)
    return text[:start] + body + text[end:]


if __name__ == "__main__":
    path = Path(sys.argv[1])
    path.write_text(fix(path.read_text()))
    print("Installed success-only SUSFS SU descriptor hook:", path)
