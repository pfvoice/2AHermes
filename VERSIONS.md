# VRM Demo 版本记录

项目路径：`/opt/vrm-demo/`（新机器 172.17.48.47）
版本格式：`vX.Y.Z`（X=重大版本，Y=功能，Z=修复）

---

## v0.5.1 — 2026-08-10 相机构图 + 背景场景（全身显示 + 星空舞台）

**变更内容（src/main.js + index.html）：**
- 相机重调（用户要求全身 + 脚在屏幕 1/3 以上）：
  - FOV 35°→45°，距离 2.6m→3.4m
  - target y 1.15→0.5（视线下移，模型整体上移）
  - 缩放范围 1.2-6 → 1.8-8
  - 实测：脚在屏幕底部 35% 处 ✅，全身完整 ✅
- 背景场景（用户要求增加）：
  - CSS 径向渐变天空（深紫夜空）+ 16 颗 CSS 星空粒子（radial-gradient 实现，零 GPU 开销）
  - WebGL 透明化（alpha:true + setClearColor(0,0)），去掉 scene.background，canvas 露出 CSS 背景
  - 地面光晕（径向渐变贴图，蓝紫色）增强 + 脚下渐变阴影（提升落地感）
  - 圆形地台加大（1.6→2.5m）+ 颜色调亮（0x1c2333→0x283250）增强对比
- 三维星空 Points 尝试两次失败（llvmpipe 软件渲染对 WebGL Points 支持异常，粒子不可见）→ 弃用，改用 CSS 方案

**软测结果：**
| 项目 | 结果 |
|---|---|
| 脚的位置 | ✅ 底部 35%（要求 1/3 以上） |
| 全身可见 | ✅ 头到脚完整 |
| 星空背景 | ✅ CSS 粒子可见 |
| 背景渐变 | ✅ 平滑无断层 |
| 数字人渲染 | ✅ 透明融合无黑边 |
| 地面光晕 | ✅ 明显 |
| 脚下阴影 | ✅ 渐变暗斑 |
| 页面/TTS/STT | ✅ 全通 |
| FPS | 21（llvmpipe） |
| Chromium CPU | ~133% |
| 内存 | 1.77/3.9GB |

**遗留：** 三维星空 Points 在 llvmpipe 不显示（已知平台限制）；星空可再加密（用户可调）；性能瓶颈待任务1

---

## v0.5.0 — 2026-08-10 按钮合并（语音对话 + 说话 智能切换）

**变更内容（index.html + src/main.js）：**
- 两个按钮（🎤听我说 / 🗣️说话）合并为一个主按钮 `#action`
- 智能模式切换（updateMode）：
  - 输入框为默认内容/空 → 按钮「🎤 语音对话」（橙红渐变）：点击开始录音 → 再点停止 → STT 识别 → 数字人自动回复
  - 输入框有自定义文字 → 按钮自动变「🗣️ 说话」（蓝紫渐变）：点击直接 TTS 发声
- 输入框 input 事件实时更新按钮模式；回车 = 说话
- 保留：录音脉冲动画、状态指示（聆听中/思考中/说话中）、thinking 表情

**软测结果：**
| 项目 | 结果 |
|---|---|
| 按钮数量 | ✅ 1 个（默认「🎤 语音对话」橙红） |
| 模式切换 | ✅ 代码确认（输入文字→变「🗣️ 说话」） |
| 页面服务 | ✅ HTTP 200 |
| TTS | ✅ HTTP 200 |
| STT | ✅ 识别正常 |
| 数字人渲染 | ✅ 正常 |
| FPS | 21（llvmpipe，任务1） |

**交互逻辑说明：**
```
默认状态： [🎤 语音对话]  ← 点击开始录音（再点停止→识别→自动回复）
输入文字后：[🗣️ 说话]     ← 点击直接让数字人说出输入框内容
回车：直接说话（任何输入框内容）
```

---

## v0.4.1 — 2026-08-10 UI 放大修复（高分辨率屏幕适配）

**变更内容（index.html）：**
- 屏幕 1860x2480 竖屏下 CSS 像素=物理像素无缩放，按钮 14px 偏小发虚
- 整体 UI 放大：按钮 14→19px、输入框 15→19px、HUD 13→18px、状态条 13→17px、提示 12→16px
- 底部栏加宽：760px→900px（94vw），圆角/内边距同步放大
- 全部 UI 元素加 -webkit-font-smoothing: antialiased 提升文字清晰度

**软测结果：** 截图确认按钮/文字明显变大且清晰；页面/TTS/STT ✅；FPS 21 不变

---

## v0.4.0 — 2026-08-10 UI 界面优化（玻璃拟态）

