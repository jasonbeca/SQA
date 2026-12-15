# SQA 版本说明

**版本**: 1.2.3
**日期**: 2026-12-09
**平台**: Windows x64 / Linux x86_64
**技术栈**: C++20, Qt 6.5+, CMake 3.24+

---

## 1.2.3 更新说明

- **新增 `Ref` 模式（参考块样点分析）**：
  - 在主菜单 `&Mode`（紧邻 `Prediction` 之后）、底部模式切换与右键菜单中新增 `Ref` 模式（中文 `参考块 (Ref)`）；
  - **Intra 帧 / Intra 块**：仅显示对应划分网格（CU 与 DT PU 划分），不显示帧内预测模式/箭头/色度模式文字，且右击不可用、底部 `Details` 按钮自动置灰禁用；
  - **P/B 帧 Inter 块**：主图展示 Inter 模式与 MV 信息；右击进入参考块 Details，展示滤波后参考帧对应 Y/Cb/Cr 的原始整像素矩阵——整像素 MV 时为精确 `W×H`，分数 MV 时按 SVAC3 插值抽头自动扩展边界（Luma 8-tap 左3右4/上3下4，Chroma 4-tap 左1右2/上1下2）并以亮黄框 `#f5eb23` 标出核心 `W×H` 区域，图像边界越界样点按规范钳位并在提示中标明；
  - **前后向分离展示**：双向预测（`PRED_BI`）分两行分别展示前向 `Forward (L0)` 与后向 `Backward (L1)` 参考像素；AWP 分两行展示 `AWP Cand 0` 与 `AWP Cand 1` 及其权重；支持 Affine、ETMVP、SBTMVP、MVAP 子块粒度提取。
- **清理 `Reconstruction` 模式 `Pic/Block` 逻辑**：
  - 移除原用于查看参考帧整图样点的 `Pic/Block` 按钮、整帧 Details 路径及相关边界标记渲染代码。

---

## 1.2.2 更新说明

- **Prediction 子块展示颗粒度对齐（SBTMVP & ETMVP）**：
  - **SBTMVP（2×2 象限子块）**：修复将 4 个 `(W/2) × (H/2)` 象限按底层 4×4 SCU 存储平铺渲染的问题，主画布子块绿框、MV 箭头、点击高亮与 Details 区域均按 2×2 四个 `(W/2) × (H/2)` 象限展示（4 象限 MV 全部一致时仍合并为整 CU 单箭头）；
  - **ETMVP（8×8 子块）**：对齐 CModel `MIN_ETMVP_MC_SIZE = 8` 与 Core `predictEtmvpPBlock` 的 8×8 运动补偿颗粒度，主画布子块绿框、MV 箭头（取每个 8×8 子块左上角 SCU 的运动）、点击高亮与 Details 区域及尺寸标签均改为按 `8×8` 展示；
  - **Details 色度与标签修复**：Inter 子块模式下 Details 色度分量区域尺寸按亮度子块区域等比减半（不再硬编码 2×2），并显示实际子块尺寸而非写死 `4x4`。
- **Windows 打包依赖完善**：
  - `build-installer.ps1` 增量解析并拷贝 MSYS2/UCRT64 传递依赖 DLL，补齐插件运行时所需动态库。

---

## 1.2.0 更新说明

- **B 帧（B slice）解码正式支持**：
  - Main Profile（`profile_id=0x30`）I/P/B 混合码流 `BasketballDrill_832x480_50_f10_allon.bin`（832×480，10 图，编码类型 I P B P B P B P B P）解码输出与 CModel 参考重建 `_rec.yuv` **Y/U/V 全 10 图逐字节一致**；
  - 修复 P 图 AWP 时间候选取源：P 图必须只取同位块 L0（`get_col_mv_from_list0`，同位块仅 L1 时取 0），此前 P/B 共用为 SBTMVP 准备的 L1 回退扩展平面，导致 1/4 像素候选偏差并经运动图传播放大；
  - MVAP 邻域运动改为按 list 独立拷贝，对齐 CModel `copy_neighbor_motion`（任一 list 有效的邻居都参与）；
  - `temporalMotionForP` 接受任一 list 的同位运动，L1-only 区域补入扩展平面供 SBTMVP 子块取用。
- **B 图显示层补全 L0/L1 前后向信息**：
  - Prediction 详情同时输出 L0 与 L1 的 MV、refIdx 及预测方向 `PRED_L0` / `PRED_L1` / `PRED_BI`，覆盖普通 Inter、AWP、UMVE、SBTMVP/MVAP 与 Affine，不再以 N/A 代替真实 L1 数据；
  - AWP 显示两个候选的列表索引与来源（temporal / 邻居 F、G、C、A、B、D / 缩放填充）及所选位置的融合权重；UMVE 显示 base 索引、refine step、方向与两个 base 候选运动；
  - Stream View 参考箭头按列表着色（L0 橙、L1 蓝、双表紫），DPB 卡片右上角以色点标注参考列表归属。
