# Console-Renderer 引擎复查与修复记录

> 复查日期：2026-12-16。旧评审针对 9,458 行版本；本次开始时 [render_engine.h](include/render_engine.h) 已有 11,211 行。以下按当前实现归类，旧评审原文保留在末尾，旧行号仅用于追溯。

## 结论

最影响画面和程序稳定性的剩余问题是：裁剪路径不统一、指针随容器变更失效、动态几何只抽样检测、点光源使用正交阴影，以及部分异常采样和解析输入。现在这些路径都有针对性回归。复查也发现，线程池代际重置和异步差分帧排队在本次开始前已经存在，不应再按旧文档重复修复。

## 交互输出与几何接缝

- [村庄交互模式](src/village_demo.cpp#L650) 和压力演示开启 `set_skip_busy_frames(true)`。当输出线程已有排队帧时，当前帧仍完成光栅化和后处理，但[在编码前跳过提交](include/render_engine.h#L10054)，不会覆盖未写出的 ANSI 差分，也不推进历史。引擎默认保留逐帧交付，切换同步和退出仍需排空队列。渲染帧率不等于终端呈现帧率。
- [构网格](src/village_demo.cpp#L417) 时，用相邻方块已有的顶点切分合并长边，避免按 1/16 像素独立取整后在 T 形接点处漏绘。不通过扩张三角形或后处理填洞掩盖问题。
- 离屏诊断：统计四邻都有深度、中心无深度的像素。连续平面 100 个视角累计从 187 降为 0；仅村庄不透明几何的 40 个视角从 3,407 降为 8，关闭合并的参照同样为 8。孤立天空像素也可能来自真实缝隙，不能把这一计数等同于所有显示端瑕疵。

## ANSI 输出优化和草叶 SSAO 修正

终端路径实测：Big Village、Windows x64、MinGW Release AVX2/FMA、16 个工作线程（含主线程）。输出重定向至 NUL，关闭异步写以便逐帧取字节数。每档每种模式 3 轮，每轮预热 8 帧、采集 60 帧，7 档 × 3 场景 × 3 版本共 11,340 帧。下表是**相机运动时**的平均 ANSI 编码时间和每帧输出（十进制 KB），不含控制台写入、终端解析或显示。使用同轮重测的原版作比较，不与之前不同负载下的绝对耗时直接比较。

| 分辨率 | 原版 ms | 精确 ms | 紧凑 ms | 原版 KB | 紧凑 KB | 紧凑节省 |
|---|---:|---:|---:|---:|---:|---:|
| 240×80 | 0.119 | 0.085 | 0.092 | 70.7 | 41.3 | 41.6% |
| 400×120 | 0.271 | 0.094 | 0.094 | 179.8 | 88.4 | 50.8% |
| 640×160 | 0.149 | 0.163 | 0.124 | 355.2 | 159.3 | 55.2% |
| 960×240 | 0.265 | 0.267 | 0.221 | 845.1 | 355.1 | 58.0% |
| 1280×320 | 0.444 | 0.401 | 0.348 | 1552.8 | 652.0 | 58.0% |
| 1600×400 | 0.717 | 0.638 | 0.525 | 2479.0 | 1063.6 | 57.1% |
| 1920×480 | 0.947 | 0.852 | 0.777 | 3622.6 | 1594.5 | 56.0% |

- [编码器](include/render_engine.h#L4161) 将每 32 个字符合成一次变化掩码，合并跨掩码连续区间。短光标相对跳转和前景/背景复用减少转义序列；[调度](include/render_engine.h#L10009) 按有效行与字符数决定是否并行。静止场景实际写出从 16 字节降到 0，检查帧是否变化仍消耗 CPU。
- 引擎默认精确模式，村庄交互示例默认紧凑模式（`--ansi-tolerance 4`），可设 0 关闭。大幅压缩来自有界颜色复用，不是无损压缩。1920×480 下精确模式仅减少 0.06% 字节，运动编码耗时下降约 10%。精确模式 640×160 和 960×240 略慢，并非每档均加速。
- 单独解码回放 288 帧，覆盖 Unicode 四分块、连续跳列、掩码尾部和静止帧；与原编码的最终显示色相比，精确模式最大通道差 0，紧凑模式最大通道差 4。两组时间差分阈值均为 0。
- [草叶近景对比](grass_ssao_comparison.png)：只为村庄短草和高草的图集块 39、298、299 标记 `face_ao_opacity=102`（40%）。在逆深度预通道记录实际可见面的权重，降低作为遮挡物和接收面的影响，保持实心地面、建筑和其他镂空材质自身的参数不变。四个视角共 189,694 个草叶采样点，环境光可见度低于 0.5 的点从 73,189 降至 0；深度缓冲逐像素一致。

## 前一轮性能优化与新增功能

[示例](src/village_demo.cpp#L592) 使用 Big Village（128 个分块，267,508 个三角形），Windows x64、Ryzen 7 H 260、16 逻辑线程，MinGW GCC 15.2 Release、AVX2/FMA、FXAA、两盏直射灯、IBL，关闭阴影。优化前保留当时的可执行程序；优化后另启用 MinGW 的非对齐向量访存兼容选项。交替执行原版、优化版、优化版 + SSAO，各三轮。每轮每档预热 4 帧，计时 40 帧，表中为三轮平均帧时的中位数。这里的 FPS 是中位帧时的倒数，不含模型加载、ANSI 编码或终端输出。

| 分辨率 | 原版 ms | 优化后 ms | 帧时降低 | 开 SSAO 总 ms | 其中 SSAO ms | 开 SSAO FPS |
|---|---:|---:|---:|---:|---:|---:|
| 640×160 | 3.573 | 2.425 | 32.1% | 3.028 | 0.860 | 330.3 |
| 960×240 | 4.425 | 3.245 | 26.7% | 4.641 | 1.427 | 215.5 |
| 1280×320 | 5.332 | 4.376 | 17.9% | 6.342 | 2.308 | 157.7 |
| 1600×400 | 5.995 | 5.308 | 11.5% | 8.699 | 3.211 | 115.0 |
| 1920×480 | 7.619 | 6.316 | 17.1% | 10.630 | 3.948 | 94.1 |

- **性能路径**：复用顶点流高水位容量，优先调度稠密分块，几何阶段剔除未覆盖像素中心的微三角形，避开完全遮挡的微三角形着色；特化粗糙非金属 PBR，合并普通与 SSAA 遍历及颜色/深度归约；复用终端编码暂存区，跳过未变化行。村庄统一白色改用每网格单色。
- **帧一致性**：关闭 SSAO 时，另取 5 档各 8 个固定视角，共 18,432,000 个像素。覆盖、逆深度完全相同。9 个像素的颜色有差异，最大单通道差 1/255。未以降低采样、关闭材质或降分辨率来获得上述结果。
- **环境光遮蔽**：[SSAO](include/render_engine.h#L9494) 默认开启。`VillageDemo` 打开交互演示，`VillageDemo --bench` 做离屏计时；两者都可追加 `--no-ssao` 关闭。示例使用半径 5、强度 1.35、12 个采样点。当前帧逆深度预通道、螺旋采样、深度保边滤波，作用于环境光和 IBL，不压暗直射光、自发光或 HUD。AVX2 按 8 个像素并行，边界与其他平台有标量路径。[整体对照](ssao_village.png) · [近景对照](ssao_detail.png)，由上到下依次为关闭、开启、可见度。
- **动态物体**：相同拓扑下保留前一帧顶点，对裁剪后的交点一起插值，按深度和透明测试通过的像素生成运动矢量。TAA、FXAA 与 SSAO 复用行调度器。
- **多光源**：每灯独立深度图缓存，未变化的灯复用，变更灯的所有面共用一次任务派发。阴影面投影前按网格包围盒裁剪。
- **验证范围**：见下表。新增运动矢量、拓扑变更、双灯缓存及预算、AO 深度不变、平面/天空、线程一致性、SSAA 与窄屏覆盖。

## 一、逐项核对

| 原条目 | 复查与处理 | 主要证据 |
|---|---|---|
| I.1 线程池重启 | 原已重置阶段计数。重启时再使分块尺寸缓存失效；反复从单线程切换到多个线程，比对输出。 | [launch](include/render_engine.h#L10560)、[renderer_test](tests/renderer_test.cpp) |
| I.2 异步差分 | 原已等待 pending 并在关闭异步时排空。补齐等面积换宽强制重绘、全量刷新只清可见区域。用管道逐字节比对异步、同步、重启前后的输出。 | [prepare_draw](include/render_engine.h#L4470)、[composite_frame](include/render_engine.h#L10009)、[platform_test](tests/platform_test.cpp) |
| I.3、III.3 裁剪 | 统一六平面齐次裁剪；新顶点按同一交点权重插值 UV、法线及四分量切线。直接拒绝非有限位置；完整内部三角形保留快速路径。 | [clip_polygon](include/render_engine.h#L4956)、[geometry_test](tests/geometry_test.cpp) |
| I.4 采样、索引、光栅 | 原已有基础 LUT/IBL 保护、32 位 batch ID、虚析构。补齐损坏缓存、极端 LOD、空纹理、异常索引及每面颜色语义；共享边函数统一用 64 位建立，验证范围后进 SIMD，覆盖偏置不影响重心插值。 | [Texture](include/render_engine.h#L339)、[颜色索引](include/render_engine.h#L1842)、[RasterEdges](include/render_engine.h#L5977) |
| I.5 ID 与指针 | 原已有分组 ID，但容器扩容和压缩会搬动对象。改为独立分配及跨实例、跨类型的组号，未删除对象的地址不变。手工构造的 `group_id == 0` 范围仍为位置语义。 | [SceneObjects](include/render_engine.h#L3261) |
| II.1–3 POSIX | 原已有 peek 缓存、EOF、短写及信号处理。改用 `poll` 读取可用输入，避免切换共享描述符上的非阻塞标志；不覆盖宿主的自定义及忽略信号处理。测试使用管道和真实伪终端。 | [console_init](include/render_engine.h#L2135)、[platform_test](tests/platform_test.cpp) |
| II.3–5 Windows | 原已使用 `srWindow`。补充光标状态保存、UTF-8 写入分块、重定向、焦点判断、重新聚焦后的坐标基线；右键拖到边界时回中，普通移动不锁鼠标。 | [平台封装](include/render_engine.h#L2135)、[controller](include/render_engine.h#L5666) |
| II.6–8 平台和编码 | 原已有 MSVC ARM64 `__yield`、内联箭头状态、转义 ESC 和非 REP 输出。补充 MinGW GCC 的 AVX2 栈对齐及未优化构建回退；位扫描使用 C++20。 | [平台分支](include/render_engine.h#L72)、[CMake](CMakeLists.txt) |
| III.1 Hi-Z | 不再抽查首、中、末三个顶点。引擎独占的几何复用指纹，交给调用方的可变网格检查完整顶点、索引、UV、面片和透明遮罩；同一遮罩每帧只检查一次。改用完整 AABB 外接球，投影变化和 TAA 抖动不复用旧遮挡。 | [场景指纹](include/render_engine.h#L8935)、[视锥剔除](include/render_engine.h#L9871) |
| III.2 阴影 | 多盏点光源使用独立六面透视立方体图，双面投影、透视正确的 Alpha 裁剪和共用 2×2 PCF。保留外部提供的正交阴影图兼容路径。 | [采样](include/render_engine.h#L1981)、[阴影生成](include/render_engine.h#L9390)、[shadow_test](tests/shadow_test.cpp) |
| III.3 灯光与颜色 | 主相机管线不再按灯数均摊环境项或直射项；Blinn-Phong 的颜色、灯光与雾在线性空间合成，再曝光、可选 ACES、sRGB 编码和统一 Bayer 抖动。手工提供的预着色三角形默认保留原数值语义。 | [几何分批](include/render_engine.h#L5046)、[光栅测试](tests/raster_test.cpp) |
| III.3 抗锯齿 | SSAA 和 TAA 采用线性光平均。渲染器按相机矩阵、抖动和逆深度重投影，拒绝越界、深度不匹配和背景样本，配合邻域钳制。普通顶点运动保留历史；镜头参数、灯光或拓扑变化时重建历史；单独调用 `Screen::apply_taa` 不具备相机信息。 | [SSAA](include/render_engine.h#L4531)、[TAA](include/render_engine.h#L4723) |
| III.4 模型与图像 | 空格、缩进、长行和 CRLF、16 位图像已有基本支持。新增 OBJ 位置/UV/法线复合索引、缺失法线与材质回退、坏面整面拒绝；P2/P3/P5/P6 共用限界解析，校验样本与截断。 | [LoadOBJ](include/render_engine.h#L3853)、[parser_test](tests/parser_test.cpp)、[texture_test](tests/texture_test.cpp) |
| III.5 FPS、变换、界面 | 原已有 FPS 赋值和正半径、`std::numbers`。忽略无效帧时间；修正任意中心旋转、负缩放绕序、切线及 SoA 恢复。控件按实际图层和字体布局，绘制文字前景和背景，点击匹配可见边框。 | [FPS](include/render_engine.h#L4498)、[变换](include/render_engine.h#L8613)、[screen_test](tests/screen_test.cpp) |
| IV.1–3 架构与 API | 保持单头文件发行；相机入口复用投影/分批核心，消除重复边函数和阴影采样；抽离魔方并去掉跨实例动画状态。引入 `render_engine` 命名空间、作用域 AA、`normalize_xyz()`、离屏输出；保留兼容别名和旧公开函数。 | [引擎 API](include/render_engine.h#L3131)、[魔方示例](example/rubik_cube.h)、[使用说明](README.md) |
| IV.4 性能 | 帧级特效预计算和直接绘制 FPS 原已存在。大单网格投影一次，再按三角形切分到多个工作线程；多网格仍按三角形数量加权分片。阴影按面和条带切分；旧的单三角形 PBR 入口复用线程局部缓存。 | [几何调度](include/render_engine.h#L10175)、[PBR 入口](include/render_engine.h#L8389) |

## 二、验证与复现

```sh
cmake -S . -B build-review -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-review --parallel
ctest --test-dir build-review --output-on-failure
cmake --build build-review --target VillageDemo
```

每个测试程序只包含声明，与 [独立实现单元](tests/engine.cpp) 链接；Release 测试显式开启断言。回归包含 65,537 个连续变色批次、1/2 个顶点跨裁剪面、透明遮罩实时修改、线程池重启、相机移动、等像素数换宽、离屏输出及异步差分管道。

| 实测配置 | 结果 |
|---|---|
| Windows x64 / MinGW GCC 15.2，Release，AVX2/FMA，栈重对齐 | 8/8 通过；加入向量非对齐访存兼容选项后，光栅测试另连续 50 次通过 |
| Windows x64 / MSVC 2022，Release，AVX2 | 8/8 通过 |
| Windows x64 / MinGW GCC 15.2，Debug，SSE2 回退 | 8/8 通过 |
| WSL Ubuntu x86-64 / GCC 15.2，Release，AVX2/FMA | 8/8 通过 |
| WSL Ubuntu x86-64 / GCC 15.2，关闭 SIMD，ASan、UBSan、float-cast-overflow | 8/8 通过，测试期间未报告错误 |

构建与 API 说明见 [README](README.md#ambient-occlusion-shadows-and-motion)。SSAO 只利用当前视野内的深度，无法表示屏幕外遮挡，透明预通道以基础级遮罩为近似。

## 三、兼容性和未覆盖范围

- [使用说明](README.md) 给出离屏渲染和构建参数。`AA` 改为作用域枚举，原来依赖整数隐式转换的代码需显式转换；默认保留常用全局名字，可定义 `RENDER_ENGINE_NO_GLOBAL_ALIASES` 关闭。Windows 平台层仍需系统头。`Vec3` 仍表示整数向量，`Vec4` 是浮点四分量；需要保留 `w` 时用 `normalize_xyz()`。
- [魔方辅助类](example/rubik_cube.h) 需另行包含，`control` 改为实例方法。网格、灯光指针在其对象被删除、清空或渲染器销毁后失效。必须在两帧之间修改场景；不可从另一线程并发删除正在绘制的对象。
- TAA 支持相机和物体运动；顶点身份应保持稳定，同索引代表全新物体时需手工重建历史。直接改材质、法线或环境贴图时请调用 `invalidate_history()`；修改纹理像素后还需重建 mip。
- 开启阴影后默认前 4 盏灯投影；可用 `set_shadow_light_limit()` 调整。立方体图按每面计分辨率，六面 1024² 浮点深度约 24 MiB；相同边长的存储是单面图的六倍。
- 保留单头文件、旧版公开接口、独立的 SSE2/AVX2 着色循环和标量 UV 路径；未做全部模板去除或所有路径向量化。OBJ 仍以扇形拆分多边形，非通用凹多边形三角化器。
- 没有 ARM64 编译器或硬件，未实测 ARM64、Windows Terminal 跨标签页焦点及鼠标回中。POSIX 宿主自行安装信号处理器时仍应负责在退出前恢复终端。

---

<details>
<summary>历史评审原文（基于旧版，不代表当前未修清单）</summary>

# `include/render_engine.h` 代码评价与问题清单

> 评审对象：[include/render_engine.h](include/render_engine.h)（共 9,458 行）

## 总体评价

`render_engine.h` 作为一个零外部依赖的 C++20 终端软光栅 3D 引擎，功能覆盖相当完整：实现了基于 Tile 的多线程渲染管线、SoA 三角形存储、SSE2/AVX2 SIMD 光栅化、带 Kulla-Conty 多重散射与 Split-Sum IBL 的 Cook-Torrance GGX PBR、Shadow Map、Hi-Z、Unicode 2×2 四分块终端输出及增量差分编码。

但随着功能不断堆叠进单个头文件，目前存在不少**真实的并发/内存安全 Bug、跨平台逻辑缺陷、渲染管线正确性问题，以及严重的架构膨胀与代码重复**。以下按严重程度分类整理主要问题：

---

## 一、严重 Bug、并发与内存安全问题

1. **线程池重启时 `phase_epoch` 未重置，导致越界访问 / 数据竞争**
   - [L9032-L9055](include/render_engine.h#L9032-L9055) 中 `worker_loop` 每次启动都将局部 `my_epoch` 初始化为 `0`，而 `launch()` / `shutdown()`（[L9152-L9192](include/render_engine.h#L9152-L9192)）从未重置成员 `phase_epoch`。
   - 一旦运行中调用 `set_thread_count()`（[L8115-L8121](include/render_engine.h#L8115-L8121) 内部会 `shutdown()` 再 `launch()`），新线程刚启动就会发现 `phase_epoch != 0`，立即执行上一帧残留的 `phase_kind` 并递增 `phase_done`，轻则和主线程并发读写、提前结束下一阶段屏障，重则在线程数调大时越界访问 `worker_geoms[id]`。

2. **异步 I/O 丢帧直接破坏终端差分渲染**
   - `draw_band`（[L3338-L3342](include/render_engine.h#L3338-L3342)）每帧都会把 `prev_buffer` 更新为当前帧；而 `composite_frame`（[L8803-L8814](include/render_engine.h#L8803-L8814)）中当 `io_thread` 来不及消费上一帧时，`io_pending_buf.swap(screen.output_buf)` 会静默覆盖丢弃中间帧的增量 diff。
   - 结果是终端直接把第 N+2 帧基于第 N+1 帧算出的增量覆盖到第 N 帧上，在第 N+1 帧变化但第 N+2 帧不变的像素上产生**永久残影**（若首帧全量清屏被覆盖更严重）。
   - 此外，运行中调用 `set_async_io(false)` 后主线程直接走 `screen.show()`，并未等待 `io_thread` 写完 `io_active_buf`，会导致两线程交错写入控制台产生乱码。

3. **近平面裁剪（1 顶点在前 / 2 顶点在后）导致法线与切线错位**
   - `project_and_bin_slice`（[L4071-L4113](include/render_engine.h#L4071-L4113)）和 `project_and_bin_slice_soa`（[L4456-L4552](include/render_engine.h#L4456-L4552)）用 `cvn == 3` 判断三角形“未被近平面裁剪”，进而直接取原顶点 `ia/ib/ic` 的法线与切线。
   - 但当三角形 **1 个顶点在近平面前、2 个顶点在后**时，`near_clip`（[L4735-L4752](include/render_engine.h#L4735-L4752)）输出的同样是 `cvn == 3`，且顶点已是**新生成的交点并发生了顺序重排**。这会把错误的原顶点法线/切线贴到裁剪后的顶点上；而 2-in/1-out（`cvn == 4`）则会直接退化成 flat shading，靠近物体时明暗跳变。

4. **多处 NaN / 越界 / 整数溢出与 UB 风险**
   - **NaN 触发查表/纹理越界崩溃**：
     - `PBRTables::linear_to_srgb_255`（[L619-L627](include/render_engine.h#L619-L627)）：`x` 为 `NaN` 时会穿透 `<= 0` 和 `>= 1` 两个判断，`(int)f` 变成 `INT_MIN`，直接越界读 `lin_to_srgb255[i]`。
     - 纹理采样（[L338-L340](include/render_engine.h#L338-L340)、[L651-L653](include/render_engine.h#L651-L653)、[L783-L785](include/render_engine.h#L783-L785)、[L842-L844](include/render_engine.h#L842-L844)、[L860-L861](include/render_engine.h#L860-L861) 等）：只做了 `std::min(..., w - 1)` 没做下界钳制，UV 为 `NaN` 或负值会越界；且 `sample_linear_rgb` / `sample_linear_rgb_lod` 只检查 `pixels.empty()` 而未检查 `pixels.size() < width * height`。
     - `EnvironmentIBL::sample_prefiltered`（[L1149-L1160](include/render_engine.h#L1149-L1160)）未检查 `prefilter[m].data.empty()`（`sample_irradiance` 检查了），传入未初始化的 `EnvironmentIBL` 会崩溃。
   - **索引与容器越界 / 截断**：
     - `mesh.colors[ti]`（[L3763](include/render_engine.h#L3763)、[L4030](include/render_engine.h#L4030)、[L4422](include/render_engine.h#L4422)、[L4655](include/render_engine.h#L4655)）未检查 `colors.size()`，手工构造 `Mesh` 若颜色数小于索引数会直接越界；而 `auto_color`（[L2407-L2420](include/render_engine.h#L2407-L2420)）只认 `size == 1 / n/3 / n/6`，传每索引颜色（`size == n`）反而输出全黑。
     - `ScreenTriangleSoA::batch_id` 是 `uint16_t`（[L1974](include/render_engine.h#L1974)、[L4460](include/render_engine.h#L4460)），单个 worker slice 超过 65,535 个 batch（例如每三角形变色的大网格）时静默回绕串材质。
   - **光栅化有符号整数溢出**：
     - `run_shadow_strip`（[L8241-L8260](include/render_engine.h#L8241-L8260)）全程用 32 位 `int` 算 `area2` 和 `w0_row`，大尺寸平面/近光源三角形容易溢出导致背面剔除反转或阴影丢失。
     - `scan_draw_binned_impl`（[L5142-L5177](include/render_engine.h#L5142-L5177)）中 `(int64_t)(B.x - A.x)` 先做了 32 位减法再转 64 位；且 `edge_fits_i32` 中三个 `llabs(...)` 相加本身也可能 64 位溢出翻负；同时由于没有做视锥左右上下裁剪，超大投影坐标在 `fast_round_to_int`（`_mm_cvtss_si32`）中会饱和到 `INT_MIN`。
   - **多态基类缺少虚析构函数**：`Screen` 有虚函数且被 `TileScreen` 公有继承（[L1736-L1774](include/render_engine.h#L1736-L1774)），却没有 `virtual ~Screen() = default;`。

5. **`ID` 句柄设计缺陷与悬空指针**
   - `add_meshes / remove_meshes / get_meshes`（[L9194-L9257](include/render_engine.h#L9194-L9257)）返回的 `ID` 仅仅是 `std::vector` 的下标范围 `[begin, end)`。
   - 调用一次 `remove_meshes(id1)` 执行 `vector::erase` 后，排在后面的所有 `ID` 都会**全部错位失效**（再调用 `get_meshes(id2)` 或 `remove_meshes(id2)` 会读到/删错别的网格）；并且之后调用 `add_meshes()` 触发扩容会让先前 `get_meshes()` 返回的裸指针 `Mesh*` 全部悬空。`lights` 同理。

---

## 二、平台抽象层与跨平台兼容性问题

1. **POSIX `kbhit()` 与 `getch()` 混用 `read(STDIN_FILENO)` 和 `stdin` 缓冲**（[L1612-L1637](include/render_engine.h#L1612-L1637)）
   - `kbhit()` 用 `read(STDIN_FILENO, &c, 1)` 读出字节后调用 `ungetc(c, stdin)` 放进 C 标准库缓冲，而紧接着的 `getch()` 又直接调 `read(STDIN_FILENO, &c, 1)` 绕过 `stdin` 缓冲。结果首字节丢失、`getch()` 阻塞等待第二次按键；且 `char c` 未初始化，遇到 EOF 返回栈垃圾值。
2. **POSIX `console_write()` 忽略部分写与 `EINTR`**（[L1608](include/render_engine.h#L1608)）
   - 单帧 ANSI 缓冲很容易超过内核管道/TTY 缓冲上限，单次 `write()` 可能只写出部分字节，不循环写完会截断转义序列导致终端花屏。
3. **异常退出时无法恢复终端状态**
   - Linux 下 `console_init`（[L1552-L1578](include/render_engine.h#L1552-L1578)）关闭了 `ICANON | ECHO` 且只注册了 `std::atexit(console_restore)`，未捕获 `SIGINT`/`SIGTERM`，用户按 `Ctrl+C` 退出后终端将永久失去回显与光标。Windows 端也未保存/恢复原 `ConsoleMode` 与 `OutputCP`。
4. **Windows `console_get_size()` 误用最大窗口尺寸**（[L1581-L1592](include/render_engine.h#L1581-L1592)）
   - 使用了 `dwMaximumWindowSize` 而非当前可见窗口 `srWindow`，并且每帧调用 `SetConsoleScreenBufferSize()` 强制撑大缓冲区，在非全屏窗口中会出现滚动条、画面越界和算力浪费，且与 Linux `TIOCGWINSZ` 语义不一致。
5. **Windows 输入捕获未检查窗口焦点 + 鼠标顶边卡死**
   - `GetAsyncKeyState` / `GetCursorPos`（[L1643](include/render_engine.h#L1643)、[L1656](include/render_engine.h#L1656)）在控制台失焦甚至最小化时仍会响应键鼠；且相机视角用屏幕绝对坐标差值，光标碰到显示器边缘后就转不动了。
6. **Windows ARM64 编译报错**：`cpu_pause`（[L73-L74](include/render_engine.h#L73-L74)）对 `_M_ARM64` 写了 GCC 内联汇编 `__asm__ __volatile__("yield" ...)`，MSVC 不支持（应使用 `__yield()`）。
7. **多 TU 下的 ODR 违背**：在声明区定义了文件作用域 `static int s_arrow_dx, s_arrow_dy`（[L1520-L1521](include/render_engine.h#L1520-L1521)），又被外部链接的 `inline` 函数引用，多个 `.cpp` 包含时会产生 ODR 违背且各 TU 持有不同副本（应改为 `inline int` 或函数内 `static`）。
8. **源码中硬编码原始 `0x1B` 控制字节 & `REP` 序列兼容性**：
   - [L2984](include/render_engine.h#L2984)、[L3036](include/render_engine.h#L3036)、[L3052](include/render_engine.h#L3052)、[L3193](include/render_engine.h#L3193)、[L3357](include/render_engine.h#L3357)、[L8794](include/render_engine.h#L8794) 等处直接写进了裸二进制 `0x1B`（ESC），而前面 [L1539](include/render_engine.h#L1539) 用的是 `\033`。裸控制字节在编辑器和 diff 中不可见，极易被格式化/复制破坏。
   - `write_spans_raw`（[L2976-L2989](include/render_engine.h#L2976-L2989)）用了 `CSI Pn b`（`REP` 重复字符），在部分旧终端和终端复用器上不被支持，会直接丢空格导致画面错位。

---

## 三、渲染管线、光照与解析器缺陷

1. **Hi-Z 遮挡剔除在动态场景下错误剔除**
   - `render_frame`（[L8558-L8566](include/render_engine.h#L8558-L8566)）和 `frustum_cull`（[L8676-L8710](include/render_engine.h#L8676-L8710)）仅在**相机移动**时清空 Hi-Z（而且 `prev_cam_*` 与 `hiz_prev_*` 存了两份重复状态）。如果相机静止而遮挡物移动、旋转或被 `remove_meshes()` 删除，残留的上一帧深度会把新露出的物体错误剔除。
   - 另外 `hiz_update()`（[L9302-L9313](include/render_engine.h#L9302-L9313)）不仅是死代码，而且对清零后的 `hiz_buffer` 判断 `if (iz < hz)` 永远为假，根本无法工作。

2. **Shadow Map 存在多处视觉与逻辑瑕疵**
   - **光源模型矛盾**：阴影渲染用正交投影（从 `lights[0]` 看向所有 mesh 中心平均值 `sc`，[L8506-L8526](include/render_engine.h#L8506-L8526)），但着色阶段按**点光源**计算；光源位于场景内部时，阴影方向与光照完全对不上，且光源后方物体不产生阴影。
   - **缺失 Alpha 镂空与背面阴影**：`run_shadow_strip`（[L8233-L8243](include/render_engine.h#L8233-L8243)）启用了背面剔除且不做 `has_alpha` 裁剪，单面薄片会漏光，带透明通道的树叶/栅栏会投下实心矩形阴影。
   - **PBR 路径阴影偏移且无 PCF**：[L1484](include/render_engine.h#L1484) 为了非 PBR 路径的 2×2 PCF 减去了 `0.5f`，而 PBR 路径（[L7514-L7525](include/render_engine.h#L7514-L7525)）直接用 `(int)su` 做最近邻采样（不仅偏 0.5 纹素，还漏判了 `su < 0`，导致 `(-1, 0)` 被截断成 `0`）。

3. **光栅化与着色管线细节问题**
   - **缺少 Top-Left 填充规则 & 远平面裁剪**：所有光栅化器都用 `(w0 | w1 | w2) >= 0`，共享边像素会被相邻三角形重复绘制；三角形级也未裁剪 `z > w` 的远平面。
   - **Blinn-Phong 光源能量随灯数衰减**：[L3687](include/render_engine.h#L3687)、[L3921](include/render_engine.h#L3921)、[L4318](include/render_engine.h#L4318) 把 `ka/kd/ks` 全部乘以 `1 / light_count`，多加一盏微弱补光灯会把主灯亮度直接砍半。
   - **色彩空间与后处理不统一**：Blinn-Phong 在非线性 sRGB 上直接做 ACES Tone Mapping 且雾效放在 Tone Mapping 之后；三条着色路径（非贴图 / 贴图 UV / PBR）的 Bayer 抖动系数各不相同（`+0.5`、`*1.5` 截断、`*4.0 + 0.5`）；`SSAA` 和 `TAA` 都在 sRGB 空间直接平均且向下截断导致画面略偏暗。
   - **`TAA` 缺少重投影/运动矢量**：`apply_taa`（[L3488-L3532](include/render_engine.h#L3488-L3532)）仅对同坐标历史帧做固定 50% 混合，相机或物体运动时必然严重拖影；且 Halton 序列为了迁就整数 `Vec2` 被乘以 `1e6` 再除回来。

4. **OBJ / MTL / PPM / PGM 解析器过于脆弱**
   - **带空格文件名直接失败**：`sscanf(line, "mtllib %1023s", mtl_path)`（[L2718](include/render_engine.h#L2718)）遇空格截断——连仓库里自带的 `assets/big_village/Big Village.mtl` 都无法正常加载；且 `Ka/Kd/Ks/Ns/v/vt/usemtl` 的 `sscanf` 格式串缺少前导空格，遇到行首缩进就静默解析失败。
   - **面解析缺陷**：`f` 行末尾若带 `#` 注释，`parse_int` 返回 `0`，`obj_vert_idx(0)`（[L2678-L2682](include/render_engine.h#L2678-L2682)）返回 `0` 静默混入 0 号顶点；忽略 `vn` 法线；行缓冲写死 4096 字节。
   - **PPM / PGM 头解析 Bug**：[L282](include/render_engine.h#L282) 与 [L453](include/render_engine.h#L453) 用单个 `fgetc(fp)` 吞空白，遇到 Windows `\r\n` 会把 `\n` 当成首个像素字节导致整图错位 1 字节；且不支持 `maxv > 255` 的 16-bit Netpbm 格式。

5. **其他功能性小 Bug**
   - **`Screen::get_fps()` 永远返回 `0`**：[L1747](include/render_engine.h#L1747) 返回 `Screen::fps`，但 `calculate_fps`（[L3367-L3390](include/render_engine.h#L3367-L3390)）只更新了 `fps_display` 字符串，从未给 `fps` 赋值（`counter_t`/`fps_sum`/`fps_count` 也都是死变量）；且 `bm == 0` 时除零输出 `inf`。
   - **`Transform` 系列副作用**：`Transform::scale`（[L7956](include/render_engine.h#L7956)）在 `s < 0` 时会把 `bounding_radius` 乘成负数破坏剔除；`translate/rotate/scale` 都只调用 `m.vx.clear()` 却不再 `sync_soa_vertices()`，导致动态物体永久退化出 AVX2 8-wide 顶点投影路径（同时 `vy/vz` 残留旧内存）。
   - **`Layer2D` / `TUI` 半成品**：`composite_to`（[L8066-L8076](include/render_engine.h#L8066-L8076)）完全忽略 `ch`/`bg`/`has_text`；`Label / Button`（[L8079-L8095](include/render_engine.h#L8079-L8095)）尺寸硬编码魔数 `960`/`330`，与 3×5 位图字体渲染尺寸对不上，导致按钮边框和点击区域错位。
   - `pi = 3.14159f`（[L83](include/render_engine.h#L83)）只有 5 位有效小数，与文件后文局部的 `3.14159265359f` 不一致（C++20 可直接用 `std::numbers::pi_v<float>`）。

---

## 四、架构、性能与可维护性问题

1. **巨型单文件 + 严重代码复制与模板膨胀**
   - `scan_draw_binned_avx2_impl`（[L5834-L6844](include/render_engine.h#L5834-L6844)）直接复制粘贴了 `scan_draw_binned_impl`（[L5134-L5824](include/render_engine.h#L5134-L5824)）约 650 行完整代码（含标量回退与 SSE2 尾部），仅在末尾追加 AVX2 循环。加上 `DoSmooth/DoShadow/DoPostFX/DoNormalMap` 排列组合，共实例化了 **40 份**巨型光栅化模板，严重拖慢编译并增加 I-cache 压力。
   - 大量旧实现未清理并与现行管线分叉：`Camera` 中并存 4 套投影/分块函数（`load`、`pre_project_*`+`bin_visible_triangles`、`project_and_bin_slice`、`project_and_bin_slice_soa`），外加 `Screen::apply_ssaa`、`Line::fast_draw`、`Triangle::scan_draw`、`Renderer::hiz_update` 等在 `Renderer` 内部早已弃用的路径。
   - 特定 Demo 类 `RubikCube`（[L2349-L2358](include/render_engine.h#L2349-L2358)、[L9316-L9456](include/render_engine.h#L9316-L9456)）被硬编码进了引擎核心头文件中，且内部大量使用 `static` 局部变量导致无法多实例。

2. **全局命名空间与宏污染**
   - 几乎所有核心类型与函数（`clamp`、`lerp`、`pi`、`Vec2/3/4`、`Mesh`、`Screen`、`Renderer`、`AA` 等）都暴露在全局命名空间，极易与 `std::clamp`/`std::lerp` 及宿主工程冲突；`enum AA` 未用 `enum class`，其枚举值 `SSAA` 与 `Screen::SSAA` 重名。
   - 实现段在全局作用域写了 `using std::max/min/vector/thread/...;`（[L2368-L2374](include/render_engine.h#L2368-L2374)），且声明区直接 `#include <windows.h>`，会污染包含该头文件的宿主代码。

3. **类型设计与 API 封装不合理**
   - `Vec3` 是 `int`、`Vec4` 是 `float`，语义反直觉且容易误截断；`Vec4::normalize()` 会强制把 `w` 清零（若误用于切线会丢掉 handedness）。
   - `Mesh::Cube/Plane/Sphere` 用位置聚合初始化 17 个字段的 `struct Mesh`，增删成员极易静默错位。
   - `Renderer` 未提供离屏渲染 / 单步渲染接口，甚至同仓库的 [src/village_demo.cpp](src/village_demo.cpp#L15-L17) 都被迫用 `#define private public` 强行侵入私有成员。

4. **几处明显的性能浪费**
   - `render_tile`（[L8880-L8889](include/render_engine.h#L8880-L8889)）在每个 Tile（每帧 64–512 次）重复构造 `RenderEffects` 并调用 `set_view_matrix()` 与 `precompute_shadow()`，本应每帧提前算一次。
   - 公开的 `Triangle::scan_draw_binned`（[L7690-L7721](include/render_engine.h#L7690-L7721)）遇到 PBR 三角形时，每画一个三角形就临时创建并销毁含 30 多个 `std::vector` 的 `ScreenTriangleSoA`，触发大量堆分配。
   - `composite_layers`（[L8741-L8749](include/render_engine.h#L8741-L8749)）仅为了在左上角画一行 FPS，却每帧清空并全屏遍历一个 `width * height * sizeof(Cell)`（32 字节/像素）的 `Layer2D` 缓冲。
   - 几何分片 `run_geom_slice`（[L8842-L8867](include/render_engine.h#L8842-L8867)）与阴影渲染（[L8529](include/render_engine.h#L8529)）按 Mesh 数量静态切分，单个大网格退化为单线程，且近处大网格和远处小网格负载不均；PBR 和贴图着色器目前仍全标量。

---

## 优先修复建议

1. **先修正确性与崩溃**：重置 `phase_epoch`（或让 worker 初始化 `my_epoch = phase_epoch.load()`）、修复异步 I/O 丢帧破坏 diff（例如有 pending 时不更新 `prev_buffer` 或等待/全量帧同步）、修复 `near_clip` 对 `normals/tangents` 的插值与 `cvn == 3` 误判、给 LUT/纹理采样和 `mesh.colors` 加上 NaN/边界保护、为 `Screen` 补 `virtual ~Screen()`。
2. **再修平台与工具链**：把裸 `0x1B` 替换为 `\x1b`、修复 Linux `kbhit/getch` 与 `write` 循环及信号恢复、修正 Windows `console_get_size` 使用 `srWindow`、消除 `s_arrow_dx/dy` 的 ODR 问题和 `_M_ARM64` 内联汇编。
3. **最后做减法与重构**：把引擎包进独立命名空间（例如 `namespace render_engine`）、移除 `RubikCube` 和废弃的旧光栅/投影路径、消除 SSE2/AVX2 大段重复代码、将 `ID` 改为稳定句柄（如 generational index），并补充离屏/自定义渲染步进 API。

</details>
