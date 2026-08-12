#!/usr/bin/env python3
"""VRM demo server v0.22 — adds /state + /morph endpoints for native renderer"""
import os
import http.server
import socketserver
import subprocess
import urllib.parse
import urllib.request
import json
import tempfile
import hashlib
import sys
import time as _time
import threading

PORT = 8090
DIST = '/opt/vrm-demo/dist'
TTS_CACHE = '/opt/vrm-demo/tts_cache'
os.makedirs(TTS_CACHE, exist_ok=True)

VOICE = 'zh-CN-XiaoxiaoNeural'
TTS_VOICES = {
    'xiaoxiao': 'zh-CN-XiaoxiaoNeural',
    'xiaoyi':   'zh-CN-XiaoyiNeural',
    'yunxi':    'zh-CN-YunxiNeural',
    'yunjian':  'zh-CN-YunjianNeural',
    'yunyang':  'zh-CN-YunyangNeural',
    'yunxia':   'zh-CN-YunxiaNeural',
}
EDGE_TTS = '/opt/vrm-demo/venv/bin/edge-tts'

DEEPSEEK_KEY = os.environ.get('DEEPSEEK_API_KEY', '')
if not DEEPSEEK_KEY:
    try:
        with open('/root/.hermes/.env') as f:
            for _l in f:
                if _l.startswith('DEEPSEEK_API_KEY='):
                    DEEPSEEK_KEY = _l.strip().split('=', 1)[1]
                    break
    except Exception:
        pass
DEEPSEEK_URL = 'https://api.deepseek.com/v1/chat/completions'
BRAIN_SYSTEM = ("你是'Hermes AI 数字人'，一个运行在智能设备上的友好虚拟助手。"
                "你能记住之前的对话内容。请用简短、自然、口语化的中文回复（1-2句，不超过50字）。"
                "当用户提到之前说过的事情时，请自然引用。直接输出回复内容本身，不要任何前缀、引号或解释。")
MAX_HISTORY = 10
_conversation = []

# === v0.22: Morph & Emotion state ===
_morph_state = {"Face.baked": 0.0, "Body.baked": 0.0, "Hair001.baked": 0.0}
_emotion_state = {"emotion": "neutral", "talking": False, "blink": 0.0}
_morph_lock = threading.Lock()

EMOTION_KEYWORDS = {
    '开心': 'happy', '高兴': 'happy', '哈哈': 'happy', '笑': 'happy',
    '难过': 'sad', '伤心': 'sad', '哭': 'sad',
    '生气': 'angry', '愤怒': 'angry',
    '惊讶': 'surprised', '震惊': 'surprised',
}

def detect_emotion(text):
    for kw, em in EMOTION_KEYWORDS.items():
        if kw in text: return em
    return 'neutral'

def ask_brain(text):
    if not DEEPSEEK_KEY:
        return '大脑未配置 API Key'
    messages = [{'role': 'system', 'content': BRAIN_SYSTEM}]
    messages += _conversation[-MAX_HISTORY * 2:]
    messages.append({'role': 'user', 'content': text})
    payload = {
        'model': 'deepseek-v4-flash',
        'messages': messages,
        'max_tokens': 80,
        'reasoning_effort': 'none',
    }
    req = urllib.request.Request(
        DEEPSEEK_URL, data=json.dumps(payload).encode(),
        headers={'Content-Type': 'application/json',
                 'Authorization': f'Bearer {DEEPSEEK_KEY}'})
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            d = json.loads(resp.read())
        reply = d['choices'][0]['message'].get('content', '').strip()
        if reply:
            _conversation.append({'role': 'user', 'content': text})
            _conversation.append({'role': 'assistant', 'content': reply})
            em = detect_emotion(reply)
            with _morph_lock:
                _emotion_state['emotion'] = em
                _emotion_state['talking'] = True
            def clear_talking():
                _time.sleep(2.5)
                with _morph_lock: _emotion_state['talking'] = False
            threading.Thread(target=clear_talking, daemon=True).start()
        return reply or '抱歉，我暂时没有想好怎么回答。'
    except Exception as e:
        return f'大脑连接异常：{e}'

def reset_conversation():
    global _conversation
    _conversation = []
    with _morph_lock:
        _emotion_state['emotion'] = 'neutral'
        _emotion_state['talking'] = False
    return '对话记忆已清空'

# Whisper STT
WHISPER_MODEL = None
WHISPER_LOCK = threading.Lock()

def _load_whisper():
    global WHISPER_MODEL
    if WHISPER_MODEL is None:
        import whisper
        WHISPER_MODEL = whisper.load_model('base')
    return WHISPER_MODEL

def transcribe(wav_path):
    try:
        with WHISPER_LOCK:
            model = _load_whisper()
            result = model.transcribe(wav_path, language='zh', fp16=False)
            return result['text'].strip()
    except Exception as e:
        return f'[STT error: {e}]'

