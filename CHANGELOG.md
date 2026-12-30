# FrostKernel Changelog

## Fix TEEI TA panic after fingerprint wake from suspend

- On `SMC_CALL_INTERRUPTED_IRQ (0x54)`, follow the normal TEEI protocol again:
  resume with `NT_SCHED_T` rounds and only poll `ut_smc_handler()` after the
  interrupt has stalled for 1 second without progress. Polling on the first
  scheduling round during every wake call made `N_GET_NON_IRQ_NUM` return an
  empty `SWITCH_IRQ` while the response was not ready, correlated with the
  fingerprint and gatekeeper TAs panicking (`TEEC_ERROR_TARGET_DEAD`,
  `ffff3024`) and leaving passcode/fingerprint unlock permanently broken.
- Keep the shared command buffer allocated when a TEE call times out, instead
  of freeing memory still referenced by the pending request queue entry, and
  add a read barrier before consuming response queue entries.
- Extended the TEEI CI regression check to cover the delayed drain and
  timeout-buffer lifetime rules.

## Fix TEEI unlock delay after interrupted SMCs

- Drain the pending TEEI IRQ only once per interrupted SMC instead of polling
  on every `NT_SCHED_T` round. Repeated polling found no entry, slept 20 ms
  and logged two errors per round (~30 ms per round, thousands of times), so
  the next fingerprint/keymaster call queued behind the switch thread and
  unlock took at least 5 seconds. Later rounds now resume with plain
  `NT_SCHED_T` calls until the secure side reports completion.

## Fix TEEI interrupted-SMC boot hang

- Correct the `SMC_CALL_INTERRUPTED_IRQ (0x54)` path: after draining the
  pending TEEI IRQ with `ut_smc_handler()`, always resume the interrupted
  secure call with `NT_SCHED_T` instead of returning success or `-EIO` when
  the handler reports `TEEI_WORK_DONE`. Treating the interrupted call as
  complete left `boot_stage1()`/`t_os_load_image()` blocked on `boot_sema`,
  hanging Android and recovery at the boot logo/TWRP splash. The loop remains
  bounded by the existing 30 second timeout.
- Extended the TEEI CI regression check to require that interrupted SMCs are
  resumed rather than completed or dropped.

## TEEI interrupted-SMC recovery fix

- Fixed the remaining TEEI wedge on `SMC_CALL_INTERRUPTED_IRQ (0x54)`: the
  driver now drains the pending TEEI IRQ through `ut_smc_handler()` instead of
  retrying `NT_SCHED_T` forever while the secure side keeps reporting the same
  pending interrupt.
- On-device recovery logs showed the TEE switch thread spinning at 100% CPU
  with `SMC call 0x35000002 timed out (state=0x54)` after a fingerprint IRQ
  woke the device from suspend, breaking fingerprint and keymaster until
  reboot. The 0x54 path is now covered by the TEEI CI regression test.

## TEEI serialization fix for stuck fingerprint / lock screen

- Serialized Microtrust TEEI task and notification-queue submission with the
  switch worker so a work entry can no longer reach `N_INVOKE_T_NQ` before
  its paired queue entry exists. Concurrent fingerprint and keymaster calls
  could previously leave the secure world wedged, breaking both fingerprint
  unlock and lock-screen password authentication until reboot.
- Extended the same locking to all TEEI work/NQ submitters, including the
  backward-driver VFS/time responses, and made the SMC wait loop yield and
  report its stalled state on timeout.
- Added a CI source regression check covering every TEEI submission path.

## Fingerprint wakeup-source hardening

- Backported the feasible Goodix fingerprint fix from
  `Danda420/kernel_xiaomi_sm8250`: treat the Goodix wakeup source as a
  checked pointer, handle registration failure in probe, guard IRQ wakeup
  calls, and unregister/clear it on remove.
- Applied the same wakeup-source lifecycle checks to the FPC1542 driver,
  including cleanup when sysfs setup fails.

## Fingerprint stability update

- Fixed Goodix fingerprint stalls after rapid lock/unlock cycles by serializing
  IRQ, SPI-clock and power-state ioctls, reference-counting the SPI clock, and
  protecting the DRM blank/fingerprint wake flags against races.
