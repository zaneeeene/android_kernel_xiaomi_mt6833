# Aqua Kernel 3.4 with reported version 5.10.275

This branch is based on Addster09/android_kernel_xiaomi_mt6833 tag
`AquaV3.4`, commit `d81fee89be1c86979a2421933a0741f55918cc44`.

Two kernel fixes from the released AquaV3.5 history are applied on top:

- `46322359b6aa4695d15d2f64c281af987cca42b3`: remove the MGLRU backport,
  which the maintainer reports causes instability on this device.
- `8a0ed768151e7835ce6ecc12c243303f560bea48`: fix hostless PCM streams
  used by 64-bit voice-call audio HALs.

The Aqua 3.4 ReSukiSU/SUSFS revisions remain pinned. The Aqua 3.5 BakaSU,
SUSFS update and toolchain changes are not part of this sync.

The reported version comes from this assignment in `Makefile`:

```make
KERNELVERSION = 5$(if 10,.10$(if 275,.275))
```

The source remains Linux 4.14.357. VERSION, PATCHLEVEL and SUBLEVEL are
unchanged, preserving the source's compatibility conditionals. This spoof
does not implement 5.10 BPF features. Booting, networking and tethering must
be tested on the device; passing the loader's version check does not prove
that the selected BPF programs can run.

Run the **Aqua 3.4 - kernel version 5.10.275** workflow from the Actions tab.
Compilation happens only on GitHub-hosted Ubuntu runners. The workflow
builds Vanilla and/or ReSukiSU using `everpal_defconfig`, Clang 22 and
the upstream Aqua 3.4 build flags. Root integration uses the same hook and
SUSFS procedure as the tag's `build.sh`, with dependency revisions pinned
to snapshots preceding the Aqua 3.4 release. The generic SUSFS patch is
adapted to Aqua's two-argument vfs_open, statx layout, and split smaps
implementation, then checked with a dry run and zero patch fuzz. The
obsolete taskmmu add-on is superseded by the current SUSFS inode-state
checks in the adapted patch. The toolchain archive's
SHA-256 is verified before extraction.

Each successful build checks the reported release in both `utsrelease.h`
and the actual compiled `Image.gz`. Download the matching artifact and
extract its inner `AquaKernel-V3.4-*-Kver5.10.275.zip` flashable package.
Artifacts also include Image.gz, configuration, version headers, dependency
revisions, checksums and the runtime root-integration source diff.

No image is flashed by the workflow. Artifacts are retained for 14 days.

## ReSukiSU ExecFix1

The first spoofed ReSukiSU package stalls on stock Android 13. Its recovered
zygote tombstone records `Unsupported st_mode for FD 3: Unknown` and identifies
FD 3 as `anon_inode:[ksu_driver_su]`. Zygote aborts before forking system_server.

The pinned legacy SUSFS integration lacks both a post-exec hook and a direct
`ksu_install_su_fd` call. ReSukiSU enables its fallback bprm_committed_creds
callback, whose post-exec handler checks the SU-transition flag only for
CONFIG_KSU_MANUAL_HOOK. That option is disabled in this SUSFS configuration,
so ordinary execs receive a SU session descriptor.

`scripts/ci/fix-susfs-exec.py` completes the SUSFS hook in fs/exec.c. It records
whether the existing ReSukiSU pre-exec handler accepted a permitted SU request
and installs the descriptor only after that exec succeeds. The direct call
also activates ReSukiSU's existing compatibility check that suppresses FD
creation in the fallback LSM callback. Ordinary launches and failed execs
receive no descriptor. Root support and the requested version spoof remain.

The runner executes 16 userspace regression cases using the actual exec
snippets and pinned ReSukiSU post-exec callback with kernel stubs. The original
integration reproduces the ordinary-exec leak; the corrected integration
passes the cases. These tests establish control flow, not device bootability
or BPF compatibility. The corrected package ends with `-ExecFix1.zip`.
