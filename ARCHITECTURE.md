# 2AHermes 软件架构文档

> 版本: v0.25 | 日期: 2026-08-12 | 作者: Patrick

---

## 1. 概述

**2AHermes** 是一个运行在瑞芯微 RK3588(S) 嵌入式平台上的 3D 数字人渲染引擎，核心能力是将 VRM (glTF 2.0) 格式的虚拟人模型实时渲染到本地显示器。项目经历两个时代：Web 时代（v0.1–v0.19，Three.js/WebGL）和原生时代（v0.23–v0.25，C + GLES/GBM）。

**当前稳定版本 v0.25** 采用纯 C 实现，通过 Mali-G610 GPU 的 OpenGL ES 3.2 + GBM/DRM 直接输出到 DSI 屏幕，支持 GGX PBR 着色、骨骼蒙皮动画、Morph Target 表情、摄像头画中画、HTTP 状态同步和 TTS 语音交互。

### 关键指标

| 指标 | 数值 |
|------|------|
| 渲染分辨率 | 2480×1860 (DSI 竖屏) |
| 目标帧率 | 20 FPS |
| 平均帧时 | ~27ms (GGX PBR + Skinning) |
| GPU | Mali-G610, OpenGL ES 3.2 |
| 支持骨骼 | ≤256 joints |
| 支持网格 | ≤256 meshes |
| 支持 Morph Group | ≤32 |

---

## 2. 系统架构

### 2.1 架构总览

```
┌─────────────────────────────────────────────────────────┐
│                    2AHermes 系统                         │
├─────────────────────────────────────────────────────────┤
│                                                         │
│  ┌──────────┐  ┌──────────┐  ┌──────────────────────┐  │
│  │DeepSeek  │  │  Web UI  │  │  摄像头 (MJPEG)      │  │
│  │ 大脑     │  │ :8090    │  │  :8091               │  │
│  └────┬─────┘  └────┬─────┘  └──────────┬───────────┘  │
│       │              │                   │               │
│       │     ┌────────┴───────────────────┘               │
│       │     │  HTTP 状态同步层 (polling)                │
│       │     │  /state → morph weights, emotion, talking │
│       │     │  /morph → 覆盖 morph 权重                 │
│       │     │  /snapshot → 摄像头帧 (JPEG)              │
│       │     └────────┬───────────────────┐               │
│       │              │                   │               │
│  ┌────┴──────────────┴───────────────────┴──────────┐   │
│  │          原生渲染核心 (native_renderer_drm)        │   │
│  │                                                    │   │
│  │  ┌─────────────┐  ┌──────────────┐  ┌──────────┐ │   │
│  │  │ VRM 加载    │  │ 骨骼动画    │  │ 表情驱动  │ │   │
│  │  │ (cgltf)     │──│ (Skinning)   │──│ (Morph)   │ │   │
│  │  └─────────────┘  └──────────────┘  └──────────┘ │   │
│  │                    │                              │   │
│  │  ┌─────────────────┴─────────────────────────┐   │   │
│  │  │      GGX PBR 着色管线 (GLES 3.2)          │   │   │
│  │  │  ┌──────┐ ┌──────┐ ┌──────┐ ┌────────┐  │   │   │
│  │  │  │GGX D │ │Smith │ │Schlick│ │ACES    │  │   │   │
│  │  │  │NDF   │ │Geo   │ │Fresnel│ │Tonemap │  │   │   │
│  │  │  └──────┘ └──────┘ └──────┘ └────────┘  │   │   │
│  │  └─────────────────┬─────────────────────────┘   │   │
│  │                    │                              │   │
│  │  ┌─────────────────┴─────────────────────────┐   │   │
│  │  │     组合输出 (星空 + 模型 + 摄像头 PiP)   │   │   │
│  │  └─────────────────┬─────────────────────────┘   │   │
│  │                    │                              │   │
│  │  ┌─────────────────┴─────────────────────────┐   │   │
│  │  │  GBM Surface → DRM KMS → DSI 屏幕直出    │   │   │
│  │  └───────────────────────────────────────────┘   │   │
│  └──────────────────────────────────────────────────┘   │
│                                                         │
└─────────────────────────────────────────────────────────┘
```

### 2.2 部署拓扑

```
  ┌──────────────┐      SSH:2223      ┌──────────────────────┐
  │ 跳板机       │ ◄────────────────► │ 2AOFFICE             │
  │ 74.211.106.95│                    │ (linaro-alip)        │
  │ (Hermes运行) │                    │ RK3588S + Mali-G610  │
  └──────┬───────┘                    │ DSI: 2480×1860 竖屏  │
         │                            └──────────────────────┘
         │ SSH:2222
         │          ┌──────────────────────┐
         └─────────►│ 2AHOME               │
                    │ (linaro-alip)        │
                    │ RK3588 + Mali-G610   │
                    └──────────────────────┘
```

