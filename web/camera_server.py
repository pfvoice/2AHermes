#!/opt/vrm-demo/venv/bin/python3
"""MJPEG 摄像头服务器 - 从 /dev/video22 采集，HTTP 流输出到 8091"""
import subprocess
import http.server
import sys
import os

PORT = 8091
DEVICE = "/dev/video22"
WIDTH = 640
HEIGHT = 480
FPS = 2
QUALITY = 50

class MJPEGHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, format, *args):
        pass  # 静默日志

    def do_GET(self):
        if self.path == "/snapshot":
            # 单帧 JPEG
            self.send_response(200)
            self.send_header("Content-Type", "image/jpeg")
            self.end_headers()
            proc = subprocess.Popen([
                "gst-launch-1.0", "-q",
                "v4l2src", f"device={DEVICE}", "num-buffers=1",
                "!", f"video/x-raw,format=NV12,width={WIDTH},height={HEIGHT}",
                "!", "videoconvert",
                "!", "jpegenc", f"quality={QUALITY}",
                "!", "fdsink"
            ], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            self.wfile.write(proc.stdout.read())
            proc.wait()
        else:
            # MJPEG 流
            self.send_response(200)
            self.send_header("Content-Type",
                "multipart/x-mixed-replace; boundary=--mjpeg")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "close")
            self.end_headers()
            try:
                proc = subprocess.Popen([
                    "gst-launch-1.0", "-q",
                    "v4l2src", f"device={DEVICE}",
                    "!", f"video/x-raw,format=NV12,width={WIDTH},height={HEIGHT},framerate={FPS}/1",
                    "!", "videoconvert",
                    "!", "jpegenc", f"quality={QUALITY}",
                    "!", "multipartmux", "boundary=--mjpeg",
                    "!", "fdsink"
                ], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
                while True:
                    chunk = proc.stdout.read(8192)
                    if not chunk:
                        break
                    try:
                        self.wfile.write(chunk)
                    except (BrokenPipeError, ConnectionResetError):
                        break
                proc.terminate()
            except Exception:
                pass

if __name__ == "__main__":
    print(f"Camera MJPEG server on :{PORT} ({WIDTH}x{HEIGHT} @ {FPS}fps)")
    httpd = http.server.HTTPServer(("127.0.0.1", PORT), MJPEGHandler)
    httpd.serve_forever()