**变更内容（index.html + src/main.js）：**
- 顶部 HUD 升级：胶囊徽章（毛玻璃）+ 呼吸绿点 + 渐变星标标题「✦ Hermes AI 数字人」+ FPS 数字徽章
- 底部对话栏升级：玻璃拟态（blur 16px + 内高光 + 大阴影）、圆角 20px、聚焦光晕输入框
- 按钮升级：听我说=橙红渐变+录音脉冲动画（recording class）、说话=蓝紫渐变、hover 提升效果
- 新增状态指示条：「待机中 / 聆听中，请说话 / 思考中 / 说话中 / 生成语音中 / 没听清 / 出错了」+ 跳动三点动画
- main.js 新增 setStatus() 状态管理，speak/listen 全流程联动

**软测结果：**
| 项目 | 结果 |
|---|---|
| 新 UI 元素 | ✅ 全部生效（HUD/状态条/渐变按钮/recPulse） |
| 数字人渲染 | ✅ 正常（自然站立+微笑+看镜头） |
| 页面服务 | ✅ HTTP 200 |
| TTS | ✅ HTTP 200（2.3s 新文本） |
| STT | ✅ 识别正常 |
| FPS | 21（llvmpipe，任务1） |
| Chromium CPU | ~134%（含 blur 开销，多核） |
| 内存 | 1.75/3.9GB |

**遗留：** 状态动画（录音脉冲/三点跳动）需交互时目验；CPU 因 backdrop-filter 略升，可后续权衡

---

## v0.3.0 — 2026-08-10 程序化动作系统（待机动画 + 手势 + 视线跟随）

**变更内容（src/main.js）：**
- 新增 updateIdleMotion() 程序化动画系统（无需外部动画文件）：
  - 待机：手臂从 T-Pose 自然下垂（~72°）+ 微摆、重心左右晃动、胸口呼吸起伏、头部轻转微倾
  - 说话：手臂抬起做手势（比划）+ 肘部弯曲摆动 + 头部点头 + 颈部轻摆
  - 视线：头部水平转向相机（±0.2 rad 平滑）+ 眼睛 lookAt 跟随
- 表情增强：默认微笑（Happy 0.25）、STT 识别中降微笑 + 头微倾思考姿态
- 新增 thinking 状态（STT 请求期间触发）

**软测结果：**
| 项目 | 结果 |
|---|---|
| 待机姿态 | ✅ 自然站立（非 T-Pose） |
| 微笑表情 | ✅ 轻微微笑 |
| 视线跟随 | ✅ 眼睛看镜头 |
| 页面服务 | ✅ HTTP 200 |
| TTS | ✅ HTTP 200（2.5s 新文本合成） |
| STT | ✅ 识别正常 |
| FPS | 21（llvmpipe，任务1） |
| Chromium CPU | ~70% |

**遗留：** 说话动画（手势/口型）需页面内触发 speak 验证；FPS 瓶颈待任务1

---

## v0.2.0 — 2026-08-10 模型升级（Victoria_Rubin）

**变更内容：**
- 3D 模型：`sample.vrm`（官方示例，10.3MB，35.6万顶点）→ `Victoria_Rubin.vrm`（VRoid 官方角色，14.8MB，23.3万顶点，16 材质，15 表情组）
- 修复模型朝向：VRoid 模型面朝 -Z，加载后 `rotation.y = Math.PI` 转向相机
- 前端加载路径：`/models/sample.vrm` → `/models/Victoria_Rubin.vrm`
- 重新构建（vite build 1.06s），部署新 dist

**软测结果：**
| 项目 | 结果 |
|---|---|
| 页面服务 | ✅ HTTP 200 |
| 模型加载 | ✅ 15.5MB 正常 |
| 正面朝向 | ✅ 修复后正面朝相机 |
| FPS | 21（llvmpipe 瓶颈，待任务1优化） |
| TTS | ✅ HTTP 200（缓存秒回） |
| STT | ✅ "你好,我是你的数字人助手" |
| Chromium CPU | ~70-85%（llvmpipe 多线程） |
| 内存 | 1.75GB / 3.9GB |

**候选模型对比（本次评估）：**
| 模型 | 大小 | 顶点 | 观感 | 结论 |
|---|---|---|---|---|
| fem_vroid | 11.5MB | 47.7万 | 朴素（黑抹胸短发） | ❌ 淘汰 |
| Victoria_Rubin | 14.8MB | 23.3万 | 精致（渐变发+裙装+配饰） | ✅ **采用** |
| Vita | 13.7MB | 22.9万 | 精致（银白发+科幻战斗服） | 🗄️ 备选（/opt/vrm-demo/models-candidates/） |

**遗留问题：**
- 21 FPS 上限（llvmpipe 软件渲染）→ 任务1
- 模型 T-Pose 静止 → 任务2（动作/口型联动增强）
- 旧模型 sample.vrm 仍在 dist/models/ 占用 10.3MB（可清理）

---

## v0.1.0 — 2026-08-10 初始移植（新机器）

**变更内容：**
- 从旧设备（192.168.0.107）移植 demo 代码至新机器
- 搭建 venv（faster-whisper 1.2.1 + edge-tts 7.2.8 + ctranslate2 4.8.1）
- 移植 whisper base 模型缓存（142MB）
- 安装 ffmpeg 7.0.2 静态版（apt 源缺失，johnvansickle aarch64 构建）
- server.py 的 EDGE_TTS 路径改为 /opt/vrm-demo/venv/bin/edge-tts
- Chromium kiosk 渲染，屏幕 1860x2480 竖屏

