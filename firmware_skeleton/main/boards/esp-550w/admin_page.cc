// 本文件由 tools/gen_admin_page.py 自动生成，请勿手改
#include "admin_page.h"

const char ADMIN_PAGE_HTML[] = R"MOSS_HTML(
<!--
  MOSS 550W 设备端后台管理界面（源文件）
  由 tools/gen_admin_page.py 转成 admin_page.h / admin_page.cc 编进固件。
  可直接在浏览器打开预览；修改后必须重新运行生成脚本再编译，否则固件里的页面不会更新。
  接口约定见 INTEGRATION.md：GET /api/status 与 POST /api/led|/api/led/red|
  /api/motor|/api/motor/stop|/api/skyeye|/api/reboot 共 8 条 REST 路由。
-->
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<title>MOSS 550W · 后台管理</title>
<style>
  :root{
    --bg:#f5f5f7; --card:#ffffff; --ink:#1d1d1f; --muted:#6e6e73;
    --line:#e5e5ea; --blue:#0071e3; --green:#34c759; --red:#ff3b30;
    --orange:#ff9500; --purple:#af52de; --radius:18px;
  }
  *{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
  body{margin:0;background:var(--bg);color:var(--ink);
    font-family:-apple-system,BlinkMacSystemFont,"SF Pro SC","PingFang SC","Microsoft YaHei",sans-serif;
    line-height:1.5;padding:24px 16px 60px}
  .wrap{max-width:920px;margin:0 auto}
  header{display:flex;align-items:center;gap:14px;margin-bottom:22px}
  .logo{width:48px;height:48px;border-radius:14px;background:linear-gradient(135deg,#1d1d1f,#3a3a3c);
    color:#fff;display:grid;place-items:center;font-weight:700;font-size:18px;letter-spacing:1px}
  h1{font-size:24px;margin:0;font-weight:650;letter-spacing:-.4px}
  .sub{color:var(--muted);font-size:13px;margin-top:2px}
  .badge{margin-left:auto;font-size:12px;padding:6px 12px;border-radius:999px;
    background:#e8f1ff;color:var(--blue);font-weight:600}
  .badge.off{background:#f2f2f7;color:var(--muted)}
  /* 设备地址配置栏：让静态预览页也能直连真机 REST 接口 */
  .connectbar{display:flex;gap:8px;align-items:center;margin:-8px 0 18px;
    background:var(--card);border-radius:14px;padding:12px 14px;
    box-shadow:0 1px 3px rgba(0,0,0,.04)}
  .connectbar input{flex:1;min-width:0}
  .connectbar label{margin:0;white-space:nowrap;font-weight:600;color:var(--ink)}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:16px}
  .card{background:var(--card);border-radius:var(--radius);padding:20px;
    box-shadow:0 1px 3px rgba(0,0,0,.04),0 8px 24px rgba(0,0,0,.04)}
  .card h2{font-size:15px;margin:0 0 14px;font-weight:600;display:flex;align-items:center;gap:8px}
  .dot{width:8px;height:8px;border-radius:50%;background:var(--green);display:inline-block}
  .stats{display:grid;grid-template-columns:1fr 1fr;gap:12px}
  .stat{background:var(--bg);border-radius:12px;padding:12px 14px}
  .stat .k{font-size:11px;color:var(--muted);letter-spacing:.3px}
  .stat .v{font-size:18px;font-weight:650;margin-top:3px;word-break:break-all}
  .stat .v.small{font-size:14px}
  .battery{display:flex;align-items:center;gap:8px}
  .bar{flex:1;height:7px;border-radius:4px;background:#e5e5ea;overflow:hidden}
  .bar>i{display:block;height:100%;background:var(--green);border-radius:4px;transition:width .3s}
  .row{display:flex;gap:8px;flex-wrap:wrap;margin-bottom:12px}
  button{border:0;border-radius:10px;padding:9px 14px;font-size:13px;font-weight:550;
    background:var(--bg);color:var(--ink);cursor:pointer;transition:.15s;font-family:inherit}
  button:hover{transform:translateY(-1px)}
  button:active{transform:translateY(0)}
  button.on{background:var(--blue);color:#fff}
  button.danger{background:#ffe5e3;color:var(--red)}
  button.primary{background:var(--blue);color:#fff}
  button.wide{flex:1}
  label{font-size:12px;color:var(--muted);display:block;margin:10px 0 5px}
  input[type=range],input[type=number],input[type=text],select{
    width:100%;padding:9px 11px;border:1px solid var(--line);border-radius:10px;
    background:#fff;font-size:13px;font-family:inherit;color:var(--ink)}
  input[type=color]{width:100%;height:38px;border:1px solid var(--line);border-radius:10px;padding:2px;background:#fff}
  .seg{display:flex;gap:6px}
  .seg button{flex:1;padding:8px 4px;font-size:12px}
  .tip{font-size:11px;color:var(--muted);margin-top:10px;line-height:1.55}
  .preview{width:100%;aspect-ratio:4/3;object-fit:cover;border-radius:12px;background:#000;margin-bottom:10px}
  .preview.hidden{display:none}
  #toast{position:fixed;left:50%;bottom:26px;transform:translateX(-50%) translateY(20px);
    background:rgba(29,29,31,.92);color:#fff;padding:11px 20px;border-radius:999px;
    font-size:13px;opacity:0;pointer-events:none;transition:.25s;z-index:99;backdrop-filter:blur(10px)}
  #toast.show{opacity:1;transform:translateX(-50%) translateY(0)}
  .foot{text-align:center;color:var(--muted);font-size:11px;margin-top:26px}
  @media(max-width:520px){body{padding:16px 12px 50px}h1{font-size:20px}.logo{width:40px;height:40px}}
</style>
</head>
<body>
<div class="wrap">
  <header>
    <div class="logo">MOSS</div>
    <div>
      <h1>550W 后台管理</h1>
      <div class="sub" id="ipText">正在连接设备…</div>
    </div>
    <span class="badge" id="connBadge">在线</span>
  </header>

  <!-- 设备地址栏：
       在真机上打开本页时留空即可（自动用相对路径，同源零配置）；
       在电脑浏览器 / WorkBuddy 预览里打开时，填入设备 IP 点连接，
       例如 192.168.1.50:8080，之后所有 API 都打到那台设备。 -->
  <div class="connectbar">
    <label for="devHost">设备地址</label>
    <input type="text" id="devHost" placeholder="本机留空 · 远程填 192.168.1.50:8080" autocomplete="off" spellcheck="false">
    <button class="primary" id="connectBtn">连接</button>
  </div>

  <div class="grid">
    <!-- 状态仪表盘 -->
    <section class="card">
      <h2><span class="dot" id="stateDot"></span> 设备状态</h2>
      <div class="stats">
        <div class="stat"><div class="k">当前状态</div><div class="v" id="devState">—</div></div>
        <div class="stat"><div class="k">语音检测</div><div class="v" id="voice">—</div></div>
        <div class="stat"><div class="k">IP 地址</div><div class="v small" id="ip">—</div></div>
        <div class="stat"><div class="k">板型</div><div class="v small" id="board">—</div></div>
      </div>
      <label>电池电量 <span id="batPct">—</span></label>
      <div class="battery"><div class="bar"><i id="batBar" style="width:0%"></i></div></div>
      <div class="tip" id="batMv">—</div>
    </section>

    <!-- 系统与版本 -->
    <section class="card">
      <h2>🖥️ 系统与版本</h2>
      <div class="stats">
        <div class="stat"><div class="k">固件版本</div><div class="v small" id="fwVer">—</div></div>
        <div class="stat"><div class="k">硬件版本</div><div class="v small" id="hwVer">—</div></div>
        <div class="stat"><div class="k">芯片</div><div class="v small" id="chip">—</div></div>
        <div class="stat"><div class="k">SDK 版本</div><div class="v small" id="idfVer">—</div></div>
        <div class="stat"><div class="k">Flash</div><div class="v small" id="flash">—</div></div>
        <div class="stat"><div class="k">PSRAM</div><div class="v small" id="psram">—</div></div>
        <div class="stat"><div class="k">空闲内存</div><div class="v small" id="heap">—</div></div>
        <div class="stat"><div class="k">WiFi 信号</div><div class="v small" id="rssi">—</div></div>
      </div>
      <label>运行时间</label>
      <div class="v small" id="uptime" style="padding:8px 12px;background:var(--bg);border-radius:10px">—</div>
      <div class="tip" id="sysTip">核心 1 · 修订 0</div>
    </section>

    <!-- 唤醒词设置（MultiNet 自定义唤醒词） -->
    <section class="card">
      <h2>🎙️ 唤醒词设置</h2>
      <label for="wwPinyin">唤醒词拼音（空格分隔，如 mo si）</label>
      <input type="text" id="wwPinyin" placeholder="mo si" autocomplete="off" spellcheck="false">
      <label for="wwDisplay">唤醒后显示文本</label>
      <input type="text" id="wwDisplay" placeholder="MOSS" autocomplete="off" spellcheck="false">
      <label for="wwThreshold">灵敏度阈值（1-99，越小越灵敏）</label>
      <input type="number" id="wwThreshold" min="1" max="99" value="20">
      <div class="row" style="margin-top:12px">
        <button class="primary" id="wwSave">保存并应用</button>
        <button id="wwReset">恢复默认 MOSS</button>
      </div>
      <div class="tip" id="wwTip">当前引擎：加载中…</div>
    </section>

    <!-- 人形追踪（本地 YOLO + 卡尔曼 + PID） -->
    <section class="card">
      <h2>🎯 人形追踪</h2>
      <div class="tip">本地检测行人，云台自动跟随。不联网，约 6fps；开启会占用 CPU。</div>
      <div class="row" style="margin-top:12px">
        <button class="primary" id="trackStart">开启追踪</button>
        <button id="trackStop">关闭追踪</button>
      </div>
      <label for="trackKp">PID 比例 Kp（×10，默认 60 = 6.0）</label>
      <input type="number" id="trackKp" min="0" max="200" value="60">
      <label for="trackThr">检测置信度（×100，默认 55 = 0.55）</label>
      <input type="number" id="trackThr" min="10" max="90" value="55">
      <div class="row" style="margin-top:10px">
        <button id="trackApply">应用参数</button>
      </div>
      <div class="tip" id="trackTip">状态：读取中…</div>
    </section>

    <!-- 灯效控制 -->
    <section class="card">
      <h2>💡 灯效控制</h2>
      <div class="row" id="effectBtns">
        <button data-e="auto" class="on">自动</button>
        <button data-e="off">关闭</button>
        <button data-e="solid">常亮</button>
        <button data-e="blink">闪烁</button>
        <button data-e="breath">呼吸</button>
        <button data-e="rainbow">彩虹</button>
        <button data-e="chase">跑马</button>
        <button data-e="knightrider">扫描</button>
        <button data-e="pulse">脉冲</button>
      </div>
      <label>颜色</label>
      <input type="color" id="ledColor" value="#00ffff">
      <label>亮度 <span id="ledBrightVal">100%</span></label>
      <input type="range" id="ledBright" min="0" max="100" step="1" value="100">
      <label>周期 / 脉冲时长 <span id="periodVal">1000 ms</span></label>
      <input type="range" id="ledPeriod" min="100" max="3000" step="100" value="1000">
      <label>天眼红灯等级 <span id="redVal">0</span></label>
      <div class="seg" id="redBtns">
        <button data-r="0" class="on">0 关闭</button>
        <button data-r="1">1 呼吸</button>
        <button data-r="2">2 常亮</button>
      </div>
      <div class="tip">「自动」跟随设备状态灯效；手动灯效与天眼红灯优先于自动。红灯由天眼联动：启动推流自动=2，停止后=0（1 秒渐灭）。</div>
    </section>

    <!-- 电机控制 -->
    <section class="card">
      <h2>🎛️ 云台姿态</h2>
      <label>选择电机轴</label>
      <div class="seg" id="axisBtns">
        <button data-a="h" class="on">水平</button>
        <button data-a="v">垂直</button>
        <button data-a="b">双轴</button>
      </div>
      <div class="stats" style="margin-top:12px">
        <div class="stat"><div class="k">水平角度</div><div class="v" id="angH">—</div></div>
        <div class="stat"><div class="k">垂直角度</div><div class="v" id="angV">—</div></div>
      </div>
      <label>旋转角度 <span id="angleVal">90°</span></label>
      <input type="range" id="motorAngle" min="1" max="360" step="1" value="90">
      <label>方向</label>
      <div class="seg" id="dirBtns">
        <button data-d="1" class="on">顺时针 +1</button>
        <button data-d="-1">逆时针 -1</button>
      </div>
      <label>转速 <span id="speedVal">5 RPM</span></label>
      <input type="range" id="motorSpeed" min="1" max="15" step="1" value="5">
      <div class="row" style="margin-top:14px">
        <button class="primary wide" id="rotateBtn">旋转</button>
        <button class="danger wide" id="stopBtn">停止</button>
      </div>
    </section>

    <!-- 天眼与系统 -->
    <section class="card">
      <h2>👁️ 天眼与系统</h2>
      <div class="row">
        <button class="wide" id="skyBtn">开启天眼</button>
      </div>
      <img id="skyPreview" class="preview hidden" alt="天眼实时画面">
      <div class="row">
        <button class="wide" id="openStreamBtn">打开直播页</button>
        <button class="wide" id="snapshotBtn">保存快照</button>
      </div>
      <div class="tip" id="skyTip">推流地址：http://moss-admin.local/stream</div>
      <label>系统</label>
      <div class="row">
        <button class="danger wide" id="rebootBtn">重启设备</button>
      </div>
      <div class="tip">重启会中断当前对话与推流。OTA 升级请使用 http://moss-ota.local。</div>
    </section>
  </div>

  <div class="foot">MOSS 550W · 复刻调试后台　|　仅供学习交流</div>
</div>
<div id="toast"></div>

<script>
const $ = id => document.getElementById(id);
let effect='auto', axis='h', dir=1, red=0, ledTouched=0;

// ---- 设备地址（数据源）配置 ----
// apiBase 为空字符串表示同源：页面由设备自己托管（http://<设备IP>:8080）时，
// 直接走相对路径，零配置、无跨域问题。
// 页面在电脑浏览器/预览面板打开时，输入 "IP:端口" 后 apiBase 变成
// "http://IP:端口"，所有请求打到真机；地址持久化到 localStorage 下次自动带出。
const HOST_KEY = 'moss550w.devHost';
let apiBase = '';
function applyHost(host){
  host = (host||'').trim().replace(/^https?:\/\//,'').replace(/\/+$/,'');
  apiBase = host ? ('http://' + host) : '';
  $('devHost').value = host;
  if(host){ localStorage.setItem(HOST_KEY, host); }
  else{ localStorage.removeItem(HOST_KEY); }
  $('ipText').textContent = host ? ('已连接设备 '+host+' · 端口 8080') : '正在连接设备…';
  poll();
}
$('connectBtn').onclick = () => applyHost($('devHost').value);
$('devHost').onkeydown = e => { if(e.key==='Enter') applyHost($('devHost').value); };

function toast(msg){
  const t=$('toast'); t.textContent=msg; t.classList.add('show');
  clearTimeout(toast.timer); toast.timer=setTimeout(()=>t.classList.remove('show'),1800);
}
// ---- 管理员会话 ----
// 登录后 token 存 localStorage；POST 需同时带 X-Auth-Token 与 X-Requested-With（CSRF 头）
const TOKEN_KEY = 'moss550w.token';
let authToken = localStorage.getItem(TOKEN_KEY) || '';
async function login(password){
  try{
    const r = await fetch(apiBase + '/api/login', {
      method:'POST',
      headers:{'Content-Type':'application/json','X-Requested-With':'MOSS-Admin'},
      body: JSON.stringify({password})
    });
    const j = await r.json().catch(()=>({}));
    if(r.ok && j.token){ authToken = j.token; localStorage.setItem(TOKEN_KEY, authToken); return true; }
    return false;
  }catch(e){ return false; }
}
async function ensureLogin(){
  while(true){
    const pwd = prompt('请输入管理员口令（默认 moss-550w，可在首次登录后修改）');
    if(pwd === null) return false;
    if(await login(pwd)) return true;
    toast('口令错误，请重试');
  }
}
async function api(path, body, _retried){
  try{
    const headers = {};
    if(authToken) headers['X-Auth-Token'] = authToken;
    let opt = {headers};
    if(body){
      headers['Content-Type'] = 'application/json';
      headers['X-Requested-With'] = 'MOSS-Admin';
      opt = {method:'POST', headers, body: JSON.stringify(body)};
    }
    const r = await fetch(apiBase + path, opt);
    if(r.status === 401 && !_retried){
      if(await ensureLogin()) return api(path, body, true);
      toast('未登录'); return null;
    }
    const j = await r.json();
    if(j.ok===false){ toast('失败：'+(j.message||'未知错误')); return null; }
    return j;
  }catch(e){ toast('连接失败：请检查设备地址'); $('connBadge').textContent='离线'; $('connBadge').classList.add('off'); return null; }
}
function setSeg(groupId, attr, val, prefix){
  document.querySelectorAll('#'+groupId+' button').forEach(b=>{
    b.classList.toggle('on', b.getAttribute(attr)===String(val));
  });
}
const STATE_NAMES=['未知','启动中','配网中','空闲','连接中','聆听中','说话中','播报中','升级中','激活中','音频测试','严重错误'];

async function poll(){
  const s = await api('/api/status'); if(!s) return;
  $('connBadge').textContent='在线'; $('connBadge').classList.remove('off');
  if(!wwLoaded) loadWakeWord();
  // 追踪状态每 5 次轮询刷新一次（约 10 秒），避免频繁请求
  if((window.__pollCount=(window.__pollCount||0)+1)%5===0) loadTrack();
  $('devState').textContent = STATE_NAMES[s.device_state] ?? ('状态 '+s.device_state);
  $('voice').textContent = s.voice_detected?'检测中':'无';
  $('ip').textContent = s.ip;
  // 远程模式保留用户填的地址提示；同源模式才用设备自报 IP
  if(!apiBase) $('ipText').textContent = '设备地址 '+s.ip+' · 端口 8080';
  $('board').textContent = s.board;

  // 系统与版本信息（后端新增 version / system 对象）
  const v=s.version||{}, sy=s.system||{};
  $('fwVer').textContent = v.firmware||'—';
  $('hwVer').textContent = v.hardware||'—';
  $('chip').textContent = sy.chip||'—';
  $('idfVer').textContent = v.idf||'—';
  $('flash').textContent = sy.flash_mb?(sy.flash_mb+' MB'):'—';
  $('psram').textContent = sy.psram?((sy.psram_free_kb??0)+' KB 空闲'):'无';
  $('heap').textContent = (sy.heap_free_kb??0)+' KB';
  $('uptime').textContent = sy.uptime||'—';
  // RSSI：0 视为未连接
  $('rssi').textContent = sy.wifi_rssi ? (sy.wifi_rssi+' dBm') : '未连接';
  $('sysTip').textContent = '核心 '+sy.cores+' · 修订 '+sy.chip_revision+
    ' · 最小堆 '+(sy.heap_min_kb??0)+' KB';

  const b=s.battery||{};
  $('batPct').textContent=(b.level??0)+'%'+(b.charging?' ⚡充电中':'');
  $('batBar').style.width=(b.level??0)+'%';
  $('batMv').textContent='电压 '+(b.mv??0)+' mV';
  const m=s.motor||{};
  $('angH').textContent=(m.horizontal??0).toFixed(1)+'°';
  $('angV').textContent=(m.vertical??0).toFixed(1)+'°';
  if(s.skyeye!==undefined){
    const running=!!s.skyeye, preview=$('skyPreview');
    $('skyBtn').textContent=running?'关闭天眼':'开启天眼';
    $('skyBtn').classList.toggle('on',running);
    const streamUrl=s.skyeye_url||('http://'+s.ip+'/stream');
    const viewerUrl=streamUrl.replace(/\/stream$/,'/');
    const snapshotUrl=streamUrl.replace(/\/stream$/,'/snapshot');
    $('skyTip').textContent=(running?'推流中：':'推流地址：')+streamUrl+
      ' · 客户端 '+(s.skyeye_clients??0);
    preview.classList.toggle('hidden',!running);
    if(running && preview.src!==streamUrl) preview.src=streamUrl;
    if(!running && preview.hasAttribute('src')) preview.removeAttribute('src');
    $('openStreamBtn').disabled=!running;
    $('snapshotBtn').disabled=!running;
    $('openStreamBtn').onclick=()=>window.open(viewerUrl,'_blank','noopener');
    $('snapshotBtn').onclick=()=>window.open(snapshotUrl,'_blank','noopener');
  }
  const l=s.led||{};
  red=l.red_breath_level??0; setSeg('redBtns','data-r',red); $('redVal').textContent=red;
  const le=l.effect||'auto';
  if(['auto','off','solid','blink','breath','rainbow','chase','knightrider','pulse'].includes(le)){
    effect=le; setSeg('effectBtns','data-e',effect);
  }
  // 用户刚操作过灯效控件时，短时间内不让轮询回写滑块值，避免"拖不动"
  if(Date.now()-ledTouched>4000){
    if(l.color) $('ledColor').value=l.color;
    if(l.period_ms){ const pv=Math.min(3000,Math.max(100,+l.period_ms)); $('ledPeriod').value=pv; $('periodVal').textContent=pv+' ms'; }
    if(typeof l.brightness==='number'){ const bp=Math.round(l.brightness*100/255); $('ledBright').value=bp; $('ledBrightVal').textContent=bp+'%'; }
  }
}

function applyLedEffect(){
  if(effect==='off'||effect==='auto') return;
  api('/api/led',{effect,color:$('ledColor').value,period:+$('ledPeriod').value});
}
$('effectBtns').onclick=e=>{
  const b=e.target.closest('button'); if(!b)return;
  effect=b.dataset.e; ledTouched=Date.now(); setSeg('effectBtns','data-e',effect);
  const color=$('ledColor').value, period=+$('ledPeriod').value;
  api('/api/led',{effect,color,period})?.then(j=>j&&toast(effect==='auto'?'已恢复自动灯效':'灯效已切换'));
};
$('ledPeriod').oninput=e=>{ ledTouched=Date.now(); $('periodVal').textContent=e.target.value+' ms'; };
$('ledPeriod').onchange=()=>applyLedEffect();
$('ledColor').onchange=()=>{ ledTouched=Date.now(); applyLedEffect(); };
$('ledBright').oninput=e=>{ ledTouched=Date.now(); $('ledBrightVal').textContent=e.target.value+'%'; };
$('ledBright').onchange=()=>{
  ledTouched=Date.now();
  const b=Math.round(+$('ledBright').value*2.55);
  api('/api/led',{brightness:b})?.then(j=>j&&toast('亮度已调整'));
};
$('redBtns').onclick=e=>{
  const b=e.target.closest('button'); if(!b)return;
  red=+b.dataset.r; setSeg('redBtns','data-r',red); $('redVal').textContent=red;
  api('/api/led/red',{level:red})?.then(j=>j&&toast('红灯等级 '+red));
};
$('axisBtns').onclick=e=>{const b=e.target.closest('button');if(!b)return;axis=b.dataset.a;setSeg('axisBtns','data-a',axis);};
$('dirBtns').onclick=e=>{const b=e.target.closest('button');if(!b)return;dir=+b.dataset.d;setSeg('dirBtns','data-d',dir);};
$('motorAngle').oninput=e=>$('angleVal').textContent=e.target.value+'°';
$('motorSpeed').oninput=e=>$('speedVal').textContent=e.target.value+' RPM';
$('rotateBtn').onclick=()=>api('/api/motor',{axis,angle:+$('motorAngle').value,direction:dir,speed:+$('motorSpeed').value})
  ?.then(j=>j&&toast('电机转动中'));
$('stopBtn').onclick=()=>api('/api/motor/stop',{axis})?.then(j=>j&&toast('已停止'));
$('skyBtn').onclick=()=>{
  const start=$('skyBtn').textContent==='开启天眼';
  api('/api/skyeye',{start})?.then(j=>j&&toast(start?'天眼已开启':'天眼已关闭'));
};
$('rebootBtn').onclick=()=>{
  if(!confirm('确定重启设备？当前对话与推流会中断。'))return;
  api('/api/reboot',{})?.then(j=>j&&toast('正在重启…'));
};

// ---- 唤醒词设置 ----
let wwLoaded=false;
async function loadWakeWord(){
  const w = await api('/api/wakeword'); if(!w) return;
  $('wwPinyin').value=w.pinyin||'';
  $('wwDisplay').value=w.display||'';
  $('wwThreshold').value=w.threshold||20;
  const engine = w.engine==='multinet'?'MultiNet 自定义':'WakeNet 固定（不可运行时改词）';
  const chg = w.runtime_changeable?'可实时修改':'需切换 MultiNet 引擎并重新编译';
  $('wwTip').textContent='当前引擎：'+engine+' · '+chg+(w.applied?' · 已应用':'');
  wwLoaded=true;
}
$('wwSave').onclick=()=>{
  const pinyin=$('wwPinyin').value.trim(), display=$('wwDisplay').value.trim();
  if(!pinyin){ toast('拼音不能为空'); return; }
  api('/api/wakeword',{pinyin,display,threshold:+$('wwThreshold').value})
    ?.then(j=>{ if(j){ toast(j.message||'已保存'); loadWakeWord(); } });
};
$('wwReset').onclick=()=>{
  if(!confirm('恢复默认唤醒词 MOSS？'))return;
  api('/api/wakeword',{reset:true})?.then(j=>{ if(j){ toast(j.message||'已恢复'); loadWakeWord(); } });
};

// ---- 人形追踪 ----
async function loadTrack(){
  const t = await api('/api/track'); if(!t) return;
  $('trackKp').value = t.kp_x10 ?? 60;
  $('trackThr').value = t.threshold ? Math.round(t.threshold*100) : 55;
  const state = t.running ? (t.has_target?('锁定目标 #'+t.track_id):'搜索中') : '未开启';
  $('trackTip').textContent = '状态：'+state+' · '+t.fps+'fps · 已处理 '+t.frames+' 帧';
}
$('trackStart').onclick=()=>{
  api('/api/track',{start:true})?.then(j=>{ if(j){ toast('追踪已开启'); loadTrack(); } });
};
$('trackStop').onclick=()=>{
  api('/api/track',{start:false})?.then(j=>{ if(j){ toast('追踪已关闭'); loadTrack(); } });
};
$('trackApply').onclick=()=>{
  api('/api/track',{kp_x10:+$('trackKp').value, threshold_x100:+$('trackThr').value})
    ?.then(j=>{ if(j){ toast('参数已应用'); loadTrack(); } });
};

// 启动时恢复上次保存的设备地址；无保存地址则按同源模式轮询
$('devHost').value = localStorage.getItem(HOST_KEY) || '';
if($('devHost').value) applyHost($('devHost').value);
else poll();
setInterval(poll,2000);
</script>
</body>
</html>

)MOSS_HTML";
