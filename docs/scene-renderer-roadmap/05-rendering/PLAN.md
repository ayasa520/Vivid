# 05：雾、着色器契约、相机与效果控制

[返回总计划](../PLAN.md) · 前置：[01](../01-script-runtime/PLAN.md)；R-02 可在 00 后独立处理

## 已有能力与调查边界

[WPSceneParserPostFx.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/SceneParser/WPSceneParserPostFx.cpp) 和 [SceneToRenderGraph.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/VulkanRender/SceneToRenderGraph.cpp) 已有多 pass、反馈纹理、HDR/LDR bloom、阴影及体积光等路径。点光、聚光、方向光、管状光、cookie 和模型反射也有对应实现。

官方文档中的 45 种效果大量由外部材质和 shader 驱动，不能根据 C++ 中有没有效果名认定缺失。Fur、Vegetation 等模型 shader 同样需要检查实际材质、shader 阶段与绘制结果，列入 [07](../07-integration-validation/PLAN.md) 的待核验项目。

## R-01：距离雾与高度雾

依据：[3D fog](https://docs.wallpaperengine.io/en/scene/models/fog.html)。

[WPScene.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/wpscene/WPScene.cpp) 未保存相应场景参数；[WPShaderValueUpdater.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPShaderValueUpdater.cpp) 没有对应雾变量和状态更新。因此不是仅差一处设置入口，而是参数到 shader 的链路缺失。

- [ ] 保留距离雾/高度雾的启用、颜色、起止距离或高度、起止密度，以及材质的雾参与开关。
- [ ] 明确场景配置、动态属性和材质编译选项的职责；只有真实需要改变 shader 变体的变化才触发对应资源更新。
- [ ] 接入 shader 所需的距离/高度参数及颜色，核验坐标空间、密度计算、两种雾叠加与 alpha/透明材质处理。
- [ ] 核验雾与模型动画、阴影、体积光、反射和后处理的组合；公式及阶段顺序先确认再实现。

验收包含两种雾单独启用与同时启用、起止边界、材质禁用雾及动态参数变化，记录固定相机下的官方与 Vivid 输出。

## R-02：修正并补齐着色器变量契约

依据：[Shader variables](https://docs.wallpaperengine.io/en/scene/shader/variables.html)。

| 已确认问题 | 当前源码入口 | 实施目标 |
| --- | --- | --- |
| 官方名称为 `g_Daytime`，当前常量为 `g_DayTime` | [SpecTexs.hpp](../../../producer/third_party/wallpaper-scene-renderer/src/SpecTexs.hpp) 第 94 行及 updater 的 `G_DAYTIME` 使用点 | 按正确名称绑定真实时间值 |
| 缺少 `g_EffectModelViewProjectionMatrixInverse` | `SpecTexs.hpp`、[WPShaderValueUpdater.hpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPShaderValueUpdater.hpp)、updater | 将实际效果 MVP 的逆矩阵接到 shader |

[ShaderDrawCore.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/VulkanRender/ShaderDrawCore.cpp) 通过精确成员名查询 uniform，因此大小写差异会使声明的变量得不到此处更新。`g_ModelViewProjectionMatrixInverse` 和效果纹理空间逆矩阵有不同含义，不能拿来直接代替缺失的效果 MVP 逆矩阵。

- [ ] 使用官方变量名统一常量、存在性判定和写入点。
- [ ] 从实际效果绘制所用矩阵产生其逆矩阵，明确随图层、相机、目标尺寸变化的更新依赖。
- [ ] 对照文档整理变量的名称、类型、来源、更新时间和消费者；同时检查动态生成的 `g_TextureNResolution/Rotation/Translation`，避免把无字面字符串误判为未实现。
- [ ] 在已有使用这些变量的资源中核验实际 uniform 值与画面。shader 编译成功不足以证明变量已绑定。

## R-03：相机路径与场景控制

依据：[3D camera](https://docs.wallpaperengine.io/en/scene/models/camera.html)、[IScene](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IScene.html)、[CameraTransforms](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/CameraTransforms.html)。

[WPSceneParser.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/SceneParser/WPSceneParser.cpp) 的 `LoadModelCameraPaths` 保存名称、时长和 eye/center/up 关键帧，未保留完整播放模式。[Scene.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/Scene/Scene.cpp) 的 `UpdateModelCameraPath` 对所有段总时长取模后顺序选段，没有随机调度，也无法表达进入 Loop/Mirror 段后停留在该段的行为。

宿主 scene 代理已有 FOV、near/far、背景色、bloom、shake/parallax 等属性；缺少 `getCameraTransforms/setCameraTransforms`、`clearenabled/camerafade` 的完整运行时接口。对未知属性的普通 JS 赋值不会自动更新 renderer。

- [ ] 保存相机路径调度与各段播放模式；实现 sequential/random 和 Single/Loop/Mirror 的段切换规则。
- [ ] 分离相机路径选择与段内采样，使用明确的活动段身份、局部时间与播放状态；已有相机可见性选择继续由相机层管理。
- [ ] 核验关键帧是否已由作者工具烘焙，以及实际插值规则。当前线性插值与文档概述之间尚不足以直接认定曲线算法错误。
- [ ] 实现 CameraTransforms 的读写与场景属性绑定，统一它们与路径动画、父子关系、相机层切换的状态所有权。
- [ ] 核验场景清除和相机淡变的真实渲染语义，再接到绘制/合成状态；不能只暴露同名属性。

验收覆盖“单次引入段后进入循环段”、Mirror、随机多段、可见相机切换、脚本设置变换及屏幕尺寸变化。当前已经有 FOV/zoom、相机层选择和基础路径，不重复建设这些能力。

## R-04：效果命令与灯光动态属性

依据：[IEffect](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IEffect.html)、[Lights](https://docs.wallpaperengine.io/en/scene/lighting/lights.html)。

效果代理有单材质访问和参数绑定，但没有 `setMaterialProperty/executeMaterialFunction` 的公开执行链路。灯光已经解析多种静态参数；[WPSceneParserBindings.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/SceneParser/WPSceneParserBindings.cpp) 明确绑定 intensity/radius 和公共变换/颜色，其他专有参数需要继续逐项跟踪。

- [ ] 实现效果层的材质参数批量赋值，复用已有参数解析与 uniform 更新，不引入另一套材质值表。
- [ ] 确认材质函数的声明、调用目标及对历史纹理/模拟状态的影响，接通 `executeMaterialFunction`；具体函数不能凭名称猜动作。
- [ ] 对光锥、体积光密度、阴影/cookie 等参数逐一记录静态字段、动画/用户属性/脚本绑定及运行时消费者。
- [ ] 对已确认缺失的动态绑定补齐更新依赖；如公共变换已表达某项行为，就复用该路径。例如管状光端点不能仅因没有同名专用变量而判为缺失。
- [ ] 核验流体、鼠标涟漪等需要历史帧的效果：先检查通用 feedback/FBO 行为和实际资源，再决定是否有额外实现任务。

## 验收与交付

交付 shader 变量对照、相机状态转换记录、灯光参数消费表及代表场景的输出。R-04 中待核验项目必须更新成“已实现且验证”或新的具体缺口，不能一直用模块名称代替结论。

使用仓库已有构建与 scene 检查，不新增测试代码。纹理变体、动态模型、骨骼模拟与渲染的组合由 [07](../07-integration-validation/PLAN.md) 汇总；每个图形差异先记录矩阵、参数、pass 和目标信息，再安排修复。