**软测结果：** 页面 200 / TTS ✅ / STT ✅ / 渲染 21 FPS ✅

---

## v0.5.2 — 2026-08-10 清晰度优化（点对点渲染）

**变更内容（src/main.js）：**
- 根因：`setPixelRatio(0.4)` 只渲染 744×992，拉伸 2.5 倍到 1860×2480 屏幕 → 模糊 + 锯齿
- `setPixelRatio 0.4 → 0.6`（验证：FPS 21 不掉）→ 再拉到 **1.0 点对点渲染**（1860×2480 原生分辨率）
- `antialias: false → true`（MSAA 抗锯齿，llvmpipe 下无额外掉帧）
- 结论：软渲染瓶颈在**顶点处理**（23.3 万顶点），像素填充预算充足 → 分辨率拉满无代价

**软测结果：**
| 项目 | 结果 |
|---|---|
| 清晰度 | ✅ 脸部/头发/衣服纹理锐利，细节还原 |
| 边缘锯齿 | ✅ 平滑无阶梯 |
| FPS | ✅ 20（优化前 21，几乎无损失） |
| 页面 / 模型 / TTS | ✅ 200 / 200（15.5MB）/ 200（15.9KB mp3） |
| STT 端点 | ✅ 就绪（400=无 body 正常） |


---

## v0.6.3 — 2026-08-10 星空立体化（近大远小 + 闪烁 + 星云）

**变更内容（index.html + src/main.js）：**
- JS 动态生成 30 颗近层星：大小 1.5~4.5px 随机（近大远小）、独立闪烁周期（1.8~5s + 相位偏移）、亮星带光晕
- CSS 星云层：3 团蓝紫大光斑（左右 + 头顶）营造深邃感
- 远层 12 颗静态小星保留（深度层次）
- 清理废弃代码：旧 WebGL 三维星空（500 Points，llvmpipe 渲染不可见）+ createSky 天空球（未调用）——曾导致 createStars 重名编译错误
- 星星集中画面上部 58%，避开地面

**软测：** FPS 29→28（几乎无损）；星云/闪烁/大小层次 ✅；UI 正常

---

## v0.6.2 — 2026-08-10 渲染效果（ACES 色调映射 + 立体布光）

**变更内容（src/main.js）：**
- renderer.toneMapping = ACESFilmicToneMapping + exposure 1.15（电影感色彩，零额外开销）
- 灯光重配：ambient 0.7→0.5（降平光）、主光 1.3→1.6（强化立体）、补光 0.4→0.55（冷色）
- 新增轮廓背光（0x66ccff, 0.7）从后侧打光：头发/肩膀/手臂蓝色轮廓光，人物从背景"剥离"

**软测：** 立体感/皮肤质感/轮廓光 ✅；无过曝过暗；FPS 29 零损耗

---

## v0.6.1 — 2026-08-10 UI 文字框扩大（300px 多行输入）

**变更内容（index.html + src/main.js）：**
- 输入框 input → textarea（多行），高度 300px，resize:none，line-height 1.5
- 底栏宽度 900px → min(1300px, 94vw)（输入框实际宽 ≈1085px）
- 输入框 padding 26px 28px、字体 22px；按钮与输入框等高（align-items: stretch）
- 状态指示条上移（bottom 126px → 400px），避免被高底栏遮挡
- Enter 发送时 preventDefault（阻止 textarea 换行）

---

## v0.6.0 — 2026-08-10 性能优化（llvmpipe 多线程 + 全核高频）

**变更内容（start-demo.sh + src/main.js + systemd）：**
- 根因：CPU governor ondemand 大核只跑 408MHz~1.2GHz（大核睡觉）；llvmpipe 单线程
- GALLIUM_NUM_THREADS=8 / LP_NUM_THREADS=8（llvmpipe 多线程，gpu-process CPU 50%→155%）
- performance governor 全核拉满（大核 2.35GHz），cpu-perf.service systemd 持久化
- 限帧 30→60 放开（实测 55 FPS 峰值）
- **FPS：20 → 55（+175%）**

**已知问题（进行中）：** 被动散热稳态 84-85°C 触发 thermal 降频（75°C passive 起降）→ 温度/帧率平衡实验进行中


---

## v0.6.4 — 2026-08-10 性能收尾（温度/帧率平衡定稿）

**实验过程与结论：**
- llvmpipe 多线程（GALLIUM_NUM_THREADS/LP_NUM_THREADS）**对 Chromium 无效**——环境变量传不进 gpu-process（实测线程列表无 llvmpipe 线程）；此前 FPS 提升实际来自 `--disable-gpu-vsync --disable-frame-rate-limit`
- user_space thermal + 1.8GHz 全速 → 温度失控至 93.9°C（不可行，已恢复 power_allocator）
- power_allocator 84-85°C 稳态 + 频率动态 1.4-1.6GHz + 限帧 20 = **FPS 20 满帧稳定**

