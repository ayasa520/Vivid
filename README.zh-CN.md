# Vivid

[English](README.md) | 简体中文

<p align="center">
  <img src="producer/resources/io.github.ayasa520.Vivid.svg" alt="Vivid 缩略图" width="160">
</p>

Vivid 是 Wallpaper Engine 的 Linux 开源重实现。

Vivid 为场景壁纸提供内置着色器，其他共享资源可从 Steam 库或[自定义资源目录](#场景资源)加载。

**本项目使用 VIBE CODING 开发。**

## 安装发行版

从 [GitHub Releases](https://github.com/ayasa520/Vivid/releases) 下载安装包。选择一种渲染端（AppImage 或 Flatpak），再根据桌面环境选择对应的 consumer（桌面端）。Intel/AMD 设备选择 `x86_64`，Arm 设备选择 `aarch64`（`uname -m`）。

| 组件 | Release 文件 |
| --- | --- |
| 渲染端和控制界面（AppImage） | `Vivid-<版本>-<架构>.AppImage` |
| 渲染端和控制界面（Flatpak） | `io.github.ayasa520.Vivid-<版本>-<架构>.flatpak` |
| GNOME Shell | `vivid-consumer-gnome-<版本>-<架构>.zip` |
| KDE Plasma | `vivid-consumer-kde-<版本>-<架构>.zip` |
| Hyprland、Sway、niri 等支持 layer-shell 的合成器 | `vivid-layer-shell-consumer-<版本>-<架构>` |
| Xfce、i3 和 Linux Mint（Cinnamon、MATE、Xfce）的 X11 会话 | `vivid-x11-consumer-<版本>-<架构>` |

以下命令以 1.2.2 版 x86_64 安装包为例。

### AppImage 渲染端

```sh
chmod +x ./Vivid-1.2.2-x86_64.AppImage
./Vivid-1.2.2-x86_64.AppImage
```

配置默认保存在 `~/.config/vivid-producer`，与 Flatpak 分开。切换安装包前请先退出 Vivid。

### Flatpak 渲染端

```sh
flatpak install --user ./io.github.ayasa520.Vivid-1.2.2-x86_64.flatpak
flatpak run io.github.ayasa520.Vivid
```

### GNOME Shell consumer

支持 GNOME Shell 45 至 51。

```sh
gnome-extensions install --force ./vivid-consumer-gnome-1.2.2-x86_64.zip
gnome-extensions enable vivid-consumer-gnome@rikka.local
```

如果扩展尚未加载，请注销后重新登录。

### KDE Plasma consumer

```sh
vivid_kde_stage="$(mktemp -d)"
unzip ./vivid-consumer-kde-1.2.2-x86_64.zip -d "${vivid_kde_stage}"
kpackagetool6 --type Plasma/Wallpaper \
  --install "${vivid_kde_stage}/dev.rikka.vivid.consumer.kde"
```

更新已有插件时使用 `--upgrade`。安装后，在“桌面和壁纸”设置中选择 **Vivid**。

### Layer-shell consumer

```sh
install -Dm755 ./vivid-layer-shell-consumer-1.2.2-x86_64 \
  "${HOME}/.local/bin/vivid-layer-shell-consumer"
```

先启动渲染端，再运行 `vivid-layer-shell-consumer`。自启动配置见 [layer-shell consumer 指南](consumer/layer-shell/README.md)。

### X11 consumer

启动 AppImage 或 Flatpak 渲染端后，在宿主机上安装并运行同一版本的 X11 consumer。无需桌面扩展。

```sh
install -Dm755 ./vivid-x11-consumer-1.2.2-x86_64 "$HOME/.local/bin/vivid-x11-consumer"
"$HOME/.local/bin/vivid-x11-consumer"
```

如果 Xfce 的桌面图标消失，请在“桌面设置 → 背景”中把图片样式设为“无”，颜色设为“纯色”。
更多说明和登录自启动示例见 [X11 consumer 指南](consumer/x11/README.md)。

## 壁纸库

未配置壁纸来源时，启动渲染端会自动打开[控制界面](http://127.0.0.1:8765/)。进入“设置 → 壁纸库与播放列表 → 添加来源”。

- “Steam 库”：选择包含 `steamapps` 的目录，自动发现 Wallpaper Engine 壁纸。
- “本地文件夹”：添加壁纸项目或存放多个项目和视频的文件夹（不递归扫描）。
- “本地视频文件”：添加 MP4、M4V、MOV、MKV 或 WebM 文件。

也可以手动输入路径。Flatpak 可通过系统文件选择器获得外部文件的访问权限。移除来源不会删除原文件或壁纸设置。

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

在“创意工坊”页面通过关键词、作品 ID 或链接搜索壁纸。支持按类型、年龄分级、分辨率和题材筛选，按热度、评分、日期或订阅数排序。

1. 在“设置 → 壁纸库与播放列表”中添加 Wallpaper Engine 所在的 Steam 库。
2. 点击“在 Steam 中订阅”，在作品页完成订阅。
3. Steam 下载完成后，在 Vivid 中点击“应用”。必要时刷新壁纸库。

Vivid 读取公开的创意工坊资料，订阅和下载均由 Steam 管理。

## 场景资源

在“设置 → 场景设置”中，“着色器来源”可选“内置”（默认）或“资源库”。优先使用壁纸自带文件。

“资源目录”留空时，Vivid 会在已配置的 Steam 库及壁纸所在的 Steam 库中自动查找 Wallpaper Engine 资源。也可以选择包含 `materials/`、`fonts/` 或 `shaders/` 等子目录的自定义目录。自定义目录会取代 Steam 自动查找。Flatpak 请通过系统选择器授权，选择“恢复自动查找”可恢复 Steam 自动搜索。

详见[场景资源与兼容性检查](docs/scene-assets.md)。

## 使用本地视频壁纸

在[壁纸库](#壁纸库)添加视频后即可直接应用。同名图片可作为封面，例如 `lake.mp4` 对应 `lake.jpg`。

Vivid 优先使用兼容的 NVDEC 或 VA-API 解码器，硬解不可用时尝试 GStreamer 软件解码。NVIDIA 硬解需要 CUDA 和 `libnvcuvid.so.1`；渲染需要 Vulkan 和 DMA-BUF 支持。

## 功能

### 壁纸切换动画

在“设置 → 通用设置 → 壁纸切换动画”中选择淡入淡出、方向滑动、圆形扩散/收拢、斜向擦除、随机或关闭。时长可在 100 至 3000 毫秒间调整（默认 600 毫秒淡入淡出）。点击缩略图可预览。新壁纸首帧就绪后开始动画，复制模式下各屏同步。

### 下载壁纸截图

点击“选择显示器 → 下载壁纸截图”。PNG 只包含壁纸渲染画面，支持截取切换动画或暂停时的画面。复制模式使用主显示器的渲染分辨率。

也可通过本机 HTTP 接口供脚本调用：

```sh
curl --fail --silent --show-error http://127.0.0.1:8765/api/wallpaper/screenshot -o vivid-wallpaper.png
```

指定显示器时添加 `--get --data-urlencode 'displayKey=DP-1'`，标识可从 `GET /api/state` 返回的 `control.payload.outputs[].displayKey` 读取。HTTP 404 表示显示器未连接，409 表示画面未就绪，429 表示另一张截图正在处理。

### 单张壁纸设置

点击壁纸卡片的齿轮，可为当前显示器上的壁纸单独设置适配模式、静音、音量、超分辨率或调整壁纸自带属性。选择“跟随全局”恢复默认设置。

### 超分辨率

在“设置 → 回放”中，可分别为视频壁纸、场景视频纹理和场景图片设置超分辨率方案（默认均为关闭）。

| 方案 | 配置项 |
| --- | --- |
| [Anime4K](https://github.com/bloc97/Anime4K/blob/master/md/GLSL_Instructions_Advanced.md) | Mode A、B、C、A+A、B+B、C+A，均可选 Fast 或 HQ |
| [ArtCNN](https://github.com/Artoriuz/ArtCNN) | C4F16、C4F16 DS、C4F32 |
| [CuNNy2](https://github.com/funnyplanter/CuNNy/tree/906031b/pretrained) | veryfast-NVL 至 8x32-NVL |
| [CuNNy DS](https://github.com/funnyplanter/CuNNy/tree/906031b/mpv/ds) | faster-DS 至 8x32-DS |
| [FSR 1](https://gpuopen.com/fidelityfx-superresolution/) | EASU 或 EASU + RCAS（1.0、0.5、0.2 stops，数值越小锐化越强） |
| [NIS](https://github.com/NVIDIAGameWorks/NVIDIAImageScaling) | 锐度：0%、20%、50%、80% |

ArtCNN 和 CuNNy 固定按 2 倍重建；CuNNy DS 同时对亮度通道降噪和锐化。FSR 1 和 NIS 在每个方向按 1 至 2 倍处理，其余缩放和裁剪由渲染器完成。

实验性的场景图片增强针对可识别的正交图层主颜色贴图，不处理遮罩、文字、粒子或自定义着色器。要保持静态图片增强，请将“纹理分辨率”设为“高质量”。所选方案无法运行时，Vivid 保留原画并在壁纸属性面板中显示原因。

## 报告壁纸问题

点击壁纸卡片、属性面板或报错弹窗中的“报告问题”。填写异常现象及复现步骤，核对自动生成的诊断信息，然后创建 GitHub Issue 或邮件草稿。也可以选择“复制报告”手动提交。

## NVIDIA 驱动更新后壁纸黑屏

运行 `flatpak update` 后重启 Vivid。若仍在运行旧内核模块，请先重启系统。使用 `flatpak --gl-drivers` 查看驱动版本，并与 Vivid 加载的 NVIDIA 扩展对比：

```sh
flatpak run --command=cat io.github.ayasa520.Vivid /.flatpak-info |
  grep '^runtime-extensions=' | tr ';' '\n' | grep 'org.freedesktop.Platform.GL.nvidia-'
```

若软件源尚未提供匹配扩展，请等待发布后再次更新。

## 构建

渲染端的构建产物位于 `producer/.build`，各桌面端的构建产物位于各自的 `.build` 目录。编译超分着色器需要 Python 3 和支持 `-Os` 的 `glslangValidator`/`glslang`，或 `glslc`。

### AppImage

在 x86_64 或 aarch64 Arch Linux 上原生构建。依赖见[发布流程中的 AppImage 任务](.github/workflows/release.yml)。

```sh
git submodule update --init --recursive
tools/vivid.sh build appimage
```

可通过 `VIVID_APPIMAGE_VERSION` 和 `VIVID_BUILD_JOBS` 指定版本及并行任务数。

### Flatpak

使用 GNOME SDK 和 Platform 51。

```sh
tools/vivid.sh flatpak prefetch
tools/vivid.sh build flatpak
tools/vivid.sh flatpak run-appdir
```

完成预下载后可设置 `VIVID_FLATPAK_DISABLE_DOWNLOAD=1` 使用缓存离线构建。通过 `VIVID_FLATPAK_APP_VERSION` 和 `VIVID_FLATPAK_RELEASE_DATE` 指定版本与发布日期。

### 直接运行

```sh
tools/vivid.sh build direct-run
tools/vivid.sh direct-run run
```

单独构建 Release 版：

```sh
release_dir="$PWD/producer/.build/direct-run-release"
VIVID_CMAKE_BUILD_TYPE=Release VIVID_DIRECT_RUN_BUILD_DIR="$release_dir" tools/vivid.sh build direct-run
VIVID_DIRECT_RUN_BUILD_DIR="$release_dir" tools/vivid.sh direct-run run
```

可选硬解依赖：NVDEC 需要 `gstreamer-cuda-1.0` 1.26+ 和 `ffnvcodec` 12.0+；VA-API 需要 `gstreamer-va-1.0` 1.22+ 和 `libva`。运行时安装对应的 GStreamer 插件 `nvcodec` 或 `va`。CMake 的 `Video decoding` 一项会显示已启用的解码方式。

### 桌面 consumer

```sh
tools/vivid.sh gnome build
tools/vivid.sh kde build
tools/vivid.sh layer-shell build
tools/vivid.sh layer-shell run
```

不同合成器的配置示例见 [layer-shell examples](consumer/layer-shell/examples/)。

Xfce、i3、Cinnamon 和 MATE 的 X11 会话使用 [X11 consumer](consumer/x11/README.md)。
启动渲染端后，在另一个终端执行以下命令。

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
