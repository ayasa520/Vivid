# 00：调查基线、证据规则与诊断

[返回总计划](../PLAN.md)

## 已完成的调查基线

调查使用工作树实际函数体，不把注释、枚举声明或字符串命中直接当成支持结论。

| 输入 | 本轮版本 / 范围 |
| --- | --- |
| Vivid | `e5532360ff0c78dfb7a9689a12c2f4a3f9501797` |
| Scene renderer 子模块 | `0986aa4e48540eb9ec75786bde88e458ff7dc422`，包含已有 16 个修改文件 |
| 本地官方文档 | `/home/rikka/Documents/wallpaper-engine-docs`，`b26412295cbfd0ee5cdceff67e2c95069527aa1b` |
| 文档范围 | `docs/en/scene` 下 179 个 Markdown 文件；编辑器操作与运行时语义分别归类 |
| 官方运行时核验 | 本地 `we-official/we-dump`，固定版本 2.8.42，分别查询主程序和 SceneScript 模块 |
| 本轮交付范围 | 计划文档；未实施功能修改，未执行画面对照 |

文档目录 SHA256：`feecddf9afa70881e3560e711f829d3150d7628548f9d2fcd1cf1a84d91e7fa3`。

定稿前读取的子模块 `src` 内容 SHA256：`4f1d395d760a487969021b5f66b2dfadca11475de4f9e17d9652c4297df547f8`，范围为 244 个 `.cpp/.hpp/.h/.md` 文件。计算方法：按相对路径排序，依次向 SHA256 输入 UTF-8 相对路径、NUL、文件原始字节、NUL。此指纹描述读取时的工作树，并非仅由子模块提交号决定。

已有修改分布于 `SceneDestinationTarget`、`SceneImageEffectLayer`、`SceneTextPrimitive`、`WPSceneParser`、`WPSceneScriptHost`、`TextPass`、`WPMdlParser`、`WPShaderValueUpdater`、`WPTextLayer`、`WPImageObject`、`WPTextObject`。这些修改保留原状；后续实现前重新读取相关函数，不能以旧行号覆盖工作树。

## 文档范围映射

此表覆盖全部 179 篇的目录范围，不表示每篇中的每个参数都已验证。具体确定缺口见总计划登记表；剩余行为由 07 逐项验收。

| 文档目录 | 篇数 | 本轮判断 / 后续责任 |
| --- | --- | --- |
| overview | 1 | 确认 scene 运行时范围 |
| first | 5 | 属性、素材、效果的运行时部分纳入；新建/发布编辑器流程不属 renderer |
| assets | 2 | 加载与动态创建归 04；分享 UI 不属 renderer |
| image-preparation | 3 | 编辑器和外部图像制作流程；导出结果归 07 验收 |
| effects | 48 | 45 种效果文档加介绍、概览和 bloom；通用 pass 已存在，归 05/07 |
| lighting | 2 | 多类灯光、阴影等已有实现，动态属性和视觉语义归 05/07 |
| models | 8 | 基础模型已有实现；模拟归 03，雾/相机归 05，材质归 07 |
| puppet-warp | 13 | 骨骼/附件/遮罩已有实现；模拟、形变及通道语义归 03 |
| particles | 10 | 组件与系统控制归 02；绘制及组合场景归 07 |
| scenescript | 58 | 公共类型/代理归 01，领域 API 由 02—06 分别负责 |
| shader | 6 | 运行时变量、语法及 pass 归 05/07；移动端导出流程不属本计划 |
| timeline | 4 | 属性动画基础已有实现；事件与组合动画归 03，相机模式归 05 |
| userproperties | 9 | 基础值及脚本通知已有实现；用户纹理/变体归 04，快捷方式归 06 |
| audiovisualizer | 3 | 音频频谱、媒体属性和封面已有链路；缺少的媒体事件归 06 |
| parallax | 3 | 已有场景/深度视差路径；画面与尺寸变化归 07 |
| performance | 3 | 纹理、分辨率、质量设置与资源占用归 07 |
| rgb | 1 | 场景颜色输出语义及宿主接入归 06 |

不纳入实现目标：壁纸编辑器、绘制蒙版工具、Workshop 发布/订阅 UI、Web wallpaper 引擎及移动端导出工具。它们生成的 scene 资源格式仍属于对应加载阶段的调查对象。

## 证据判定规则

1. **文档定义能力**：记录本地文档相对路径及对应官方页面；当前文档与固定版本之间若存在差异，单独登记，不默认两者完全同步。
2. **源码追到消费者**：从资源读取、模型字段、脚本代理、native 调用跟到更新或绘制；例如骨骼模拟字符串被读取后丢弃，属于明确断点。
3. **工具核验具体问题**：使用本地官方工具查询接口身份及实现入口；名称出现不能证明参数、公式、时序或完整算法，单次未命中也不能证明官方没有该功能。
4. **已有通用路径不得误判**：纹理变量可以动态生成名称，材质效果可以由外部 shader 实现，类名字符串也可能仅出现在注释中。
5. **画面对照用于输出验收**：本轮没有把未运行的官方场景写成“已通过”。采用 [07](../07-integration-validation/PLAN.md) 的可复现条件后再更新结论。

## D-01：补齐可用诊断

证据入口：[脚本宿主](../../../producer/third_party/wallpaper-scene-renderer/src/ScriptHost/WPSceneScriptHost.cpp)，`NativeConsoleLog`（调查时约第 5540 行）直接返回；`console.log` 和 `console.info` 都指向它。`console.warn/error` 已有日志输出。官方契约见 [IConsole](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IConsole.html)。

[粒子解析器](../../../producer/third_party/wallpaper-scene-renderer/src/WPParticleParser.cpp) 的 `genParticleInitOp` 和发射器未知分支返回空操作；运算器未知分支已有错误日志。不能笼统写成“全部未知组件都静默”。

- [ ] 按现有日志体系实现 `console.log/info` 的参数格式化与输出，保留脚本文件、图层和回调上下文。
- [ ] 在组件解析边界记录未消费的组件类型、资产路径和对象位置，明确记录执行路径在哪一步停止；避免逐粒子逐帧重复输出。
- [ ] 给后续调查需要的关键状态增加可开关日志：事件注册/分发、动画层身份、资源替换、相机段选择。由负责该状态的模块输出，统一携带场景与对象身份。
- [ ] 建立本轮缺口编号到日志/源码入口的对应关系；遇到新差异先收集这些信息，再判断原因。

## 验收与交付

- 同一现有脚本的普通日志和警告均可定位到来源；不是仅在 C++ 异常路径可见。
- 对现有未覆盖粒子组件，加载日志能指出具体资产和组件，无需靠画面猜测是哪一阶段未执行。
- 保留输入版本、所用场景和日志，不把“工具完整性检查通过”当成 renderer 行为通过。
- 本阶段不新增测试代码。诊断实现后运行涉及模块的已有检查；本次仅写文档，无须为文档执行构建。
