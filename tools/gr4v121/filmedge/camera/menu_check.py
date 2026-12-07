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
ROOT, OFF = 0x02000200, 0x02000201
STOCK_MENUS = (0x02000210, 0x02000211, 0x02000212)
GAUGES = ("135", "120", "GR")
GR_NAMES = ["左侧铭牌", "居中铭牌", "白框字标", "底栏字标", "字标与曝光", "曝光叠印", "深灰铜字", "节日叠印"]
CONTROLLER, WIDGET = 0x70000000, 0x70100000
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
        e.mu.mem_write(CONTROLLER + 0x174, b"\xee")
        e.call(hdr.SUB_SET_CURRENT, (CONTROLLER, ROOT))
        index = e.byte(CONTROLLER + 0x174)
        assert index != 0xee
        self.root = image.movw_movt(*hdr.SUB_SITE) + 0x64 * index
        self.top_draw = still_rows(image, 1)[ROOT]
        format_icon = branch(image, self.top_draw + 8, link=True)
        wrapper = branch(image, format_icon + 4, link=True)
        self.k = image.movw_movt(wrapper, wrapper + 4)
        assert branch(image, wrapper + 8) == self.api["fm_format"]

    def api_call(self, name):
        return self.e.call(self.api[name], (self.k,))

    def user_settings(self):
        return bytes(self.e.mu.mem_read(USER, USER_SIZE))

    def root_icons(self):
        e = self.e
        e.calls.clear()
        e.call(self.top_draw, (CONTROLLER, WIDGET))
        [icons] = [call[2:4] for call in e.calls if call[0] == "top-icons"]
        assert [hdr.dm.text(self.image, 19, c[2]) for c in e.calls if c[0] == "top-title"] == ["边框"]
        return icons

    def format_row(self, format_index):
        count = self.image.rd(self.root + 6, 1)[0]
        ids = [self.image.u32(self.root + 0x14 + 4*i) for i in range(count)]
        return ids.index(STOCK_MENUS[format_index])

    def options(self, format_index, language=1):
        self.open(self.format_row(format_index))
        return [hdr.dm.text(self.image, language, c[2]) for c in self.e.calls if c[0] == "list-text"]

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

    def open(self, row):
        memory = self.e.mu
        memory.mem_write(CONTROLLER + 0x124, struct.pack("<I", ROOT))
        memory.mem_write(CONTROLLER + 0x170, struct.pack("<I", WIDGET))
        memory.mem_write(WIDGET + 0x110, struct.pack("<H", row))
        self.e.calls.clear()
        self.e.call(0x531E40FC, (CONTROLLER,))
        if row == 0:
            assert not [c for c in self.e.calls if c[0] == "navigate"]
            assert [c[:2] for c in self.e.calls if c[0] == "redraw-root"] == [
                ("redraw-root", CONTROLLER)
            ]
        else:
            destination = self.image.u32(self.root + 0x14 + 4*row)
            assert ("navigate", CONTROLLER, destination, ROOT) in self.e.calls
            self.enter_picker(destination)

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
    for f, stocks in enumerate(banks):
        if not stocks:
            continue
        gauge = (135, 120)[f]
        c.open(f + 1)
        c.choose(0)
        c.save()
        committed_icons = c.root_icons()
        if iconbin is not None:
            assert [icon_pixels(image, iconbin, icon)[0] for icon in committed_icons] == [(44, 40), (40, 40)]
        before = c.saved, c.writes, c.api_call("fm_read")
        choice = c.user_settings()[CHOICE:CHOICE + 2]
        c.open(f + 1)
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
        assert c.root_icons() == committed_icons
        c.close_picker(False)
        assert c.root_icons() == committed_icons
        assert before == (c.saved, c.writes, c.api_call("fm_read"))
        c.open(f + 1)
        assert c.picker_row() == 0 and c.graphic_icon() == seen[0]
        c.picker_key(0xD6)  # Up from the first row wraps to the last.
        assert c.picker_row() == len(stocks) - 1 and c.graphic_icon() == seen[-1]
        c.close_picker(True)
        assert c.api_call("fm_read") == 2 * (roster.index(stocks[-1]) + 1) + f
        assert (c.saved, c.writes) == before[:2]
        c.save()
        c.open(f + 1)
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
        c.open(c.api_call("fm_format") + 1)
        assert c.graphic_icon() == last_icon and c.api_call("fm_read") == before
        c.save()
        assert struct.unpack_from("<I", c.picture, 4)[0] == shutdown_choice
    return result


