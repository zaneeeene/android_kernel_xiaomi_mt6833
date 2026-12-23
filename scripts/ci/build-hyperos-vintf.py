#!/usr/bin/env python3
"""Build a guarded ROM-specific overlay for the existing release spoof."""
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import re
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile

FINGERPRINT = 'POCO/evergreen_global/evergreen:13/TP1A.220624.014/V816.0.1.0.TGBMIXM:user/release-keys'
SOURCE_SHA256 = 'b9b688341525d7a2998badfaaca3346076af05ec3c12c220ecad365dd885d0cc'
TARGET = 'system/etc/vintf/compatibility_matrix.5.xml'
# Droidspaces enables these; the stock FCM forbids them for Android kernels.
RELAXED_KERNEL_CONFIGS = ('CONFIG_SYSVIPC', 'CONFIG_IP6_NF_NAT')


def relax_kernel_block(block):
    for key in RELAXED_KERNEL_CONFIGS:
        pattern = (r'(<key>' + re.escape(key) +
                   r'</key>\s*<value type="tristate">)n(</value>)')
        block = re.sub(pattern, r'\1y\2', block)
    return block


def semantic_tree(element):
    return (element.tag, sorted(element.attrib.items()), (element.text or '').strip(),
            [semantic_tree(child) for child in element])


def main():
    source = Path(sys.argv[1])
    destination = Path(sys.argv[2])
    destination.mkdir(parents=True, exist_ok=True)
    assert hashlib.sha256(source.read_bytes()).hexdigest() == SOURCE_SHA256
    original = source.read_text()
    original_tree = ET.fromstring(original)
    assert original_tree.attrib == {'version': '5.0', 'type': 'framework', 'level': '5'}, original_tree.attrib
    assert not any(k.get('version', '').startswith('5.10.') for k in original_tree.findall('kernel'))
    blocks = re.findall(r'    <kernel\b[^>]*>.*?    </kernel>', original, flags=re.S)
    blocks = [b for b in blocks if re.match(r'    <kernel\b[^>]*version="4\.14\.', b)]
    expected = [k for k in original_tree.findall('kernel') if k.get('version', '').startswith('4.14.')]
    assert len(blocks) == len(expected) and len(blocks) > 1, len(blocks)
    clones = [relax_kernel_block(
                  re.sub(r'version="4\.14\.[0-9]+"',
                         'version="5.10.275"', b, count=1))
              for b in blocks]
    comment = ('    <!-- VintfCompat2: FrostKernel (Aqua 4.14.357 base) reports 5.10.275. The entries below\n'
               '         retain this ROM\'s 4.14 kernel requirements and conditions,\n'
               '         except CONFIG_SYSVIPC and CONFIG_IP6_NF_NAT are allowed as y\n'
               '         because the Droidspaces configuration enables them.\n'
               '         This release alias does not certify Linux 5.10 functionality. -->\n')
    assert original.count('</compatibility-matrix>') == 1
    modified = original.replace('</compatibility-matrix>', comment + '\n'.join(clones) + '\n</compatibility-matrix>')
    tree = ET.fromstring(modified)
    aliases = [k for k in tree.findall('kernel') if k.get('version') == '5.10.275']
    assert len(aliases) == len(expected)
    for before, alias, block in zip(expected, aliases, blocks):
        expected_alias = ET.fromstring(relax_kernel_block(
            re.sub(r'version="4\.14\.[0-9]+"',
                   'version="5.10.275"', block, count=1)))
        assert semantic_tree(alias) == semantic_tree(expected_alias)
        tree.remove(alias)
    assert semantic_tree(tree) == semantic_tree(original_tree), 'Existing compatibility rules changed'
    base_hash = SOURCE_SHA256
    temporary = tempfile.TemporaryDirectory(prefix='aqua-vintf-')
    output = Path(temporary.name)
    (output / 'system/etc/vintf').mkdir(parents=True, exist_ok=True)
    (output / TARGET).write_text(modified)
    (output / 'module.prop').write_text(
        'id=aqua_hyperos_vintf_compat\nname=FrostKernel 5.10 release alias for HyperOS V816\n'
        'version=VintfCompat2\nversionCode=2\nauthor=Zane\n'
        'description=FrostKernel compatibility matrix alias for the Aqua 4.14 base reporting 5.10.275. '
        'Retains the stock 4.14 config and HAL checks, allowing the Droidspaces SYSVIPC and '
        'IPv6 NAT options. Requires system file mounting.\n')
    (output / 'customize.sh').write_text(f'''#!/system/bin/sh
[ "$BOOTMODE" = true ] || abort "Install using the root manager in Android."
[ "$(getprop ro.product.device)" = evergreen ] || abort "Only evergreen is supported."
[ "$(getprop ro.build.fingerprint)" = '{FINGERPRINT}' ] || abort "This module is only for HyperOS V816.0.1.0.TGBMIXM."
case "$(uname -r)" in 5.10.275*) ;; *) abort "This module requires the FrostKernel 5.10.275 release spoof." ;; esac
stock=/system/etc/vintf/compatibility_matrix.5.xml
actual=$(sha256sum "$stock") || abort "Cannot read the framework matrix."
actual=${{actual%% *}}
[ "$actual" = {base_hash} ] || abort "Matrix differs from the tested ROM; remove conflicting overlays first."
ui_print "Adding the reported 5.10.275 release as an alias of the real 4.14 requirements."
ui_print "All original kernel config, conditional and HAL checks remain."
ui_print "KernelSU/ReSukiSU requires a working system file mount metamodule."
ui_print "Disable this module before reverting to an unspoofed kernel or changing ROM."
set_perm_recursive "$MODPATH" 0 0 0755 0644
''')
    installer = output / 'META-INF/com/google/android'
    installer.mkdir(parents=True, exist_ok=True)
    (installer / 'updater-script').write_text('#MAGISK\n')
    (installer / 'update-binary').write_text('''#!/sbin/sh
umask 022
OUTFD=$2
ZIPFILE=$3
if [ ! -f /data/adb/magisk/util_functions.sh ]; then
  echo "Root manager installation required."
  exit 1
fi
. /data/adb/magisk/util_functions.sh
install_module
exit 0
''')
    package = destination / 'FrostKernel-HyperOS-V816-Kver5.10.275-VintfCompat2.zip'
    with zipfile.ZipFile(package, 'w', zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(output.rglob('*')):
            if path.is_file():
                info = zipfile.ZipInfo(path.relative_to(output).as_posix(), (2026, 12, 4, 0, 0, 0))
                info.external_attr = (0o100755 if path.name in ('update-binary', 'customize.sh') else 0o100644) << 16
                archive.writestr(info, path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED)
    state = {'package': str(package), 'original_matrix_sha256': base_hash,
             'overlay_matrix_sha256': hashlib.sha256(modified.encode()).hexdigest(),
             'package_sha256': hashlib.sha256(package.read_bytes()).hexdigest(),
             'kernel_alias_entries': len(aliases),
             'relaxed_kernel_configs': list(RELAXED_KERNEL_CONFIGS),
             'rom_fingerprint': FINGERPRINT}
    (destination / 'VintfCompat2-manifest.json').write_text(json.dumps(state, indent=2) + '\n')
    print(json.dumps(state, indent=2))
    temporary.cleanup()


if __name__ == '__main__':
    main()
