# 2AHermes 产品需求文档 (PRD)

> 版本: v0.25-base | 日期: 2026-08-12 | 状态: 草案

---

## 1. 产品定位

### 1.1 一句话描述
**2AHermes** 是一个运行在嵌入式 ARM 设备上的 AI 数字人引擎，提供低延迟、高画质的 3D 虚拟人实时渲染和自然语言交互。

### 1.2 目标用户
- 智能家居/桌面伴侣设备用户
- 想要低成本部署数字人交互界面的开发者
- 嵌入式 AI 终端产品集成商

### 1.3 核心价值主张
| 维度 | 价值 |
|------|------|
| 性能 | Mali GPU 原生渲染，20FPS GGX PBR，无需 x86 CPU/GPU |
| 成本 | 基于 ¥500 级 RK3588 开发板，替代 ¥3000+ 的 x86 方案 |
| 独立性 | 无浏览器依赖，纯 C 原生渲染，内存占用极低 |
| 离线 | 核心渲染完全离线，仅 AI 对话需网络 |

---

## 2. 功能需求 (按优先级)

### P0 — 基本可用 (v0.25 已实现)

| ID | 功能 | 描述 | 状态 |
|----|------|------|:--:|
| F1 | VRM 加载渲染 | 加载 VRM/glTF 模型，PBR 渲染到屏幕 | ✅ |
| F2 | 骨骼蒙皮动画 | 骨骼驱动顶点变形，呼吸+微动 | ✅ |
| F3 | Morph 表情 | Morph Target 驱动面部表情变化 | ✅ |
| F4 | GGX PBR 着色 | 物理光照：GGX NDF + Smith-G + Schlick F | ✅ |
| F5 | DRM 直出 | GBM→DRM→DSI 屏幕，无中间层 | ✅ |
| F6 | HTTP 状态同步 | 轮询 /state 获取表情/情绪/说话状态 | ✅ |
| F7 | 摄像头画中画 | JPEG 快照解码叠加右下角 | ✅ |
| F8 | 星空粒子背景 | GPU 粒子着色器背景 | ✅ |

### P1 — 交互增强 (下一阶段)

| ID | 功能 | 描述 |
|----|------|------|
| F9 | AI 对话集成 | DeepSeek API → 文字回复 → TTS 语音 |
| F10 | 语音唤醒 | 关键词检测唤醒 (如 "Hermes") |
| F11 | 情绪感知 | 根据对话文本检测情绪 → 驱动表情 |
| F12 | 多模型切换 | 运行时切换不同 VRM 角色 |
| F13 | OTA 更新 | 远程推送新版本/新模型 |
| F14 | 设置面板 | 亮度/音量/角色/语气配置 |

### P2 — 画质与性能 (中期)

| ID | 功能 | 描述 |
|----|------|------|
| F15 | PBR 完整通道 | normal/roughness/metallic/occlusion 贴图 |
| F16 | 环境光照 | IBL (Image Based Lighting) + HDR 环境贴图 |
| F17 | 阴影 | 实时阴影映射 (Shadow Mapping) |
| F18 | 后处理 | Bloom, DOF, 色调映射增强 |
| F19 | 多 Morph Target | 混合多个 Morph Target (表情融合) |
| F20 | 裙摆/头发物理 | 弹簧质点或 Verlet 积分 |
| F21 | PBR 透明/玻璃 | Order-independent transparency |

### P3 — 平台扩展 (长期)

| ID | 功能 | 描述 |
|----|------|------|
| F22 | 多显示器 | HDMI + DSI 双屏不同内容 |
| F23 | Vulkan 后端 | 性能更好、更现代的渲染 API |
| F24 | WebRTC 串流 | 低延迟视频流到远程客户端 |
| F25 | 插件系统 | 第三方扩展: 新动画/新 shader |
| F26 | 多语言 TTS | 英文/日文语音合成 |
| F27 | 本地 LLM | 边缘推理 (llama.cpp, 量化模型) |

---

## 3. 非功能性需求

### 3.1 性能
| 指标 | 目标 | 当前 v0.25 |
|------|------|-----------|
| 帧率 | ≥20 FPS | 20 FPS (锁定) |
| 单帧渲染 | <50ms | ~27ms |
| 启动时间 | <5s | ~3s |
| GPU 温度 | <85°C | 待测 (DRM 模式) |
| 内存占用 | <500MB | ~200MB (含模型) |

### 3.2 可靠性
- **自动重启**: systemd Restart=always, RestartSec=5
- **崩溃恢复**: SIGTERM 优雅退出，释放 DRM/GPU 资源
- **掉电保护**: 无持久化状态，重启即恢复

