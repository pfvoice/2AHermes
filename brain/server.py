#!/usr/bin/env python3
"""2AMate brain server — whisper STT + DeepSeek(function calling) + piper TTS + HA

渲染器(native_renderer_drm.c) 周期性 GET /state 驱动口型/表情/UI，协议与
2AHermes 完全一致：emotion/talking/blink/listening/thinking/reply_text + morph。

语音闭环（设备端渲染器或调试客户端触发）：
  POST /stt   (audio/*)  → whisper → {text}
  POST /brain {"text"}   → DeepSeek+tools → {reply}（自动 TTS 播放）
  POST /say   {"text"}   → 直接 TTS 播放（调试）
"""
import os
import sys
import json
import time
import tempfile
import hashlib
import threading
import subprocess
import http.server
import socketserver
import urllib.parse
import urllib.request

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
CONFIG_PATH = os.environ.get('AMATE_CONFIG', os.path.join(BASE_DIR, 'config.yaml'))
TTS_CACHE = os.environ.get('AMATE_TTS_CACHE', '/opt/2amate/tts_cache')
os.makedirs(TTS_CACHE, exist_ok=True)

# ---------------- config ----------------
def load_config():
    cfg = {
        'ha': {'url': 'http://127.0.0.1:8123', 'token': ''},
        'deepseek': {'model': 'deepseek-v4-flash', 'max_tokens': 120},
        'stt': {'model': 'base'},
        'tts': {
            'piper_bin': '/opt/2amate/piper/piper',
            'model': '/opt/2amate/piper/zh_CN-huayan-x_low.onnx',
            'espeak_data': '/opt/2amate/piper/espeak-ng-data',
            'aplay_device': 'plughw:2,0',
        },
        'audio': {
            'capture_device': 'hw:1,0',   # es7210 8ch 阵列
            'vad_threshold': 500,         # RMS 阈值（实测校准）
            'max_record_s': 12,
        },
        'port': 8090,
    }
    try:
        import yaml
        with open(CONFIG_PATH) as f:
            user = yaml.safe_load(f) or {}
        for k, v in user.items():
            if isinstance(v, dict) and k in cfg:
                cfg[k].update(v)
            else:
                cfg[k] = v
    except FileNotFoundError:
        print(f'[2amate] config not found: {CONFIG_PATH}, using defaults')
    except ImportError:
        print('[2amate] pyyaml missing, using defaults')
    return cfg

CFG = load_config()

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

sys.path.insert(0, BASE_DIR)
from ha_connector import HAClient, HAError          # noqa: E402
from llm_tools import TOOLS, dispatch               # noqa: E402

HA = HAClient(CFG['ha']['url'], CFG['ha']['token']) if CFG['ha']['token'] else None

# ---------------- state (renderer pulls this) ----------------
_state_lock = threading.Lock()
_state = {
    'emotion': 'neutral', 'talking': False, 'blink': 0.0,
    'listening': False, 'thinking': False, 'reply_text': '',
}
_morph_state = {}
_conversation = []
MAX_HISTORY = 10

EMOTION_KEYWORDS = {
    '开心': 'happy', '高兴': 'happy', '哈哈': 'happy', '笑': 'happy', '好': 'happy',
    '难过': 'sad', '伤心': 'sad', '哭': 'sad',
    '生气': 'angry', '愤怒': 'angry',
    '惊讶': 'surprised', '震惊': 'surprised',
}

def set_state(**kw):
    with _state_lock:
        _state.update(kw)

# ---------------- home devices (UI 面板数据) ----------------
def home_block():
    """组装 /state 的 home 区块：灯+空调摘要。HA 未配置时返回空。"""
    block = {'lights': [], 'climates': []}
    if not HA:
        return block
    try:
        for st in HA.get_states(max_age=10.0):
            eid = st.get('entity_id', '')
            attrs = st.get('attributes', {})
            name = attrs.get('friendly_name', eid)
            if eid.startswith('light.') and len(block['lights']) < 3:
                bri = attrs.get('brightness')
                block['lights'].append({
                    'entity': eid, 'name': name,
                    'on': st.get('state') == 'on',
                    'brightness': round(bri / 255 * 100) if bri is not None else -1,
                })
            elif eid.startswith('climate.') and len(block['climates']) < 2:
                block['climates'].append({
                    'entity': eid, 'name': name,
                    'on': st.get('state') not in ('off', 'unavailable', 'unknown'),
                    'mode': st.get('state', 'off'),
                    'temp': attrs.get('temperature') or 26,
                    'current': attrs.get('current_temperature') or 0,
                })
    except Exception as e:
        print(f'[2amate] home_block error: {e}')
    return block


