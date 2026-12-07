# GR IV HDF 1.21 机内边框

相机「拍摄辅助 → 边框」提供「关闭」「135」「120」「GR」。135 和 120 只列出已打包且有对应边框的胶卷，顺序沿用 App 的选择。未打包胶卷时，菜单提供「关闭」和「GR」。菜单左侧显示当前类别图标，右侧显示已确认的胶卷封面、GR 样式缩略图或 OFF 图标。

App「附加功能 → 边框」用同样的分组浏览预览。135 和 120 共用一份胶卷顺序，GR 的八款随边框功能一起导出。在相机的 135 或 120 列表中移动光标，左上显示胶卷封面，右上显示该画幅的上、下边框。120 优先使用专用封面，缺图时使用同款 135 封面，两种都缺时显示 120 卷轴图标。按 OK 同时应用画幅和胶卷，直接返回会保留拍摄时的设置。「关闭」按一次即生效。再次进入任一画幅时，光标会定位到该画幅上次确认的胶卷。

普通单拍 JPEG 和带 HDR 增益图的单拍 JPEG 均支持 L、M、S 和 XS。28、35 和 50 mm 均使用本张照片实际输出的尺寸。相机先用裁切后的实际照片高度计算上下单边的像素数，135 乘以 5.5/24，120 乘以 2.5/56，取整到最接近的偶数。135 再用这个已取整的单边高度乘以 0.85/5.5，取整到最近的偶数作为左右边宽。120 直接用上下单边高度作为左右边宽。上下的胶片印记延伸至四角，照片左右两侧沿用上下边框的底色和颗粒。135 的边字按 1–36 循环，120 按 1–99 循环，两种规格分别计数。

「GR」提供左侧铭牌、居中铭牌、白框字标、底栏字标、字标与曝光、曝光叠印、深灰铜字及节日叠印八款。每款在机内预览旁及 App 菜单中有独立图标。边距、字标、字高和间距按裁切后照片的短边计算，按照片的 EXIF 方向布局。两款曝光样式使用本次拍摄的光圈、快门和 ISO。GR 样式不参与胶卷计数。

所有边框都在原厂 JPEG 编码前绘制。相机从完整画布生成 720×480 回放预览和 160×120 缩略图，主图只编码一次。打开 HDR 后，相机使用本张照片的 RAW 数据和画布中的实际照片位置生成增益图。画面外的边框及画内的叠印区域保持 1×。影像控制中的 HLG 使用独立的原生 HLG 流程。

拍完按回放键时，完整的带框 JPEG 优先用于单张回放。这张仍在处理时，回放可先显示编码前缓存的 720×480 带框图，成片继续由原厂流程写卡。预览随拍摄序号认领，写卡后按介质、目录和文件编号接回同一张照片。退出回放或切换照片时，旧请求失效。

在「自定义设定 → ADJ 模式设定」中给一个槽位分配「边框」。拨到该槽位会显示当前胶卷、GR 样式或「关闭」，按 OK 打开同一个边框菜单。保存到 USER 模式 BOX 后，各类别上次确认的选项和边框开关随配置恢复。

画幅分组和排序由 `core/src/fw/gr4v121/aspect/filmedge-selection.ts` 的 `filmEdgeLists` 决定。`core/src/fw/gr4v120/aspect/filmedge-menu.ts` 用同一组列表生成拍摄辅助和 ADJ 共用的菜单。`camera/menu.c` 处理机内光标、预览和确认，并在确认时写入 USER 配置。

## 重建资源

App 构建直接读取仓库中的胶卷资源和机内模块。更新 SpektraLab 边框或胶卷封面时，在 macOS 上使用装有 Pillow 的 Python，从仓库根目录运行以下命令。导出器用 Swift 编译 SpektraLab 的胶卷定义，将各格的矢量轮廓和印字位置写入资源库，再用机内同款绘制代码生成菜单样张。`ui/src/assets/film-covers/camera/<胶卷ID>.<画幅>.jpg` 存放分画幅的机内封面。135 也可使用上一级目录中的同款封面。固件只打包所选胶卷在对应画幅下用到的预览图。

```sh
python3 tools/gr4v121/filmedge/build_stocks.py /tmp/grmod-film-stocks --spektralab ../SpektraLab
```

修改机内 C 代码后，用 Zig 0.15.2 和装有 pyelftools、Pillow 的 Python 重建对应模块。图像构建使用工作区 npm 依赖中的 Barlow Condensed，并校验 FreeType 2.15.0。加上 `--gr-previews` 时，同一套 GR 绘制代码会重建机内样式预览。

```sh
python3 tools/gr4v121/filmedge/camera/build_asset.py /tmp/grmod-film-build \
  --gr-previews \
  --check-pages /tmp/grmod-film-stocks/kodak_portra_400.g135 /tmp/grmod-film-stocks/kodak_portra_400.g120
python3 tools/gr4v121/filmedge/camera/build_menu.py
```

## 常规回归

核心用例覆盖固件导出、胶卷顺序、画幅筛选和拍摄回放入口。要包含 GR IV HDF 1.21 的固件用例，将 `GRMOD_GR4_121_FIRMWARE` 指向本地原厂文件。

```sh
npm -w core test -- test/film-edge-135.test.ts
```

检查导出固件中的机内行为时，`camera/menu_check.py` 接受 RTOS 和导出的 `profiles.json`。用 `--stock` 依次指定所选胶卷，纯 GR 导出用 `--gr-only`。用 `--iconbin` 读取光标移动后显示的图像。`camera/capture_recipe_check.py` 接受同一份 RTOS，核对原厂 JPEG 和保存步骤是否使用同一张照片，以及 28、35、50 mm 各尺寸档的 JPEG 缓冲是否包含边框。
