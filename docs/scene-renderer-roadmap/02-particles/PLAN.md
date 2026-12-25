# 02：粒子组件、系统语义与脚本控制

[返回总计划](../PLAN.md) · 前置：[00](../00-baseline/PLAN.md)、[01](../01-script-runtime/PLAN.md) 的公共代理接口

## 已有能力

[WPParticleParser.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/WPParticleParser.cpp) 已实现基础初始化、运动、颜色/尺寸/透明度变化、振荡、湍流、涡旋、控制点吸引和部分 remap。

[ParticleRenderPlan.h](../../../producer/third_party/wallpaper-scene-renderer/src/Particle/include/Particle/ParticleRenderPlan.h) 与 [WPSceneParserParticle.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/SceneParser/WPSceneParserParticle.cpp) 覆盖 Sprite、SpriteTrail、Rope、RopeTrail 四种绘制器，也有多绘制器、历史数据与预热路径。[ParticleSystem.cpp](../../../producer/third_party/wallpaper-scene-renderer/src/Particle/ParticleSystem.cpp) 已有控制点、鼠标关联、静态及事件子系统。它们不应列为整项缺失。

## P-01：补齐初始化器

依据：[官方初始化器文档](https://docs.wallpaperengine.io/en/scene/particles/component/initializer.html)。源码入口为 `genParticleInitOp`，约第 213—345 行。

| 已有分派，共 9 类 | 尚缺分派，共 7 类 |
| --- | --- |
| Color random、Lifetime random、Size random、Alpha random | HSV color random、Color list |
| Velocity random、Rotation random、Angular velocity random | Inherit control point velocity、Position offset random |
| Position around control point、Turbulent velocity random | Position between control points、Remap initial value、Inherit value from event |

- [ ] 为缺少的组件建立字段到类型化配置的映射，并实现各自初始化行为；确认属性名称、单位和取值方式后再接入分派。
- [ ] 统一出生时刻的初始化顺序和源数据：控制点速度、父粒子事件值、序列位置、初始值与当前值分别有明确来源。
- [ ] 核对初始化 remap 的全部输入/输出选择器、范围映射和条件，不复用持续运算器时混淆初值与当前值。
- [ ] 使用组件注册边界扩展解析和实现；组件算法不承担材质、脚本或发射器的职责。

本表统计的是分派种类，不表示已有 9 类的每个选项都已完成官方行为验证。

## P-02：运算器、碰撞与混合权重

依据：[官方运算器文档](https://docs.wallpaperengine.io/en/scene/particles/component/operator.html)。源码入口为 `genParticleOperatorOp`，约第 606—1188 行。

待补能力：

- [ ] Boids、Cap velocity、Maintain distance to control point、Maintain distance between control points、Reduce movement near control point。
- [ ] 持续的 Inherit value from event，以及现有 Remap value 尚未覆盖的选择器、输入函数与输出行为。
- [ ] Plane、Sphere、Bounds、Quad、Model 碰撞，连通所需的几何来源、坐标空间、碰撞响应和粒子事件。
- [ ] 通用 Operator blending：按文档定义的生效时间与权重控制各运算器。当前单独的 Alpha fade 并不实现这层通用语义。

实施顺序：先确定粒子状态及运算器输入输出，再补独立运动约束，随后接入碰撞几何，最后核验事件继承与多运算器组合。模型碰撞需要模型几何查询接口；不得在粒子模块自行重解析完整模型资源。

待核验项：碰撞响应的精确公式、多个运算器的执行与混合顺序、事件采样时刻。文档描述和名称确认不足以确定数值算法，应先核验再编码。

## P-03：发射器、Worldspace 与系统标志

依据：[Emitter](https://docs.wallpaperengine.io/en/scene/particles/component/emitter.html)、[General](https://docs.wallpaperengine.io/en/scene/particles/component/general.html)、[Control point](https://docs.wallpaperengine.io/en/scene/particles/component/control_point.html)。

当前仅有 `boxrandom/sphererandom` 发射器；图像图层发射器没有分派。`WPParticleObject.h` 定义了系统 Worldspace 标志（源码枚举拼写为 `wordspace`），没有进入其运行路径；控制点的 worldspace 转换则已经存在。

- [ ] 实现 Layer image 发射器，确认取样来源、区域、变换和初始颜色等字段语义；读取图层数据的职责由窄接口提供。
- [ ] 实现系统级 Worldspace：按官方行为处理出生空间、出生后的独立运动、系统移动/缩放以及子系统空间；覆盖与控制点 Worldspace 的交叉情况。
- [ ] 对照资源实际字段补全系统标志消费清单，特别是实例覆盖开关；未确认编码的标志先记录为待核验，不凭位序猜含义。
- [ ] 核对已有 periodic、delay、duration、one-per-frame、prewarm 与新发射器的组合，避免引入第二套发射时钟。

## P-04：完整粒子脚本控制

依据：[IParticleSystem](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IParticleSystem.html)、[IParticleSystemInstance](https://docs.wallpaperengine.io/en/scene/scenescript/reference/class/IParticleSystemInstance.html)。

宿主的粒子属性只有部分直接绑定；缺少完整 `instance` 对象、控制点引用和即时发射接口。`NativeHasLayerMember/NativeLayerCall` 的 `play/pause/stop/isPlaying` 分派针对声音，不能据此算作粒子播放实现。

- [ ] 实现 `instance` 的文档属性和控制点引用，使脚本修改进入实际系统状态；保留已有 `instanceoverride` 加载路径。
- [ ] `play()` 恢复发射或重新启动已结束的发射；`pause()` 停止产生新粒子，已有粒子继续模拟；`stop()` 同时停止发射并清空现有粒子。
- [ ] `isPlaying()` 反映仍在发射或仍有粒子模拟；`emitParticles(count)` 在暂停/停止状态下也按要求立即发射。
- [ ] 统一脚本命令与模拟更新的提交点，核验回调中触发子系统、控制点修改和停止命令的执行次序。
- [ ] 把粒子事件有效数据传给子系统初始化器/运算器；已有 eventspawn/eventdeath/eventfollow 调度继续由原系统负责。

## 验收与交付

| 场景类型 | 需要观察的结果 |
| --- | --- |
| HSV/色表、控制点速度、初值 remap | 出生数据与后续状态可从日志对应，参数修改实际生效 |
| Boids、距离约束、限速、混合权重 | 单独生效及组合顺序符合已核验规则 |
| 五类碰撞 | 接触、响应和事件都发生在正确空间；移动控制点/模型后仍一致 |
| 图像发射器、系统与控制点 Worldspace | 系统移动时，已出生粒子与新粒子的行为可区分 |
| 播放/暂停/停止/即时发射 | 粒子数量、发射状态和 `isPlaying` 返回值对应 |
| 四绘制器、子系统、预热、音频反应 | 已有路径与新增组件组合后仍可运行 |

使用现有官方资源与本地场景记录对照，不新增测试代码。实现后运行仓库现有 scene 检查，性能记录进入 [07](../07-integration-validation/PLAN.md)。组件存在的判定必须包括运行时状态变化，不能以解析器接受了名称结束验收。
