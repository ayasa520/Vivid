# Scene renderer 排期复核报告

调查日期：2026-09-19。本轮由三个只读子代理分别核查 C01–C25、C26–C50、C51–C76，主代理复核具体问题、原始目标、历史状态及 golden 统计方式。只新增本报告；不改实现、原排期、基线或测试，不构建、不捕获、不提交。

基准：父仓库 `e5532360ff0c78dfb7a9689a12c2f4a3f9501797`；renderer `12511af672ac6eabb977e31de9925de1132481f9`，调查开始时 renderer 工作树干净，父仓库有既存修改。本报告判断以当前源文件为准，历史验收结果仅作为历史证据，没有声称本轮重新运行过门禁。

## 结论

**不应继续把 C01–C76 当成必须依次完成的修复队列。** 原 WORKLIST:1582–1587 已明确这些是契约完整性工作包，不是已确认缺陷。大量条目把已经接受的普通行为与未覆盖的异常、特殊所有者、极端组合放在同一父项下，父项因此长期不能结束。

本报告的“暂不动”表示目前没有足够理由修改实现，不表示已经证明全域正确。“保留验证”要求一个具体输入和可判定结果，不再要求先追完所有间接调用、异常和生命周期分支。已完成分支保持其原验收边界。

### 有直接证据、应保留的实现问题

1. **C16：复制范围未按目标约束处理。** `src/VulkanRender/CopyPass.cpp:141–156,187–191` 使用完整源尺寸执行复制。历史 `history/2026-09-17-material-pass-input.md:103–107` 记录 960×540 源到 64×64 目标出现越界验证错误、设备丢失和发布超时；后来改用同尺寸输入，未解决此路径。问题存在的证据强于普通“缺覆盖”。不过，合法不等尺寸命令应缩放、裁剪还是拒绝仍需定向确认；不得直接猜一个算法，也不必等 C01 全部完成。历史失败发生于被排除的诊断输入，不能宣称已有真实壁纸因此失败。
2. **C47：脚本源码转换会改写字符串数据。** `src/ScriptHost/WPSceneScriptHost.cpp:631–654` 全文删除 `export `，没有词法边界。`export function update() { return "export value"; }` 会变成返回 `"value"` 的函数。`src/WPScriptRuntime.cpp:41–73` 有相同问题，且仍全文删除严格模式文本。持久运行时的严格模式修复已经存在，不应重做；应处理两个入口的源码转换边界。本轮为直接源码证明，未运行新脚本复现。
3. **C 表外的诊断缺口：`console.log` 丢弃输出。** `src/ScriptHost/WPSceneScriptHost.cpp:5913–5915,8814–8816` 把 log/info 绑定到空函数。本地公开 `IConsole.md:11–13` 明确 log 应打印参数。它不证明画面错误，但直接妨碍后续“用日志调查”，值得作为小型独立问题保留；不应顺带重做全部 console API。
4. **C60：动态资产类型有显式不支持路径。** host:1920、1925 对字体和声音返回失败。这是明确能力缺口；直接传资产的合法类型及其默认配置仍需局部契约核对，不是已经复现的普通图层回归。
5. **C63.1：Vec4 构造缺失。** W:1816 有 31 次历史 ReferenceError，公开 Vec4 API 与当前注册缺口对应。原 fixture 改用四分量对象绕开输入，不是实现已修。
6. **C66：缺少 attachment-to-texture 查询。** 当前 layer facade/dispatch 没有对应方法，已有契约记录接口和矩阵结果。只补这一可识别 API 及其实际消费者，不扩成所有 parent/attachment 数学重做。
7. **C67：骨骼冲量接口只实施位移。** host:1289–1290 只转发 bone、impulse，没有 angular 参数；7380–7403 直接加平移。公开 IImageLayer.md:105–107 描述方向/角冲量作用于物理骨骼。语义简化和参数通路缺口明确，具体仿真算法仍需证据。

