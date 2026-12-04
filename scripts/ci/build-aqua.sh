#!/usr/bin/env bash
# AquaV3.4's build procedure, with release-date dependency revisions.
set -euo pipefail

if [[ "${GITHUB_ACTIONS:-}" != true || "${RUNNER_OS:-}" != Linux ]]; then
    echo 'This build script runs only on a GitHub-hosted Linux Actions runner.' >&2
    exit 1
fi

variant="${1:?Expected Vanilla or ReSukiSU}"
case "$variant" in Vanilla|ReSukiSU) ;; *) exit 2 ;; esac
source_dir="$PWD"
deps="${RUNNER_TEMP:?}/aqua34-deps"
toolchain="$deps/clang"
mkdir -p "$deps" "$toolchain" artifacts out

KSU_REV=23a40c0f1dc047ee73a1dfd70a3f14df70021cac
HOOKS_REV=4fc7cc0ad09a9f30fae9bc65e6d8c3066318ed08
PATCHES_REV=45055043089592f753743b24e50418137e2a1bc9
ANYKERNEL_REV=880c56adb54d6c46062a2fe4242a81a8f0da4d05
CLANG_SHA256=acbdbbcd0a194506ec076e58dbb161ad587b06e9a59a7ac46aca94a7e04b0e16

fetch_revision() {
    local url="$1" revision="$2" destination="$3"
    git init -q "$destination"
    git -C "$destination" fetch --depth=1 "$url" "$revision"
    git -C "$destination" checkout -q --detach FETCH_HEAD
    test "$(git -C "$destination" rev-parse HEAD)" = "$revision"
}

curl --fail --location --retry 4 --retry-all-errors \
    https://github.com/ZyCromerZ/Clang/releases/download/22.0.0git-20250928-release/Clang-22.0.0git-20250928.tar.gz \
    --output "$deps/clang.tar.gz"
printf '%s  %s\n' "$CLANG_SHA256" "$deps/clang.tar.gz" | sha256sum --check -
tar -xzf "$deps/clang.tar.gz" -C "$toolchain"
export PATH="$toolchain/bin:$PATH"
export CC=clang LD=ld.lld ARCH=arm64
export KBUILD_BUILD_USER=Zane KBUILD_BUILD_HOST=github-actions
export KBUILD_BUILD_TIMESTAMP="$(LC_ALL=C TZ=UTC git show -s --date=format-local:'%a %b %e %T %Z %Y' --format=%cd HEAD)"
export CCACHE_DIR="$deps/ccache"
ccache --max-size=2G
clang --version

