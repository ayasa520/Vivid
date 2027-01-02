# Vivid

[English](README.md) | 简体中文

<p align="center">
  <img src="producer/resources/io.github.ayasa520.Vivid.svg" alt="Vivid 缩略图" width="160">
</p>

Vivid 是 Wallpaper Engine 的 Linux 开源重实现。

Vivid 为场景壁纸提供内置着色器。其他共享资源可以从 Steam 库或[自定义资源目录](#场景资源)加载。

**本项目使用 VIBE CODING 开发。**

## 安装发行版

从 [GitHub Releases](https://github.com/ayasa520/Vivid/releases) 页面下载文件。
请使用 Release 附带的 Assets，不要下载 Actions 页面里的 artifact ZIP。Release Assets
已经解包，可以直接安装。

64 位 Intel/AMD 设备选择 `x86_64`，64 位 Arm 设备选择 `aarch64`。运行
`uname -m` 可以查看当前系统的架构。渲染端在 AppImage 和 Flatpak 中任选一个，
再根据桌面环境选择一个 consumer（桌面端）。

| 桌面环境 | Release 文件 |
| --- | --- |
| 渲染端和控制界面（AppImage） | `Vivid-<版本>-<架构>.AppImage` |
| 渲染端和控制界面（Flatpak） | `io.github.ayasa520.Vivid-<版本>-<架构>.flatpak` |
| GNOME Shell | `vivid-consumer-gnome-<版本>-<架构>.zip` |
| KDE Plasma | `vivid-consumer-kde-<版本>-<架构>.zip` |
| Hyprland、Sway、niri 及其他支持 layer-shell 的合成器 | `vivid-layer-shell-consumer-<版本>-<架构>` |
| Xfce、i3 和 Linux Mint（Cinnamon、MATE、Xfce）的 X11 会话 | `vivid-x11-consumer-<版本>-<架构>` |

下面以 `1.0.6` 的 x86_64 文件为例。请在下载文件所在的目录运行命令。

### AppImage 渲染端

两种安装包使用相同的显示套接字和控制端口，切换前请先退出正在运行的 Vivid。
给下载的文件添加执行权限并运行。

```sh
chmod +x ./Vivid-1.0.6-x86_64.AppImage
./Vivid-1.0.6-x86_64.AppImage
```

AppImage 使用宿主机的显卡驱动，配置默认保存在 `~/.config/vivid-producer`，
与 Flatpak 分开。

播放 MP4 文件和场景内嵌视频时，Vivid 会优先使用所选显卡上兼容的 NVDEC 或
VA-API 解码器。NVIDIA 硬解需要驱动提供 CUDA 和 `libnvcuvid.so.1`。
硬件不支持当前视频格式、缺少硬解插件，或 Jetson 只提供 V4L2 解码接口时，
Vivid 会尝试软件解码。渲染仍需设备支持 Vulkan 和 DMA-BUF。

### 壁纸切换动画

在“设置 → 通用设置 → 壁纸切换动画”中，可以选择淡入淡出、上下左右四个方向的滑动、圆形扩散、圆形收拢或斜向擦除。选择“随机”会在每次切换时随机挑选一种效果，选择“关闭”可直接切换。默认使用 600 毫秒的淡入淡出，可在“动画时长”中调整为 100 至 3000 毫秒。

点击缩略图可重播预览，桌面壁纸会保持不变。实际切换时，新壁纸的首帧就绪后才开始播放动画。复制模式下各显示器同步播放同一动画，每屏独立模式下只有更换壁纸的显示器会播放动画。

### 下载壁纸截图

在“选择显示器”中选中目标屏幕，点击“下载壁纸截图”。PNG 只包含壁纸当前的渲染画面，不含窗口、面板或鼠标指针。
暂停时可以下载停留的那一帧，切换动画期间可以截取过渡画面。复制模式下各屏共享主显示器的渲染分辨率。

Vivid 和本机控制界面运行时，脚本可以通过 HTTP 下载主显示器的壁纸。

```sh
curl --fail --silent --show-error http://127.0.0.1:8765/api/wallpaper/screenshot -o vivid-wallpaper.png
```

要指定显示器，给 curl 加上 `--get --data-urlencode 'displayKey=DP-1'`。实际的标识可从
`GET /api/state` 返回的 `control.payload.outputs[].displayKey` 读取。
接口仅支持本机访问。HTTP 404 表示显示器未连接，409 表示画面尚未就绪，429 表示另一张截图正在处理中。

### 单张壁纸设置

点击壁纸卡片上的齿轮，可以看到两个默认折叠的分组。

- “播放与显示”可以为当前显示器上的这张壁纸单独设置适配模式、静音、音量和支持的超分辨率选项。各项默认“跟随全局”。拖动音量滑块即可单独设定音量，重新勾选“跟随全局”即可恢复同步。
- “壁纸自带设置”包含壁纸作者提供的选项。

### 超分辨率

在“设置 → 回放”中，视频壁纸、场景视频纹理和场景图片各有独立的方案下拉框，默认均为“关闭”。选好方案后，下方会显示相应的配置项。也可以在壁纸属性面板中为当前显示器上的这张壁纸单独设置，选择“跟随全局”即可恢复默认设置。

| 方案 | 配置项 |
| --- | --- |
| [Anime4K](https://github.com/bloc97/Anime4K/blob/master/md/GLSL_Instructions_Advanced.md) | Mode A、Mode B、Mode C、Mode A+A、Mode B+B、Mode C+A，每种模式都可选 Fast 或 HQ。 |
| [ArtCNN](https://github.com/Artoriuz/ArtCNN) | C4F16、C4F16 DS、C4F32。 |
| [CuNNy2](https://github.com/funnyplanter/CuNNy/tree/906031b/pretrained) | veryfast-NVL、faster-NVL、fast-NVL、3x12-NVL、4x12-NVL、4x16-NVL、4x24-NVL、4x32-NVL、8x32-NVL。 |
| [CuNNy DS](https://github.com/funnyplanter/CuNNy/tree/906031b/mpv/ds) | faster-DS、fast-DS、2x12-DS、3x12-DS、4x12-DS、4x16-DS、4x24-DS、4x32-DS、8x32-DS。 |
| [FSR 1](https://gpuopen.com/fidelityfx-superresolution/) | EASU 或 EASU + RCAS。RCAS 可选 1.0、0.5 或 0.2 stops，数值越小，锐化越强。 |
| [NIS](https://github.com/NVIDIAGameWorks/NVIDIAImageScaling) | 锐度可选 0%、20%、50% 或 80%。 |

Anime4K 沿用官方 Fast 和 HQ 的着色器组合与放大条件。ArtCNN、CuNNy2 和 CuNNy DS 固定按 2 倍重建。CuNNy DS 在重建时对亮度通道降噪和锐化。FSR 1 和 NIS 在每个方向按 1 至 2 倍处理，剩余缩放和裁剪由渲染器完成。

视频壁纸开启超分后，模型直接读取原尺寸视频帧。对于固定 2 倍的模型，若可见区域的宽高都在原尺寸到 2 倍之间，Vivid 会用 Lanczos2 把重建结果缩到实际显示尺寸。尺寸刚好时直接输出。裁剪和留边仍由适配模式决定。

场景中的视频纹理和静态图片在图层绘制时根据实际大小采样。轻度缩小使用 Lanczos2，大幅缩小时优先使用多级纹理。视频只在收到新帧时重建。同一张静态图可以复用重建结果，完成后释放中间显存。

壁纸属性面板会分别显示视频和图片的实际处理方式。Vivid 分带计算并复用显存。显存不足时会尝试更窄的分带。若仍无法执行所选模型，受影响的纹理会保留原画，面板会显示原因。

场景图片增强为实验功能，仅处理可识别的正交图层主颜色贴图。带填充的贴图按有效画面尺寸判断放大比例。遮罩、文字、粒子和自定义着色器沿用原渲染路径。降低纹理分辨率时会停用图片增强。将“纹理分辨率”设为“高质量”可避免这种情况。

### Flatpak 渲染端

为当前用户安装 Flatpak bundle，然后从应用菜单或命令行启动 Vivid：

```sh
flatpak install --user ./io.github.ayasa520.Vivid-1.0.6-x86_64.flatpak
flatpak run io.github.ayasa520.Vivid
```

### GNOME Shell consumer

Release 中的 ZIP 可以直接交给 `gnome-extensions` 安装，支持 GNOME Shell 45 至
51：

```sh
gnome-extensions install --force ./vivid-consumer-gnome-1.0.6-x86_64.zip
gnome-extensions enable vivid-consumer-gnome@rikka.local
```

如果 GNOME Shell 没有加载刚安装的扩展，请注销后重新登录。

### KDE Plasma consumer

解压安装包，用 KPackage 安装，然后在“桌面和壁纸”设置中选择 **Vivid**：

```sh
vivid_kde_stage="$(mktemp -d)"
unzip ./vivid-consumer-kde-1.0.6-x86_64.zip -d "${vivid_kde_stage}"
kpackagetool6 --type Plasma/Wallpaper \
  --install "${vivid_kde_stage}/dev.rikka.vivid.consumer.kde"
```

更新已经安装的 KDE package 时，将 `--install` 换成 `--upgrade`。

### Layer-shell consumer

将可执行文件安装到当前用户的本地程序目录：

```sh
install -Dm755 ./vivid-layer-shell-consumer-1.0.6-x86_64 \
  "${HOME}/.local/bin/vivid-layer-shell-consumer"
```

先启动 producer，再运行 `vivid-layer-shell-consumer`。合成器的自启动配置见
[layer-shell consumer 指南](consumer/layer-shell/README.md)。

### X11 consumer

使用 X11 会话时，请下载同一版本的 X11 可执行文件和 producer。启动 producer 后，在下载目录执行以下命令。

```sh
install -Dm755 ./vivid-x11-consumer-*-"$(uname -m)" "$HOME/.local/bin/vivid-x11-consumer"
"$HOME/.local/bin/vivid-x11-consumer"
```

如果 Xfce 的桌面图标消失，请在“桌面设置 → 背景”中把图片样式设为“无”，颜色设为“纯色”。
更多说明和登录自启动示例见 [X11 consumer 指南](consumer/x11/README.md)。

## 壁纸库

启动渲染端时，如果没有配置任何壁纸来源，Vivid 会在默认浏览器中自动打开控制界面。
只要配置了来源，即使暂时无法访问，也不会自动打开。你可以随时[手动打开控制界面](http://127.0.0.1:8765/)。

打开“设置 → 壁纸库与播放列表”，点击“添加来源”。列表按添加顺序显示所有来源。

- “Steam 库”用于选择包含 `steamapps` 的目录。Vivid 会读取 Wallpaper Engine 的创意工坊壁纸、默认壁纸和自制壁纸。
- “本地文件夹”可以选择单个壁纸项目，也可以选择存放多个项目和视频的文件夹。只扫描文件夹的第一层。
- “本地视频文件”可以单独选择 MP4、M4V、MOV、MKV 或 WebM 文件。

可以在系统选择器里多选，也可以在“添加来源”菜单中选择“手动输入路径”，选好来源类型后输入绝对路径或以 `~/` 开头的路径。
Flatpak 需要额外的访问权限时，请使用系统选择器。修改后自动保存，浏览页会合并显示所有来源，相同路径只显示一次。
点击路径旁的“×”只会移除该来源，原文件和壁纸设置都会保留。

## 播放列表

点壁纸卡片上的“＋”，或右键选择“添加到播放列表”。第一次添加会自动创建并保存列表。
也可以把卡片拖到底栏。点底栏的“播放”开始轮播，关闭控制页后仍会继续。

- 点勾或缩略图上的“×”移除壁纸，拖动手动添加的缩略图调整顺序。点缩略图可直接应用该壁纸。
- 点爱心收藏壁纸，点壁纸库右上角的“收藏”只看收藏。右键或点卡片上的“…”可以编辑个人标签。
  收藏、标签和列表都保存在 Vivid 配置里，原文件不变。
- 点底栏的“新建”创建其他列表，点列表名称切换要编辑的列表。点“配置”可修改名称、显示器、
  系统外观和播放时段。所有列表共用播放顺序和切换间隔。
- 点底栏最右侧的箭头展开或收起缩略图。同一浏览器会记住这个选择，切换列表或添加壁纸时也会保留。

在“配置”中勾选“自动添加符合条件的壁纸”，可以只加入收藏，或按作者标签、个人标签匹配。
例如，勾选“仅限收藏”，选中“风景”，设置深色和 18:30 至 08:00，即可在深色模式下从傍晚到次日早晨轮播收藏的风景壁纸。
手动添加的壁纸排在前面，自动匹配的按标题排序并去重。移除自动匹配的壁纸后，可以在配置中恢复。
轮播会跳过隐藏的内容分级和暂时不可用的壁纸。搜索、类型和收藏视图只影响浏览。

打开“设置 → 壁纸库与播放列表”，在“智能播放列表”中可启用、停用和排列列表。
每个显示器使用第一个符合条件且有可用壁纸的列表，
复制模式跟随主屏。新建的限时、限定外观或指定显示器的列表默认排在通用列表前面。
暂停播放期间，设置页仍会标出当前匹配的列表，恢复播放后再根据规则切换壁纸。
没有匹配的列表时保留当前壁纸。时段按本地时间计算，包含开始时刻，不包含结束时刻。
系统外观跟随桌面门户的偏好，未指定时按浅色处理。手动选定壁纸后，会等一个切换间隔再继续轮播。

## Steam 创意工坊

在浏览页切到“创意工坊”，输入关键词、作品 ID 或 Steam 创意工坊链接，按回车搜索。
公开列表默认显示全年龄的场景、视频和网页壁纸。点击卡片可看预览和文件大小。

点击“筛选”可按类型、年龄分级、分辨率和题材缩小范围。点选项旁的“仅此”可以只选这一项，
再勾选其他项就能同时查看多个类别。比如题材勾选“动漫”和“自然”时，两类壁纸都会显示。
同时勾选“精选”和“音频响应”时，壁纸需要满足这两个条件。还可以按不同时段的热度、评分、
发布时间、更新时间或订阅数排序。翻页会保留筛选条件，输入作品 ID 或链接可直接查找指定作品。

1. 在“设置 → 壁纸库与播放列表”里添加 Wallpaper Engine 所在的 Steam 库。
2. 点击“在 Steam 中订阅”，允许浏览器打开 Steam，然后在客户端的作品页点击“订阅”。
   已登录 Steam 客户端时，通常无需在浏览器中再登录。如果系统没有配置 `steam://` 链接，可以选择“在浏览器中打开”。
3. Steam 负责下载。在 Vivid 中打开作品链接后，Vivid 会检查已配置的壁纸库，找到下载好的壁纸后自动刷新列表。
   点击“应用”即可使用。下载耗时较长时，可以点击顶部的刷新按钮重新扫描。

Vivid 只读取公开的工坊资料和本地壁纸文件。订阅操作和下载进度都在 Steam 中管理。

## 场景资源

在“设置 → 场景设置”中，“着色器来源”可选“内置”（默认）或“资源库”。优先使用壁纸自带文件。
纹理、字体、材质、效果、模型和粒子等由壁纸或同一个外部资源目录提供。

- 使用 Steam 时，在“壁纸库”添加 Steam 库，“资源目录”留空。Vivid 会按添加顺序在各个 Steam 库中查找 Wallpaper Engine 的 `assets` 目录，找不到时再检查壁纸所在的 Steam 库。
- 使用自己的资源时，点击“选择目录”，选中包含 `materials/`、`fonts/` 或 `shaders/` 等子目录的文件夹。确认后立即生效。也可以手动填写绝对路径，点击“应用目录”。自定义目录生效后，缺失文件不会从 Steam 补齐。
- Flatpak 无法直接访问某个目录时，请通过“选择目录”授权。设置里可能显示系统提供的 `/run/flatpak/doc/…` 等路径。保留该路径即可。
- “恢复自动查找”会清空自定义路径。设置页会显示实际使用的目录。

加载失败时，WebUI 会弹窗提示原因。详见[场景资源与兼容性检查](docs/scene-assets.md)。

## 报告壁纸问题

将鼠标移到壁纸卡片上，点击左上角的“报告问题”图标。这个操作不会切换或重新加载壁纸。
也可以在壁纸属性面板或壁纸报错弹窗里点击“报告问题”。

填写异常现象和复现步骤，核对自动附上的创意工坊链接（如有）、Vivid 版本、系统、
显卡、显示设置和相关错误。发送前可以编辑或删除这些信息。点击“写邮件”打开默认邮件
客户端，或点击“新建 GitHub Issue”打开 Vivid 的公开问题页面，确认后再发送或提交。
如果正文太长，或没有配置邮件客户端，可以用“复制报告”复制正文。

## 使用本地视频壁纸

在[壁纸库](#壁纸库)中添加视频文件或文件夹后，返回浏览页选择视频。Vivid 直接播放原文件，把视频放在 Linux 分区即可使用，
无需挂载 Steam 库。只列出文件夹第一层的视频。可以用同名图片作为封面，例如
`lake.mp4` 对应 `lake.jpg`。

播放视频需要 GStreamer 解码器支持该视频的编码和规格。硬解不可用时，
Vivid 会尝试软件解码器，例如 `gst-libav` 提供的解码器。

## NVIDIA 驱动更新后壁纸黑屏

如果 Vivid 提示 Flatpak 未加载与当前驱动匹配的扩展，请在宿主机运行
`flatpak update`，完成后退出并重新启动 Vivid。如果系统更新后仍在运行旧内核模块，
请先重启系统，再检查扩展。

运行 `flatpak --gl-drivers` 查看 Flatpak 检测到的驱动版本。用下面的命令检查
Vivid 当前能加载的 NVIDIA 扩展，版本应与驱动一致。

```sh
flatpak run --command=cat io.github.ayasa520.Vivid /.flatpak-info |
  grep '^runtime-extensions=' | tr ';' '\n' | grep 'org.freedesktop.Platform.GL.nvidia-'
```

如果软件源还没有对应版本，请等扩展发布后再次更新。Vivid 不会自动更改系统驱动或安装扩展。

## 构建

Producer 的构建产物位于 `producer/.build`。编译超分着色器需要 Python 3 和着色器编译器。
构建时优先使用支持 `-Os` 的 `glslangValidator` 或 `glslang`，不可用时改用 `glslc`。

### AppImage

在 x86_64 或 aarch64 的 Arch Linux 上原生构建。所需依赖见
[发布流程中的 AppImage 任务](.github/workflows/release.yml)。

```sh
git submodule update --init --recursive
tools/vivid.sh build appimage
```

默认生成 `producer/.build/appimage/Vivid-1.0.0-<架构>.AppImage`。
可通过 `VIVID_APPIMAGE_VERSION` 和 `VIVID_BUILD_JOBS` 指定版本号和并行任务数。
构建脚本会下载 CEF、AnyLinux sharun、appimagetool 和 DwarFS。
如果发行版缺少 GStreamer 的 `nvcodec` 插件，脚本会用对应版本的上游源码编译该插件。

### Flatpak

Flatpak 使用 `org.gnome.Sdk//51` 构建，运行时为 `org.gnome.Platform//51`。

```sh
tools/vivid.sh flatpak prefetch
tools/vivid.sh build flatpak
tools/vivid.sh flatpak run-appdir
```

`tools/vivid.sh flatpak prefetch` 会先下载并固定 Flatpak 构建所需的源文件。完成后，
可以使用缓存进行离线构建：

```sh
VIVID_FLATPAK_DISABLE_DOWNLOAD=1 tools/vivid.sh build flatpak
```

Flatpak manifest 模板位于
`producer/packaging/flatpak/io.github.ayasa520.Vivid.yml`。构建脚本会将它渲染到
`producer/.build/flatpak-manifest`。默认生成的 bundle 为
`producer/.build/io.github.ayasa520.Vivid-1.0.0-<架构>.flatpak`。

通过环境变量设置 Flatpak 软件版本：

```sh
VIVID_FLATPAK_APP_VERSION=1.0.0 \
VIVID_FLATPAK_RELEASE_DATE=2026-06-18 \
  tools/vivid.sh build flatpak
```

构建缓存位于：

- `producer/.build/flatpak-builder-state`
- `producer/.build/flatpak-builder-state/ccache`
- `producer/.build/flatpak-native-cache/native-build`
- `producer/.build/flatpak-repo/vivid-producer`

### 直接运行

```sh
tools/vivid.sh build direct-run
tools/vivid.sh direct-run run
```

默认的 Debug 构建产物位于 `producer/.build/direct-run`。如需单独构建原生 Release 版，
请在构建和启动时指定同一个输出目录。

```sh
release_dir="$PWD/producer/.build/direct-run-release"
VIVID_CMAKE_BUILD_TYPE=Release VIVID_DIRECT_RUN_BUILD_DIR="$release_dir" tools/vivid.sh build direct-run
VIVID_DIRECT_RUN_BUILD_DIR="$release_dir" tools/vivid.sh direct-run run
```

构建视频和场景渲染器时，CMake 会在 `Video decoding` 一行列出已启用的解码方式。
NVDEC 需要 `gstreamer-cuda-1.0` 1.26 及以上版本和 `ffnvcodec` 12.0 及以上版本。
VA-API 需要 `gstreamer-va-1.0` 1.22 及以上版本和 `libva`。
缺少这些开发包也可以构建软件解码版本。运行时要使用硬解，还需安装对应的
GStreamer 插件 `nvcodec` 或 `va`。

### 桌面 consumer

GNOME Shell 和 KDE Plasma 使用各自的插件：

```sh
tools/vivid.sh gnome build
tools/vivid.sh kde build
```

Sway、Hyprland、labwc、river、wayfire、niri 等支持 `zwlr_layer_shell_v1` 的
Wayland 合成器使用通用 layer-shell consumer：

```sh
tools/vivid.sh layer-shell build
tools/vivid.sh layer-shell run
```

Hyprland Lua 自启动和 `hl.layer_rule`、Sway `exec`、niri 自启动的示例位于
`consumer/layer-shell/README.md` 和 `consumer/layer-shell/examples/`。GNOME 仍需安装
Shell 扩展，因为 Mutter 不支持 layer-shell。

Xfce、i3、Cinnamon 和 MATE 的 X11 会话使用 [X11 consumer](consumer/x11/README.md)。
启动 producer 后，在另一个终端执行以下命令。

```sh
tools/vivid.sh x11 build
tools/vivid.sh x11 run
```

### 清理

```sh
tools/vivid.sh clean appimage
tools/vivid.sh clean flatpak
tools/vivid.sh clean direct-run
```

致谢：

1. [waywallen](https://github.com/waywallen)
