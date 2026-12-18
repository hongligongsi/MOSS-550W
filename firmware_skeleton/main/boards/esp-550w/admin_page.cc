// 本文件由 tools/gen_admin_page.py 自动生成，请勿手改
#include "admin_page.h"

const char ADMIN_PAGE_HTML[] = R"MOSS_HTML(
<!--
  MOSS 550W 设备端后台管理界面（源文件）
  由 tools/gen_admin_page.py 转成 admin_page.h / admin_page.cc 编进固件。
  可直接在浏览器打开预览；修改后必须重新运行生成脚本再编译，否则固件里的页面不会更新。
  设计：遵循 Apple Human Interface Guidelines（Clarity / Deference / Depth），
        使用系统语义色、SF Pro 字体、iOS 分组列表与深色模式。
  REST 接口约定见 wiki/REST-API.md；本页所有 DOM id 保持稳定，供内联脚本绑定。
-->
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<meta name="color-scheme" content="light dark">
<title>MOSS 550W · 控制中枢</title>
<style>
  /* ============================================================
     设计令牌（Apple System Colors）
     深浅两套色值由 :root / prefers-color-scheme 提供；
     body[data-theme] 用于用户手动覆盖（存 localStorage）。
     所有前景色都与其背景配对，切换主题后依然可读。
     ============================================================ */
  :root{
    color-scheme:light;
    --bg:#f2f2f7;            /* secondarySystemBackground */
    --card:#ffffff;          /* systemBackground */
    --card-2:#ffffff;
    --ink:#1d1d1f;           /* label */
    --ink-2:rgba(60,60,67,.60);   /* secondaryLabel */
    --ink-3:rgba(60,60,67,.30);   /* tertiaryLabel */
    --line:rgba(60,60,67,.12);    /* separator */
    --fill:rgba(120,120,128,.12); /* systemFill */
    --fill-2:rgba(120,120,128,.18);
    --blue:#007aff; --green:#34c759; --red:#ff3b30;
    --orange:#ff9500; --purple:#af52de; --teal:#30b0c7; --gray:#8e8e93;
    --tint-blue:rgba(0,122,255,.12);
    --tint-red:rgba(255,59,48,.12);
    --radius:16px; --radius-sm:10px;
    --page-gutter:16px;          /* 页面左右留白：body / 顶栏 / 内容共用，响应式只改这里 */
    --bar-h:86px;                /* 顶栏展开态高度 = 占位块高度，响应式断点同步调整 */
    --shadow:0 1px 2px rgba(0,0,0,.04),0 6px 20px rgba(0,0,0,.04);
    --nav-glass:rgba(242,242,247,.78); /* 固定顶栏毛玻璃底色（与 --bg 同源） */
  }
  @media (prefers-color-scheme:dark){
    :root{
      color-scheme:dark;
      --bg:#000000; --card:#1c1c1e; --card-2:#2c2c2e;
      --ink:#ffffff;
      --ink-2:rgba(235,235,245,.60);
      --ink-3:rgba(235,235,245,.30);
      --line:rgba(84,84,88,.48);
      --fill:rgba(120,120,128,.20);
      --fill-2:rgba(120,120,128,.30);
      --blue:#0a84ff; --green:#30d158; --red:#ff453a;
      --orange:#ff9f0a; --purple:#bf5af2; --teal:#40c8e0; --gray:#8e8e93;
      --tint-blue:rgba(10,132,255,.18);
      --tint-red:rgba(255,69,58,.18);
      --shadow:none;
      --nav-glass:rgba(0,0,0,.72);
    }
  }
  /* 手动主题覆盖（优先级高于系统偏好） */
  body[data-theme="light"]{
    color-scheme:light;
    --bg:#f2f2f7; --card:#ffffff; --card-2:#ffffff;
    --ink:#1d1d1f; --ink-2:rgba(60,60,67,.60); --ink-3:rgba(60,60,67,.30);
    --line:rgba(60,60,67,.12); --fill:rgba(120,120,128,.12); --fill-2:rgba(120,120,128,.18);
    --blue:#007aff; --green:#34c759; --red:#ff3b30; --orange:#ff9500; --purple:#af52de; --teal:#30b0c7; --gray:#8e8e93;
    --tint-blue:rgba(0,122,255,.12); --tint-red:rgba(255,59,48,.12);
    --shadow:0 1px 2px rgba(0,0,0,.04),0 6px 20px rgba(0,0,0,.04);
    --nav-glass:rgba(242,242,247,.78);
  }
  body[data-theme="dark"]{
    color-scheme:dark;
    --bg:#000000; --card:#1c1c1e; --card-2:#2c2c2e;
    --ink:#ffffff; --ink-2:rgba(235,235,245,.60); --ink-3:rgba(235,235,245,.30);
    --line:rgba(84,84,88,.48); --fill:rgba(120,120,128,.20); --fill-2:rgba(120,120,128,.30);
    --blue:#0a84ff; --green:#30d158; --red:#ff453a; --orange:#ff9f0a; --purple:#bf5af2; --teal:#40c8e0; --gray:#8e8e93;
    --tint-blue:rgba(10,132,255,.18); --tint-red:rgba(255,69,58,.18);
    --shadow:none;
    --nav-glass:rgba(0,0,0,.72);
  }

  *{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
  html,body{margin:0;padding:0}
  body{
    background:var(--bg);color:var(--ink);
    font-family:-apple-system,BlinkMacSystemFont,"SF Pro Text","SF Pro SC","PingFang SC","Helvetica Neue","Microsoft YaHei",sans-serif;
    font-size:0.9375rem;line-height:1.47;
    padding:0 var(--page-gutter) calc(44px + env(safe-area-inset-bottom));
    -webkit-font-smoothing:antialiased;text-rendering:optimizeLegibility;
    transition:background .25s ease,color .25s ease;
  }
  .wrap{max-width:960px;margin:0 auto}

  /* ---- 顶部：iOS 大标题导航区 ----
     采用 fixed + 占位块：顶栏脱离文档流固定在视口顶部，收缩时只改自身、
     绝不挤压下方内容；占位块撑开与展开态等高的空间，避免内容被遮挡。
     （旧版用 sticky + 高度收缩，会挤压文档流造成抖动/遮挡，已弃用） */
  header{
    position:fixed;top:0;left:0;right:0;z-index:50;
    background:var(--bg);         /* 展开态不透明，避免透出下方内容 */
    transition:background .3s ease,box-shadow .3s ease;
  }
  /* 占位块：撑开与顶栏展开态等高的空间，保证内容从顶栏下方开始 */
  .topbar-spacer{height:var(--bar-h)}
  /* 顶栏内部容器：宽度 = 960 内容 + 左右 gutter，与下方 .wrap 内容严格对齐。
     关键：gutter 只作为 padding 出现一次。若既放 max-width:992 又在 padding 里重复算
     居中外扩，宽屏下内容会被二次右推，与卡片错位——这正是上一版的 bug。 */
  .nav-inner{
    max-width:calc(960px + 2 * var(--page-gutter));
    margin:0 auto;
    display:flex;align-items:center;gap:13px;
    padding:26px var(--page-gutter) 14px;
    transition:padding .3s cubic-bezier(.2,.8,.2,1);
  }
  /* 收缩态：滚动超过阈值时由 JS 加到 header 上，出现毛玻璃与分隔线 */
  header.compact{
    background:var(--nav-glass);
    -webkit-backdrop-filter:saturate(180%) blur(20px);
    backdrop-filter:saturate(180%) blur(20px);
    box-shadow:0 .5px 0 var(--line);
  }
  header.compact .nav-inner{padding:9px var(--page-gutter)}
  .logo{
    width:46px;height:46px;flex:none;border-radius:13px;
    background:linear-gradient(145deg,#3a3a3c,#1d1d1f);
    color:#fff;display:grid;place-items:center;
    font-size:1.1875rem;font-weight:700;letter-spacing:.5px;
    box-shadow:inset 0 1px 0 rgba(255,255,255,.18),0 2px 6px rgba(0,0,0,.16);
    transition:width .3s cubic-bezier(.2,.8,.2,1),height .3s cubic-bezier(.2,.8,.2,1),
               border-radius .3s,font-size .3s;
  }
  header.compact .logo{width:32px;height:32px;border-radius:9px;font-size:.875rem}
  .head-text{min-width:0}
  h1{font-size:1.75rem;line-height:1.15;margin:0;font-weight:700;letter-spacing:-.6px;
    transition:font-size .3s cubic-bezier(.2,.8,.2,1)}
  header.compact h1{font-size:1.0625rem}
  .sub{color:var(--ink-2);font-size:0.8125rem;margin-top:3px;
    overflow:hidden;text-overflow:ellipsis;white-space:nowrap;max-width:52vw;
    opacity:1;max-height:20px;
    transition:opacity .22s ease,max-height .3s ease,margin-top .3s ease}
  header.compact .sub{opacity:0;max-height:0;margin-top:0}
  .head-actions{margin-left:auto;display:flex;align-items:center;gap:8px;flex:none}
  .pill{
    display:inline-flex;align-items:center;gap:6px;
    font-size:0.75rem;font-weight:600;padding:6px 12px;border-radius:999px;
    background:var(--tint-blue);color:var(--blue);white-space:nowrap;
    transition:background .2s,color .2s;
  }
  .pill .dot{width:7px;height:7px;border-radius:50%;background:currentColor}
  .pill.off{background:var(--fill);color:var(--gray)}
  .icon-btn{
    width:44px;height:44px;flex:none;border:0;border-radius:50%;
    background:var(--fill);color:var(--ink-2);cursor:pointer;
    display:grid;place-items:center;font-size:1.0625rem;line-height:1;
    transition:background .15s,transform .15s;
  }
  .icon-btn:hover{background:var(--fill-2)}
  .icon-btn:active{transform:scale(.92)}

  /* ---- 连接栏：iOS 搜索框质感 ---- */
  .connectbar{
    display:flex;gap:8px;align-items:center;margin:2px 0 8px;
    background:var(--card);border:1px solid var(--line);
    border-radius:var(--radius-sm);padding:7px 8px 7px 13px;
    box-shadow:var(--shadow);
  }
  .connectbar .search-ico{color:var(--gray);font-size:0.9375rem;flex:none}
  .connectbar input{
    flex:1;min-width:0;border:0;background:transparent;
    font-size:0.875rem;color:var(--ink);outline:none;font-family:inherit;
  }
  .connectbar input::placeholder{color:var(--ink-3)}
  .connectbar button{flex:none;padding:8px 16px}

  /* ---- 分组标题（iOS Section Header） ---- */
  .section-title{
    font-size:0.75rem;font-weight:600;letter-spacing:.4px;
    color:var(--ink-3);text-transform:uppercase;
    margin:22px 6px 9px;
  }

  /* ---- 卡片网格（Inset Grouped） ---- */
  /* 同行卡片等高（grid 默认 stretch）：两列底部齐平，视觉整齐。
     内容少的卡片由 .card > :last-child 沉底吸收留白，不会堆在底部成一大块空白。 */
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:14px}
  .card{
    background:var(--card);border:1px solid var(--line);
    border-radius:var(--radius);padding:18px;box-shadow:var(--shadow);
    display:flex;flex-direction:column;      /* 让末尾元素可沉底 */
    transition:background .25s ease,border-color .25s ease;
  }
  /* 卡片最后一个直接子元素沉底：把等高产生的多余空间均匀吸收到内容与说明之间。
     用 !important 覆盖个别元素的内联 margin-top，保证沉底效果一致。 */
  .card > :last-child{margin-top:auto !important}
  .card h3{
    font-size:1rem;margin:0 0 15px;font-weight:600;letter-spacing:-.2px;
    display:flex;align-items:center;gap:9px;
  }
  .card h3 .ico{
    width:26px;height:26px;flex:none;border-radius:8px;
    display:grid;place-items:center;font-size:0.875rem;
    background:var(--fill);color:var(--ink);
  }
  .dot-live{width:8px;height:8px;border-radius:50%;background:var(--green);
    box-shadow:0 0 0 3px rgba(52,199,89,.16);display:inline-block;flex:none}
  .dot-live.off{background:var(--gray);box-shadow:none}

  /* ---- 统计格：label/value 层级清晰 ---- */
  .stats{display:grid;grid-template-columns:1fr 1fr;gap:8px}
  .stat{
    background:var(--fill);border-radius:var(--radius-sm);
    padding:10px 12px;min-width:0;
  }
  .stat .k{font-size:0.6875rem;color:var(--ink-2);letter-spacing:.2px;
    overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
  .stat .v{
    font-size:1.0625rem;font-weight:600;margin-top:3px;letter-spacing:-.2px;
    overflow:hidden;text-overflow:ellipsis;white-space:nowrap;
  }
  .stat .v.small{font-size:0.8125rem;font-weight:500}

  /* ---- 设置行（左右布局，iOS Settings 风格） ---- */
  .srow{
    display:flex;align-items:center;justify-content:space-between;gap:12px;
    padding:11px 0;border-top:1px solid var(--line);
  }
  .srow:first-of-type{border-top:0}
  .srow .slabel{font-size:0.875rem;color:var(--ink);min-width:0}
  .srow .svalue{font-size:0.8125rem;color:var(--ink-2);text-align:right;
    overflow:hidden;text-overflow:ellipsis;white-space:nowrap;max-width:60%}

  /* ---- 电量 / 进度条 ---- */
  .meter{height:8px;border-radius:5px;background:var(--fill);overflow:hidden}
  .meter > i{display:block;height:100%;border-radius:5px;
    background:var(--green);transition:width .35s cubic-bezier(.2,.8,.2,1)}
  .meter.low > i{background:var(--orange)}
  .meter.critical > i{background:var(--red)}
  .meter-head{display:flex;justify-content:space-between;align-items:baseline;margin-bottom:7px}
  .meter-head .pct{font-size:1.375rem;font-weight:700;letter-spacing:-.4px}

  /* ---- 控件 ---- */
  .row{display:flex;gap:8px;flex-wrap:wrap;margin-top:12px}
  button{
    border:0;border-radius:9px;padding:12px 16px;font-size:0.8125rem;font-weight:600;
    background:var(--fill);color:var(--ink);cursor:pointer;
    font-family:inherit;transition:background .15s,transform .12s,opacity .15s;
    -webkit-user-select:none;user-select:none;
  }
  button:hover{background:var(--fill-2)}
  button:active{transform:scale(.97)}
  button:disabled{opacity:.4;cursor:not-allowed;transform:none}
  button.primary{background:var(--blue);color:#fff}
  button.primary:hover{background:var(--blue);filter:brightness(1.06)}
  button.tinted{background:var(--tint-blue);color:var(--blue)}
  button.tinted:hover{background:var(--tint-blue);filter:brightness(1.08)}
  button.danger{background:var(--tint-red);color:var(--red)}
  button.wide{flex:1}
  /* 分段控件（iOS Segmented Control） */
  .seg{
    display:flex;gap:2px;background:var(--fill);
    border-radius:9px;padding:2px;
  }
  .seg button{
    flex:1;background:transparent;color:var(--ink-2);
    padding:11px 8px;font-size:0.75rem;font-weight:500;border-radius:7px;
  }
  .seg button:hover{background:transparent}
  .seg button.on{
    background:var(--card);color:var(--ink);font-weight:600;
    box-shadow:0 1px 3px rgba(0,0,0,.12);
  }
  /* 灯效按钮组 */
  .chips{display:flex;gap:7px;flex-wrap:wrap}
  .seg.chips{background:transparent;padding:0}
  .seg.chips button{flex:none;background:var(--fill);color:var(--ink-2);padding:11px 15px}
  .seg.chips button:hover{background:var(--fill-2)}
  .seg.chips button.on{background:var(--blue);color:#fff;box-shadow:none}

  label{font-size:0.75rem;color:var(--ink-2);display:flex;justify-content:space-between;
    margin:13px 0 6px;font-weight:500}
  label span{color:var(--ink);font-weight:600;font-variant-numeric:tabular-nums}
  input[type=range]{
    width:100%;height:4px;appearance:none;-webkit-appearance:none;
    background:var(--fill);border-radius:3px;outline:none;margin:6px 0;
  }
  input[type=range]::-webkit-slider-thumb{
    appearance:none;-webkit-appearance:none;width:20px;height:20px;border-radius:50%;
    background:#fff;box-shadow:0 1px 4px rgba(0,0,0,.25);cursor:pointer;
    border:.5px solid rgba(0,0,0,.04);
  }
  input[type=range]::-moz-range-thumb{
    width:20px;height:20px;border-radius:50%;background:#fff;
    box-shadow:0 1px 4px rgba(0,0,0,.25);border:0;cursor:pointer;
  }
  input[type=number],input[type=text],select,input[type=password]{
    width:100%;padding:9px 12px;border:1px solid var(--line);border-radius:9px;
    background:var(--card-2);font-size:0.875rem;font-family:inherit;color:var(--ink);
    outline:none;transition:border-color .15s,box-shadow .15s;
  }
  input[type=number]:focus,input[type=text]:focus,input[type=password]:focus{
    border-color:var(--blue);box-shadow:0 0 0 3px var(--tint-blue);
  }
  input[type=color]{
    width:100%;height:38px;border:1px solid var(--line);border-radius:9px;
    padding:3px;background:var(--card-2);cursor:pointer;
  }
  .hint{font-size:0.6875rem;color:var(--ink-2);margin-top:11px;line-height:1.55}
  .preview{
    width:100%;aspect-ratio:4/3;object-fit:cover;border-radius:11px;
    background:#000;margin-bottom:10px;display:block;
  }
  .preview.hidden{display:none}

  /* iOS 开关（垂直轴跟随等布尔项） */
  .switch{
    position:relative;display:inline-block;width:46px;height:28px;flex:none;margin:0;
  }
  .switch input{opacity:0;width:0;height:0;position:absolute}
  .switch::after{content:"";position:absolute;inset:-8px -3px;cursor:pointer}
  .switch i{
    position:absolute;inset:0;border-radius:14px;background:var(--fill-2);
    transition:background .2s ease;cursor:pointer;
  }
  .switch i::before{
    content:"";position:absolute;width:24px;height:24px;border-radius:50%;
    left:2px;top:2px;background:#fff;box-shadow:0 1px 3px rgba(0,0,0,.22);
    transition:transform .2s cubic-bezier(.2,.8,.2,1);
  }
  .switch input:checked + i{background:var(--green)}
  .switch input:checked + i::before{transform:translateX(18px)}

  /* ---- 追踪状态指示 ---- */
  .track-state{
    display:flex;align-items:center;gap:9px;padding:11px 13px;
    background:var(--fill);border-radius:var(--radius-sm);margin-bottom:4px;
  }
  .track-state .pulse{width:10px;height:10px;border-radius:50%;background:var(--gray);flex:none}
  .track-state.live .pulse{background:var(--green);animation:breathe 1.8s ease-in-out infinite}
  .track-state .txt{font-size:0.8125rem;color:var(--ink);font-weight:500}
  @keyframes breathe{0%,100%{opacity:1;transform:scale(1)}50%{opacity:.45;transform:scale(.82)}}
  @media (prefers-reduced-motion:reduce){
    *{transition:none!important;animation:none!important}
  }

  /* ---- Toast / 页脚 ---- */
  #toast{
    position:fixed;left:50%;bottom:calc(28px + env(safe-area-inset-bottom));
    transform:translateX(-50%) translateY(16px);
    background:rgba(28,28,30,.92);color:#fff;
    padding:11px 22px;border-radius:999px;font-size:0.8125rem;font-weight:500;
    opacity:0;pointer-events:none;transition:opacity .22s,transform .22s;
    z-index:99;backdrop-filter:saturate(180%) blur(20px);-webkit-backdrop-filter:saturate(180%) blur(20px);
    box-shadow:0 8px 30px rgba(0,0,0,.2);max-width:86vw;text-align:center;
  }
  #toast.show{opacity:1;transform:translateX(-50%) translateY(0)}
  .foot{text-align:center;color:var(--ink-3);font-size:0.6875rem;margin:28px 0 8px}

  /* ========== 响应式断点 ==========
     手机与桌面共用一套令牌，只在此处按宽度微调。
     留白统一走 --page-gutter，顶栏（margin/padding）自动跟随，无需单独覆盖。 */

  /* 平板 / 桌面宽屏：顶栏与卡片留白更舒展（统计格维持 2 列，因其在不同卡片有 2/4 项） */
  @media(min-width:900px){
    :root{--bar-h:94px}            /* 46 logo + 30 + 18 上下留白 */
    .nav-inner{padding-top:30px;padding-bottom:18px}
    header.compact .nav-inner{padding-top:11px;padding-bottom:11px}
    .card{padding:20px}
  }

  /* 手机（≤520px）：单列卡片，收紧留白与字号 */
  @media(max-width:520px){
    :root{--page-gutter:12px;--bar-h:80px}  /* 40 logo + 26 + 14 */
    h1{font-size:1.5rem}
    header.compact h1{font-size:1rem}
    .logo{width:40px;height:40px;border-radius:11px;font-size:1rem}
    header.compact .logo{width:30px;height:30px;border-radius:9px;font-size:.8125rem}
    .sub{max-width:44vw}
    .grid{grid-template-columns:1fr}
    .card{padding:16px}
    /* 连接栏在窄屏可折行：输入框独占一行，按钮不被挤压 */
    .connectbar{flex-wrap:wrap}
    .connectbar input{flex:1 1 100px}
    /* 设置行的值适当让宽度，避免长文本挤爆标签 */
    .srow .svalue{max-width:52%}
  }

  /* 超窄屏（≤380px，如 SE / 折叠屏外屏）：顶栏只留关键操作 */
  @media(max-width:380px){
    :root{--page-gutter:10px}
    .sub{display:none}             /* 隐藏副标题，避免与状态徽章抢宽度 */
    .pill{padding:5px 9px;font-size:.6875rem}  /* 连接状态徽章收紧 */
    .icon-btn{width:40px;height:40px}
    .nav-inner{gap:10px}
    .stats{gap:6px}
    .stat{padding:9px 10px}
    .seg button{padding:10px 4px}  /* 分段控件文字再收紧 */
  }
</style>
</head>
<body>
  <!-- ============ 顶部导航（滚动时收缩固定） ============ -->
  <header id="topbar">
    <div class="nav-inner">
      <div class="logo">M</div>
      <div class="head-text">
        <h1>550W 控制中枢</h1>
        <div class="sub" id="ipText">正在连接设备…</div>
      </div>
      <div class="head-actions">
        <span class="pill" id="connBadge"><span class="dot"></span><span id="connLabel">在线</span></span>
        <button class="icon-btn" id="themeBtn" title="切换外观" aria-label="切换外观">◐</button>
      </div>
    </div>
  </header>
  <!-- 占位块：与顶栏展开态等高，撑开文档流，防止 fixed 顶栏遮挡首屏内容 -->
  <div class="topbar-spacer" aria-hidden="true"></div>

<div class="wrap">
  <!-- 设备地址：真机上留空（同源零配置）；电脑/预览里填 IP 直连真机 -->
  <div class="connectbar">
    <span class="search-ico">⌕</span>
    <input type="text" id="devHost" placeholder="设备地址 · 本机留空，远程填 192.168.1.50:8080" autocomplete="off" spellcheck="false">
    <button class="primary" id="connectBtn">连接</button>
  </div>

  <!-- ============ 概览 ============ -->
  <h2 class="section-title">概览</h2>
  <div class="grid">
    <!-- 设备状态 -->
    <section class="card">
      <h3><span class="dot-live" id="stateDot"></span> 设备状态</h3>
      <div class="stats">
        <div class="stat"><div class="k">当前状态</div><div class="v" id="devState">—</div></div>
        <div class="stat"><div class="k">语音检测</div><div class="v" id="voice">—</div></div>
        <div class="stat"><div class="k">IP 地址</div><div class="v small" id="ip">—</div></div>
        <div class="stat"><div class="k">板型</div><div class="v small" id="board">—</div></div>
      </div>
      <div style="margin-top:16px">
        <div class="meter-head">
          <span style="font-size:0.75rem;color:var(--ink-2)">电池电量</span>
          <span class="pct" id="batPct">—</span>
        </div>
        <div class="meter" id="batMeter"><i id="batBar" style="width:0%"></i></div>
        <div class="hint" id="batMv" style="margin-top:7px">电压 —</div>
      </div>
    </section>

    <!-- 系统与版本 -->
    <section class="card">
      <h3><span class="ico">⌘</span> 系统与版本</h3>
      <div class="srow"><span class="slabel">固件版本</span><span class="svalue" id="fwVer">—</span></div>
      <div class="srow"><span class="slabel">硬件版本</span><span class="svalue" id="hwVer">—</span></div>
      <div class="srow"><span class="slabel">芯片</span><span class="svalue" id="chip">—</span></div>
      <div class="srow"><span class="slabel">SDK 版本</span><span class="svalue" id="idfVer">—</span></div>
      <div class="srow"><span class="slabel">Flash / PSRAM</span><span class="svalue" id="memInfo">—</span></div>
      <div class="srow"><span class="slabel">空闲内存</span><span class="svalue" id="heap">—</span></div>
      <div class="srow"><span class="slabel">WiFi 信号</span><span class="svalue" id="rssi">—</span></div>
      <div class="srow"><span class="slabel">运行时间</span><span class="svalue" id="uptime">—</span></div>
      <div class="hint" id="sysTip">核心 — · 修订 —</div>
    </section>
  </div>

  <!-- ============ 智能 ============ -->
  <h2 class="section-title">智能</h2>
  <div class="grid">
    <!-- 唤醒词 -->
    <section class="card">
      <h3><span class="ico">◉</span> 唤醒词</h3>
      <label for="wwPinyin">拼音（空格分隔）<span>MultiNet</span></label>
      <input type="text" id="wwPinyin" placeholder="mo si" autocomplete="off" spellcheck="false">
      <label for="wwDisplay">唤醒显示文本</label>
      <input type="text" id="wwDisplay" placeholder="MOSS" autocomplete="off" spellcheck="false">
      <label for="wwThreshold">灵敏度 <span id="wwThresholdVal">20</span></label>
      <input type="range" id="wwThreshold" min="1" max="99" step="1" value="20">
      <div class="row">
        <button class="primary wide" id="wwSave">保存并应用</button>
        <button class="wide" id="wwReset">恢复默认</button>
      </div>
      <div class="hint" id="wwTip">当前引擎：加载中…</div>
    </section>

    <!-- 人形追踪 -->
    <section class="card">
      <h3><span class="ico">◎</span> 人形追踪</h3>
      <div class="track-state" id="trackState">
        <span class="pulse"></span>
        <span class="txt" id="trackStateTxt">未开启</span>
      </div>
      <div class="hint" style="margin:8px 0 4px">本地检测行人，闭环 PID 以电机实际角度为反馈驱动云台。不联网，约 6fps。</div>
      <div class="row">
        <button class="primary wide" id="trackStart">开启追踪</button>
        <button class="wide" id="trackStop">关闭追踪</button>
      </div>
      <label for="trackKp">比例 Kp（1/s） <span id="trackKpVal">1.50</span></label>
      <input type="range" id="trackKp" min="0.1" max="5" step="0.05" value="1.5">
      <label for="trackKi">积分 Ki（1/s²） <span id="trackKiVal">0.15</span></label>
      <input type="range" id="trackKi" min="0" max="1" step="0.01" value="0.15">
      <label for="trackKd">微分 Kd（s） <span id="trackKdVal">0.12</span></label>
      <input type="range" id="trackKd" min="0" max="1" step="0.01" value="0.12">
      <div class="srow">
        <span class="slabel">垂直轴跟随</span>
        <label class="switch"><input type="checkbox" id="trackTilt" checked><i></i></label>
      </div>
      <label for="trackThr">检测置信度 <span id="trackThrVal">0.55</span></label>
      <input type="range" id="trackThr" min="10" max="90" step="1" value="55">
      <div class="row"><button class="tinted wide" id="trackApply">应用参数</button></div>
      <div class="hint" id="trackTip">状态：读取中…</div>
      <div class="hint" id="trackLoop">闭环：等待数据…</div>
    </section>
  </div>

  <!-- ============ 控制 ============ -->
  <h2 class="section-title">控制</h2>
  <div class="grid">
    <!-- 灯效 -->
    <section class="card">
      <h3><span class="ico">✳</span> 灯效</h3>
      <label>灯链</label>
      <div class="seg" id="ledChainBtns">
        <button data-t="main" class="on">主灯链（GPIO48 ×4）</button>
        <button data-t="sub">副灯链（GPIO7 ×2）</button>
      </div>
      <div class="hint" id="ledChainTip" style="margin:8px 0 0">副灯链：跟随主灯链</div>
      <div class="seg chips" id="effectBtns" style="margin-top:12px">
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
      <label for="ledColor">颜色</label>
      <input type="color" id="ledColor" value="#00ffff">
      <label for="ledBright">亮度 <span id="ledBrightVal">100%</span></label>
      <input type="range" id="ledBright" min="0" max="100" step="1" value="100">
      <label for="ledPeriod">周期 <span id="periodVal">1000 ms</span></label>
      <input type="range" id="ledPeriod" min="100" max="3000" step="100" value="1000">
      <label>天眼红灯 <span id="redVal">0</span></label>
      <div class="seg" id="redBtns">
        <button data-r="0" class="on">关闭</button>
        <button data-r="1">呼吸</button>
        <button data-r="2">常亮</button>
      </div>
      <div class="hint">「自动」跟随设备状态；手动灯效与天眼红灯优先。推流启动时红灯自动常亮，停止后渐灭。</div>
    </section>

    <!-- 云台 -->
    <section class="card">
      <h3><span class="ico">✥</span> 云台姿态</h3>
      <label>电机轴</label>
      <div class="seg" id="axisBtns">
        <button data-a="h" class="on">水平</button>
        <button data-a="v">垂直</button>
        <button data-a="b">双轴</button>
      </div>
      <div class="stats" style="margin-top:12px">
        <div class="stat"><div class="k">水平角度</div><div class="v" id="angH">—</div></div>
        <div class="stat"><div class="k">垂直角度</div><div class="v" id="angV">—</div></div>
      </div>
      <label for="motorAngle">旋转角度 <span id="angleVal">90°</span></label>
      <input type="range" id="motorAngle" min="1" max="360" step="1" value="90">
      <label>方向</label>
      <div class="seg" id="dirBtns">
        <button data-d="1" class="on">顺时针</button>
        <button data-d="-1">逆时针</button>
      </div>
      <label for="motorSpeed">转速 <span id="speedVal">5 RPM</span></label>
      <input type="range" id="motorSpeed" min="1" max="15" step="1" value="5">
      <div class="row">
        <button class="primary wide" id="rotateBtn">旋转</button>
        <button class="danger wide" id="stopBtn">停止</button>
      </div>
    </section>
  </div>

  <!-- ============ 视觉与系统 ============ -->
  <h2 class="section-title">视觉与系统</h2>
  <div class="grid">
    <!-- 时间校准 -->
    <section class="card">
      <h3><span class="ico">◷</span> 时间校准</h3>
      <div class="srow"><span class="slabel">设备本地时间</span><span class="svalue" id="timeNow">—</span></div>
      <div class="srow"><span class="slabel">对时状态</span><span class="svalue" id="timeState">读取中…</span></div>
      <label for="tzSelect">时区</label>
      <select id="tzSelect"></select>
      <label for="ntpServer">NTP 服务器</label>
      <input type="text" id="ntpServer" placeholder="ntp.aliyun.com" autocomplete="off" spellcheck="false">
      <div class="srow">
        <span class="slabel">联网自动校时</span>
        <label class="switch"><input type="checkbox" id="autoSync" checked><i></i></label>
      </div>
      <div class="row">
        <button class="primary wide" id="timeSave">保存并应用</button>
        <button class="tinted wide" id="timeSyncNow">立即校准</button>
      </div>
      <div class="hint" id="timeTip">联网后自动通过 SNTP 校时，每小时重同步；连上小智云端时也会用服务端时间校正一次。</div>
    </section>

    <!-- OLED 屏幕 -->
    <section class="card">
      <h3><span class="ico">▣</span> OLED 屏幕</h3>
      <label>显示方向</label>
      <div class="seg" id="orientSeg">
        <button data-o="0" class="on">正常</button>
        <button data-o="1">180° 翻转</button>
        <button data-o="2">左右镜像</button>
        <button data-o="3">上下镜像</button>
      </div>
      <label for="idleTimeout">无操作熄屏 <span id="idleTimeoutVal">30 秒</span></label>
      <input type="range" id="idleTimeout" min="0" max="300" step="15" value="30">
      <div class="row"><button class="tinted wide" id="displayApply">应用屏幕设置</button></div>
      <div class="hint" id="displayTip">128×64 SSD1306：方向修改立即生效并掉电保存；熄屏滑到 0 表示常亮。</div>
    </section>

    <!-- Home Assistant (MQTT) -->
    <section class="card">
      <h3><span class="ico">⇄</span> Home Assistant</h3>
      <div class="srow">
        <span class="slabel">启用 MQTT</span>
        <label class="switch"><input type="checkbox" id="mqttEnabled"><i></i></label>
      </div>
      <label for="mqttHost">Broker 地址</label>
      <input type="text" id="mqttHost" placeholder="192.168.1.10（不含 mqtt://）" autocomplete="off" spellcheck="false">
      <label for="mqttPort">端口</label>
      <input type="number" id="mqttPort" value="1883" min="1" max="65535">
      <label for="mqttUser">用户名（可选）</label>
      <input type="text" id="mqttUser" autocomplete="off" spellcheck="false">
      <label for="mqttPass">密码（留空保持不变）</label>
      <input type="password" id="mqttPass" placeholder="••••••" autocomplete="new-password">
      <label for="mqttPrefix">Discovery 前缀</label>
      <input type="text" id="mqttPrefix" value="homeassistant" autocomplete="off" spellcheck="false">
      <label for="mqttClient">Client ID（可选）</label>
      <input type="text" id="mqttClient" placeholder="自动生成 moss550w-xxxxxx" autocomplete="off" spellcheck="false">
      <div class="row"><button class="primary wide" id="mqttSave">保存并连接</button></div>
      <div class="hint" id="mqttStatus">状态：读取中…</div>
      <div class="hint" id="mqttTopic">主题前缀：—</div>
    </section>

    <section class="card">
      <h3><span class="ico">◉</span> 天眼</h3>
      <div class="row" style="margin-top:0">
        <button class="wide" id="skyBtn">开启天眼</button>
      </div>
      <img id="skyPreview" class="preview hidden" alt="天眼实时画面">
      <div class="row">
        <button class="tinted wide" id="openStreamBtn">直播页</button>
        <button class="tinted wide" id="snapshotBtn">快照</button>
      </div>
      <div class="hint" id="skyTip">推流地址：—</div>
      <div style="margin-top:16px;border-top:1px solid var(--line);padding-top:14px">
        <button class="danger wide" id="rebootBtn">重启设备</button>
        <div class="hint">重启会中断当前对话与推流。OTA 请使用 http://moss-ota.local。</div>
      </div>
    </section>
  </div>

  <div class="foot">MOSS 550W · 复刻调试后台　|　仅供学习交流</div>
</div>
<div id="toast"></div>

<script>
const $ = id => document.getElementById(id);
let effect='auto', axis='h', dir=1, red=0, ledTouched=0;
let ledTarget='main', ledState=null;
let miscLoaded=false, orient=0, timeTouched=0, mqttLoaded=false, displayInfo=null;

// ---- 外观主题：auto（跟随系统）/ light / dark，存 localStorage ----
const THEME_KEY = 'moss550w.theme';
function applyTheme(mode){
  if(mode==='auto') document.body.removeAttribute('data-theme');
  else document.body.setAttribute('data-theme',mode);
  localStorage.setItem(THEME_KEY,mode);
  $('themeBtn').textContent = mode==='dark' ? '☀' : (mode==='light' ? '☾' : '◐');
}
$('themeBtn').onclick=()=>{
  const cur=localStorage.getItem(THEME_KEY)||'auto';
  applyTheme(cur==='auto'?'light':cur==='light'?'dark':'auto');
};
applyTheme(localStorage.getItem(THEME_KEY)||'auto');

// ---- 固定顶栏：滚动超过 24px 收缩成紧凑条（iOS 大标题导航栏行为） ----
// passive 监听不阻塞滚动；只在状态变化时写 DOM，避免每帧重排。
(()=>{
  const bar = $('topbar');
  let compacted = false;
  const onScroll = () => {
    const should = (window.scrollY || document.documentElement.scrollTop) > 24;
    if(should !== compacted){ compacted = should; bar.classList.toggle('compact', should); }
  };
  window.addEventListener('scroll', onScroll, {passive:true});
  onScroll(); // 初始化：刷新时若已滚动也能正确显示
})();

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
  $('ipText').textContent = host ? ('已连接 '+host) : '正在连接设备…';
  poll();
}
$('connectBtn').onclick = () => applyHost($('devHost').value);
$('devHost').onkeydown = e => { if(e.key==='Enter') applyHost($('devHost').value); };

function toast(msg){
  const t=$('toast'); t.textContent=msg; t.classList.add('show');
  clearTimeout(toast.timer); toast.timer=setTimeout(()=>t.classList.remove('show'),1900);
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
  }catch(e){ toast('连接失败：请检查设备地址'); setConn(false); return null; }
}
function setConn(online){
  $('connBadge').classList.toggle('off',!online);
  $('connLabel').textContent = online?'在线':'离线';
}
function setSeg(groupId, attr, val){
  document.querySelectorAll('#'+groupId+' button').forEach(b=>{
    b.classList.toggle('on', b.getAttribute(attr)===String(val));
  });
}
const STATE_NAMES=['未知','启动中','配网中','空闲','连接中','聆听中','说话中','播报中','升级中','激活中','音频测试','严重错误'];

async function poll(){
  const s = await api('/api/status'); if(!s) return;
  setConn(true);
  if(!wwLoaded) loadWakeWord();
  if(!miscLoaded){ miscLoaded=true; loadDisplay(); loadMqtt(); loadTime(); }
  // 追踪/时间/MQTT 状态每 5 次轮询刷新一次（约 10 秒），避免频繁请求
  if((window.__pollCount=(window.__pollCount||0)+1)%5===0){ loadTrack(); loadTime(); loadMqtt(); }
  $('devState').textContent = STATE_NAMES[s.device_state] ?? ('状态 '+s.device_state);
  $('voice').textContent = s.voice_detected?'检测中':'无';
  $('ip').textContent = s.ip;
  if(!apiBase) $('ipText').textContent = s.ip+' · :8080';
  $('board').textContent = s.board;

  // 系统与版本
  const v=s.version||{}, sy=s.system||{};
  $('fwVer').textContent = v.firmware||'—';
  $('hwVer').textContent = v.hardware||'—';
  $('chip').textContent = sy.chip||'—';
  $('idfVer').textContent = v.idf||'—';
  $('memInfo').textContent = (sy.flash_mb?(sy.flash_mb+' MB'):'—')+' / '+
    (sy.psram?((sy.psram_free_kb??0)+' KB'):'无');
  $('heap').textContent = (sy.heap_free_kb??0)+' KB';
  $('uptime').textContent = sy.uptime||'—';
  $('rssi').textContent = sy.wifi_rssi ? (sy.wifi_rssi+' dBm') : '未连接';
  $('sysTip').textContent = '核心 '+sy.cores+' · 修订 '+sy.chip_revision+
    ' · 最小堆 '+(sy.heap_min_kb??0)+' KB';

  // 电量
  const b=s.battery||{}, lvl=b.level??0;
  $('batPct').textContent = lvl+'%'+(b.charging?' ⚡':'');
  $('batBar').style.width = lvl+'%';
  const meter=$('batMeter');
  meter.classList.toggle('low', lvl<=30 && lvl>15);
  meter.classList.toggle('critical', lvl<=15);
  $('batMv').textContent = '电压 '+(b.mv??0)+' mV';

  // 云台角度
  const m=s.motor||{};
  $('angH').textContent=(m.horizontal??0).toFixed(1)+'°';
  $('angV').textContent=(m.vertical??0).toFixed(1)+'°';

  // 天眼
  if(s.skyeye!==undefined){
    const running=!!s.skyeye, preview=$('skyPreview');
    $('skyBtn').textContent=running?'关闭天眼':'开启天眼';
    $('skyBtn').classList.toggle('tinted',running);
    $('skyBtn').classList.toggle('primary',!running);
    const streamUrl=s.skyeye_url||('http://'+s.ip+'/stream');
    const viewerUrl=streamUrl.replace(/\/stream$/,'/');
    const snapshotUrl=streamUrl.replace(/\/stream$/,'/snapshot');
    $('skyTip').textContent=(running?'推流中：':'推流地址：')+streamUrl+' · 客户端 '+(s.skyeye_clients??0);
    preview.classList.toggle('hidden',!running);
    if(running && preview.src!==streamUrl) preview.src=streamUrl;
    if(!running && preview.hasAttribute('src')) preview.removeAttribute('src');
    $('openStreamBtn').disabled=!running;
    $('snapshotBtn').disabled=!running;
    $('openStreamBtn').onclick=()=>window.open(viewerUrl,'_blank','noopener');
    $('snapshotBtn').onclick=()=>window.open(snapshotUrl,'_blank','noopener');
  }

  // 灯效（支持主/副灯链分别查看与设置）
  const l=s.led||{};
  ledState=l;
  red=l.red_breath_level??0; setSeg('redBtns','data-r',red); $('redVal').textContent=red;
  renderLed(l);
  $('ledChainTip').textContent = l.sub_override
    ? ('副灯链：独立控制（'+(l.sub_effect||'solid')+'）')
    : '副灯链：跟随主灯链';
}

// 按当前选中的灯链（主/副）把状态渲染到控件
function renderLed(l){
  if(!l) return;
  const isSub = ledTarget==='sub';
  let le, lc, lp, lb;
  if(isSub){
    le = l.sub_override ? (l.sub_effect||'solid') : 'auto';
    lc = l.sub_override ? (l.sub_color||'#00ffff') : '#00ffff';
    lp = l.sub_override ? (l.sub_period_ms||1000) : 1000;
    lb = l.sub_brightness ?? l.brightness ?? 255;
  }else{
    le = l.effect||'auto';
    lc = l.color||'#00ffff';
    lp = l.period_ms||1000;
    lb = l.brightness ?? 255;
  }
  const list=['auto','off','solid','blink','breath','rainbow','chase','knightrider','pulse'];
  if(list.includes(le)){ effect=le; setSeg('effectBtns','data-e',effect); }
  if(Date.now()-ledTouched>4000){
    $('ledColor').value = lc;
    const pv=Math.min(3000,Math.max(100,+lp));
    $('ledPeriod').value=pv; $('periodVal').textContent=pv+' ms';
    const bp=Math.round(lb*100/255);
    $('ledBright').value=bp; $('ledBrightVal').textContent=bp+'%';
  }
}

// ---- 灯效 ----
function applyLedEffect(){
  if(effect==='off'||effect==='auto') return;
  api('/api/led',{target:ledTarget,effect,color:$('ledColor').value,period:+$('ledPeriod').value});
}
$('ledChainBtns').onclick=e=>{
  const b=e.target.closest('button'); if(!b)return;
  ledTarget=b.dataset.t; ledTouched=0;
  setSeg('ledChainBtns','data-t',ledTarget);
  renderLed(ledState);
};
$('effectBtns').onclick=e=>{
  const b=e.target.closest('button'); if(!b)return;
  effect=b.dataset.e; ledTouched=Date.now(); setSeg('effectBtns','data-e',effect);
  api('/api/led',{target:ledTarget,effect,color:$('ledColor').value,period:+$('ledPeriod').value})
    ?.then(j=>j&&toast(effect==='auto'
      ? (ledTarget==='sub'?'副灯链已恢复跟随主灯链':'已恢复自动灯效')
      : (ledTarget==='sub'?'副灯链灯效已切换':'灯效已切换')));
};
$('ledPeriod').oninput=e=>{ ledTouched=Date.now(); $('periodVal').textContent=e.target.value+' ms'; };
$('ledPeriod').onchange=()=>applyLedEffect();
$('ledColor').onchange=()=>{ ledTouched=Date.now(); applyLedEffect(); };
$('ledBright').oninput=e=>{ ledTouched=Date.now(); $('ledBrightVal').textContent=e.target.value+'%'; };
$('ledBright').onchange=()=>{
  ledTouched=Date.now();
  const b=Math.round(+$('ledBright').value*2.55);
  api('/api/led',{target:ledTarget,brightness:b})?.then(j=>j&&toast('亮度已调整'));
};
$('redBtns').onclick=e=>{
  const b=e.target.closest('button'); if(!b)return;
  red=+b.dataset.r; setSeg('redBtns','data-r',red); $('redVal').textContent=red;
  api('/api/led/red',{level:red})?.then(j=>j&&toast('红灯等级 '+red));
};

// ---- 云台 ----
$('axisBtns').onclick=e=>{const b=e.target.closest('button');if(!b)return;axis=b.dataset.a;setSeg('axisBtns','data-a',axis);};
$('dirBtns').onclick=e=>{const b=e.target.closest('button');if(!b)return;dir=+b.dataset.d;setSeg('dirBtns','data-d',dir);};
$('motorAngle').oninput=e=>$('angleVal').textContent=e.target.value+'°';
$('motorSpeed').oninput=e=>$('speedVal').textContent=e.target.value+' RPM';
$('rotateBtn').onclick=()=>api('/api/motor',{axis,angle:+$('motorAngle').value,direction:dir,speed:+$('motorSpeed').value})
  ?.then(j=>j&&toast('电机转动中'));
$('stopBtn').onclick=()=>api('/api/motor/stop',{axis})?.then(j=>j&&toast('已停止'));

// ---- 天眼 / 重启 ----
$('skyBtn').onclick=()=>{
  const start=$('skyBtn').textContent==='开启天眼';
  api('/api/skyeye',{start})?.then(j=>j&&toast(start?'天眼已开启':'天眼已关闭'));
};
$('rebootBtn').onclick=()=>{
  if(!confirm('确定重启设备？当前对话与推流会中断。'))return;
  api('/api/reboot',{})?.then(j=>j&&toast('正在重启…'));
};

// ---- 唤醒词 ----
let wwLoaded=false;
async function loadWakeWord(){
  const w = await api('/api/wakeword'); if(!w) return;
  $('wwPinyin').value=w.pinyin||'';
  $('wwDisplay').value=w.display||'';
  $('wwThreshold').value=w.threshold||20;
  $('wwThresholdVal').textContent=w.threshold||20;
  const engine = w.engine==='multinet'?'MultiNet 自定义':'WakeNet 固定（不可运行时改词）';
  const chg = w.runtime_changeable?'可实时修改':'需切换 MultiNet 引擎并重新编译';
  $('wwTip').textContent='当前引擎：'+engine+' · '+chg+(w.applied?' · 已应用':'');
  wwLoaded=true;
}
$('wwThreshold').oninput=e=>$('wwThresholdVal').textContent=e.target.value;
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
  const kp = (t.kp_x100??150)/100;
  $('trackKp').value = kp; $('trackKpVal').textContent = kp.toFixed(2);
  const ki = (t.ki_x100??15)/100;
  $('trackKi').value = ki; $('trackKiVal').textContent = ki.toFixed(2);
  const kd = (t.kd_x100??12)/100;
  $('trackKd').value = kd; $('trackKdVal').textContent = kd.toFixed(2);
  $('trackTilt').checked = t.tilt_enabled !== false;
  const thr = t.threshold_x100 ?? (t.threshold ? Math.round(t.threshold*100) : 55);
  $('trackThr').value = thr; $('trackThrVal').textContent = (thr/100).toFixed(2);
  const live = !!t.running;
  $('trackState').classList.toggle('live',live);
  let state = '未开启';
  if(live) state = t.has_target ? ('锁定目标 #'+t.track_id) : '搜索中';
  $('trackStateTxt').textContent = state;
  $('trackTip').textContent = '实测 '+(t.fps??0)+'fps · 已处理 '+(t.frames??0)+' 帧';
  const f = v => (v??0).toFixed(1);
  $('trackLoop').textContent = '闭环 角度 H '+f(t.angle_h)+'° / V '+f(t.angle_v)
    +'° · 误差 '+f(t.err_h)+'° / '+f(t.err_v)+'° · 速度 '+(t.rate_h??0).toFixed(0)
    +'°/s'+(t.saturated?' · 限幅中':'');
}
$('trackKp').oninput=e=>$('trackKpVal').textContent=(+e.target.value).toFixed(2);
$('trackKi').oninput=e=>$('trackKiVal').textContent=(+e.target.value).toFixed(2);
$('trackKd').oninput=e=>$('trackKdVal').textContent=(+e.target.value).toFixed(2);
$('trackThr').oninput=e=>$('trackThrVal').textContent=(+e.target.value/100).toFixed(2);
$('trackStart').onclick=()=>{
  api('/api/track',{start:true})?.then(j=>{ if(j){ toast('追踪已开启'); loadTrack(); } });
};
$('trackStop').onclick=()=>{
  api('/api/track',{start:false})?.then(j=>{ if(j){ toast('追踪已关闭'); loadTrack(); } });
};
$('trackApply').onclick=()=>{
  api('/api/track',{
    kp_x100:Math.round(+$('trackKp').value*100),
    ki_x100:Math.round(+$('trackKi').value*100),
    kd_x100:Math.round(+$('trackKd').value*100),
    threshold_x100:+$('trackThr').value,
    tilt:$('trackTilt').checked?1:0
  })?.then(j=>{ if(j){ toast('参数已应用'); loadTrack(); } });
};

