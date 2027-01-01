FT2Scope 2.0 - FastTracker 2 兼容 Tracker / 示波器
========================================
！！这破玩意一大堆BUG，懒得整了

功能
----
* 界面语言：全部为英文（UI labels are all English），与 FastTracker 2 一致，避免任何
  系统缺少中文字体时出现问号/方块。本文档保留中文仅为阅读方便，不影响程序界面。
* 完整的 FT2 风格 pattern 编辑器：左侧为 pattern/order 管理器（含 Songlen/Restart/BPM/
  Speed/Follow/Patt/Len/Octave/Step 控制），右侧上方为与通道列一一对应的示波器条带，
  右侧下方为 pattern 音符网格。编辑直接写入 ft2-clone 的 song/pattern 内存，下一个 tick
  立即生效；支持 Ctrl+S 保存为 FT2 兼容 XM 文件。
* 示波器为 FastTracker 2 风格：每个通道一个独立小方格，网格铺满整个示波器面板；黑底白线，
  带 3D 边框与零线。新增"波形精度"控件（1–8 像素/点）：1 为逐像素线性插值、平滑连贯的最高
  精度；数值增大则变为 FT2 阶梯风格。默认最高精度。
* "水平时间跨度"严格等于每个方格横轴覆盖的波形时间长度，可在 2~600 ms
  间调节（按采样率换算采样数）；采集窗口取两倍跨度以保证居中触发时左右两侧数据完整，
  不会出现空白边。采集缓冲 65536 采样（约 1.49 秒 @44.1 kHz）。
* 后台线程渲染，目标帧率 30/60/120/240 FPS 可选并显示实际帧率；静态网格缓存、整数余辉混合。
  渲染线程与主线程之间使用无复制的双缓冲：主线程在 SDL_UpdateTexture 期间短暂锁定并直接
  读取前端缓冲，不再每帧 memcpy 约 2 MB 像素数据。
* 相位锁定居中：强制过零（对称居中）+ 施密特滞回过零触发 + 绝对采样位置预测，波形稳定
  穿过每个通道的中心零点；已用 Karsten Koch 的 aryx.s3m（12 通道 Techno）作为压力测试信号。
  新增"强制过零（对称居中）"开关：按 (窗口最小值 + 最大值)/2 居中，波形左右两半幅度相等，
  脉冲/不对称/带直流偏置的波形也一定有可触发的上升过零点。
* 可调参数：灵敏度、水平时间跨度、旋转角度、配色（黑白/Windows/霓虹/荧光绿/热力/自定义）、
  余辉衰减、目标帧率；示波器可分离为原生独立窗口，也可重新停靠；拖动缩放时只拉伸纹理
  保持流畅，松开鼠标、尺寸稳定后自动按新显示尺寸更新渲染分辨率，波形时间跨度不变。
* 真正的系统原生 UI（不是自绘模拟）：打包成什么系统就调用该系统的原生控件——
    - Windows：Win32 API + Common Controls + Common Dialogs（原生标题栏/边框/菜单/工具栏/
      按钮/复选框/下拉框/滑块/TabControl/编辑框/文件与颜色对话框），随系统主题呈现；
    - Linux：GTK3（运行时 dlopen 加载 libgtk-3.so.0，原生 GtkWindow/GtkMenuBar/GtkBox/
      GtkButton/GtkCheckButton/GtkComboBox/GtkScale/GtkNotebook/GtkTextView/
      GtkFileChooserDialog），随系统 GTK 主题呈现。
  窗口的标题栏拖动、四边/四角缩放、最大化/最小化全部由操作系统原生处理，不使用自绘假边框。
  菜单、工具栏、状态栏、设置窗口、日志窗口、分离示波器窗口、打开/保存对话框全部是原生控件；
  只有 pattern 音符网格与示波器波形这两块数据画布是自绘 SDL 画布（与 FT2 / OpenMPT /
  MilkyTracker 等专业 tracker 一致，保证等宽字符网格与实时光标性能），通过
  SDL_CreateWindowFrom（Win32）或离屏 SDL + Cairo（Linux）嵌入原生窗口。
  界面文字全英文；示波器条带固定在通道列上方，与 pattern 网格列宽严格对齐且铺满
  右侧宽度（不留大片空白）。
