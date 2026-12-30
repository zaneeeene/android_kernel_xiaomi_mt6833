# FrostKernel build notes (AquaV3.4 base, reported 5.10.275-FrostKernel)

This branch is based on Addster09/android_kernel_xiaomi_mt6833 tag
`AquaV3.4`, commit `d81fee89be1c86979a2421933a0741f55918cc44`.

Two kernel fixes from the released AquaV3.5 history are applied on top:

- `46322359b6aa4695d15d2f64c281af987cca42b3`: remove the MGLRU backport,
  which the maintainer reports causes instability on this device.
- `8a0ed768151e7835ce6ecc12c243303f560bea48`: fix hostless PCM streams
  used by 64-bit voice-call audio HALs.

The root variant uses BakaSU commit
`4ccbfff022d30158990098e915066f10dc273534` with NonGKI SUSFS v2.4 hooks at
`9cf4a5cf8598f4ed0cb4ecf3513702eaf0d32a4b` and an Aqua-adapted SUSFS v2.4.0
patch (`scripts/ci/susfs_patch_to_4.14_frost.patch`).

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
builds Vanilla and/or BakaSU using `everpal_defconfig`, Clang 22 and
the upstream Aqua 3.4 build flags. BakaSU is cloned by its own `setup.sh`
at the pinned revision, after which the adapted SUSFS v2.4.0 patch and the
NonGKI inline-hook script are applied. The adapted patch resolves Aqua's
two-argument vfs_open, split smaps and statx differences and is checked
with a dry run and zero patch fuzz. The build script also keeps BakaSU's
post-exec SU FD hook on the successful exec path and matches its
3-argument `ksu_handle_sys_read` signature. The toolchain archive's
SHA-256 is verified before extraction.

Each successful build checks the reported release in both `utsrelease.h`
and the actual compiled `Image.gz`. Download the matching artifact and
extract its inner `FrostKernel-V3.4-*.zip` flashable package.
Artifacts also include Image.gz, configuration, version headers, dependency
revisions, checksums and the runtime root-integration source diff.

No image is flashed by the workflow. Artifacts are retained for 14 days.

## BakaSU root integration

The root variant now ships BakaSU `4ccbfff022d3` (`v1.0.0` plus follow-up
fixes) with SUSFS v2.4.0. BakaSU's `susfs_compat.mk` checks for a direct
`ksu_install_su_fd` call in `fs/exec.c`; when absent it relies on a
post-exec callback. The NonGKI SUSFS inline-hook script inserts the callback
before `out_free:`, which in this 4.14 exec path is reached only on failure.
`scripts/ci/fix-susfs-exec.py` moves it to the successful return path before
`putname(filename)`, and `scripts/ci/test-susfs-exec.py` verifies the guarded
BakaSU callback with the real hook snippet.

The same NonGKI script still emits the older 1-argument
`ksu_handle_sys_read(fd)` call. `scripts/ci/fix-susfs-read.py` updates the
declaration and call to BakaSU's 3-argument signature
`ksu_handle_sys_read(fd, &buf, &count)`. Both scripts are idempotent helper
checks in CI and do not add a direct FD install call, preserving BakaSU's
guarded post-exec and LSM fallback behavior. These tests establish control
flow, not device bootability or BPF compatibility.

## Goodix fingerprint screen-transition race

Rapid lock/unlock cycles could leave the Goodix driver with its IRQ disabled
or its SPI master clock off despite userspace having requested them. The
driver updated `irq_count`, the SPI clock toggle and sensor power state in
ioctl paths without serialization, while DRM blank notifications and the
fingerprint IRQ handler accessed `fb_black`/`wait_finger_down` unlocked.

The driver now protects IRQ, SPI-clock and power transitions with a mutex,
uses a reference-counted SPI clock for nested enable/disable calls, and
updates the DRM/fingerprint wake flags under a spinlock. Screen-on also clears
any stale finger-down wait state. CI checks these guards with
`scripts/ci/test-goodix-fp.py`.