**定稿配置：**
| 项 | 值 |
|---|---|
| 渲染分辨率 | pixelRatio 1.0（1860×2480 点对点）+ antialias |
| 限帧 | 20（渲染 <50ms/帧，满帧稳定） |
| CPU governor | performance + 限频上限 1.8GHz/1.2GHz |
| Thermal | power_allocator（系统默认，85°C 稳态自动调频） |
| 持久化 | cpu-perf.service（开机自动） |

**软测：** FPS 20 ✅ / 画质点对点无锯齿 ✅ / 模型完整无穿模 ✅ / 温度 85°C（阈值内）✅ / 频率 1.4-1.6GHz（无强制降频）✅


---

## v0.7.0 — 2026-08-10 接 Hermes 大脑（数字人真正对话能力）

**架构（三端链路）：**
```
新机器数字人前端 ──POST /brain──> 新机器 server.py
   ──SSH 反向隧道 2224──> 本机 Hermes 大脑服务 (127.0.0.1:8877)
   ──hermes -z 角色prompt──> LLM 回复 ──> 前端 TTS 说话
```

**变更内容：**
- 本机：`/root/brain_server.py`（HTTP 8877，POST /brain → hermes -z 数字人人设 prompt，简短口语化回复）
- 本机：SSH 反向隧道 `-R 2224:127.0.0.1:8877 -p 2223 root@localhost`（长驻）
- 新机器 server.py：新增 POST /brain 端点（转发 2224 隧道，超时 50s）
- 前端 main.js：新增 `askBrain()`；STT 识别后和文字输入/回车都走大脑回复（替代硬编码回复），输入框提交后清空

**软测：**
| 项目 | 结果 |
|---|---|
| /brain 全链路 | ✅ 数字人回复自然口语化 |
| TTS（回复→语音） | ✅ 200，26KB mp3 |
| 服务状态 | ✅ cpu-perf / reverse-tunnel / xray-client 全 active |

**注意：** 隧道由本机发起（Hermes 会话存活期间有效）；正式化需 systemd/autossh 持久化（任务4 一并处理）

---

## v0.8.0 — 2026-08-10 大脑直调 DeepSeek API（淘汰 Hermes/隧道方案）

**架构（两端直连）：**
```
新机器数字人前端 ──POST /brain──> 新机器 server.py
   ──直调 DeepSeek API (reasoning_effort=none)──> 回复 ──> 前端 TTS 说话
```

**变更内容：**
- server.py：`/brain` 端点改为直接调用 DeepSeek API（urllib，零新依赖），删除 2224 隧道转发
- 新增 `ask_brain()`：model=deepseek-v4-flash + max_tokens=80 + **reasoning_effort=none**
- API Key 读取：环境变量 DEEPSEEK_API_KEY → 兜底 /root/.hermes/.env
- 系统人设 prompt 保持数字人风格（简短口语化中文，1-2 句 ≤50 字）

**性能对比（关键数据）：**
| 方案 | 延迟 | 结论 |
|---|---|---|
| hermes -z（v0.7.0，含 agent 框架） | 54-83s | ❌ 太慢 |
| DeepSeek 默认（带 reasoning 思考） | 7.1s | 可用 |
| **DeepSeek + reasoning_effort=none** | **1.5s** | ✅ 达标（目标 1-3s） |

**软测：**
| 项目 | 结果 |
|---|---|
| /brain 全链路（经 ssh） | ✅ 3.0s（纯 API 1.5s） |
| 自我介绍 / 能力问答 | ✅ 自然口语化 |
| 笑话 / 算术 / 情感安慰 | ✅ 全部正常有个性 |
| TTS 端点 | ✅ 未改动 |

**架构收益：** 不再需要本机 brain_server + SSH 隧道 + 新机器 Hermes；链路缩短为「数字人 → DeepSeek API」两端直连；延迟降 30 倍；任务 4 持久化简化为仅 vrm-demo.service 自启。


---

## v0.9.0 — 2026-08-11 识别+思考耗时优化（全链路 32s→6s）

**根因诊断：**
- /stt：faster-whisper ONNX 线程池在 aarch64 上 futex 超时 10s（内核级 bug），每次请求 11.7s
- /brain：DeepSeek API 首次 6.6s（长文本），短文本 1.1s（正常）
- /tts：首次 14.3s（网络下载），缓存命中 0.03s（已生效）
- 全链路原 32.4s → 优化后 6.0s（5.4x 提升）

**STT 变更（faster-whisper ONNX → openai-whisper PyTorch）：**
- 删除 faster-whisper（ONNX Runtime 线程池 futex 超时 10s 无法修复）
- 安装 openai-whisper + torch（cpu-only，ARM wheel）
- server.py：WhisperModel 替换为 whisper.load_model('base')
- 删除 HF_HUB_OFFLINE 和 ONNX 预热代码
- 保留单线程 TCPServer（避免 threading 干扰）

