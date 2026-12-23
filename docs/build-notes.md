# FrostKernel build notes (AquaV3.4 base, reported 5.10.275-FrostKernel)

This branch is based on Addster09/android_kernel_xiaomi_mt6833 tag
`AquaV3.4`, commit `d81fee89be1c86979a2421933a0741f55918cc44`.

Two kernel fixes from the released AquaV3.5 history are applied on top:

- `46322359b6aa4695d15d2f64c281af987cca42b3`: remove the MGLRU backport,
  which the maintainer reports causes instability on this device.
- `8a0ed768151e7835ce6ecc12c243303f560bea48`: fix hostless PCM streams
  used by 64-bit voice-call audio HALs.

The Aqua 3.4 ReSukiSU/SUSFS revisions remain pinned. The Aqua 3.5 BakaSU,
SUSFS update and toolchain changes are not part of this sync.

The release is reported as `5.10.275-FrostKernel`: `KERNELVERSION` comes from this assignment in `Makefile`, and `CONFIG_LOCALVERSION="-FrostKernel"` appends the suffix:

```make
KERNELVERSION = 5$(if 10,.10$(if 275,.275))
```

The source remains Linux 4.14.357. VERSION, PATCHLEVEL and SUBLEVEL are
unchanged, preserving the source's compatibility conditionals. This spoof
does not implement 5.10 BPF features. Booting, networking and tethering must
be tested on the device; passing the loader's version check does not prove
that the selected BPF programs can run.

Run the kernel build workflow from the Actions tab.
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
extract its inner `FrostKernel-V3.4-*.zip` flashable package.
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
or BPF compatibility. The root correction is identified by `ExecFix1`.

## Wi-Fi statistics panic: WifiFix1

The port booted after ExecFix1 but panicked during setup while an Oplus
vendor process queried Wi-Fi statistics. The captured call trace is
`statsGetTxInfoHdlr -> mtk_cfg80211_vendor_get_trx_stats -> nl80211_vendor_cmd`.
The faulting load uses a null PLE register descriptor at offset 0x1b0.

The SOC2_1X1/SOC2_2X2 backend does not populate bus_info->prPleTopCr. Its
existing halShowDmaschInfo implementation instead uses PLE_HIF_PG_INFO,
decoding used pages from bits 27:16 and reserved pages from bits 11:0.
The statistics path now uses that same register layout on those backends;
other backends retain their register descriptor. Missing unsupported
descriptors and failed register reads return errors rather than fabricated
counters. Wi-Fi functionality remains enabled.

The statistics serializers now advance their TLV cursor in bytes after each
record, preserve the existing record-length convention, and propagate errors
to the vendor command. The netlink reply reserves each attribute's header
and alignment, rejects unavailable driver state and frees partial replies
on error. This also fixes overwritten TX/congestion records and short reply
allocations in the same path.

The build runs six configurations of a userspace harness that compiles the
actual serializer and vendor-command functions with hardware/kernel stubs.
It covers legacy descriptors, descriptor-based chips, unsupported hardware,
failed register reads, readiness, allocation failures, netlink failures,
record order, lengths, counters and cleanup. GitHub runs it with address and
undefined-behavior sanitizers. Passing tests or compiling does not establish
on-device stability. New packages have the suffix `WifiFix1`.

## HyperOS Settings: BannerFix1

The Settings APK from evergreen HyperOS V816.0.1.0.TGBMIXM uses
`MiuiAboutPhoneUtils.getFormattedKernelVersion`, whose default regular
expression accepts only one nested compiler annotation in `/proc/version`.
Clang 22 and LLD each emit their own parenthesized Git revision, causing the
whole match to fail and Settings to display `Unavailable`.

`scripts/mkcompile_h` now brackets the inner annotations, retaining both
compiler descriptions, URLs and revisions. The outer banner format and
reported release `5.10.275` remain. CI uses a reproducible UTC timestamp in
the conventional kernel date format. The regression check reproduces the
original failure, exercises the real header-generation script and checks the
compiled image against HyperOS's default and Indonesia fallback expressions
and AOSP's uname expression. Packages containing this fix end in `BannerFix1`.