// ---- 时间校准 ----
const TZ_OPTIONS = [
  [-720,'UTC-12:00'],[-660,'UTC-11:00'],[-600,'UTC-10:00'],[-540,'UTC-09:00'],
  [-480,'UTC-08:00 洛杉矶'],[-420,'UTC-07:00'],[-360,'UTC-06:00'],[-300,'UTC-05:00 纽约'],
  [-240,'UTC-04:00'],[-210,'UTC-03:30'],[-180,'UTC-03:00'],[-120,'UTC-02:00'],
  [-60,'UTC-01:00'],[0,'UTC±00:00 伦敦'],[60,'UTC+01:00'],[120,'UTC+02:00'],
  [180,'UTC+03:00'],[210,'UTC+03:30'],[240,'UTC+04:00'],[270,'UTC+04:30'],
  [300,'UTC+05:00'],[330,'UTC+05:30 新德里'],[345,'UTC+05:45'],[360,'UTC+06:00'],
  [390,'UTC+06:30'],[420,'UTC+07:00 曼谷'],[480,'UTC+08:00 北京 / 上海'],[540,'UTC+09:00 东京'],
  [570,'UTC+09:30'],[600,'UTC+10:00'],[630,'UTC+10:30'],[660,'UTC+11:00'],
  [720,'UTC+12:00'],[780,'UTC+13:00'],[840,'UTC+14:00']
];
function tzLabel(min){
  const sign = min>=0?'+':'-', a=Math.abs(min);
  return 'UTC'+sign+String(Math.floor(a/60)).padStart(2,'0')+':'+String(a%60).padStart(2,'0');
}
function buildTzOptions(current){
  const sel=$('tzSelect'); sel.innerHTML='';
  const add=(v,label)=>{ const o=document.createElement('option'); o.value=String(v); o.textContent=label; sel.appendChild(o); };
  TZ_OPTIONS.forEach(([v,l])=>add(v,l));
  if(!TZ_OPTIONS.some(x=>x[0]===current)) add(current, tzLabel(current));
  sel.dataset.built='1';
}
async function loadTime(){
  const t = await api('/api/time'); if(!t) return;
  if(!$('tzSelect').dataset.built) buildTzOptions(t.tz_offset_min);
  $('timeNow').textContent = t.local_time && t.local_time!=='--' ? t.local_time : '未校准';
  $('timeState').textContent = t.synced ? '已对时' : '未对时（等待联网 / 点击立即校准）';
  const editing = ['tzSelect','ntpServer','autoSync'].some(id=>document.activeElement===$(id));
  if(!editing && Date.now()-timeTouched>6000){
    $('tzSelect').value=String(t.tz_offset_min);
    $('ntpServer').value=t.ntp_server||'';
    $('autoSync').checked = t.auto_sync!==false;
  }
}
['tzSelect','ntpServer','autoSync'].forEach(id=>{
  $(id).addEventListener('focus',()=>timeTouched=Date.now());
  $(id).addEventListener('change',()=>timeTouched=Date.now());
});
$('timeSave').onclick=()=>{
  timeTouched=0;
  api('/api/time',{
    tz_offset_min:+$('tzSelect').value,
    ntp_server:$('ntpServer').value.trim(),
    auto_sync:$('autoSync').checked
  })?.then(j=>{ if(j){ toast(j.message||'已保存'); loadTime(); } });
};
$('timeSyncNow').onclick=()=>{
  api('/api/time',{sync_now:true})?.then(j=>{
    if(j){ toast('已请求立即校准…'); setTimeout(loadTime,2200); }
  });
};

