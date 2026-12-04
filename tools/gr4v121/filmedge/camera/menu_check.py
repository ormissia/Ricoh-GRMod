#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Verify the HDF film menu on a built GR IV 1.21 RTOS with the native menu and scroll controllers."""

import argparse
import base64
import hashlib
import importlib.util
import json
import re
import struct
from pathlib import Path

from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "gr_film_hdr_menu", HERE.parents[1] / "hdrgain/menu_check.py"
)
hdr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hdr)
ROOT, OFF, FORMAT, STOCK = 0x02000200, 0x02000201, 0x02000210, 0x02000211
CONTROLLER, WIDGET = 0x70000000, 0x70100000
APDATA, STORAGE = 0x70200100, 0x70200200
SETTING = 0x550832A8 + 4 + 0x79
SAVE = 0x533F3F9C
ALLOC, ALLOC_ARRAY = 0x53909154, 0x539091C8
NATIVE_MAX, SIZE_CALL = 0x531D8D48, 0x531DD354
REGS = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3]


def still_rows(image, model):
    capacity = image.u32(0x531B3A48) & 0xFF
    if capacity not in (42, 49):
        menu = hdr.menus(image, model)[0]
        return dict(zip(menu["ids"], menu["draws"], strict=True))
    e = hdr.dm.Emu(image, model)
    e.call(hdr.BUILDER, (CONTROLLER,))
    count = e.byte(CONTROLLER + 0x230 + 0x8B)
    assert count <= capacity
    ids = CONTROLLER + 0x13EC
    draws = ids + 5 * capacity * 4
    return {e.u32(ids + 4 * i): e.u32(draws + 8 * i) for i in range(count)}


def branch(image, site, link=False):
    opcode = image.u32(site)
    assert opcode >> 24 == (0xEB if link else 0xEA), (hex(site), hex(opcode))
    offset = opcode & 0xFFFFFF
    if offset & 0x800000:
        offset -= 1 << 24
    return site + 8 + 4 * offset


class Camera:
    def __init__(self, image, saved=b""):
        self.image, self.saved = image, saved
        self.e = e = hdr.dm.Emu(image, 1)
        self.store_ready = True
        self.writes = 0
        self.read_ready = True
        e.mu.mem_write(STORAGE + 8, struct.pack("<I", APDATA))
        e.stubs[0x53AAAB54] = lambda: STORAGE if self.store_ready else 0

        def require_record():
            assert [e.mu.reg_read(r) for r in REGS[:2]] == [APDATA, 75]

        def exists():
            if e.mu.reg_read(REGS[1]) == 74:
                return 0  # The optional shutdown-picture feature keeps its own record.
            require_record()
            return int(bool(self.saved))

        def size():
            require_record()
            return len(self.saved)

        def read():
            require_record()
            assert e.mu.reg_read(REGS[2]) == len(self.saved) == 16
            if not self.read_ready:
                return 0
            e.mu.mem_write(e.mu.reg_read(REGS[3]), self.saved)
            return 1

        def write():
            require_record()
            assert e.mu.reg_read(REGS[2]) == 16
            self.saved = bytes(e.mu.mem_read(e.mu.reg_read(REGS[3]), 16))
            self.writes += 1
            return 1

        e.stubs.update(
            {
                0x53AA7B9C: exists,
                0x53AA7AEC: size,
                0x53AA7C48: read,
                0x53AA7D2C: write,
                0x53909190: lambda: 0,
            }
        )
        e.record.update(
            {
                0x5359E9D4: "list-text",
                0x5359E068: "top-value",
                0x5318408C: "navigate",
                0x531E4478: "redraw-root",
                0x535A6DDC: "sub-value",
            }
        )
        record = self.list_funcs(STOCK)
        asset = (HERE.parents[3] / "core/src/fw/gr4v121/aspect/filmedge-menu-code.ts").read_text()
        raw = base64.b64decode(re.search(r"FILM_MENU_CODE = '([^']+)'", asset)[1])
        exports = {k: int(v) for k, v in re.findall(r"(fm_\w+): (\d+)", asset)}
        offset = image.R.find(raw)
        assert offset >= 0 and image.R.find(raw, offset + 1) == -1
        self.api = {name: hdr.dm.BASE + offset + off for name, off in exports.items()}
        self.k = image.movw_movt(record[0], record[0] + 4)
        assert branch(image, record[0] + 8) == self.api["fm_stock_count"]

    def record(self, cid, native_list):
        fn, field, site, stride = (
            (hdr.LIST_SET_CURRENT, 0x1A4, hdr.SELECT_SITE, 0x4C)
            if native_list
            else (hdr.SUB_SET_CURRENT, 0x174, hdr.SUB_SITE, 0x64)
        )
        self.e.mu.mem_write(CONTROLLER + field, b"\xee")
        self.e.call(fn, (CONTROLLER, cid))
        i = self.e.byte(CONTROLLER + field)
        assert i != 0xEE, hex(cid)
        return self.image.movw_movt(*site) + stride * i

    def list_funcs(self, cid):
        base = self.record(cid, True)
        return [self.image.u32(base + i) for i in (12, 20, 36, 44)]

    def api_call(self, name):
        return self.e.call(self.api[name], (self.k,))

    def options(self, cid):
        count, draw, _, _ = self.list_funcs(cid)
        result = []
        for i in range(self.e.call(count, (CONTROLLER,))):
            self.e.calls.clear()
            self.e.call(draw, (CONTROLLER, WIDGET, i))
            values = [hdr.dm.text(self.image, 1, c[2]) for c in self.e.calls if c[0] == "list-text"]
            assert len(values) == 1
            result.append(values[0])
        return result

    def focus(self, cid, row):
        self.record(cid, cid != ROOT)
        memory = self.e.mu
        memory.mem_write(CONTROLLER + 0x124, struct.pack("<I", cid))
        list_slot = 0x170 if cid == ROOT else 0x198
        memory.mem_write(CONTROLLER + list_slot, struct.pack("<I", WIDGET))
        memory.mem_write(WIDGET + 0x110, struct.pack("<H", row))

    def choose(self, cid, row):
        self.focus(cid, row)
        self.e.call(0x531D8ADC, (CONTROLLER,))  # SelectMenuController commits its focused row.

    def marked(self, cid):
        count, _, _, current = self.list_funcs(cid)
        return [
            i for i in range(self.e.call(count, (CONTROLLER,))) if self.e.call(current, (CONTROLLER, i))
        ]

    def open(self, row, destination):
        self.focus(ROOT, row)
        self.e.calls.clear()
        self.e.call(0x531E40FC, (CONTROLLER,))
        if destination is None:
            assert not [c for c in self.e.calls if c[0] == "navigate"]
            assert [c[:2] for c in self.e.calls if c[0] == "redraw-root"] == [
                ("redraw-root", CONTROLLER)
            ]
        else:
            assert ("navigate", CONTROLLER, destination, ROOT) in self.e.calls

    def save(self):
        # Run every feature wrapping power-off, up to the first OEM instruction after its trampoline.
        self.e.stubs[SAVE + 4] = lambda: 0x12345678
        assert self.e.call(SAVE, (CONTROLLER,)) == 0x12345678
        del self.e.stubs[SAVE + 4]


