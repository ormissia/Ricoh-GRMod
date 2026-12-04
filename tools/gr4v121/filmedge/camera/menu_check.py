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
FACTORY, PICKER, LIST, GRAPHIC, EVENT = (0x70300000 + i * 0x1000 for i in range(1, 6))
END_SCREEN, SHUTDOWN_PICTURE = 0x020000C4, 0x020001A4
APDATA, STORAGE = 0x70200100, 0x70200200
SETTING = 0x550832A8 + 4 + 0x79
SAVE = 0x533F3F9C
ALLOC_ARRAY = 0x539091C8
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


def icon_pixels(image, iconbin, icon_id):
    catalog = image.movw_movt(0x53401D20, 0x53401D24)
    descriptor = image.u32(catalog + 4 * icon_id)
    kind, width, height, flags, offset = struct.unpack("<4HI", image.rd(descriptor, 12))
    assert (kind, flags) == (1, 0) and width and height, icon_id
    start, length = 4 * offset, 4 * width * height
    assert start + length <= len(iconbin), icon_id
    return (width, height), memoryview(iconbin)[start:start + length]


class Camera:
    def __init__(self, image, saved=b""):
        self.image, self.saved = image, saved
        self.e = e = hdr.dm.Emu(image, 1)
        self.store_ready = True
        self.writes = 0
        self.picture = b""
        self.picker_initialized = False
        self.read_ready = True
        e.mu.mem_write(STORAGE + 8, struct.pack("<I", APDATA))
        e.stubs[0x53AAAB54] = lambda: STORAGE if self.store_ready else 0

        def record_number():
            ap, record = (e.mu.reg_read(r) for r in REGS[:2])
            assert ap == APDATA and record in (74, 75)
            return record

        def contents():
            return self.saved if record_number() == 75 else self.picture

        def read():
            data = contents()
            assert e.mu.reg_read(REGS[2]) == len(data)
            if not self.read_ready:
                return 0
            e.mu.mem_write(e.mu.reg_read(REGS[3]), data)
            return 1

        def write():
            record = record_number()
            size = e.mu.reg_read(REGS[2])
            assert size == (16 if record == 75 else 8)
            data = bytes(e.mu.mem_read(e.mu.reg_read(REGS[3]), size))
            if record == 75:
                self.saved = data
                self.writes += 1
            else:
                self.picture = data
            return 1

        e.stubs.update(
            {
                0x53AA7B9C: lambda: bool(contents()),
                0x53AA7AEC: lambda: len(contents()),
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
        asset = (HERE.parents[3] / "core/src/fw/gr4v121/aspect/filmedge-menu-code.ts").read_text()
        raw = base64.b64decode(re.search(r"FILM_MENU_CODE = '([^']+)'", asset)[1])
        exports = {k: int(v) for k, v in re.findall(r"(fm_\w+): (\d+)", asset)}
        offset = image.R.find(raw)
        assert offset >= 0 and image.R.find(raw, offset + 1) == -1
        self.api = {name: hdr.dm.BASE + offset + off for name, off in exports.items()}
        format_value = image.u32(self.record(ROOT, False) + 0x44)
        wrapper = branch(image, format_value + 8, link=True)
        self.k = image.movw_movt(wrapper, wrapper + 4)
        assert branch(image, wrapper + 8) == self.api["fm_format"]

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
        if cid == STOCK:
            self.enter_picker()
            return [hdr.dm.text(self.image, 1, c[2]) for c in self.e.calls if c[0] == "list-text"]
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
        if cid == STOCK:
            self.e.call(0x53595378, (LIST, row))
            assert self.picker_row() == row
            return
        self.record(cid, cid != ROOT)
        memory = self.e.mu
        memory.mem_write(CONTROLLER + 0x124, struct.pack("<I", cid))
        list_slot = 0x170 if cid == ROOT else 0x198
        memory.mem_write(CONTROLLER + list_slot, struct.pack("<I", WIDGET))
        memory.mem_write(WIDGET + 0x110, struct.pack("<H", row))

    def choose(self, cid, row):
        self.focus(cid, row)
        if cid == STOCK:
            self.picker_key(0xE0)
        else:
            self.e.call(0x531D8ADC, (CONTROLLER,))
            self.enter_picker()

    def marked(self, cid):
        if cid == STOCK:
            self.enter_picker()
            checks = [c[2] for c in self.e.calls if c[0] == "check"]
            return [i for i, value in enumerate(checks) if value]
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
            if destination == STOCK:
                self.enter_picker()

    def enter_picker(self, cid=STOCK):
        e = self.e
        if not self.picker_initialized:
            def put(addr, n):
                e.mu.mem_write(addr, struct.pack("<I", n))

            def allocate():
                address = e.heap[0]
                e.heap[0] += (e.mu.reg_read(REGS[0]) + 15) & ~15
                return address

            e.stubs[ALLOC_ARRAY] = allocate
            # Exclude display invalidation, animation scheduling and OS services from the emulator.
            for a in (0x53909204, 0x53915138, 0x539144EC, 0x534018A8, 0x535AD5F4, 0x53240F40,
                      0x53261A4C, 0x532617D0, 0x535A3E0C, 0x53184A70, 0x53274164):
                e.stubs[a] = lambda: 0
            e.record.update({0x5359E934: "check", 0x535A2EA4: "picker-title"})
            e.stubs[0x53750A58] = lambda: EVENT + 0x100
            put(EVENT + 0x128, EVENT + 0x200)
            put(0x553A2558, EVENT)
            e.mu.mem_write(EVENT, b"\x02")
            put(FACTORY + 0x180, PICKER)
            put(PICKER + 0x164, GRAPHIC)
            put(PICKER + 0x168, LIST)
            put(PICKER + 0x150, ROOT)
            put(EVENT + 8, EVENT + 12)
            put(EVENT + 12, PICKER)
            e.call(0x5359A958, (GRAPHIC,))
            put(0x600F0000, 120)
            e.call(0x53595A40, (LIST, 0, 300, 720))
        assert e.call(0x531871BC, (FACTORY, cid)) == PICKER
        if not self.picker_initialized:
            e.call(0x53225F3C, (PICKER,))  # Allocates real list items and binds the native focus callback.
            self.capacity = e.byte(LIST + 0x108)
            self.picker_initialized = True
        e.calls.clear()
        e.call(0x532262D0, (PICKER,))
        assert not [c for c in e.calls if c[0] == "ASSERT"]
        stock = cid == STOCK
        assert struct.unpack("<4i", e.mu.mem_read(GRAPHIC + 0x20, 16)) == (
            (100, 60, 520, 120) if stock else (100, 80, 520, 200))
        assert struct.unpack("<4i", e.mu.mem_read(LIST + 0x20, 16)) == (
            (0, 180, 720, 240) if stock else (0, 300, 720, 120))
        assert tuple(e.mu.mem_read(GRAPHIC + 0xF0, 2)) == (stock, stock)

    def picker_row(self):
        return self.e.call(0x5359475C, (LIST,))

    def picker_key(self, key):
        self.e.mu.mem_write(EVENT + 4, struct.pack("<H", key))
        self.e.call(0x532260C0, (PICKER, EVENT + 4))

    def close_picker(self, apply):
        self.e.calls.clear()
        self.e.call(0x53226094 if apply else 0x53225ACC, (EVENT + 8,))
        assert ("navigate", PICKER, ROOT, 0x10000000) in self.e.calls

    def graphic_icon(self):
        assert self.e.byte(GRAPHIC + 0x9E) == 1
        return int.from_bytes(self.e.mu.mem_read(GRAPHIC + 0xEA, 2), "little")

    def save(self):
        # Run every feature wrapping power-off, up to the first OEM instruction after its trampoline.
        self.e.stubs[SAVE + 4] = lambda: 0x12345678
        assert self.e.call(SAVE, (CONTROLLER,)) == 0x12345678
        del self.e.stubs[SAVE + 4]


def check_previews(c, image, banks, roster, iconbin, swatches, shutdown_choice):
    result = {}
    for f, stocks in enumerate(banks):
        if not stocks:
            continue
        gauge = (135, 120)[f]
        c.choose(FORMAT, f)
        c.choose(STOCK, 0)
        c.save()
        before = c.saved, c.writes, c.api_call("fm_read")
        settings = c.api_call("fm_counters") - 8
        c.enter_picker()
        assert c.picker_row() == 0
        seen = []
        for index, stock in enumerate(stocks):
            assert c.picker_row() == index
            assert bytes(c.e.mu.mem_read(settings, 16)) == before[0] == c.saved and c.writes == before[1]
            icon = c.graphic_icon()
            if iconbin is not None:
                shape, rgba = icon_pixels(image, iconbin, icon)
                assert shape == (320, 60)
                if swatches:
                    expected = (swatches / f"{stock}.{gauge}.rgba").read_bytes()
                    assert rgba == expected, (gauge, stock, icon)
            seen.append(icon)
            if index + 1 < len(stocks):
                c.picker_key(0xD7)  # ScrollListView invokes the registered focus-change callback.
        c.close_picker(False)
        assert before == (c.saved, c.writes, c.api_call("fm_read"))
        c.enter_picker()
        assert c.picker_row() == 0 and c.graphic_icon() == seen[0]
        c.picker_key(0xD6)  # Up from the first row wraps to the last.
        assert c.picker_row() == len(stocks) - 1 and c.graphic_icon() == seen[-1]
        c.close_picker(True)
        assert c.api_call("fm_read") == 2 * (roster.index(stocks[-1]) + 1) + f
        assert (c.saved, c.writes) == before[:2]
        c.save()
        c.enter_picker()
        assert c.picker_row() == len(stocks) - 1 and c.graphic_icon() == seen[-1]
        result[gauge] = seen
    if shutdown_choice is not None:
        before, last_icon = c.api_call("fm_read"), c.graphic_icon()
        c.enter_picker(SHUTDOWN_PICTURE)
        if iconbin is not None:
            assert icon_pixels(image, iconbin, c.graphic_icon())[0] == (520, 200)
        c.picker_key(0xD7)
        assert c.picker_row() == 1
        if iconbin is not None:
            assert icon_pixels(image, iconbin, c.graphic_icon())[0] == (520, 200)
        c.close_picker(True)
        assert struct.unpack_from("<I", c.picture, 4)[0] == shutdown_choice
        c.enter_picker(END_SCREEN)
        assert c.graphic_icon() in (17, 18)
        c.enter_picker()
        assert c.graphic_icon() == last_icon and c.api_call("fm_read") == before
        c.save()
        assert struct.unpack_from("<I", c.picture, 4)[0] == shutdown_choice
    return result


def verify(image_path, manifest_path, picks, icon_path=None, swatches=None, shutdown_choice=None):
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
    preview = Camera(image)
    icons = icon_path.read_bytes() if icon_path else None
    observed = check_previews(preview, image, banks, roster, icons, swatches, shutdown_choice)
    assert preview.capacity >= len(ids)
    return {
        "firmware_sha256": hashlib.sha256(image.R).hexdigest(),
        "format_options": c.options(FORMAT),
        "stocks_by_format": [len(b) for b in banks],
        "chosen_order": ids,
        "physical_stock_rows": preview.capacity,
        "preview_icons_by_format": observed,
        "compared_rgba": bool(icons is not None and swatches),
        "shutdown_choice": shutdown_choice,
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
    parser.add_argument("--iconbin", type=Path, help="ICONBIN from the same exported firmware")
    parser.add_argument("--swatches", type=Path, help="independent <stock_id>.<gauge>.rgba references")
    parser.add_argument("--shutdown-choice", type=lambda value: int(value, 0), help="first custom end-picture ID, if enabled")
    args = parser.parse_args()
    if args.swatches and not args.iconbin:
        parser.error("--swatches requires --iconbin")
    print(json.dumps(verify(args.rtos, args.manifest, args.stock, args.iconbin, args.swatches, args.shutdown_choice), indent=2))