上述 `src/` 路径均相对于 `producer/third_party/wallpaper-scene-renderer/`；上述 `history/` 相对于 `we-official/catalog/mismatch/`。后文逐项提供其余证据位置。

### 应停止作为全局前置的工作

- **C01 的官方宿主全链路研究。** WORKLIST:16–33 记录累计 1,072 条 C01 调查记录，最新输入/helper 阶段为零缺陷、零修复、零运行时接受。当前下一步已经扩展到 UI JSON、Unicode、数值格式、流输出、回调重入和关闭所有权。这些可以保留为研究资料，但没有证明它们是 Vivid 渲染修复的共同前置。RGB/MAX/MIN 只保留实际图层、实际输出消费者对应的局部问题；不是声称整个 RGB 范围不适用。
- **已完成普通分支的重复验收。** C02、C03、C04.1、C04.2、C05.1、C06.1、C07.1、C07.2、C16.1、C46.2，以及后续 M55–M69 的已接受边界，不因父项仍 open 而重新实施。出现新回归证据再开启具体问题。
- **把文档页缺覆盖当成功能缺失。** COVERAGE-MATRIX 的 53 个 uncovered runtime pages 是页面关联数。`coverage_matrix.py:65–88` 按 fixture 的 docs 字段和 workshop marker 分类，并不检查页面每个方法或分支。因此 53 不是缺陷数，87 个 fixture-covered 页面也不是全功能正确证明。
- **把 golden 全绿当成官方一致。** `golden.py:529–584` 比较 Vivid 已接受基线的像素、结构轨迹和诊断变化。它适合防回归；基线自身存在的语义问题需要独立预期或对照才能发现。无需为了这次只读排期调查重跑全部捕获。

## 逐项核查

分类：**保留问题**＝当前有直接实现矛盾或保留的失败记录；**定向验证**＝有具体差异或实际消费路径，但结果/适用性未定；**暂不动**＝已实现的普通行为或纯穷尽研究，暂无改代码依据；**等待输入/可选**＝不占当前修复队列。一个父项可以同时包含不同分类。

以下表格 `W` 指 `we-official/catalog/mismatch/WORKLIST.md`，`S` 指 renderer 的 `src/`，`K` 指 `we-official/catalog/mismatch/contracts/`。行号是本次调查定位，属于证据入口，不是新增任务。

### C01–C25