def scroll(image, count):
    e = hdr.dm.Emu(image, 1)
    real = branch(image, SIZE_CALL, True)
    for native in (21, 37, 140):
        e.stubs[NATIVE_MAX] = lambda size=native: size
        assert e.call(real, (CONTROLLER,)) == max(native, count)
    del e.stubs[NATIVE_MAX]
    config, view, ctrl = 0x70100000, 0x70101000, 0x70102000

    def put(a, x):
        e.mu.mem_write(a, struct.pack("<I", x))

    def malloc():
        n = e.mu.reg_read(REGS[0])
        addr = e.heap[0]
        e.heap[0] += (n + 15) & ~15
        return addr

    e.stubs[ALLOC_ARRAY] = malloc
    for a in (0x53909190, 0x53909204, 0x53915138, 0x539144EC, 0x534018A8):
        e.stubs[a] = lambda: 0
    put(0x553A2558, config)
    e.mu.mem_write(config, b"\x02")
    put(0x600F0000, 420)
    e.call(0x53595A40, (view, 0, 0, 720))
    cap = max(count, 37)
    put(ctrl + 0x198, view)
    e.mu.mem_write(ctrl + 0x1A5, bytes([cap]))
    e.call(0x531D8DAC, (ctrl,))
    assert len({e.call(0x5359468C, (view, i)) for i in range(cap)}) == cap
    for n in (2, cap, 1, count):
        e.call(0x53594DD4, (view, n))
        e.call(0x53595378, (view, 0))
        for i in range(n):
            assert e.call(0x5359475C, (view,)) == i
            e.call(0x535951A8, (view, 1, 0))
        assert e.call(0x5359475C, (view,)) == 0
        e.call(0x535951A8, (view, -1, 0))
        assert e.call(0x5359475C, (view,)) == n - 1
    return cap