// ---- OLED 屏幕方向 / 熄屏 ----
async function loadDisplay(){
  const d = await api('/api/display'); if(!d) return;
  displayInfo=d;
  orient = d.orientation ?? 0;
  setSeg('orientSeg','data-o',orient);
  const sec = d.idle_timeout_sec ?? 30;
  $('idleTimeout').value = Math.min(300, sec);
  $('idleTimeoutVal').textContent = sec===0 ? '常亮' : (sec>=300 ? '300 秒+' : sec+' 秒');
  if(!d.oled) $('displayTip').textContent='未检测到 OLED（或初始化失败），方向/熄屏设置不可用。';
}
function postDisplay(){
  api('/api/display',{orientation:orient, idle_timeout_sec:+$('idleTimeout').value})
    ?.then(j=>{ if(j){ toast('屏幕设置已应用'); loadDisplay(); } });
}
$('orientSeg').onclick=e=>{
  const b=e.target.closest('button'); if(!b)return;
  orient=+b.dataset.o; setSeg('orientSeg','data-o',orient); postDisplay();
};
$('idleTimeout').oninput=e=>{
  const v=+e.target.value;
  $('idleTimeoutVal').textContent = v===0 ? '常亮' : (v>=300 ? '300 秒+' : v+' 秒');
};
$('displayApply').onclick=postDisplay;

