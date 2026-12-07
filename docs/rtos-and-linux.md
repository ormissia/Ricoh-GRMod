# RTOS 侧与 Linux 侧：一台相机里的两个世界

本文只回答一个问题：GR Mod 改的代码跑在 RTOS 侧，它和固件里那个 Linux 侧是什么关系。

标注约定：**【事实】** 指能从本仓库代码/断言直接读出来的；**【推断】** 指仓库没有明说、按嵌入式相机的通行做法推出来的。

---

## 1. 一张总图

```mermaid
flowchart TB
  subgraph HOST["Linux 侧 —— 固件的 LINUX + INITFS 段"]
    direction TB
    L1["Linux 内核 + init 根文件系统"]
    L2["网络 / 存储 / USB / 应用层<br>【推断】"]
    L1 --> L2
  end

  subgraph RT["RTOS 侧 —— 固件的 RTOS 段，基址 0x53000000<br>（GR Mod 唯一改动的区域）"]
    direction TB
    R1["SMP T-Kernel 内核<br>tk_cre_tsk / tk_sig_sem / svc #6"]
    R2["C++ 封装层<br>Task.cpp · Semaphore.cpp · ImageBufferAllocator"]
    R3["界面 · 菜单 · 设置记录 · AF / AE / 测光"]
    R4["成像管线 · 显影 · JPEG 编码 · RAW · 回放"]
    R5["GR Mod 追加区（镜像末尾）<br>你的汇编 / C 模块 / 数据 / 记录尾巴"]
    R1 --> R2
    R2 --> R3
    R2 --> R4
    R2 --> R5
  end

  subgraph MCU["独立微控制器"]
    S1["SRIC：防抖单元固件"]
    S2["M0 协核"]
  end

  HOST <-->|"共享内存 / 中断 / IPC【推断】"| RT
  RT <-->|"状态字段 · 单元协议"| MCU
```

要点:

- **【事实】同一份固件镜像里同时有 `RTOS` 和 `LINUX` + `INITFS` 两段** —— 段名来自镜像自己的段表，解析在 `core/src/fw/container.ts:198` 的 `sectionsOf()`，断言在 `core/test/fw.test.ts:217`。
- **【事实】RTOS 侧是 TRON 系的 SMP T-Kernel**：`core/src/fw/gr4v120/aspect/handnight.ts:105-121` 列出了 `tk_cre_tsk`、`tk_sta_tsk`、`tk_exd_tsk`、`tk_cre_sem`、`tk_sig_sem`、`tk_wai_sem`、`tk_del_sem` 的 SVC stub 和函数码；`tasks/…/mfmod.c` 里还有 `attribute 0x00021003, processor mask 7`，即至少 3 个核参与。
- **【事实】GR Mod 的每一次改动都落在 RTOS 段**：基址 `0x53000000`、长度 `0x13d2ac0`、RAM 起于 `0x55000000`，追加区上限 `0x55000000`（`core/src/fw/aspect/build.ts:61`）。
- **【推断】Linux 侧承担网络 / 存储 / USB / 应用层这类"不实时"的活**。仓库没有任何一处代码或注释描述过那一段的内容。

---

## 2. 固件镜像是怎么摆的

```mermaid
flowchart LR
  B1["BOOTPARA / DRAMPARA / PARTPARA"] --> B2["M0"] --> B3["BOOT"] --> B4["RTOS"] --> B5["LINUX"] --> B6["INITFS"] --> B7["SRIC"] --> B8["CPU"] --> B9["SHELLCMD"] --> B10["ICONBIN"] --> B11["RES"]
  B4 -. "GR Mod 只写这里" .-> X["追加区：你的代码 · 数据 · GRMODAR3 记录 · 求和补偿字"]
```

