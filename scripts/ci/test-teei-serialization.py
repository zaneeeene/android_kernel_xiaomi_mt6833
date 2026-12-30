#!/usr/bin/env python3
"""Source-level regression checks for Microtrust TEEI protocol serialization."""
from pathlib import Path
import re
import sys

root = Path(sys.argv[1])
drv = root / 'drivers/misc/mediatek/teei/400/tz_driver'
sq = (drv / 'switch_queue.c').read_text()
sq_h = (drv / 'include/switch_queue.h').read_text()


def function_body(text, name):
    match = re.search(r'\b' + re.escape(name) + r'\([^;{]*\)\s*\{', text)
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


assert 'static DEFINE_MUTEX(teei_protocol_lock);' in sq, \
    'TEEI protocol submission lock is missing'
assert 'void teei_lock_protocol(void)' in sq and \
       'void teei_unlock_protocol(void)' in sq, \
    'TEEI protocol lock helpers are missing'
assert 'teei_lock_protocol(void);' in sq_h and \
       'teei_unlock_protocol(void);' in sq_h, \
    'TEEI protocol lock helpers are not declared'

handler = function_body(sq, 'handle_all_switch_task')
lock_at = handler.find('teei_lock_protocol();')
get_at = handler.find('teei_get_task_from_link();')
unlock_at = handler.find('teei_unlock_protocol();')
handle_at = handler.find('handle_one_switch_task(entry);')
assert 0 <= lock_at < get_at < unlock_at < handle_at, \
    'switch worker must pop a task under the protocol lock before dispatching it'

checks = {
    'teei_smc_call.c': ['teei_forward_call'],
    'fdrv.c': ['create_fdrv', 'fdrv_notify'],
    'tz_log.c': ['teei_change_log_status'],
    'backward_driver.c': ['register_shared_param_buf', 'reetime_handle',
                          'vfs_handle', 'handle_load_img_call'],
    'teei_client_main.c': ['nq_cpu_up_prep', 'nq_cpu_down_prep',
                           't_os_load_image', 'boot_stage1'],
    'notify_queue.c': ['create_notify_queue'],
}

for filename, names in checks.items():
    text = (drv / filename).read_text()
    for name in names:
        body = function_body(text, name)
        lock_at = body.find('teei_lock_protocol();')
        work_at = body.find('add_work_entry(')
        notify_at = body.find('teei_notify_switch_fn();')
        assert lock_at >= 0 and work_at > lock_at, \
            f'{filename}:{name} does not hold the TEEI protocol lock'
        if notify_at >= 0 and ('add_nq_entry(' in body or
                               'add_bdrv_nq_entry(' in body):
            unlock_at = body.find('teei_unlock_protocol();', notify_at)
            assert 0 <= lock_at < work_at < notify_at < unlock_at, \
                f'{filename}:{name} notifies before releasing the protocol lock'
        else:
            unlock_at = body.find('teei_unlock_protocol();', work_at)
            assert 0 <= lock_at < work_at < unlock_at, \
                f'{filename}:{name} adds a work entry outside the protocol lock'

irq = (drv / 'irq_register.c').read_text()
smc = function_body(irq, 'teei_smc')
assert 'cond_resched();' in smc, \
    'TEEI SMC wait loop must yield while waiting for the secure world'
assert 'state=0x%llx' in smc, \
    'TEEI SMC timeout should report the stalled state'
irq_branch = smc.find('smc_type == SMC_CALL_INTERRUPTED_IRQ')
branch_end = smc.find('} else {', irq_branch)
assert 0 <= irq_branch < branch_end, 'missing interrupted-SMC branch'
resume = smc[irq_branch:branch_end]
drain = resume.find('retVal = ut_smc_handler();')
sched = resume.find('smc_type = teei_secure_call(', drain)
assert 0 <= drain < sched, \
    '0x54 SMC interruptions must drain the pending TEEI IRQ with ut_smc_handler()'
assert 'if (time_after_eq(jiffies, irq_drain_at)) {' in resume[:drain], \
    'interrupted-SMC IRQ drain must be delayed so normal NT_SCHED_T rounds run first'
assert 'TEEI_SMC_IRQ_DRAIN_DELAY_MS' in resume, \
    'interrupted-SMC IRQ drain delay is not configured'
assert 'break;' not in resume and 'retVal = 0;' not in resume, \
    'an interrupted SMC must be resumed, not reported as completed'
assert 'NT_SCHED_T' in resume[sched:], \
    'interrupted-SMC branch must resume with NT_SCHED_T'
assert 'continue;' in resume, \
    'interrupted-SMC branch must continue the switch loop'
assert 'retVal = -EIO;' not in resume, \
    'interrupted SMC must not drop the task on TEEI_WORK_DONE'
assert 'msleep(' not in smc, \
    'interrupted-SMC rounds must not sleep; it delays unlock by seconds'

soter_dir = drv.parent / 'tee/soter'
call_c = (soter_dir / 'call.c').read_text()
core_c = (soter_dir / 'core.c').read_text()
for name in ('soter_open_session', 'soter_invoke_func'):
    body = function_body(call_c, name)
    assert 'bool leak_shm = false;' in body and \
           'if (!leak_shm)' in body and \
           'call_rc == -ETIMEDOUT' in body, \
        f'{name} frees shared memory still referenced by a timed-out TEE request'
close = function_body(call_c, 'soter_close_session')
assert 'soter_do_call_with_arg(ctx, msg_parg) != -ETIMEDOUT' in close, \
    'soter_close_session must keep shared memory after a timeout'
release = function_body(core_c, 'soter_release')
assert 'bool leak_shm = false;' in release and \
       'soter_do_call_with_arg(ctx, parg) == -ETIMEDOUT' in release and \
       '!IS_ERR(shm) && !leak_shm' in release, \
    'soter_release must keep shared memory after a close-session timeout'

nq = (drv / 'notify_queue.c').read_text()
get_nq = function_body(nq, 'get_nq_entry')
assert 'READ_ONCE(temp_head->put_index)' in get_nq and \
       'smp_rmb();' in get_nq, \
    'response queue must order put_index before reading the entry'

print('TEEI protocol serialization regression passed')