| 项目 | 新处置 | 依据与边界 |
|---|---|---|
| C01 | 暂停大范围研究 | W:16、1705；只在具体 RGB 输入/消费者出现时恢复对应渲染分支，不以官方 UI 全链等价为前置。 |
| C02 | 已完成，不重做 | W:1711，同尺寸 reflected/nested 普通目标已验收。 |
| C03 | 已完成，不重做 | W:1712，变换 ancestry 已有修复和接受边界。 |
| C04 | .1/.2 不动；.3 合并具体 C16 验证 | W:1713–1716；追加命令组合不是另一批已确认缺陷。 |
| C05 | .1 不动；.2 研究池 | W:1717–1719；普通 cold 内容和首次呈现没有确立错误，不能擅自增加预绘制。 |
| C06 | .1 不动；.2 定向验证 | W:1720–1722；实际故障上报、重建和恢复后的输出值得验证。S/VulkanRender/VulkanRender.cpp:414–434 的 fault 状态明确停止后续提交；这本身不是恢复缺陷证明。 |
| C07 | .1/.2 和已修 .3 不动；.4 定向验证 | W:1723–1727；只保留切换、并发上传、最终 GPU 使用后的释放，不无限枚举所有资源。 |
| C08 | 暂不动 | W:1728，未物化/特殊 parent 缺完整覆盖，没有当前失败。 |
| C09 | 暂不动 | W:1729，attachment/reparent 全排列不等于已知问题。 |
| C10 | 暂不动 | W:1730，特殊 composition/shape snapshot 等待实际消费者。 |
| C11 | 并入资源更新验证 | W:1731，与 C24 的 reader/尺寸更新风险合并，不另开大包。 |
| C12 | 研究池 | W:1732，先有可达的 multi-hop/cycle 输入和行为预期再排。 |
| C13 | 暂不修 R01 | W:1733、2181；已有对照同样缺色，Vivid 独有缺陷未证实，停止重复同一首帧捕获。 |
| C14 | 定向验证 R03 | W:1734、2182；历史有重叠现象，publication 的贡献有证据，但正确显示预期仍不确定。 |
| C15 | 定向验证输入语法 | W:1735；S/WPJson.cpp:274 和 wpscene/WPEffect.cpp:226 使用严格 JSON；旧对照黑图不能证明另一语法正确生效。 |
| C16 | 保留复制问题 | CopyPass.cpp:156；不等尺寸历史失败见前文。其他命令排列分别举证。 |
| C16.1 | 已修，不重做 | W:1737，M52 原始 pass 输入解析已接受。 |
| C16.2 | 已修边界不动，其余研究池 | W:1738；M60、M62–M66、M68/M69 已接受。S/wpscene/WPEffect.cpp:85–124 有 typed 尺寸、记录准入与 clear 处理；零 scale、format/slot 等尚不能直接判 bug。 |
| C17 | 暂不重写上传 | W:1739；S/VulkanRender/ShaderDrawCore.cpp:1279–1306 上传独立于 uniform descriptor；indexed/special 仅保留定向风险。 |
| C18 | 暂不动 | W:1745；S/SceneParser/WPSceneParser.cpp:140–147、1596–1602 已有 sprite 尺寸处理。 |
| C19 | 暂不动 | W:1746；S/Scene/SceneImageSource.cpp:150–158 已更新 UV；padded/instanced 全组合缺验证不是缺实现。 |
| C20 | 低优先定向验证 | W:1747；S/SceneParser/WPSceneParser.cpp:1581–1586、1630 有 lit/reflected puppet 消费路径，先找具体差异。 |
| C21 | 等待特殊样本 | W:1748；S/SceneParser/WPSceneParser.cpp:1550、1569 特殊 chunk 路径不能靠穷举命名关闭。 |
| C22 | 与 C24 合并定向验证 | W:1749；S/Scene/SceneImageSource.cpp:141–163，纹理 predicate 变化是否需重选程序要有实际输入。 |
| C23 | 研究池 | W:1750；S/SceneParser/WPSceneParser.cpp:2750–2758 特殊 owner 有显式 autosize 排除，先证实支持契约再扩展。 |
| C24 | 定向验证 | W:1751；S/Scene/SceneImageSource.cpp:143–148 metadata-equal 早退与同 key 内容/sampler 变化相遇，但不能仅凭早退认定绑定陈旧。 |
| C25 | 分开产品输入与宿主研究 | W:1752；S/SceneParser/WPSceneParser.cpp:1002–1020 普通/system texture 已有消费；外部路径按实际场景验证，官方宿主快捷方式细节不作共同前置。 |

### C26–C50