## HyperOS reboot warning: separate VintfCompat2 module

The boot log reports `Vendor interface is incompatible, error=1`, followed
by `Build fingerprint is not consistent, warning user`. On this Treble device,
the latter message represents VINTF verification, not fingerprint comparison.
The device's real libvintf reports that kernel FCM level 5 cannot accept
5.10.275; the first matrix allowing 5.10 is level 6. Reporting the actual
4.14.357 makes verification pass. Adding an Android 12 release suffix alone
still fails the newer kernel config requirements.

VintfCompat1 copied the 4.14 config rules unchanged, including the stock
requirements `CONFIG_SYSVIPC=n` and `CONFIG_IP6_NF_NAT=n`. The Droidspaces
configuration enables both options, so VINTF still rejected the kernel and
the reboot popup remained. VintfCompat2 keeps every original requirement and
condition, except those two values are changed to `y` in the 5.10.275 alias
entries to match this kernel.

The companion `FrostKernel-HyperOS-V816-Kver5.10.275-VintfCompat2.zip` is a root-manager
module, **not a recovery-flashable kernel ZIP**. It overlays this ROM's
framework compatibility matrix 5, adding 5.10.275 as an alias of the existing
4.14 entries. All original entries, HAL checks and other compatibility checks
remain. It does not add 5.10 features or certify compatibility with a real
5.10 kernel.

Installation requires Android's root manager with working system-file
mounting. KernelSU/ReSukiSU needs a mount metamodule (this phone already has
Magic Mount-rs). The installer checks evergreen, the exact ROM fingerprint,
the reported release and the original matrix SHA-256. Other ROMs and altered
matrices are rejected. Install this module separately and reboot when ready.
Disable/remove it before switching ROM or reverting to an unspoofed kernel;
removal restores the original matrix view. No original partition file is
rewritten. The module is not installed automatically by the kernel ZIP.

On-device verification used the installed libvintf inside a private mount
namespace: original matrix failed; overlay passed; deliberately incorrect
kernel config and missing required HAL each failed. Outside the namespace,
the original matrix hash and original VINTF failure were unchanged. This
establishes the compatibility change, not root-manager mounting at boot;
the user still needs to install and reboot to validate the warning is gone.

CI includes the module, its manifest and checksums in each kernel artifact.
The fixture is the exact tested ROM matrix, pinned by SHA-256. The builder
verifies that every alias retains its 4.14 rules apart from the two relaxed
Droidspaces config values and that removing the added aliases yields the
complete original XML structure.

## Stability fixes

- `cgroup_sk_clone()` now takes the missing `cgroup_bpf_get()` reference,
  matching mainline `ad0f75e5f57c` and fixing the `percpu ref
  (cgroup_bpf_release_fn) <= 0` warning and its use-after-free risk.
- `CONFIG_CGROUP_NET_PRIO=y` (needed by Droidspaces) no longer overwrites the
  socket cgroup pointer before net_prio is actually activated, and the
  no-refcount bit is preserved when the legacy prioidx/classid mode is
  entered.
- Microtrust TEE waits in `teei_forward_call()`, `fdrv_notify()` and
  `teei_change_log_status()` have a 5 second timeout and return `-ETIMEDOUT`
  instead of blocking forever. A wakeup source is held during the wait, and
  the TEE worker thread no longer exits on a transient error. This prevents a
  stalled TEE command from blocking `system_server` on fingerprint
  authentication until the Android watchdog restarts the framework.
- WALT reads the suspended clock with `ktime_get_mono_fast_ns()` so suspend
  no longer emits the `timekeeping.c` warning on every resume. The normal
  `/dev/tz_vfs` freezer interruption message is only logged at debug level.
- WALT cumulative-load underflows are clamped and reported with `WARN_ONCE`
  instead of `BUG_ON()`/`panic()`, so a scheduler accounting anomaly cannot
  hard-reset the phone.