- **按需解码与进度反馈**：
  - 加载新码流默认解码 5 帧，选中靠后帧时从已解码位置逐帧补解，避免大码流一次性解码卡死；
  - 状态栏与 Status 面板按 1 基累计显示 `Decoded N / M pictures`，解码失败以 0 基索引定位，与帧列表编号一致。
- **底部工具栏布局修复**：
  - 工具栏与 Transform stage 标签栏改由同一水平布局管理，窄窗口下由 QToolBar 溢出菜单接管，不再裁掉右端的下一帧 / 最右帧按钮。

---

## 1.1.0 更新说明

- **全面落地 Phase 1 ~ 5 架构重构、性能提速与高级分析套件**：
  - **架构解耦与生命周期治理 (Phase 1)**：
    - 主图渲染画布解耦拆分（重构下沉 `FrameCanvas`，拆分出独立的交互、网格与图层系统）；
    - `SyntaxDockWidget`、`StreamDockWidget` 大体量 DockWidget 独立封装，解除主窗口杂糅膨胀；
    - 新增 `DecodeManager` 模块，统一托管异步解码流水线、跨线程状态同步与三级帧缓存治理。
  - **渲染流水线与计算性能优化 (Phase 2)**：
    - 落地 Tier 1/2/3 智能多级帧缓存系统与 1.5GB 动态 LRU 回收机制，消除重复解码与内存无限增长开销；
    - 引入大视口裁切剔除（Viewport Culling），大分辨率码流在缩放平移时的渲染帧率稳定维持 60fps。
  - **高级分析工具链 (Phase 3)**：
    - **视觉 Diff 差异对比器**（`DiffViewDialog`）：支持双视口 Side-by-Side 联动缩放、Split/Wipe 卷帘动态对比、Turbo 伪彩色误差热力图（1x~32x 自适应放大）与 CU 网格叠加、像素悬浮取样；
    - **参考 YUV 配置与几何对齐向导**（`YuvConfigDialog`）：支持分辨率预设、YUV420P/NV12 格式选择与位深计算；
    - **专业分析报告导出引擎**（`ReportExporter`）：支持 CSV 逐帧数据表（含 Excel UTF-8 BOM 兼容头）、单文件交互式 HTML 报告（内嵌纯 SVG 码率柱状图）以及当前帧样点/残差 TSV 矩阵导出。
  - **标准全景与深度语法细则 (Phase 4)**：
    - **HRD 动态缓冲区模型与漏桶水位**（`HrdCalculator` & `HrdBufferWidget`）：推导规范到达时间、移除时间与 DPB 输出时间，动态呈现 0%~100% 漏桶水位波形曲线与警戒红线，支持跳帧联动；
    - **QM 量化矩阵 2D/3D 热力图可视化**（`QmVisualWidget`）：实现 2D 连续色块矩阵与 3D 等轴测（Isometric）拓扑投影高度图，QM 表格支持自适应背景热力图着色。
  - **产品化打磨与商业交付 (Phase 5)**：
    - **Qt i18n 中英双语动态切换**（`I18nManager`）：主菜单新增 Language 选项，支持 English 与简体中文即时平滑切换；
    - **用户配置与工作区统一持久化**（`QSettings`）：规范持久化键值树，记忆窗口几何尺寸、Dock 布局、最近文件与当前显示模式，启动平滑恢复。
  - **解码核心与 CModel 全流 100% 一致性**：
    - Main Profile 10 码流（126 图）全流逐帧回归 SHA-256 100% 逐字节匹配 CModel，涵盖 100 帧的大码流 `BasketballDrill...main2.bin`。

---

## 1.0.4 更新说明

- **Help -> About SQA 版本信息展示**：
  - 在主菜单 Help -> About SQA 对话框中新增规范的版本号展示（Version 1.0.4）与软件说明，并与构建系统版本定义联动。
- **小屏幕自适应与 Selection Info 可见性**：
  - 新增主窗口尺寸动态调整逻辑（`adjustDockProportions` 与 `resizeEvent`），在不同屏幕分辨率与 DPI 缩放下等比例自适应分配底部停靠窗口尺寸；
  - `Selection Info` 网格面板采用无边框自适应 `QScrollArea` 包装，并设置硬性保护最小尺寸（宽 240px，高 130px），彻底消除小屏幕分辨率下 Selection Info 窗口不可见或文字截断的问题；
  - 主窗口启动自适应检测屏幕可用区域，防止在 1366×768 等小分辨率下窗口溢出屏幕。
- **停靠窗口脱离与重新停靠（Re-attach）交互**：
  - 支持浮动窗口双击标题栏立即重新停靠（Re-attach）回主窗口初始区域，拦截 Windows 系统默认的双击最大化行为；
  - 浮动窗口提供右键上下文菜单，支持“Attach to Main Window”与“Reattach All Floating Windows”快捷停靠；
  - View 菜单新增“Reattach All Floating Windows”一键归位入口；
  - 启用分组与嵌套拖拽选项，拖回边缘时自动磁吸停靠并自适应恢复 `[Selection Info] [Unit Info] [Status]` 标准顺序与等比例排版。
