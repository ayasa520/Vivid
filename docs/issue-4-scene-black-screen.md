# Issue #4：场景黑屏调查与修复计划

调查日期：2026-09-05。关联：[Vivid issue #4](https://github.com/ayasa520/Vivid/issues/4)。

状态：调查与计划已整理；本文所列代码修复尚未实施。本次交付为文档。

2026-09-26 更新：上面的状态和下方勾选项描述 9 月 5 日的调查检查点。当前代码已补齐
D-01 的扩展声明；D-03 的在途绑定/帧竞态已修复并以 `5817cdd` 本地提交。
[当前验收](../we-official/catalog/mismatch/history/2026-09-26-renderer-quiesce.md#acceptance)
包括原 Techno 场景、21 次正常停止、54 个在途帧回收及三档回归。
D-02 也已改用合法的深度解析子通道，渲染器 `5c10e6d`、父仓库 `aec4b9d` 本地提交。
[深度验收](../we-official/catalog/mismatch/history/2026-09-26-model-depth-resolve.md#acceptance)
保留当前版本的校验及遮挡失败负例，并通过四档采样、尺寸切换和三档回归；既有编译
警告保留。D-04 和 AMD 桌面黑屏的最终原因仍未收口。本机 NVIDIA 验证不代表
AMD/GNOME 显示链路已验收；原调查与失败证据保持。

## 1. 结论与调查边界

失败名单同时包含 3D 模型场景和正交投影的图像、粒子场景。3D 是重要线索，但现有证据不足以将全部黑屏归结为同一个 3D 渲染错误。

最新附件证明多个失败场景已经完成首帧命令提交、导出 acquire fence 并进入 `ACTIVE`。这些状态只证明命令和帧消息已经提交，尚不能证明 GPU 完成后的输出像素正确，也不能证明 GNOME 最终呈现正确。因此，后续定位需要比较场景合成、导出图像和显示端导入后的像素。

本轮另外确认了设备扩展依赖缺失、模型深度解析用法不合法，以及切换时拒绝在途帧的竞态。下文区分这些已确认缺陷与尚待 AMD 实机定位的黑屏根因，不将任意一项缺陷直接等同于整个 issue 的原因。

### 调查基线

| 项目 | 本轮使用的输入 |
| --- | --- |
| Vivid 提交 | `e5532360ff0c78dfb7a9689a12c2f4a3f9501797` |
| Scene renderer 子模块提交 | `0986aa4e48540eb9ec75786bde88e458ff7dc422` |
| 源码状态 | 当前工作树，包含子模块已有的 16 个修改文件；本轮未修改这些文件 |
| 官方场景资源 | `/media/rikka/Data/steam/steamapps/common/wallpaper_engine/projects/defaultprojects` |
| 本地运行设备 | Intel Raptor Lake-S 集显、NVIDIA RTX 4060 Laptop；没有 AMD GPU |
| 抓帧入口 | `tools/producer/golden/capture_vivid_scene.py` |
| 抓帧库 | `producer/.build/direct-run/scene-build/out/libVividScene.so` |

## 2. Issue 证据与资源分类

### 最新反馈

- [2026-09-02 的截图和场景日志](https://github.com/ayasa520/Vivid/issues/4#issuecomment-5508856598)列出了红框内不能播放的壁纸。
- [2026-09-03 的补充反馈](https://github.com/ayasa520/Vivid/issues/4#issuecomment-5526840750)确认红框内均不能播放，并补充 DNA Fragment、Arsenal。
- [降至 5 FPS 的反馈](https://github.com/ayasa520/Vivid/issues/4#issuecomment-5525173253)仍然没有图像。
- [2026-09-04 的反馈](https://github.com/ayasa520/Vivid/issues/4#issuecomment-5539851198)确认视频锯齿已经修复，之前不能播放的场景仍然不能播放。本计划聚焦场景黑屏与相关切换问题。

### 按原始资源分类

分类读取各项目 `project.json` 指定的场景文件；不根据预览图的立体感判断。

| 失败场景 | 本地资源结构 |
| --- | --- |
| Demon Core | 2 个模型、1 个粒子对象、1 个灯光对象，包含相机路径 |
| Fantastic Car | 4 个模型，包含相机路径 |
| Neon Sunset | 3 个模型、3 个图像对象、1 个粒子对象，包含相机路径 |
| Ricepod | 6 个模型、1 个粒子对象，包含相机路径 |
| DNA Fragment | 5 个模型、1 个粒子对象，包含相机路径 |
| Arsenal | 3 个模型、2 个粒子对象、2 个灯光对象，包含相机路径 |
| Razer Bedroom | 3840×2160 正交投影，18 个图像对象，没有模型对象 |
| Razer Vortex | 3840×2160 正交投影，3 个图像对象，没有模型对象 |
| Shimmering Particles | 5760×1080 正交投影，4 个粒子对象、1 个图像对象 |

对照场景选择 Beach、Dino Run、Audiophile、Retro、Techno。它们分别覆盖图像场景、复杂图像场景、模型场景和混合场景；不能仅凭模型存在与否推断播放结果。

### 最新日志中的执行阶段

依据：[20260904_193000.log](https://github.com/user-attachments/files/31833285/20260904_193000.log)。以下行号按原始附件文本计数。

| 场景 / 事件 | 日志位置与事实 | 可以得出的结论 |
| --- | --- | --- |
| Demon Core，instance 7 | 第 1278—1283 行：提交完成、导出 acquire FD、发布 slot、进入 `ACTIVE`；等待首帧阶段约 212 ms | 已进入提交与帧发布流程 |
| Arsenal，instance 16 | 第 5253—5258 行：同样完成首帧发布；等待首帧阶段约 461 ms | 黑屏不能直接解释为场景没有加载 |
| DNA Fragment，instance 21 | 第 8120 行记录抗锯齿档位 3、8 samples、`has3d=true`；第 8378 行进入 `ACTIVE` | 模型和多重采样路径已被启用 |
| Arsenal 显示端 | 第 5261 行记录显示端处理帧，间隔约 199 ms | 在 5 FPS 设置下，该间隔本身正常 |
| Techno 切换 | 第 2295—2297 行：`QUIESCING->CRASHED`，收到 `0x8006` 被判生命周期违规，发送 signal 15 | 存在独立的在途帧处理竞态 |

附件中的 `DMA-BUF preparation failed ... status=1` 需要按枚举解释。当前 `VIVID_PRODUCER_RENDERER_DMABUF_PREPARE_NOT_READY = 1`，对应的是尚未准备好；`output_prepare_renderer_buffers` 却使用了 `failed` 文案。该记录不能单独证明 DMA-BUF 导出失败。

## 3. 已确认的代码缺陷

### D-01：Vulkan 设备扩展依赖缺失

Scene renderer 声明 Vulkan 1.1，并在 `VulkanRender.cpp` 的 `base_device_exts` 中启用 `VK_EXT_image_drm_format_modifier`，但没有加入其所需的 `VK_KHR_image_format_list`。

完整校验实际报告 `VUID-vkCreateDevice-ppEnabledExtensionNames-01387`，设备创建返回 `VK_ERROR_VALIDATION_FAILED_EXT`。本次 Intel 校验运行随后以退出码 139 结束，未生成该次抓帧；不能将此运行记为通过，也不能据此认定报告者的无校验运行在同一步失败。

依据：[DRM modifier 扩展依赖](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_image_drm_format_modifier.html)。

### D-02：模型深度解析使用了不适用的命令

[Msaa.cpp](../producer/third_party/wallpaper-scene-renderer/src/VulkanRender/Msaa.cpp) 的 `ResolveModelDepthIfNeeded` 对 D32 深度图像调用 `vkCmdResolveImage`，region 使用 `VK_IMAGE_ASPECT_DEPTH_BIT`。当前设备没有启用允许该用法的 `maintenance10` 功能。

该调用由体积光深度采样消费者按需触发。它是需要修复的独立缺陷，不能据此解释没有经过该路径的全部失败场景。

依据：[vkCmdResolveImage 有效用法](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdResolveImage.html)、[深度解析子通道](https://docs.vulkan.org/refpages/latest/refpages/source/VkSubpassDescriptionDepthStencilResolve.html)。

### D-03：QUIESCING 拒绝合法在途帧

[vivid_renderer_process.c](../producer/src/daemon/vivid_renderer_process.c) 的 `process_accept_packet` 只在 `WAIT_FIRST_FRAME`、`ACTIVE` 接受 `FRAME_READY`，而 `vivid_renderer_process_request_quiesce` 发出请求后立即进入 `QUIESCING`。

Worker 收到停止请求前已经发出或排队的帧可能随后到达。Worker 端又会在事件队列排空后才发送 `QUIESCED`，因此收到确认前的在途帧必须纳入生命周期处理。最新日志中的 Techno 切换已经实际触发此问题。

### D-04：诊断回调与状态文案需要修正

`Instance.cpp` 的 `DebugUtilsMessengerCallback` 仅通过 `printf` 输出 error，并返回 `VK_TRUE`。本次进程异常退出时，缓冲中的错误正文未出现在普通输出中，使用行缓冲运行后才取得具体 VUID。

回调应使用现有日志系统记录严重级别和 VUID，并按规范返回 `VK_FALSE`。同时修正 `NOT_READY` 对应的失败文案，避免用帧间隔日志直接推断性能瓶颈。

依据：[Vulkan 调试回调约定](https://docs.vulkan.org/refpages/latest/refpages/source/PFN_vkDebugUtilsMessengerCallbackEXT.html)。

## 4. 本地验证记录

### Intel 离屏抓帧

本轮运行的基线命令：

```sh
python -u tools/producer/golden/capture_vivid_scene.py \
  --library producer/.build/direct-run/scene-build/out/libVividScene.so \
  --project /media/rikka/Data/steam/steamapps/common/wallpaper_engine/projects/defaultprojects/demon_core \
  --output producer/.build/scene-captures/issue4-demon-core-baseline.png \
  --render-node /dev/dri/renderD129 \
  --width 960 --height 540 --frames 3 --fps 5 \
  --antialiasing 3 --postprocessing 2
```

结果：连续取得三帧，输出 `sequence=3`、`buffer=2`、`stride=3840`。人工查看图像能够看到 Demon Core 的主体与背景，RGBA 通道范围分别为 `[54,255]`、`[0,255]`、`[0,97]`、`[255,255]`。

本地输出：[issue4-demon-core-baseline.png](../producer/.build/scene-captures/issue4-demon-core-baseline.png)。该文件是本地构建目录中的调查产物，不作为仓库文档交付的一部分。

### Vulkan 校验

使用 `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` 和 `VK_LAYER_VALIDATE_SYNC=1` 运行上述场景，完整校验在设备创建时报告 D-01。使用 `stdbuf -oL -eL` 取得了未丢失的错误正文。

为继续观察后续阶段，本轮另做一次临时过滤实验，仅设置：

```text
VK_LAYER_MESSAGE_ID_FILTER=VUID-vkCreateDevice-ppEnabledExtensionNames-01387
```

该次抓帧退出码为 0，生成 `issue4-demon-core-validation.png`，RGBA 范围与基线相同，输出中没有新增校验错误。这只能作为后续阶段的补充观察，不能记为完整校验通过。最终验收必须去掉该过滤项。

上述抓帧使用 LINEAR、host-visible 导出路径，未经过 GNOME，也未运行在 AMD 上。它不能证明报告者使用的原生 modifier 显示路径正确。

## 5. 修复顺序

### P0：恢复完整诊断能力

- [ ] 补齐 DRM modifier 设备扩展依赖，在创建设备前完成依赖核验。
- [ ] 将 Vulkan 校验回调接入现有日志系统，记录严重级别、VUID 和对象信息，返回 `VK_FALSE`。
- [ ] 将 `NOT_READY` 文案改为明确的等待状态；分析帧间隔时同时记录目标 FPS 和预期间隔。
- [ ] 无消息过滤地重新运行完整校验。设备初始化失败时保留具体原因，并核查本次退出码 139 对应的失败生命周期。

### P0：在 AMD 上定位像素首次出错的位置

- [ ] 先比较 Demon Core 与 Beach，再覆盖 Razer Bedroom、Razer Vortex；固定资源、场景时间、相机、输出尺寸和用户属性。
- [ ] 依次取得场景合成结果、最终导出图像、GNOME 导入后的结果，比较 RGB 与 alpha 范围和可见内容。
- [ ] 增加可开关的定点诊断，记录模型数量、投影方式、实际采样数、附件格式、load/store 操作、布局和相关 pass 身份。
- [ ] 跨进程记录 renderer instance、pool/output generation、sequence、buffer index，以及 acquire/release fence 完成状态，关联同一帧。
- [ ] 优先复用已有抓帧入口；缺少内部附件读回时，在其所属渲染模块增加诊断入口。非线性 DMA-BUF 经 GPU 正确读回后比较，不把原始 tiled 字节当作普通像素。
- [ ] 形成“首个像素异常或同步错误 → 具体 pass / 导出 / 导入模块”的证据记录，再实施该模块的黑屏修复。

关闭抗锯齿、反射、体积光、后处理只用于逐项对照；不得把降低画质或关闭功能作为最终修复。恢复报告中的设置后重新验收。

### P1：修复模型深度解析

- [ ] 将 `ResolveModelDepthIfNeeded` 改为合法的深度解析子通道，启用所需 `VK_KHR_create_renderpass2`、`VK_KHR_depth_stencil_resolve` 扩展。
- [ ] 采用 `SAMPLE_ZERO` 解析模式，保留按需解析，不在每个模型 chunk 后重复执行全尺寸解析。
- [ ] 统一多重采样源、单采样目标的访问同步、布局、尺寸与资源生命周期，覆盖后续模型绘制再次修改深度的情况。
- [ ] 在确实使用模型深度和体积光的场景中单独验证遮挡与边缘表现。`SAMPLE_ZERO` 是本计划选择的明确实现方案；官方画面一致性仍需实际对照。

### P1：修复切换竞态

- [ ] 以 `QUIESCED` 确认为停止事件流的边界，在 `QUIESCING` 期间处理当前 generation 的合法在途帧。
- [ ] 复用已有帧回收和 release timeline 流程，关闭拥有的 FD，完成 buffer 回收；不因在途帧重新触发首次激活。
- [ ] 收到 `QUIESCED` 后拒绝新帧；同步核查在途 buffer 绑定事件和队列上限，保留 generation、sequence、release point 的合法性约束。
- [ ] 核验已交付显示端的帧与尚未交付的帧都能完成回收，再进行解绑和进程退出。

### P1：完成 AMD 黑屏修复并收口

- [ ] 根据 P0 的首个异常点实施针对性修改，并将原因、受影响路径和修复前后证据补入本文。
- [ ] 分别覆盖模型场景、正交投影图像场景和粒子场景；已确认缺陷的修复不自动代表全部黑屏解决。
- [ ] 公开配置和协议线格式暂不增加字段；在途事件的状态边界写入相应生命周期说明。

## 6. 验收与实施约束

### 验收矩阵

| 维度 | 要求 |
| --- | --- |
| 失败场景 | 覆盖第 2 节列出的全部九个场景 |
| 对照场景 | Beach、Dino Run、Audiophile、Retro、Techno |
| 图形设置 | 抗锯齿各档；反射、体积光、后处理逐项对照后恢复原设置 |
| 帧率 | 5、30、60 FPS，按目标帧率解释帧间隔 |
| 输出尺寸 | 报告中的 2560×1440，并检查尺寸变化 |
| 显示路径 | AMD 实际 GNOME 显示路径连续播放、画面正确；本地离屏结果作为补充 |
| 切换 | 场景之间、场景与视频之间连续切换，不再因合法在途帧终止进程 |
| 生命周期 | FD、buffer 与 release timeline 正常回收，无持续资源增长 |
| 校验 | 不过滤 VUID，完成相关路径的 Vulkan 与同步校验 |

代码实施后按变更运行仓库已有构建与检查，例如：

```sh
WESCENE_SKIP_FULL_PARSE=1 tools/vivid.sh build direct-run
tools/vivid.sh test
```

如修改 GNOME JavaScript，按仓库规则在 `consumer/gnome` 运行 ESLint。本文档交付不运行构建；本轮没有新增测试代码。

### 一键采集诊断包

以运行 Vivid 的桌面用户执行（需要 Python 3，无额外 Python 依赖）：

```sh
python3 tools/collect-debug-info.py
```

按提示依次播放正常壁纸、故障壁纸、正常壁纸，每个约 15 秒，完成后按 Enter。可输入壁纸 ID、黑屏或卡住的表现、HDR/VRR/缩放与抗锯齿设置。

当前源码中，控制面板的 `debug-mode` 仅参与 producer 配置读写，没有接入日志级别或渲染器诊断。GNOME 扩展的同名 GSettings 开关独立控制其 `Logger.debug()`，可增加显示 helper 和窗口管理等日志；没有发现面板开关与它同步的实现。不能把开启面板调试模式当成获得 Vulkan 诊断的前提；深入定位仍需实施前文的定向日志计划。此结论基于当前工作树，历史发布包的行为需结合其源码版本确认。

如果刚刚已经复现，或通过非交互终端执行：

```sh
python3 tools/collect-debug-info.py --no-wait --since '10 minutes ago' \
  --notes 'Demon Core 黑屏；Beach 正常；抗锯齿关闭' --output-dir ~/Downloads
```

脚本生成 `vivid-debug-*.tar.gz`，同时保留原始采集目录。压缩包包含宿主机 Vulkan 完整格式信息、Flatpak 应用与运行时信息、Flatpak 内 Vulkan 探测、GPU/驱动、GNOME 显示布局与扩展状态、复现时间段的用户和内核日志，以及复现前后的 Vivid 配置。自定义配置路径可通过重复传入 `--config /path/to/config-v1.json` 收集。

`manifest.json` 记录时间范围、补充说明及每项采集的命令、退出状态或失败原因。每条命令默认最多运行 60 秒，可用 `--timeout 120` 调整。缺少 `vulkaninfo`、Flatpak 内没有该程序、内核日志权限不足等情况会记录下来并继续打包，不会安装软件、提权、启动 Vivid 主程序或开启 Vulkan 校验层。内核日志为空时也应检查对应输出中的权限提示。

压缩包和原始目录仅当前用户可读；不会上传。日志与配置可能含用户名、本地路径及其他桌面应用消息，分享前请检查内容。将压缩包作为 issue 附件提供即可；无需提供壁纸素材文件。

### 实施约束与完成标准

- 保留当前工作树已有修改；修改前重新读取相关函数，不依据旧行号覆盖文件。
- 解析、图形资源、帧传输和显示端分别负责自己的状态；不得加入按壁纸 ID、项目路径或 GPU 型号硬编码的修补。
- 复杂同步、深度解析和生命周期修改附详细英文注释，说明顺序、所有权和不变量。
- 如修改会改变磁盘缓存内容的解释，更新对应缓存版本；命中数据原样返回，版本不匹配重新构建。
- 不新增单元测试或其他测试代码，不执行提交、回滚、删除或安装操作。
- 每项交付记录实际命令、设备、设置与结果。未经过 AMD 实际显示路径验证前，不宣布整个 issue 已修复。
