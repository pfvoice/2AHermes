import * as THREE from 'three';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';
import { VRMLoaderPlugin, VRMUtils, VRMExpressionPresetName } from '@pixiv/three-vrm';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';

// ---------- 场景 ----------
const scene = new THREE.Scene();
scene.background = new THREE.Color(0x0d1117);

const camera = new THREE.PerspectiveCamera(35, window.innerWidth / window.innerHeight, 0.1, 100);
camera.position.set(0, 1.25, 2.6);

const renderer = new THREE.WebGLRenderer({ antialias: false, powerPreference: 'default' });
renderer.setSize(window.innerWidth, window.innerHeight);
renderer.setPixelRatio(0.4); // 渲染低分辨率（GPU缺失/软件渲染优化）
renderer.outputColorSpace = THREE.SRGBColorSpace;
document.getElementById('app').appendChild(renderer.domElement);

// ---------- 灯光（llvmpipe 软件渲染下调暗，避免过曝） ----------
const ambient = new THREE.AmbientLight(0xffffff, 0.7);
scene.add(ambient);
const dir = new THREE.DirectionalLight(0xffffff, 1.3);
dir.position.set(1, 2, 1.5);
scene.add(dir);
const fill = new THREE.DirectionalLight(0x88aaff, 0.4);
fill.position.set(-1.5, 0.8, -1);
scene.add(fill);

// 地面
const ground = new THREE.Mesh(
  new THREE.CircleGeometry(1.6, 48),
  new THREE.MeshStandardMaterial({ color: 0x1c2333, roughness: 0.9, metalness: 0.1 })
);
ground.rotation.x = -Math.PI / 2;
ground.position.y = -0.01;
scene.add(ground);

// ---------- 控制器 ----------
const controls = new OrbitControls(camera, renderer.domElement);
controls.target.set(0, 1.15, 0);
controls.enableDamping = true;
controls.minDistance = 1.2;
controls.maxDistance = 6;

// ---------- 加载 VRM ----------
let vrm = null;
const loader = new GLTFLoader();
loader.register((parser) => new VRMLoaderPlugin(parser));

loader.load(
  '/models/sample.vrm',
  (gltf) => {
    vrm = gltf.userData.vrm;
    VRMUtils.removeUnnecessaryVertices(gltf.scene);
    VRMUtils.combineSkeletons(gltf.scene);
    scene.add(vrm.scene);
  },
  undefined,
  (err) => console.error('VRM 加载失败:', err)
);

// ---------- 口型 / 表情状态 ----------
let blinkTimer = 0;
let nextBlink = 2 + Math.random() * 3;
let speaking = false;
let mouthLevel = 0; // 平滑后的音量

function updateExpressions(dt) {
  if (!vrm || !vrm.expressionManager) return;

  // 眨眼
  blinkTimer += dt;
  if (blinkTimer > nextBlink) {
    vrm.expressionManager.setValue(VRMExpressionPresetName.Blink, 1);
    if (blinkTimer > nextBlink + 0.15) {
      vrm.expressionManager.setValue(VRMExpressionPresetName.Blink, 0);
      blinkTimer = 0;
      nextBlink = 2 + Math.random() * 4;
    }
  }

  // 口型：音量驱动 viseme（AA 张嘴 / IH 微笑 / OH 圆唇）
  if (speaking) {
    const v = Math.min(1, Math.max(0, mouthLevel * 2.2));
    vrm.expressionManager.setValue(VRMExpressionPresetName.Aa, v * 0.9);
    vrm.expressionManager.setValue(VRMExpressionPresetName.Ih, v * 0.35);
    vrm.expressionManager.setValue(VRMExpressionPresetName.Oh, v * 0.25);
  } else {
    vrm.expressionManager.setValue(VRMExpressionPresetName.Aa, 0);
    vrm.expressionManager.setValue(VRMExpressionPresetName.Ih, 0);
    vrm.expressionManager.setValue(VRMExpressionPresetName.Oh, 0);
  }

  // 呼吸（胸口起伏）
  const chest = vrm.humanoid?.getNormalizedBoneNode('chest');
  if (chest) {
    chest.scale.y = 1 + Math.sin(performance.now() / 1000 * 1.8) * 0.006;
  }

  // 说话时头部轻微摆动
  const neck = vrm.humanoid?.getNormalizedBoneNode('neck');
  if (neck) {
    const t = performance.now() / 1000;
    neck.rotation.y = Math.sin(t * 2.1) * 0.02;
    neck.rotation.x = Math.sin(t * 1.7) * 0.012;
  }
}

// ---------- 音频 / TTS ----------
const audioEl = new Audio();
let audioCtx = null;
let analyser = null;
const freqData = new Uint8Array(64);

async function setupAudio() {
  if (!audioCtx) {
    audioCtx = new AudioContext();
    const src = audioCtx.createMediaElementSource(audioEl);
    analyser = audioCtx.createAnalyser();
    analyser.fftSize = 128;
    src.connect(analyser);
    analyser.connect(audioCtx.destination);
  }
  if (audioCtx.state === 'suspended') await audioCtx.resume();
}

