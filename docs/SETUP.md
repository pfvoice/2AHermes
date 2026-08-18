# 2AMate 部署指南

目标设备：2AOFFICE（RK3588S，Debian 12，7.7GiB，DSI 竖屏 1860×2480）

## 1. Home Assistant（同机运行）

Docker 方式（推荐，aarch64 官方镜像）：

```bash
# Docker（设备如未装）
curl -fsSL https://get.docker.com | bash

docker run -d --name homeassistant \
  --privileged --restart=unless-stopped \
  --network=host \
  -v /opt/homeassistant:/config \
  -e TZ=Asia/Shanghai \
  ghcr.io/home-assistant/home-assistant:stable
```

> 中国网络拉不动 ghcr 时：配 Docker 镜像加速器（如 `https://docker.1ms.run` 写入
> `/etc/docker/daemon.json` 的 `registry-mirrors`）。

初始化：浏览器开 `http://<设备IP>:8123` → 建管理员账号。

## 2. 接入米家设备

HA 里装小米集成（二选一）：

| 集成 | 特点 |
|------|------|
| **Xiaomi Home（官方）** | 设置 → 集成 → 搜 "Xiaomi Home" → 跳转小米账号 OAuth 授权 → 自动同步全部米家设备 |
| Xiaomi Miot Auto（HACS 社区） | 支持账号密码登录，本地/云端混合控制更激进，老设备兼容好 |

设备同步后，在 设置 → 设备与服务 → 实体 里能看到 `light.xxx`（灯）、`climate.xxx`（空调）。
**把 friendly_name 改成中文房间名**（如「客厅灯」「卧室空调」）——2AMate 靠中文名模糊匹配。

## 3. 获取 HA 长期令牌

HA 界面 → 左下角用户名 → 安全 → 长期访问令牌 → 创建令牌 → 复制。

## 4. 部署 2AMate

```bash
# 代码
cd /opt && git clone git@github.com:pfvoice/2AMate.git 2amate
cd 2amate

# 渲染器
apt-get install -y libdrm-dev libgbm-dev libegl1-mesa-dev libgles-dev
make

# 大脑环境
apt-get install -y python3-venv ffmpeg alsa-utils
python3 -m venv venv
venv/bin/pip install -i https://pypi.tuna.tsinghua.edu.cn/simple -r brain/requirements.txt

# piper TTS（aarch64 二进制 + huayan 模型，沿用 2AHermes 部署包）
# 放置到 /opt/2amate/piper/{piper, huayan-x_low.onnx, espeak-ng-data/}

# 配置
cp brain/config.example.yaml brain/config.yaml
# 编辑：ha.token 填第 3 步令牌

# 模型
mkdir -p models  # 放一个 VRM 作为 default.vrm

# 服务
cp 2amate-brain.service 2amate-renderer.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable --now 2amate-brain
# 渲染器确认模型路径后再 enable：
# systemctl enable --now 2amate-renderer
```

## 5. 验证

```bash
# 大脑健康
curl 127.0.0.1:8090/status

# HA 连通 + 设备发现
curl '127.0.0.1:8090/devices'

# 语音对话闭环（文字模拟）
curl -X POST 127.0.0.1:8090/brain -H 'Content-Type: application/json' \
     -d '{"text": "把客厅的灯打开"}'

# 单独测 HA connector
python3 brain/ha_connector.py http://127.0.0.1:8123 <TOKEN>
```

## 6. 语音闭环（渲染器 TALK 按钮）

渲染器触摸 TALK → 录音 → POST /stt → POST /brain → TTS 播放 + 口型驱动。
音频链路沿用 2AHermes：ALSA hw:1,0 8ch → ffmpeg mono → whisper；播放 plughw:2,0。

## 注意

- `/opt` 在 14G 根分区；模型、whisper 缓存建议放 `/userdata` 并软链
- HA 与米家设备、2AOFFICE 需同局域网（本地控制）；跨网设备自动走小米云
- whisper 首次跑要下载 base 模型：`HF_ENDPOINT=https://hf-mirror.com` 且**不要**带 http_proxy
