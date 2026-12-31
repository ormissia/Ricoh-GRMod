#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Drive the patched 1.21 playback switch, timer, renderer and transfer task in Unicorn.
The OS, radio, Linux commands and glyph drawing are recorded, not executed.
"""
from pathlib import Path
import hashlib
import struct
import sys
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
                               UC_ARM_REG_PC, UC_ARM_REG_SP, UC_ARM_REG_LR)

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "datestamp"))
from menu_check import Emu, Image

REGS = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3]
FILE, PAGE, ROOT, CLOCK, EVENT, HOST, QUEUE, RESPONSE = (0x70300000 + i * 4096 for i in range(1, 9))
SINGLE, TRANSLATE = 0x04000001, 0x5325825c
AIR = "sh /tmp/grl_a/air.sh "
DISP, BACK, OK, UP, DOWN, LEFT, RIGHT, FN = 4, 5, 8, 9, 10, 11, 12, 27


class Camera(Emu):
    def __init__(self, image, card, model=1):
        super().__init__(image, model)
        self.card = card
        self.history = []
        self.up = []
        self.last = ""
        self.photo = 42
        self.phase = "P=search R=0"
        self.peers = "abc;rejected|Invalid\n02:11:22:33:44:55|手机\nmac-2|Mac\n"
        self.was_on = 1
        self.failed = self.tampered = self.done = False
        self.row, self.kind = 5, 'B'
        self.clock = 100000
        self.worker = self.radio = None
        self.switching = self.run_radio = False
        self.radio_delay = self.radio_polls = self.check_failures = self.poll_failures = 0
        self.activity = []
        self.state = self.u32(0x53000460) - 4096
        self.stubs.update({
            0x53067644: self.create, 0x530683E8: self.launch, 0x53067AA0: self.finish,
            0x535F3000: lambda: HOST, 0x535F43DC: self.command, 0x535F322C: lambda: 0,
            0x5300F01C: self.wireless, 0x53240E20: lambda: QUEUE, 0x5390A920: self.delay,
            0x53240ee0: lambda: HOST + 512, 0x53909b08: self.keep_awake,
            0x53240CAC: lambda: HOST, 0x53242154: lambda: HOST, 0x532418A4: lambda: FILE,
            0x5391AAA0: lambda: CLOCK, 0x5391D79C: lambda: self.clock,
            0x53195B68: lambda: 0, 0x53191158: lambda: 0, 0x53750A58: lambda: 0,
            0x5323DDF8: lambda: HOST, 0x5323DF70: lambda: HOST, 0x5323DFA8: lambda: HOST,
            0x5323EE78: self.glyph, 0x5323E7C8: self.rect,
        })
        self.record.update({0x53258098: "trigger", 0x535ad5f4: "invalidate", 0x53240640: "bitmap"})
        self.put(HOST + 4, HOST + 32)
        pool = HOST + 256
        self.put(pool, pool + 16)
        self.put(pool + 24, pool + 64)
        self.put(pool + 28, pool + 68)
        self.stubs.update({
            0x5323e884: self.measure, 0x534018a8: lambda: 0, 0x539091c8: lambda: self.allocate(self.arg(0)), 0x53909190: lambda: 0, 0x53909204: lambda: 0,
            pool + 64: lambda: self.allocate(self.arg(1)), pool + 68: lambda: 0, 0x5323e01c: lambda: HOST,
        })
        self.put(QUEUE, SINGLE)
        self.put(CLOCK + 12, CLOCK)
        self.put(PAGE + 0x124, SINGLE)
        self.put(PAGE + 0x15c, ROOT)
        self.put(ROOT, 0x53ecf928)
        self.put(FILE, 1)
        self.storage(1)
        self.put(FILE + 16, 42)
        self.put(EVENT + 4, EVENT + 16)
        self.mu.mem_write(0x550832a8 + 0x14ef, bytes([19]))
        self.call(0x53195B64, (PAGE,))
        self.timer = self.dest(0x53196910)
        # Follow the playback-specific frame into Canvas::Frame's draw dispatcher.
        frame = self.dest(self.u32(0x53dc2db0 + 0x30) + 20)
        self.draw = self.dest(self.dest(frame + 0xa4) + 0xcc)

    def storage(self, medium):
        self.medium = medium
        self.put(FILE + 12, 103 << 16 | medium)
        self.put(0x550832a8 + 0x12ce, medium)
        # Run the factory icon lookup and storage getter, independent of our selector.
        assert self.call(0x533a7b2c) == (0x253 if medium else 0x24f)

    def measure(self):
        self.mu.mem_write(self.arg(0), struct.pack("<4I", 0, 0, 220, 40))
        return self.arg(0)

    def allocate(self, n):
        p = self.heap[0]
        self.heap[0] += (n + 15) & ~15
        return p

    def _hook(self, uc, addr, size, ud):
        if addr in (0x53916230, 0x53916d9c) and self.arg(0):
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            return
        if addr == 0x53905dc4:  # native pool object, not a heap allocation
            uc.reg_write(UC_ARM_REG_R0, HOST + 256)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            return
        super()._hook(uc, addr, size, ud)

    def dest(self, site):
        word = self.u32(site)
        assert (word >> 24) in (0xea, 0xeb), (hex(site), hex(word))
        return site + 8 + (((word & 0xffffff) ^ 0x800000) - 0x800000) * 4

    def put(self, address, value):
        self.mu.mem_write(address, struct.pack("<I", value))

    def arg(self, index):
        return self.mu.reg_read(REGS[index])

    def create(self):
        task = self.arg(0)
        assert self.state == self.u32(task)
        if self.worker:
            assert not self.radio
            self.radio = self.u32(task + 8)
            assert self.radio != self.worker
            return 2
        self.worker = self.u32(task + 8)
        return 1

    def launch(self):
        assert self.arg(1) == self.state
        return 0

    def keep_awake(self):
        self.activity.append(self.arg(0) - HOST - 512)
        return 1

    def delay(self):
        if self.radio and self.arg(0) == 1000:
            self.radio_polls += 1
            if self.radio_delay:
                self.radio_delay -= 1
            else:
                self.run_radio = True
        if self.run_radio or self.u32(self.state + 12) == 4:
            self.mu.emu_stop()
        return 0

    def finish(self):
        if self.switching:
            self.radio = None
        else:
            self.done = True
        self.mu.emu_stop()
        return 0

    def glyph(self):
        req = self.arg(1)
        addr = self.u32(req + 48)
        n = self.byte(req + 46)
        assert 1 <= n <= 44
        self.xy.append((self.u32(req + 4), self.u32(req + 8)))
        self.labels.append(bytes(self.mu.mem_read(addr, 2 * (n - 1))).decode("utf-16le"))
        return 0

    def rect(self):
        _, x, y, w, h, *_ = struct.unpack('<8I', self.mu.mem_read(self.arg(1), 32))
        self.rects.append((x, y, w, h, self.byte(self.arg(1) + 20)))
        assert x + w <= 720 and y + h <= 480
        return 0

    def screen(self):
        self.labels, self.rects, self.xy = [], [], []
        self.call(self.draw, (ROOT, HOST))
        assert not any(c[0] in ("ASSERT", "NULL-JUMP") for c in self.calls), [c for c in self.calls if c[0] == "ASSERT"]
        return self.labels

    def tick(self, ms):
        self.clock = (self.clock - ms * 27000) & 0xffffffff
        self.call(self.timer)

    def key(self, key, kind=2, count=0):
        self.put(EVENT, key)
        self.put(EVENT + 16, kind)
        self.put(EVENT + 20, count)
        self.call(TRANSLATE, (HOST, EVENT))

    def press(self, key):
        self.key(key)
        self.key(key, 1, 1)

    def setup(self):
        self.key(OK)
        assert self.screen() == ["投送设置", "格式  < JPG >", "信道  < 自动 >", "返回", "确定"]
        assert self.xy[0] == (10, 0)
        self.key(OK, 2, 1)
        self.key(OK, 1, 2)
        assert not self.history and not self.worker

    def start(self, *keys):
        self.setup()
        for k in keys:
            self.press(k)
        self.press(OK)
        assert self.worker and "正在检查存储卡  0%" in self.screen()
        self.attach()

    def attach(self):
        self.mu.reg_write(UC_ARM_REG_SP, 0x600B0000)
        self.mu.reg_write(UC_ARM_REG_R0, self.state)
        self.mu.reg_write(UC_ARM_REG_R1, self.state)
        self.mu.reg_write(UC_ARM_REG_PC, self.worker)
        self.context = self.mu.context_save()

    def wireless(self):
        assert self.switching and self.arg(0) == 2
        self.history.append(bytes(self.mu.mem_read(self.u32(self.arg(1) + 4), 4)).split(b"\0")[0].decode())
        return 0

    def command(self):
        assert self.arg(0) == HOST + 32
        p = self.u32(self.arg(1))
        cmd = bytes(self.mu.mem_read(p, self.u32(p - 12))).decode()
        self.history.append(cmd)
        assert len(cmd) < 256
        if cmd.startswith("cd /media/storage1/GRLIFE/AIRDROP/ && /bin/busybox.nosuid sha256sum "):
            if self.check_failures:
                self.check_failures -= 1
                return 0
            name = cmd.split()[-1]
            digest = "0" * 64 if self.tampered else self.card[name]
            reply = digest + "  " + name
        elif cmd == f"sh /media/storage1/GRLIFE/AIRDROP/GRLAIR.SH init @103-0042-{self.medium}":
            reply = f"ok 10 {self.was_on}"
        elif cmd == "cat /media/storage1/GRLIFE/AIRDROP/LASTCH.TXT":
            reply = self.last
        elif cmd.startswith(AIR + "up "):
            assert cmd in (AIR + "up 'GR IV' 149", AIR + "up 'GR IV' 44")
            self.up.append(int(cmd.split()[-1]))
            reply = "ok"
        elif cmd == "cat /tmp/grl_a/st":
            reply = ("P=fail C=21" if self.failed else self.phase) if self.up else "P=ready"
        elif cmd == "cat /tmp/grl_a/st /tmp/grl_a/ct /tmp/grl_a/ls":
            if self.poll_failures:
                self.poll_failures -= 1
                return 0
            reply = self.phase + "\n#7\n" + self.peers
        elif cmd.startswith("cd /tmp/grl_a &&"):
            assert ">>up.out" in cmd
            reply = "ok"
        elif cmd.startswith("cd /tmp/grl_a;"):
            assert f"storage{self.medium}\\/DCIM\\/103/" in cmd and f"$3~/{self.photo:04d}$/" in cmd, cmd
            reply = str(self.row)
        elif cmd.startswith(AIR + "photo "):
            index, kind = map(int, cmd.split()[-2:])
            assert index == self.row - 1
            fmt = 'JRB'[kind] if self.kind == 'B' else self.kind
            reply = f"ok 7 {index} 4096 {fmt} R001{self.photo:04d}.{'DNG' if fmt == 'R' else 'JPG'}"
        else:
            assert cmd in (AIR + "cancel", AIR + "down") or cmd.startswith(AIR + "send "), cmd
            reply = "ok"
        data = (reply + "\n").encode()
        self.put(RESPONSE, len(data))
        self.mu.mem_write(RESPONSE + 12, data + b"\0")
        self.put(self.arg(2), RESPONSE + 12)
        return 1

    def resume(self):
        while True:
            self.mu.context_restore(self.context)
            self.mu.emu_start(self.mu.reg_read(UC_ARM_REG_PC), 0x100, count=500000)
            self.context = self.mu.context_save()
            if not self.run_radio:
                return
            # Execute the actual radio task with its own stack while the worker sleeps.
            self.switching, self.run_radio = True, False
            self.mu.reg_write(UC_ARM_REG_SP, 0x600a0000)
            self.mu.reg_write(UC_ARM_REG_R0, self.state)
            self.mu.reg_write(UC_ARM_REG_R1, self.state)
            self.mu.emu_start(self.radio, 0x100, count=50000)
            assert self.radio is None
            self.switching = False

    def step(self):
        self.resume()
        assert self.done or self.u32(self.state + 12) == 4, self.history[-5:]
        self.tick(100)
        return self.screen()

    def search(self, *keys):
        self.start(*keys)
        return self.step()

    def close(self):
        self.press(BACK)
        assert "正在恢复无线连接  0%" in self.screen()
        assert "已退出隔空投送" in self.step()
        assert self.done
        self.tick(1000)
        assert not self.screen()


def main():
    image = Image(sys.argv[1])
    card = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in Path(sys.argv[2]).iterdir()
            if p.suffix in (".SH", ".BIN")}
    for model in range(3):
        e = Emu(image, model)
        e.call(0x531B5878, (0x70000000,))
        menu = 0x70000230
        assert 0x02000240 not in [e.u32(menu + 0x1BC + 4 * i) for i in range(e.byte(menu + 0x8B))]
        cam = Camera(image, card, model)
        if model != 1:
            cam.press(OK)
            assert [c[2] for c in cam.calls if c[0] == 'trigger'] == [50, 53]
            cam.key(OK)
            cam.tick(900)
            assert not cam.screen()
    for screen, kind in [(0x04000004, 0), (0x04000002, 0), (0x02000001, 0), (SINGLE, 6)]:
        cam = Camera(image, card)
        cam.put(QUEUE, screen)
        cam.put(FILE + 16, kind << 16 | 42)
        cam.key(OK)
        cam.tick(900)
        assert not cam.screen() and not cam.worker
    cam = Camera(image, card)
    cam.press(FN)
    assert any(c[0] == "trigger" and c[2] == 24 for c in cam.calls)
    assert not cam.worker
    cam.setup()
    cam.press(LEFT)
    cam.press(DOWN)
    cam.press(LEFT)
    assert cam.screen()[1:3] == ['格式  < JPG+RAW >', '信道  < 44 >']
    cam.press(BACK)
    assert not cam.screen() and not cam.worker

    cam = Camera(image, card)
    cam.put(FILE, 0)
    cam.setup()
    cam.press(OK)
    assert '照片保存中' in cam.screen() and not cam.worker
    cam.put(FILE, 1)
    cam.tick(100)
    assert cam.worker

    cam = Camera(image, card)
    assert cam.search() == ["设备列表", "手机", "Mac", "Fn 重新搜索", "JPG", "设置", "发送"]
    assert cam.xy[0] == (10, 0) and cam.up == [149]
    assert not any("photo " in c or "send " in c for c in cam.history)
    cam.press(DOWN)
    cam.peers = "mac-2|Mac\nabc|其他设备\n"
    cam.step()
    cam.press(OK)
    assert "正在连接设备" in cam.step() and cam.history[-1] == AIR + "send mac-2 4 0"
    cam.phase = "P=send S=1048576 T=4194304 R=0"
    assert "正在发送  25%" in cam.step()
    assert (0, 476, 180, 4, 9) in cam.rects
    assert any(r[2:] == (4, 58, 9) for r in cam.rects)
    assert not any(r[2] > 4 and r[3:] == (58, 9) for r in cam.rects)
    for _ in range(6):
        cam.tick(110000)
    assert "正在发送  25%" in cam.screen()
    cam.phase = "P=search R=1"
    assert "发送成功" in cam.step() and not cam.done
    assert any(r[2] > 4 and r[3:] == (58, 9) for r in cam.rects)
    cam.tick(1000)
    assert "发送" in cam.screen() and "发送成功" not in cam.step()
    cam.press(RIGHT)
    assert [c[2] for c in cam.calls if c[0] == 'trigger'][-2:] == [35, 37]
    cam.photo, cam.row = 43, 3
    cam.put(FILE + 16, cam.photo)
    cam.tick(100)
    cam.press(OK)
    assert "正在连接设备" in cam.step() and cam.history[-1] == AIR + "send mac-2 2 0"
    cam.phase = "P=search R=2"
    assert cam.step()[-3:] == ["对方已拒绝", "Fn 重搜", "重发"]
    cam.tick(3100)
    assert "对方已拒绝" not in cam.step() and "重发" in cam.screen()
    cam.press(OK)
    assert "正在连接设备" in cam.step() and cam.history[-1] == AIR + "send mac-2 2 0"
    cam.phase = "P=wait R=0"
    cam.press(BACK)
    cam.step()
    assert cam.history[-1] == AIR + "cancel"
    cam.phase = "P=search R=5"
    assert "已取消" in cam.step()
    assert cam.up == [149] and sum("sha256sum " in c for c in cam.history) == 6
    cam.close()
    assert cam.history[-3:] == [AIR + "down", "off", "on"]

    # Fn restarts discovery on the current channel, including when there are
    # no peers or the selected peer disappeared. No automatic photo resend.
    cam = Camera(image, card)
    cam.search(DOWN, LEFT)
    cam.press(OK)
    assert "正在连接设备" in cam.step()
    for phase, label in [('connect', '正在连接设备'), ('pack', '正在打包照片'), ('wait', '等待对方接受')]:
        cam.phase = f"P={phase} R=0"
        cam.press(FN)
        assert label in cam.step() and cam.up == [44]
    cam.phase = "P=search R=9"
    assert cam.step()[-3:] == ["无法连接设备", "Fn 重搜", "重发"]
    cam.press(FN)
    assert "正在重新搜索" in cam.screen()[0] and "手机" not in cam.screen()
    cam.peers = ""
    cam.poll_failures = 1
    assert "Fn 重搜" in cam.step() and cam.up == [44, 44]
    cam.press(FN)
    cam.peers = "mac-3|新设备\n"
    assert "新设备" in cam.step() and cam.up == [44, 44, 44]
    assert cam.history.count("on") == 1 and sum("sha256sum " in c for c in cam.history) == 6
    assert sum(c.startswith(AIR + "send ") for c in cam.history) == 1
    assert not any(c[0] == "trigger" and c[2] == 24 for c in cam.calls)
    for code, label in [(4, "对方未响应"), (3, "发送失败"), (10, "传输中断"), (11, "照片打包失败")]:
        cam.press(OK)
        assert "正在连接设备" in cam.step() and cam.history[-1] == AIR + "send mac-3 4 0"
        cam.phase = f"P=search R={code}"
        assert label in cam.step()
        assert ("重发" in cam.screen()) == (code in (3, 4))
    cam.close()

    cam = Camera(image, card)
    cam.search()
    cam.press(FN)
    cam.close()
    assert cam.history[-3:] == [AIR + "down", "off", "on"]

    cam = Camera(image, card)
    cam.last = "44"
    cam.peers = ""
    assert "正在搜索设备" in cam.search() and cam.up == [44]
    cam.tick(11899)
    assert "正在搜索设备" in cam.screen()
    cam.tick(1)
    assert "正在切换信道" in cam.screen()[0]
    cam.step()
    assert cam.up == [44, 149]
    cam.press(DISP)
    assert "投送设置" in cam.screen()
    cam.press(DOWN)
    cam.press(LEFT)
    cam.press(OK)
    cam.step()
    cam.tick(15000)
    cam.step()
    assert cam.up == [44, 149, 44] and cam.history.count("on") == 1
    cam.close()

    cam = Camera(image, card)
    cam.last = "44"
    cam.was_on = 0
    cam.storage(0)
    cam.kind = 'R'
    assert "RAW" in cam.search(RIGHT, DOWN, RIGHT)
    assert cam.up == [149]
    cam.press(OK)
    cam.step()
    assert cam.history[-1] == AIR + "send 02:11:22:33:44:55 4 1"
    cam.phase = "P=search R=1"
    cam.step()
    cam.press(DISP)
    cam.press(RIGHT)
    cam.press(OK)
    cam.press(OK)
    assert "当前照片无所选格式" in cam.step()
    assert cam.up == [149]
    cam.close()
    assert cam.history[-2:] == [AIR + "down", "off"]

    cam = Camera(image, card)
    cam.search()
    cam.peers = "mac-2|Mac\n"
    cam.press(OK)
    assert "设备已离线" in cam.step()
    assert not any(r[3:] == (58, 9) for r in cam.rects)
    cam.press(OK)
    cam.step()
    cam.press(UP)
    cam.row = 0
    cam.press(OK)
    assert "无法读取当前照片" in cam.step()
    assert not any(c.startswith(AIR + "send") for c in cam.history)
    cam.close()

    cam = Camera(image, card)
    cam.peers = ""
    cam.check_failures = 2
    cam.radio_delay = 3
    cam.poll_failures = 4
    assert "正在搜索设备" in cam.search(DOWN, LEFT)
    assert cam.history[:3] == [cam.history[0]] * 3 and cam.radio_polls == 5
    cam.activity.clear()
    for _ in range(5):
        cam.tick(119000)
    assert cam.activity == [0x20, 0x28] * 5
    cam.tick(4899)
    assert "正在搜索设备" in cam.screen()
    cam.tick(1)
    assert "正在恢复无线连接" in cam.screen()[0]
    cam.step()
    assert cam.history[-3:] == [AIR + "down", "off", "on"]
    snapshots = [c for c in cam.history if ">>up.out" in c]
    assert len([c for c in snapshots if "rx_packets tx_packets" in c]) == 2
    for marker in ("found.raw", "adv.out", "iw dev", "priv mlan0 netmon", "rssi", "dmesg"):
        assert any(marker in cmd for cmd in snapshots), marker
    cam = Camera(image, card)
    cam.check_failures = 5
    cam.start()
    assert "请检查存储卡上的投送文件" in cam.step() and len(cam.history) == 5
    cam = Camera(image, card)
    cam.poll_failures = 5
    assert "连接中断" in cam.search()
    cam = Camera(image, card)
    cam.was_on = 0
    cam.radio_delay = 20
    assert "无线恢复失败，请重启相机" in cam.search()
    assert cam.radio_polls == 20 and not cam.up
    assert cam.history[-1] == AIR + "down"
    cam.press(BACK)
    cam.press(OK)
    assert not cam.screen()
    cam = Camera(image, card)
    cam.failed = True
    assert "无线固件异常 21" in cam.search()
    assert cam.history[-3:] == [AIR + "down", "off", "on"]
    cam = Camera(image, card)
    cam.tampered = True
    cam.start()
    assert "请检查存储卡上的投送文件" in cam.step() and len(cam.history) == 1
    cam = Camera(image, card)
    cam.search()
    cam.call(0x53191154, (PAGE,))
    assert not cam.screen()
    cam.step()
    assert cam.done and AIR + 'down' in cam.history
    print("AirDrop: settings, 149/44, navigation, transfer, retry and recovery passed")


if __name__ == "__main__":
    main()