async function speak(text) {
  await setupAudio();
  speaking = true;
  const btn = document.getElementById('speak');
  btn.disabled = true;
  btn.textContent = '🗣️ 正在生成语音…';
  try {
    const res = await fetch('/tts?text=' + encodeURIComponent(text));
    if (!res.ok) throw new Error('TTS 失败: ' + res.status);
    const blob = await res.blob();
    const url = URL.createObjectURL(blob);
    audioEl.src = url;
    await audioEl.play();
    btn.textContent = '🗣️ 正在说话…';
    await new Promise((resolve) => {
      audioEl.onended = () => { speaking = false; resolve(); };
    });
  } catch (e) {
    console.error(e);
    speaking = false;
    btn.textContent = '⚠️ 失败，重试';
    setTimeout(() => { btn.textContent = '🎙️ 说话'; btn.disabled = false; }, 1500);
    return;
  }
  btn.disabled = false;
  btn.textContent = '🎙️ 说话';
}

// 音量分析（在动画循环里更新 mouthLevel）
function updateMouthLevel() {
  if (speaking && analyser) {
    analyser.getByteFrequencyData(freqData);
    let sum = 0;
    for (let i = 0; i < freqData.length; i++) sum += freqData[i];
    const avg = sum / freqData.length / 255;
    mouthLevel += (avg - mouthLevel) * 0.25;
  } else {
    mouthLevel += (0 - mouthLevel) * 0.12;
  }
}

// ---------- 事件 ----------
document.getElementById('speak').addEventListener('click', () => {
  const text = document.getElementById('text').value.trim();
  if (text) speak(text);
});
document.getElementById('text').addEventListener('keydown', (e) => {
  if (e.key === 'Enter') {
    const text = document.getElementById('text').value.trim();
    if (text) speak(text);
  }
});

// ---------- 语音识别（听） ----------
let mediaRecorder = null;
let audioChunks = [];
let isRecording = false;

const listenBtn = document.getElementById('listen');
listenBtn.addEventListener('click', async () => {
  if (!isRecording) {
    try {
      const stream = await navigator.mediaDevices.getUserMedia({ audio: true });
      mediaRecorder = new MediaRecorder(stream);
      audioChunks = [];
      mediaRecorder.ondataavailable = (e) => audioChunks.push(e.data);
      mediaRecorder.onstop = async () => {
        try {
          const blob = new Blob(audioChunks, { type: 'audio/webm' });
          listenBtn.textContent = '🧠 识别中…';
          const res = await fetch('/stt', {
            method: 'POST',
            headers: { 'Content-Type': 'audio/webm' },
            body: blob,
          });
          if (!res.ok) throw new Error('STT ' + res.status);
          const data = await res.json();
          if (data.text) {
            document.getElementById('text').value = data.text;
            speak('你说的是：' + data.text + '。' + '我是你的数字人助手，很高兴为你服务。');
          } else {
            listenBtn.textContent = '😕 没听清，再试一次';
            setTimeout(() => { listenBtn.textContent = '🎤 听我说'; }, 2000);
          }
        } catch (e) {
          console.error(e);
          listenBtn.textContent = '⚠️ 识别失败';
          setTimeout(() => { listenBtn.textContent = '🎤 听我说'; }, 2000);
        }
      };
      mediaRecorder.start();
      isRecording = true;
      listenBtn.textContent = '⏹ 停止录音';
    } catch (e) {
      console.error('麦克风不可用:', e);
      listenBtn.textContent = '⚠️ 无麦克风';
      setTimeout(() => { listenBtn.textContent = '🎤 听我说'; }, 2000);
    }
  } else {
    mediaRecorder.stop();
    isRecording = false;
    listenBtn.textContent = '🎤 听我说';
    // 停止所有音轨释放麦克风
    if (mediaRecorder.stream) mediaRecorder.stream.getTracks().forEach((t) => t.stop());
  }
});

window.addEventListener('resize', () => {
  camera.aspect = window.innerWidth / window.innerHeight;
  camera.updateProjectionMatrix();
  renderer.setSize(window.innerWidth, window.innerHeight);
});

// ---------- 动画循环（限帧 30fps，软件渲染优化） ----------
let last = performance.now();
let lastRender = 0;
const FRAME_INTERVAL = 1000 / 30;
let frameCount = 0;
let fpsTimer = 0;
const fpsEl = document.getElementById('fps');
function animate(now) {
  requestAnimationFrame(animate);
  const dt = (now - last) / 1000;
  last = now;
  if (now - lastRender < FRAME_INTERVAL) return; // 跳帧，省 CPU
  lastRender = now;

  // FPS 统计
  frameCount++;
  if (now - fpsTimer > 1000) {
    fpsEl.textContent = frameCount + ' FPS';
    frameCount = 0;
    fpsTimer = now;
  }

  updateMouthLevel();
  updateExpressions(dt);

  if (vrm) {
    vrm.update(dt);
  }
  controls.update();
  renderer.render(scene, camera);
}
animate();
