#!/bin/bash
# 批量测试候选模型：替换 -> 重启 -> 截图 -> 记录CPU
cp /opt/vrm-demo/dist/models/sample.vrm /opt/vrm-demo/dist/models/sample.vrm.bak
for m in fem_vroid Victoria_Rubin Vita; do
  cp /opt/vrm-demo/models-candidates/$m.vrm /opt/vrm-demo/dist/models/sample.vrm
  /opt/vrm-demo/stop-demo.sh
  /opt/vrm-demo/start-demo.sh
  sleep 15
  DISPLAY=:0 xwd -root -out /tmp/screen-$m.xwd 2>/dev/null
  ffmpeg -y -loglevel error -i /tmp/screen-$m.xwd /tmp/screen-$m.png 2>/dev/null
  ps aux | grep 'chromium-b[i]n' | awk -v m=$m '{sum+=$3} END {print m": chromium CPU "sum"%"}'
  ls -la /tmp/screen-$m.png
done
cp /opt/vrm-demo/dist/models/sample.vrm.bak /opt/vrm-demo/dist/models/sample.vrm
echo TEST-DONE