---

## 3. 核心模块

### 3.1 渲染核心 (`native_renderer_drm.c`, ~1308行)

**技术栈**: C11, OpenGL ES 2.0/3.2, GBM, DRM/KMS

#### 3.1.1 VRM 模型加载
- **库**: cgltf (单头文件 glTF 2.0 解析器)
- **流程**: 解析 glTF → 提取 mesh/primitive → 上传 VBO/EBO → 加载纹理 (stb_image → glTexImage2D)
- **支持功能**: Position/Normal/UV/Joints/Weights 顶点属性，Morph Target (单目标)，PBR 材质 (baseColor, roughness, metallic, emissive, alpha mode)

#### 3.1.2 骨骼动画系统
- **关节数**: ≤256
- **算法**: 递归计算节点世界矩阵 → `joint_mat = world × inv_bind` → 传输到 shader uniform
- **动画**: 呼吸 (spine Y scale ±0.8%) + 点头 (head X rotation ±2.3°)
- **Shader**: 顶点蒙皮 `pos = Σ(joint_mat[j] × weight) × pos`

#### 3.1.3 Morph Target 表情
- **组数**: ≤32
- **双数据源合并**: HTTP 覆盖优先，无 HTTP 时使用自动动画（眨眼 4s 周期 + 循环波形）
- **Shader**: `pos += morph_pos × weight`

#### 3.1.4 GGX PBR 光照模型
```
D (法线分布): GGX/Trowbridge-Reitz
G (几何遮蔽): Smith-GGX (分离形式)
F (菲涅尔):  Schlick 近似
漫反射:      Disney diffuse (1-F) × (1-metallic)
环境光:      半球混合 (ambient × 0.5/1.5 随法线Y插值)
色调映射:    ACES 近似 (color/(color+1)) + Gamma 2.2
附加:        Rim lighting (菲涅尔效果)
```

#### 3.1.5 显示输出管线
```
EGL + GBM Surface (XRGB8888, SCANOUT flag)
    ↓
渲染到 GBM Surface (glDrawElements × N meshes)
    ↓
glFinish() 确保渲染完成
    ↓
eglSwapBuffers() 交换前后缓冲
    ↓
gbm_surface_lock_front_buffer() 获取扫描缓冲
    ↓
drmModeAddFB() 创建 DRM framebuffer
    ↓
drmModeSetCrtc() 直接推屏 (Mali 不支持 page flip)
    ↓
gbm_surface_release_buffer() 释放旧缓冲
```

### 3.2 Python 服务层 (`server.py`, ~400行)

**端口**: 8090

| 端点 | 功能 |
|------|------|
| `GET /` | 返回 `index.html` (Web UI) |
| `GET /state` | JSON 状态: emotion, talking, blink, morph权重 |
| `POST /morph` | 设置 morph 权重 `{"Face.baked": 0.5}` |
| `POST /chat` | 对话接口: 调用 DeepSeek API → TTS → 返回音频 + 情绪 |
| `GET /audio/<hash>` | 获取缓存的 TTS 音频 |

### 3.3 摄像头服务 (`camera_server.py`, ~80行)

**端口**: 8091

| 端点 | 功能 |
|------|------|
| `GET /snapshot` | 返回 JPEG 快照 (原生渲染器用 stb_image 解码) |
| `GET /stream` | MJPEG 流 (Web UI 用) |

### 3.4 Web 前端 (`index.html` + `main.js`)

- Three.js WebGL 渲染器 (Web 时代遗留，现在作为管理面板)
- 对话输入、模型切换、设置面板
- 摄像头画中画显示

---

## 4. 数据流

### 4.1 对话交互流
```
用户输入文字
    → server.py → DeepSeek API → 文字回复
    → 情绪检测 → 更新 /state
    → edge-tts 生成语音 → 缓存 MP3
    → 播放语音 + 更新 talking 状态
    → 原生渲染器轮询 /state → 驱动表情 & 口型
    → 实时渲染到屏幕
```

### 4.2 状态同步流
```
server.py 维护:
  _morph_state:  {"Face.baked": 0.0, ...}
  _emotion_state: {"emotion": "neutral", "talking": false, "blink": 0.0}

原生渲染器 HTTP 线程:
  GET /state (每秒轮询)
    → 解析 JSON
    → 写入 SharedState (加锁)
    → 渲染线程读取 → morph权重 + emotion

Web UI / chat 接口更新状态:
    → 修改 _morph_state / _emotion_state
    → 下一轮 poll 被渲染器读走
```

### 4.3 摄像头流
```
物理摄像头
    → camera_server.py /snapshot (JPEG)
    → 原生渲染器 camera_thread (HTTP GET, ~2fps)
    → stb_image 解码 → glTexImage2D
    → 叠加到屏幕右下角 (25% 画中画)
```

---

