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
import zlib
from pathlib import Path

from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R8

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "gr_film_hdr_menu", HERE.parents[1] / "hdrgain/menu_check.py"
)
hdr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hdr)
ROOT, MODE, GATE = 0x02000200, 0x02000201, 0x02000202
STOCK_MENUS = (0x02000210, 0x02000211, 0x02000212)
MODE_OFF, MODE_ON, MODE_HIDDEN = range(3)
MODE_TITLES = ["关闭", "开启", "开启但不展示边框"]
GATE_HELP, GATE_TITLES = "片门（仅胶片边框生效）", ["方角", "带耳", "带肩"]
GATE_SHIFT = 20
GAUGES = ("135", "120", "GR")
GR_NAMES = ["左侧铭牌", "居中铭牌", "白框字标", "底栏字标", "字标与曝光", "曝光叠印", "深灰铜字", "节日叠印"]
CONTROLLER, WIDGET = 0x70000000, 0x70100000
TOP_ROW, SUB_ROW = WIDGET + 0x1000, WIDGET + 0x2000
FACTORY, PICKER, LIST, GRAPHIC, EVENT = (0x70300000 + i * 0x1000 for i in range(1, 6))
END_SCREEN, SHUTDOWN_PICTURE = 0x020000C4, 0x020001A4
APDATA, STORAGE = 0x70200100, 0x70200200
USER = 0x550832A8 + 4
USER_SIZE, CHOICE = 0xB44, 0xD6
SETTING = USER + 0x79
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
    def __init__(self, image, saved=b"", user=b""):
        self.image, self.saved = image, saved
        self.e = e = hdr.dm.Emu(image, 1)
        if user:
            e.mu.mem_write(USER, bytes(user))
        self.store_ready = True
        self.writes = 0
        self.picture = b""
        self.picker_initialized = False
        self.menu_rows_initialized = False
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
                0x5318408C: "navigate",
                0x535A6DDC: "sub-value",
            }
        )
        asset = (HERE.parents[3] / "core/src/fw/gr4v121/aspect/filmedge-menu-code.ts").read_text()
        raw = base64.b64decode(re.search(r"FILM_MENU_CODE = '([^']+)'", asset)[1])
        exports = {k: int(v) for k, v in re.findall(r"(fm_\w+): (\d+)", asset)}
        offset = image.R.find(raw)
        assert offset >= 0 and image.R.find(raw, offset + 1) == -1
        self.api = {name: hdr.dm.BASE + offset + off for name, off in exports.items()}
        e.mu.mem_write(CONTROLLER + 0x174, b"\xee")
        e.call(hdr.SUB_SET_CURRENT, (CONTROLLER, ROOT))
        index = e.byte(CONTROLLER + 0x174)
        assert index != 0xee
        self.root = image.movw_movt(*hdr.SUB_SITE) + 0x64 * index
        count = image.rd(self.root + 6, 1)[0]
        self.root_ids = [image.u32(self.root + 0x14 + 4*i) for i in range(count)]
        self.mode_record = self.list_record(MODE)
        self.gate_record = self.list_record(GATE) if GATE in self.root_ids else None
        self.top_draw = still_rows(image, 1)[ROOT]
        self.k = image.movw_movt(self.top_draw + 4, self.top_draw + 8)
        assert branch(image, self.top_draw + 12) == self.api["fm_top_draw"]

    def list_record(self, cid):
        e = self.e
        e.mu.mem_write(CONTROLLER + 0x1a4, b"\xee")
        e.call(hdr.LIST_SET_CURRENT, (CONTROLLER, cid))
        index = e.byte(CONTROLLER + 0x1a4)
        assert index != 0xee
        return self.image.movw_movt(*hdr.SELECT_SITE) + 0x4c * index

    def api_call(self, name):
        return self.e.call(self.api[name], (self.k,))

    def user_settings(self):
        return bytes(self.e.mu.mem_read(USER, USER_SIZE))

    def init_menu_rows(self):
        if self.menu_rows_initialized:
            return
        e = self.e
        def allocate():
            address = e.heap[0]
            e.heap[0] += (e.mu.reg_read(REGS[0]) + 15) & ~15
            return address

        e.stubs[ALLOC_ARRAY] = allocate
        for address in (0x53909204, 0x53915138, 0x539144EC, 0x534018A8, 0x535AD5F4, 0x53240F40):
            e.stubs[address] = lambda: 0
        for address in (0x5359E01C, 0x5359E104, 0x5359DDB4, 0x535A6D7C):
            e.record.pop(address, None)
        catalog = self.image.movw_movt(0x53401D20, 0x53401D24)

        def icon_width():
            widget = e.mu.reg_read(REGS[0])
            icon = int.from_bytes(e.mu.mem_read(widget + 0xea, 2), "little")
            return self.image.u16(self.image.u32(catalog + 4 * icon) + 2)

        e.stubs[0x5359AAE4] = icon_width
        e.record[0x53590DB8] = "row-ascii"
        e.mu.mem_write(0x553A2580, struct.pack("<II", 0x5401DA88, 1))
        e.call(0x5359DB1C, (TOP_ROW, 0, 0))
        e.mu.mem_write(0x600F0000, struct.pack("<I", 60))
        e.call(0x535A696C, (SUB_ROW, 0, 0, 720))
        self.menu_rows_initialized = True

    def cell(self, row, offset):
        e = self.e
        widget = e.u32(row + offset)
        rect = struct.unpack("<4i", e.mu.mem_read(widget + 0x20, 16))
        value = int.from_bytes(e.mu.mem_read(widget + 0xea, 2), "little")
        return rect, value, e.byte(widget + 0x9e)

    def format_icon(self, format_index):
        return self.image.u32(self.k + 64) if format_index == 2 else self.image.u32(self.k + 60) + format_index

    def root_value_icon(self):
        self.init_menu_rows()
        e = self.e
        choice = self.api_call("fm_read")
        e.calls.clear()
        e.call(self.top_draw, (CONTROLLER, TOP_ROW))
        title_rect, title, title_visible = self.cell(TOP_ROW, 0xec)
        assert title_rect == (20, 10, 400, 40) and title_visible and hdr.dm.text(self.image, 19, title) == "边框"
        assert all(not self.cell(TOP_ROW, offset)[2] for offset in (0xf0, 0xfc, 0x104))
        assert all(call[0] != "row-ascii" for call in e.calls)
        if choice:
            format_id = self.format_icon(2 if choice >= 0x101 else choice & 1)
            assert self.cell(TOP_ROW, 0xf4) == ((440, 10, 44, 40), format_id, 1)
            right_rect, right_icon, right_visible = self.cell(TOP_ROW, 0xf8)
            assert right_rect == (484, 10, 96, 40) and right_visible
        else:
            assert not self.cell(TOP_ROW, 0xf8)[2]
            right_rect, right_icon, right_visible = self.cell(TOP_ROW, 0xf4)
            assert right_rect == (440, 10, 140, 40) and right_visible
        return right_icon

    def draw_sub_row(self, row):
        self.init_menu_rows()
        e = self.e
        title_id = self.image.u16(self.root + 8 + 2 * row)
        e.call(0x535A6BA8, (SUB_ROW,))
        e.call(0x535A6C08, (SUB_ROW, title_id))
        e.call(0x535A6C40, (SUB_ROW, 540))
        draw = self.image.u32(self.root + 0x3c + 8 * row)
        e.call(draw, (CONTROLLER, SUB_ROW))
        return title_id

    def mode_icon(self):
        self.draw_sub_row(0)
        _, icon, visible = self.cell(SUB_ROW, 0xf0)
        assert visible
        return icon

    def mode(self):
        current = self.image.u32(self.mode_record + 0x2c)
        marked = [i for i in range(len(MODE_TITLES)) if self.e.call(current, (CONTROLLER, i))]
        assert len(marked) == 1
        return marked[0]

    def select_mode(self, mode):
        assert self.open(0) == MODE
        self.e.call(self.image.u32(self.mode_record + 0x24), (CONTROLLER, mode))

    def gate(self):
        current = self.image.u32(self.gate_record + 0x2c)
        marked = [i for i in range(len(GATE_TITLES)) if self.e.call(current, (CONTROLLER, i))]
        assert len(marked) == 1
        return marked[0]

    def select_gate(self, gate):
        assert self.open(1) == GATE
        self.e.call(self.image.u32(self.gate_record + 0x24), (CONTROLLER, gate))

    def sub_icons(self, format_index):
        title_id = self.draw_sub_row(self.format_row(format_index))
        left_rect, left_icon, left_visible = self.cell(SUB_ROW, 0xf4)
        right_rect, right_icon, right_visible = self.cell(SUB_ROW, 0xf0)
        assert left_rect == (10, 10, 44, 40) and left_visible
        assert self.cell(SUB_ROW, 0xfc) == ((64, 10, 400, 40), title_id, 1)
        assert not self.cell(SUB_ROW, 0xec)[2]
        if right_visible:
            assert right_rect == (540, 10, 40, 40), right_rect
        return left_icon, right_icon if right_visible else None

    def format_row(self, format_index):
        return self.root_ids.index(STOCK_MENUS[format_index])

    def options(self, format_index, language=1):
        self.open(self.format_row(format_index))
        return [hdr.dm.text(self.image, language, c[3]) for c in self.e.calls if c[0] == "list-item"]

    def focus(self, row):
        self.e.call(0x53595378, (LIST, row))
        assert self.picker_row() == row

    def choose(self, row):
        self.focus(row)
        self.picker_key(0xE0)

    def marked(self, format_index):
        self.open(self.format_row(format_index))
        checks = [c[2] for c in self.e.calls if c[0] == "check"]
        return [i for i, value in enumerate(checks) if value]

    def open(self, row, *, disabled=False):
        memory = self.e.mu
        memory.mem_write(CONTROLLER + 0x124, struct.pack("<I", ROOT))
        memory.mem_write(CONTROLLER + 0x170, struct.pack("<I", WIDGET))
        memory.mem_write(WIDGET + 0x110, struct.pack("<H", row))
        self.e.calls.clear()
        self.e.call(0x531E40FC, (CONTROLLER,))
        destination = self.image.u32(self.root + 0x14 + 4*row)
        if disabled:
            assert not any(call[0] == "navigate" for call in self.e.calls)
            return None
        assert ("navigate", CONTROLLER, destination, ROOT) in self.e.calls
        if destination in STOCK_MENUS:
            self.enter_picker(destination)
        return destination

    def enter_picker(self, cid):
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
        stock = cid in STOCK_MENUS
        if stock:
            titles = [hdr.dm.text(self.image, 19, c[2]) for c in e.calls if c[0] == "picker-title"]
            assert titles == [GAUGES[STOCK_MENUS.index(cid)]]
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
    if any(banks):
        c.select_mode(MODE_ON)
    for f, stocks in enumerate(banks):
        if not stocks:
            continue
        gauge = (135, 120)[f]
        c.open(c.format_row(f))
        c.choose(0)
        c.save()
        committed_icon = c.root_value_icon()
        if iconbin is not None:
            assert icon_pixels(image, iconbin, committed_icon)[0] == (40, 40)
        before = c.saved, c.writes, c.api_call("fm_read")
        choice = c.user_settings()[CHOICE:CHOICE + 2]
        c.open(c.format_row(f))
        assert c.picker_row() == 0
        seen = []
        for index, stock in enumerate(stocks):
            assert c.picker_row() == index
            assert c.e.mu.mem_read(USER + CHOICE, 2) == choice and (c.saved, c.writes) == before[:2]
            icon = c.graphic_icon()
            if iconbin is not None:
                shape, rgba = icon_pixels(image, iconbin, icon)
                assert shape == (400, 64), (gauge, stock, icon, shape)
                stride = 4 * shape[0]
                rows = [rgba[p:p + stride] for p in range(0, len(rgba), stride)]
                alpha = [row[3::4] for row in rows]
                assert any(any(row[:64]) for row in alpha), (gauge, stock, 'empty film icon')
                assert all(not any(row[64:80]) for row in alpha), (gauge, stock, 'preview gap')
                assert all(not any(row[80:]) for row in alpha[:2] + alpha[-2:]), (gauge, stock, 'swatch inset')
                if swatches:
                    expected = (swatches / f"{stock}.{gauge}.rgba").read_bytes()
                    strip = b"".join(row[80 * 4:] for row in rows[2:62])
                    assert strip == expected, (gauge, stock, icon)
            seen.append(icon)
            if index + 1 < len(stocks):
                c.picker_key(0xD7)  # ScrollListView invokes the registered focus-change callback.
        assert c.root_value_icon() == committed_icon
        c.close_picker(False)
        assert c.root_value_icon() == committed_icon
        assert before == (c.saved, c.writes, c.api_call("fm_read"))
        c.open(c.format_row(f))
        assert c.picker_row() == 0 and c.graphic_icon() == seen[0]
        c.picker_key(0xD6)  # Up from the first row wraps to the last.
        assert c.picker_row() == len(stocks) - 1 and c.graphic_icon() == seen[-1]
        c.close_picker(True)
        assert c.api_call("fm_read") == 2 * (roster.index(stocks[-1]) + 1) + f
        assert (c.saved, c.writes) == before[:2]
        c.save()
        c.open(c.format_row(f))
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
        c.open(c.format_row(c.api_call("fm_format")))
        assert c.graphic_icon() == last_icon and c.api_call("fm_read") == before
        c.save()
        assert struct.unpack_from("<I", c.picture, 4)[0] == shutdown_choice
    return result