| 项目 | 新处置 | 依据与边界 |
|---|---|---|
| C26 | 低优先定向验证 | S/Scene/SceneImageSource.cpp:61–79 已区分尺寸；R06 普通系统纹理不重做，异常尺寸没有新失败。 |
| C27 | 不重写 | S/WPMdlParser.cpp:1889–1921 已有 first-parent 和增量断环；K/puppet-masks.md:57–65 与之对应。缺 GPU 全覆盖不是缺算法。 |
| C28 | 样本触发验证 | S/WPMdlParser.cpp:2005–2034 已建立 mask range/order；重叠/动态输入的预期尚未确定。 |
| C29 | 普通已修，余项低优先验证 | S/VulkanRender/SceneToRenderGraph.cpp:1147–1166 已独立选择 depth；K/puppet-masks.md:93–117 保留 M31。 |
| C30 | 特殊程序研究池 | S/SceneParser/WPSceneParser.cpp:1232、WPMdlParser.cpp:1931–1945 有现有数据路径；不能由此判定 morph/bone-alpha 全支持或全有错。 |
| C31 | 暂不改采样 | K/puppet-masks.md:76–84；表示/采样差异有记录，但既定允许的细小边缘差异不应再成为必修任务。大面积漏遮罩另立问题。 |
| C32 | 保留动态 zoom 可达性验证 | S/SceneParser/WPSceneParserBindings.cpp:749–775 和 ScriptHost/WPSceneScriptHost.cpp:414–428 未登记 general.zoom，初始化在 WPSceneParser.cpp:2305；先确定 live 输入契约。 |
| C33 | 暂不动 | S/ScriptHost/WPSceneScriptHost.cpp:5406–5596、SceneWallpaper.cpp:527 已有 general 属性读写/消费；取消 literal×script×keyframe 全排列修复承诺。 |
| C34 | 优先定向调查 | K/camera-path-clock.md:43 保留 pose cubic 差异；S/Scene/Scene.cpp:245–247 位置/朝向线性，252–255 仅 zoom cubic。需要一个非恒定路径预期，不重做已修 clock。 |
| C35 | 并入 C34 | S/Scene/Scene.cpp:1018–1033 使用总时长取模和分段；overrun 正确契约未定，不能预称必错。 |
| C36 | 并入 C34 的适用性调查 | K/camera-path-clock.md:23–25 是 path-gated fade，不能推成所有场景启动淡入。 |
| C37 | 样本触发验证 | S/SceneParser/WPSceneParser.cpp:4475–4497 auto 选择最大面积来源；完整 bounds 预期未定，不猜应取 transformed union。 |
| C38 | 研究池 | S/SceneParser/WPSceneParser.cpp:2305、4490–4493；invalid/fill/pre-output 边界没有具体失败，普通 typed/zoom 不重做。 |
| C39 | 普通不动，特殊路由样本触发 | K/camera-orthographic-path-pose.md:25–35 已验 centered model/handoff；任意 ancestry 未验不自动变缺陷。 |
| C40 | 并入 C34/C35 | S/Scene/Scene.cpp:997–1010 已有 camera takeover pause；只选代表性切换/路径输入。 |
| C41 | 暂不动 | S/ScriptHost/WPSceneScriptHostMaterialObject.cpp:59–66 有独立 JS 对象保持枚举顺序；未证明另一顺序是接口保证。 |
| C42 | 并入 C07 生命周期验证 | S/ScriptHost/WPSceneScriptHostMaterialObject.cpp:45–56、79–87 已有引用/GC；具体替换后的 alias 才值得核实。 |
| C43 | 研究池 | 同文件:140–190、226–260、283–288 已有 descriptor/integrity；Proxy 和 readonly 的额外适用性未定。 |
| C44 | 定向单位/转换验证 | S/ScriptHost/WPSceneScriptHost.cpp:1587 和材质对象:162–189 已有转换；仅对实际 getter/hook 差异做输入。 |
| C44.1 | 暂不修 | W:1781 观察 90 写入、弧度读回；尚未证明 getter 应读回 90。 |
| C45 | 普通不动 | K/material-array-descriptors.md:7–24 已接受普通数组不暴露成员；S/WPShaderParser.cpp:399–415、538–554 有反射，不臆造数组脚本 API。 |
| C46 | 不保留笼统修复包 | S/ScriptHost/WPSceneScriptHost.cpp:1179–1201、1227–1230 有现有 image/text API；其他 owner 先证明应支持。 |
| C46.1 | M56–M61 不动，余项样本触发 | W:1784；普通选择、名称、bulk、clear 和 destroy-callback 边界已接受；后续 admission/topology 也不能按旧 remainder 重做。 |
| C46.2 | 完成，不动 | W:1785，M55；当前 getEffect/getEffectCount 已实现。 |
| C46.3 | 暂不修 | W:1786、S/ScriptHost/WPSceneScriptHost.cpp:1488；thisObject 是 layer 的观察尚无相反预期。 |
| C47 | 保留源码转换问题 | S/ScriptHost/WPSceneScriptHost.cpp:631–659、8632；S/WPScriptRuntime.cpp:41–73，详见前文静态例子。完整模块语义另算。 |
| C48 | 特定路由验证，取消全项重写 | S/VulkanRender/SceneToRenderGraph.cpp:1079–1103 有 explicit FBO 和 inherited composition 的分离；需要具体错误的 final geometry 输入。 |
| C49 | 并入 C07/C48 | 同文件:947–962、1097–1099、1162–1164 随 child route 传递 alpha policy；没有简单“全局开关未恢复”的证据。 |
| C50 | 暂不动 | S/VulkanRender/ShaderDrawCore.cpp:751、RenderTargetOps.cpp:20、46；格式差异和未启用 stencil 不能直接判 bug，K/08-depth-state.md:14–20 的普通深度已修。 |