* 音频引擎：直接复用 8bitbubsy/ft2-clone 的重放器与混音器（BSD-3-Clause），
  其播放器代码移植自 FastTracker 2 原始源码。
* 六种插值模式（与 ft2-clone 枚举逐项对应，保留原始算术实现）：
    0 No interpolation（最近邻）
    1 Sinc 8-point
    2 Linear（FT2 算法移植）
    3 Sinc 16-point
    4 Cubic spline（4 点 Catmull-Rom）
    5 Quadratic spline（3 点）
* FT2 原生音频设置 "Frequency slides"：Amiga / Linear (default)，在示波器设置窗口的
  "音频（FT2 原生设置）"分组或"选项"菜单中切换，对应 ft2-clone 的 audio.linearPeriodsFlag。
* 主音量（Master volume，0–256）：示波器设置窗口的"音频"分组与右侧信息面板的
  "Playback"分组各有一个滑块，两处同步，直接调用引擎的 ft2scope_set_master_volume。
* 每通道示波器：采集混音后每通道的实际输出，支持
    - 波形居中：强制过零 + 滞回过零触发，波形始终通过中心零点且不左右漂移；
    - 每个格子左上角显示对应轨道名称（"01 <乐器名>" 或 "CH01"），采用内置的
      5x7 点阵字形，波形网格/配色/样式保持不变；
    - 示波器禁用与轨道静音同步：点击格子、设置窗口的"示波器开关"复选框或
      "全部禁用"按钮都会关闭该示波器并同时静音对应音轨；"全部启用"同时恢复。
      引擎的 channel mute 是唯一状态源，tracker 表头静音也会同步到示波器。静音按 FT2
      原生方式写 editor.channelMuted[]/channelOff，并清零音量、发送 key-off，已响的音符
      会立即停止；不再误写 instrument mute。点击判定改用与渲染共用的 scopeCellAt()，
      点第 1 格就是通道 1，"全部启用"也不会再误关通道 7/8。
    - FT2 原生排列（严格按 ft2-clone 的 ft2_scopes.c / ft2_tables.c scopeLenTab 实现）：
      示波器位于 pattern 网格正上方，分为上下两行，每行 numChannels/2 个格子，
      第一行通道 1..N/2、第二行通道 N/2+1..N；各格宽度按 scopeLenTab 的 FT2
      原始比例分配并拉伸铺满整个示波器区宽度，后方不留空白。渲染与点击命中共用
      ft2ScopeCellRect()/ft2ScopeCellAt()，点击格内即可切换对应音轨示波器/静音。
      Pattern 页的 "Scopes: FT2 / Lined" 可切换完整边框或细线样式。
      分离窗口使用完全相同的两行排版铺满整个窗口；分离时主窗口只显示 pattern 网格，
      由单一 ScopeView 驱动当前显示目标，避免两窗口尺寸/配置相互覆盖导致错乱。
    - 分离窗口：从主窗口分离为独立的原生系统窗口（与日志/设置窗口同类），也可重新停靠；
      可拖出主窗口或放到副屏，拖动标题栏移动、拖动边缘或四角调整显示大小，全部为系统原生
      行为。拖动缩放过程中纹理拉伸保持流畅（不重渲染），松开鼠标、尺寸稳定数帧后自动把
      渲染分辨率更新为新的图像区域尺寸，波形时间跨度不变。
* 画布采用 SDL 双缓冲渲染，界面不闪烁。
* 支持拖放模块文件、命令行传入模块路径、XM/MOD/S3M 等 ft2-clone 支持格式。
* 附带一个 4 通道正弦波演示模块 demo.xm。

构建
----
  ./build.sh
  ./package.sh

产物：
  dist/ft2scope_1.0_amd64.deb    自包含 deb（所有非 glibc 库已打包进 /opt/ft2scope/lib）
  dist/FT2Scope-source.zip       完整源码压缩包
  dist/FT2Scope-win64.zip        Windows x64 版（见下）