def adj_choices(banks, roster):
    film = [[2 * (roster.index(stock) + 1) + f for stock in bank] for f, bank in enumerate(banks)]
    return [*film, list(range(0x101, 0x109))]


def check_user_and_adj(image, banks, roster, manifest, iconbin):
    c = Camera(image)
    e = c.e
    table = image.movw_movt(0x531BDAD0, 0x531BDAE0)
    candidates = image.movw_movt(0x531DCE3C, 0x531DCE4C)
    length = image.u32(0x531DCE68) & 0xff
    offered = list(image.rd(candidates, length))
    border = offered[-1]
    assert table + (border + 1) * 0x5c == image.u32(0x531BDC0C)
    names = [hdr.dm.text(image, 19, e.call(0x5338FD34, (0, f))) for f in offered]
    assert names[-1] == "边框" and names.count("边框") == 1 and "画幅" not in names
    border_icon = e.call(0x533916F0, (0, border, 0))
    assert border_icon and border_icon not in [e.call(0x533916F0, (0, f, 0)) for f in offered[:-1]]
    if iconbin is not None:
        size, pixels = icon_pixels(image, iconbin, border_icon)
        assert size == (40, 40)
        assert pixels[(40 + 1) * 4:(40 + 2) * 4] == b"\x80\x80\x80\xff"
    choices = adj_choices(banks, roster)
    formats = [f for f, rows in enumerate(choices) if rows]
    root_titles = ["边框模式", *([GATE_HELP] if c.gate_record else []), *(GAUGES[f] for f in formats)]
    mode_titles = ["返回", *MODE_TITLES]
    adj_list = LIST + 0x8000

    def word(address, value):
        e.mu.mem_write(address, struct.pack("<I", value))

    def adj(fn, offset, row=0):
        return e.call(image.u32(table + 0x5c * fn + offset), (CONTROLLER, row))

    def adj_current():
        return [row for row in range(adj(border, 0x30)) if adj(border, 0x20, row)]

    def adj_icon(row):
        item = e.call(0x5359468C, (adj_list, row))
        start = len(e.calls)
        adj(border, 0x18, row)
        calls = e.calls[start:]
        assert len(calls) == 2 and calls[0][:3] == ("adj-text", item, 0)
        assert calls[1][:2] == ("adj-icon", item)
        return calls[1][2]

    model, delegate, vtable, defaults = 0x70220000, 0x70220100, 0x70220200, 0x70260000
    word(model + 0x3c, delegate)
    word(delegate, vtable)
    word(vtable + 8, 0x533F36E0)
    word(vtable + 12, 0x533F36B8)
    for i in range(10):  # Current settings, three dial positions and six BOX records.
        word(model + 4 + 4 * i, 0x70230000 + 0x1000 * i)
    e.stubs.update({0x53240CAC: lambda: 0, 0x53241240: lambda: USER - 4, 0x535474B4: lambda: defaults})
    e.record[0x535A1A60] = "adj-text"
    e.record[0x535A198C] = "adj-icon"
    # Exclude UI notifications and hardware refresh once the native setting has been applied.
    for fn in (0x532AF890, 0x53240E20, 0x5325EB24, 0x532AE4FC, 0x532A2CF8):
        e.stubs[fn] = lambda: 0
    word(CONTROLLER + 0x1a8, candidates)
    word(CONTROLLER + 0x1f8, adj_list)
    photo_ratio = 5
    word(CONTROLLER + 0x124, 0x02000000)
    key = EVENT + 0x300
    e.mu.mem_write(key, struct.pack("<H", 0xE0))
    e.call(0x531D5530, (CONTROLLER, offered.index(photo_ratio)))
    e.record[0x5325EB24] = "post"
    e.calls.clear()
    e.call(0x531C1374, (CONTROLLER, key))
    assert [(v[0], v[2]) for v in e.calls] == [("post", 0x8a)]
    e.call(0x531D5530, (CONTROLLER, length - 1))  # Assign the combined function to slot 1.
    assert e.call(0x532A0DD4, (USER - 4,)) == border

    header, detail, detail_ascii = WIDGET + 0x400, WIDGET + 0x600, WIDGET + 0x800
    for offset, widget in zip((0x160, 0x164, 0x168, 0x180), (header, detail, detail_ascii, WIDGET + 0xa00), strict=True):
        word(CONTROLLER + offset, widget)
    e.record[0x53596F7C] = "header-text"
    e.stubs[0x532415A0] = lambda: USER - 4

    def allocate_rows():
        address = e.heap[0]
        e.heap[0] += (e.mu.reg_read(REGS[0]) + 15) & ~15
        return address

    def report_assert():
        if not e.mu.reg_read(REGS[0]):
            e.calls.append(("ASSERT", "ADJ list"))
        return 0

    e.stubs[ALLOC_ARRAY] = allocate_rows
    e.stubs[0x53916D9C] = report_assert
    # Use the real list allocation, drawing callbacks, focus and title refresh.
    # Substitute rendering, animation and the UI bindings outside the list.
    for fn in (0x53909204, 0x53915138, 0x539144EC, 0x534018A8, 0x535AD5F4, 0x53240F40,
               0x53261A4C, 0x532617D0, 0x535AC854, 0x531C0830, 0x531C0EA0):
        e.stubs[fn] = lambda: 0
    word(0x600F0000, 360)  # Height passed on the stack to the native list constructor.
    e.call(0x53595A40, (adj_list, 220, 60, 500))
    e.call(0x531BDAC8, (CONTROLLER,))
    assert not [v for v in e.calls if v[0] == "ASSERT"]
    capacity = (e.u32(adj_list + 0xf8) - e.u32(adj_list + 0xf4)) // 4
    assert capacity >= max(len(mode_titles), len(root_titles), *(1 + len(choices[f]) for f in formats))

    def enter_adj():
        word(CONTROLLER + 0x124, 0x02000000)
        adj(border, 0x00)
        e.call(0x531C0F08, (CONTROLLER,))

    def focused():
        return e.call(0x5359475C, (adj_list,))

    def heading():
        titles = [hdr.dm.text(image, 19, t[2]) for t in e.calls if t[:2] == ("header-text", header)]
        return titles[-1]

    def confirm(row, *, touch=False, closes=False):
        e.call(0x53595378, (adj_list, row))
        assert focused() == row
        e.calls.clear()
        e.call(0x531BD680 if touch else 0x531C1374, (CONTROLLER,) if touch else (CONTROLLER, key))
        assert [v[2] for v in e.calls if v[0] == "post"] == ([0x8a] if closes else [])
        assert not [v for v in e.calls if v[0] == "ASSERT"]

    def check_headings(titles):
        assert e.byte(adj_list + 0x108) == adj(border, 0x30) == len(titles)
        for row, title in enumerate(titles):
            e.call(0x53595378, (adj_list, row))
            e.calls.clear()
            e.call(0x531C0ECC, (CONTROLLER,))
            assert heading() == title, (row, heading(), title)

    enter_adj()
    assert focused() == 0 and adj_current() == [0]
    assert not adj(border, 0x20, len(root_titles))
    assert adj_icon(0) == 329
    assert [adj_icon(c.format_row(f)) for f in formats] == [c.format_icon(f) for f in formats]
    before = c.user_settings()
    adj(border, 0x28, 1)  # The native highlight setter does not commit the border.
    check_headings(root_titles)
    covers, back_icon = (image.u32(c.k + offset) for offset in (56, 80))
    if c.gate_record:
        gate_icons = [image.u32(c.k + 128 + 4*i) for i in range(len(GATE_TITLES))]
        default = c.gate()
        assert adj_icon(1) == gate_icons[default]
        confirm(1, touch=True)
        assert focused() == default + 1 and adj_current() == [default + 1]
        check_headings(["返回", *GATE_TITLES])
        assert [adj_icon(row) for row in range(4)] == [back_icon, *gate_icons]
        assert c.gate() == default and c.user_settings() == before
        confirm(0)
        assert focused() == 1 and heading() == GATE_HELP and c.gate() == default
        confirm(1)
        changed_gate = (default + 1) % len(GATE_TITLES)
        confirm(changed_gate + 1, closes=True)
        enter_adj()
        assert c.gate() == changed_gate and c.mode() == MODE_OFF and c.user_settings() == before
        assert adj_icon(1) == gate_icons[changed_gate]
    else:
        changed_gate = 0
    for f in formats:
        root_row = c.format_row(f)
        confirm(root_row, touch=(f == 1))
        assert focused() == 1
        assert adj_current() == ([1] if c.api_call("fm_format") == f else [])
        titles = GR_NAMES if f == 2 else [f"{GAUGES[f]}  {manifest[s]['stock']}" for s in banks[f]]
        check_headings(["返回", *titles])
        icons = [adj_icon(row) for row in range(len(titles) + 1)]
        assert icons == [back_icon, *(image.u16(covers + 2*value) for value in choices[f])]
        if iconbin is not None:
            assert all(icon_pixels(image, iconbin, icon)[0] == (40, 40) for icon in icons)
        confirm(0, touch=(f != 1))
        assert focused() == root_row and heading() == GAUGES[f]
        assert e.byte(adj_list + 0x108) == len(root_titles) and c.user_settings() == before

    gr_row = c.format_row(2)
    confirm(gr_row)
    confirm(len(GR_NAMES), touch=True, closes=True)
    assert c.api_call("fm_read") == 0 and c.api_call("fm_format") == 2
    enter_adj()
    assert focused() == 0
    if c.gate_record:
        assert adj_icon(1) == image.u32(c.k + 140 + changed_gate * 4)
        for touch in (False, True):
            confirm(1, touch=touch)
            assert adj(border, 0x30) == len(root_titles) and c.gate() == changed_gate
    confirm(0, touch=True)
    assert focused() == 1 and adj_current() == [1]
    check_headings(mode_titles)
    hidden_icon = image.u32(c.k + 104)
    assert [adj_icon(row) for row in range(4)] == [back_icon, 329, 330, hidden_icon]
    if iconbin is not None:
        assert icon_pixels(image, iconbin, hidden_icon)[0] == (40, 40) and hidden_icon not in (329, 330)
    confirm(0)
    assert focused() == 0 and heading() == "边框模式"
    confirm(0)
    confirm(2, closes=True)
    assert c.api_call("fm_read") == 0x108 and c.mode() == MODE_ON
    enter_adj()
    assert focused() == gr_row and adj_current() == [gr_row] and adj_icon(0) == 330
    confirm(0)
    assert focused() == 2 and adj_current() == [2]
    confirm(3, closes=True)
    assert c.mode() == MODE_HIDDEN and c.api_call("fm_read") == 0x108
    enter_adj()
    assert adj_icon(0) == hidden_icon
    confirm(0)
    assert focused() == 3 and adj_current() == [3]
    confirm(0, touch=True)
    confirm(gr_row, touch=True)
    assert focused() == len(GR_NAMES) and adj_current() == [len(GR_NAMES)]
    confirm(2, closes=True)
    assert c.mode() == MODE_HIDDEN and c.api_call("fm_read") == 0x102
    enter_adj()
    for f in formats:
        c.open(c.format_row(f))
        c.choose(0)
        assert c.mode() == MODE_HIDDEN and c.api_call("fm_read") == choices[f][0] and adj_icon(0) == hidden_icon
        gate_bits = changed_gate << GATE_SHIFT if f != 2 else 0
        assert c.api_call("fm_capture_choice") == choices[f][0] | gate_bits
    c.select_mode(MODE_ON)
    assert c.mode() == MODE_ON and c.api_call("fm_read") == 0x101
    enter_adj()
    confirm(gr_row)
    e.call(0x53595378, (adj_list, len(GR_NAMES)))
    e.call(0x531C1078, (CONTROLLER, 0))  # The slot remembers a row beyond the length of the root page.
    adj(border, 0x08)
    enter_adj()
    assert e.byte(adj_list + 0x108) == len(root_titles) and focused() == gr_row
    confirm(0)
    confirm(1, closes=True)
    enter_adj()
    assert c.api_call("fm_read") == 0 and adj_current() == [0]
    del e.record[0x5325EB24]

    counts = c.api_call("fm_counters")
    e.mu.mem_write(counts, struct.pack("<II", 88, 31))
    expected = []
    film_formats = [f for f in formats if f != 2]
    widest_row = adj(photo_ratio, 0x30) - 1
    ratio_row = 0
    adj(photo_ratio, 0x28, ratio_row)
    # Slot 2 in a USER profile written with the former two-function border menu.
    e.mu.mem_write(USER - 4 + 0x921, bytes([border + 1]))
    c.select_mode(MODE_ON)
    for f in film_formats:
        ratio_row = widest_row if f == 0 else 0
        adj(photo_ratio, 0x28, ratio_row)
        c.open(c.format_row(f))
        row = len(banks[f]) - 1 if f == 0 else 0
        c.choose(row)
        stock = banks[f][row]
        selected = 2 * (roster.index(stock) + 1) + f
        assert c.api_call("fm_read") == selected and adj_current() == [c.format_row(f)]
        expected.append((f, selected, ratio_row, MODE_ON))
        e.call(0x533F75D8, (model, len(expected)-1))  # Save USER Mode BOX.
    c.open(c.format_row(2))
    c.choose(7)
    assert c.api_call("fm_read") == 0x108 and adj_current() == [gr_row]
    expected.append((2, 0x108, ratio_row, MODE_ON))
    e.call(0x533F75D8, (model, len(expected)-1))
    c.select_mode(MODE_HIDDEN)
    assert c.api_call("fm_read") == 0x108 and c.mode() == MODE_HIDDEN
    expected.append((2, 0x108, ratio_row, MODE_HIDDEN))
    e.call(0x533F75D8, (model, len(expected)-1))
    c.select_mode(MODE_OFF)
    assert c.api_call("fm_read") == 0 and adj_current() == [0]
    expected.append((2, 0, ratio_row, MODE_OFF))
    e.call(0x533F75D8, (model, len(expected) - 1))
    for index, box in enumerate([*range(len(expected)), 0]):
        dial = index % 3 + 1
        e.call(0x533F7318, (model, dial, box))  # Assign BOX to U1/U2/U3.
        e.call(0x533F71B8, (model, dial))      # Turn the mode dial.
        f, selected, ratio_row, mode = expected[box]
        assert c.api_call("fm_format") == f and c.api_call("fm_read") == selected
        expected_row = c.format_row(f) if selected else 0
        assert adj_current() == [expected_row]
        assert c.mode() == mode
        assert e.call(0x532A0DDC, (USER - 4,)) == 0
        assert adj(photo_ratio, 0x20, ratio_row)
        assert (e.u32(counts), e.u32(counts + 4)) == (88, 31)
    assert not [call for call in e.calls if call[0] == "ASSERT"]