### C51–C76

| 项目 | 新处置 | 依据与边界 |
|---|---|---|
| C51 | 当前桌面范围不动 | K/11-closed-invariants.md:34 已固定桌面 divisor=1；编辑器/非桌面另需产品适用性。 |
| C52 | 字体样本触发验证 | S/WPTextLayer.cpp:887 使用 Pango，不同字体引擎不是错误证明；需具体字体、文本、AABB。 |
| C53 | 彩色字体定向验证 | S/WPTextLayer.cpp:1306 图集只保留 coverage；彩色字体 RGB 是具体能力风险。1528–1622 已有多页，不按缺多页排修。 |
| C54 | 研究池 | W:1799，透明文本/深层/遮罩组合没有当前失败；已有 source/target 分离不重做。 |
| C55 | 暂不穷举设备 | W:1800 已接受 2/4/1/2；S/SceneWallpaper.cpp:668 有 AA 更新，需要实际 attachment 故障才开启。 |
| C56 | above-range 样本验证 | S/SceneParser/WPSceneParser.cpp:1075 已有 HDR family；M17/M24 普通文本不重做。 |
| C57 | 保留 HDR 链风险核实 | S/SceneParser/WPSceneParserPostFx.cpp:284 的目标未显式指定 float 格式；须继续核实默认格式、实际分配和显示输出能力，当前不能直接判定最终格式错误。 |
| C58 | 暂不改生命周期 | W:1803 尚未定另一生命周期契约；S/SceneWallpaper.cpp:656 已有 quality 更新和 graph rebuild。 |
| C59 | 症状触发验证 | S/SceneParser/WPSceneParserPostFx.cpp:261–274 有 Bloom 参数消费；已修阈值不重做，核实具体延迟/颜色问题。 |
| C60 | 保留能力缺口 | S/ScriptHost/WPSceneScriptHost.cpp:1920、1925 显式拒绝字体/声音 asset 创建。需以对应资产类型的合法输入明确准入和配置，不泛化成 createLayer 全坏。 |
| C61 | Proxy 样本验证 | 同文件:1395、1884 已有普通 hook 顺序/asset 归一化；只追具体 getter/receiver 副作用。 |
| C62 | 缩为序列化 builtin 风险 | 同文件:1394–1403、1443、1709；conversion catch 已有，后续 parse/再次 stringify 可触发覆盖后的 builtin。需定向输入，不预称异常全错。 |
| C62.1 | M67/M69 不动 | 同文件:9257、9466 区分新实例初始化与真实通知；回调内创建和 removed-key 独立核实。 |
| C63 | 按具体缺 API 拆分 | S/WPScriptRuntime.cpp:356、387 已有 Vec2/Vec3，host:985 有 Mat4；取消全 prototype/coercion 乘积排期。 |
| C63.1 | 保留 Vec4 缺口 | W:1816 保留 31 次 ReferenceError；当前无对应构造注册。公开 Vec4 文档明确 API，修复范围先限构造和已知材质消费者。 |
| C64 | 研究池 | S/ScriptHost/WPSceneScriptHost.cpp:7340、K/local-bone-setters.md:44；有限输入已修，奇异/无效输入待实际需求。 |
| C65 | 具体动画输入验证 | S/ScriptHost/WPSceneScriptHost.cpp:1118 已有 animation layer API；W:1818 是组合调度研究，没有新运行失败。 |
| C66 | 保留缺失方法 | K/05-composition.md:13 有 transformAttachmentToTexture 契约；host:1257–1290 和 native dispatch 无对应实现。应针对调用/结果矩阵补齐，不重开全部 ancestry。 |
| C67 | 保留物理语义缺口，先定准行为 | host:7380–7403 只把 impulse 加到位移；公开 IImageLayer API 还包含 directional/angular impulse。当前简化明确，不能猜单位、积分及约束算法。 |
| C68 | 真实点击偏差触发验证 | W:1821、S/WPShaderValueUpdater.cpp:371；已接受 projected-box，不自动要求三角形拾取。 |
| C69 | 可选决策，移出必修队列 | W:1822；raycast、法线优化、C++ 加速须测量后决定。 |
| C70 | 保留原授权等待 | W:1833；缺 live receiver 对照不是已知 bug，本轮不请求或执行原播放器操作。 |
| C71 | 等实际 Pudding 样本 | W:1834、1915；不以随意 mesh 代替，不把未测成本称性能缺陷。 |
| C72 | 定向音量曲线验证 | S/Audio/SoundManager.cpp:92、Audio/miniaudio-wrapper.hpp:278–282 当前 clamp 后线性混音；K/sound-volume.md:46 尚未闭合另一曲线到实际 mixer，不能直接改平方。 |
| C73 | 等空间音频输入 | 同 mixer:278 当前 master/channel 路径；距离衰减的适用性和预期未定。 |
| C74 | 启动修复不动，逐样本原子性研究延期 | S/Audio/SoundManager.cpp:44–57 保留 publication gate；K/sound-volume.md:56 的 R04 已接受。 |
| C75 | 设备/重载症状触发验证 | S/Audio/SoundManager.cpp:278、285 有卸载/mute 生命周期；无当前残音或切设备故障见证。 |
| C76 | 文档状态整理，非代码任务 | K/11-closed-invariants.md:26、36 不允许把未证明项当 mismatch；旧标签不构成改代码理由。 |