def detect_emotion(text):
    for kw, em in EMOTION_KEYWORDS.items():
        if kw in text:
            return em
    return 'neutral'

# ---------------- DeepSeek with function calling ----------------
SYSTEM_TMPL = (
    "你是'小伴'，一个运行在智能家居面板上的数字人助手，能陪用户聊天，也能控制家里的智能设备。\n"
    "规则：\n"
    "1. 回复用简短自然的口语中文（1-2句，不超过50字），直接输出内容，无前缀无引号。\n"
    "2. 用户要控制设备时，先调用工具，再口头确认结果；工具返回错误时如实转告并给出建议。\n"
    "3. 闲聊时自然对话，不要主动提设备。\n"
    "当前可控设备：\n{devices}"
)

def _devices_block():
    if not HA:
        return '（未配置 Home Assistant）'
    try:
        return HA.devices_summary()
    except Exception as e:
        return f'（设备清单获取失败：{e}）'

def _chat(messages, use_tools=True):
    payload = {
        'model': CFG['deepseek']['model'],
        'messages': messages,
        'max_tokens': CFG['deepseek']['max_tokens'],
        'reasoning_effort': 'none',
    }
    if use_tools and HA:
        payload['tools'] = TOOLS
    req = urllib.request.Request(
        DEEPSEEK_URL, data=json.dumps(payload).encode(),
        headers={'Content-Type': 'application/json',
                 'Authorization': f'Bearer {DEEPSEEK_KEY}'})
    with urllib.request.urlopen(req, timeout=30) as resp:
        return json.loads(resp.read())

def ask_brain(text):
    if not DEEPSEEK_KEY:
        return '大脑未配置 API Key'
    system = SYSTEM_TMPL.format(devices=_devices_block())
    messages = [{'role': 'system', 'content': system}]
    messages += _conversation[-MAX_HISTORY * 2:]
    messages.append({'role': 'user', 'content': text})
    try:
        for _round in range(3):  # tool-call 循环上限
            d = _chat(messages)
            msg = d['choices'][0]['message']
            tool_calls = msg.get('tool_calls')
            if not tool_calls:
                reply = (msg.get('content') or '').strip()
                break
            messages.append(msg)
            for tc in tool_calls:
                fn = tc['function']['name']
                result = dispatch(HA, fn, tc['function'].get('arguments', '{}'))
                print(f'[2amate] tool {fn}({tc["function"].get("arguments")}) -> {result}')
                messages.append({
                    'role': 'tool', 'tool_call_id': tc['id'], 'content': result})
        else:
            reply = '操作没完成，请再说一次试试。'
        if not reply:
            reply = '抱歉，我暂时没有想好怎么回答。'
        _conversation.append({'role': 'user', 'content': text})
        _conversation.append({'role': 'assistant', 'content': reply})
        return reply
    except Exception as e:
        return f'大脑连接异常：{e}'

# ---------------- STT (whisper local) ----------------
WHISPER_MODEL = None
WHISPER_LOCK = threading.Lock()

def transcribe(wav_path):
    global WHISPER_MODEL
    try:
        with WHISPER_LOCK:
            if WHISPER_MODEL is None:
                import whisper
                WHISPER_MODEL = whisper.load_model(CFG['stt']['model'])
            r = WHISPER_MODEL.transcribe(wav_path, language='zh', fp16=False)
            return r['text'].strip()
    except Exception as e:
        return f'[STT error: {e}]'

# ---------------- TTS (piper local) ----------------
def synthesize(text):
    """text -> wav path (cached)."""
    key = hashlib.md5(text.encode()).hexdigest()[:16]
    out = os.path.join(TTS_CACHE, key + '.wav')
    if os.path.exists(out):
        return out
    env = dict(os.environ)
    env['ESPEAK_DATA_PATH'] = CFG['tts']['espeak_data']
    subprocess.run(
        [CFG['tts']['piper_bin'], '--model', CFG['tts']['model'],
         '--output_file', out],
        input=text.encode(), capture_output=True, timeout=60,
        check=True, env=env)
    return out