def check_gr_picker(image, iconbin):
    c = Camera(image)
    c.store_ready = False
    assert c.options(2, 19) == GR_NAMES
    row_icons = [call[2] for call in c.e.calls if call[0] == "list-item"]
    assert c.capacity >= len(GR_NAMES)
    assert c.marked(2) == [] and c.picker_row() == 0
    film = c.user_settings()[CHOICE:CHOICE+2]
    c.choose(7)
    assert c.mode() == MODE_OFF and c.api_call("fm_read") == 0 and c.marked(2) == [7]
    c.select_mode(MODE_ON)
    assert c.api_call("fm_read") == 0x108
    c.open(c.format_row(2))
    seen, active = [], []
    for row in range(len(GR_NAMES)):
        c.focus(row)
        seen.append(c.graphic_icon())
        c.choose(row)
        assert c.api_call("fm_read") == 0x101+row and c.api_call("fm_format") == 2
        active_icon = c.root_value_icon()
        active.append(active_icon)
        assert active_icon == row_icons[row]
        assert c.sub_icons(2)[1] == active_icon
        if iconbin is not None:
            logo_shape, logo = icon_pixels(image, iconbin, active_icon)
            preview_shape, preview = icon_pixels(image, iconbin, seen[-1])
            assert logo_shape == (40, 40) and preview_shape == (236, 120)
            assert b"".join(preview[4*236*y:4*236*y+160] for y in range(40, 80)) == logo
    assert len(set(seen)) == len(set(active)) == 8
    if iconbin is not None:
        assert len({bytes(icon_pixels(image, iconbin, icon)[1]) for icon in active}) == 8
    assert not c.writes and c.user_settings()[CHOICE:CHOICE+2] == film
    c.open(c.format_row(2))
    c.focus(0)
    c.close_picker(False)
    assert c.api_call("fm_read") == 0x108
    c.marked(2)
    assert c.picker_row() == 7
    c.select_mode(MODE_OFF)
    assert c.api_call("fm_read") == 0
    assert c.marked(2) == [7] and c.picker_row() == 7
    return seen