## 原范围的去向

原目标包含 A01–A14、R/P 项和契约来源，不能仅把 C 表变短后漏掉它们。以下是去向，不宣称这些大领域已完整验收。

| 原领域 | 本报告去向 |
|---|---|
| A01 模型反射 | 已接受普通模型保持；C07/C42 生命周期定向验证；C70 等原有输入/授权。 |
| A02 反射和特效历史 | C02/C03 和 C04 已修部分保持；优先 C16 copy，其他组合按症状开启。 |
| A03 文本颜色 | 已修标准范围保持；above-range 归 C56/C57。 |
| A04 清除、同步、输出 | C05.1/C06.1 保持；C06.2/C07.4 仅实际故障/重载路径验证。 |
| A05 general 脚本 | 普通注册保持；C32 动态 zoom 单独验证，C33 不穷举。 |
| A06 投影 | R05 保持；C34 相机算法优先核实，C37/C38/C68 有样本再开。 |
| A07 相机释放 | 已修释放/clock 保持；C34–C40 合并代表性输入。 |
| A08 图像来源 | R06/M22 等保持；C22/C24 同 key 更新定向验证，特殊程序研究池。 |
| A09 puppet | 普通遮罩/发布保持；C01 宿主研究停止作前置，C27 不重写，C67 保留物理能力缺口。 |
| A10 依赖顺序 | R01 未证明 Vivid 独有错误，不擅改排序/预绘制；资源更新归 C24。 |
| A11 composition/membership | 已修普通部分保持；C66 缺 API 保留，其余按实际场景验证。 |
| A12 shape/material | M55–M69 已修保持；C44 单位、C47 源码转换、C63.1 Vec4 分开。 |
| A13 runtime creation | C60/C63.1/C66/C67 保留能力缺口；C61/C62 钩子行为仅定向验证。 |
| A14 命令/文本 | C16 copy 保留；C53 彩色字体、C57 HDR 只列具体风险，已修 depth/clear/publication 不重做。 |
| 音频 companion | M12/R04 保持；C72 曲线定向验证，C73/C75 等真实空间/设备样本。 |

