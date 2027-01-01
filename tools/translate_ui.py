#!/usr/bin/env python3
# One-off helper: replace Simplified-Chinese UI strings with English.
import io, sys

# Context-sensitive replacements FIRST (whole lines / phrases with ambiguity).
PRE = [
    ('const char *modeName[] = {"停止", "编辑", "播放乐曲", "循环 Pattern", "录制乐曲", "录制 Pattern"};',
     'const char *modeName[] = {"Stopped", "Edit", "Play song", "Loop pattern", "Record song", "Record pattern"};'),
]

# Unambiguous phrase/word replacements. Each Chinese source appears once.
M = {
    # interpolation names
    "No interpolation (最近邻)": "No interpolation (nearest)",
    "Linear (FT2 算法)": "Linear (FT2 algorithm)",
    "Cubic spline (4点)": "Cubic spline (4-pt)",
    "Quadratic spline (3点)": "Quadratic spline (3-pt)",
    # status messages
    "跟随播放已开启（播放时自动滚动到当前音符）": "Follow Song ON (auto-scroll to current note while playing)",
    "跟随播放已关闭": "Follow Song OFF",
    "示波器已分离：拖动窗口边缘只改变显示大小，不影响渲染分辨率":
        "Scope detached: dragging window edges only changes display size, not render resolution",
    "示波器已停靠到主窗口": "Scope docked to main window",
    "示波器渲染分辨率已更新": "Scope render resolution updated",
    "模块已加载，可编辑并播放": "Module loaded, ready to edit and play",
    "模块加载失败": "Module load failed",
    "模块已保存": "Module saved",
    "保存失败（请检查路径和写入权限）": "Save failed (check path and write permissions)",
    "日志已启用": "Log enabled",
    "日志已关闭": "Log disabled",
    "内部 DEBUG 日志已开启": "Internal DEBUG log enabled",
    "内部 DEBUG 日志已关闭": "Internal DEBUG log disabled",
    "完整日志已导出到 /tmp/ft2scope_full.log": "Full log exported to /tmp/ft2scope_full.log",
    "日志导出失败": "Log export failed",
    # scope settings
    "示波器设置...": "Scope settings...",
    "示波器设置": "Scope Settings",
    "波形居中（相位锁定触发）": "Center waveform (phase-lock trigger)",
    "波形居中（相位锁定）": "Center waveform (phase lock)",
    "强制过零（对称居中）": "Force zero-crossing (symmetric centering)",
    "按 (最小值+最大值)/2 居中，任何波形都必然穿过零点，脉冲/偏置波形也能锁定。":
        "Center at (min+max)/2 so every waveform crosses zero; pulses/DC-offset waveforms lock too.",
    "灵敏度": "Sensitivity",
    "水平时间跨度": "Time span",
    "波形精度": "Wave precision",
    "%d px/点": "%d px/pt",
    "1 = 逐像素插值（最高精度，平滑）；数值越大越接近 FT2 阶梯风格。":
        "1 = per-pixel interpolation (highest precision, smooth); higher values approach FT2 stepped style.",
    "当前约 %d 采样/像素 @ %d Hz": "~%d samples/pixel @ %d Hz",
    "旋转角度": "Rotation",
    "余辉衰减": "Decay",
    "黑白（默认）": "B/W (default)",
    "霓虹": "Neon",
    "荧光绿": "Phosphor green",
    "热力": "Heat",
    "自定义颜色": "Custom color",
    "自定义": "Custom",
    "配色方案": "Color scheme",
    "目标帧率": "Target FPS",
    "实际刷新: %d FPS": "Actual refresh: %d FPS",
    "音频（FT2 原生设置）": "Audio (native FT2 settings)",
    "对应 FT2 音频配置中的 Frequency slides：Amiga / Linear (default)。":
        "Matches Frequency slides in FT2 audio config: Amiga / Linear (default).",
    "分离窗口（与日志窗口相同的 ImGui 窗口）": "Detached window (same ImGui window as the log)",
    "示波器渲染分辨率: %d x %d": "Scope render resolution: %d x %d",
    "拖动分离窗口缩放时只拉伸纹理以保持流畅；松开鼠标、尺寸稳定后自动按新显示":
        "Dragging the detached window only stretches the texture for smoothness; after release the size settles and the render",
    "尺寸更新渲染分辨率。初始分辨率可用 FT2SCOPE_SCOPE_SIZE 指定。":
        "resolution is updated to the new display size. Initial resolution: FT2SCOPE_SCOPE_SIZE.",
    "示波器开关（关闭 = 对应轨道静音）": "Scope channels (off = corresponding track muted)",
    "全部启用": "Enable all",
    "全部禁用": "Disable all",
    "相位锁定（周期步进）": "Phase lock (period stepping)",
    "重新捕获": "Re-acquire",
    "初始捕获": "Initial capture",
    "边沿锁定（无过零）": "Edge lock (no zero-crossing)",
    "触发状态: %s · 周期 %d 采样": "Trigger: %s · period %d samples",
    "居中采用强制过零 + 滞回过零触发 + 相位预测锁定；无过零波形自动改用最陡上升沿。":
        "Centering: forced zero-cross + hysteresis trigger + phase prediction; waveforms without zero-crossings use the steepest rising edge.",
    "提示: 当前波形周期长于时间跨度，画面上没有可对齐的重复特征，请加大“水平时间跨度”。":
        "Tip: waveform period is longer than the time span, so there is no repeating feature to align. Increase the time span.",
    "重新触发相位": "Re-trigger phase",
    "恢复默认": "Restore defaults",
    # log window
    "日志 - FT2Scope": "Log - FT2Scope",
    "自动滚动": "Auto-scroll",
    "启用日志": "Enable log",
    "记录内部 DEBUG": "Record internal DEBUG",
    "过滤": "Filter",
    "清空": "Clear",
    "导出全部": "Export all",
    "总计 %llu 条 / 显示 %zu 条": "Total %llu / shown %zu",
    # menus
    "打开模块...": "Open module...",
    "保存模块...": "Save module...",
    "从头播放": "Play from start",
    "从当前位置播放": "Play from cursor",
    "单 Pattern 循环": "Loop single pattern",
    "跟随播放 (Follow Song)": "Follow Song",
    "日志窗口": "Log window",
    "关于 FT2Scope": "About FT2Scope",
    "文件": "File", "视图": "View", "选项": "Options", "帮助": "Help",
    "播放": "Playback",
    "退出": "Exit",
    "停止": "Stop",
    "右Ctrl": "Right Ctrl", "右Alt": "Right Alt",
    "停靠示波器": "Dock scope", "分离示波器": "Detach scope",
    # dialogs
    "输入 XM / MOD / S3M 模块路径，或将文件拖入窗口：":
        "Enter an XM / MOD / S3M module path, or drop a file into the window:",
    "保存为 FT2 兼容的 XM 模块（所有 pattern 编辑立即写入）：":
        "Save as an FT2-compatible XM module (all pattern edits are written immediately):",
    "路径": "Path",
    "打开": "Open",
    "保存": "Save",
    "取消": "Cancel",
    # toolbar
    "跟随 ON": "Follow ON",
    "跟随 OFF": "Follow OFF",
    "循环Pattern": "Loop Pat",
    "八度 %d  乐器 %d": "Octave %d  Instrument %d",
    "从头": "Start",
    "当前": "Curr",
    "插值": "Interpolation",
    "停靠": "Dock",
    "分离": "Detach",
    "设置": "Settings",
    "日志": "Log",
    # info / status
    "模块信息": "Module Info",
    "标题: %s": "Title: %s",
    "文件: %s": "File: %s",
    "通道: %d    乐器: %d": "Channels: %d    Instruments: %d",
    "位置: Order %d/%d  Row %d": "Position: Order %d/%d  Row %d",
    "速度: BPM %d  Speed %d": "Speed: BPM %d  Speed %d",
    "主音量": "Master volume",
    "通道": "Channels",
    "示波器": "Oscilloscope",
    "水平时间跨度 %.0f ms · 强制过零 + 相位锁定 · %d FPS · 点击波形开关轨道":
        "Time span %.0f ms · forced zero-cross + phase lock · %d FPS · click waveform to toggle track",
    "示波器已分离为独立 ImGui 窗口（Ctrl+D 停靠）":
        "Scope detached as a standalone ImGui window (Ctrl+D to dock)",
    "示波器 - FT2Scope": "Oscilloscope - FT2Scope",
    "渲染分辨率 %d x %d · 拖动缩放松开后自动匹配新尺寸":
        "Render resolution %d x %d · auto-matches new size after resize",
    "状态: ": "State: ",
    "光标 %02X:%02X  P%02X  Ch%02d": "Cursor %02X:%02X  P%02X  Ch%02d",
    "BPM %d  Speed %d  Oct %d  Ins %d  %s  跟随:%s":
        "BPM %d  Speed %d  Oct %d  Ins %d  %s  Follow:%s",
    "已修改": "modified",
    "未修改": "unmodified",
    "示波器 %d FPS": "Scope %d FPS",
    "开": "ON",
    "关": "OFF",
    # about + title
    "FastTracker 2 桌面播放器": "FastTracker 2 Desktop Player",
    "音频引擎来自 8bitbubsy/ft2-clone（BSD-3-Clause），其重放器直接移植自 FT2 原始源码。":
        "Audio engine from 8bitbubsy/ft2-clone (BSD-3-Clause); its replayer is ported directly from the original FT2 source.",
    "六种重采样模式完整保留原始算术实现。界面使用 Dear ImGui。":
        "All six resampling modes retain the original arithmetic. UI uses Dear ImGui.",
    "关闭": "Close",
    "FT2Scope - FastTracker 2 播放器": "FT2Scope - FastTracker 2 Player",
    # engine_glue
    "提示": "Note",
    # phase_test output
    "正弦 220Hz": "sine 220Hz",
    "方波 50% 110Hz": "pulse 50% 110Hz",
    "脉冲 12.5% 110Hz": "pulse 12.5% 110Hz",
    "脉冲 4% 110Hz": "pulse 4% 110Hz",
    "锯齿 110Hz": "saw 110Hz",
    "三角 110Hz": "tri 110Hz",
    "偏置正弦(DC 0.7)": "sine+DC 0.7",
    "低音正弦 27.5Hz(10ms窗)": "bass sine 27.5Hz (10ms window)",
    "低音正弦 27.5Hz(300ms窗)": "bass sine 27.5Hz (300ms window)",
    "极低 3Hz(600ms窗)": "very low 3Hz (600ms window)",
    "正弦+鼓点瞬态": "sine + drum transient",
    "双音(基频+二次谐波)": "two-tone (fundamental + 2nd harmonic)",
    "带噪正弦(SNR 20dB)": "noisy sine (SNR 20dB)",
    "调幅音(慢包络)": "AM tone (slow envelope)",
    "== 相位锁定验收（30 帧预热 + 210 帧测量，误差单位=采样）==":
        "== Phase-lock acceptance (30-frame warmup + 210-frame measure, error in samples) ==",
    "均值:误差": "mean:err",
    "过零:误差": "zero:err",
    "均值:最大": "mean:max",
    "过零:最大": "zero:max",
    "跳帧": "skips",
    "模式0/1/2/3": "mode0/1/2/3",
    "波形": "waveform",
    "可锁定波形: 均值居中 %d/%d 通过，强制过零 %d/%d 通过":
        "Lockable waveforms: mean-center %d/%d passed, forced-zero %d/%d passed",
}

def translate(path):
    with io.open(path, encoding="utf-8") as f:
        s = f.read()
    orig = s
    for old, new in PRE:
        s = s.replace(old, new)
    for k in sorted(M, key=len, reverse=True):
        s = s.replace(k, M[k])
    if s != orig:
        with io.open(path, "w", encoding="utf-8") as f:
            f.write(s)
        return True
    return False

for p in sys.argv[1:]:
    print(("CHANGED  " if translate(p) else "nochange ") + p)