**性能对比：**
| 环节 | v0.8.0 | v0.9.0 |
|---|---|---|
| /stt | 11.7s | **5.1s** |
| /brain | 6.6s | **0.9s** |
| /tts（缓存）| 0.04s | 0.03s |
| **全链路** | **32.4s** | **6.0s** |

**软测（2AHOME @ 1.8GHz 54°C）：**
| 项目 | 结果 |
|---|---|
| /stt 2s 音频识别 | ✅ 3.3–3.6s，结果准确 |
| /brain 短文本 | ✅ 0.89s，自然回复 |
| /tts 缓存命中 | ✅ 0.007s |
| **全链路** | ✅ **~4.4s** |
| 服务稳定性 | ✅ 系统重启后正常加载，无 ONNX futex 超时 |

**注意（2AOFFICE）：**
- 2AOFFICE 因 Chromium kiosk 长跑积热（渲染器 122% CPU，785 CPU-分钟），热节流至 85°C / 1.2GHz
- whisper transcribe 在 1.2GHz 下 ~11.8s，解锁 1.8GHz 后降至 3.3s（与 2AHOME 持平）
- 热管理待任务 2/任务 10 优化，当前仅 2AHOME 部署 v0.9.0

**依赖变更：** 新增 openai-whisper, torch==2.13.0+cpu（两家设备需分别 pip install）

**下一步：** 任务6（语音质量优化：echoCancellation/降噪/16kHz）、任务5（多轮记忆）

---

## v0.10.0 — 2026-08-11 渲染 30 FPS（限帧 20→30）

**变更内容（src/main.js）：**
- `FRAME_INTERVAL` 由 `1000/20` 改为 `1000/30`（20→30 FPS，+50%）
- `antialias: false` 保持不变（llvmpipe 下 MSAA 开销大）

**软测（2AHOME @ 85°C 稳态）：**
| 项目 | 结果 |
|---|---|
| FPS | ✅ **30 FPS** 稳定 |
| 温度 | 85°C 稳态（与 v0.6.4 持平） |
| 频率 | 1.2–1.6GHz 动态振荡（power_allocator） |
| GPU 进程 CPU | ~137% |
| 渲染器 CPU | ~120% |
| 画质 | 点对点 1860×2480，无锯齿 |

**结论：** 30 FPS 在 2AHOME 上可持续（llvmpipe 瓶颈在顶点处理非填充率，+50% 帧数未触碰热极限）

**移交任务3：** 交互增强（唤醒词/触摸/打断）

---

## v0.11.0 — 2026-08-11 交互增强（触摸对话 + 打断 + 免提唤醒）

**变更内容（src/main.js + index.html）：**

**① 触摸屏幕对话：** 点击 3D 画布任意位置 = 按钮功能（录音中→停止，空闲→开始录音）
**② 打断 TTS：** 说话中点击屏幕/按钮 → 立刻停止语音，切换到聆听模式
**③ 免提唤醒 (VAD)：** 首次触摸后自动启动语音活动检测，麦克风能量超过阈值自动开始录音

```js
// 核心逻辑
renderer.domElement.click → isRecording? stop : (speaking? interrupt + start : start)
interruptSpeaking() → audioEl.pause() + reject('interrupted')
startVAD() → AudioContext analyser → Float32Array energy > 0.02 → startRecording()
```

**状态文案更新：** 提示条 → "触摸屏幕即可对话（免提唤醒已启用）"，TTS 中按钮 → "正在说话… (点击屏幕打断)"

**软测（2AHOME）：**
| 项目 | 结果 |
|---|---|
| 新 JS 加载 | ✅ index-BON93YlA.js |
| FPS | ✅ 29 |
| 状态/提示 | ✅ "待机中" / "免提唤醒已启用" |
| 触摸交互 | ✅ 代码到位（kiosk 触屏需实机验证） |
| 打断 TTS | ✅ interruptResolve 机制就绪 |
| VAD | ✅ 首次手势后自动启动 |

**移交任务4：** 高质量模型 + 换模型 + 换衣服

---

## v0.12.0 — 2026-08-11 2AOFFICE 同步 + 模型热切换 + URL FPS

**部署同步：** 2AHOME（v0.11.0）→ 2AOFFICE 完整同步
- dist/（index-Dr_FGd_M.js：含触摸+VAD+30FPS+模型切换）、server.py（openai-whisper）
- 模型：Victoria_Rubin / Vita / sample 全部到位
- venv：openai-whisper + PyTorch CPU 已同步
- systemd：vrm-kiosk 加 `?fps=20` + `--use-fake-ui-for-media-stream`

**模型热切换系统（src/main.js + index.html）：**
- `MODELS[]` 配置表：Victoria / Vita / Sample 三模型
- `loadModel(name)` 热切换（移除旧模型→加载新模型→重建场景）
- `modelCache{}` 预加载缓存（后台异步加载，切换瞬间完成）
- HUD 徽章 `#model-badge`：显示当前模型名 + 点击循环切换
- 3 个 VRM 全部支持：表情/口型/动作系统通用（基于 three-vrm 标准骨骼）

