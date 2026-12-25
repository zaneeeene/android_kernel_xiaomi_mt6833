#!/usr/bin/env python3
"""Source-level regression checks for the Goodix fingerprint concurrency fix."""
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
print('Goodix fingerprint concurrency regression passed')