def check_user_and_adj(image, banks, roster, manifest):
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

    def word(address, value):
        e.mu.mem_write(address, struct.pack("<I", value))

    def adj(fn, offset, row=0):
        return e.call(image.u32(table + 0x5c * fn + offset), (CONTROLLER, row))

    def adj_title():
        e.stubs[0x5359468C] = lambda: WIDGET
        adj(border, 0x18)
        del e.stubs[0x5359468C]
        assert e.calls[-1][:2] == ("adj-text", WIDGET)
        return hdr.dm.text(image, 19, e.calls[-1][2])

    model, delegate, vtable, defaults = 0x70220000, 0x70220100, 0x70220200, 0x70260000
    word(model + 0x3c, delegate)
    word(delegate, vtable)
    word(vtable + 8, 0x533F36E0)
    word(vtable + 12, 0x533F36B8)
    for i in range(10):  # Current settings, three dial positions and six BOX records.
        word(model + 4 + 4 * i, 0x70230000 + 0x1000 * i)
    e.stubs.update({0x53240CAC: lambda: 0, 0x53241240: lambda: USER - 4, 0x535474B4: lambda: defaults})
    e.record[0x535A1A60] = "adj-text"
    # Exclude UI notifications and hardware refresh once the native setting has been applied.
    for fn in (0x532AF890, 0x53240E20, 0x5325EB24, 0x532AE4FC, 0x532A2CF8):
        e.stubs[fn] = lambda: 0
    word(CONTROLLER + 0x1a8, candidates)
    adj_id = 0x02000000
    photo_ratio = 5
    word(CONTROLLER + 0x124, adj_id)
    key = EVENT + 0x300
    e.mu.mem_write(key, struct.pack("<H", 0xE0))
    e.call(0x531D5530, (CONTROLLER, offered.index(photo_ratio)))
    e.record[0x5325EB24] = "post"
    e.calls.clear()
    e.call(0x531C1374, (CONTROLLER, key))
    assert [(v[0], v[2]) for v in e.calls] == [("post", 0x8a)]
    del e.record[0x5325EB24]
    e.call(0x531D5530, (CONTROLLER, length - 1))  # Assign the combined function to slot 1.
    assert e.call(0x532A0DD4, (USER - 4,)) == border
    assert adj(border, 0x30) == adj(border, 0x20) == 1 and adj_title() == "关闭"
    before = c.user_settings()
    e.calls.clear()
    adj(border, 0x28)  # Selecting the ADJ slot without confirming.
    assert e.calls == [] and c.user_settings() == before
    for confirm, args in [(0x531C1374, (CONTROLLER, key)), (0x531BD680, (CONTROLLER,))]:
        e.calls.clear()
        e.call(confirm, args)
        assert e.calls == [("navigate", CONTROLLER, ROOT, adj_id)]
    word(CONTROLLER + 0x150, adj_id)
    assert e.call(0x531840DC, (CONTROLLER,)) == 1
    assert e.calls[-1] == ("navigate", CONTROLLER, adj_id, 0x10000000)

    counts = c.api_call("fm_counters")
    e.mu.mem_write(counts, struct.pack("<II", 88, 31))
    expected = []
    formats = [f for f in range(2) if banks[f]]
    widest_row = adj(photo_ratio, 0x30) - 1
    ratio_row = 0
    adj(photo_ratio, 0x28, ratio_row)
    # Slot 2 in a USER profile written with the former two-function border menu.
    e.mu.mem_write(USER - 4 + 0x921, bytes([border + 1]))
    for f in formats:
        ratio_row = widest_row if f == 0 else 0
        adj(photo_ratio, 0x28, ratio_row)
        c.open(f + 1)
        row = len(banks[f]) - 1 if f == 0 else 0
        c.choose(row)
        stock = banks[f][row]
        selected = 2 * (roster.index(stock) + 1) + f
        title = manifest[stock]["stock"]
        assert c.api_call("fm_read") == selected and adj_title() == title
        expected.append((f, selected, title, ratio_row))
        e.call(0x533F75D8, (model, len(expected)-1))  # Save USER Mode BOX.
    c.open(c.format_row(2))
    c.choose(7)
    assert c.api_call("fm_read") == 0x108 and adj_title() == GR_NAMES[7]
    expected.append((2, 0x108, GR_NAMES[7], ratio_row))
    e.call(0x533F75D8, (model, len(expected)-1))
    c.open(0)
    assert c.api_call("fm_read") == 0 and adj_title() == "关闭"
    expected.append((2, 0, "关闭", ratio_row))
    e.call(0x533F75D8, (model, len(expected) - 1))
    for index, box in enumerate([*range(len(expected)), 0]):
        dial = index % 3 + 1
        e.call(0x533F7318, (model, dial, box))  # Assign BOX to U1/U2/U3.
        e.call(0x533F71B8, (model, dial))      # Turn the mode dial.
        f, selected, title, ratio_row = expected[box]
        assert c.api_call("fm_format") == f and c.api_call("fm_read") == selected and adj_title() == title
        assert e.call(0x532A0DDC, (USER - 4,)) == 0
        assert adj(photo_ratio, 0x20, ratio_row)
        assert (e.u32(counts), e.u32(counts + 4)) == (88, 31)
    assert not [call for call in e.calls if call[0] == "ASSERT"]