- **Transform 模式与 Syntax Info 语法微调**：
  - Transform 主界面右上角帧内划分指示丝印统一规范标注为 `DT`；
  - Transform 主界面选择 `C` 树时，Details 详情严格仅呈现色度（Cb/Cr）分量变换详情；
  - Syntax Info 面板在 CU / TU Tab 提供 `SE` 纯语法与衍生信息过滤切换按钮。

---

## 1.0.3 更新说明

- **Syntax Info 亮度色度双树支持（CU / TU Tab）**：
  - 修复双树场景下（如 `esao.bin`）色度语法的呈现：当点击双树区域最后一个亮度 CU 时，CU Tab 自动附带对应的色度 `coding_unit(x, y, w, h)` 节点、语法元素（`cbf_u`、`cbf_v`、色度预测模式）与精确码流比特度量；
  - TU Tab 同步附带色度变换单元 `transform_unit[Cb]` 与 `transform_unit[Cr]` 节点，展示分量量化系数、反量化系数、残差样点与二次变换等完整数据。
- **Coding Flow 模式重构为 CU 级别编码流**：
  - 将 Coding Flow 模式升级为 CU 粒度解码流，每个 CU 居中标识真实解码顺序序号 `0 / 1 / 2 ... xxxx`；
  - 主图绘制 CU 划分网格线（仅 CU 划分，不叠加 PU/TU），并保留粗外框 LCU 边界丝印（宽 1.0）；
  - 点击交互精准选中当前 CU，联动高亮紫色圆角外框，并在 Selection Info 与状态栏中呈现 `Coding flow CU Idx` 与 `CTU Addr`。
- **网格划分线宽微调**：
  - LCU 边界粗线保持为 `1.0`，全模式下 LCU 内部 CU 划分线调整为更为细腻的 `0.5` 半宽抗锯齿细线。

---

## 1.0.2 更新说明

- **Reconstruction 模式 Pic/Block 颗粒度与整帧详情**：
  - 主界面底部工具栏在 Reconstruction 模式下新增 `Pic/Block` 切换按钮与下拉选项；
  - 选中 `Pic` 时支持进入整帧全图重建样点矩阵 Details（包含 Y/Cb/Cr 全图矩阵）；
  - 整帧 Details 视图支持横纵向 0, 16, 32, 64 等坐标刻度标记数字，64 CTU 边界高亮黄字呈现，细虚线与 CTU 蓝色边界实线（`#1370d9`）对齐；
  - 优化全局缩放到全图显示（自适应最小缩放到 0.01）及视口裁剪渲染性能。
- **YUV 模式 Details 块大小与划分一致性修复**：
  - 修复 YUV 模式下右击或点击 Details 时因硬编码导致的固定 8x8（亮度）/ 4x4（色度）问题；
  - 严格依据当前选中的真实划分块几何（CU/PU/TU）确定 Details 区域尺寸；
  - 样点优先从全部环路滤波完成后的最终样点（`filterStages->filtered`）或参考帧中提取，未滤波时平滑回退至重建样点。

---

## 1.0.1 更新说明

- **修复运行环境依赖缺失**：修复在部分未安装 MSYS2 环境的 Windows 机器上运行时提示“由于找不到libb2-1.dll 无法继续执行代码”的问题，打包脚本中补齐 `Qt6Core` 依赖的 `libb2-1.dll`。
- **扩展码流与语法支持**：
  - 新增 SVAC3 安防增强档次（`profile_id=0x40`）码流解析与解码支持；
  - 完整实现 RCM（Reference Coordinate Motion）图像头参数语法解析（`rcm_ref_pic_en`、`rcm_ref_pic_list`、`rcm_ref_pic_idx`、`igmvx/y`、`ugmvx/y` 及精度转换）；
  - 实现 CU 级 `rcm_flag` 与 `rcm_idx` 的算术熵解码及空间邻域上下文推导，实现 RCM 运动矢量预测分支并对齐 CModel 规范（RCM 块不污染更新 HMVP 队列）。
  - 支持多帧全流连续动态解码。

---

## 概述

SQA (SVAC3 Quality Analyzer) 是一个原生 SVAC3 码流分析器，具有独立解码器和交互式帧/块分析功能，提供多种显示模式和详细的块级检查能力。
**说明：Main Profile（`profile_id=0x30`）的整帧全图多 LCU 连续帧间解码已跑通，B 帧码流 `BasketballDrill_832x480_50_f10_allon.bin` 的 10 图 Y/U/V 与 CModel 参考重建逐字节一致。零差异结论目前以该码流与既有回归集为证据，未覆盖全部 Main Profile 工具组合；增强档次（0x40/0x42）的 B 帧尚未纳入本轮验证。**

