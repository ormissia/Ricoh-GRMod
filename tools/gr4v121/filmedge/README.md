# GR IV HDF 1.21 机内边框

相机「拍摄辅助 → 边框」一行左侧显示带编号的 135 暗盒或 120 卷轴，右侧显示已确认的胶卷封面。关闭边框后，右侧变为 OFF 图标。进入「边框」后可选「关闭」「135」「120」。每个画幅只列出有对应边框的胶卷，顺序沿用 Mac 的选择。如果所选胶卷都只有 135 边框，相机只显示「关闭」和「135」。

在 Mac 的「选择胶卷」里，将鼠标移到胶卷上或用 Tab 聚焦，即可查看该款支持的画幅样图。固件导出时生成机内预览。在相机的 135 或 120 列表中移动光标，左上显示胶卷封面，右上显示该画幅的上、下边框。120 优先使用专用封面，缺图时使用同款 135 封面，两种都缺时显示 120 卷轴图标。按 OK 同时应用画幅和胶卷，直接返回会保留拍摄时的设置。「关闭」按一次即生效。再次进入任一画幅时，光标会定位到该画幅上次确认的胶卷。

普通单拍 JPEG 和带 HDR 增益图的单拍 JPEG 均支持 L、M、S 和 XS。28、35 和 50 mm 均使用本张照片实际输出的尺寸。相机先用裁切后的实际照片高度计算上下单边的像素数，135 乘以 5.5/24，120 乘以 2.5/56，取整到最接近的偶数。135 再用这个已取整的单边高度乘以 0.85/5.5，取整到最近的偶数作为左右边宽。120 直接用上下单边高度作为左右边宽。上下的胶片印记延伸至四角，照片左右两侧沿用上下边框的底色和颗粒。135 的边字按 1–36 循环，120 按 1–99 循环，两种规格分别计数。

边框在原厂 JPEG 编码前绘制。相机把裁好的照片复制到画布中央，从整张画布生成 720×480 回放预览和 160×120 缩略图，主图只编码一次。打开 HDR 后，相机在 Pipe1 显影前对同一张照片的 14 位 Bayer 数据采样，再与成片中的照片区域对齐。中间调用于对齐曝光，超过漫反射白的高光按 RAW 亮度生成增益，每 4×4 个成片像素对应一个增益样本。边框、齿孔和边字固定为 1×。影像控制中的 HLG 使用独立的原生 HLG 流程。

在「自定义设定 → ADJ 模式设定」中给一个槽位分配「边框」。拍摄时拨到该槽位会显示当前胶卷或「关闭」，按 OK 打开同一个边框菜单。保存到 USER 模式 BOX 后，画幅、边框开关和两个画幅各自选过的胶卷都会随配置恢复。边字计数按画幅连续累加。

画幅分组和排序由 `core/src/fw/gr4v121/aspect/filmedge-selection.ts` 的 `filmEdgeLists` 决定。`core/src/fw/gr4v120/aspect/filmedge-menu.ts` 用同一组列表生成拍摄辅助和 ADJ 共用的菜单。`camera/menu.c` 处理机内光标、预览和确认，并在确认时写入 USER 配置。

## 重建资源

App 构建直接读取仓库中的胶卷资源和机内模块。更新 SpektraLab 边框或胶卷封面时，在 macOS 上使用装有 Pillow 的 Python，从仓库根目录运行以下命令。导出器用 Swift 编译 SpektraLab 的胶卷定义，将各格的矢量轮廓和印字位置写入资源库，再用机内同款绘制代码生成菜单样张。`ui/src/assets/film-covers/camera/<胶卷ID>.<画幅>.jpg` 存放分画幅的机内封面。135 也可使用上一级目录中的同款封面。固件只打包所选胶卷在对应画幅下用到的预览图。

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

检查导出固件中的机内行为时，`camera/menu_check.py` 接受 RTOS 和导出的 `profiles.json`，可用 `--stock` 依次指定所选胶卷，并用 `--iconbin` 读取光标移动后显示的图像。`camera/capture_recipe_check.py` 接受同一份 RTOS，核对原厂 JPEG 和保存步骤是否使用同一张照片，以及 28、35、50 mm 各尺寸档的 JPEG 缓冲是否包含边框。