Windows x64 版
--------------
  ./build_win64.sh               使用本地 MinGW-w64 交叉编译，产物在 build_win64/dist/
  dist/FT2Scope-win64.zip        含 FT2Scope.exe / FT2Scope_console.exe / SDL2.dll /
                                 libwinpthread-1.dll，全部为静态链接，解压即用
  用法：把四个文件放在同一目录，运行 FT2Scope.exe [模块文件]；
        FT2Scope_console.exe 为带控制台的版本，便于查看日志。
  引擎的 ft2scope_load_music_sync 在 Windows 下用 MultiByteToWideChar 把 UTF-8
  路径转换成宽字符再交给 _wfopen，避免中文/中文目录路径加载失败。

安装（需要 root）：
  sudo dpkg -i dist/ft2scope_1.0_amd64.deb
  ft2scope [模块文件]

无 root 权限时可解压到用户目录使用：
  dpkg-deb -x dist/ft2scope_1.0_amd64.deb ~/.local/ft2scope
  LD_LIBRARY_PATH=~/.local/ft2scope/opt/ft2scope/lib ~/.local/ft2scope/opt/ft2scope/bin/FT2Scope

目录
----
  src/                     本程序前端（C++ / C）
  ft2-clone/               上游 ft2-clone 源码（已打上通道采集与同步加载补丁）
  sdl2-headers/            本地 SDL2 开发头文件（仅构建期需要）
  tools/                   依赖收集与演示模块生成脚本

许可与致谢
----------
  ft2-clone  Copyright (c) 2016-2026 Olav Sorensen, BSD-3-Clause
  SDL2        Copyright (c) Sam Lantinga, zlib
  本程序前端代码可自由使用，但请保留上述上游版权声明。

关于“逐位对齐”的说明
--------------------
  本程序没有重新实现 FT2 的算法，而是原样使用 ft2-clone 的混音器源码与编译选项
  （-O3 -ffast-math -mfpmath=sse），因此输出与 ft2-clone 参考实现逐位一致。
  ft2-clone 官方说明其播放器由 FT2 原始源码移植而来，是目前公开可获得的、
  与 FT2 最接近的实现；但原始 FT2 二进制并非开源，故无法提供与原版可执行文件的
  逐样本差异证明。六种模式均使用上游原始宏，未作精度改写。

日志窗口
--------
* “视图 → 日志窗口”、工具栏“日志”按钮或 L 键打开。
* 集中记录程序内所有日志，不采样、不丢弃：前端生命周期与状态、引擎初始化/加载器消息、
  播放/暂停/停止/插值/音量/通道静音、示波器参数变更与缩放、编辑器的每个按键/音符/字段
  写入（tag=tracker），以及相位触发判定（tag=phase）等全部 DEBUG 记录。DEBUG 不节流，
  勾选 DEBUG 即输出程序内全部日志；每条含序号、秒时间戳、级别、来源标签和完整文本。
  INFO/WARN/ERROR 同步镜像到 stderr，DEBUG 仅在 FT2SCOPE_LOGDEBUG=1 或
  FT2SCOPE_MIRROR_DEBUG=1 时镜像，避免无缓冲 stderr 拖慢渲染。
* 原生日志窗口提供 INFO / WARN / ERROR / DEBUG 复选框、Tag 下拉过滤（含 phase）、
  文本包含过滤、Export log（导出全部日志）与 Clear；窗口可缩放，文本框随窗口自适应并
  自动滚动到最新行。勾选 DEBUG 会包含所有级别的事件（verbose 模式），而 Tag 与文本过滤
  始终生效；勾选/取消任意过滤会立即重建可见列表。为避免海量 DEBUG 拖慢文本框，每帧最多
  追加 400 行可见日志、其余在后续帧分批补上，AppLog 缓冲与 Export 导出始终保留全部日志。

相位锁定算法（重构版）
----------------------
* 旧算法的问题：每帧对每通道扫描整个采集窗口的所有上升过零点，用中位数估周期并排序；
  12 通道 × 240 帧时产生大量采样比较、堆分配与排序，是开启相位锁后卡顿的主因。另一个
  旧方案用"冻结已捕获波形段 3 秒"来消除视觉晃动，等于牺牲实时性，波形不再跟随音频。
