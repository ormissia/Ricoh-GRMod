#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check film capture, JPEG budgeting and Store on an App-exported GR IV HDF 1.21 RTOS.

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


def loaded_address(cam, site):
    def immediate(address):
        word = cam.r32(address)
        return ((word >> 4) & 0xf000) | (word & 0xfff)
    return immediate(site) | immediate(site + 4) << 16


def check_jpeg_sizes(cam, recipe, context, module):
    cam.factory_settings()
    shot = recipe.shoot
    scratch = sim.OBJ + 0x3700000
    geometry, model, view, settings, tile = (scratch + i for i in (0x20, 0x40, 0x80, 0xc0, 0x100))
    cam.w32(cam.call(0x538f8bb0) + 0x14, geometry)
    cam.w32(geometry, 0x54010d40)  # HDF ImageGeometry vtable.
    cam.w32(cam.call(0x53242154, cam.call(0x53240cac)), model)
    cam.w32(model + 4, 1)  # HDF board model.
    cam.w32(tile + 0x18, view)
    cam.w32(view, shot)
    cam.w32(view + 4, shot)

    # Use the first enabled stock in the export, as confirmed in the camera menu.
    selection = cam.r32(context + 26 * 4)
    menu = loaded_address(cam, selection)
    gauge = 0
    stock = cam.r8(cam.r32(menu + 4 + gauge * 4))
    cam.w32(cam.r32(menu), settings)
    cam.w16(sim.CUR + 4 + 0xd6, (gauge << 15) | (1 << 7) | (stock << (8 * gauge)))
    assert cam.call(selection) == 2 * stock + gauge
    hdr_switch = cam.r32(context + 27 * 4)
    if hdr_switch:
        cam.w8(hdr_switch, cam.r8(hdr_switch) & ~1)  # Camera HDR is active-low.

    sizes = ('L', 'M', 'S', 'XS')
    dimensions = [(6192, 4128), (4944, 3296), (3504, 2336), (1920, 1280)]
    crops = [(28, 0x3f800000), (35, 0x3fa04f89), (50, 0x3fe23119)]
    results = {}
    cam.call(0x538ad58c, scratch + 4)  # Native JPEG size calculator.
    for minimum, (mm, magnification) in enumerate(crops):
        cam.w32(shot + 0x7dc, magnification)
        for requested in range(len(sizes)):
            cam.w8(shot + 0x7e0, 0xff)
            cam.call(0x53380698, tile, requested)  # Applies the JPEG size and the crop's minimum.
            effective = cam.r8(shot + 0x7e0)
            assert effective == max(minimum, requested)
            cam.call(cam.r32(context + 45 * 4), shot, scratch, scratch + 2)
            assert (cam.r16(scratch), cam.r16(scratch + 2)) == dimensions[effective]
            ordinary = cam.call(0x5373737c, recipe.prop)
            cam.call(0x53737450, recipe.prop)  # Budget the recipe's buffers, including its JPEG partition (kind 4).
            extra = cam.call(0x537334c0, recipe.prop, 4) - ordinary
            assert extra > 0, (mm, sizes[requested], sizes[effective], 'film border skipped')
            cam.call(0x537370a0, recipe.prop, sim.IMG + 0xa000000)
            capacity = cam.r32(recipe.prop + 0x138)
            assert capacity == cam.call(0x538ada98, scratch + 4, shot) + extra
            cam.call(module, context, 24, shot, 0)
            results[f'{mm}mm {sizes[requested]}'] = {'effective': sizes[effective], 'extra_bytes': extra}
    cam.call(0x538ad56c, scratch + 4)
    return results


