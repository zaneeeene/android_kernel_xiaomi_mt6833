# Aqua Kernel 3.4 with reported version 5.10.275

This branch is based on Addster09/android_kernel_xiaomi_mt6833 tag
`AquaV3.4`, commit `d81fee89be1c86979a2421933a0741f55918cc44`.

The only permanent kernel-source change is this assignment in `Makefile`:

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
builds both Vanilla and ReSukiSU using `everpal_defconfig`, Clang 22 and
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