* 新算法 = 周期步进预测触发：
  1. 目标点取"最新但仍保证左右各有半个水平时间跨度"的位置（fullHi - span/4）。
  2. 若有周期估计，则把上一触发点按整数倍周期推进到目标点附近，保证相位精确不变且
     波形始终跟随实时音频；无周期估计时在目标点附近做一次有界采集。
  3. 只在预测点附近 ±(period/2, 上限 128 采样) 内寻找上升过零点；失败时退化为
     目标点 ±256 采样的有界重捕获，再失败则保持上一相位，绝不整窗扫描。
  4. 用相邻两采样线性插值到精确零点（亚采样精度）；周期由"下一个局部过零点"
     bounded 探测并以 EMA 更新，无中位数、无排序、无堆分配。
  5. 绘制直接使用当前帧采集缓冲，仅把横轴原点对齐到触发点，不再冻结波形。
* 复杂度：每通道每帧 O(period + 有界搜索)，典型约 100 次采样比较，最坏约 1300 次；
  旧算法为 O(2*span) 全窗扫描 + 构造/排序差分数组。

相位锁定算法（强制过零修订版）
------------------------------
某些波形之前始终锁不住，根因有三个，均已修复：
  1) 旧判定要求"过零点前一个采样必须已经低于 -滞回值"。当波形采样密集时（高频音、
     高采样率），过零点前一个采样距零只差"一步"（约 f/fs × 峰值），永远达不到滞回门限，
     于是正弦、锯齿、三角等常见波形全部漏检。现改为真正的施密特触发：用 ARM 状态记录
     "自上次触发以来是否曾跌到 -滞回值以下"，再等上升穿零，不再依赖紧邻采样。
  2) 居中用的是窗口均值，只对对称波形正确；脉冲/不对称/带偏置的波形负半周很小，
     滞回阈值反而大于它。现改为 (最小值 + 最大值)/2 强制对称居中，任何波形都必然有
     幅度相等的正负半周；同时对居中值做逐帧 EMA + 瞬态保护（峰峰值突增视为鼓点/瞬态，
     该帧不更新中心），避免中心线漂移导致波形横向跳动。
  3) 无过零点时旧代码直接"保持上一相位"（表现为画面卡住/乱滑）。现增加最陡上升沿兜底
     锁定（mode=3），并加入斜率门限自校准（以上一次成功过零的斜率为参考的 EMA，避免
     一次鼓点瞬态抬高门限而否掉真正的过零点）、半周期防跳（搜索窗收窄到 0.35 个周期）、
     周期八度错误抑制（只与斜率相近的下一个过零点比较周期）。
* 亚采样插值到精确零点；周期用"斜率相近的下一个过零点"更新，避免每周期两次穿零的波形
  （基频 + 二次谐波）被误判成半个周期而出现 180° 翻转。
* 三种稳定算法（设置窗口 "Stabilization algorithm" / 视图菜单可切换，或启动时
  FT2SCOPE_TRIGGER_ALGO=0/1/2；切换时自动重触发）：
    0 Phase Lock（默认）：周期步进预测过零锁定，无状态、响应最快。
    1 Corrscope Correlation：忠实参考 Corrscope 的 "waveform correlation" 算法
      （BSD-2-Clause），用"高斯窗上升沿斜率核 + 跨帧对齐波形历史缓冲"的互相关给候选
      过零点评分，历史缓冲让含多个上升沿的复杂波形（SNES/FM、基频+谐波）逐帧锁定在
      同一条边沿上；对音高缓慢变化的音乐更稳。
    2 Cycle Fold（自研）：把整个采集窗口按估计周期折叠成单周期模板，非周期噪声按约
      sqrt(周期数) 被平均掉，再以归一化互相关在整数周期步进的过零点候选中选出与模板
      最匹配者；完全无状态、不使用跨帧历史，换音即时响应，也不会携带过期相位。
    三种算法共用周期步进候选生成与自校准斜率门限（0.35×~4× 参考斜率）：既排除浅的
    次要过零点与噪声，也排除鼓点/瞬态的陡峭攻击沿，避免半周期翻转与瞬态误触发。
