#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check that 1.21 film capture and Store select the shot sent by the stock recipe dispatcher.

Run with a film-enabled App-exported RTOS. The existing camera simulator supplies the normal
recipe and OS services. No image descriptors, JPEG pixels, or private owner keys are supplied.
"""
import argparse
import hashlib
import json
from pathlib import Path
import sys

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'handnight'))
import sim


def branch_target(cam, address, opcode):
    word = cam.r32(address)
    assert word >> 24 == opcode, hex(address)
    return address + 8 + 4 * (((word & 0xffffff) ^ 0x800000) - 0x800000)


def check(rtos):
    cam = sim.Cam(str(rtos))
    # Identify the product's film entry/context at the native single-photo budget adapter.
    budget = branch_target(cam, 0x537375a0, 0xeb)
    assert cam.r32(budget + 4) == 0xe3a01014, 'requires a film-enabled 1.21 RTOS'
    module = branch_target(cam, budget + 16, 0xea)
    def immediate(address):
        word = cam.r32(address)
        return ((word >> 4) & 0xf000) | (word & 0xfff)
    context = immediate(budget + 8) | immediate(budget + 12) << 16
    recipe = sim.Recipe(cam, 0, 6208, 4128, {0x7dc: (4, sim.f32(1))})
    cam.w8(recipe.params + 0xd, 0)
    cam.w8(recipe.params + 0xc, 1)
    jpeg_message = recipe.module(7)['post'][1]
    jpeg_config = cam.r32(jpeg_message + 8)
    photo = recipe.shoot
    assert cam.r32(jpeg_config + 0x34) == photo
    assert cam.r32(jpeg_config + 0x30) != photo
    assert cam.r32(jpeg_config + 0x38) == recipe.params
    pictures = [cam.r32(jpeg_config + 0x3c + 4 * i) for i in range(4)]
    outputs = [cam.r32(jpeg_config + 0x4c + 4 * i) for i in range(4)]
    assert pictures == [recipe.prop + i for i in (0xb0, 0xd0, 0xf0, 0x110)]
    assert outputs == [recipe.prop + i for i in (0x130, 0x148, 0x160, 0x178)]
    # A normal post initializes the same private state that an enabled budget uses. An empty
    # registry deliberately makes the first lookup return to the OEM encoder without touching pixels.
    cam.call(module, context, 1, 0, 0, count=200000)
    assert cam.r32(cam.r32(context + 12))
    saw_capture = []
    key_reads = []
    store_keys = []
    def enter(uc, address, size, user):
        op = uc.reg_read(UC_ARM_REG_R1)
        if op == 4:
            assert cam.r32(uc.reg_read(UC_ARM_REG_R3) + 8) == jpeg_config
            saw_capture.append(True)
        elif op == 23:
            store_keys.append((uc.reg_read(UC_ARM_REG_R3), uc.reg_read(UC_ARM_REG_R2)))
    cam.mu.hook_add(UC_HOOK_CODE, enter, begin=module, end=module)
    def observe(uc, access, address, size, value, user):
        if saw_capture:
            key_reads.append((address - jpeg_config, cam.r32(address)))
    cam.mu.hook_add(UC_HOOK_MEM_READ, observe, begin=jpeg_config + 0x30, end=jpeg_config + 0x37)
    body = cam.r32(context + 37 * 4)
    stop = cam.mu.hook_add(UC_HOOK_CODE, lambda uc, *_: uc.emu_stop(), begin=body, end=body)
    cam.call(0x53728860, recipe.process, jpeg_message, count=250000)
    assert cam.reg(sim.UC_ARM_REG_PC) == body and saw_capture == [True]
    cam.mu.hook_del(stop)
    store_message = recipe.module(8)['post'][1]
    store_config = cam.r32(store_message + 8)
    assert cam.r32(store_config + 0x34) == photo
    # Run the native Store entry until all three geometry records have been dispatched. The
    # record filler is omitted here because this test deliberately has no compressed surfaces.
    packet = sim.OBJ + 0x3800000
    cam.w32(recipe.process + 0x89fc, packet)
    def storage(_uc, *_):
        cam._ret(packet + 0x4000)
    cam.mu.hook_add(UC_HOOK_CODE, storage, begin=0x538e2e9c, end=0x538e2e9c)
    cam.mu.hook_add(UC_HOOK_CODE, lambda _uc, *_: cam._ret(0), begin=0x53730ee0, end=0x53730ee0)
    cam.mu.hook_add(UC_HOOK_CODE, lambda uc, *_: uc.emu_stop(), begin=0x537321b8, end=0x537321b8)
    cam.call(0x53731f14, recipe.process, store_config, count=250000)
    assert cam.reg(sim.UC_ARM_REG_PC) == 0x537321b8
    assert store_keys == [(i, photo) for i in range(3)], store_keys
    return {'firmware_sha256': hashlib.sha256(cam.rt).hexdigest(), 'jpeg_config': hex(jpeg_config),
            'store_config': hex(store_config), 'recipe': hex(recipe.prop), 'shooting_info': hex(photo),
            'jpeg_inputs': [hex(i) for i in pictures], 'jpeg_outputs': [hex(i) for i in outputs],
            'capture_lookup': [(hex(off), hex(ptr)) for off, ptr in key_reads],
            'three_store_shooting_infos': [hex(p) for _, p in store_keys],
            'capture_matches_recipe_shot': key_reads == [(0x34, photo)]}


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('rtos', type=Path)
    result = check(cli.parse_args().rtos)
    print(json.dumps(result, indent=2))
    if not result['capture_matches_recipe_shot']:
        raise SystemExit('JPEG capture looked up a different object than its registered ShootingInfo')