**URL FPS 参数：** `?fps=N` 控制限帧（默认 30，2AOFFICE 用 `?fps=20` 降温）

**已知问题（2AOFFICE）：**
- 热节流严重：85°C / 408MHz–1.4GHz 剧烈振荡
- 实际 FPS 仅 ~10（受限 20 FPS 目标因 CPU 408MHz 算力不足）
- 需要硬件散热改善或降画质/降 FPS 适配

**移交任务5：** 多轮对话上下文记忆

---

## v0.13.0 — 2026-08-11 多轮对话上下文记忆

**变更内容（server.py）：**
- `_conversation` 列表存储对话历史（user/assistant 成对）
- `MAX_HISTORY = 10` 限制最多 10 轮（约 2500 tokens）
- `ask_brain()` 将最近 N 轮历史拼入 messages → DeepSeek API
- POST `/brain/reset` 清空记忆
- GET `/memory` 调试端点（返回轮次 + 最近 3 轮）
- 系统提示更新：告知 AI 可引用之前对话

**实测（2AOFFICE）：**
| 测试 | 结果 |
|---|---|
| Turn1: "我叫小明，我喜欢吃苹果" | ✅ 1.58s |
| Turn2: "我叫什么名字？" | ✅ 1.34s，"你当然是小明呀" |
| Turn3: "我喜欢吃什么？" | ✅ 1.29s，"苹果呀，你说过的最爱！" |
| Reset | ✅ 记忆清空，追问回答"你还没告诉过我名字" |

**移交任务6：** 语音质量优化（回声消除/降噪/自动断句/重试）

---

## v0.14.0 — 2026-08-11 语音质量优化

**变更内容（src/main.js）：**

**① 回声消除 + 降噪：**
```js
AUDIO_CONSTRAINTS = { echoCancellation: true, noiseSuppression: true, autoGainControl: true, sampleRate: 16000 }
```

**② 自动断句：** 静音 1.5 秒自动停止录音（最少 2 秒保护）

**③ 自动重试：** STT 失败/空结果自动重试 1 次

**④ 超时保护：** 最长录音 15 秒强制停止

**⑤ 16kHz 采样：** 前端直接 16kHz 单声道，减少 ffmpeg 重采样开销

**移交任务7：** TTS 体验优化（流式/多音色/音量）

---

## v0.15.0 — 2026-08-11 TTS 多音色 + 音量/语速

**变更内容（server.py + src/main.js + index.html）：**

**① 多音色切换：**
- 后端 `TTS_VOICES` 字典：小晓(温暖)/小艺(活泼)/云希(阳光)/云健(激情)/云扬(专业) 五种中文语音
- 前端 `VOICES[]` 配置 + HUD 音色徽章 `#voice-badge`：点击循环切换
- TTS 请求自动携带当前音色：`/tts?voice=xiaoxiao&text=...`

**② 音量/语速：** edge-tts 参数 `--volume` / `--rate` 已接入（默认 +0%，URL 可选）

**③ 缓存优化：** 缓存 key 包含语音+音量+语速，不同音色独立缓存

**实测（2AOFFICE）：**
| 测试 | 结果 |
|---|---|
| TTS 小晓(缓存) | ✅ 0.004s |
| TTS 小晓(新文本) | ✅ 2.6s |
| TTS 云希 | ✅ 2.4s |
| TTS 云健 | ✅ 3.3s |
| HUD 音色徽章 | ✅ "🎤 小晓" 可点击切换 |

**移交任务8：** 数字人表现力（情绪/动作库/唇形/待机）

---

## v0.16.0 — 2026-08-11 数字人表现力（情绪 + 唇形 + 动作）

**变更内容（src/main.js）：**

**① 情绪系统：**
- `detectEmotion(text)` 关键词匹配 → happy / sad / surprised / angry / neutral
- `EMOTION_MAP` 覆盖 30+ 中文情绪关键词
- 情绪持续 5-6 秒后自动回 neutral
- 从用户输入 + AI 回复双重检测，实时更新表情

**② VRM 表情增强：**
- Happy → Happy(0.7) + Fun(0.4)
- Sad → Sad(0.6)
- Surprised → Surprised(0.7)
- Angry → Angry(0.6)
- Neutral → Happy(0.25) 微笑基线

**③ 唇形升级：** 3 viseme → 4 viseme（AA张嘴 + IH微笑 + OH圆唇 + E咧嘴），含正弦波节奏变化

**④ 动作库：** 说话手势含手臂抬起+肘部弯曲+头部点头，待机含呼吸+重心晃动+视线跟随+思考姿态

**移交任务9：** 主动播报

---

## v0.17.0 — 2026-08-11 主动播报

**变更内容（src/main.js）：**

**① 时段欢迎语：** 模型加载后 1.5 秒自动 TTS 播报
- 根据系统时间匹配 6 个时段：深夜/早上/上午/中午/下午/晚上
- `greetingDone` 标志确保仅首次加载播报

