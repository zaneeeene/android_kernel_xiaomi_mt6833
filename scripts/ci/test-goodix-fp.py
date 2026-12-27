#!/usr/bin/env python3
"""Source-level regression checks for Goodix/FPC fingerprint safety fixes."""
from pathlib import Path
import re
import sys

root = Path(sys.argv[1])
c_path = root / 'drivers/input/fingerprint/goodix/gf_spi_tee.c'
h_path = root / 'drivers/input/fingerprint/goodix/gf_spi_tee.h'
c = c_path.read_text()
h = h_path.read_text()

for field in ('struct mutex state_lock;', 'spinlock_t flag_lock;', 'int clk_ref;'):
    assert field in h, f'missing struct field: {field}'

def function_body(text, name):
    match = re.search(r'\b' + re.escape(name) + r'\([^)]*\)\s*\{', text)
    assert match, f'missing function: {name}'
    start = match.end()
    depth = 1
    i = start
    while i < len(text) and depth:
        if text[i] == '{':
            depth += 1
        elif text[i] == '}':
            depth -= 1
        i += 1
    assert depth == 0, f'unterminated function: {name}'
    return text[start:i - 1]

assert 'mutex_lock(&gf_dev->state_lock);' in function_body(c, 'gf_spi_clk_enable'), \
    'SPI clock transitions are not serialized'
assert 'gf_dev->clk_ref' in function_body(c, 'gf_spi_clk_enable'), \
    'SPI clock reference counting was lost'
for name in ('gf_enable_irq', 'gf_disable_irq'):
    body = function_body(c, name)
    assert 'state_lock' in body, f'{name} is not serialized'
irq_body = function_body(c, 'gf_irq')
assert 'spin_lock_irqsave(&gf_dev->flag_lock' in irq_body, \
    'gf_irq flag access is not protected'
notifier_body = function_body(c, 'gf_fb_notifier_callback')
assert notifier_body.count('spin_lock_irqsave(&gf_dev->flag_lock') >= 2, \
    'DRM blank notifier flag access is not protected'
init_body = function_body(c, 'gf_init')
for init in ('spin_lock_init(&goodix_dev.flag_lock);',
             'mutex_init(&goodix_dev.state_lock);'):
    assert init in init_body, f'missing lock initialization: {init}'
assert 'static struct wakeup_source *fp_wakesrc;' in c, \
    'Goodix wakeup source should be a checked pointer'
assert 'if (fp_wakesrc != NULL)' in irq_body, \
    'Goodix IRQ must guard against a missing wakeup source'
probe_body = function_body(c, 'gf_probe')
assert 'wakeup_source_register(&pdev->dev, "fp_wakesrc")' in probe_body and \
       'if (fp_wakesrc == NULL)' in probe_body, \
    'Goodix probe must check wakeup_source_register failure'
remove_body = function_body(c, 'gf_remove')
assert 'wakeup_source_unregister(fp_wakesrc);' in remove_body and \
       'fp_wakesrc = NULL;' in remove_body, \
    'Goodix remove must unregister and clear the wakeup source'

fpc = (root / 'drivers/input/fingerprint/fpc1542/mtk_spi.c').read_text()
fpc_irq = function_body(fpc, 'fpc_irq_handler')
assert 'fpc->ttw_wl != NULL' in fpc_irq, \
    'FPC IRQ must guard against a missing wakeup source'
fpc_probe = function_body(fpc, 'mtk6797_probe')
assert 'if (fpc->ttw_wl == NULL)' in fpc_probe, \
    'FPC probe must check wakeup_source_register failure'
assert 'wakeup_source_unregister(fpc->ttw_wl);' in fpc_probe, \
    'FPC probe must release the wakeup source when sysfs setup fails'
fpc_remove = function_body(fpc, 'mtk6797_remove')
assert 'wakeup_source_unregister(fpc->ttw_wl);' in fpc_remove and \
       'fpc->ttw_wl = NULL;' in fpc_remove, \
    'FPC remove must unregister and clear the wakeup source'
print('Goodix/FPC fingerprint safety regression passed')