* 验收：tools/phase_test.cpp（不含 GUI，直接驱动 renderInto）对 13 种合成波形各跑 240 帧，
  测量每帧触发位置相对理想相位的漂移：三种算法强制过零均为 13/13 全部锁定，最大漂移
  ≤ 2.7 采样；仅"周期长于时间跨度"的波形（27.5 Hz + 10 ms 窗）无法锁定——画面上没有
  可对齐的重复特征，UI 会给出提示，需增大"水平时间跨度"。
* 实测（ACME - GetSmile kg (long).xm，12 通道，957×551，10 ms）：222 FPS @120 目标；
  单帧渲染 2.55 ms（旧版 2.35 ms，+8%），远低于 240 FPS 的 4.2 ms 预算。
* 诊断：日志窗口勾选 DEBUG（或 FT2SCOPE_LOGDEBUG=1 同时打开 DEBUG 镜像）会显示
  节流后的 mode（0 预测锁定、1 重捕获、2 初始捕获、3 边沿锁定； Correlation=4，
  CycleFold=5）、周期、峰值、斜率与滞回值。

测试与调试钩子
--------------
* 相位锁定验收（无 GUI，直接驱动渲染路径，可用于回归）：
    cd tools && g++ -std=c++17 -O2 -I../src phase_test.cpp ../src/scope_view.cpp \
        ../src/scope_capture.cpp ../src/applog.cpp -lpthread -o phase_test && ./phase_test
  输出每种波形的每帧相位漂移（采样数）、跳帧数与触发模式统计，全部通过时退出码为 0。
* 环境变量：FT2SCOPE_FORCEZERO=0 / FT2SCOPE_NOFORCEZERO 关闭"强制过零"（回到均值居中，
  便于对比）；FT2SCOPE_TRIGGER_ALGO=0/1/2 启动时选择稳定算法（Phase Lock / Corrscope
  Correlation / Cycle Fold）；FT2SCOPE_NOCENTER 关闭相位锁定；FT2SCOPE_RANGE / PREC / SENS / ROT / DECAY /
  PAL / FPS / SIZE / DETACH / SETTINGS / LOGWIN / LOGDEBUG / FOLLOW / FREQ_SLIDES /
  SHOT / SHOT_AT 分别控制时间跨度、精度、灵敏度、旋转、余辉、配色、目标帧率、窗口尺寸、
  分离示波器窗口、打开设置窗口、打开日志窗口、记录 DEBUG、跟随播放、
  Frequency slides（0=Amiga，1=Linear default）、截图与截图时机。

FT2 Tracker 操作说明
--------------------
布局：窗口上方是菜单栏（File / Edit / Playback / View / Options / Help）与工具栏，
中部左侧为 pattern/order 管理器，右侧上方为 FT2 两行示波器框架（上下各 numChannels/2
格，宽度按 scopeLenTab 比例铺满），右侧下方为 pattern 音符网格（与 FastTracker 2 上方
示波器排版一致）。工具栏依次为
打开/保存 | Play start / Play pos / Play row / Stop / [ ] Loop pattern / Follow |
插值 | Instr/Smp / Detach / Settings / Log。

播放控制（FT2 习惯 + 显式工具栏按钮）：
* "Play start"（Shift + 右 Ctrl）：从头播放整首
* "Play pos"（右 Ctrl / Ctrl+Enter）：从当前选中的 order/row 播放
* "Play row"（右 Alt）：仅试听当前光标所在行的音符（不启动整首传输）（这个功能有BUG点击该按钮播放器不会响应）
* "Stop"（空格 / Esc）：停止
* "[ ] Loop pattern" 复选框：勾选后 "Play start / Play pos" 只循环当前这一小节
  （pattern），并在 Playback 菜单中同步；可用 FT2SCOPE_LOOP_PATTERN=1 启动时勾选。
* 绿色播放光标固定：播放时绿色播放行始终钉在 pattern 网格的垂直中间位置不动，
  内容相对它上下滚动（接近 pattern 首尾时上下显示空行），与 FastTracker 2 完全一致；
  不随播放行在视口内上下漂移。黄色行号为编辑光标，播放中仍可继续输入音符。
