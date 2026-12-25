# 03：动画事件、骨骼模拟与形变

[返回总计划](../PLAN.md) · 前置：[01](../01-script-runtime/PLAN.md)

## 已有能力

[WPPuppet.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPPuppet.cpp) 与 [WPPuppet.hpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPPuppet.hpp) 已实现骨骼姿态、动画层和混合；宿主有骨骼名称/索引查询、本地/世界变换读写以及动画结束回调。

[WPMdlParser.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPMdlParser.cpp) 已解析附件、部件与遮罩，[WPSceneParser.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/SceneParser/WPSceneParser.cpp) 和 [MaskedDrawRenderer](../../../producer/third_party/wallpaper-scene-renderer/src/VulkanRender/MaskedDrawRenderer.cpp) 有对应绘制路径。基础模型、骨骼动画、附件和 clipping masks 不属于整项重建范围。

## A-01：命名动画事件

依据：[Timeline animation events](https://docs.wallpaperengine.io/en/scene/timeline/animationevents.html)、[AnimationEvent](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/AnimationEvent.html)。

[WPPropertyAnimation.hpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPPropertyAnimation.hpp) 保存曲线与播放模式，没有命名事件序列。Puppet 结构已有 `v4_events/events`，解析器已经填充，但运行时未将它们送到 `animationEvent`；宿主导出回调列表也缺少该回调。已有 `addEndedCallback` 只解决结束通知。

- [ ] 给属性动画保留命名事件数据，确认 puppet 不同事件载荷到公开事件对象的映射。
- [ ] 将命名事件接到所属图层的脚本回调，保留属性回调所需参数与返回值规则。
- [ ] 明确时间区间跨越事件的判定，核验 Single/Loop/Mirror、倒放、暂停、seek、跨多个事件和整段跳跃的行为。
- [ ] 核验同帧多个事件的顺序，以及事件中创建/销毁图层、停止/切换动画时的对象生命周期。
- [ ] 让事件采样与动画姿态使用同一播放时钟；不要依靠全局帧号另建一套调度。

验收使用文档现有的“动画中途触发声音”等场景，同时记录事件名、所属层、动画时间和回调顺序。

## A-02：动画层生命周期与 root motion

依据：[IAnimationLayer](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IAnimationLayer.html)、[IModelLayer](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IModelLayer.html)、[Animation mixing](https://docs.wallpaperengine.io/en/scene/puppet-warp/animationmixing.html)。

宿主有 `getAnimationLayer/getAnimationLayerCount`，内部 `createAnimationLayer` 名字用于包装已有索引，不是公开的动态创建接口。公开创建/销毁和 `playSingleAnimation` 尚未接通，`rootmotion` 也没有脚本属性路径。

- [ ] 实现按名称或配置创建动画层、按公开支持的身份形式销毁，以及单次结束自动移除。
- [ ] 将创建、混合参数更新、结束通知和移除交给动画层管理模块；JS 对象只引用层身份。
- [ ] 对齐模型与图像 puppet 的共有方法和各自属性，避免两套生命周期实现。
- [ ] 核验 root motion 的资源表示、实际位移提取及与世界变换的关系，再实现文档默认启用与可切换控制；不能只添加同名布尔值。
- [ ] 验证淡入淡出、层优先级、权重、暂停/速率与 A-01 事件之间的关系。

## A-03：骨骼模拟、约束与 IK

依据：[3D simulation](https://docs.wallpaperengine.io/en/scene/models/simulation.html)、[Bone constraints](https://docs.wallpaperengine.io/en/scene/puppet-warp/boneconstraints.html)、[Inverse kinematics](https://docs.wallpaperengine.io/en/scene/puppet-warp/inversekinematics.html)、[Interactive puppet](https://docs.wallpaperengine.io/en/scene/puppet-warp/interactive.html)。

明确断点：`WPMdlParser.cpp` 约第 1545 行读取骨骼模拟 JSON 后丢弃。`applyBonePhysicsImpulse` 的当前 JS 签名只接收骨骼与一个向量，native 将该向量直接加到局部位移，未保存速度、角速度或模拟状态；`resetBonePhysicsSimulation` 缺失。

- [ ] 保存并解析真实模拟配置，建立与骨骼、父子关系和动画驱动姿态关联的类型化状态。
- [ ] 根据已核验语义实现文档中的约束、链条、弹性运动和 IK；先闭合各配置参数、单位、求解顺序和时间推进规则，再选择实现结构。
- [ ] 分离动画采样、约束求解与姿态提交的职责，明确它们与脚本骨骼写入的先后关系。具体顺序以官方核验结果决定。
- [ ] 实现线性/角冲量、可选骨骼目标和重置接口，让冲量影响模拟状态；重置范围与时间点按官方行为执行。
- [ ] 处理图层重建、暂停、场景时间变化、父节点运动和变更骨骼变换时的模拟状态生命周期。

验收采用已有 jelly/IK/3D 模拟场景：拖拽释放后能按配置继续运动并收敛，动画与物理同时作用时骨骼、附件和遮罩保持一致。不能以脚本可直接设置骨骼位置证明物理已经实现。

## A-04：形变、混合规则与纹理通道

依据：[Blend shapes](https://docs.wallpaperengine.io/en/scene/puppet-warp/blendshapes.html)、[Blend rules](https://docs.wallpaperengine.io/en/scene/puppet-warp/blendrules.html)、[Texture channels](https://docs.wallpaperengine.io/en/scene/puppet-warp/texturechannels.html)。

当前没有完整的 blend shape 数据、权重求值及公开 get/set 接口。解析出的 `blend_curves/scalar_curves` 也没有完整消费路径。字段名字不能单独证明它是顶点形变、父节点混合还是纹理通道，需逐项核验载荷。

- [ ] 明确并保存 blend shape 的目标数据和索引，接通动画/脚本权重以及 `getBlendShapeIndex/getBlendShapeWeight/setBlendShapeWeight`。
- [ ] 确认形变与蒙皮的作用顺序、受影响顶点属性及上传方式，复用现有网格/蒙皮资源管理。
- [ ] 解析和执行 blend rules 的约束与父节点混合，核对与普通层混合的区别。
- [ ] 将纹理通道、通道顺序和透明度控制接到材质/绘制输入，核验写入 alpha 时与遮罩及合成的组合。
- [ ] 对每一种载荷记录“读取—状态—求值—绘制”消费者；没有消费者的已解析字段仍属于未完成项。

## A-05：命名命中区域

依据：[Interactive puppet](https://docs.wallpaperengine.io/en/scene/puppet-warp/interactive.html)、[CursorEvent](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/CursorEvent.html)。

当前 CursorEvent 没有 `hitBox`，输入命中没有使用 puppet 的命名区域。

- [ ] 确认命名区域资源格式、所属骨骼和空间，保留其数据并随最终姿态更新。
- [ ] 在命中检测中返回实际区域名，通过 01 的事件边界送入 `CursorEvent.hitBox`。
- [ ] 核验多个区域重叠、区域外点击、遮挡和层可见性时的选择行为；用实际官方交互结果决定规则。

## 验收与交付

- 按 A-01—A-05 分别提供现有场景、参数、日志和画面结果；普通动画通过不能替代物理或形变验收。
- 覆盖动画事件触发粒子/声音、物理骨骼带动附件、形变结合 clipping masks 等组合。
- 新资源数据改变持久化解析结果时按 00 的版本规则更新缓存定义。
- 使用仓库现有检查，不新增测试代码。需要官方画面对照和性能记录的项目进入 [07](../07-integration-validation/PLAN.md)。