if [[ "$variant" == ReSukiSU ]]; then
    curl --fail --location --retry 4 --retry-all-errors \
        "https://raw.githubusercontent.com/ReSukiSU/ReSukiSU/$KSU_REV/kernel/setup.sh" \
        --output "$deps/setup-ksu.sh"
    bash "$deps/setup-ksu.sh" "$KSU_REV"
    test "$(git -C KernelSU rev-parse HEAD)" = "$KSU_REV"
    fetch_revision https://github.com/JackA1ltman/NonGKI_Kernel_Build_2nd.git \
        "$HOOKS_REV" "$deps/SU_patch"
    for hook in "$deps/SU_patch"/Patches/*sh; do
        bash "$hook"
    done
    python3 scripts/ci/prepare-susfs.py \
        "$deps/SU_patch/Patches/Patch/susfs_patch_to_4.14.patch" "$deps/susfs-aqua34.patch"
    patch --batch --fuzz=0 --dry-run -p1 < "$deps/susfs-aqua34.patch"
    patch --batch --fuzz=0 -p1 < "$deps/susfs-aqua34.patch"
    for name in defconfig-Enable-KSU-and-SUSFS.patch; do
        curl --fail --location --retry 4 --retry-all-errors \
            "https://raw.githubusercontent.com/Addster09/EverpalPatches/$PATCHES_REV/KSUPatches/$name" \
            --output "$deps/$name"
        patch --batch -p1 < "$deps/$name"
    done
    python3 scripts/ci/fix-susfs-exec.py fs/exec.c
    python3 scripts/ci/test-susfs-exec.py fs/exec.c drivers/kernelsu/feature/sucompat.c
    # This direct hook makes ReSukiSU's fallback LSM callback skip FD creation.
    grep -q 'ksu_install_su_fd' fs/exec.c
fi

# Preserve the real VERSION/PATCHLEVEL/SUBLEVEL used by source compatibility
# tests. Only KERNELVERSION, and consequently UTS_RELEASE, is spoofed.
python3 - <<'PY'
from pathlib import Path
lines = Path('Makefile').read_text().splitlines()
assert [line for line in lines if line.startswith('KERNELVERSION =')] == [
    'KERNELVERSION = 5$(if 10,.10$(if 275,.275))'
]
assert lines[1:4] == ['VERSION = 4', 'PATCHLEVEL = 14', 'SUBLEVEL = 357']
PY

make_args=(O=out ARCH=arm64 'CC=ccache clang' LD=ld.lld LLVM=1 LLVM_IAS=1
    CROSS_COMPILE=aarch64-linux-gnu- CROSS_COMPILE_ARM32=arm-linux-gnueabi-
    'KCFLAGS=-Wno-error=default-const-init-var-unsafe')
python3 scripts/ci/test-wlan-trx.py "$source_dir"
python3 scripts/ci/test-kernel-banner.py "$source_dir"
make "${make_args[@]}" everpal_defconfig
if [[ "$variant" == ReSukiSU ]]; then
    grep -qx 'CONFIG_KSU=y' out/.config
    grep -qx 'CONFIG_KSU_SUSFS=y' out/.config
fi
make -j"$(nproc)" "${make_args[@]}" Image.gz dtbs
test -s out/arch/arm64/boot/Image.gz
python3 - <<'PY'
from pathlib import Path
import gzip, re
header = Path('out/include/generated/utsrelease.h').read_text().strip()
assert re.fullmatch(r'#define UTS_RELEASE "5\.10\.275[^"\n]*"', header), header
image = gzip.decompress(Path('out/arch/arm64/boot/Image.gz').read_bytes())
banner = re.search(rb'Linux version 5\.10\.275[^\x00\n]*', image)
assert banner, 'Compiled image does not contain the spoofed release'
print(header)
print(banner[0].decode(errors='replace'))
PY
python3 scripts/ci/test-kernel-banner.py "$source_dir" out/arch/arm64/boot/Image.gz

fetch_revision https://github.com/Addster09/AnyKernel3.git \
    "$ANYKERNEL_REV" "$deps/AnyKernel3"
cp out/arch/arm64/boot/Image.gz "$deps/AnyKernel3/Image.gz"
package="AquaKernel-V3.4-$variant-Kver5.10.275-WifiFix1-BannerFix1.zip"
if [[ "$variant" == ReSukiSU ]]; then
    package="AquaKernel-V3.4-$variant-Kver5.10.275-ExecFix1-WifiFix1-BannerFix1.zip"
fi
(
    cd "$deps/AnyKernel3"
    zip -q -r9 "$source_dir/artifacts/$package" . \
        -x '.git/*' '.github/*' README.md '*placeholder'
)
cp out/arch/arm64/boot/Image.gz artifacts/
cp out/.config artifacts/kernel.config
cp out/include/generated/utsrelease.h artifacts/
cp out/include/generated/compile.h artifacts/
cp out/include/generated/uapi/linux/version.h artifacts/linux-version.h
cp scripts/ci/stable-commits.txt artifacts/stable-commits.txt
python3 scripts/ci/build-hyperos-vintf.py \
    scripts/ci/fixtures/hyperos-v816-matrix.5.xml artifacts
git diff > artifacts/build-source-changes.diff
if [[ "$variant" == ReSukiSU ]]; then
    git -C KernelSU diff > artifacts/resukisu-source-changes.diff
fi
{
    printf 'Source: Addster09/android_kernel_xiaomi_mt6833 tag AquaV3.4\n'
    printf 'Base commit: d81fee89be1c86979a2421933a0741f55918cc44\n'
    printf 'Build commit: %s\nVariant: %s\n' "$(git rev-parse HEAD)" "$variant"
    printf 'Reported kernel version: 5.10.275\nReal source version: 4.14.357\n'
    printf 'Selected kernel fixes: MGLRU removal and 64-bit hostless PCM\n'
    printf 'WifiFix1: legacy CONNAC PLE counters, packed TLVs, error propagation\n'
    printf 'WLAN regression: six hardware-stub configurations passed\n'
    printf 'BannerFix1: bracket compiler annotations for HyperOS Settings parsing\n'
    printf 'HyperOS boot warning requires the separate VintfCompat1 module\n'
    printf 'KERNELVERSION = 5$(if 10,.10$(if 275,.275))\n'
    printf 'AnyKernel3: %s\nClang SHA-256: %s\n' "$ANYKERNEL_REV" "$CLANG_SHA256"
    if [[ "$variant" == ReSukiSU ]]; then
        printf 'ReSukiSU: %s\nHook patches: %s\nEverpal patches: %s\n' \
            "$KSU_REV" "$HOOKS_REV" "$PATCHES_REV"
        printf 'ExecFix1: install SU session FD only after successful SU exec\n'
        printf 'Descriptor regression: 16 userspace harness cases passed\n'
    fi
    cat artifacts/utsrelease.h
    clang --version
} > artifacts/build-info.txt
(
    cd artifacts
    sha256sum "$package" Image.gz kernel.config utsrelease.h compile.h linux-version.h \
        build-source-changes.diff build-info.txt stable-commits.txt > SHA256SUMS
    sha256sum Aqua-HyperOS-V816-Kver5.10.275-VintfCompat1.zip \
        VintfCompat1-manifest.json >> SHA256SUMS
    if [[ "$variant" == ReSukiSU ]]; then
        sha256sum resukisu-source-changes.diff >> SHA256SUMS
    fi
)
cat artifacts/build-info.txt
cat artifacts/SHA256SUMS