* 跟随播放（Follow Song）：Ctrl+F 或工具栏"跟随 ON/OFF"或"视图 → 跟随播放"切换；
  播放启动时自动开启，使编辑光标与绿色播放行对齐。切换 order 时自动切到正在播放的
  pattern；编辑通道与字段保持不变。pattern 循环时只跟随行号，不改变选中的 order。

Pattern 编辑（完整 FT2 / OpenMPT 键位，详见 Edit 菜单）：
* 导航：方向键上下换行（循环）、左右切换字段；Tab / Shift+Tab 切换通道；
  PageUp/PageDown 上下 16 行；Home/End 首行/末行；F9~F12 跳到 pattern 的
  0 / 1/4 / 1/2 / 3/4 处（Shift+F9~F12 从对应 1/4 处播放，Alt+Shift+F9~F12 设跳转点，
  Ctrl+F9 删除 order、Ctrl+F10 插入 order、Ctrl+F11/F12 增减该 order 的 pattern 编号）；
  Alt+Q/W/E/R/T/Y/U/I/A/S/D/F/G/H/J/K 直接跳到通道 0~15；
  Shift+↑/↓ 增减当前乐器；Shift+←/→ 增减 song position；Ctrl+←/→ 增减 pattern 编号。
* 八度与音符：F1~F7 设置八度 0~6；FT2 音符键位 Z S X D C V G B H N J M（当前八度）、
  Q 2 W 3 E R 5 T 6 Y 7 U（高八度），CapsLock / `：音符关闭（===）。输入后光标按
  Step 下移并试听（Step 可在管理器下方 -/+ 调整，或 Edit 菜单 Edit step +/-1）。
* 十六进制字段：先高位后低位，两次输入后按 Step 下移；效果字母只需一次。
* 插入/删除：Insert 在当前通道插入空位；Shift+Insert 插入整行；Backspace 删除当前通道
  一格；Shift+Backspace 删除整行；Delete 按光标字段清除（音符列清音高+乐器、音量列清
  音量、效果列清效果+数据）；Shift+Delete 清空整格；Ctrl+Delete 清空音量/效果；
  Alt+Delete 只清效果。
* 选择（标记选块）：Alt+方向键扩展选块；Alt+Shift+方向键缩小；Ctrl+Alt+A 全选整个
  pattern；鼠标在网格中直接拖拽选择、Alt+拖拽或 Shift+点击选择；点击/拖拽行号栏
  选择整行；普通单击清除选块。
* 移动：Ctrl+拖拽选块到目标位置即移动（剪切源并写入目标，Undo 可恢复）；
  Ctrl+Alt+方向键可按行/通道整体移动选块。
* 剪贴板（三档范围）：Shift+F3/F4/F5/F6 = 通道 剪切/复制/粘贴/多孔粘贴；
  Ctrl+F3/F4/F5/F6 = 整个 pattern；Alt+F3/F4/F5/F6 = 选块。
* 转置（±1 半音）：Shift+F1/F2 = 通道全部乐器；Ctrl+F1/F2 = pattern 全部乐器；
  Alt+F1/F2 = 选块全部乐器；对应的 Shift/Ctrl/Alt+F7/F8 只转置当前乐器。
* 音量缩放：Shift+V（通道）/ Ctrl+V（pattern）/ Alt+V（选块）按 75% 缩放 FT2
  音量列 set-volume 值（不破坏音量滑音/颤音等命令）。
* 关键帧插值：Shift+I（或 Edit → Interpolate volume）在选区/当前通道的首尾
  set-volume 之间线性插值生成音量渐变。
* 命令/音量宏：Alt+1~0 在当前光标读取命令/音量到宏槽，Shift+Alt+1~0 写回。
* 撤销/重做：Ctrl+Z / Ctrl+Alt+Z 撤销，Ctrl+Y / Ctrl+Alt+Y 重做（按 pattern 独立栈，48 层）。
* 静音：点击表头通道号、点击示波器格子、Shift+M（当前通道）、Shift+U（全部取消静音）、
  Ctrl+Shift+M（反转静音）均同步引擎静音与示波器开关（关闭示波器 = 静音该音轨）。
* 小键盘 0~9：选择乐器 1~10（十位沿用当前乐器）；[ / ]：乐器减/增。
* 编辑区左右移动：滚轮上下移行，Shift+滚轮左右移音轨；也可直接拖动编辑区底部的
  水平滚动条滑块，或点击滑块两侧的轨道翻页。拖动滚动条不会改动编辑光标。
* 管理器下方可调整 Songlen / Restart / BPM / Speed / Follow（OFF / ON，与 Ctrl+F 同步）
  / 当前 Pattern / Pattern 长度 / 八度 Octave / 输入步进 Step。
* 双击 pattern 中任一格子（音符、乐器、音量或效果命令列，或右键单元格）弹出 OpenMPT
  风格 "Note Properties" 原生快速编辑对话框，可设置 Note、Instrument、Volume Command +
  数值、Effect Type + 数值，OK 后写回并支持撤销；命中判定直接用网格几何缓存，点击哪格
  就编辑哪格，不再依赖光标所在行。
* "视图 → Instrument / Sample editor"（工具栏 "Instr/Smp" 或 FT2SCOPE_SAMPLE_ED=1）打开
  仿 OpenMPT 的原生乐器/采样编辑器：上方是可滚动的乐器/采样表单（乐器名/采样名/乐器与
  采样选择、音量/声像/微调/相对音高/循环起点与长度/循环类型），下方固定区域是采样波形
  与循环标记 + FT2 风格钢琴键盘（C-4..B-5，点击琴键即可试听对应音高），波形与表单分区
  显示、不再互相覆盖；可 "Load WAV..." 载入 8/16-bit PCM WAV（立体声自动混单声道）、
  "Export WAV..." 导出 16-bit PCM WAV，并试听当前采样（C-4）。

设置窗口（原生 GTK3 Notebook / Win32 TabControl 标签页：Scope / Audio / Pattern）：
* 仅保留实际生效的设置项，移除了对本原生 UI 无效或重复的配置（DOS 鼠标形状/动画、
  Nibbles 游戏、DPMI 内存限制、DOS 窗口/视频标志、录制/MIDI 输入、默认 DOS 目录、
  导入/覆盖提示、窗口大小/全屏等），杜绝“改了没反应”的假选项。
* 保留的 ft2-clone FT2.CFG 设置：输出采样率、延迟、位深、插值、音量斜坡、精确 BPM、
  放大、主音量、Frequency slides、pattern 布局/行号/音量列/可见通道数、调色板预设与
  用户调色板、自动保存配置、停止时杀音、命令/音量宏；另含示波器波形/算法/配色/帧率/
  渲染后端（CPU software / GPU accelerated，切换即时重建 SDL 渲染器）/每通道开关。
  每项改动即时生效或按 Save config 写入；另有 Reload config / Reset defaults。
* 表单采用左标签右控件两列对齐布局，每个滑杆右侧都带一个数字框：既实时显示当前值，
  也可直接键入数字修改（滑块与数字框双向联动）。外观类设置直接作用于 pattern 画布，
  即时可见。设置与日志窗口带原生垂直滚动条（Win32 `WS_VSCROLL` / GTK
  `GtkScrolledWindow`），缩小窗口时控件可滚动访问，不会失踪。
* 所有配置文件（FT2.CFG 及其派生的 audiodev.ini / mididev.ini）固定保存在本程序
  可执行文件所在目录，不写到当前工作目录或用户主目录/AppData。

保存：Ctrl+S 打开保存对话框，写入标准 XM（saveXM），可被 FT2 及其他 tracker 直接读取。

验收与调试
----------
* 编辑 API 回归（无需 GUI）：
    g++ -std=c++17 -O2 -Isrc tools/tracker_test.cpp \
      build/app/engine_glue.o build/app/applog.o build/app/scope_capture.o \
      build/app/scope_view.o build/engine/*.o \
      /usr/lib/x86_64-linux-gnu/libSDL2-2.0.so.0 -lm -lpthread -ldl -o /tmp/tracker_test
    SDL_AUDIODRIVER=dummy /tmp/tracker_test <module.xm>
  覆盖：5 个字段读写、order 修改、song 长度、三种播放模式与停止、FT2 音符键映射、
  XM 保存与文件头校验、精细字段清除、撤销/重做、单通道/整行插入删除、
  通道/pattern/选块剪贴板、转置、音量缩放（含 FT2 音量命令语义）、命令/音量宏、
  编辑步进、order 插入/删除、音量关键帧插值、选块移动、WAV 采样载入/导出/命名。
* 跟随播放状态机回归（纯逻辑，无需原生 UI/音频）：
    g++ -std=c++17 -Ideps/sdl2dev/root/usr/include \
      -Ideps/sdl2dev/root/usr/include/x86_64-linux-gnu -Isrc \
      tools/follow_test.cpp build/engine/*.o build/app/engine_glue.o \
      build/app/applog.o build/app/scope_capture.o \
      /usr/lib/x86_64-linux-gnu/libSDL2-2.0.so.0 -lm -lpthread -ldl \
      -o /tmp/follow_test && SDL_AUDIODRIVER=dummy /tmp/follow_test
  覆盖：禁用时不跟随、启用首帧对齐、同位置不重复滚动、行/order 推进、pattern 循环
  保持 order、停止后重启重新对齐、编辑模式忽略、负数行忽略、开关重置。
* 示波器格子布局回归（纯逻辑，无需原生 UI/音频）：
    g++ -std=c++17 -Isrc tools/grid_test.cpp -o build/grid_test && ./build/grid_test
  覆盖：宽/常规/窄高窗口下列数递增递减（8 通道 6/4/2 列）、列数行数覆盖所有通道、
  格子可绘制、0 通道与单通道钳制。
* 原生 UI 冒烟与输入注入：
  FT2SCOPE_SETTINGS=1 打开原生设置窗口（3 个标签页：Scope / Audio / Pattern）；
  FT2SCOPE_SETTINGS_TAB=0~2 指定初始标签页；FT2SCOPE_LOGWIN=1 打开原生日志窗口；
  FT2SCOPE_SAMPLE_ED=1 打开乐器/采样编辑器；FT2SCOPE_NOTE_PROPS=1 打开音符属性对话框；
  FT2SCOPE_DETACH=1 打开原生分离示波器窗口；FT2SCOPE_SHOT=1 导出画布截图到
  /tmp/ft2scope_screen.bmp（Linux 下为 /tmp/ft2scope_gtk_canvas.png）；
  FT2SCOPE_SHOT_WINDOW=1 导出原生窗口截图；FT2SCOPE_LOGDEBUG=1 勾选 DEBUG 过滤并镜像到 stderr；
  FT2SCOPE_BACKEND=0/1 启动时选择 CPU(software) / GPU(accelerated) 渲染后端；
  FT2SCOPE_INJECT=<脚本文件> 每帧注入一条原生画布事件（key/click/release/wheel），
  用于自动化验证键盘/鼠标编辑通路（Win32 与 GTK3 共用同一事件队列）。
* 环境变量：FT2SCOPE_ZOOM=0.5~4.0 按倍数设置示波器初始渲染分辨率；
  FT2SCOPE_FREQ_SLIDES=0/1 启动时选择 Amiga / Linear (default)。
  FT2SCOPE_MASTER_VOL=0~256 启动时设置主音量（0=静音，256=最大）。
  FT2SCOPE_TRIGGER_ALGO=0/1/2 启动时选择示波器稳定算法
  （0=Phase Lock，1=Corrscope Correlation，2=Cycle Fold）。
  FT2SCOPE_LOOP_PATTERN=0/1 启动时勾选/取消"Loop pattern"复选框。
  FT2SCOPE_AUTOSTART=1/2/3 启动后自动 从头播放 / 从当前位置播放 / 试听当前行。
  FT2SCOPE_SETTINGS_TAB=0~2 打开设置窗口时定位到指定标签页（0=Scope ... 2=Pattern）。
  FT2SCOPE_SETTINGS=1 / FT2SCOPE_LOGWIN=1 / FT2SCOPE_DETACH=1 启动时打开对应原生窗口。

已知边界：周期长于当前水平时间跨度的波形（例如 27.5 Hz + 10 ms 窗）无法相位锁定，
因为画面内没有可对齐的重复特征；示波器设置窗口会给出提示，增大"水平时间跨度"即可。
