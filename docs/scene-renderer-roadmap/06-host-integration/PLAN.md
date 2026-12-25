# 06：媒体事件、用户快捷方式与 RGB

[返回总计划](../PLAN.md) · 前置：[01](../01-script-runtime/PLAN.md)

## 已有接入与责任边界

现有 producer/renderer 链路已提供鼠标、音量/静音、音频频谱和部分媒体状态。宿主实现 16/32/64 频段音频缓冲、媒体属性/播放状态/封面事件以及封面纹理和颜色信息。本阶段补齐缺失数据和宿主能力，不重建这些已存在链路。

Scene renderer 负责场景与脚本契约；producer 负责宿主状态、平台调用及设备服务。平台接口通过明确的数据/命令边界连接，不能把操作系统或设备调用直接散落进脚本宿主和绘制 pass。

## H-01：媒体开关与时间线事件

依据：[Media events](https://docs.wallpaperengine.io/en/scene/scenescript/reference/event/media.html)、[MediaStatusEvent](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/MediaStatusEvent.html)、[MediaTimelineEvent](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/MediaTimelineEvent.html)。

[WPSceneScriptMedia.hpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPSceneScriptMedia.hpp) 有标题、艺人、专辑、封面和播放状态，没有媒体集成开关与曲目位置/时长；[WPSceneScriptHost.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/ScriptHost/WPSceneScriptHost.cpp) 只导出/分发 thumbnail、properties、playback 三类媒体事件。[vivid_scene_project.hpp](../../../producer/src/renderers/scene/vivid_scene_project.hpp) 中 `build_scene_media_state_from_json` 是 producer 侧需同步扩展的入口。

- [ ] 将媒体集成 enabled 状态从真实宿主设置传入，分发 `mediaStatusChanged`。用户关闭集成与播放器停止是两种不同状态。
- [ ] 将 provider 实际提供的 position/duration 传入，分发 `mediaTimelineChanged`，单位按文档为秒。
- [ ] 保留时间线数据的可用性：官方文档说明该事件可选且可能不规则发送，不能伪造不存在的 provider 数据或假定每帧必有事件。
- [ ] 对齐初始订阅、媒体源切换、曲目切换、seek 和关闭集成时的事件顺序，确认各阶段快照的含义。
- [ ] 沿用现有封面像素和颜色数据的资源管理；与 [04](../04-assets-textures/PLAN.md) 的纹理更新组合验收。

验收应分别记录“播放暂停/停止”“集成启停”“时间线更新”，并观察相应脚本控制的图层变化。对于当前官方运行环境不能执行的媒体场景，保留限制说明与独立数据链路证据，不能标为已完成画面对照。

## H-02：用户快捷方式

依据：[User shortcut](https://docs.wallpaperengine.io/en/scene/userproperties/usershortcut.html)、[IEngine.openUserShortcut](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IEngine.html#openusershortcut-userpropertyname-string-boolean)。

当前宿主定义的 `engine.openUserShortcut` 固定返回 `false`，没有执行到 producer 的命令路径。

- [ ] 从用户属性解析已配置的快捷方式身份与目标，通过独立宿主接口发起动作并返回实际结果。
- [ ] 按官方 API 限制，只允许在鼠标 click/down/up 事件对应的有效用户操作中调用；同一次点击重复调用应抛出 SceneScript 错误。调用状态由事件分发持有，不能用长期全局布尔值模拟。
- [ ] 使用平台的打开资源/启动应用机制，明确路径、URI 与配置对象的边界，不将用户字符串拼接成 shell 命令。
- [ ] 将快捷方式配置与场景脚本隔离：脚本按用户属性名称请求动作，不能自行硬编码本机路径或绕过用户配置。

验收包含合法点击调用、非点击回调、同一点击重复调用、目标配置变化与宿主执行结果。具体宿主动作在后续实施任务授权范围内执行；本次调查未触发任何快捷方式。

## H-03：RGB 场景输出与宿主接入

依据：[RGB hardware support](https://docs.wallpaperengine.io/en/scene/rgb/introduction.html)。这是 P2 能力，仍保留在完整计划中。

目前没有 RGB 专用图层选取、颜色输出接口及设备 provider。普通屏幕输出和颜色计算工具不能代替这条链路。

- [ ] 确认 RGB 图层标志的资源编码，定义场景内输出源：默认完整壁纸，配置专用层时按文档选取最上层的指定图层。
- [ ] 核验图层位于可视范围、被其他层遮住及自身可见性设置时的实际取样行为；文档允许不直接可见的层提供内容，不能简单复用最终屏幕可见集合。
- [ ] 对 composition 图层保留其捕获区域与下方图层的合成语义，并将结果交给明确的颜色输出接口。
- [ ] 由 renderer 提供实际颜色数据及生命周期，由 producer 的独立 provider 连接目标平台设备服务；避免在 scene 模块嵌入 Windows 厂商 API。
- [ ] 确认输出频率、尺寸和 GPU/CPU 传输需求，测量额外开销后确定实现；不按示例尺寸或某个壁纸硬编码规则。
- [ ] 用可用硬件或已有模拟器验证设备输出；缺少该环境时只报告场景输出链路的验证范围。

目标是支持官方场景的颜色输出行为。移植 Windows 厂商配置软件及其 UI 不属于 scene renderer 任务。

## 验收与交付

交付 producer/renderer 的数据与命令边界、媒体事件时序、快捷方式结果和 RGB 输出记录。凡是扩展 renderer ABI 或其他协议的变更，应同步检查所有受影响调用端；只有实际更改 display-v1 规范时才执行对应协议生成流程。

运行与实际修改相关的已有构建和检查，不新增测试代码，不执行未授权的安装或用户会话设置操作。跨平台、多屏及资源退出行为在 [07](../07-integration-validation/PLAN.md) 收口。