- Added a CI source regression check for the Goodix concurrency guards.

## V3.4 root update: BakaSU + SUSFS v2.4

- Replaced the ReSukiSU root variant with BakaSU commit
  `4ccbfff022d30158990098e915066f10dc273534` and NonGKI SUSFS v2.4 hooks,
  paired with an Aqua-adapted SUSFS v2.4.0 patch.
- Preserved the guarded success-only SU post-exec FD install and updated the
  SUSFS `ksu_handle_sys_read` hook to BakaSU's 3-argument signature.
- Flashable packages: `FrostKernel-V3.4-Vanilla.zip` and
  `FrostKernel-V3.4-BakaSU.zip`.

## V3.4 (FrostKernel)

Base: Aqua Kernel V3.4 (`d81fee89be1c86979a2421933a0741f55918cc44`), Linux
4.14.357 reporting `5.10.275-FrostKernel`.

### Stability fixes

- Fixed the missing `cgroup_bpf_get()` reference in `cgroup_sk_clone()`,
  eliminating the `cgroup_bpf_release_fn` percpu-ref underflow and its
  use-after-free risk.
- Hardened socket cgroup reference handling when `CONFIG_CGROUP_NET_PRIO=y`:
  keep the cgroup pointer until net_prio/net_cls is actually activated, and
  preserve `no_refcnt` when the pointer is discarded.
- Added bounded timeouts and wakeup handling to the Microtrust TEE driver
  (`teei_forward_call()`, `fdrv_notify()`, `teei_change_log_status()`) so a
  stalled secure-world call can no longer block `system_server` during
  fingerprint authentication. The TEE switch worker stays alive after
  transient errors and its loop is bounded.
- Fixed WALT suspend clock handling, replaced scheduler accounting panics with
  clamped warnings, and guarded `walt_ktime_clock()` with
  `timekeeping_suspended`.
- Bounded MediaTek Wi-Fi whole-chip reset state and completion waits so stuck
  firmware cannot hang Wi-Fi enable/disable.
- Reduced Goodix fingerprint driver log spam.
- Ported standalone stability fixes from
  [KevinLmK0702/kernel_xiaomi_mt6833_mix](https://github.com/KevinLmK0702/kernel_xiaomi_mt6833_mix):
  cpufreq governor read-only sysfs protection, WALT suspend-clock guard, and
  increased accdet plugout debounce.

### Features

- Droidspaces/LXC container support: namespaces, seccomp filtering, cgroups
  and resource limits, devtmpfs, OverlayFS, tmpfs ACLs/xattrs, veth/bridge,
  IPv4/IPv6 NAT, macvlan, and UFW/Fail2Ban netfilter targets, plus
  `waitid(P_PIDFD)`, `utimensat(AT_EMPTY_PATH)`, `faccessat2`, and `clone3`
  fallback support.
- Mali Valhall **r38p1-01eac0** DDK with GED KPI/DVFS fixes and GPU OPP
  workqueue change, enabling Vulkan 1.3 when paired with the matching
  `mali_r38p1` userspace extension module.
- Companion `FrostKernel-HyperOSPatches` module adds the `5.10.275` alias to the HyperOS
  level-5 compatibility matrix, allowing the Droidspaces `CONFIG_SYSVIPC=y`
  and `CONFIG_IP6_NF_NAT=y` settings and removing the reboot warning.
- Kernel release now includes the `-FrostKernel` local-version suffix
  (`5.10.275-FrostKernel`).
- Flashable packages follow the Aqua-style release naming:
  `FrostKernel-V3.4-Vanilla.zip`; the updated root package is
  `FrostKernel-V3.4-BakaSU.zip`.

### Root variants

- **Vanilla** — no root integration.
- **BakaSU** — BakaSU + SUSFS v2.4 with the guarded post-exec descriptor hook.

### Previous base fixes included from AquaV3.5 history

- Removed the MGLRU backport, which the maintainer reports causes instability
  on this device.
- Fixed hostless PCM streams used by 64-bit voice-call audio HALs.