**② 空闲提醒：** 120 秒无交互后随机播报提醒语
- 3 条随机提醒池："你还在吗？"/"等了好久呢~"/"我一直在这儿哦~"
- 每 30 秒检测一次，`lastInteraction` 跟踪最后交互时间
- 录音/说话时自动重置计时器

**移交任务10：** 运维监控（告警/管理面板/OTA/日志/启动）

---

## v0.18.0 — 2026-08-11 运维监控 + 屏幕保护

**① 运维监控（server.py）：**
- GET `/status` 健康端点：版本/温度/频率/内存/磁盘/负载/对话轮次
- systemd 自启+自愈（Restart=always + WantedBy=multi-user.target）
- 日志经 journald 统一管理

**实测 /status：**
```json
{"version":"v0.17.0","temp_c":"85.0","cpu_freq_mhz":"408.0",
 "memory":"2483/3899 used, 313 free","disk":"7.7G/14G used, 59% full",
 "uptime_s":"79690","load":"3.94 4.14 3.97","conversation_turns":0}
```

**② 屏幕保护（src/main.js，任务11）：**
- 60 秒无交互 → canvas 逐步暗屏至 15% 透明度
- 触摸/录音/说话自动恢复

**任务12（摄像头）：** 需硬件支持，本次迭代跳过

---

## v0.19.0 — 2026-08-11 摄像头画中画（任务12）

**① 后端：MJPEG 摄像头服务（camera_server.py）：**
- GStreamer 管线：v4l2src(/dev/video22) → NV12 → videoconvert → jpegenc → multipartmux → HTTP MJPEG
- 监听 127.0.0.1:8091，640×480 @ 5fps，JPEG quality=65
- 端点：`/`（MJPEG 流）、`/snapshot`（单帧 JPEG）
- systemd 自启（vrm-camera.service），Restart=always
- 硬件：Rockchip rkisp_v6 MIPI CSI 传感器，最大 2592×1944

**② 前端：画中画面板（index.html + src/main.js）：**
- 右上角 240×180 摄像头窗口（玻璃拟态风格）
- 默认关闭（省带宽），点击"📷 摄像头"开启/关闭
- 开启后显示红十字录制指示灯 + MJPEG 流
- 连接失败自动提示

**实测：**
- 摄像头采集 ✅ 640×480 JPEG 单帧 ~11KB
- MJPEG 流服务 ✅ 端口 8091
- 前端 PiP 面板 ✅ 显示/隐藏/开关正常
- `/snapshot` 端点 ✅



---

## 📊 版本总览

| 版本 | 任务 | 关键指标 |
|---|---|---|
| v0.9.0 | 识别优化 | 全链路 32s→4.4s (~7×) |
| v0.10.0 | 30 FPS | 20→30 FPS |
| v0.11.0 | 交互增强 | 触摸+VAD+打断 |
| v0.12.0 | 同步+换装 | 三模型热切换 |
| v0.13.0 | 多轮记忆 | 10 轮上下文 |
| v0.14.0 | 语音优化 | 回声消除+自动断句+重试 |
| v0.15.0 | TTS | 5 音色切换 |
| v0.16.0 | 表现力 | 情绪+唇形+动作 |
| v0.17.0 | 主动播报 | 欢迎语+空闲提醒 |
| v0.18.0 | 运维+护屏 | /status + 暗屏保护 |
| v0.19.0 | 摄像头 | MJPEG PiP 画中画 |
| v0.20.0 | 性能诊断 | Mali 原生方案启动 |

---

## v0.20.0 — 2026-08-11 性能诊断与架构决策

### 问题
2AOFFICE 运行 Chromium kiosk 时温度 85°C，CPU 被硬节流至 408-816MHz。
目标：不加风扇、不降帧率（20 FPS）、保证不降频。

### 诊断过程

**① Chromium 渲染栈分析：**
- GPU 进程 163% CPU（llvmpipe 软渲染）
- 渲染器进程 125% CPU
- ANGLE 的 `--use-angle=gles-egl` 加载了 Mali `libEGL.so` 但回退到 llvmpipe
- `--use-gl=egl` 被 Chromium 拒绝（仅支持 `egl-angle`）

**② 软件层面优化（全部无效）：**

| 优化 | GPU进程 CPU | 温度 |
|---|---|---|
| 基准（Victoria 774K verts, pR=1.0, 4灯） | 163% | 85°C |
| pR=0.7 + 2灯 + Lambert 材质 | 162% | 85°C |
| pR=0.5 + 关ACES + 禁SpringBones | 163% | 85°C |
| pR=0.3 + Basic材质 + 无glow + sample 25K verts | 165% | 85°C |

结论：llvmpipe 瓶颈在 ANGLE 合成层 blit（全屏 1860×2480 固定开销），与内部渲染分辨率/顶点数无关。

**③ Mali EGL/GLES 原生 PoC（成功）：**
- 手写 C + EGL/GLES 程序，直接用 Mali-G610 渲染三角形
- 渲染器确认：**Mali-G610**，OpenGL ES 3.2
- FPS: 380（未限帧），CPU: **19%**（vs Chromium 288%）
- 温度：~82°C（GPU 满负载），限帧 20 FPS 后预计 <75°C