def check_gr_picker(image, iconbin):
    c = Camera(image)
    c.store_ready = False
    assert c.options(2, 19) == GR_NAMES
    assert c.capacity >= len(GR_NAMES)
    assert c.marked(2) == [] and c.picker_row() == 0
    film = c.user_settings()[CHOICE:CHOICE+2]
    seen, active = [], []
    for row, name in enumerate(GR_NAMES):
        c.focus(row)
        seen.append(c.graphic_icon())
        c.choose(row)
        assert c.api_call("fm_read") == 0x101+row and c.api_call("fm_format") == 2
        assert hdr.dm.text(image, 19, c.api_call("fm_title")) == name
        format_icon, active_icon = c.root_icons()
        active.append(active_icon)
        if iconbin is not None:
            assert icon_pixels(image, iconbin, format_icon)[0] == (44, 40)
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
    c.open(0)
    assert c.api_call("fm_read") == 0
    assert c.marked(2) == [] and c.picker_row() == 7
    return seen


def verify(image_path, manifest_path, picks, icon_path=None, swatches=None, shutdown_choice=None):
    manifest = json.loads(manifest_path.read_text())
    roster = sorted(manifest, key=lambda k: (manifest[k]["stock"].casefold(), k))
    ids = picks if picks is not None else roster
    banks = [ids, [i for i in ids if manifest[i]["supports120"]]]
    film_formats = [f for f in range(2) if banks[f]]
    formats = [*film_formats, 2]
    image = hdr.dm.Image(image_path)
    check_user_and_adj(image, banks, roster, manifest)
    top = [still_rows(image, i) for i in range(3)]
    assert [ROOT in m for m in top] == [False, True, False]
    c = Camera(image)
    e = c.e
    count = image.rd(c.root + 6, 1)[0]
    titles = [hdr.dm.text(image, 19, int.from_bytes(image.rd(c.root + 8 + 2*i, 2), "little")) for i in range(count)]
    assert titles == ["关闭", *(GAUGES[f] for f in formats)]
    assert [image.u32(c.root + 0x14 + 4*i) for i in range(count)] == [OFF, *(STOCK_MENUS[f] for f in formats)]
    assert c.root_icons()[1] == 329  # Native OFF icon.
    assert c.api_call("fm_read") == 0

    # The camera maps both picker screen IDs to the native End Screen key layout.
    key_map = branch(image, 0x532568DC, link=True)
    assert branch(image, 0x53257EA8, link=True) == key_map
    screen_id = branch(image, key_map + 4, link=True)
    for cid in (ROOT, *STOCK_MENUS):
        e.stubs[screen_id] = lambda cid=cid: cid
        expected = END_SCREEN if cid in [STOCK_MENUS[f] for f in formats] else cid
        assert e.call(key_map) == expected
    del e.stubs[screen_id]

    group_icons = {}
    for f in formats:
        e.calls.clear()
        e.call(image.u32(c.root + 0x3c + 8*c.format_row(f)), (CONTROLLER, WIDGET))
        [icon] = [call[2] for call in e.calls if call[0] == "sub-icon"]
        group_icons[f] = icon
    assert len(set(group_icons.values())) == len(formats)
    e.mu.mem_write(SETTING, b"\xa5")
    samples = {}
    for f in film_formats:
        assert c.options(f) == [manifest[i]["stock"] for i in banks[f]]
        assert c.marked(f) == [] and c.picker_row() == 0
        for row, stock in enumerate(banks[f]):
            assert not c.writes
            c.choose(row)
            assert c.api_call("fm_read") == (((roster.index(stock) + 1) << 1) | f)
        last = len(banks[f]) - 1
        samples[f] = last
        assert c.root_icons()[0] == group_icons[f] and c.marked(f) == [last]
        c.open(0)
        assert c.root_icons() == (group_icons[f], 329)
        assert c.api_call("fm_read") == 0 and c.marked(f) == [] and c.picker_row() == last

    counters = c.api_call("fm_counters")
    assert counters and not counters % 4
    assert e.u32(counters) == e.u32(counters + 4) == 0
    e.mu.mem_write(counters, struct.pack("<II", 88, 31))
    for f in film_formats:
        c.open(f + 1)
        c.choose(samples[f])
        before = c.user_settings()[CHOICE:CHOICE + 2]
        for other in film_formats:
            assert c.marked(other) == ([samples[f]] if other == f else [])
            assert c.picker_row() == samples[other]
            c.focus(0)
            c.close_picker(False)
            assert c.user_settings()[CHOICE:CHOICE + 2] == before
            assert c.api_call("fm_read") == (((roster.index(banks[f][-1]) + 1) << 1) | f)
        c.open(0)
    assert e.byte(SETTING) == 0xA5
    assert (e.u32(counters), e.u32(counters + 4)) == (88, 31)
    c.save()
    assert c.writes == 1 and struct.unpack_from("<II", c.saved, 8) == (88, 31)
    restored = Camera(image, c.saved, c.user_settings())
    assert restored.api_call("fm_read") == 0
    for f in film_formats:
        assert restored.marked(f) == [] and restored.picker_row() == samples[f]
    addr = restored.api_call("fm_counters")
    assert (restored.e.u32(addr), restored.e.u32(addr + 4)) == (88, 31)
    if film_formats:
        last = film_formats[-1]
        restored.open(last + 1)
        restored.choose(samples[last])
        restored.save()
        invalid = bytearray(restored.user_settings())
        invalid[CHOICE + last] |= 127
        missing = Camera(image, restored.saved, invalid)
        assert missing.api_call("fm_read") == 0 and missing.marked(last) == [] and missing.picker_row() == 0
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
    icons = icon_path.read_bytes() if icon_path else None
    observed = check_previews(preview, image, banks, roster, icons, swatches, shutdown_choice)
    if not film_formats:
        preview.open(preview.format_row(2))
    assert preview.capacity >= len(ids)
    observed["GR"] = check_gr_picker(image, icons)
    return {
        "firmware_sha256": hashlib.sha256(image.R).hexdigest(),
        "format_options": titles[1:],
        "stocks_by_format": [len(b) for b in banks],
        "gr_styles": GR_NAMES,
        "chosen_order": ids,
        "physical_stock_rows": preview.capacity,
        "preview_icons_by_format": observed,
        "compared_rgba": bool(icons is not None and swatches),
        "shutdown_choice": shutdown_choice,
        "initial_off": True,
        "off_one_confirmation": True,
        "user_box_and_dial_recall": True,
        "adj_assignment_and_selection": True,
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
