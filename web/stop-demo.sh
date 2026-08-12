#!/bin/bash
# 停止 Chromium（独立脚本，避免 pkill 误杀自身）
pkill -f 'chromium.*kios[k]' 2>/dev/null
sleep 2
echo stopped