def check_gr_geometry(cam, recipe, context, module):
    shot = recipe.shoot
    selection = cam.r32(context + 26*4)
    calculator = sim.OBJ + 0x3700100
    setter, params, image_type, entry = (calculator + off for off in (0x100, 0x200, 0x300, 0x480))
    common, buffer, live = (calculator + off for off in (0x500, 0xc00, 0xd00))
    cam.w32(common + 0x518, buffer)
    cam.w32(buffer, live)
    cam.w32(setter + 4, params)
    cam.w32(params + 4, image_type)
    cam.w32(params + 8, shot)
    cam.w16(shot + 0x96c, 2026)
    cam.w8(shot + 0x96e, 1)
    cam.w8(shot + 0x96f, 1)
    assert cam.call(0x538262c4, setter) == 1  # Native JPEG EXIF context initialization.
    cam.call(0x538ad58c, calculator)
    results = {}
    # XS keeps the emulated native checks lightweight; verify both display directions as stored.
    cam.w32(shot + 0x7dc, sim.f32(1))
    cam.w8(shot + 0x7e0, 3)
    cam.wb(live, cam.rb(shot, 0x848))
    w, h = 1920, 1280
    matte = [(0, 0, .13658), (.02517, .02517, .22695), (.02517, .02517, .17959), (0, 0, .13658),
             (.02517, .17959, .13246), (0, 0, 0), (.02517, .02517, .17959), (0, 0, 0)]
    ordinary = cam.call(0x538ada98, calculator, shot)
    for direction, override, exif in [(0, None, 1), (1, None, 8), (2, None, 3), (3, None, 6), (0, 3, 6)]:
        cam.w8(live + 0xd8, direction)
        cam.w8(live + 0x6ac, direction ^ 1)
        cam.call(0x537763ec, common, shot)  # Native FE snapshot into this capture's ShootingInfo.
        cam.w8(live + 0xd8, direction ^ 1)
        cam.w8(shot + 0x71e83, override is not None)
        cam.w8(shot + 0x71e84, override or 0)
        cam.call(0x5382669c, setter, entry)  # Write the native JPEG Orientation value.
        assert cam.r16(entry + 0xc) == exif
        orientation = override if override is not None else direction
        for style, margins in enumerate(matte, 1):
            cam.w8(sim.CUR + 4 + 0x9af, 0xc0 + style)
            assert cam.call(selection) == 0x100 + style
            side, top, foot = (int(h * v/2 + .5)*2 for v in margins)
            fw, fh = (w + top + foot, h + 2*side) if orientation & 1 else (w + 2*side, h + top + foot)
            need = cam.call(0x5373737c, recipe.prop)
            target = cam.call(cam.r32(context + 41*4), calculator, 0, fw, fh)
            maximum = cam.call(cam.r32(context + 42*4), calculator, 0, fw, fh)
            cam.call(0x53737450, recipe.prop)
            assert cam.call(0x537334c0, recipe.prop, 4) == need + maximum - ordinary
            cam.call(0x537370a0, recipe.prop, sim.IMG + 0xa000000)
            assert cam.r32(recipe.prop + 0x134) == target
            assert cam.r32(recipe.prop + 0x138) == maximum
            cam.call(module, context, 24, shot, 0)
            suffix = '/RAW' if override is not None else ''
            results[f'{style:02d}/{orientation}{suffix}'] = [fw, fh]
    cam.call(0x538ad56c, calculator)
    return results


def check_play_switch(cam, recipe, context, module):
    cam.w8(sim.CUR + 4 + 0x9af, 0xd1)  # GR style 1 with Apply Only selected.
    assert cam.call(cam.r32(context + 26*4)) == 0x101
    cam.w8(recipe.shoot + 0x71e83, 0)
    cam.call(0x53737450, recipe.prop)
    event, payload = (sim.OBJ + off for off in (0x3701100, 0x3701200))
    cam.w32(event + 4, payload)
    cam.w8(payload, 2)
    cam.w32(payload + 4, 0)
    actions = []

    def dispatch(_uc, *_):
        actions.append(cam.reg(UC_ARM_REG_R1))
        cam._ret(1)

    handler = cam.mu.hook_add(UC_HOOK_CODE, dispatch, begin=0x53258098, end=0x53258098)
    cases = [(0x08000003, 0x1f, 9, False), (0x04000001, 0x1d, 0x15, False)]
    cases += [(screen, 0x1d, 0x15, True) for screen in (0x08000000, 0x08000002, 0x08000003,
                                                      0x0800000d, 0x08000010, 0x08000011)]
    for screen, raw, action, opens in cases:
        cam.w32(sim.APP_Q, screen)
        cam.w16(event, raw)
        cam.call(0x5325825c, 0, event)
        assert actions[-1] == action
        assert bool(cam.call(module, context, 31, 0, 0)) == opens, (hex(screen), hex(raw))
        cam.call(module, context, 39, 0, 0)
    cam.mu.hook_del(handler)
    cam.call(module, context, 24, recipe.shoot, 0)
    return len(cases)


