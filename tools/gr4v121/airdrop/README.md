# GR IV HDF 1.21 隔空投送实验版

只在 GR Mod 加载原厂 1.21 固件时提供。相机复用回放 Fn 的列表、文字绘制和按键图标。无线驱动和部分辅助程序来自用户本机的 GRLife Pro 2.24.0 GR IV HDF 包。发送端使用本项目重新编译的 Owly 和配套脚本。原包的同名文件与这版固件不匹配。

## 写卡和使用

1. 用个人内置版开启「隔空投送」，从原厂固件重新生成并选择「写入存储卡」。App 在写入固件前核验并写入 `GRLIFE/AIRDROP` 下的 7 个配套文件。相同文件跳过，内容不同的同名文件移到 `GRMOD/parked-时间戳/GRLIFE/AIRDROP`。自定义目录导出或未内置资源的构建需另行复制本版配套目录。
2. 单张回放短按 OK。上下选择格式或信道，左右切换 JPG、RAW、JPG+RAW，或自动、149、44。MENU 放弃设置。按 OK 确认后才检查卡和初始化无线，原有无线连接会中断。自动模式优先用上次成功的信道，首次用 149。连续 12 秒没有接收设备就切换到另一个信道。手动模式固定在所选信道。
3. 让接收设备处于可发现状态。上下选设备，左右翻片，按 OK 发送当前照片。发送前按存储位置、目录号和文件号重新定位，不唯一或不支持所选格式时停止。搜索中、设备列表或发送结束后短按 Fn 清空旧列表，在当前信道重新搜索。保留照片索引、格式和蓝牙广播，不重复检查存储卡。自动模式仍会在无设备时切换信道。DISP 返回设置，只改格式时沿用当前连接。
4. 连接、打包、等待接受或传输时按 MENU 取消本次发送，取消完成后可按 Fn 重搜。发送成功提示 1 秒，设备列表保留。对方拒绝、未响应或连接失败时，原设备仍在列表就可按 OK 重发，提示消失后仍可重发。换片或换设备会清除重发标记。接收设备离线后用上下键重新选择。
5. 初始化、搜索或连续选片时按 MENU 退出。等待停止搜索、结束广播并恢复原无线开关状态，再关机或取卡。初始化中的异步命令需要先结束。空闲约 10 分钟后自动退出，传送中不计时。恢复失败时按 OK 确认并重启相机。

## 进度与诊断

- 初始化和恢复按已完成的步骤更新百分比，发送按已提交的字节数更新。等待确认时保留设备列表。发送完毕以接收端的回复为准。
- 发送时从当前照片提取预览，生成长边不超过 540 像素的 JPEG 2000，放入邀请的 `FileIcon`。无法获取预览时继续发送原文件。临时预览存放在相机内存里。仅发 JPG 时采用无压缩级别的 DVZip 或 gzip，含 RAW 时保留快速压缩。
- 查看 `GRLIFE/AIRDROP/AIRLOG.TXT`。邀请前建立连接失败时自动重连一次，记录 `camera reconnect`。邀请写出后记录 `camera invited ask=… FileIcon=…`，两个数字分别为请求和附图字节数，附图为 0 表示无缩略图。该记录不能确认接收端是否展示预览。只有接收端接受后上传的文件字节才计入发送进度。日志可能包含文件名和设备信息。`LASTCH.TXT` 只在投送成功时更新。
- 发送结果 `R=4` 表示邀请后未收到回复，`R=9` 表示无法连接，`R=10` 表示接受后传输中断，`R=11` 表示打包失败。邀请写出后不会自动重发。
- 无线错误码 11 表示文件缺失，21 表示无线固件异常，22 表示无线接口异常，23 表示 AWDL 启动失败。文件校验无响应时最多尝试 5 次，摘要不匹配立即停止。
- `CH=` 记录请求的信道。`driver netmon readback` 记录驱动与 iw 查询结果。`rtap` 计数、`STATS`、`peer RSSI` 和 `WLAN kernel` 用于排查发现问题。对比信道时固定手动信道、接收设备、距离和可发现设置，每次退出后另存日志。

## 个人构建

原包要求不再分发。请勿上传内置版、构建目录或原始资源。仅使用可信的包。准备 Zig 0.15.2、pyelftools、Rust 及 armv7-unknown-linux-musleabihf 目标。在仓库根目录执行，变量 AIRDROP_DIR 指向原版 2.24.0 的 SD/GRLIFE/AIRDROP。

```sh
work="$(mktemp -d)"
bash tools/gr4v121/airdrop/companion.sh "$AIRDROP_DIR" "$work/build"
export GRMOD_AIRDROP_DIR="$work/build/AIRDROP"
npm run build
(cd shell && ./build.sh mac)
```

构建脚本按固定提交编译 Owly，更新相机和 App 的配套摘要，再生成 ARM 控制器。只改控制器时可直接运行 `python3 tools/gr4v121/airdrop/build.py`。构建 App 时若不指定 GRMOD_AIRDROP_DIR 就不内置资源。

## 离线验证

需要 Unicorn、Capstone、原厂 1.21 固件和上一步生成的 7 个文件。

```sh
npm run typecheck
npm -w core test -- test/airdrop.test.ts
npm -w ui test -- test/inspect.test.mjs test/card-preflight.test.mjs
node_modules/.bin/vite-node tools/testfw/build.ts "$GRMOD_GR4_121_FIRMWARE" "$work/cam.bin" '{"airDrop":true}'
python3 tools/gr4v121/airdrop/check.py "$work/cam.bin.rtos" "$GRMOD_AIRDROP_DIR"
```

模拟器运行生成的 ARM 控制器、原厂回放按键翻译、列表布局和定时器。无线操作、Linux 命令、实际绘制及接收端行为为模拟。仍需在真机验证按键和回放重绘、无线恢复、传输速率及 iPhone 提示。
