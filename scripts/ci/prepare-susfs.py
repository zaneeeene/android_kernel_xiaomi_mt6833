#!/usr/bin/env python3
"""Adapt the pinned generic SUSFS patch to AquaV3.4's VFS/proc layout."""
import hashlib
from pathlib import Path
import re
import sys

source, destination = map(Path, sys.argv[1:])
raw = source.read_bytes()
assert hashlib.sha256(raw).hexdigest() == '7a22d7f3d1241419a042ef108202e9089e33d44f4cb85ab093801372dd4f0ee0'
text = raw.decode()


def replace_once(old, new):
    global text
    assert text.count(old) == 1, (old, text.count(old))
    text = text.replace(old, new)


replace_once(' \t\terror = vfs_open(&path, file, current_cred());\n',
             ' \t\terror = vfs_open(&path, file);\n')
replace_once(' #include <linux/ctype.h>\n', '')
replace_once('\n show_map_vma(struct seq_file *m, struct vm_area_struct *vma, int is_pid)\n',
             '\n show_map_vma(struct seq_file *m, struct vm_area_struct *vma)\n')
# The split smaps implementation gathers statistics in a void helper.
replace_once('+\t\treturn 0;\n+#endif\n+\n \tsmaps_walk.private = mss;\n',
             '+\t\treturn;\n+#endif\n+\n \tsmaps_walk.private = mss;\n')
replace_once(' \t\tmss = &mss_stack;\n \t}\n \n+#ifdef CONFIG_KSU_SUSFS_SUS_MAP\n',
             ' \t\t.mm = vma->vm_mm,\n \t};\n \n+#ifdef CONFIG_KSU_SUSFS_SUS_MAP\n')
replace_once(' \n #include <asm/sections.h>\n \n',
             ' \n /*\n  * These will be re-linked against their real values\n')
replace_once(' #include "internal.h"\n \n #define CREATE_TRACE_POINTS\n',
             ' #include "internal.h"\n \n #ifdef CONFIG_SPECULATIVE_PAGE_FAULT\n')
replace_once(' \tstat->blocks = inode->i_blocks;\n+#ifdef CONFIG_KSU_SUSFS_SUS_KSTAT\n'
             '+\tsusfs_sus_kstat_spoof_generic_fillattr(inode, stat);\n+#endif\n'
             ' \n \tif (IS_NOATIME(inode))\n \t\tstat->result_mask &= ~STATX_ATIME;\n',
             ' \tstat->blocks = inode->i_blocks;\n+#ifdef CONFIG_KSU_SUSFS_SUS_KSTAT\n'
             '+\tsusfs_sus_kstat_spoof_generic_fillattr(inode, stat);\n+#endif\n'
             ' }\n EXPORT_SYMBOL(generic_fillattr);\n \n')
replace_once(' \trequest_mask &= STATX_ALL;\n \tquery_flags &= KSTAT_QUERY_FLAGS;\n', '')

# Recompute hunk counts after context adaptation. Drop only the two generic
# patch hunks that change whitespace in the obsolete combined smaps function.
parts = re.split(r'(?m)(?=^diff --git )', text)
output = []
for part in parts:
    if not part:
        continue
    chunks = re.split(r'(?m)(?=^@@ )', part)
    output.append(chunks[0])
    for chunk in chunks[1:]:
        header, body = chunk.split('\n', 1)
        lines = body.splitlines(keepends=True)
        changed = [line for line in lines if line[:1] in ('+', '-')]
        if (part.startswith('diff --git a/fs/proc/task_mmu.c ') and
                changed and all(not line[1:].strip() for line in changed)):
            continue
        match = re.fullmatch(r'@@ -(\d+)(?:,\d+)? \+(\d+)(?:,\d+)? @@(.*)', header)
        assert match, header
        old = sum(line[:1] in (' ', '-') for line in lines)
        new = sum(line[:1] in (' ', '+') for line in lines)
        output.append(f'@@ -{match[1]},{old} +{match[2]},{new} @@{match[3]}\n' + body)

# In the split layout, omit hidden VMA rows before show_smap prints sizes.
# The old taskmmu add-on uses obsolete i_mapping->flags storage; the pinned
# SUSFS version instead stores AS_FLAGS_SUS_MAP in inode->i_state, through
# SUSFS_IS_INODE_SUS_MAP. Use that macro for both rows and rollup accounting.
output.append('''diff --git a/fs/proc/task_mmu.c b/fs/proc/task_mmu.c
--- a/fs/proc/task_mmu.c
+++ b/fs/proc/task_mmu.c
@@ -851,6 +851,10 @@ static int show_smap(struct seq_file *m, void *v)
 \tstruct vm_area_struct *vma = v;
 \tstruct mem_size_stats mss;
 
+#ifdef CONFIG_KSU_SUSFS_SUS_MAP
+\tif (vma->vm_file && SUSFS_IS_INODE_SUS_MAP(file_inode(vma->vm_file)))
+\t\treturn 0;
+#endif
 \tmemset(&mss, 0, sizeof(mss));
 
 \tsmap_gather_stats(vma, &mss);
''')
destination.write_text(''.join(output))
print('Prepared SUSFS patch for AquaV3.4 VFS and split smaps implementation.')