def verify(image_path, manifest_path, picks):
    manifest = json.loads(manifest_path.read_text())
    roster = sorted(manifest, key=lambda k: (manifest[k]["stock"].casefold(), k))
    ids = picks if picks is not None else roster
    banks = [ids, [i for i in ids if manifest[i]["supports120"]]]
    formats = [f for f in range(2) if banks[f]]
    image = hdr.dm.Image(image_path)
    top = [still_rows(image, i) for i in range(3)]
    assert [ROOT in m for m in top] == [False, True, False]
    c = Camera(image)
    e = c.e
    root = c.record(ROOT, False)
    assert image.rd(root + 6, 1) == b"\x03"

    def inline_title(i):
        return int.from_bytes(image.rd(root + 8 + 2 * i, 2), "little")

    assert [hdr.dm.text(image, 19, inline_title(i)) for i in range(3)] == ["关闭", "画幅", "胶卷"]
    assert [image.u32(root + 0x14 + 4 * i) for i in range(3)] == [OFF, FORMAT, STOCK]
    e.calls.clear()
    e.call(top[1][ROOT], (CONTROLLER, WIDGET))
    assert [
        hdr.dm.text(image, 19, call[2]) for call in e.calls if call[0] in ("top-value", "top-title")
    ] == ["关闭", "片边"]
    assert c.options(FORMAT) == [["135", "120"][f] for f in formats]
    assert c.api_call("fm_read") == 0
    c.open(1, FORMAT)
    c.open(2, STOCK)
    c.focus(STOCK, len(ids) - 1)
    assert c.api_call("fm_read") == 0 and c.marked(STOCK) == [0]
    e.mu.mem_write(SETTING, b"\xa5")
    samples = {}
    for f in formats:
        c.choose(FORMAT, f)
        assert c.api_call("fm_read") == 0 and c.marked(FORMAT) == [f]
        assert c.options(STOCK) == [manifest[i]["stock"] for i in banks[f]]
        assert c.marked(STOCK) == [0]
        for row, stock in enumerate(banks[f]):
            assert not c.writes
            c.choose(STOCK, row)
            assert c.api_call("fm_read") == (((roster.index(stock) + 1) << 1) | f)
        last = len(banks[f]) - 1
        samples[f] = last
        assert c.marked(STOCK) == [last]
        c.open(0, None)
        assert c.api_call("fm_read") == 0 and c.marked(STOCK) == [last]

    counters = c.api_call("fm_counters")
    assert counters and not counters % 4
    assert e.u32(counters) == e.u32(counters + 4) == 0
    e.mu.mem_write(counters, struct.pack("<II", 88, 31))
    for f in formats:
        c.choose(FORMAT, f)
        assert c.api_call("fm_read") == 0
        c.choose(STOCK, samples[f])
        for other in formats:
            c.choose(FORMAT, other)
            assert c.marked(STOCK) == [samples[other]]
            assert c.api_call("fm_read") == (((roster.index(banks[other][-1]) + 1) << 1) | other)
        c.open(0, None)
    if len(formats) == 1:
        c.choose(FORMAT, 1)
        assert c.api_call("fm_format") == 0
    assert e.byte(SETTING) == 0xA5
    assert (e.u32(counters), e.u32(counters + 4)) == (88, 31)
    c.save()
    assert c.writes == 1 and struct.unpack_from("<II", c.saved, 8) == (88, 31)
    restored = Camera(image, c.saved)
    assert restored.api_call("fm_read") == 0
    for f in formats:
        restored.choose(FORMAT, f)
        assert restored.marked(STOCK) == [samples[f]]
    addr = restored.api_call("fm_counters")
    assert (restored.e.u32(addr), restored.e.u32(addr + 4)) == (88, 31)
    restored.choose(STOCK, samples[formats[-1]])
    selected = restored.api_call("fm_read")
    restored.save()
    assert Camera(image, restored.saved).api_call("fm_read") == selected
    invalid = bytearray(restored.saved)
    invalid[6 + formats[-1]] = 127
    missing = Camera(image, bytes(invalid))
    assert missing.api_call("fm_read") == 0 and missing.marked(STOCK) == [0]
    no_store = Camera(image)
    no_store.store_ready = False
    assert no_store.api_call("fm_counters") == no_store.api_call("fm_read") == 0
    no_store.store_ready = True
    assert no_store.api_call("fm_counters") != 0
    interrupted = Camera(image, restored.saved)
    interrupted.read_ready = False
    assert interrupted.api_call("fm_read") == 0
    interrupted.save()
    assert interrupted.writes == 0
    interrupted.read_ready = True
    assert interrupted.api_call("fm_read") == selected
    return {
        "firmware_sha256": hashlib.sha256(image.R).hexdigest(),
        "format_options": c.options(FORMAT),
        "stocks_by_format": [len(b) for b in banks],
        "chosen_order": ids,
        "physical_rows_checked": scroll(image, len(ids)),
        "initial_off": True,
        "off_one_confirmation": True,
        "focus_only_keeps_setting": True,
        "oem_poweroff_chain": True,
        "apdata_read_retry": True,
        "remembers_after_reboot": True,
        "counter_readback": [88, 31],
        "old_setting_byte_preserved": True,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rtos", type=Path)
    parser.add_argument("manifest", type=Path, help="full profiles.json with per-stock supports120")
    parser.add_argument("--stock", action="append", help="stable stock ID in its Mac order")
    args = parser.parse_args()
    print(json.dumps(verify(args.rtos, args.manifest, args.stock), indent=2))