- The TEE switch loop has a bounded timeout and returns an error instead of
  spinning forever when secure-world interrupts stop progressing.
- The Wi-Fi whole-chip reset path bounds its state waits and completion waits,
  so a stuck reset thread or firmware state cannot hang Wi-Fi enable/disable
  forever.
- The Goodix fingerprint driver defaults to error-level logging and no longer
  prints every SPI clock toggle or screen blank/unblank event.
- Ported standalone stability fixes from `KevinLmK0702/kernel_xiaomi_mt6833_mix`:
  `cpufreq` governor sysfs now rejects writes to read-only tunables instead of
  calling a NULL store callback, WALT also guards `walt_ktime_clock()` with
  `timekeeping_suspended`, and the accdet plugout debounce is raised to avoid
  unreliable headset detection.

## Mali r38p1 DDK and Vulkan 1.3

The Mali Valhall **r38p1-01eac0** kernel DDK and its GED/GPU-DVFS changes are
ported from the `lineage-24.0-experimental` branch of
`KevinLmK0702/kernel_xiaomi_mt6833_mix`. `CONFIG_MTK_GPU_VERSION` is now
`"mali valhall r38p1"`, and the GED fixes include the missing `MTK_GED_KPI`
define, corrected frame KPI accounting, and holding the programmed GPU OPP in
the fallback path. The follow-up change that commits GPU OPP updates from a
workqueue instead of the DVFS timer is included.

The matching userspace driver overlay is built from the `mali_r38p1` branch of
`KevinLmK0702/mix_kernel_extension` (`./build.sh vulkan` or `./build.sh gles`).
Kernel and userspace DDK versions must match or EGL/Vulkan initialization fails
with `Kernel version mismatch`. The `vulkan` variant adds the 1.3 ICD and
permission declaration so SurfaceFlinger can use Skia Vulkan; the `gles`
variant keeps SurfaceFlinger on GLES while apps still use Vulkan 1.3. On
HyperOS, use the `gles` variant if the desktop bottom black-band issue with the
Vulkan compositor is present.

## Droidspaces support

The kernel configuration enables the full non-GKI Droidspaces option set:
IPC, PID, UTS, network and user namespaces, seccomp filtering, cgroup
controllers and resource limits, devtmpfs, OverlayFS, tmpfs ACLs/xattrs,
firmware loading, veth/bridge, IPv4 and IPv6 NAT, macvlan and the optional
UFW/Fail2Ban netfilter targets and matches. Options that do not exist in this
4.14 tree use their 4.14 equivalents (`NF_CT_NETLINK` instead of
`NF_CONNTRACK_NETLINK`, and `IP_NF_TARGET_MASQUERADE` /
`IP6_NF_TARGET_MASQUERADE` instead of `NETFILTER_XT_TARGET_MASQUERADE`).

Kernel-side fixes on top of Aqua 3.4:

- The non-GKI cgroup file-prefix patch for Droidspaces/LXC compatibility.
- `waitid(P_PIDFD)` support, so systemd 258+ and glibc 2.39 pidfd probing
  work.
- `utimensat(AT_EMPTY_PATH)` and the `faccessat2` syscall (439), needed by
  systemd 260+.
- rtnetlink nexthop message types/multicast group and the SELinux nlmsg
  table row, needed by systemd-networkd.
- Raw IPv4/IPv6 socket checks restored to `ns_capable()`, so unprivileged
  containers have working networking and iptables.
- `clone3()` returns `-ENOSYS` to force the legacy `clone()` fallback for
  systemd services, sandboxes and unprivileged containers.
- `CONFIG_SYSVIPC=y` and `CONFIG_POSIX_MQUEUE=y` with `CONFIG_IPC_NS=y`.

After flashing, open the Droidspaces app, run **Settings > Requirements >
Check Requirements**, and verify that the required and recommended probes
pass. Booting, container networking and vendor-module compatibility still
need to be tested on the device.
