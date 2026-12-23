# FrostKernel

**FrostKernel** is a Linux 4.14.357 kernel for Xiaomi MT6833 devices, based on
[Addster09's Aqua Kernel V3.4](https://github.com/Addster09/android_kernel_xiaomi_mt6833)
and reporting release `5.10.275` for compatibility with the ROM's kernel checks.

It is built for the **POCO M4 Pro 5G / Redmi Note 11 5G (`evergreen` / `everpal`)**
on HyperOS V816.0.1.0.TGBMIXM and includes container support, stability fixes,
and a Mali Valhall r38p1 GPU driver with Vulkan 1.3 support.

## Features

### Stability fixes

- Fixed the missing `cgroup_bpf_get()` reference in `cgroup_sk_clone()`,
  eliminating the `cgroup_bpf_release_fn` percpu-ref underflow and its
  use-after-free risk.
- Hardened socket cgroup reference handling when `CONFIG_CGROUP_NET_PRIO=y`.
- Added bounded timeouts and wakeup handling to the Microtrust TEE driver so a
  stalled secure-world call can no longer block `system_server` during
  fingerprint authentication.
- Fixed WALT suspend clock handling and replaced scheduler accounting panics
  with clamped warnings.
- Bounded Wi-Fi whole-chip reset waits so stuck firmware cannot hang Wi-Fi
  enable/disable.
- Reduced Goodix fingerprint driver log spam.
- Ported additional standalone stability fixes from
  [KevinLmK0702/kernel_xiaomi_mt6833_mix](https://github.com/KevinLmK0702/kernel_xiaomi_mt6833_mix):
  cpufreq governor read-only sysfs protection, WALT suspend-clock guard, and
  increased accdet plugout debounce.

### Droidspaces container support

The kernel configuration and syscall backports include the Droidspaces/LXC
option set: namespaces, seccomp filtering, cgroups and resource limits,
devtmpfs, OverlayFS, tmpfs ACLs/xattrs, veth/bridge, IPv4/IPv6 NAT, macvlan,
and the UFW/Fail2Ban netfilter targets and matches. It also carries the
`waitid(P_PIDFD)`, `utimensat(AT_EMPTY_PATH)`, `faccessat2`, and `clone3`
fallback support needed by modern userspace.

### Mali r38p1 and Vulkan 1.3

The Mali Valhall **r38p1-01eac0** DDK is ported from the experimental branch of
KevinLmK0702's mix kernel, together with its GED KPI/DVFS fixes and GPU OPP
workqueue change. `CONFIG_MTK_GPU_VERSION` is set to `"mali valhall r38p1"`.

The matching userspace overlay comes from the `mali_r38p1` branch of
[KevinLmK0702/mix_kernel_extension](https://github.com/KevinLmK0702/mix_kernel_extension):

- `mali_r38p1_vk13-v6-vulkan.zip` — adds the Vulkan 1.3 ICD and permission
  declaration; SurfaceFlinger can use Skia Vulkan.
- `mali_r38p1_vk13-v6-gles.zip` — keeps SurfaceFlinger on GLES while apps still
  get Vulkan 1.3. Recommended on HyperOS if the Vulkan compositor shows the
  known desktop bottom black-band issue.

Kernel and userspace DDK versions must match. A mismatch causes EGL/Vulkan
initialization failures and `Kernel version mismatch` in `dmesg`.

### Version spoof and VINTF

The kernel reports `5.10.275` while remaining Linux 4.14.357. The companion
`FrostKernel-HyperOS-V816-Kver5.10.275-VintfCompat2.zip` module (KernelSU/Magisk,
not a kernel ZIP) adds the 5.10.275 alias to the ROM's level-5 compatibility
matrix so the reboot warning is gone. It keeps the module ID
`aqua_hyperos_vintf_compat` for in-place updates.

## Builds and releases

Builds are produced by the GitHub Actions workflow. Flashable packages follow
the usual Aqua-style release naming:

- `FrostKernel-V3.4-Vanilla.zip`
- `FrostKernel-V3.4-ReSukiSU.zip` (with the SUSFS exec-descriptor fix)

Each artifact also contains the compiled `Image.gz`, kernel config, version
headers, checksums, build metadata, and the companion VintfCompat2 module.
See [docs/build-notes.md](docs/build-notes.md) for the technical build log and
background on each fix.

## Installation

1. Download the flashable `FrostKernel-V3.4-*.zip` for your root setup
   (`ReSukiSU` or `Vanilla`).
2. Flash it with your kernel manager/recovery (AnyKernel3 ZIP).
3. Install `FrostKernel-HyperOS-V816-Kver5.10.275-VintfCompat2.zip` from your
   root manager if you want to remove the VINTF reboot warning.
4. For Vulkan 1.3, install the matching `mali_r38p1_vk13-v6-gles.zip` or
   `mali_r38p1_vk13-v6-vulkan.zip` module from the same root manager.
5. Reboot.

Verify the reported kernel with `uname -r` (`5.10.275`). With the Vulkan variant,
`dumpsys SurfaceFlinger | grep -E 'RE (Vulkan|GLES)'` shows the active renderer.

## Credits

- [Addster09](https://github.com/Addster09) — Aqua Kernel V3.4 base.
- [KevinLmK0702](https://github.com/KevinLmK0702) — mix kernel stability fixes
  and Mali r38p1 DDK; userspace Mali extension module.
- All upstream Linux, MediaTek, Arm, and KernelSU/SUSFS contributors.

## License

The kernel source is licensed under the GNU General Public License v2.0 unless
otherwise noted. Userspace Mali binaries in the extension module remain the
property of Arm/MediaTek and are distributed under their original terms.