# HTTP Handler
class Handler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=DIST, **kwargs)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == '/status':
            try:
                temp = open('/sys/class/thermal/thermal_zone0/temp').read().strip()
                freq = open('/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq').read().strip()
                mem = subprocess.check_output("free -m | awk '/Mem:/{print $3\"/\"$2\" used, \"$4\" free\"}'", shell=True).decode().strip()
                disk = subprocess.check_output("df -h / | awk 'NR==2{print $3\"/\"$2\" used, \"$5\" full\"}'", shell=True).decode().strip()
                uptime_s = subprocess.check_output("awk '{print $1}' /proc/uptime", shell=True).decode().strip().split('.')[0]
                load = subprocess.check_output("awk '{print $1,$2,$3}' /proc/loadavg", shell=True).decode().strip()
                status = {
                    'version': 'v0.22.0',
                    'temp_c': str(int(temp)/1000),
                    'cpu_freq_mhz': str(int(freq)/1000),
                    'memory': mem,
                    'disk': disk,
                    'uptime_s': uptime_s,
                    'load': load,
                    'conversation_turns': len(_conversation)//2,
                }
            except Exception as e:
                status = {'error': str(e)}
            res = json.dumps(status, ensure_ascii=False).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'application/json; charset=utf-8')
            self.send_header('Content-Length', str(len(res)))
            self.end_headers()
            self.wfile.write(res)
            return

        if parsed.path == '/state':
            with _morph_lock:
                state = {
                    'morph': dict(_morph_state),
                    'emotion': _emotion_state['emotion'],
                    'talking': _emotion_state['talking'],
                    'blink': _emotion_state['blink'],
                }
            # Blinking: periodic eye blink
            state['blink'] = abs(_time.time() % 6.0 - 3.0) < 0.15 and 1.0 or 0.0
            res = json.dumps(state, ensure_ascii=False).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'application/json; charset=utf-8')
            self.send_header('Content-Length', str(len(res)))
            self.end_headers()
            self.wfile.write(res)
            return

        if parsed.path == '/tts':
            qs = urllib.parse.parse_qs(parsed.query)
            text = qs.get('text', ['你好'])[0].strip()
            if not text:
                self.send_error(400, 'empty text'); return
            voice_key = qs.get('voice', ['xiaoxiao'])[0]
            voice = TTS_VOICES.get(voice_key, VOICE)
            volume = qs.get('volume', ['+0%'])[0]
            rate = qs.get('rate', ['+0%'])[0]
            key = hashlib.md5(f'{text}|{voice}|{volume}|{rate}'.encode()).hexdigest()[:16]
            out = os.path.join(TTS_CACHE, key + '.mp3')
            if not os.path.exists(out):
                try:
                    subprocess.run(
                        [EDGE_TTS, '--voice', voice, '--text', text,
                         '--volume', volume, '--rate', rate,
                         '--write-media', out],
                        timeout=40, capture_output=True, check=True)
                except Exception as e:
                    self.send_error(500, f'tts failed: {e}'); return
            data = open(out, 'rb').read()
            self.send_response(200)
            self.send_header('Content-Type', 'audio/mpeg')
            self.send_header('Content-Length', str(len(data)))
            self.send_header('Cache-Control', 'public, max-age=86400')
            self.end_headers()
            self.wfile.write(data)
            return

        return super().do_GET()

    def do_POST(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == '/brain/reset':
            msg = reset_conversation()
            res = json.dumps({'ok': True, 'message': msg}, ensure_ascii=False).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'application/json; charset=utf-8')
            self.send_header('Content-Length', str(len(res)))
            self.end_headers()
            self.wfile.write(res)
            return

        if parsed.path == '/brain':
            length = int(self.headers.get('Content-Length', 0))
            try:
                body = json.loads(self.rfile.read(length) or b'{}')
                text = (body.get('text') or '').strip()
            except Exception:
                self.send_error(400, 'bad json'); return
            if not text:
                self.send_error(400, 'empty text'); return
            reply = ask_brain(text)
            res = json.dumps({'reply': reply}, ensure_ascii=False).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'application/json; charset=utf-8')
            self.send_header('Content-Length', str(len(res)))
            self.end_headers()
            self.wfile.write(res)
            return

        if parsed.path == '/stt':
            length = int(self.headers.get('Content-Length', 0))
            data = self.rfile.read(length)
            if not data:
                self.send_error(400, 'empty audio'); return
            tmp_in = tempfile.NamedTemporaryFile(suffix='.webm', delete=False)
            tmp_in.write(data); tmp_in.close()
            tmp_wav = tempfile.NamedTemporaryFile(suffix='.wav', delete=False)
            tmp_wav.close()
            try:
                subprocess.run(
                    ['ffmpeg', '-y', '-loglevel', 'error', '-i', tmp_in.name,
                     '-ac', '1', '-ar', '16000', tmp_wav.name],
                    timeout=30, capture_output=True, check=True)
                text = transcribe(tmp_wav.name)
                res = json.dumps({'text': text}).encode()
                self.send_response(200)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(res)))
                self.end_headers()
                self.wfile.write(res)
            except Exception as e:
                self.send_error(500, f'stt failed: {e}')
            finally:
                os.unlink(tmp_in.name)
                if os.path.exists(tmp_wav.name): os.unlink(tmp_wav.name)
            return

        if parsed.path == '/morph':
            length = int(self.headers.get('Content-Length', 0))
            try:
                body = json.loads(self.rfile.read(length) or '{}')
                with _morph_lock:
                    for k, v in body.items():
                        if k in _morph_state:
                            _morph_state[k] = float(v)
                res = json.dumps({'ok': True, 'morph': dict(_morph_state)}).encode()
                self.send_response(200)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(res)))
                self.end_headers()
                self.wfile.write(res)
            except Exception as e:
                self.send_error(400, f'bad morph: {e}')
            return

        self.send_error(404)

    def log_message(self, fmt, *args):
        sys.stdout.write('[vrm-demo] ' + fmt % args + '\n')
        sys.stdout.flush()

socketserver.TCPServer.allow_reuse_address = True
with socketserver.TCPServer(('127.0.0.1', PORT), Handler) as httpd:
    print(f'VRM demo server v0.22: http://127.0.0.1:{PORT}')
    httpd.serve_forever()
