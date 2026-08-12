#!/bin/bash
# VRM demo 启动脚本（新机器）
export DISPLAY=:0
export XDG_RUNTIME_DIR=/run/user/1000
export LP_NUM_THREADS=2
export GALLIUM_NUM_THREADS=2
setsid chromium --no-sandbox --kiosk --no-first-run --no-default-browser-check \
  --autoplay-policy=no-user-gesture-required --disable-infobars \
  --disable-session-crashed-bubble --disable-gpu-vsync --disable-frame-rate-limit --disk-cache-size=1 --media-cache-size=1 http://127.0.0.1:8090 \
  > /tmp/chromium.log 2>&1 < /dev/null &
echo "chromium launched, pid=$!"