R01/C13 暂不派修；R03/C14 保留有界对照问题。R02 是已解决的内部候选回归；R04、R05、R06 均有接受记录，不因历史标题再次入队。依据 W:2181–2184、2248 起及 2163。

P01.2/P01.3 的模型数据 API、替换和普通生命周期保持已实现状态（W:1913–1914）；P01.4/C71 等实际 Pudding 样本。C69 的精确拾取、法线优化和加速是可选决策，不自动升级为完整支持前置。

## 建议的新执行队列

**当前只保留七个有具体实现依据的条目，而不是 76 个“待修 bug”。** 七个条目包括六个 C 项及 console 诊断缺口；其证据强度不同，不能统称七个已运行复现的故障。

| 顺序 | 项目 | 下一步需要得到什么 |
|---|---|---|
| 1 | C16 不等尺寸复制 | 明确合法输入和缩放/裁剪/拒绝契约，消除既存越界路径；不等待 C01。 |
| 2 | C47 源码转换 | 保持字符串/注释数据及已修 strict 行为，统一核对解析期和持久运行期。 |
| 3 | console.log | 恢复既定日志语义，使后续具体调查可观测；不引入新框架。 |
| 4 | C63.1 Vec4 | 确认构造/分量和一个真实材质消费者，处理已有 ReferenceError。 |
| 5 | C60 资产创建 | 先确定字体/声音合法创建输入，再补相应 owner 初始化/资源路径。 |
| 6 | C66 texture-space 查询 | 明确参数和矩阵结果，在实际 attachment 消费者上收口。 |
| 7 | C67 物理骨骼接口 | 先调查方向/角冲量及更新时序；此项工作量较大，不以直接位移冒充完成。 |

**另保留少量验证候选，按真实壁纸影响选择，不要求全部跑完才做上述修复：** C34 相机 pose 插值优先；C32 动态 zoom、C06.2/C07.4 恢复与重载、C22/C24 同 key 资源更新、C53 彩色字体/C57 HDR、C72 音量曲线随后。C14/C15/C44.1/C62 等保留明确问题描述，出现对应输入时核实。多个 C ID 指向同一生命周期或相机输入时合并一次验证，不重复排期。

每次只要求回答“哪个合法输入、哪个当前行为、哪个期望、哪个实际消费者”。没有实现矛盾、失败见证或产品必需能力缺口的条目留在研究池；不自动派修，也不写成已验证无缺陷。新的修改仍按其实际范围执行原有门禁和基线审查，不通过降低门禁来缩短排期。

本报告未覆盖原 2026-09-05 roadmap 的全部独立粒子/媒体等能力清单；那些不是此次 C01–C76 复核的新发现，也不能仅凭旧清单认定仍缺失。旧执行入口和历史全部保留，本报告提供重新排期依据，不冒充全 renderer 完成证明。

## 调查交付核对

- C01–C76 每个主编号均有处置，现有子项 C04.1–.3、C05.1–.2、C06.1–.2、C07.1–.4、C16.1–.2、C44.1、C46.1–.3、C62.1、C63.1 也均有去向。
- 三个子代理只读，主代理复核了 copy、源码转换、console、资产拒绝、骨骼冲量、相机插值及登记证据。
- 没有新运行验收、截图、基线晋升或原播放器操作；所有历史通过/失败均标为历史证据，静态矛盾与未定风险分开。
- 只交付本报告，不修改原 WORKLIST 的状态，不提交或修改生产代码。