| 段 | 是什么 | 与 GR Mod 的关系 |
| --- | --- | --- |
| `BOOT*` / `*PARA` | 启动参数、DRAM 参数、分区表 | 只读，永不碰 |
| `M0` / `CPU` / `SHELLCMD` | 协核、图像处理核、命令表 | 只读 |
| `RTOS` | SMP T-Kernel + 相机应用，基址 `0x53000000` | **全部改动在这里** |
| `LINUX` / `INITFS` | Linux 内核 + init 根文件系统 | 只读，永不碰 |
| `SRIC` | 防抖单元微控制器程序 | 只通过状态字段间接影响（`moviesr.ts`） |
| `ICONBIN` | 图标资源，独立分区 | 可以追加图标（追加区一起增长） |
| `RES` | `A:\` / `B:\` 资源文件（字体、关机图…） | 可以插入关机图记录 |

【事实】段落顺序见 `core/test/fw.test.ts:217`；`ICONBIN` 排在 `BOOT`、`RTOS`、`LINUX` 之后这一点在 `core/src/fw/gr3x/research-package.ts:60-66` 的注释里被用来解释"为什么必须提前拦下超大的 ICONBIN"。

【事实】刷写是逐段进行、逐段对照分区校验的（`0x5362c88c`），所以两段在存储上是**并列的邻居**，不是"一个跑在另一个里"。

---

## 3. 你的代码是怎么"进去"的

重点：**你不是把程序安装进 RTOS，而是把镜像末尾加长，再把原厂某一条指令改成跳过去。** 没有进程、没有加载器、没有动态链接。

```mermaid
flowchart TD
  A["原厂 RTOS 段<br>0x53000000 .. 0x543D2AC0"] --> B["追加区起点 0x543D2AC0"]
  B --> C["你的汇编 / C 模块<br>base64 存在 *-code.ts 里"]
  C --> D["数据表 · context · 图标 · 文本"]
  D --> E["GRMODAR3 记录 + u32 求和补偿字<br>保证整段 payload 的 LE32 字和仍为 0"]
  A -.->|"patch.setWord: b 0x543D…"| F["被改写的原厂指令"]
  F --> C
  C -->|"执行完 b 回原厂下一条"| G["原厂代码继续"]
  C -->|"或走另一条原厂分支"| H["原厂分支"]
```

- 改写点：`core/src/fw/aspect/build.ts` 的 `Patch.append()`（`:287`，按 `0x53000000 + 当前长度` 落位）、`Program.hook()`（`:596`）、`Program.target()`（`:604`，被覆盖指令的蹦床）。
- 每处改写前都有 `expectWord` 断言，写完记录进 `patch.words`，最后 `selfCheck` 逐字节验证"所有改动都落在声明的范围里"。
- 机器码是开发机上一次编译好、以 base64 提交进仓库的：运行时不需要编译器，所以手机和浏览器也能生成固件（`tools/halation/gen.py`、`tools/gr4v121/aspect/gen_native.py`、`tools/gr4v121/filmedge/camera/build_asset.py`）。

---

## 4. 两个世界的边界：能做什么、不能做什么

| | RTOS 侧（你在这里） | Linux 侧 |
| --- | --- | --- |
| 运行形态 | 单一地址空间、静态链接、函数地址编译期固定 | 有 MMU、进程、动态库【推断】 |
| 你能调用什么 | 自己的代码 + 通过地址调原厂函数 + T-Kernel 的 `tk_*` SVC | 仓库里没有任何接口可达 |
| 标准库 | 没有（`-ffreestanding -nostdlib`） | 有 libc【推断】 |
| 内存 | 自己向相机要：`ImageBufferAllocator`、`sbrk` 区、RAM 字 | 内核管理【推断】 |
| 多线程 | 可用，且已经用过（Handheld Night 把合并拆到 3 个核） | —— |
| 改动的后果 | 改错直接让相机挂死，只能重新刷官方固件 | 不可达，改不到 |
| 升级方式 | 整段替换 + 分区校验 | 同左 |

这四条是同一件事的四个面：**因为跑在 RTOS 侧，所以没有 libc、没有进程隔离、地址必须写死、一切靠 hook 和追加区。**

---

## 5. 一句话总结

镜像里并排放着两套系统：Linux 负责"外围"，T-Kernel 的 RTOS 负责"相机本身"。GR Mod 的做法是不去理解、不去触碰 Linux 那段，只在 RTOS 段的末尾长出自己的一段代码，再把原厂指令改成跳过去——所以你的代码和 Linux 侧是**同一台机器上的邻居，不是上下级，也没有调用关系**。