def check_live_preview(image, banks, roster):
    c = Camera(image)
    e = c.e
    # The simulator's bump allocator never frees old raster bands. Keep its
    # arena away from the LCD surface and controllers when browsing all stocks.
    e.heap[0] = 0x71000000
    e.mu.mem_map(e.heap[0], (sum(map(len, banks)) + 8) * 0x100000)
    live, adj, root, adj_root, surface, settings, model = (0x70700000 + i*0x1000 for i in range(7))
    pixels, stride, height = 0x70800000, 720, 480
    device, video = 0x70a00000, 0x70a02000
    blank = bytes(stride * height * 4)
    shot_update, adj_update = (image.u32(v + 0x2c) for v in (0x53dc0d48, 0x53dcb420))
    config = image.movw_movt(shot_update + 16, shot_update + 20)
    assert image.u32(config) == c.k
    assert branch(image, shot_update + 28, True) == c.api["fm_live_update"]
    assert branch(image, adj_update + 28, True) == c.api["fm_live_update"]
    draw = branch(image, 0x53591aa0, True)
    assert branch(image, draw + 16, True) == c.api["fm_live_draw"]
    assert branch(image, draw + 24) == 0x53593c54
    prepare = image.u32(0x53ecf928 + 0x48)
    refresh = branch(image, 0x5392f7a8, True)
    assert branch(image, refresh + 8, True) == 0x5392f3a0
    configure = branch(image, 0x5392c13c)
    assert branch(image, configure + 16, True) == c.api["fm_live_configure"]
    for fn in (branch(image, shot_update + 8, True), branch(image, adj_update + 8, True),
               0x53593c54, 0x535ab778, 0x5392f3a0, 0x5392b544):
        e.stubs[fn] = lambda: 0
    e.stubs[image.u32(0x5407a2e0 + 0xb8)] = lambda: device
    driver_lookup, lookup_vtable, available = device + 0x1000, device + 0x1100, device + 0x1200
    e.mu.mem_write(driver_lookup, struct.pack("<I", lookup_vtable))
    e.mu.mem_write(lookup_vtable + 0xc, struct.pack("<I", available))
    e.stubs.update({image.u32(0x5407a2e0 + 0x1c): lambda: driver_lookup, available: lambda: 1})
    for fn in (0x539c7060, 0x539c7278, 0x539c7178, 0x53916230, 0x539085c8, 0x5390871c):
        e.stubs[fn] = lambda: 0
    e.record.update({0x539c7ac0: "lcd-position", 0x539c7378: "lcd-horizontal", 0x539c753c: "lcd-vertical"})
    e.mu.mem_write(device, struct.pack("<I", 0x5407a2e0))
    e.mu.mem_write(device + 0x70, struct.pack("<I", video))
    e.mu.mem_write(device + 0xac, struct.pack("<I", video))
    e.mu.mem_write(video + 1, b"\x01")
    e.mu.mem_write(video + 0x20, b"\x02")

    def geometry(w, h, x=0, y=0, hn=5, hd=8, vn=1, vd=1):
        e.mu.mem_write(video + 0x22, struct.pack("<H", w))
        e.mu.mem_write(video + 0x26, struct.pack("<4H4B", w, h, x, y, hn, hd, vn, vd))

    def screen(value):
        e.mu.mem_write(0x55088534, struct.pack("<I", value))

    def display(update, controller, screen_id):
        screen(screen_id)
        e.call(update, (controller,))
        e.call(refresh, (device,))

    geometry(1152, 480)
    e.record[0x535ad5f4] = "invalidate-border"
    e.mu.mem_write(settings, struct.pack("<II", 0, settings + 8))
    direction_banks, direction_record = settings + 0x600, settings + 0x800
    e.mu.mem_write(settings + 8 + 0x518, struct.pack("<I", direction_banks))
    e.mu.mem_write(direction_banks, struct.pack("<I", direction_record))
    aspect, movie, function = [0], [0], [image.u32(config + 4)]
    e.stubs.update({0x53750a58: lambda: settings, 0x5377d748: lambda: movie[0],
                    0x5377e5f0: lambda: aspect[0], 0x531bf0c0: lambda: function[0],
                    0x53240cac: lambda: 0, 0x53242154: lambda: model, 0x533f26e4: lambda: e.model})
    e.mu.mem_write(live + 0x15c, struct.pack("<I", root))
    e.mu.mem_write(adj + 0x15c, struct.pack("<I", adj_root))
    e.mu.mem_write(adj + 0x1f8, struct.pack("<I", LIST))
    e.mu.mem_write(live + 0x4ec, struct.pack("<I", model))
    for offset, value in ((0x0c, 3.0), (0x508, 6.0), (0x510, 6.0)):
        e.mu.mem_write(model + offset, struct.pack("<f", value))
    for canvas in (root, adj_root):
        e.mu.mem_write(canvas + 0x64, struct.pack("<4i", 0, 0, stride, height))
        e.mu.mem_write(canvas + 0x9e, b"\x01")
    e.mu.mem_write(surface + 2, b"\x05")
    e.mu.mem_write(surface + 8, struct.pack("<I", pixels))
    e.mu.mem_write(surface + 0x18, struct.pack("<2H", stride, height))

    def render(canvas, controller, background=blank, *, cold_film=False):
        e.mu.mem_write(pixels, background)
        e.mu.reg_write(UC_ARM_REG_R8, controller)
        # The largest vector pages (Acros II, Provia) need up to 32M ARM instructions
        # on first rasterization. Redrawing cached bands must stay within the normal budget.
        e.call(draw, (canvas, surface), limit=36_000_000 if cold_film else 12_000_000)
        return bytes(e.mu.mem_read(pixels, len(blank)))

    def pixel(data, x, y):
        return struct.unpack_from("<I", data, (y*stride+x)*4)[0]

    e.mu.mem_write(USER + 0x9af, b"\xc1")
    before = c.user_settings()
    display(shot_update, live, 0x08000000)
    normal = render(root, live)
    position, horizontal, vertical = [call[2:] for call in e.calls if call[0].startswith("lcd-")][-3:]
    left, top = position
    w = (1152 * horizontal[1] // horizontal[0]) & ~1
    h = (480 * vertical[1] // vertical[0]) & ~1
    assert left > 0 and w < 720 and h < 480 and not pixel(normal, left + w // 2, top + h // 2)
    assert pixel(normal, left + w // 2, top + h + 1) == 0xffffffff
    assert render(root, live, b"\x10\x20\x30\xff" * (stride * height)) == normal
    for x in (left, left + w - 1):
        assert pixel(normal, x, top) == pixel(normal, x, top + h - 1) == 0
        assert pixel(normal, x, top + h) == 0xffffffff
    assert pixel(normal, left - 1, top) == pixel(normal, left + w, top + h) == 0xff000000
    rect, point = WIDGET + 0x100, WIDGET + 0x200
    e.call(c.api["fm_live_project"], (rect, config))
    assert struct.unpack("<4I", e.mu.mem_read(rect, 16)) == (w, h, left, top)
    e.mu.mem_write(point, struct.pack("<2i", left + w // 2, top + h // 2))
    assert e.call(c.api["fm_live_touch"], (point, config, 1)) == 1
    center = struct.unpack("<2i", e.mu.mem_read(point, 8))
    assert abs(center[0] - 360) <= 1 and abs(center[1] - 240) <= 1
    e.mu.mem_write(point, struct.pack("<2i", left, top + h))
    assert e.call(c.api["fm_live_touch"], (point, config, 1)) == 0
    assert render(root, adj) == blank
    e.calls.clear()
    e.call(shot_update, (live,))
    assert [call[0] for call in e.calls] == ["invalidate-border"]  # Acknowledge the applied layout.
    assert e.byte(live + 0x2dc) == 1
    e.calls.clear()
    display(shot_update, live, 0x08000000)
    assert not e.calls
    e.call(0x5392bfb8, (device,))
    e.call(refresh, (device,))
    assert [call[2:] for call in e.calls if call[0].startswith("lcd-")] == [position, horizontal, vertical]
    e.calls.clear()
    e.mu.mem_write(device + 0xaa, b"\x02")  # Native DirectDraw handover during AF.
    display(shot_update, live, 0x08000000)
    assert render(root, live) == normal and not e.calls
    e.mu.mem_write(device + 0xaa, b"\x01")
    geometry(1152, 448, vn=15, vd=14)  # The 448-line profile has the same crop and can still display 422 lines.
    e.call(0x5392bfb8, (device,))
    e.call(refresh, (device,))
    assert len([call for call in e.calls if call[0].startswith("lcd-")]) == 3
    e.calls.clear()
    display(shot_update, live, 0x08000000)
    assert render(root, live) == normal and not e.calls  # No new AF/grid layout for a hardware-only change.
    geometry(1152, 480)
    for direction in (1, 3):
        e.mu.mem_write(direction_record + 0xd8, bytes([direction]))
        display(shot_update, live, 0x08000000)
        upright = render(root, live)
        paper = [x for x in range(stride) if pixel(upright, x, height // 2) == 0xffffffff]
        assert paper and all((x < stride // 2) == (direction == 1) for x in paper)
        e.mu.mem_write(direction_record + 0xd8, b"\x05")  # A lens-down reading keeps the last roll.
        display(shot_update, live, 0x08000000)
        assert render(root, live) == upright
    e.mu.mem_write(direction_record + 0xd8, b"\x00")
    display(shot_update, live, 0x08000000)
    assert render(root, live) == normal
    e.mu.mem_write(root + 0xa2, b"\x01")
    e.call(prepare, (root,))
    assert e.byte(root + 0xa0) == 1

    # The ratio picker can shade the crop while LCD still supplies the full 3:2 plane.
    native_function = function[0]
    function[0] = 5
    display(adj_update, adj, 0x02000000)
    for ratio in (1, 3, 2):
        rw, rh = struct.unpack("<2H", image.rd(image.u32(config + 16) + ratio * 4, 4))
        aspect[0] = ratio
        e.calls.clear()
        e.call(adj_update, (adj,))
        assert any(call[0] == "invalidate-border" for call in e.calls)
        assert render(adj_root, adj) == blank  # The previous aperture belongs to the previous ratio.
        e.call(refresh, (device,))
        framed = render(adj_root, adj)
        width = sum(pixel(framed, x, height // 2) == 0 for x in range(stride))
        rows = sum(pixel(framed, stride // 2, y) == 0 for y in range(height))
        assert width and rows and abs(width * rh - rows * rw) <= 2 * max(rw, rh), (ratio, width, rows)
    aspect[0], function[0] = 0, native_function
    display(shot_update, live, 0x08000000)

    variants = adj_choices(banks, roster)
    formats = [f for f, rows in enumerate(variants) if rows]
    e.stubs[0x531C0F08] = lambda: 0  # Real row rebuild is covered by check_user_and_adj.

    def adj_focus(row):
        e.mu.mem_write(LIST + 0x110, struct.pack("<H", row))

    def enter_adj_page(f):
        c.api_call("fm_adj_reset")
        adj_focus(c.format_row(f))
        assert e.call(c.api["fm_adj_confirm"], (adj, c.k)) == 1

    def enter_mode_page(row):
        c.api_call("fm_adj_reset")
        adj_focus(0)
        assert e.call(c.api["fm_adj_confirm"], (adj, c.k)) == 1
        adj_focus(row)

    c.select_mode(MODE_HIDDEN)
    assert c.api_call("fm_read") == 0x101
    e.calls.clear()
    display(shot_update, live, 0x08000000)
    assert [call[2:] for call in e.calls if call[0].startswith("lcd-")] == [(0, 0), (8, 5), (1, 1)]
    assert render(root, live) == blank and not e.call(c.api["fm_live_active"], (config,))
    native_rect = struct.pack("<4I", 720, 480, 0, 0)
    native_point = struct.pack("<2i", left, top + h)
    e.mu.mem_write(rect, native_rect)
    e.mu.mem_write(point, native_point)
    e.call(c.api["fm_live_project"], (rect, config))
    assert e.call(c.api["fm_live_touch"], (point, config, 1)) == 1
    assert e.mu.mem_read(rect, 16) == native_rect and e.mu.mem_read(point, 8) == native_point
    enter_mode_page(3)
    display(adj_update, adj, 0x02000000)
    assert render(adj_root, adj) == blank
    adj_focus(2)
    display(adj_update, adj, 0x02000000)
    assert render(adj_root, adj) != blank and c.mode() == MODE_HIDDEN
    enter_adj_page(2)
    adj_focus(2)
    display(adj_update, adj, 0x02000000)
    assert render(adj_root, adj) != blank and c.api_call("fm_read") == 0x101
    assert e.call(c.api["fm_adj_confirm"], (adj, c.k)) == 0
    assert c.api_call("fm_read") == 0x102 and c.mode() == MODE_HIDDEN
    display(shot_update, live, 0x08000000)
    assert render(root, live) == blank
    c.select_mode(MODE_ON)
    enter_adj_page(2)
    adj_focus(1)
    assert e.call(c.api["fm_adj_confirm"], (adj, c.k)) == 0
    assert c.user_settings() == before
    display(shot_update, live, 0x08000000)
    assert render(root, live) == normal
    enter_mode_page(1)
    display(adj_update, adj, 0x02000000)
    assert render(adj_root, adj) == blank
    outputs = []
    for f in formats:
        enter_adj_page(f)
        for row, selection in enumerate(variants[f], 1):
            adj_focus(row)
            e.mu.mem_write(device + 0xaa, b"\x01")
            display(adj_update, adj, 0x02000000)
            preview = render(adj_root, adj, cold_film=selection < 0x100)
            assert preview != blank, (row, hex(selection), e.calls[-6:])
            assert c.user_settings() == before
            if selection == 0x107:
                copper = [(r, b) for r, _, b, _ in struct.iter_unpack("4B", preview) if r != b]
                assert copper and all(r > b for r, b in copper)  # A format-5 buffer stores red first.
            if selection < 0x100:
                e.mu.mem_write(direction_record + 0xd8, b"\x01")
                display(adj_update, adj, 0x02000000)
                assert render(adj_root, adj) == preview
                e.mu.mem_write(direction_record + 0xd8, b"\x00")
            outputs.append(hashlib.sha256(preview).hexdigest())
    assert len(set(outputs[-8:])) == 8
    display(shot_update, live, 0x08000000)
    assert render(root, live) == normal  # Leaving ADJ without OK keeps the committed style.
    e.call(c.api["fm_adj_confirm"], (adj, c.k))
    assert c.api_call("fm_read") == variants[2][-1]
    display(shot_update, live, 0x08000000)
    assert hashlib.sha256(render(root, live)).hexdigest() == outputs[-1]
    function[0] = 0  # A different ADJ function may have its own selected row.
    e.mu.mem_write(LIST + 0x110, b"\x00\x00")
    display(adj_update, adj, 0x02000000)
    assert hashlib.sha256(render(adj_root, adj)).hexdigest() == outputs[-1]

    function[0] = 5  # Browse the 4:3 ratio with the confirmed border still active.
    committed = c.user_settings()
    aspect[0] = 1
    geometry(1024, 480, x=40)
    display(adj_update, adj, 0x02000000)
    in_adj = render(adj_root, adj)
    assert in_adj != blank and hashlib.sha256(in_adj).hexdigest() != outputs[-1]
    assert c.user_settings() == committed
    aspect[0] = 0
    geometry(1152, 480)
    display(shot_update, live, 0x08000000)
    assert hashlib.sha256(render(root, live)).hexdigest() == outputs[-1]

    if c.gate_record:
        function[0] = native_function

        def enter_gate_page():
            c.api_call("fm_adj_reset")
            adj_focus(1)
            assert e.call(c.api["fm_adj_confirm"], (adj, c.k)) == 1

        # A disabled gate must leave both the GR guide and the current ADJ page intact.
        c.api_call("fm_adj_reset")
        adj_focus(1)
        assert e.call(c.api["fm_adj_confirm"], (adj, c.k)) == 1
        assert c.api_call("fm_adj_count") == len(c.root_ids)
        display(adj_update, adj, 0x02000000)
        assert hashlib.sha256(render(adj_root, adj)).hexdigest() == outputs[-1]
        for f, bank in enumerate(banks):
            if not bank:
                continue
            enter_adj_page(f)
            adj_focus(1)
            assert e.call(c.api["fm_adj_confirm"], (adj, c.k)) == 0
            c.select_gate(0)
            display(shot_update, live, 0x08000000)
            baseline = render(root, live, cold_film=True)
            assert baseline != blank
            selected = variants[f][0]
            settings_before = c.user_settings()
            enter_gate_page()
            previews = [baseline]
            for gate in (1, 2):
                adj_focus(gate + 1)
                display(adj_update, adj, 0x02000000)
                preview = render(adj_root, adj)
                assert preview != blank and preview not in previews
                assert c.api_call("fm_capture_choice") == selected
                previews.append(preview)
            adj_focus(0)
            assert e.call(c.api["fm_adj_confirm"], (adj, c.k)) == 1
            display(adj_update, adj, 0x02000000)
            assert render(adj_root, adj) == baseline and c.gate() == 0
            enter_gate_page()
            adj_focus(3)
            assert e.call(c.api["fm_adj_confirm"], (adj, c.k)) == 0
            display(shot_update, live, 0x08000000)
            assert render(root, live) == previews[2]
            assert c.api_call("fm_capture_choice") == selected | (2 << GATE_SHIFT)
            assert c.user_settings() == settings_before
            e.call(c.api["fm_live_project"], (rect, config))
            width, height_px, x, y = struct.unpack("<4I", e.mu.mem_read(rect, 16))
            for gate in (1, 2):
                c.select_gate(gate)
                display(shot_update, live, 0x08000000)
                guide = render(root, live)
                for py in (y, y + height_px // 2, y + height_px - 1):
                    for px in (x, x + width // 2, x + width - 1):
                        e.mu.mem_write(point, struct.pack("<2i", px, py))
                        accepted = e.call(c.api["fm_live_touch"], (point, config, 1))
                        assert accepted == (not pixel(guide, px, py)), (f, gate, px, py)

    aspect[0] = 1
    geometry(1024, 480, x=40)
    e.mu.mem_write(USER + 0x9af, b"\xc3")
    display(shot_update, live, 0x08000000)
    narrow = render(root, live)
    assert pixel(narrow, 0, 0) == 0xff000000 and not pixel(narrow, 360, 240)
    screen(0x04000000)  # Playback clears the LCD transform before the next buffer is shown.
    e.calls.clear()
    e.call(refresh, (device,))
    assert [call[2:] for call in e.calls if call[0].startswith("lcd-")] == [(40, 0), (8, 5), (1, 1)]
    assert render(root, live) == blank
    aspects = image.u32(config + 16)
    custom = next((n for n in range(6, 256) if image.u16(aspects + 4*n)), 0)
    if custom:
        geometry(1152, 480)
        aspect[0] = custom
        display(shot_update, live, 0x08000000)
        assert render(root, live) != blank
        e.mu.mem_write(point, struct.pack("<2i", 360, 0))
        assert e.call(c.api["fm_live_touch"], (point, config, 1)) == 0
    for flag in (0x46f, 0x47a):
        e.mu.mem_write(USER - 4 + flag, b"\x01")
        display(shot_update, live, 0x08000000)
        assert render(root, live) == blank
        e.mu.mem_write(USER - 4 + flag, b"\x00")
    movie[0] = 1
    display(shot_update, live, 0x08000000)
    assert render(root, live) == blank

    configurations = [
        ("3:2", (0, 0, 1152, 480), (5, 8, 1, 1), (720, 480)),
        ("4:3", (40, 0, 1024, 480), (5, 8, 1, 1), (640, 480)),
        ("16:9", (0, 38, 1152, 404), (5, 8, 1, 1), (720, 404)),
        ("1:1", (120, 0, 768, 480), (5, 8, 1, 1), (480, 480)),
        ("65:24", (0, 108, 1152, 264), (5, 8, 1, 1), (720, 264)),
        ("3:2 AF", (0, 0, 1008, 448), (5, 7, 15, 14), (720, 480)),
        ("4:3 AF", (40, 0, 896, 448), (5, 7, 15, 14), (640, 480)),
        ("1:1 AF", (120, 0, 672, 448), (5, 7, 15, 14), (480, 480)),
        ("16:9 AF", (0, 36, 1008, 376), (5, 7, 15, 14), (720, 404)),
        ("16:9 AF shade", (0, 0, 1008, 448), (5, 7, 15, 14), (720, 404)),
        ("16:9 odd descriptor", (0, 39, 1153, 405), (5, 8, 1, 1), (720, 404)),
    ]
    configurations += [(f"{name} shade", (0, 0, 1152, 480), (5, 8, 1, 1), selected)
                       for name, _, _, selected in configurations[1:5]]
    fit_input, fit_output = WIDGET + 0x400, WIDGET + 0x500
    fit = image.u32(config + 12)
    gauge_styles = [2 * (roster.index(bank[0]) + 1) + f for f, bank in enumerate(banks) if bank]
    for name, input_size, scale, selected in configurations:
        for style in [*gauge_styles, *variants[2]]:
            for orientation in range(4 if style >= 0x101 else 1):
                e.mu.mem_write(fit_input, struct.pack("<17I", *input_size, *scale,
                                                     stride, height, style, orientation, *selected, fit_output, 0, 0))
                assert e.call(fit, (fit_input,)) == 1, (name, style, orientation)
                out = struct.unpack("<27I", e.mu.mem_read(fit_output, 108))
                cx, cy, nw, nh = out[1:5]
                vx, vy, vw, vh = out[5:9]
                ax, ay, aw, ah = out[9:13]
                fx, fy, fw, fh = out[13:17]
                _, _, sw, sh, xn, xd, yn, yd = out[19:27]
                ox, oy, source_width, source_height = [value & ~1 for value in input_size]
                native_width = (sw * scale[0] + scale[1] // 2) // scale[1]
                native_height = (sh * scale[2] + scale[3] // 2) // scale[3]
                assert (sw, sh) == (source_width, source_height)
                assert 0 <= fx <= ax < ax + aw <= fx + fw <= stride, (name, style, orientation)
                assert 0 <= fy <= ay < ay + ah <= fy + fh <= height, (name, style, orientation)
                assert vx <= ax < ax + aw <= vx + vw <= stride, (name, style, orientation)
                assert vy <= ay < ay + ah <= vy + vh <= height, (name, style, orientation)
                sx = 2 * (((cx - ox) * sw + 2 * native_width - 1) // (2 * native_width))
                sy = 2 * (((cy - oy) * sh + 2 * native_height - 1) // (2 * native_height))
                sr = 2 * ((cx + nw - ox) * sw // (2 * native_width))
                sb = 2 * ((cy + nh - oy) * sh // (2 * native_height))
                assert sx * xn <= (ax - vx) * xd < (ax + aw - vx) * xd <= sr * xn, (name, style, orientation)
                assert sy * yn <= (ay - vy) * yd < (ay + ah - vy) * yd <= sb * yn, (name, style, orientation)
                aspect_error = abs(aw * nh - ah * nw)
                if aspect_error > 2 * (nw + nh):
                    assert (fw == stride or fh == height) and aspect_error * 50 <= aw * nh, (name, style, orientation)
                if (nw, nh) == (native_width, native_height):
                    assert out[5:9] == out[9:13]  # Full displayed video is the photo.
                assert (out[13:17] == out[9:13]) == (style in [0x106, 0x108])
                if name == "65:24 shade" and orientation == 0:
                    if style == 0x104:
                        assert fx == ax == 0 and fw == aw == stride
                    if style == 0x102:
                        assert fw >= stride - 4 and ax - fx == fx + fw - ax - aw > 0

    # Feed the previous fit back exactly as reconcile_lcd does on a focus handover.
    previous = WIDGET + 0x600
    profiles = {name: (*size, *scale, *aspect) for name, size, scale, aspect in configurations}
    for af in (name for name in profiles if " AF" in name):
        normal = af.replace(" AF", "")
        for style in [*gauge_styles, *variants[2]]:
            for rotation in range(4 if style >= 0x101 else 1):
                for gate in range(1 if style >= 0x101 else len(GATE_TITLES)):
                    initial = None
                    for name in (normal, af, normal):
                        p = profiles[name]
                        args = (*p[:8], stride, height, style, rotation, *p[8:], fit_output,
                                previous if initial else 0, gate)
                        e.mu.mem_write(fit_input, struct.pack("<17I", *args))
                        assert e.call(fit, (fit_input,)) == 1
                        data = bytes(e.mu.mem_read(fit_output, 108))
                        area = struct.unpack("<27I", data)[9:17]
                        if initial is None:
                            initial = area
                        assert area == initial, (name, style, rotation, gate, area, initial)
                        e.mu.mem_write(previous, data)


def check_system_gate(image, iconbin):
    old_record = struct.pack("<4I", 0x314d4546, 0, 88, 31)
    c = Camera(image, old_record)
    e = c.e
    default = image.u32(c.k + 108)
    assert 0 <= default < len(GATE_TITLES) and c.gate() == default
    assert hdr.dm.factory_class(image, GATE) == hdr.dm.factory_class(image, hdr.HORIZON)
    assert hdr.dm.text(image, 19, image.u16(c.gate_record + 4)) == GATE_HELP
    assert e.call(image.u32(c.gate_record + 0x0c), (CONTROLLER,)) == len(GATE_TITLES)
    icons = []
    for gate, title in enumerate(GATE_TITLES):
        e.calls.clear()
        e.call(image.u32(c.gate_record + 0x14), (CONTROLLER, WIDGET, gate))
        [item] = [call for call in e.calls if call[0] == "list-item"]
        assert item[1] == WIDGET and hdr.dm.text(image, 19, item[3]) == title
        icons.append(item[2])
    assert len(set(icons)) == len(GATE_TITLES)
    if iconbin is not None:
        tiles = [icon_pixels(image, iconbin, icon) for icon in icons]
        assert all(size == (40, 40) and pixels[164:168] == b"\x80\x80\x80\xff" for size, pixels in tiles)
        assert len({bytes(pixels) for _, pixels in tiles}) == len(GATE_TITLES)

    gate = (default + 1) % len(GATE_TITLES)
    c = Camera(image, old_record)
    c.read_ready = False
    before = c.user_settings()
    c.select_gate(gate)
    assert c.gate() == gate and c.mode() == MODE_OFF and c.user_settings() == before
    assert c.api_call("fm_capture_choice") == 0
    assert hdr.dm.text(image, 19, c.draw_sub_row(1)) == "片门"
    assert c.cell(SUB_ROW, 0xf0)[1:] == (icons[gate], 1)
    c.save()
    assert c.writes == 0
    c.read_ready = True
    c.save()
    assert c.writes == 1 and struct.unpack("<4I", c.saved) == (0x314d4546, gate + 1, 88, 31)
    restored = Camera(image, c.saved, before)
    assert restored.gate() == gate
    restored.e.mu.mem_write(USER + 0x9af, b"\xc1")
    restored.open(1, disabled=True)
    restored.draw_sub_row(1)
    assert restored.cell(SUB_ROW, 0xf0)[1:] == (image.u32(restored.k + 140 + gate * 4), 1)
    restored.e.call(image.u32(restored.gate_record + 0x24), (CONTROLLER, default))
    restored.e.mu.mem_write(USER + 0x9af, b"\x00")
    assert restored.open(1) == GATE and restored.gate() == gate
    restored.save()
    assert restored.saved == c.saved


def verify(image_path, manifest_path, picks, icon_path=None, swatches=None, shutdown_choice=None):
    manifest = json.loads(manifest_path.read_text())
    roster = sorted(manifest, key=lambda k: (manifest[k]["stock"].casefold(), k))
    ids = picks if picks is not None else roster
    banks = [ids, [i for i in ids if manifest[i]["supports120"]]]
    film_formats = [f for f in range(2) if banks[f]]
    formats = [*film_formats, 2]
    image = hdr.dm.Image(image_path)
    icons = icon_path.read_bytes() if icon_path else None
    check_user_and_adj(image, banks, roster, manifest, icons)
    check_live_preview(image, banks, roster)
    top = [still_rows(image, i) for i in range(3)]
    assert [ROOT in m for m in top] == [False, True, False]
    c = Camera(image)
    e = c.e
    count = image.rd(c.root + 6, 1)[0]
    titles = [hdr.dm.text(image, 19, int.from_bytes(image.rd(c.root + 8 + 2*i, 2), "little")) for i in range(count)]
    assert titles == ["边框模式", *(["片门"] if film_formats else []), *(GAUGES[f] for f in formats)]
    assert c.root_ids == [MODE, *([GATE] if film_formats else []), *(STOCK_MENUS[f] for f in formats)]
    if film_formats:
        check_system_gate(image, icons)
    assert hdr.dm.factory_class(image, MODE) == hdr.dm.factory_class(image, hdr.HORIZON)
    assert hdr.dm.text(image, 19, image.u16(c.mode_record + 4)) == "边框模式"
    assert e.call(image.u32(c.mode_record + 0x0c), (CONTROLLER,)) == len(MODE_TITLES)
    draw_mode = image.u32(c.mode_record + 0x14)
    mode_icons = [329, 330, image.u32(c.k + 104)]
    for mode, (label, icon) in enumerate(zip(MODE_TITLES, mode_icons)):
        e.calls.clear()
        e.call(draw_mode, (CONTROLLER, WIDGET, mode))
        [item] = [call for call in e.calls if call[0] == "list-item"]
        assert item[1:3] == (WIDGET, icon) and hdr.dm.text(image, 19, item[3]) == label
    assert c.mode() == MODE_OFF and c.mode_icon() == 329
    assert c.root_value_icon() == 329  # Native OFF icon.
    e.call(0x5359E068, (TOP_ROW, 3))
    e.call(0x5359DDB4, (TOP_ROW, 65))
    assert c.cell(TOP_ROW, 0xec) == ((20, 10, 400, 40), 65, 1)
    assert c.cell(TOP_ROW, 0xfc) == ((440, 10, 140, 40), 3, 1)
    assert all(not c.cell(TOP_ROW, off)[2] for off in (0xf4, 0xf8, 0x104))
    assert c.api_call("fm_read") == 0
    fresh = Camera(image)
    fresh.select_mode(MODE_HIDDEN)
    fresh.select_mode(MODE_HIDDEN)
    first = 2 * (roster.index(banks[0][0]) + 1) if film_formats else 0x101
    assert fresh.api_call("fm_read") == first and fresh.mode() == MODE_HIDDEN
    assert fresh.mode_icon() == mode_icons[MODE_HIDDEN]

    # The camera maps both picker screen IDs to the native End Screen key layout.
    key_map = branch(image, 0x532568DC, link=True)
    assert branch(image, 0x53257EA8, link=True) == key_map
    screen_id = branch(image, key_map + 4, link=True)
    for cid in (ROOT, MODE, GATE, *STOCK_MENUS):
        e.stubs[screen_id] = lambda cid=cid: cid
        expected = END_SCREEN if cid in [STOCK_MENUS[f] for f in formats] else cid
        assert e.call(key_map) == expected
    del e.stubs[screen_id]

    group_icons = {}
    for f in formats:
        icon, selected = c.sub_icons(f)
        assert icon == c.format_icon(f)
        assert (selected is not None) == (f == c.api_call("fm_format"))
        group_icons[f] = icon
    assert len(set(group_icons.values())) == len(formats)
    if icons is not None and film_formats:
        asset = (HERE.parents[3] / "core/src/fw/gr4v121/aspect/filmedge-covers.ts").read_text()
        formats_source = re.search(r"const formats: readonly string\[\] = \[(.*?)\];", asset, re.S)[1]
        format_rgba = [zlib.decompress(base64.b64decode(data)) for data in re.findall(r'"([^"]+)"', formats_source)]
        for format_index in film_formats:
            shape, pixels = icon_pixels(image, icons, group_icons[format_index])
            assert shape == (44, 40)
            assert pixels == format_rgba[format_index]
    e.mu.mem_write(SETTING, b"\xa5")
    samples = {}
    for f in film_formats:
        assert c.options(f) == [manifest[i]["stock"] for i in banks[f]]
        last = len(banks[f]) - 1
        c.choose(last)
        assert c.mode() == MODE_OFF and c.api_call("fm_read") == 0 and c.marked(f) == [last]
        c.select_mode(MODE_ON)
        assert c.mode_icon() == 330 and c.api_call("fm_read") == 2 * (roster.index(banks[f][last]) + 1) + f
        c.open(c.format_row(f))
        for row, stock in enumerate(banks[f]):
            assert not c.writes
            c.choose(row)
            assert c.mode() == MODE_ON and c.api_call("fm_read") == (((roster.index(stock) + 1) << 1) | f)
        samples[f] = last
        selected = c.root_value_icon()
        assert c.marked(f) == [last]
        assert c.sub_icons(f) == (group_icons[f], selected)
        assert all(c.sub_icons(other)[1] is None for other in formats if other != f)
        c.select_mode(MODE_HIDDEN)
        assert c.root_value_icon() == selected and c.mode() == MODE_HIDDEN
        assert c.marked(f) == [last]
        c.select_mode(MODE_OFF)
        assert c.root_value_icon() == 329
        assert c.mode() == MODE_OFF
        assert c.api_call("fm_read") == 0 and c.marked(f) == [last] and c.picker_row() == last

    counters = c.api_call("fm_counters")
    assert counters and not counters % 4
    assert e.u32(counters) == e.u32(counters + 4) == 0
    e.mu.mem_write(counters, struct.pack("<II", 88, 31))
    for f in film_formats:
        c.select_mode(MODE_ON)
        c.open(c.format_row(f))
        c.choose(samples[f])
        before = c.user_settings()[CHOICE:CHOICE + 2]
        for other in film_formats:
            assert c.marked(other) == ([samples[f]] if other == f else [])
            assert c.picker_row() == samples[other]
            c.focus(0)
            c.close_picker(False)
            assert c.user_settings()[CHOICE:CHOICE + 2] == before
            assert c.api_call("fm_read") == (((roster.index(banks[f][-1]) + 1) << 1) | f)
        c.select_mode(MODE_OFF)
    assert e.byte(SETTING) == 0xA5
    assert (e.u32(counters), e.u32(counters + 4)) == (88, 31)
    c.save()
    assert c.writes == 1 and struct.unpack_from("<II", c.saved, 8) == (88, 31)
    restored = Camera(image, c.saved, c.user_settings())
    assert restored.api_call("fm_read") == 0
    for f in film_formats:
        assert restored.marked(f) == ([samples[f]] if f == restored.api_call("fm_format") else [])
        assert restored.picker_row() == samples[f]
    addr = restored.api_call("fm_counters")
    assert (restored.e.u32(addr), restored.e.u32(addr + 4)) == (88, 31)
    if film_formats:
        last = film_formats[-1]
        restored.select_mode(MODE_ON)
        restored.open(restored.format_row(last))
        restored.choose(samples[last])
        restored.save()
        invalid = bytearray(restored.user_settings())
        invalid[CHOICE + last] |= 127
        missing = Camera(image, restored.saved, invalid)
        assert missing.api_call("fm_read") == 0 and missing.marked(last) == [0] and missing.picker_row() == 0
    selected = restored.api_call("fm_read")
    assert Camera(image, restored.saved, restored.user_settings()).api_call("fm_read") == selected
    no_store = Camera(image)
    no_store.store_ready = False
    assert no_store.api_call("fm_counters") == no_store.api_call("fm_read") == 0
    no_store.store_ready = True
    assert no_store.api_call("fm_counters") != 0
    interrupted = Camera(image, restored.saved, restored.user_settings())
    interrupted.read_ready = False
    assert interrupted.api_call("fm_read") == selected and interrupted.api_call("fm_counters") == 0
    interrupted.save()
    assert interrupted.writes == 0
    interrupted.read_ready = True
    assert interrupted.e.u32(interrupted.api_call("fm_counters")) == 88
    preview = Camera(image)
    observed = check_previews(preview, image, banks, roster, icons, swatches, shutdown_choice)
    if not film_formats:
        preview.open(preview.format_row(2))
    assert preview.capacity >= len(ids)
    observed["GR"] = check_gr_picker(image, icons)
    return {
        "firmware_sha256": hashlib.sha256(image.R).hexdigest(),
        "format_options": [GAUGES[f] for f in formats],
        "film_gate_options": GATE_TITLES if film_formats else [],
        "apply_only_restores_native_view_and_keeps_capture_border": True,
        "stocks_by_format": [len(b) for b in banks],
        "gr_styles": GR_NAMES,
        "chosen_order": ids,
        "physical_stock_rows": preview.capacity,
        "preview_icons_by_format": observed,
        "compared_rgba": bool(icons is not None and swatches),
        "shutdown_choice": shutdown_choice,
        "initial_off": True,
        "system_mode_and_style_are_independent": True,
        "user_box_and_dial_recall": True,
        "adj_assignment_and_selection": True,
        "adj_mode_and_style_are_independent": True,
        "focus_only_keeps_setting": True,
        "live_preview_follows_focus_and_committed_choice": True,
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
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--stock", action="append", help="stable stock ID in its App order")
    selection.add_argument("--gr-only", action="store_true", help="no film stocks were included")
    parser.add_argument("--iconbin", type=Path, help="ICONBIN from the same exported firmware")
    parser.add_argument("--swatches", type=Path, help="independent 320×60 <stock_id>.<gauge>.rgba film strips")
    parser.add_argument("--shutdown-choice", type=lambda value: int(value, 0), help="first custom end-picture ID, if enabled")
    args = parser.parse_args()
    if args.swatches and not args.iconbin:
        parser.error("--swatches requires --iconbin")
    picks = [] if args.gr_only else args.stock
    print(json.dumps(verify(args.rtos, args.manifest, picks, args.iconbin, args.swatches, args.shutdown_choice), indent=2))