## Fingerprint wakeup-source failure handling

From `Danda420/kernel_xiaomi_sm8250`, the applicable fingerprint fix was the
Goodix wakeup-source failure handling. The MT6833 Goodix driver used a static
wakeup source and ignored registration failure, so an IRQ could pass a bad
pointer to `__pm_wakeup_event()`. It now registers a pointer, fails probe
cleanly with full resource unwinding if allocation fails, checks the pointer in
the IRQ handler, and unregisters/clears it on removal.

The FPC1542 driver received the same pointer guard, probe failure check,
sysfs-failure cleanup and removal clearing. Danda's capacitive-key reporting
patch was not needed because this tree's Goodix driver exposes no
`GF_IOC_INPUT_KEY_EVENT` userspace key injection path, and the SoC-specific
regulator change for a different PMIC is not applicable to MT6833.

## Wi-Fi statistics panic: WifiFix1

The port booted after the descriptor fix but panicked during setup while an Oplus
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

## HyperOS reboot warning: separate FrostKernel-HyperOSPatches module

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

The companion `FrostKernel-HyperOSPatches.zip` module (formerly named
`FrostKernel-HyperOS-V816-Kver5.10.275-VintfCompat2.zip`) is a root-manager
module, **not a recovery-flashable kernel ZIP**. It overlays this ROM's
framework compatibility matrix 5, adding 5.10.275 as an alias of the existing
4.14 entries. All original entries, HAL checks and other compatibility checks
remain. It does not add 5.10 features or certify compatibility with a real
5.10 kernel.

Installation requires Android's root manager with working system-file
mounting. KernelSU/BakaSU needs a mount metamodule (this phone already has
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
- Interrupted SMCs now resume with plain `NT_SCHED_T` rounds first and only
  poll `ut_smc_handler()` when `0x54` has stalled for 1 second. Polling on every
  wake call while the response was not yet written could return an empty
  `SWITCH_IRQ` and was followed by fingerprint/gatekeeper TA panics
  (`TEEC_ERROR_TARGET_DEAD`, `ffff3024`). The delayed drain keeps normal wake
  behaviour stock-like while still recovering a permanently stuck secure call.
- Timed-out TEE calls now keep their shared command buffer alive because the
  pending notification-queue entry still references it; freeing it could let
  a later secure-side request read reused memory and panic a TA. The response
  queue also uses `READ_ONCE`/`smp_rmb()` before consuming entries.
- The interrupted-SMC drain runs only once per call; later `0x54` rounds just
  resume the secure side with `NT_SCHED_T`. Polling, sleeping 20 ms and logging
  on every round cost ~30 ms per round and delayed fingerprint unlock by at
  least 5 seconds, which was visible as thousands of repeated
  `Can NOT get entry from t_nt_buffer!` lines in dmesg.
- The TEEI `SMC_CALL_INTERRUPTED_IRQ (0x54)` path now calls
  `ut_smc_handler()` to drain the pending TEEI IRQ and then always resumes the
  interrupted secure call with `NT_SCHED_T`. Retrying `NT_SCHED_T` alone left
  the secure side permanently returning `0x54`, which matched the on-device
  `state=0x54` spin of the TEE switch thread after a fingerprint wake from
  suspend. Returning success or `-EIO` after a `TEEI_WORK_DONE` drain instead
  abandoned the interrupted call and left boot waiters blocked on `boot_sema`,
  hanging both Android and recovery at the boot logo/TWRP splash.
- TEEI task entries and their notification-queue entries are now submitted
  under a shared protocol lock that the switch worker also takes before
  popping a task. This closes the race where concurrent calls (for example
  fingerprint and keymaster) could invoke `N_INVOKE_T_NQ` with a mismatched
  queue and permanently wedge the secure world; the same lock covers boot,
  log-config and backward-driver submissions. The SMC wait loop now calls
  `cond_resched()` and logs the stalled state when its 30 second timeout
  expires.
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