// ---- Home Assistant / MQTT ----
async function loadMqtt(){
  const m = await api('/api/mqtt'); if(!m) return;
  if(!mqttLoaded){
    $('mqttEnabled').checked = !!m.enabled;
    $('mqttHost').value = m.host||'';
    $('mqttPort').value = m.port||1883;
    $('mqttUser').value = m.username||'';
    $('mqttPrefix').value = m.discovery_prefix||'homeassistant';
    $('mqttClient').value = m.client_id||'';
    mqttLoaded = true;
  }
  const stMap = {disabled:'已禁用', connecting:'连接中…', connected:'已连接', error:'错误'};
  let st = stMap[m.status] || m.status || '—';
  if(m.status==='error' && m.last_error) st += '：'+m.last_error;
  if(m.connected) st = '已连接';
  $('mqttStatus').textContent = '状态：'+st + (m.password_set?' · 已设置密码':'');
  $('mqttTopic').textContent = '主题前缀：'+(m.base_topic||'—')+' · 实体 '+(m.entities??'—')+
    ' 个 · ClientID '+(m.resolved_client_id||'—');
}
$('mqttSave').onclick=()=>{
  const body = {
    enabled:$('mqttEnabled').checked,
    host:$('mqttHost').value.trim(),
    port:parseInt($('mqttPort').value,10)||1883,
    username:$('mqttUser').value.trim(),
    discovery_prefix:$('mqttPrefix').value.trim()||'homeassistant',
    client_id:$('mqttClient').value.trim()
  };
  if($('mqttPass').value) body.password = $('mqttPass').value;
  api('/api/mqtt',body)?.then(j=>{
    if(j){ toast('MQTT 配置已应用'); $('mqttPass').value=''; mqttLoaded=false; loadMqtt(); }
  });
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
