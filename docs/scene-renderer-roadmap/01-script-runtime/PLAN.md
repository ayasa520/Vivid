# 01：SceneScript 基础契约

[返回总计划](../PLAN.md) · 前置：[00](../00-baseline/PLAN.md)

## 现状与边界

[运行时宿主](../../../producer/third_party/wallpaper-scene-renderer/src/ScriptHost/WPSceneScriptHost.cpp) 已实现脚本模块、生命周期回调、定时器、共享对象、localStorage、频谱、图层访问及大量属性绑定。[WPScriptRuntime.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPScriptRuntime.cpp) 是另一条属性求值入口，不能用它的能力概括整个运行时。

[WPSceneParser.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/SceneParser/WPSceneParser.cpp) 的 `RegisterConstantShaderValueBindings` 已将用户属性、脚本和动画接到材质 uniform，图像效果、模型和文本路径均有调用。个别旧注释与函数体不一致，本计划以函数体为准。

本阶段负责公共数值类型、对象查询与普通输入契约。粒子、动画、动态几何体、媒体等 API 的运行时状态分别由对应阶段负责，不能只在 JS 侧补一个返回默认值的函数。

## S-01：数学类型及返回值

官方定义：[Vec2](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/Vec2.html)、[Vec3](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/Vec3.html)、[Vec4](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/Vec4.html)、[Mat3](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/Mat3.html)、[Mat4](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/Mat4.html)。

现有宿主约第 780—1016 行定义 `Vec2/Vec3` 和少量 `Mat4` 行为，没有 `Vec4/Mat3` 构造器。`Mat4` 仅有构造、`translation` 和 `fromArray`；`translation()` 返回普通对象，缺少文档所定义 Vec3 的方法。其他 native 矩阵返回路径还需与该表示逐项对齐。

- [ ] 建立逐成员清单：构造器、静态函数、实例函数、参数重载、角度单位、返回类型、是否修改接收者。
- [ ] 实现缺失的 `Vec4`、`Mat3`，补齐向量距离等方法和 `Mat4` 的构造、乘法、变换、逆矩阵、分解与复制功能。
- [ ] 统一公共数学实现，由运行时宿主和属性求值入口共同使用；避免维护两份独立的嵌入式 JS 定义。
- [ ] 对齐骨骼、图层、附件和相机 API 的矩阵输入输出，验证非均匀缩放、旋转与平移组合的实际含义。矩阵布局和乘法顺序应有明确证据后再确定。
- [ ] 对 `WEMath/WEColor/WEVector` 做成员与参数审计，在已有函数基础上补缺；不要把已有颜色转换与方向转换模块重写一遍。

待核验事项：当前 Mat4 参考页规定带参数的 `translation(position)` 不返回值；交互 puppet 教程中的部分写法与此存在疑点。不能直接把 setter 改成链式返回作为修复。先核验固定官方版本，记录文档差异；getter 返回 Vec3 的缺口可以独立处理。

## S-02：输入坐标与可写图层属性

官方定义：[CursorEvent](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/CursorEvent.html)、[IEffectLayer](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IEffectLayer.html)、[IImageLayer](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IImageLayer.html)。

`MakeCursorEventObject`（约第 4298 行）只构造 world/screen 位置与按键信息，没有 `localPosition`；`LayerValueType` 和 setter 分派没有完整的 `solid/perspective` 运行时属性。当前命中路径主要依据图层几何边界。

- [ ] 将 `localPosition` 接到对象实际坐标变换；图像局部坐标与图像尺寸约定一致，覆盖父子层、缩放、旋转和屏幕缩放。
- [ ] 将 `solid` 修改接到输入命中资格，将 `perspective` 修改接到实际绘制状态；不能只给代理对象增加一个 JS 属性。
- [ ] 明确鼠标进入/离开、按下/抬起/点击的分发对象以及图层销毁后的处理，遵循官方事件行为。
- [ ] 保留 [03 的 A-05](../03-puppet-animation/PLAN.md) 所需的命名 hit box 结果传递位置；命中区域解析与骨骼随动由 03 负责。

官方 CursorEvent 文档仅承诺 2D 场景的完整支持，Z 不使用。本阶段不自行扩展一个未经确认的 3D 拾取契约。

## S-03：图层、效果及材质对象接口

官方定义：[IEffect](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IEffect.html)、[IMaterial](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IMaterial.html)、[IEffectLayer](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IEffectLayer.html)。

宿主 `createEffectProxy`（约第 1182 行）有 `getAnimation/getMaterial/visible`；`createLayerProxy` 有纹理与骨骼动画查询，但没有完整 `getEffect/getEffectCount`。`NativeGetEffectProperty` 没有名称读出，`getMaterialCount` 与 `transformAttachmentToTexture` 也没有实际公开路径。

- [ ] 实现按名称/索引查询效果、效果数量、效果名称和材质数量，保证查询到的是实际运行对象。
- [ ] 利用已存在的附件与变换数据，实现 `transformAttachmentToTexture` 返回 Mat3；覆盖跨层附件、composition 目标和效果纹理空间。
- [ ] 按官方类继承关系整理 image/text/model/effect 层可见成员，统一 JS 的 `get/set/has` 与 native 分派依据，避免声称存在却无法执行的成员。
- [ ] 保留已有材质参数绑定，核对读取、赋值、颜色/向量返回类型以及动态创建/销毁后的代理身份。
- [ ] 将效果批量赋值和函数执行交给 [05 的 R-04](../05-rendering/PLAN.md)，将相机/场景专有属性交给 R-03；本阶段不持有这些领域状态。

## 验收与交付

- 交付按类列出的 API 对照清单，标明实现入口及交由其他阶段完成的成员；不按字符串数量计算支持率。
- 用已有官方脚本验证 Vec/Mat 运算及骨骼、附件返回对象可继续参与运算；同时检查属性求值和逐帧执行入口。
- 在有变换的图层上验证 `localPosition`、`solid` 和效果查询；日志能同时关联脚本对象和实际场景对象。
- 复查已有材质脚本、用户属性和动画绑定仍实际更新 uniform。
- 不新增测试代码；实现后运行仓库已有 scene 检查，并把需要画面对照的项目交给 [07](../07-integration-validation/PLAN.md)。
