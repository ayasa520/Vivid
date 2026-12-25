# 04：动态资源、用户纹理与纹理变体

[返回总计划](../PLAN.md) · 前置：[01](../01-script-runtime/PLAN.md)

## 已有能力与模块边界

当前有 TEX 解析、普通模型和材质加载、纹理动画、视频纹理解码/播放、文本排版与绘制，也有部分动态 image/particle/effect 图层创建。已有实现入口包括 [WPTexImageParser.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPTexImageParser.cpp)、[VideoTextureCache.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/Vulkan/VideoTextureCache.cpp)、[WPTextLayer.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPTextLayer.cpp) 和 [TextPass.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/VulkanRender/TextPass.cpp)。

本阶段让缺失资源从公开配置进入这些运行时模块，并补齐其生命周期。平台路径解析与用户选择由 producer 负责，场景资源类型及运行时消费由 scene renderer 负责。

## T-01：从字体、声音资产创建图层

依据：[IEngine](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IEngine.html)、[IAssetHandle](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IAssetHandle.html)、[ITextLayer](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/ITextLayer.html)、[ISoundLayer](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/ISoundLayer.html)。

[WPSceneScriptHost.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/ScriptHost/WPSceneScriptHost.cpp) 的 `MaterializeAssetHandleConfig`（约第 1841 行）对 `.ttf/.otf` 和 `.mp3/.wav/.ogg` 明确返回不支持。静态文本/声音已有实现，缺少的是动态资产到图层的完整创建路径。

- [ ] 对齐资产句柄的资源类型、默认配置与用户传入配置，将字体和声音资产接到对应图层构建器。
- [ ] 复用静态文本的字体、排版、材质、效果与脚本绑定；声音复用已有音频资源和播放控制。
- [ ] 对齐创建后立即访问属性、绑定脚本、重排层级及销毁的行为；以稳定资源/图层身份关联句柄和运行时对象。
- [ ] 逐类核验目前动态创建矩阵，包括 model、image、particle、effect、text、sound。代码把 `models/` 资产归入 image 配置并不足以证明全部 3D 动态创建语义，保留具体结论待核验。

原始图片文件不能直接替代官方所要求的图像模型资源；不要把当前对原始图片路径的拒绝自动计为动态 image 能力缺口。

## T-02：IModelData 与动态几何体

依据：[IScene](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IScene.html)、[IModelData](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IModelData.html)、[动态模型教程](https://docs.wallpaperengine.io/en/scene/scenescript/tutorial/models.html)。

宿主的 scene 方法没有 `createModelData/destroyModelData`，也没有 `IModelData.applyData/replaceData` 的 native 消费者。现有 SceneMesh/SceneVertexArray 可用于底层资源管理，但并不等于公开 API 已实现。

- [ ] 实现文档定义的 shape、顶点格式、索引与材质配置，保存资源身份及多个图层的引用关系。
- [ ] `applyData` 更新已有形状数据，按文档保持长度和格式；进入逐帧上传路径。
- [ ] `replaceData` 支持改变格式、缓冲长度和形状集合，遵循允许的回调时机以及文档的移除语义；不要把资源重建塞进普通逐帧更新路径。
- [ ] 将动态数据接到模型创建、材质绑定、实际绘制和显式销毁；核验多图层引用同一资源时的行为。
- [ ] 明确 JS/native/GPU 所有权、更新提交点及使用中的缓冲释放时机；复杂同步和生命周期写详细英文注释。

## T-03：外部用户图像/视频纹理

依据：[Texture user properties](https://docs.wallpaperengine.io/en/scene/userproperties/texture.html)。

现有链路中，[vivid_scene_project.hpp](../../../producer/src/renderers/scene/vivid_scene_project.hpp) 将文件/目录纹理属性作为字符串传入；[WPMaterial.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/wpscene/WPMaterial.cpp) 的 `WPUserTextureBinding::FromJson` 保存 name/type；材质加载会用用户值替换纹理名。随后 TEX 解析仍按 `/assets/materials/<name>.tex` 查找，未形成外部 PNG/JPEG/视频资源的完整读取路径。

[SceneWallpaper.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/SceneWallpaper.cpp) 的用户属性更新进入脚本通知，但没有同等的材质用户纹理重绑定链路。媒体封面与嵌入 TEX 的视频已有特殊资源路径，不能据此证明外部用户纹理已完成。

- [ ] 定义 producer 到 renderer 的纹理资源契约，区分场景内资源与用户选择的图像/视频；由明确的资源解析接口提供内容和身份。
- [ ] 接入实际图像解码或视频流，传递尺寸、格式、颜色/alpha 信息；复用现有上传和视频播放模块。
- [ ] 实现运行时用户属性变化到纹理重新解析、材质绑定和引用更新的链路。
- [ ] 按文档核验目录选择等属性的实际值语义，区分“选了目录”和“已经提供一张可用纹理”；不凭路径形状猜类型。
- [ ] 覆盖场景切换、共享纹理、多屏引用及视频暂停/恢复期间的替换；资源关闭和 GPU 释放由资源所有者执行。

## T-04：纹理变体组与合成

依据：[Texture variants](https://docs.wallpaperengine.io/en/scene/userproperties/texturevariant.html)。

当前资源模型中没有完整的变体组、条件选择与合成执行路径。纹理格式中的 component 标志不能直接视作变体功能。

- [ ] 从实际资源确认变体元数据位置和编码，保留组、选项、条件、模式与纹理引用。
- [ ] 通过 checkbox/combo 用户属性驱动组内选项；组内一次选中一个选项，无选项命中时显示基础纹理。
- [ ] 实现 Replace 与 Alpha-blended，以及多组按官方规则组合的行为；确认同时满足多个条件时的选择顺序后再编码。
- [ ] 保持文档要求的基础纹理与变体的类型/分辨率关系，并覆盖视频变体的播放与资源切换语义。
- [ ] 接通用户属性变化到变体结果的更新。本能力按官方契约由用户属性控制，不添加文档未提供的 SceneScript 控制入口。

## 验收与交付

| 能力 | 完成证据 |
| --- | --- |
| 动态文本/声音 | 从注册资产创建、使用、排序、销毁；文本实际绘制、声音实际播放 |
| 动态模型数据 | 逐帧更新和回调内结构替换均进入 GPU 绘制；引用与销毁顺序有记录 |
| 用户纹理 | 外部图像/视频初次加载及运行中选择变更均实际刷新材质 |
| 纹理变体 | 基础项、组内互斥、多组、透明叠加和视频行为分别记录 |
| 资源生命周期 | 重复创建/替换/销毁与切换场景后，资源引用和内存占用能解释 |

实现改变持久化资源数据的解释时更新对应缓存版本；不能在命中后修补记录。使用已有检查和现有场景，不新增测试代码。文本视觉细节、视频时序及多屏组合验收统一进入 [07](../07-integration-validation/PLAN.md)。