def check(rtos):
    cam = sim.Cam(str(rtos))
    # Identify the product's film entry/context at the native single-photo budget adapter.
    budget = branch_target(cam, 0x537375a0, 0xeb)
    assert cam.r32(budget + 4) == 0xe3a01014, 'requires a film-enabled 1.21 RTOS'
    module = branch_target(cam, budget + 16, 0xea)
    context = loaded_address(cam, budget + 8)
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
    submissions = []
    key_reads = []
    store_keys = []
    def enter(uc, address, size, user):
        op = uc.reg_read(UC_ARM_REG_R1)
        if op == 4:
            assert cam.r32(uc.reg_read(UC_ARM_REG_R3) + 8) == jpeg_config
            saw_capture.append(True)
        elif op == 51:
            assert uc.reg_read(UC_ARM_REG_R2) == jpeg_config
            submissions.append(uc.reg_read(UC_ARM_REG_R3))
        elif op == 23:
            store_keys.append((uc.reg_read(UC_ARM_REG_R3), uc.reg_read(UC_ARM_REG_R2)))
    cam.mu.hook_add(UC_HOOK_CODE, enter, begin=module, end=module)
    def observe(uc, access, address, size, value, user):
        if saw_capture and not submissions:
            key_reads.append((address - jpeg_config, cam.r32(address)))
    cam.mu.hook_add(UC_HOOK_MEM_READ, observe, begin=jpeg_config + 0x30, end=jpeg_config + 0x37)
    # Execute builds the real packet. Stub the queue lookup and event reset, then
    # stop at the native submit call and verify the unowned shot passed through.
    queue = sim.OBJ + 0x3701000
    cam.w32(queue + 4, queue)
    lookup = cam.mu.hook_add(UC_HOOK_CODE, lambda *_: cam._ret(queue), begin=0x538ac53c, end=0x538ac53c)
    reset = cam.mu.hook_add(UC_HOOK_CODE, lambda *_: cam._ret(0), begin=0x53903c80, end=0x53903c80)
    stop = cam.mu.hook_add(UC_HOOK_CODE, lambda uc, *_: uc.emu_stop(), begin=0x53905bd4, end=0x53905bd4)
    cam.call(0x53728860, recipe.process, jpeg_message, count=250000)
    assert cam.reg(sim.UC_ARM_REG_PC) == 0x53905bd4 and saw_capture == [True]
    assert cam.reg(UC_ARM_REG_R0) == queue + 8 and cam.reg(UC_ARM_REG_R1) == recipe.process + 0x89fc
    assert submissions == [cam.r32(cam.reg(UC_ARM_REG_R1) + 8)]
    assert cam.rb(submissions[0], 32) == cam.rb(jpeg_config + 0x3c, 32)
    for hook in (lookup, reset, stop):
        cam.mu.hook_del(hook)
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
            'capture_matches_recipe_shot': key_reads == [(0x34, photo)],
            'jpeg_sizes': check_jpeg_sizes(cam, recipe, context, module),
            'gr_jpeg_sizes': check_gr_geometry(cam, recipe, context, module),
            'play_switch_cases': check_play_switch(cam, recipe, context, module)}


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('rtos', type=Path)
    result = check(cli.parse_args().rtos)
    print(json.dumps(result, indent=2))
    if not result['capture_matches_recipe_shot']:
        raise SystemExit('JPEG capture looked up a different object than its registered ShootingInfo')