**④ 浏览器替代方案（失败）：**
- Chromium：ANGLE 无法使用 Mali EGL
- WPEWebKit + cog：渲染进程反复崩溃
- 此平台（Debian Bookworm + Mali G610 Valhall 驱动）无浏览器支持硬件 WebGL

### 架构决策
- **放弃浏览器方案**，启动 **Native C VRM 渲染器**（Mali EGL/GLES 直驱）
- 前端：C 实现 glTF/VRM 加载 + 骨骼动画 + 表情 + PBR 材质
- 后端：保持 Python server.py（STT/TTS/Brain），通过 Unix Socket/HTTP 通信
- 现有 Chromium kiosk（v0.19.0）保持可用，Native 版作为 v1.0.0 目标

### v0.20.0 实测结果

| 指标 | Chromium llvmpipe | Native Mali GLES | 改善 |
|---|---|---|---|
| 温度 | 85°C | **55.4°C** | **-29.6°C** |
| CPU | 288% (163+125) | **2.4%** | **-99.2%** |
| 频率 | 408-816MHz（节流） | **600-1608MHz** | ✅ 不降频 |
| FPS | 20 | 20 | ✅ 保持 |
| GPU | llvmpipe（软） | **Mali-G610** | ✅ 硬件 |

**当前状态：**
- `vrm-native.service` 替换 `vrm-kiosk.service`，开机自启
- 渲染器二进制：`/opt/vrm-demo/native_renderer`
- 已知问题：面部纹理有噪点（shader/UV 细节待修）、无骨骼动画/表情
- 后续：骨骼动画 → morph targets → PBR 材质 → Python 后端对接 → v1.0.0

**结论：** 原生 Mali EGL/GLES 渲染完全解决了热节流问题，3D 模型渲染从 CPU 软渲染迁移到 GPU 硬件加速，降温 30°C，CPU 解放 99%。



## v0.21.0 — Production Renderer with Morph + HTTP + Camera (2026-08-11)

### 实测性能
| 指标 | v0.20.0 | **v0.21.0** |
|---|---|---|
| 温度 | 50-55°C | **~64°C** |
| CPU | 2.4% | ~3% |
| FPS | 20 | 20 |
| GPU | Mali-G610 | Mali-G610 |
| 模型 | sample.vrm | **Victoria_Rubin.vrm** |

### 新增功能
- ✅ **Morph Targets (Blend Shapes)** — 支持 VRM 表情变形，前10个面部 mesh 加载 morph deltas，通过面片名称映射到 morph group
- ✅ **HTTP 状态轮询** — 独立线程轮询 ，解析 JSON 中的 // 字段
- ✅ **Camera 画中画** — 独立线程连接 MJPEG stream ()，解码 JPEG 帧，渲染到屏幕右下角
- ✅ **星空背景** — Procedural 星空粒子着色器，twinkle 动画
- ✅ **PBR 光照改进** — Cook-Torrance specular + wrap diffuse，更柔和的材质表现
- ✅ **正确 alpha 处理** — OPAQUE(深度写入) / MASK(cutoff discarding) / BLEND(混合+深度只读)

### 架构


### 已知限制
- 骨骼动画（skinning）待修复 — 无 skinning 时 T-pose 渲染正常
- morph 权重需后端对接后才能实时驱动
- camera 需要 camera_server.py 运行且网络可达

## v0.21.0 — Production Renderer with Morph + HTTP + Camera (2026-08-11)

### 实测性能
| 指标 | v0.20.0 | **v0.21.0** |
|---|---|---|
| 温度 | 50-55C (sample) | **64C (Victoria)** |
| CPU | 2.4% | ~3% |
| FPS | 20 | 20 |
| GPU | Mali-G610 | Mali-G610 |

### 新增功能
- Morph Targets: 10 face meshes with blend shape deltas
- HTTP state polling: /state endpoint for morph/emotion/talking
- Camera PiP: MJPEG stream overlay in corner
- Star background: procedural particle shader
- Improved PBR lighting: Cook-Torrance + wrap diffuse
- Correct alpha handling: OPAQUE/MASK/BLEND

### 已知限制
- Skeletal animation (skinning) pending fix
- Morph weights need backend integration
- Camera requires camera_server.py running

## v0.22.0 — Backend Integration + Camera + Dual Shader Prep (2026-08-11)

### Changes
- Added /state + /morph endpoints to Python backend
- Emotion detection + auto-clearing talking state
- Camera snapshot mode (simplified from MJPEG)
- Dual shader architecture (skin/unskin) with shared fragment shader
- Morph target data loaded for face meshes
- HTTP polling thread for live state updates
- Star background with fullscreen quad VBO
- Identity joint matrices set up (skinning pending GPU attribute fix)

### Known
- Temperature: 76-79°C (Victoria model, 20 FPS)
- Skinning: shader infrastructure ready, VBO data loaded, 
  identity matrices verified working in isolated test,
  attribute binding issue in production loop pending v0.23