def speak(text):
    """TTS + aplay，异步；维护 talking 标志驱动口型。"""
    def _run():
        try:
            set_state(talking=True, reply_text=text[:120])
            wav = synthesize(text)
            subprocess.run(['aplay', '-D', CFG['tts']['aplay_device'], '-q', wav],
                           timeout=120)
        except Exception as e:
            print(f'[2amate] TTS/play error: {e}')
        finally:
            set_state(talking=False)
    threading.Thread(target=_run, daemon=True).start()

# ---------------- 语音闭环（TALK 按钮触发） ----------------
import math
import struct
import wave

_session_lock = threading.Lock()

def record_until_silence():
    """ffmpeg 抓 ALSA → mono 16k raw；RMS VAD：有声开始，静音 ~1.25s 收尾。"""
    cmd = ['ffmpeg', '-loglevel', 'error', '-f', 'alsa',
           '-channels', '8', '-i', CFG['audio']['capture_device'],
           '-ac', '1', '-ar', '16000', '-f', 's16le', '-']
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL)
    CHUNK = 16000 * 2 // 4          # 0.25s s16le mono
    threshold = int(CFG['audio'].get('vad_threshold', 500))
    max_chunks = int(CFG['audio'].get('max_record_s', 12)) * 4
    frames, started, silence = [], False, 0
    try:
        for _ in range(max_chunks):
            data = proc.stdout.read(CHUNK)
            if not data:
                break
            n = len(data) // 2
            samples = struct.unpack(f'{n}h', data[:n * 2])
            rms = math.sqrt(sum(s * s for s in samples) / n) if n else 0
            if rms > threshold:
                started = True
                silence = 0
                frames.append(data)
            elif started:
                silence += 1
                frames.append(data)
                if silence >= 5:
                    break
    finally:
        proc.kill()
    if not started:
        return None
    tmp = tempfile.NamedTemporaryFile(suffix='.wav', delete=False)
    tmp.close()
    with wave.open(tmp.name, 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(16000)
        w.writeframes(b''.join(frames))
    return tmp.name

def interactive_session():
    """录音→STT→brain→TTS 全链路（防重入）。"""
    if not _session_lock.acquire(blocking=False):
        print('[2amate] interactive already running')
        return
    try:
        set_state(listening=True)
        wav = record_until_silence()
        set_state(listening=False)
        if not wav:
            speak('没听到声音，再试一次')
            return
        set_state(thinking=True)
        text = transcribe(wav)
        os.unlink(wav)
        print(f'[2amate] STT: {text}')
        if not text or text.startswith('[STT error'):
            set_state(thinking=False)
            speak('没听清，再说一次')
            return
        reply = ask_brain(text)
        set_state(thinking=False, emotion=detect_emotion(reply))
        speak(reply)
    finally:
        _session_lock.release()

# ---------------- HTTP ----------------
class Handler(http.server.BaseHTTPRequestHandler):
    def _json(self, obj, code=200):
        res = json.dumps(obj, ensure_ascii=False).encode()
        self.send_response(code)
        self.send_header('Content-Type', 'application/json; charset=utf-8')
        self.send_header('Content-Length', str(len(res)))
        self.end_headers()
        self.wfile.write(res)

    def do_GET(self):
        p = urllib.parse.urlparse(self.path)
        if p.path == '/state':
            with _state_lock:
                st = dict(_state)
            st['blink'] = 1.0 if abs(time.time() % 6.0 - 3.0) < 0.15 else 0.0
            st['morph'] = dict(_morph_state)
            st['home'] = home_block()
            return self._json(st)
        if p.path == '/interactive/start':
            threading.Thread(target=interactive_session, daemon=True).start()
            return self._json({'ok': True})
        if p.path == '/devices':
            if not HA:
                return self._json({'error': 'HA not configured'}, 503)
            try:
                kw = urllib.parse.parse_qs(p.query).get('q', [None])[0]
                return self._json({'devices': HA.find_entities(keyword=kw)})
            except HAError as e:
                return self._json({'error': str(e)}, 502)
        if p.path == '/status':
            return self._json({
                'version': '0.1.0', 'project': '2AMate',
                'ha': bool(HA), 'conversation_turns': len(_conversation) // 2,
            })
        return self._json({'error': 'not found'}, 404)

    def do_POST(self):
        p = urllib.parse.urlparse(self.path)
        length = int(self.headers.get('Content-Length', 0))
        body = self.rfile.read(length) if length else b''

        if p.path == '/brain':
            try:
                text = (json.loads(body or b'{}').get('text') or '').strip()
            except Exception:
                return self._json({'error': 'bad json'}, 400)
            if not text:
                return self._json({'error': 'empty text'}, 400)
            set_state(thinking=True)
            reply = ask_brain(text)
            set_state(thinking=False, emotion=detect_emotion(reply))
            speak(reply)
            return self._json({'reply': reply})

        if p.path == '/brain/reset':
            _conversation.clear()
            set_state(emotion='neutral', reply_text='')
            return self._json({'ok': True})

        if p.path == '/say':
            try:
                text = (json.loads(body or b'{}').get('text') or '').strip()
            except Exception:
                return self._json({'error': 'bad json'}, 400)
            if not text:
                return self._json({'error': 'empty text'}, 400)
            speak(text)
            return self._json({'ok': True})

        if p.path == '/ui/action':
            """渲染器 UI 卡片按钮: {action: light_toggle|ac_toggle|ac_temp, entity, delta?}"""
            if not HA:
                return self._json({'error': 'HA not configured'}, 503)
            try:
                req = json.loads(body or b'{}')
                action = req.get('action', '')
                entity = req.get('entity', '')
            except Exception:
                return self._json({'error': 'bad json'}, 400)
            if not action or not entity:
                return self._json({'error': 'missing action/entity'}, 400)
            try:
                if action == 'light_toggle':
                    HA.call_service('light', 'toggle', entity)
                    feedback = None  # 开关灯不播报，界面反馈足够
                elif action == 'ac_toggle':
                    cur = HA.get_state(entity).get('state')
                    svc = 'turn_off' if cur not in ('off', 'unavailable') else 'turn_on'
                    HA.call_service('climate', svc, entity)
                    feedback = None
                elif action == 'ac_temp':
                    delta = float(req.get('delta', 0))
                    cur = HA.get_state(entity)
                    tgt = (cur.get('attributes', {}).get('temperature') or 26) + delta
                    tgt = max(16.0, min(30.0, tgt))
                    HA.call_service('climate', 'set_temperature', entity, temperature=tgt)
                    feedback = None
                else:
                    return self._json({'error': f'unknown action: {action}'}, 400)
                HA._states_ts = 0  # 强制下次 /state 刷新
                if feedback:
                    speak(feedback)
                return self._json({'ok': True})
            except HAError as e:
                return self._json({'error': str(e)}, 502)

        if p.path == '/stt':
            if not body:
                return self._json({'error': 'empty audio'}, 400)
            suffix = '.webm'
            ct = self.headers.get('Content-Type', '')
            if 'wav' in ct:
                suffix = '.wav'
            tmp_in = tempfile.NamedTemporaryFile(suffix=suffix, delete=False)
            tmp_in.write(body)
            tmp_in.close()
            tmp_wav = tempfile.NamedTemporaryFile(suffix='.wav', delete=False)
            tmp_wav.close()
            try:
                subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-i', tmp_in.name,
                                '-ac', '1', '-ar', '16000', tmp_wav.name],
                               timeout=30, capture_output=True, check=True)
                text = transcribe(tmp_wav.name)
                return self._json({'text': text})
            except Exception as e:
                return self._json({'error': f'stt failed: {e}'}, 500)
            finally:
                os.unlink(tmp_in.name)
                if os.path.exists(tmp_wav.name):
                    os.unlink(tmp_wav.name)

        return self._json({'error': 'not found'}, 404)

    def log_message(self, fmt, *args):
        sys.stdout.write('[2amate] ' + fmt % args + '\n')
        sys.stdout.flush()

if __name__ == '__main__':
    port = int(CFG.get('port', 8090))
    socketserver.ThreadingTCPServer.allow_reuse_address = True
    with socketserver.ThreadingTCPServer(('127.0.0.1', port), Handler) as httpd:
        print(f'2AMate brain server: http://127.0.0.1:{port}  HA={"yes" if HA else "NO"}')
        httpd.serve_forever()
