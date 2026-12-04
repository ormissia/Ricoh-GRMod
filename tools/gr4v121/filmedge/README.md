# GR IV HDF 1.21 机内胶片片边

在 Mac 的「选择胶卷」里，将鼠标移到胶卷上或用 Tab 聚焦，即可查看该款的 135 样图，以及它支持的 120 样图。勾选胶卷并排好顺序，构建固件后，在相机的「片边」菜单中选择「画幅」和「胶卷」。在胶卷列表中移动光标即可预览当前规格的上下片边。按 OK 应用，直接返回则保留原选择。「关闭」点一次生效。两种规格各自记住上次选择，120 列表只显示有 120 片边的胶卷。

普通单拍的 SDR JPEG 支持 L、M、S 和 XS。28、35 和 50 mm 均使用本张照片实际输出的尺寸。相机先用裁切后的实际照片高度计算上下单边的像素数，135 乘以 5.5/24，120 乘以 2.5/56，取整到最接近的偶数。135 再用这个已取整的单边高度乘以 0.85/5.5，取整到最近的偶数作为左右边宽。120 直接用上下单边高度作为左右边宽。上下的胶片印记延伸至四角，照片左右两侧沿用上下片边的底色和颗粒。135 的边字按 1–36 循环，120 按 1–99 循环，两种规格分别计数。

绘制发生在原厂 JPEG 编码前。中央照片的亮度和色度直接复制到新画布，带边画面同时用于 720×480 的回放预览和 160×120 的缩略图。原厂编码器一次处理这张照片，保存和回放使用对应的成片尺寸。

## 重建资源

App 构建直接读取仓库中的胶卷资源和机内模块。更新 SpektraLab 片边时，在 macOS 上从仓库根目录运行以下命令。导出器用 Swift 编译 SpektraLab 的胶卷定义，将各格的矢量轮廓和印字位置写入资源库，再用机内同款绘制代码生成菜单样张。固件只打包所选胶卷用到的样张。

```sh
python3 tools/gr4v121/filmedge/build_stocks.py /tmp/grmod-film-stocks --spektralab ../SpektraLab
```

修改机内 C 代码后，用 Zig 0.15.2 和装有 pyelftools 的 Python 重建对应模块。图像模块的构建脚本会获取并校验 FreeType 2.15.0。下面的命令同时用 Portra 400 的两种胶卷资源检查边宽、中央像素和行距。

```sh
python3 tools/gr4v121/filmedge/camera/build_asset.py /tmp/grmod-film-build \
  --check-pages /tmp/grmod-film-stocks/kodak_portra_400.g135 /tmp/grmod-film-stocks/kodak_portra_400.g120
python3 tools/gr4v121/filmedge/camera/build_menu.py
```

## 常规回归

核心用例覆盖固件导出、胶卷顺序、画幅筛选和拍摄回放入口。要包含 GR IV HDF 1.21 的固件用例，将 `GRMOD_GR4_121_FIRMWARE` 指向本地原厂文件。

```sh
npm -w core test -- test/film-edge-135.test.ts
```

检查导出固件中的机内行为时，`camera/menu_check.py` 接受 RTOS 和导出的 `profiles.json`，可用 `--stock` 依次指定所选胶卷，并用 `--iconbin` 读取光标移动后显示的图像。`camera/capture_recipe_check.py` 接受同一份 RTOS，核对原厂 JPEG 和保存步骤是否使用同一张照片，以及 28、35、50 mm 各尺寸档的 JPEG 缓冲是否包含片边。
