#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise Play during capture on the compiled ARM module, without a camera image.

The module owns the real JPEG input planes, border rendering, preview cache and
UI callback. Stub the native JPEG engine, mailbox, display and card notifications.
"""
import base64
import hashlib
import re
import struct
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_ARM
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_SP
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3

ASSET = Path(__file__).resolve().parents[4] / "core/src/fw/gr4v121/aspect/filmedge-code.ts"
REGS = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)
CODE, STOP, CONTEXT, QUEUE, SCREEN, DISPLAY = 0x100000, 0x180000, 0x200000, 0x202000, 0x203000, 0x204000
STORE, COMMAND, SHOT, RECIPE, CONFIG, ARGS, JPEG = 0x220000, 0x221000, 0x300000, 0x410000, 0x420000, 0x421000, 0x500000
DISPLAY_READY = 0x539228fc
PACKET = CONFIG + 0x200
SUBMIT_RETURN = 0x53000100


class Camera:
    def __init__(self, module):
        self.mu = u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        u.mem_map(CODE, 0x2000000)
        u.mem_map(0x53000000, 0x1000000)
        u.mem_write(CODE, module)
        u.hook_add(UC_HOOK_CODE, self.native, None, 0x53000000, 0x53ffffff)
        self.heap = 0x900000
        self.canvas = None
        self.events, self.messages, self.frames = [], [], []
        self.interrupt = self.low_memory = self.index_missing = False
        self.services = {
            0x53240cac: CONTEXT, 0x53240e20: QUEUE, 0x536ba5e8: CONTEXT, 0x536ba770: SCREEN,
            0x536ba8b0: CONTEXT, 0x536c29f8: 1, 0x536c2b04: 0, 0x536c2b14: 1, 0x539223ac: DISPLAY,
            0x53922584: 0, DISPLAY_READY: 1, 0x536c33a4: 1,
        }
        # Gr135CaptureContext slots for HDF, GR style 5 and the stock JPEG allocator.
        for i in (0, 1, 2, 26, 29, 30, 31, *range(34, 51)):
            self.words(CONTEXT + 4*i, 0x53000000 + 4*i)
        self.words(CONTEXT + 12, CONTEXT + 0x400)
        self.words(CONTEXT + 28*4, CONTEXT + 0x600)
        self.words(CONTEXT + 51*4, CONTEXT + 0x1100, CONTEXT + 0x1200, CONTEXT + 0x1400)
        self.half(CONTEXT + 0x1100, *([28]*40))
        self.half(CONTEXT + 0x1200, *([1, 125]*60))
        self.words(CONTEXT + 0x1400, *([100]*52))
        self.words(QUEUE, 0x08000000)
        self.half(QUEUE + 0x18, 1, 64)
        self.words(DISPLAY + 4, DISPLAY + 0x100)
        self.half(STORE + 0x488, 101, 1234)
        self.words(STORE + 0x48c, 1)
        self.words(ARGS + 8, CONFIG)
        self.words(CONFIG + 0x34, SHOT)
        for i, (w, h) in enumerate(((1920, 1280), (720, 480), (160, 120))):
            pic = CONFIG + 0x100 + i*0x20
            y, cb = self.alloc(w*h), self.alloc(w*h)
            u.mem_write(cb, bytes([128]) * (w*h))
            self.words(pic, 1, y, cb, 0)
            self.half(pic + 0x10, w, h, w, h)
            self.words(CONFIG + 0x3c + i*4, pic)
        self.accept(109)

    def words(self, address, *values):
        self.mu.mem_write(address, struct.pack(f"<{len(values)}I", *values))

    def half(self, address, *values):
        self.mu.mem_write(address, struct.pack(f"<{len(values)}H", *values))

    def read(self, address):
        return int.from_bytes(self.mu.mem_read(address, 4), "little")

    def alloc(self, size):
        ptr = self.heap
        self.heap += (size + 63) & ~63
        return ptr

    def native(self, u, pc, size, data):
        a, b, c, d = map(u.reg_read, REGS)
        result = 0
        if pc < 0x53001000:
            slot = (pc - 0x53000000) // 4
            if slot == 1:
                result = self.alloc(a)
            elif slot == 35:
                result = 0 if self.low_memory and b > 2_000_000 else self.alloc(b)
                if b > 2_000_000:
                    assert self.read(PACKET) == self.read(CONFIG + 0x3c)
                    self.canvas = result
            elif slot == 36 and b == self.canvas:
                assert self.events[-1] == "encode"
                self.canvas = None
            elif slot == 37:
                # Execute copies the descriptor pointers before the submission hook runs.
                self.cfg = self.read(b + 8)
                assert self.read(self.cfg + 0x3c) == self.read(CONFIG + 0x3c)
                u.mem_write(PACKET, bytes(u.mem_read(self.cfg + 0x3c, 32)))
                self.execute_return = u.reg_read(UC_ARM_REG_LR)
                u.reg_write(UC_ARM_REG_LR, SUBMIT_RETURN)
                for reg, value in zip(REGS, (CONTEXT, 51, self.cfg, PACKET)):
                    u.reg_write(reg, value)
                u.reg_write(UC_ARM_REG_PC, CODE)
                return
            elif pc == SUBMIT_RETURN:
                u.reg_write(UC_ARM_REG_LR, self.execute_return)
                assert self.read(PACKET) == self.read(self.cfg + 0x3c)
                assert self.read(self.read(PACKET) + 4) == (self.canvas or self.read(self.read(CONFIG + 0x3c) + 4))
                assert u.mem_read(PACKET + 4, 28) == u.mem_read(CONFIG + 0x40, 28)
                self.events.append("encode")
                for i in range(3):
                    pic, out = (self.read(PACKET + offset + 4*i) for offset in (0, 0x10))
                    w, h = struct.unpack("<2H", u.mem_read(pic + 0x10, 4))
                    if not i:
                        assert (w, h) == ((1920, 1280) if self.low_memory else (1984, 1680))
                    # Return a SOF with the actual input dimensions, no image compression.
                    header = bytes.fromhex("ffd8ffc0000b08") + struct.pack(">HH", h, w)
                    stream = header + bytes.fromhex("01011100ffda0008000000000000abcdffd9")
                    u.mem_write(self.read(out), stream)
                    self.words(out + 12, len(stream))
                result = 1
            elif slot == 45:
                self.half(b, 1920)
                self.half(c, 1280)
            else:
                result = {26: 0x105, 29: CONTEXT, 30: CONTEXT, 31: 1, 34: CONTEXT, 38: 0x100000,
                          39: 0x40000, 40: 0x80000, 41: 0x60000, 42: 0xb0000, 46: SHOT,
                          47: JPEG, 48: 0x130000, 50: QUEUE + 8}.get(slot, 0)
        elif pc == 0x5325eb24:
            assert a == QUEUE and b == 0x17d
            self.messages.append((d, b, c))
            self.events.append("post")
        elif pc == 0x536c28b0:
            self.words(a, 720, 480)
        elif pc == 0x536c2cc8:
            self.words(a, 1, 0x780000, 0x800000)
        elif pc == 0x536bbc30:
            self.words(b, 1, self.read(a), self.read(a) + 720*480)
        elif pc == 0x536e2ac8:
            self.frames.append(u.mem_read(self.read(b + 4) + 720*240 + 360, 1)[0])
        elif pc in (0x536c33a4, 0x536c0658, 0x536c04ac):
            self.events.append({0x536c33a4: "preview", 0x536c0658: "file", 0x536c04ac: "drop"}[pc])
            if pc == 0x536c0658 and self.index_missing:
                # The native file loader checks OP_PLAY_RETRY_INDEX before returning.
                u.reg_write(REGS[0], CONTEXT)
                u.reg_write(REGS[1], 48)
                u.reg_write(UC_ARM_REG_PC, CODE)
                return
            result = self.services.get(pc, 0)
        else:
            result = self.services[pc]
        u.reg_write(REGS[0], result)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))
        if pc == 0x5325eb24 and self.interrupt:
            u.emu_stop()

    def call(self, op, a=0, b=0):
        u = self.mu
        u.reg_write(UC_ARM_REG_SP, 0x2ff000)
        u.reg_write(UC_ARM_REG_LR, STOP)
        for reg, value in zip(REGS, (CONTEXT, op, a, b)):
            u.reg_write(reg, value)
        self.words(0x2ff000, 0)
        u.emu_start(CODE, STOP, timeout=20_000_000)
        if self.interrupt and self.messages:
            # Drain the UI queue on its own stack while the encoder is paused.
            context = u.context_save()
            self.dispatch()
            u.context_restore(context)
            u.emu_start(u.reg_read(UC_ARM_REG_PC), STOP, timeout=20_000_000)
        assert u.reg_read(UC_ARM_REG_PC) == STOP
        return u.reg_read(REGS[0])

    def dispatch(self):
        u = self.mu
        message = self.messages.pop(0)
        u.reg_write(UC_ARM_REG_SP, 0x2a0000)
        u.reg_write(UC_ARM_REG_LR, STOP)
        for reg, value in zip(REGS, message):
            u.reg_write(reg, value)
        u.emu_start(self.read(self.read(message[0])), STOP, timeout=2_000_000)
        assert u.reg_read(UC_ARM_REG_PC) == STOP

    def accept(self, luma):
        self.mu.mem_write(self.read(self.read(CONFIG + 0x3c) + 4), bytes([luma]) * (1920*1280))
        for i, offset in enumerate((0, 0xb0000, 0xc0000, 0xd0000)):
            out = RECIPE + 0x130 + i*0x18
            self.words(CONFIG + 0x4c + 4*i, out)
            self.words(out, JPEG + offset, 0x6000 if i else 0x60000, 0x10000 if i else 0xb0000, 0)
        self.words(RECIPE + 0x194, JPEG + 0xe0000, 0, 0, 0, 0x10000)
        assert self.call(20, RECIPE) == 0x130000

    def single(self, retry=False):
        marker = self.call(36 if retry else 31)
        assert marker == 0xa7
        self.mu.mem_write(COMMAND + 15, bytes([marker]))
        self.call(32, COMMAND)
        self.call(35, 0, COMMAND)

    def finish(self):
        self.call(40, SHOT, STORE)
        self.call(45, STORE, 1)

    def encode(self):
        assert self.call(4, 0, ARGS) == 1
        assert not self.canvas


def check(module):
    cam = Camera(module)
    cam.call(30)  # Play before any preview exists.
    cam.interrupt = True
    cam.encode()
    assert cam.events == ["post", "preview", "encode"] and cam.frames == [109]
    cam.single()
    cam.finish()
    cam.single(retry=True)
    assert cam.events[-2:] == ["drop", "file"]

    cam = Camera(module)
    cam.call(30)
    cam.single()
    cam.encode()
    cam.finish()
    cam.dispatch()
    cam.single(retry=True)
    assert cam.events == ["drop", "post", "encode", "file"]

    for display_ready in (0, 1):
        cam = Camera(module)
        cam.encode()
        cam.finish()
        cam.services[DISPLAY_READY] = display_ready
        cam.call(30)
        cam.single()
        assert cam.events == ["encode", "file"]

    cam = Camera(module)
    cam.encode()
    cam.finish()
    cam.index_missing = True
    cam.call(30)
    cam.single()
    cam.index_missing = False
    cam.single(retry=True)
    assert cam.events == ["encode", "file", "preview", "file"]

    for full_queue in (True, False):
        cam = Camera(module)
        cam.call(30)
        cam.single()
        if full_queue:
            cam.half(QUEUE + 0x18, 63, 64)
        cam.encode()
        if not full_queue:
            cam.services[DISPLAY_READY] = 0
            cam.dispatch()
            cam.services[DISPLAY_READY] = 1
        assert not cam.messages and not cam.frames
        cam.single(retry=True)
        assert cam.events[-2:] == ["preview", "drop"]

    cam = Camera(module)
    cam.call(30)
    cam.encode()
    cam.call(39)  # Leave playback or browse to another photo before the event runs.
    cam.dispatch()
    assert not cam.frames
    cam.call(30)
    assert cam.frames == [109]

    cam = Camera(module)
    cam.call(30)
    cam.encode()
    cam.finish()
    cam.call(24, SHOT)
    cam.accept(152)  # The next shot uses the exact same native addresses.
    cam.dispatch()
    assert not cam.frames
    cam.call(30)
    cam.interrupt = True
    cam.encode()
    assert cam.frames == [152]

    cam = Camera(module)
    cam.low_memory = True
    cam.call(30)
    cam.encode()
    assert cam.events == ["encode"] and not cam.messages


if __name__ == "__main__":
    source = ASSET.read_text()
    code = base64.b64decode(re.search(r"FILMEDGE_CODE = '([^']+)'", source)[1])
    assert hashlib.sha256(code).hexdigest() in source
    check(code)
    print("Play before/after encode, file priority, display/queue retries, cancellation, shot reuse and allocation failure passed.")
