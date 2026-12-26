# ViceTuner — 简体中文说明

本分支在 **HSgod/ViceTuner 最新版（v2.4.4）** 基础上，为 Web UI 增加**运行时可切换的简体中文界面**。

## 语言切换（不替换英文）

- 默认语言：**English**（英文界面与上游完全一致，不改写英文源文本）。
- 右上角新增语言下拉框：`English` / `简体中文`。
- 选择 `简体中文` 后页面按运行时词典翻译（四页签、设置项、说明、预设、诊断与提示）；选择 `English` 立即恢复英文。
- 选择会保存到浏览器 `localStorage`（`vt_lang`），不写入主机配置；清除浏览器站点数据或选回 English 即可恢复默认。

## 同步的上游功能（v2.4.4）

- 最新 **v2.4.4**：Universal Retail XOM Support（所有构建）、Live XOM Graphics Fix、Persistent FOV/Aspect（镜头 FOV/超宽比例持久化）、CSettingsManager 未映射版本自动应用 XOM 实时项。
- v2.4.3b 基础：

- PS5 固件支持扩展至 **14.42**（含 14.00 / 14.10 / 14.20 / 14.22 / 14.23 / 14.40 / 14.42）。
- **Full Mode & FrameGen Fix for FW 14.xx FPKG**、Retail XOM Data-Only Mode、XOM Graphics/FPS 遥测、Close Game Fix、可选 **Skip Intro**（Rockstar 标志片头跳过）。
- 重设计四页 Web UI：Quick / Tuning / Visuals / System，Web UI 地址 `http://<PS5-IP>:6160`。
- 其余玩法、安装与 English 文档以 [`README.md`](README.md) 为准。

## 中文覆盖范围

- 静态界面：标题、状态、四个页签、警告条、区块标题、按钮、快捷键说明。
- 动态渲染：预设卡片、Tuning 各项标签与说明、下拉选项、诊断网格、实时帧时间/FPS 信息、开关/提示。
- 保留技术名词：`PSSR`、`TAA2U`、`RCAS`、`ATW`、`LOD`、`DRS`、`VRR`、`LFC`、`XOM`、`FSELF`、`FPKG` 等。

## 分支与上游合并

- 分支 `zh-cn-i18n` 直接基于 `HSgod/ViceTuner:main`（v2.4.4），只新增 `ui/index.html` 内的语言选择器 + 运行时词典和本中文文档，**不修改任何英文源字符串**，便于上游直接合并。
- 上游继续更新时，新增的英文文案在中文模式下若暂无词条会原样显示英文；补齐词典即可，不会影响英文默认界面。

## 原中文分支

`lzq960605/ViceTuner-zh` 的 `main` 分支保留同步后的中文版；上游合并入口见 PR。