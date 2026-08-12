# 2AHermes — VRM Digital Human Renderer

双渲染管线：Three.js WebGL (Chrome) + 原生 GLES/GBM (Mali GPU)

## 项目结构

```
.
├── native_renderer.c    # 原生 C 渲染器 (v0.23+)
├── Makefile             # 编译: gcc + GLES2/EGL/GBM
├── linmath.h / cgltf.h / stb_image.h  # 依赖
├── VERSIONS.md          # 完整版本记录 (v0.1.0 → v0.24.0)
├── web/                 # Chrome/WebGL 时代源码 (v0.1–v0.19)
│   ├── server.py        # Python HTTP 后端 (:8090)
│   ├── index.html       # Kiosk 页面
│   ├── main.js          # Three.js 渲染器
│   └── src/main.js      # 数字人主逻辑
└── models/              # VRM 模型 (.vrm)
```

## 版本线

| Tag | 版本 | 渲染引擎 | 关键特性 |
|-----|------|----------|----------|
| v0.1.0 | Web 时代起点 | Three.js WebGL | 初始移植新机器 |
| v0.7.0 | 大脑连接 | Three.js WebGL | Hermes 对话能力 |
| v0.19.0 | Web 终版 | Three.js WebGL | 摄像头 PiP — WebGL 最后一版 |
| v0.23 | 原生起点 | GLES/GBM | 骨骼动画 + 双 Shader |
| v0.24 | PBR 升级 | GLES/GBM | GGX PBR + ACES + highp |

## 编译 (2AOFFICE)

```bash
gcc -O2 -std=gnu11 -o native_renderer native_renderer.c \
    -lEGL -lGLESv2 -lgbm -lm -lpthread -lcurl
```