## 5. 进程与服务

| systemd 服务 | 二进制 | 端口 | 描述 |
|-------------|--------|------|------|
| vrm-native | native_renderer_drm | - | 原生渲染器 (当前 v0.25) |
| vrm-demo | server.py | 8090 | HTTP 后端 + Web UI |
| vrm-camera | camera_server.py | 8091 | 摄像头 MJPEG |
| vrm-kiosk | Chromium --kiosk | - | Web 版 kiosk (已停用) |

**当前运行模式**: vrm-native (直接 DRM 推屏) + vrm-demo + vrm-camera

---

## 6. 版本演进

| 版本 | 类型 | 核心特征 |
|------|------|----------|
| v0.1–v0.7 | Web | Three.js, 基础渲染, Hermes 中转 |
| v0.19 | Web | DeepSeek 直调, 玻璃拟态 UI, 摄像头, 情绪/唇形 |
| v0.23 | 原生 | Mali GBM 原生渲染器, 基础漫反射 |
| v0.24 | 原生 | GGX PBR + ACES 色调映射 |
| v0.25 | 原生 | 法线贴图 + 4x MSAA + 切线计算 + DRM 直出 |
| v0.26 | 原生 | (当前) v0.25 + DRM/KMS 屏幕输出 |

---

## 7. 技术债务与约束

### 7.1 已知限制
- **Mali DRM 无 page flip**: 每次用 drmModeSetCrtc 全量刷新，效率低于原子翻页
- **单 Morph Target**: glTF 支持多 target 混合，当前只取 targets[0]
- **HTTP 轮询**: /state 每秒轮询有 1s 延迟，应改 Unix socket 或共享内存
- **无 PBR 贴图通道**: 未加载 normal/roughness/metallic/occlusion 贴图
- **软编码模型路径**: 模型文件路径写死在 systemd service ExecStart

### 7.2 平台约束
- GLES 2.0 API (可升级到 3.2 提升性能)
- DSI 固定竖屏分辨率 (非标准 16:9)
- Mali GPU 驱动不支持某些 EGL 扩展

---

## 8. 代码结构

```
/opt/vrm-renderer/
├── native_renderer_drm.c   # 渲染器主程序 (1308行)
├── native_renderer_pbr.c   # v0.25 离屏基准版本
├── native_renderer.c       # v0.23 原始版本
├── server.py               # HTTP 后端
├── camera_server.py        # 摄像头服务
├── index.html              # Web UI
├── main.js                 # Web UI 逻辑
├── cgltf.h                 # glTF 解析器
├── stb_image.h             # 图像加载
├── linmath.h               # 数学库 (mat4x4, vec3等)
├── models/
│   ├── Victoria_Rubin.vrm  # 主模型
│   ├── sample.vrm          # 简化模型
│   └── *.vrm               # 其他模型
├── tts_cache/              # TTS 音频缓存
├── dist/                   # Web 前端构建产物
├── web/                    # Web 时代源码归档
├── Makefile                # 旧版构建 (Web 时代)
└── VERSIONS.md             # 版本说明
```

---

## 9. 编译

```bash
# v0.25 原生渲染器
gcc -O2 -std=gnu11 -I/usr/include/libdrm \
    -o native_renderer_drm native_renderer_drm.c \
    -lEGL -lGLESv2 -lgbm -ldrm -lm -lpthread

# 依赖
# libdrm-dev libgbm-dev libegl1-mesa-dev libgles2-mesa-dev
```

---

## 10. 附录: 关键数据结构

### SharedState (渲染同步)
```c
typedef struct {
    float morph_weights[32];  // Morph target 权重
    int morph_weight_count;   // 有效权重数
    char expression[64];      // 当前表情名
    char emotion[64];         // 情绪标签 (neutral/happy/sad/angry/surprised)
    int talking;              // 是否在说话
    float eye_blink;          // 眨眼值
    pthread_mutex_t lock;     // 线程锁
} SharedState;
```

### Mesh (网格)
```c
typedef struct {
    int index_count;
    GLuint vbo_pos, vbo_norm, vbo_uv, vbo_idx;
    GLuint vbo_morph_pos, vbo_morph_norm;
    GLuint tex;
    int has_tex, has_morph;
    float base_color[4];
    float alpha_cutoff;
    int alpha_mode;
    int morph_group;
    int has_skin;
    GLuint vbo_joints, vbo_weights;
    float roughness, metallic;
    float emissive[3];
} Mesh;
```

### Joint 动画数据
```c
static int    g_joint_count;             // 关节数量
static int    g_joint_nodes[256];        // 关节 → glTF node 索引
static float  g_inv_bind[256*16];        // 逆绑定矩阵
static float  g_joint_mats[256*16];      // 当前帧关节矩阵 (world × inv_bind)
static float  g_joint_base[256*16];      // T-pose 基准矩阵
```
