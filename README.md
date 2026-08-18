# 2AMate

智能家居数字人 —— 会聊天，更会管家。

基于 2AHermes 原生渲染器架构，在 RK3588S（Mali G610）+ 竖屏 DSI 面板上运行：
原生 GLES/DRM 直出数字人，本地语音对话，通过 Home Assistant 控制米家设备（灯、空调）。

## 架构

```
 麦克风 → whisper STT(本地) → DeepSeek LLM (function calling) ─┐
                                    ↑                          ↓
                             piper TTS(本地) ← 结果      HA connector
                                    ↑                     (REST)
                                    └────── 播报反馈           ↓
                                                     Home Assistant ──→ 米家灯/空调
 LVGL UI/口型表情 ← /state 轮询 ← brain server (8090)
```

- **renderer/**：原生 DRM 渲染器（沿用 2AHermes v0.34：VRM 加载、FBO 90°旋转、触摸）
  - **UI 已重写为中文智能家居面板**：FreeType 加载 NotoSansSC，灯开关卡片、
    空调控制卡片（电源/温度±）、状态点（待机/聆听/思考/说话）、回复框、TALK 按钮
- **brain/**：大脑服务（whisper STT + DeepSeek function calling + piper TTS + HA 对接）
- 两者通过 `127.0.0.1:8090/state` 解耦，协议与 2AHermes 兼容

## 目录

```
2AMate/
├── Makefile                  # 渲染器构建（gcc + LVGL 288 源文件）
├── renderer/                 # C 渲染器 + LVGL + 触摸
├── brain/
│   ├── server.py             # 大脑服务：/state /stt /brain /say /devices
│   ├── ha_connector.py       # Home Assistant REST 客户端（中文名模糊匹配实体）
│   ├── llm_tools.py          # LLM function calling：灯/空调控制 + 状态查询
│   ├── config.example.yaml   # 配置模板（HA token、piper 路径等）
│   └── requirements.txt      # openai-whisper, pyyaml
├── 2amate-brain.service      # systemd：大脑服务
├── 2amate-renderer.service   # systemd：渲染器
└── docs/SETUP.md             # 部署指南（含 HA + 米家集成）
```

## 快速开始

详见 [docs/SETUP.md](docs/SETUP.md)。TL;DR：

```bash
# 设备 (2AOFFICE) 上
make                                        # 编译渲染器
python3 -m venv venv && venv/bin/pip install -r brain/requirements.txt
cp brain/config.example.yaml brain/config.yaml   # 填 HA token
systemctl enable --now 2amate-brain 2amate-renderer
```

## 与 2AHermes 的关系

| 模块 | 来源 | 改动 |
|------|------|------|
| DRM 渲染器 / LVGL / 触摸 | 沿用 2AHermes v0.34 | 暂不动；横竖屏适配问题单列修复 |
| 语音 pipeline | 重写（原 v0.22 为 edge-tts 云端） | whisper+piper 全本地 |
| LLM | DeepSeek | 新增 function calling |
| HA connector | 新增 | REST + 中文实体名模糊匹配 |