### 3.3 兼容性
| 平台 | 支持状态 |
|------|:--:|
| RK3588(S) + Mali-G610 | ✅ |
| RK3588 + Mali-G610 | ✅ |
| 其他 ARM Mali (G52/G57/G78) | 待验证 |
| x86 + Mesa | 待验证 |

### 3.4 安全性
- 无网络监听端口 (原生渲染器仅主动发起 HTTP)
- API Key 通过环境变量注入
- 摄像头流仅本地 localhost 访问

---

## 4. 用户体验流

### 4.1 首次开机
```
设备上电
  → systemd 启动 vrm-native + vrm-demo + vrm-camera
  → 屏幕显示星空背景
  → 加载默认 VRM 模型 (Victoria_Rubin)
  → 数字人出现在屏幕中央，微微呼吸
  → 等待用户交互
```

### 4.2 对话交互
```
用户: "今天天气怎么样？"
  → server.py → DeepSeek API
  → 回复: "今天晴天，适合出门散步哦~"
  → TTS 生成语音 → 播放
  → 渲染器检测 talking=true → 随机张嘴/闭嘴动画
  → 情绪 = happy → 微笑 Morph
  → 回复结束 → 恢复中性表情
```

### 4.3 空闲状态
```
无交互 > 10s
  → 数字人轻微呼吸 + 随机眨眼
  → 摄像头画中画显示 (如果有)
  → 星空背景缓慢旋转
  → 等待语音唤醒或 Web UI 输入
```

---

## 5. 竞品对比

| | 2AHermes v0.25 | VSeeFace | Live2D | MetaHuman |
|------|:--:|:--:|:--:|:--:|
| 硬件要求 | RK3588 (ARM) | x86 GTX 1060+ | x86/ARM 中端 | x86 RTX 2080+ |
| 渲染 API | GLES/GBM | DirectX/OpenGL | OpenGL | Unreal Engine |
| VRM 支持 | ✅ | ✅ | ❌ (Cubism) | ❌ |
| 离线运行 | ✅ (核心) | ✅ | ✅ | ❌ |
| 摄像头跟踪 | ❌ (静态) | ✅ | ✅ | ✅ |
| 语音口型 | ❌ (简单) | ✅ | ✅ | ✅ |
| AI 对话 | ✅ DeepSeek | ❌ | ❌ | 需要插件 |
| 成本/设备 | ~¥500 | ~¥5000 | ~¥3000 | ~¥15000 |

---

## 6. 路线图

```
2026 Q3 (当前)
  ├─ v0.25: PBR + MSAA + DRM 直出 ✅
  ├─ v0.26: 系统架构文档 + PRD 定稿
  ├─ v0.27: AI 对话完整集成
  └─ v0.28: 语音唤醒 + 多模型切换

2026 Q4
  ├─ v0.30: PBR 完整通道 (法线/粗糙/金属贴图)
  ├─ v0.31: Shadow Mapping
  └─ v0.32: 性能优化 (GLES 3.2 升级)

2027 Q1
  ├─ v0.40: Vulkan 后端
  └─ v0.50: 本地 LLM 推理
```

---

## 7. 风险与假设

### 7.1 技术风险
| 风险 | 影响 | 缓解 |
|------|------|------|
| Mali 驱动不成熟 | page flip 不支持，需 SetCrtc 回退 | 已实现回退策略 |
| GPU 过热降频 | 帧率下降，服务不稳定 | 温度监控 + 动态降帧 |
| DeepSeek API 变动 | 对话功能中断 | 支持多 LLM 后端切换 |

### 7.2 假设
1. 目标设备拥有 Mali-G610 或同等 GPU
2. DSI 屏幕分辨率在 1080p~2K 范围
3. 用户有基础 Linux 操作能力
4. 网络连接用于 AI 对话 (可降级为离线)

---

## 8. 术语表

| 术语 | 说明 |
|------|------|
| VRM | Virtual Reality Model, 基于 glTF 2.0 的 3D 虚拟人格式 |
| GBM | Generic Buffer Management, Linux DRM 缓冲管理 |
| DRM/KMS | Direct Rendering Manager / Kernel Mode Setting |
| DSI | Display Serial Interface, 嵌入式屏幕接口 |
| PBR | Physically Based Rendering, 物理渲染 |
| GGX | GGX/Trowbridge-Reitz 法线分布函数 |
| Morph Target | 形态目标, 用于面部表情变形 |
| Skinning | 骨骼蒙皮, 骨骼驱动顶点变形 |
| TTS | Text To Speech, 文字转语音 |
| MSAA | Multi-Sample Anti-Aliasing, 多重采样抗锯齿 |
| ACES | Academy Color Encoding System, 电影级色调映射 |
