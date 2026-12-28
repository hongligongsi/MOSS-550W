// 本文件由 tools/gen_admin_page.py 自动生成，请勿手改
#include "admin_page.h"

const char ADMIN_PAGE_HTML[] = R"MOSS_HTML(
<!--
  MOSS 550W 设备端后台管理界面（源文件）
  由 tools/gen_admin_page.py 转成 admin_page.h / admin_page.cc 编进固件。
  可直接在浏览器打开预览；修改后必须重新运行生成脚本再编译，否则固件里的页面不会更新。
  设计：MOSS 550W 科幻 HUD 风（呼应流浪地球量子计算机视觉）——
        深空黑底 + 天眼红主色（MOSS 之眼/危险操作）+ 荧光青辅色（数据/交互），
        等宽数据字体、卡面四角括号、细网格与扫描线氛围层；
        页首 MOSS 之眼随设备状态变化（空闲慢转 / 对话快转 / 天眼常亮红光 / 离线熄灭）。
  REST 接口约定见 wiki/REST-API.md；本页所有 DOM id 保持稳定，供内联脚本绑定。
-->
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<meta name="color-scheme" content="dark light">
<title>MOSS 550W · 控制中枢</title>
<style>
  /* ============================================================
     设计令牌（MOSS 550W HUD）
     只有一套深色：暗环境是 MOSS 的身份。红 = 识别色 + 危险 + 天眼；
     青 = 数据与可交互。正文白蓝灰，等宽字体承载一切数值。
     ============================================================ */
  :root{
    color-scheme:dark;
    --bg:#04070d;               /* 深空黑 */
    --card:#0a111b;             /* 卡面（蓝黑） */
    --card-2:#0c1522;
    --ink:#d9e6f2;              /* 主文本 */
    --ink-2:#7f93a8;            /* 次文本 */
    --ink-3:#43566a;            /* 弱文本 */
    --line:rgba(0,229,255,.15); /* 青色描边（低强度） */
    --line-2:rgba(0,229,255,.34);
    --fill:rgba(0,229,255,.07);
    --fill-2:rgba(0,229,255,.13);
    --red:#ff3b3b; --red-deep:#8f1414;
    --cyan:#00e5ff; --green:#2ee6a8; --amber:#ffb020; --gray:#5b6c7e;
    --tint-red:rgba(255,59,59,.12);
    --radius:4px;               /* HUD 几乎直角，仅微圆防锯齿 */
    --page-gutter:16px;
    --bar-h:96px;               /* 顶栏展开态高度 = 占位块高度 */
    --mono:ui-monospace,"SF Mono","Cascadia Mono","JetBrains Mono",Consolas,"Courier New",monospace;
    --sans:-apple-system,BlinkMacSystemFont,"SF Pro SC","PingFang SC","Helvetica Neue","Microsoft YaHei",sans-serif;
  }
  *{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
  html,body{margin:0;padding:0}
  /* clip 不创建滚动容器，仅兜住装饰性绝对定位层造成的横向溢出 */
  html{overflow-x:clip}
  body{
    background:
      radial-gradient(1100px 500px at 78% -10%, rgba(255,59,59,.06), transparent 62%),
      radial-gradient(900px 480px at 12% 8%, rgba(0,229,255,.05), transparent 60%),
      var(--bg);
    color:var(--ink);
    font-family:var(--sans);
    font-size:0.9375rem;line-height:1.47;
    padding:0 var(--page-gutter) calc(44px + env(safe-area-inset-bottom));
    -webkit-font-smoothing:antialiased;text-rendering:optimizeLegibility;
    min-height:100vh;
  }
  /* 氛围层 1：细网格（随视口固定，滚动时页面在网格上移动） */
  body::before{
    content:"";position:fixed;inset:0;z-index:-2;pointer-events:none;
    background:
      repeating-linear-gradient(0deg, rgba(0,229,255,.018) 0 1px, transparent 1px 52px),
      repeating-linear-gradient(90deg, rgba(0,229,255,.018) 0 1px, transparent 1px 52px);
    -webkit-mask:linear-gradient(180deg,#000 0%,rgba(0,0,0,.5) 45%,rgba(0,0,0,.25) 100%);
    mask:linear-gradient(180deg,#000 0%,rgba(0,0,0,.5) 45%,rgba(0,0,0,.25) 100%);
  }
  /* 氛围层 2：CRT 扫描线（极淡，不干扰阅读） */
  body::after{
    content:"";position:fixed;inset:0;z-index:98;pointer-events:none;
    background:repeating-linear-gradient(0deg, rgba(255,255,255,.006) 0 1px, transparent 1px 4px);
  }
  /* 日间主题：沿用 MOSS 青色识别色，提升浅底下的文字与边界对比度。 */
  body.light{
    color-scheme:light;
    --bg:#eaf1f6;--card:#f8fbfd;--card-2:#edf4f8;
    --ink:#152533;--ink-2:#536a7d;--ink-3:#708496;
    --line:rgba(0,104,126,.17);--line-2:rgba(0,130,153,.42);
    --fill:rgba(0,159,183,.08);--fill-2:rgba(0,159,183,.14);
    --cyan:#007f96;--green:#07845f;--amber:#9b6500;--gray:#788894;
  }
  body.light{background:radial-gradient(1000px 440px at 80% -10%,rgba(255,59,59,.07),transparent 62%),radial-gradient(900px 480px at 12% 8%,rgba(0,150,180,.10),transparent 60%),var(--bg)}
  body.light::before{opacity:.34}
  body.light::after{opacity:.12}
  body.light header{background:rgba(242,248,251,.88)}
  body.light header.compact{background:rgba(242,248,251,.76)}
  body.light .card{box-shadow:0 8px 24px rgba(26,57,77,.10)}
  body.light .connectbar,body.light .stat,body.light .seg,
  body.light input:not([type="range"]):not([type="checkbox"]),body.light select,
  body.light .section-nav button{background-color:rgba(255,255,255,.72);color:var(--ink)}
  body.light .power-readout .pv{color:#00758a}
  body.light #toast{background:rgba(248,252,254,.94);color:#006d83}
  .wrap{max-width:960px;margin:0 auto}

  /* ---- 顶部导航：MOSS 之眼 + 大标题，滚动收缩 ---- */
  header{
    position:fixed;top:0;left:0;right:0;z-index:50;
    background:rgba(4,7,13,.92);
    transition:background .3s ease,box-shadow .3s ease;
  }
  .topbar-spacer{height:var(--bar-h)}
  .nav-inner{
    max-width:calc(960px + 2 * var(--page-gutter));
    margin:0 auto;
    display:flex;align-items:center;gap:14px;
    padding:22px var(--page-gutter) 16px;
    transition:padding .3s cubic-bezier(.2,.8,.2,1);
  }
  header.compact{
    background:rgba(4,7,13,.86);
    -webkit-backdrop-filter:blur(14px);backdrop-filter:blur(14px);
    box-shadow:0 1px 0 var(--line);
  }
  header.compact .nav-inner{padding:9px var(--page-gutter)}

  /* ---- MOSS 之眼：页首身份元素，状态由 JS 切换 ----
     空闲 idle=慢转暗红 · busy=快转（聆听/说话/播报） ·
     sky=天眼推流常亮强红光 · off=离线熄灭 */
  .eye{
    position:relative;width:52px;height:52px;flex:none;border-radius:50%;
    background:radial-gradient(circle at 38% 34%, #ff7a66 0%, #e02222 40%, #550b0b 76%, #170303 100%);
    box-shadow:0 0 18px rgba(255,45,45,.42), inset 0 0 12px rgba(0,0,0,.6);
    transition:box-shadow .4s ease,width .3s cubic-bezier(.2,.8,.2,1),height .3s cubic-bezier(.2,.8,.2,1);
  }
  .eye::before{  /* 环绕扫描弧 */
    content:"";position:absolute;inset:-6px;border-radius:50%;
    background:conic-gradient(from 0deg, transparent 0 296deg, rgba(255,80,80,.9) 332deg, transparent 360deg);
    -webkit-mask:radial-gradient(farthest-side,transparent calc(100% - 2.5px),#000 calc(100% - 2.5px));
    mask:radial-gradient(farthest-side,transparent calc(100% - 2.5px),#000 calc(100% - 2.5px));
    animation:eyespin 3.4s linear infinite;
  }
  .eye::after{  /* 瞳孔高光 */
    content:"";position:absolute;top:16%;left:22%;width:24%;height:15%;border-radius:50%;
    background:rgba(255,240,235,.6);filter:blur(1px);transform:rotate(-20deg);
  }
  .eye.busy::before{animation-duration:.85s}
  .eye.sky{
    box-shadow:0 0 30px rgba(255,45,45,.9), 0 0 70px rgba(255,45,45,.35), inset 0 0 10px rgba(0,0,0,.45);
    animation:eyepulse 1.6s ease-in-out infinite;
  }
  .eye.sky::before{animation-duration:.5s}
  .eye.off{filter:grayscale(.85) brightness(.45);animation:none}
  .eye.off::before{animation-play-state:paused}
  @keyframes eyespin{to{transform:rotate(360deg)}}
  @keyframes eyepulse{0%,100%{transform:scale(1)}50%{transform:scale(1.05)}}
  header.compact .eye{width:34px;height:34px}

  .head-text{min-width:0}
  h1{
    font-family:var(--mono);font-size:1.55rem;line-height:1.12;margin:0;font-weight:700;
    letter-spacing:1px;white-space:nowrap;
    text-shadow:0 0 18px rgba(255,59,59,.35);
    transition:font-size .3s cubic-bezier(.2,.8,.2,1);
  }
  h1 em{font-style:normal;color:var(--red)}
  h1 .h1-cn{font-family:var(--sans);font-size:.85rem;font-weight:600;color:var(--ink-2);
    letter-spacing:4px;margin-left:10px;vertical-align:2px}
  header.compact h1{font-size:1.02rem}
  header.compact h1 .h1-cn{display:none}
  .sub{font-family:var(--mono);color:var(--ink-2);font-size:.72rem;margin-top:4px;
    letter-spacing:.4px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;max-width:52vw;
    opacity:1;max-height:20px;
    transition:opacity .22s ease,max-height .3s ease,margin-top .3s ease}
  header.compact .sub{opacity:0;max-height:0;margin-top:0}

  .head-actions{margin-left:auto;display:flex;align-items:center;gap:8px;flex:none}
  .pill{
    display:inline-flex;align-items:center;gap:6px;
    font-family:var(--mono);font-size:.7rem;font-weight:600;padding:6px 11px;
    border:1px solid var(--line-2);border-radius:2px;color:var(--cyan);
    background:rgba(0,229,255,.06);white-space:nowrap;letter-spacing:1px;
  }
  .pill .dot{width:7px;height:7px;border-radius:50%;background:currentColor;
    box-shadow:0 0 8px currentColor}
  .pill.off{border-color:rgba(120,130,140,.3);color:var(--gray);background:transparent}
  .icon-btn{
    width:42px;height:42px;flex:none;border:1px solid var(--line);border-radius:2px;
    background:var(--fill);color:var(--ink-2);cursor:pointer;
    display:grid;place-items:center;font-size:1rem;line-height:1;
    transition:background .15s,color .15s,transform .15s;
  }
  .icon-btn:hover{background:var(--fill-2);color:var(--cyan)}
  .icon-btn:active{transform:scale(.92)}
  #dimBtn{
    position:relative;overflow:hidden;width:46px;height:42px;border-radius:14px;
    color:var(--ink);border:1px solid rgba(255,255,255,.28);
    background:linear-gradient(145deg,rgba(255,255,255,.24),rgba(255,255,255,.06));
    -webkit-backdrop-filter:blur(18px) saturate(1.5);backdrop-filter:blur(18px) saturate(1.5);
    box-shadow:inset 0 1px 0 rgba(255,255,255,.3),0 5px 16px rgba(0,0,0,.20);
  }
  #dimBtn::before{content:"";position:absolute;inset:1px 1px 52%;border-radius:12px 12px 45% 45%;
    background:linear-gradient(180deg,rgba(255,255,255,.34),rgba(255,255,255,0));pointer-events:none}
  #dimBtn span{position:relative;z-index:1;font-size:1.1rem}
  body.light #dimBtn{border-color:rgba(0,100,130,.22);color:#174257;
    background:linear-gradient(145deg,rgba(255,255,255,.82),rgba(222,242,248,.40));
    box-shadow:inset 0 1px 0 rgba(255,255,255,.85),0 5px 16px rgba(38,91,112,.18)}

  /* ---- 连接栏：终端输入行 ---- */
  .connectbar{
    display:flex;gap:8px;align-items:center;margin:2px 0 8px;
    background:rgba(6,11,18,.9);border:1px solid var(--line);
    border-radius:var(--radius);padding:7px 8px 7px 12px;
    box-shadow:inset 0 0 24px rgba(0,0,0,.45);
  }
  .connectbar .search-ico{font-family:var(--mono);color:var(--cyan);font-size:.9rem;flex:none}
  .connectbar input{
    flex:1;min-width:0;border:0;background:transparent;
    font-family:var(--mono);font-size:.8rem;color:var(--ink);outline:none;
    letter-spacing:.4px;
  }
  .connectbar input::placeholder{color:var(--ink-3)}
  .connectbar button{flex:none;padding:8px 16px}

  /* ---- 分组标题：终端编号式 ---- */
  .section-title{
    display:flex;align-items:center;gap:10px;
    font-family:var(--mono);font-size:.7rem;font-weight:600;
    color:var(--cyan);letter-spacing:2.5px;
    margin:26px 2px 10px;user-select:none;
  }
  .section-title .no{color:var(--ink-3)}
  .section-title .cn{color:var(--ink-2);letter-spacing:5px}
  .section-title::after{
    content:"";flex:1;height:1px;
    background:linear-gradient(90deg,var(--line-2),transparent 70%);
  }
  .section-title{scroll-margin-top:100px}
  .view-hidden{display:none!important}
  .view-stage{display:grid;align-items:start}
  .view-panel{grid-area:1 / 1;min-width:0}
  .view-panel.inactive{visibility:hidden;pointer-events:none}
  .section-nav{
    display:flex;gap:8px;overflow-x:auto;overscroll-behavior-x:contain;
    padding:2px 1px 8px;margin:0 0 8px;scrollbar-width:thin;
  }
  .section-nav button{
    flex:none;display:inline-flex;align-items:center;min-height:38px;padding:0 13px;
    border:1px solid var(--line);border-radius:3px;background:rgba(0,0,0,.24);
    color:var(--ink-2);font:inherit;font-size:.78rem;white-space:nowrap;cursor:pointer;
  }
  .section-nav button:hover,.section-nav button:focus-visible{color:var(--cyan);border-color:var(--line-2);outline:none}
  .section-nav button[aria-selected="true"]{color:var(--cyan);border-color:var(--line-2);background:var(--fill-2);box-shadow:inset 0 -2px 0 var(--cyan)}

  /* ---- 卡片：青色四角括号 HUD 框 ---- */
  /* 同行等高（grid 默认 stretch）+ 末尾元素沉底，消除内容少的卡片底部留白 */
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:14px}
  .card{
    position:relative;
    display:flex;flex-direction:column;  /* 配合末尾元素沉底 */
    background:linear-gradient(180deg,var(--card) 0%,var(--card-2) 100%);
    border:1px solid var(--line);
    border-radius:var(--radius);padding:18px;
    box-shadow:0 0 0 1px rgba(0,0,0,.3), 0 10px 30px rgba(0,0,0,.35);
    transition:border-color .25s ease;
  }
  /* 说明/按钮沉底吸收等高产生的多余空间；!important 覆盖个别 hint 的 inline margin-top */
  .card > :last-child{margin-top:auto !important}
  .card:hover{border-color:rgba(0,229,255,.24)}
  .card.status{order:-1;border-color:rgba(0,229,255,.30);box-shadow:0 0 0 1px rgba(0,229,255,.04),0 10px 30px rgba(0,0,0,.35)}
  .card.status h3{font-size:.9rem}
  .card::before,.card::after{content:"";position:absolute;width:13px;height:13px;pointer-events:none}
  .card::before{top:-1px;left:-1px;border-top:2px solid var(--line-2);border-left:2px solid var(--line-2)}
  .card::after{bottom:-1px;right:-1px;border-bottom:2px solid var(--line-2);border-right:2px solid var(--line-2)}
  .card h3{
    font-family:var(--mono);font-size:.82rem;margin:0 0 15px;font-weight:600;
    letter-spacing:2px;color:var(--ink);
    display:flex;align-items:center;gap:9px;
  }
  .card h3 .ico{
    width:26px;height:26px;flex:none;border-radius:2px;
    display:grid;place-items:center;font-size:.85rem;
    background:var(--fill);color:var(--cyan);
    border:1px solid var(--line);
  }
  .dot-live{width:8px;height:8px;border-radius:50%;background:var(--green);
    box-shadow:0 0 10px var(--green);display:inline-block;flex:none}
  .dot-live.off{background:var(--gray);box-shadow:none}

  /* ---- 统计格 ---- */
  .stats{display:grid;grid-template-columns:1fr 1fr;gap:8px}
  .stat{
    background:rgba(0,0,0,.28);border:1px solid var(--line);
    border-radius:var(--radius);padding:10px 12px;min-width:0;
  }
  .stat .k{font-family:var(--mono);font-size:.62rem;color:var(--ink-2);letter-spacing:1px;
    overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
  .stat .v{
    font-family:var(--mono);font-size:1.02rem;font-weight:600;margin-top:4px;letter-spacing:.3px;
    color:var(--ink);text-shadow:0 0 14px rgba(0,229,255,.28);
    overflow:hidden;text-overflow:ellipsis;white-space:nowrap;
  }
  .stat .v.small{font-size:.78rem;font-weight:500;text-shadow:none}

  /* ---- 设置行 ---- */
  .srow{
    display:flex;align-items:center;justify-content:space-between;gap:12px;
    padding:11px 0;border-top:1px dashed rgba(0,229,255,.10);
  }
  .srow:first-of-type{border-top:0}
  .srow .slabel{font-size:.85rem;color:var(--ink);min-width:0}
  .srow .svalue{font-family:var(--mono);font-size:.75rem;color:var(--ink-2);text-align:right;
    overflow:hidden;text-overflow:ellipsis;white-space:nowrap;max-width:60%}

  /* ---- 电量 / 进度条 ---- */
  .meter{height:8px;border-radius:2px;background:rgba(0,0,0,.5);overflow:hidden;
    border:1px solid var(--line)}
  .meter > i{display:block;height:100%;
    background:linear-gradient(90deg,#00b8cc,var(--cyan));
    box-shadow:0 0 10px rgba(0,229,255,.5);
    transition:width .35s cubic-bezier(.2,.8,.2,1)}
  .meter.low > i{background:linear-gradient(90deg,#c98a00,var(--amber));box-shadow:0 0 10px rgba(255,176,32,.5)}
  .meter.critical > i{background:linear-gradient(90deg,#a01212,var(--red));box-shadow:0 0 10px rgba(255,59,59,.6)}
  .meter-head{display:flex;justify-content:space-between;align-items:baseline;margin-bottom:7px}
  .meter-head .pct{font-family:var(--mono);font-size:1.35rem;font-weight:700;
    text-shadow:0 0 14px rgba(0,229,255,.35)}

  /* ---- 电量圆形仪表盘（MOSS HUD）----
     SVG 圆环 + 刻度环 + 中心大数 + 右侧读数；颜色随电量分级。
     半径 R=46 → 周长 2πR≈289.03，stroke-dashoffset 由 JS 按百分比驱动。 */
  .power-panel{display:flex;align-items:center;gap:16px;margin-top:16px}
  .gauge{position:relative;width:124px;height:124px;flex:none}
  .gauge svg{width:100%;height:100%;transform:rotate(-90deg);overflow:visible}
  .gauge .g-track{fill:none;stroke:rgba(0,229,255,.10);stroke-width:6}
  .gauge .g-arc{
    fill:none;stroke:var(--cyan);stroke-width:6;stroke-linecap:round;
    /* 先画满整圈再按百分比回退；下方 dasharray 与 JS 的 CIRC 保持一致 */
    stroke-dasharray:289.03;stroke-dashoffset:289.03;
    filter:drop-shadow(0 0 5px rgba(0,229,255,.65));
    transition:stroke-dashoffset .6s cubic-bezier(.2,.8,.2,1),stroke .3s,filter .3s;
  }
  .gauge.low .g-arc{stroke:var(--amber);filter:drop-shadow(0 0 6px rgba(255,176,32,.7))}
  .gauge.critical .g-arc{stroke:var(--red);filter:drop-shadow(0 0 7px rgba(255,59,59,.85))}
  .gauge .g-tick{stroke:rgba(0,229,255,.22);stroke-width:1.4}
  .gauge .g-tick.major{stroke:rgba(0,229,255,.5);stroke-width:2}
  .gauge.low .g-tick.major{stroke:rgba(255,176,32,.6)}
  .gauge.critical .g-tick.major{stroke:rgba(255,59,59,.7)}
  .gauge-core{
    position:absolute;inset:0;display:flex;flex-direction:column;
    align-items:center;justify-content:center;pointer-events:none;
  }
  .gauge-core .g-val{font-family:var(--mono);font-size:1.95rem;font-weight:700;
    line-height:1;color:var(--ink);text-shadow:0 0 16px rgba(0,229,255,.45)}
  .gauge.low .g-val{text-shadow:0 0 16px rgba(255,176,32,.5)}
  .gauge.critical .g-val{color:#ff6b6b;text-shadow:0 0 18px rgba(255,59,59,.65);
    animation:gcritical 1.4s ease-in-out infinite}
  .gauge-core .g-unit{font-family:var(--mono);font-size:.62rem;color:var(--ink-2);
    letter-spacing:2px;margin-top:3px}
  .gauge-core .g-bolt{position:absolute;top:16px;right:20px;font-size:.9rem;color:var(--amber);
    filter:drop-shadow(0 0 6px rgba(255,176,32,.8));display:none}
  .gauge.charging .g-bolt{display:block;animation:gbolt 1.2s ease-in-out infinite}
  @keyframes gcritical{0%,100%{opacity:1}50%{opacity:.45}}
  @keyframes gbolt{0%,100%{opacity:1;transform:translateY(0)}50%{opacity:.5;transform:translateY(-2px)}}
  /* 右侧读数面板 */
  .power-readout{flex:1;min-width:0;display:flex;flex-direction:column;gap:7px}
  .power-readout .pr{display:flex;justify-content:space-between;align-items:baseline;
    border-bottom:1px dashed var(--line);padding-bottom:5px;gap:8px}
  .power-readout .pr:last-child{border-bottom:0}
  .power-readout .pk{font-family:var(--mono);font-size:.6rem;color:var(--ink-2);letter-spacing:1px}
  .power-readout .pv{font-family:var(--mono);font-size:.82rem;font-weight:600;
    color:var(--cyan);text-shadow:0 0 10px rgba(0,229,255,.3);
    overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
  .power-readout .pv.warn{color:var(--amber);text-shadow:0 0 10px rgba(255,176,32,.35)}
  .power-readout .pv.bad{color:var(--red);text-shadow:0 0 10px rgba(255,59,59,.4)}

  /* ---- 控件 ---- */
  .row{display:flex;gap:8px;flex-wrap:wrap;margin-top:12px}
  button{
    border:1px solid var(--line);border-radius:2px;padding:12px 16px;
    font-family:var(--mono);font-size:.76rem;font-weight:600;letter-spacing:1px;
    background:rgba(0,0,0,.3);color:var(--ink);cursor:pointer;
    transition:background .15s,border-color .15s,box-shadow .15s,transform .12s,opacity .15s;
    -webkit-user-select:none;user-select:none;
  }
  button:hover{border-color:var(--line-2);background:var(--fill)}
  button:active{transform:scale(.97)}
  button:disabled{opacity:.35;cursor:not-allowed;transform:none}
  button.primary{
    background:linear-gradient(180deg,#d32020,#8f1010);border-color:#ff6a55;color:#fff;
    text-shadow:0 1px 2px rgba(0,0,0,.5);box-shadow:0 0 16px rgba(255,59,59,.22);
  }
  button.primary:hover{filter:brightness(1.12)}
  button.tinted{background:rgba(0,229,255,.10);border-color:var(--line-2);color:var(--cyan)}
  button.tinted:hover{background:rgba(0,229,255,.17);box-shadow:0 0 12px rgba(0,229,255,.15)}
  button.danger{background:var(--tint-red);border-color:rgba(255,59,59,.45);color:var(--red)}
  button.danger:hover{box-shadow:0 0 12px rgba(255,59,59,.2)}
  button.wide{flex:1}

  /* 分段控件 */
  .seg{display:flex;gap:2px;background:rgba(0,0,0,.4);border:1px solid var(--line);
    border-radius:2px;padding:2px}
  .seg button{
    flex:1;background:transparent;border:0;color:var(--ink-2);
    padding:11px 8px;font-size:.72rem;font-weight:500;border-radius:1px;letter-spacing:.5px;
  }
  .seg button:hover{background:var(--fill);border:0}
  .seg button.on{
    background:rgba(0,229,255,.16);color:var(--cyan);font-weight:600;
    box-shadow:inset 0 0 0 1px var(--line-2);
  }
  /* 天眼红灯分段：激活态用红 */
  .seg.redseg button.on{
    background:rgba(255,59,59,.18);color:var(--red);
    box-shadow:inset 0 0 0 1px rgba(255,59,59,.5);
  }
  /* 灯效按钮组 */
  .chips{display:flex;gap:7px;flex-wrap:wrap}
  .seg.chips{background:transparent;border:0;padding:0}
  .seg.chips button{flex:none;background:rgba(0,0,0,.3);border:1px solid var(--line);
    color:var(--ink-2);padding:10px 14px}
  .seg.chips button:hover{background:var(--fill)}
  .seg.chips button.on{background:rgba(0,229,255,.16);color:var(--cyan);box-shadow:inset 0 0 0 1px var(--line-2)}

  label{font-size:.72rem;color:var(--ink-2);display:flex;justify-content:space-between;
    margin:13px 0 6px;font-weight:500;letter-spacing:.5px}
  label span{font-family:var(--mono);color:var(--cyan);font-weight:600}
  input[type=range]{
    width:100%;height:4px;appearance:none;-webkit-appearance:none;
    background:linear-gradient(90deg,var(--line-2),var(--line));border-radius:3px;
    outline:none;margin:6px 0;
  }
  input[type=range]::-webkit-slider-thumb{
    appearance:none;-webkit-appearance:none;width:18px;height:18px;border-radius:50%;
    background:var(--cyan);box-shadow:0 0 10px rgba(0,229,255,.6);cursor:pointer;
    border:2px solid #04121a;
  }
  input[type=range]::-moz-range-thumb{
    width:18px;height:18px;border-radius:50%;background:var(--cyan);
    box-shadow:0 0 10px rgba(0,229,255,.6);border:2px solid #04121a;cursor:pointer;
  }
  input[type=number],input[type=text],select,input[type=password]{
    width:100%;padding:9px 12px;border:1px solid var(--line);border-radius:2px;
    background:rgba(0,0,0,.38);font-family:var(--mono);font-size:.8rem;color:var(--ink);
    outline:none;transition:border-color .15s,box-shadow .15s;letter-spacing:.4px;
  }
  select{font-family:var(--sans)}
  input:focus,select:focus{border-color:var(--cyan);box-shadow:0 0 0 2px rgba(0,229,255,.15)}
  input[type=color]{
    width:100%;height:38px;border:1px solid var(--line);border-radius:2px;
    padding:3px;background:rgba(0,0,0,.38);cursor:pointer;
  }
  .hint{font-family:var(--mono);font-size:.66rem;color:var(--ink-3);margin-top:11px;
    line-height:1.6;letter-spacing:.3px}
  .preview{
    width:100%;aspect-ratio:4/3;object-fit:cover;border-radius:2px;
    background:#000;margin-bottom:10px;display:block;
    border:1px solid var(--line-2);box-shadow:0 0 18px rgba(0,229,255,.12);
  }
  .preview.hidden{display:none}

  /* ---- 天眼屏幕容器 ----
     未推流时显示 NO SIGNAL 待机屏，推流时切到 MJPEG。
     固定 4:3 监视器比例（不随卡片等高拉伸变形，避免裁掉画面两侧）；
     同行等高产生的多余高度改由 .card.spread 均匀分配到各元素间隔。 */
  .sky-screen{
    position:relative;width:100%;aspect-ratio:4/3;flex:none;margin:12px 0 10px;
    border:1px solid var(--line-2);border-radius:2px;overflow:hidden;
    background:
      radial-gradient(circle at 50% 50%, rgba(0,229,255,.075), transparent 62%),
      repeating-linear-gradient(0deg, rgba(0,229,255,.035) 0 1px, transparent 1px 3px),
      #03070c;
    box-shadow:inset 0 0 36px rgba(0,0,0,.75), 0 0 18px rgba(0,229,255,.10);
  }
  /* 屏幕四角准星 */
  .sky-screen::before,.sky-screen::after{content:"";position:absolute;width:16px;height:16px;pointer-events:none;z-index:2}
  .sky-screen::before{top:6px;left:6px;border-top:1px solid var(--line-2);border-left:1px solid var(--line-2)}
  .sky-screen::after{bottom:6px;right:6px;border-bottom:1px solid var(--line-2);border-right:1px solid var(--line-2)}
  .sky-screen .preview{
    position:absolute;inset:0;width:100%;height:100%;margin:0;border:0;
    border-radius:0;box-shadow:none;aspect-ratio:auto;
  }
  .standby{
    position:absolute;inset:0;display:flex;flex-direction:column;
    align-items:center;justify-content:center;gap:8px;text-align:center;padding:16px;
    font-family:var(--mono);pointer-events:none;
  }
  .standby.hidden{display:none}
  .standby .sb-ico{font-size:1.7rem;color:var(--ink-3);line-height:1;
    animation:sbPulse 2.4s ease-in-out infinite}
  .standby .sb-t{font-size:.8rem;letter-spacing:4px;color:var(--ink-2);font-weight:600}
  .standby .sb-s{font-size:.62rem;letter-spacing:.6px;color:var(--ink-3);line-height:1.6}
  @keyframes sbPulse{0%,100%{opacity:.35}50%{opacity:.9}}

  /* ---- 内容较少的卡片：空白均匀分配到各元素之间 ----
     不拉伸单个元素（会变成巨大空框），也不集中沉底（会出现一整块空白）。
     覆盖 .card > :last-child 的 auto margin，否则剩余空间会被它全部吸收。 */
  .card.spread{justify-content:space-between}
  .card.spread > :last-child{margin-top:0!important}
  /* 沉底说明行加虚线分隔：等高产生的上方留白读作"状态栏"，而非页面空余 */
  .card > .hint:last-child{border-top:1px dashed rgba(0,229,255,.10);padding-top:10px}

  /* ---- 系统维护卡：独占整行并横向排布，消除孤儿卡右侧空白 ---- */
  .card.maintenance{grid-column:1/-1}
  .view-panel[data-view-panel="maintenance"] .card:not(.maintenance){grid-column:1/-1}
  .maint-body{display:flex;align-items:flex-start;gap:16px;flex-wrap:wrap}
  .maint-body > .row{flex:1 1 260px;margin-top:0;min-width:0}
  .maint-body > .hint{flex:2 1 300px;margin-top:0;min-width:0}

  /* ---- 运行日志面板：终端式只读列表 + 控制栏 ----
     终端区固定深色（即使在日间模式），符合"日志=终端"的心智模型；
     级别色标沿用项目令牌：E 红 / W 琥珀 / I 青 / D 灰 / V 弱。 */
  .view-panel[data-view-panel="logs"] .card{grid-column:1/-1}
  .log-toolbar{display:flex;align-items:center;gap:8px;flex-wrap:wrap;margin-bottom:12px}
  .log-toolbar .seg{flex:0 1 auto}
  .log-toolbar .seg button{padding:9px 10px;font-size:.68rem;letter-spacing:.3px}
  .log-toolbar .spacer{flex:1 1 auto}
  .log-toolbar button{padding:9px 12px;font-size:.68rem;letter-spacing:.5px}
  .log-terminal{
    height:min(52vh,460px);overflow:auto;
    background:rgba(0,0,0,.55);border:1px solid var(--line);border-radius:2px;
    padding:10px 12px;font-family:var(--mono);font-size:.72rem;line-height:1.55;
    -webkit-overflow-scrolling:touch;scrollbar-width:thin;scrollbar-color:var(--line-2) transparent;
  }
  .log-terminal::-webkit-scrollbar{width:8px;height:8px}
  .log-terminal::-webkit-scrollbar-thumb{background:var(--line-2);border-radius:4px}
  .log-row{display:flex;gap:10px;white-space:pre-wrap;word-break:break-word;padding:1px 0}
  .log-row .ln{flex:0 0 44px;text-align:right;color:var(--ink-3);user-select:none}
  .log-row .lv{flex:0 0 14px;font-weight:700;text-align:center}
  .log-row .tx{flex:1 1 auto;color:var(--ink)}
  .log-row.lv-E .lv{color:var(--red)}
  .log-row.lv-E .tx{color:#ff8a8a}
  .log-row.lv-W .lv{color:var(--amber)}
  .log-row.lv-W .tx{color:#ffd08a}
  .log-row.lv-I .lv{color:var(--cyan)}
  .log-row.lv-D .lv{color:var(--gray)}
  .log-row.lv-V .lv{color:var(--ink-3)}
  .log-row.lv-V .tx{color:var(--ink-2)}
  .log-empty{color:var(--ink-3);font-family:var(--mono);font-size:.72rem;padding:14px 2px}
  .log-sub{display:flex;gap:10px;align-items:center;flex-wrap:wrap;margin-top:14px;
    font-family:var(--mono);font-size:.66rem;color:var(--ink-3)}
  .log-sub .dot-live{width:6px;height:6px;border-radius:50%;background:var(--green);
    box-shadow:0 0 8px var(--green)}
  .log-sub .dot-live.off{background:var(--gray);box-shadow:none}

  /* 开关 */
  .switch{position:relative;display:inline-block;width:46px;height:28px;flex:none;margin:0}
  .switch input{opacity:0;width:0;height:0;position:absolute}
  /* 扩大上下触控区到 44px；左右不外扩，避免 srow 内部出现 3px 横向溢出 */
  .switch::after{content:"";position:absolute;inset:-8px 0;cursor:pointer}
  .switch i{
    position:absolute;inset:0;border-radius:2px;background:rgba(0,0,0,.5);
    border:1px solid var(--line);transition:background .2s,border-color .2s;cursor:pointer;
  }
  .switch i::before{
    content:"";position:absolute;width:20px;height:20px;border-radius:1px;
    left:3px;top:3px;background:var(--gray);transition:transform .2s cubic-bezier(.2,.8,.2,1),background .2s;
  }
  .switch input:checked + i{background:rgba(0,229,255,.14);border-color:var(--line-2)}
  .switch input:checked + i::before{transform:translateX(19px);background:var(--cyan);
    box-shadow:0 0 8px rgba(0,229,255,.6)}

  /* ---- 追踪状态指示 ---- */
  .track-state{
    display:flex;align-items:center;gap:9px;padding:11px 13px;
    background:rgba(0,0,0,.3);border:1px solid var(--line);
    border-radius:var(--radius);margin-bottom:4px;
    font-family:var(--mono);font-size:.75rem;letter-spacing:.5px;
  }
  .track-state .pulse{width:10px;height:10px;border-radius:50%;background:var(--gray);flex:none}
  .track-state.live .pulse{background:var(--green);box-shadow:0 0 10px var(--green);
    animation:breathe 1.8s ease-in-out infinite}
  .track-state .txt{color:var(--ink)}
  @keyframes breathe{0%,100%{opacity:1;transform:scale(1)}50%{opacity:.45;transform:scale(.82)}}

  /* ---- Toast / 页脚 ---- */
  #toast{
    position:fixed;left:50%;bottom:calc(28px + env(safe-area-inset-bottom));
    transform:translateX(-50%) translateY(16px);
    background:rgba(6,12,20,.95);color:var(--cyan);
    border:1px solid var(--line-2);border-radius:2px;
    padding:11px 20px;font-family:var(--mono);font-size:.75rem;font-weight:500;letter-spacing:.5px;
    opacity:0;pointer-events:none;transition:opacity .22s,transform .22s;
    z-index:99;box-shadow:0 0 24px rgba(0,229,255,.18);max-width:86vw;text-align:center;
  }
  #toast.show{opacity:1;transform:translateX(-50%) translateY(0)}
  .foot{font-family:var(--mono);text-align:center;color:var(--ink-3);font-size:.62rem;
    margin:30px 0 8px;letter-spacing:2px}

  /* ========== 响应式 ========== */
  @media(min-width:900px){
    /* header 实测高度 = padding 26+18 + eye 52 = 96，占位块须与之完全一致 */
    :root{--bar-h:96px}
    .nav-inner{padding-top:26px;padding-bottom:18px}
    header.compact .nav-inner{padding-top:11px;padding-bottom:11px}
    .card{padding:20px}
  }
  @media(max-width:520px){
    /* 小屏 header = 22+16 + eye 44 = 82 */
    :root{--page-gutter:12px;--bar-h:82px}
    h1{font-size:1.3rem}
    header.compact h1{font-size:.98rem}
    .eye{width:44px;height:44px}
    header.compact .eye{width:30px;height:30px}
    .sub{max-width:44vw}
    .grid{grid-template-columns:1fr}
    .card{padding:16px}
    .connectbar{flex-wrap:wrap}
    .connectbar input{flex:1 1 100px}
    .srow .svalue{max-width:52%}
  }
  @media(max-width:380px){
    :root{--page-gutter:10px}
    .sub{display:none}
    .pill{padding:5px 8px;font-size:.62rem}
    .icon-btn{width:40px;height:40px}
    .nav-inner{gap:10px}
    .stats{gap:6px}
    .stat{padding:9px 10px}
    .seg button{padding:10px 4px}
  }
  @media (prefers-reduced-motion:reduce){
    *{animation:none!important;transition:none!important;scroll-behavior:auto!important}
    body::before,body::after{display:none}
  }
</style>
</head>
<body>
  <!-- ============ 顶部导航（MOSS 之眼 + 滚动收缩） ============ -->
  <header id="topbar">
    <div class="nav-inner">
      <div class="eye" id="mossEye" aria-hidden="true"></div>
      <div class="head-text">
        <h1><em>550W</em><span class="h1-cn">控制中枢</span></h1>
        <div class="sub" id="ipText">LINK PENDING · 正在建立链接…</div>
      </div>
      <div class="head-actions">
        <span class="pill" id="connBadge"><span class="dot"></span><span id="connLabel">在线</span></span>
        <button class="icon-btn" id="dimBtn" title="切换到日间模式" aria-label="切换到日间模式" aria-pressed="false"><span aria-hidden="true">☀</span></button>
      </div>
    </div>
  </header>
  <div class="topbar-spacer" aria-hidden="true"></div>

  <div class="wrap">
    <!-- 设备地址：真机上留空（同源零配置）；电脑/预览里填 IP 直连真机 -->
    <div class="connectbar">
      <span class="search-ico">&gt;</span>
      <input type="text" id="devHost" placeholder="设备地址 · 本机留空，远程填 192.168.1.50:8080" autocomplete="off" spellcheck="false">
      <button class="primary" id="connectBtn">连接</button>
    </div>

    <nav class="section-nav" aria-label="页面视图" role="tablist">
      <button type="button" role="tab" data-view="overview" aria-selected="true">概览</button>
      <button type="button" role="tab" data-view="camera" aria-selected="false">天眼摄像头</button>
      <button type="button" role="tab" data-view="voice" aria-selected="false">语音唤醒</button>
      <button type="button" role="tab" data-view="tracking" aria-selected="false">人形追踪</button>
      <button type="button" role="tab" data-view="lighting" aria-selected="false">灯光控制</button>
      <button type="button" role="tab" data-view="gimbal" aria-selected="false">云台调整</button>
      <button type="button" role="tab" data-view="time" aria-selected="false">时间校准</button>
      <button type="button" role="tab" data-view="display" aria-selected="false">OLED 屏幕</button>
      <button type="button" role="tab" data-view="home" aria-selected="false">智能家居</button>
      <button type="button" role="tab" data-view="logs" aria-selected="false">运行日志</button>
      <button type="button" role="tab" data-view="maintenance" aria-selected="false">系统维护</button>
    </nav>

    <!-- ============ 01 概览 ============ -->
    <div class="view-stage">
    <section class="view-panel" data-view-panel="overview">
    <h2 class="section-title" data-view-heading="overview" id="overview"><span class="no">01 /</span><span class="cn">概览</span>OVERVIEW</h2>
    <div class="grid">
      <!-- 天眼置顶：打开后台第一眼就是实时画面。
           原本和天眼挤在一张卡里的「重启设备」已拆到「04 系统」组末尾，
           危险操作不占用首屏头位。DOM id 全部保持不变，JS 绑定不受影响。 -->
      <section class="card spread">
        <h3><span class="ico">◉</span> 天眼 SKY-EYE</h3>
        <div class="row" style="margin-top:0">
          <button class="wide" id="skyBtn">开启天眼</button>
        </div>
        <!-- 自动弹大窗偏好：默认开启，选择存本地，下次打开后台仍生效 -->
        <div class="srow" style="margin-top:12px">
          <span class="slabel">开启时自动弹大窗</span>
          <label class="switch"><input type="checkbox" id="skyAutoPop" checked><i></i></label>
        </div>
        <!-- 屏幕区：未推流显示 NO SIGNAL 待机层，推流时切到 MJPEG 内嵌画面。
             高度由 flex 自适应，避免同行等高卡片里出现大片空白。 -->
        <div class="sky-screen">
          <img id="skyPreview" class="preview hidden" alt="天眼实时画面">
          <div class="standby" id="skyStandby">
            <span class="sb-ico">◉</span>
            <span class="sb-t">NO SIGNAL</span>
            <span class="sb-s">天眼未启动 · 等待建立视频链路<br>开启后此处显示实时画面</span>
          </div>
        </div>
        <div class="row">
          <button class="tinted wide" id="openStreamBtn">直播页</button>
          <button class="tinted wide" id="snapshotBtn">快照</button>
        </div>
        <!-- 天眼五档清晰度（官方内测版）：随时切换，设备记住上次档位 -->
        <label style="margin-top:12px">清晰度 <span id="skyQVal">读取中…</span></label>
        <div class="seg chips" id="skyQualitySeg">
          <button type="button" data-q="0">极速</button>
          <button type="button" data-q="1" class="on">流畅</button>
          <button type="button" data-q="2">跟随同档</button>
          <button type="button" data-q="3">高清</button>
          <button type="button" data-q="4">超清</button>
        </div>
        <div class="hint" id="skyTip">推流地址：—</div>
      </section>

      <section class="card status spread">
        <h3><span class="dot-live" id="stateDot"></span> 设备状态 STATUS</h3>
        <div class="stats">
          <div class="stat"><div class="k">当前状态</div><div class="v" id="devState">—</div></div>
          <div class="stat"><div class="k">语音检测</div><div class="v" id="voice">—</div></div>
          <div class="stat"><div class="k">IP 地址</div><div class="v small" id="ip">—</div></div>
          <div class="stat"><div class="k">板型</div><div class="v small" id="board">—</div></div>
        </div>
        <!-- 功耗电量圆形仪表盘：电量环 + 电压/状态读数，全部由 /api/status 驱动 -->
        <div class="power-panel">
          <div class="gauge" id="batGauge">
            <svg viewBox="0 0 120 120" aria-hidden="true">
              <circle class="g-track" cx="60" cy="60" r="46"></circle>
              <!-- 刻度环：48 格，每 5 格主刻度（由 JS 生成注入 #gTicks） -->
              <g id="gTicks"></g>
              <circle class="g-arc" id="batArc" cx="60" cy="60" r="46"></circle>
            </svg>
            <div class="gauge-core">
              <span class="g-val" id="batPct">—</span>
              <span class="g-unit">PERCENT</span>
              <span class="g-bolt" aria-hidden="true">⚡</span>
            </div>
          </div>
          <div class="power-readout">
            <div class="pr"><span class="pk">电压 VOLT</span><span class="pv" id="batMv">—</span></div>
            <div class="pr"><span class="pk">状态 STAT</span><span class="pv" id="batStat">—</span></div>
            <div class="pr"><span class="pk">阵营 CELL</span><span class="pv" id="batCell">—</span></div>
          </div>
        </div>
      </section>

      <section class="card">
        <h3><span class="ico">⌘</span> 系统与版本 SYSTEM</h3>
        <div class="srow"><span class="slabel">芯片</span><span class="svalue" id="chip">—</span></div>
        <div class="srow"><span class="slabel">存储空间</span><span class="svalue" id="flashInfo">—</span></div>
        <div class="srow"><span class="slabel">运行内存</span><span class="svalue" id="psramInfo">—</span></div>
        <div class="srow"><span class="slabel">运行时间</span><span class="svalue" id="uptime">—</span></div>
        <div class="srow"><span class="slabel">固件版本</span><span class="svalue" id="fwVer">—</span></div>
        <div class="srow"><span class="slabel">硬件版本</span><span class="svalue" id="hwVer">—</span></div>
        <div class="srow"><span class="slabel">空闲堆内存</span><span class="svalue" id="heap">—</span></div>
        <div class="srow"><span class="slabel">最低堆内存</span><span class="svalue" id="minHeap">—</span></div>
        <div class="srow"><span class="slabel">SDK 版本</span><span class="svalue" id="idfVer">—</span></div>
        <div class="srow"><span class="slabel">硬件修订版本</span><span class="svalue" id="chipRevision">—</span></div>
        <div class="srow"><span class="slabel">WiFi 信号</span><span class="svalue" id="rssi">—</span></div>
        <div class="srow"><span class="slabel">CPU 核心数</span><span class="svalue" id="cpuCores">—</span></div>

      </section>
    </div>

    <!-- ============ 02 智能 ============ -->
    </section>
    <section class="view-panel inactive" data-view-panel="voice" aria-hidden="true" inert>
    <h2 class="section-title" data-view-heading="voice" id="voiceView"><span class="no">03 /</span><span class="cn">语音唤醒</span>WAKE WORD</h2>
    <div class="grid">
      <section class="card">
        <h3><span class="ico">◉</span> 唤醒词 WAKE-WORD</h3>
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

      <section class="card">
        <h3><span class="ico">◎</span> 人形追踪 TRACKING</h3>
        <div class="track-state" id="trackState">
          <span class="pulse"></span>
          <span class="txt" id="trackStateTxt">未开启</span>
        </div>
        <div class="hint" style="margin:8px 0 4px">本地检测行人，闭环 PID 以电机实际角度为反馈驱动云台。不联网，约 6fps。</div>
        <div class="row">
          <button class="primary wide" id="trackStart">开启追踪</button>
          <button class="wide" id="trackStop">关闭追踪</button>
        </div>
        <label for="trackKp">比例系数 <span id="trackKpVal">1.50</span></label>
        <input type="range" id="trackKp" min="0.1" max="5" step="0.05" value="1.5">
        <label for="trackKi">积分系数 <span id="trackKiVal">0.15</span></label>
        <input type="range" id="trackKi" min="0" max="1" step="0.01" value="0.15">
        <label for="trackKd">微分系数 <span id="trackKdVal">0.12</span></label>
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

    <!-- ============ 03 控制 ============ -->
    </section>
    <section class="view-panel inactive" data-view-panel="lighting" aria-hidden="true" inert>
    <h2 class="section-title" data-view-heading="lighting" id="lightingView"><span class="no">05 /</span><span class="cn">灯光控制</span>LIGHTING</h2>
    <div class="grid">
      <section class="card">
        <h3><span class="ico">✳</span> 灯光控制 LIGHTING</h3>
        <label>灯链</label>
        <div class="seg" id="ledChainBtns">
          <button data-t="main" class="on">主灯链 48·×2</button>
          <button data-t="sub">副灯链 7·×3</button>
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
        <input type="color" id="ledColor" value="#00e5ff">
        <label for="ledBright">亮度 <span id="ledBrightVal">100%</span></label>
        <input type="range" id="ledBright" min="0" max="100" step="1" value="100">
        <label for="ledPeriod">周期 <span id="periodVal">1000 ms</span></label>
        <input type="range" id="ledPeriod" min="100" max="3000" step="100" value="1000">
        <label>天眼红灯 <span id="redVal">0</span></label>
        <div class="seg redseg" id="redBtns">
          <button data-r="0" class="on">关闭</button>
          <button data-r="1">呼吸</button>
          <button data-r="2">常亮</button>
        </div>
        <div class="hint">「自动」跟随设备状态；手动灯效与天眼红灯优先。推流启动时红灯自动常亮，停止后渐灭。</div>
      </section>

      <section class="card">
        <h3><span class="ico">✥</span> 云台调整 GIMBAL</h3>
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
        <label for="alignThr">双轴对准自动停转阈值 <span id="alignThrVal">0.25°</span></label>
        <input type="range" id="alignThr" min="5" max="200" step="5" value="25">
        <div class="hint">目标角度差小于该阈值时视为已对准，对应轴自动停转并断电，防止空转抖动；垂直轴带 ±90° 软件限位，启停带平滑加减速。</div>
      </section>
    </div>

    <!-- ============ 04 视觉与系统 ============ -->
    </section>
    <section class="view-panel inactive" data-view-panel="time" aria-hidden="true" inert>
    <h2 class="section-title" data-view-heading="time" id="timeView"><span class="no">07 /</span><span class="cn">时间校准</span>TIME</h2>
    <div class="grid">
      <section class="card">
        <h3><span class="ico">◷</span> 时间校准 TIME</h3>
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

      <section class="card">
        <h3><span class="ico">▣</span> OLED 屏幕 DISPLAY</h3>
        <label>显示方向</label>
        <div class="seg" id="orientSeg">
          <button data-o="0">竖屏</button>
          <button data-o="1" class="on">横屏</button>
          <button data-o="2">竖屏翻转 180°</button>
          <button data-o="3">横屏翻转 180°</button>
        </div>
        <label for="idleTimeout">无操作熄屏 <span id="idleTimeoutVal">30 秒</span></label>
        <input type="range" id="idleTimeout" min="0" max="300" step="15" value="30">
        <!-- 屏幕 + 灯光总开关：一键关闭本机 OLED 与全部灯链，重启保持；不影响智能家居灯 -->
        <div class="srow">
          <span class="slabel">屏幕 + 灯光总开关</span>
          <label class="switch"><input type="checkbox" id="masterAv" checked><i></i></label>
        </div>
        <div class="row"><button class="tinted wide" id="displayApply">应用屏幕设置</button></div>
        <div class="hint" id="displayTip">128×64 SSD1306：四档方向修改立即生效并保存（竖屏含顶部状态栏、对话区自动滚动与待机 Logo）；熄屏滑到 0 表示常亮；总开关同时关闭本机屏幕与全部灯光，重启保持。</div>
      </section>

      <section class="card">
        <h3><span class="ico">⇄</span> HOME ASSISTANT</h3>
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

      <!-- 系统维护独立成卡并跨整行：危险操作放到页面末尾，避免误触；
           横向排布消除 3 列网格下孤儿卡右侧的空白。id 保持不变，脚本绑定无需改动。 -->
      <section class="card" id="otaCard">
        <h3><span class="ico">⇧</span> 固件升级 FIRMWARE OTA</h3>
        <div class="srow"><span class="slabel">当前版本 / 分区</span><span class="svalue" id="otaCurrent">读取中…</span></div>
        <div class="srow"><span class="slabel">升级目标</span><span class="svalue" id="otaTarget">—</span></div>
        <label for="otaFile">选择固件文件</label><input type="file" id="otaFile" accept=".bin,application/octet-stream">
        <div class="row"><button class="primary wide" id="otaUpload">上传并升级</button><label><input type="checkbox" id="otaForce"> 允许同版或降级</label></div>
        <label for="otaUrl">固件下载地址（仅 http://）</label><input type="url" id="otaUrl" placeholder="http://192.168.1.2:8080/firmware.bin">
        <div class="row"><button class="wide" id="otaDownload">下载并升级</button><button class="danger wide" id="otaRollback" hidden>回滚</button></div>
        <div class="bar"><i id="otaProgress"></i></div><div class="hint" id="otaStatus">等待设备状态…</div>
      </section>
      <section class="card maintenance">
        <h3><span class="ico">⏻</span> 系统维护 SYSTEM</h3>
        <div class="maint-body">
          <div class="row">
            <button class="danger wide" id="rebootBtn">重启设备</button>
            <button class="danger wide" id="factoryResetBtn">恢复出厂设置</button>
          </div>
          <div class="hint" id="factoryTip">
            重启会中断当前对话与推流。恢复出厂会清空 MOSS 自定义配置（后台口令、唤醒词、云台、相机、时间、MQTT、屏幕）并自动重启，
            口令回到 moss-550w；Wi-Fi 配网与小智云端绑定保留。OTA 请使用 http://moss-ota.local。
          </div>
        </div>
      </section>
    </div>

    </section>
    <section class="view-panel inactive" data-view-panel="camera" aria-hidden="true" inert>
      <h2 class="section-title"><span class="no">02 /</span><span class="cn">天眼摄像头</span>SKY-EYE CAMERA</h2>
      <div class="grid"></div>
    </section>
    <section class="view-panel inactive" data-view-panel="display" aria-hidden="true" inert>
      <h2 class="section-title"><span class="no">08 /</span><span class="cn">OLED 屏幕</span>DISPLAY</h2>
      <div class="grid"></div>
    </section>
    <section class="view-panel inactive" data-view-panel="tracking" aria-hidden="true" inert>
      <h2 class="section-title"><span class="no">04 /</span><span class="cn">人形追踪</span>TRACKING</h2>
      <div class="grid">
        <!-- 人脸跟随（官方内测版）：PC 回传坐标 -> 设备端闭环跟随 -->
        <section class="card">
          <h3><span class="ico">☺</span> 人脸跟随 FACE FOLLOW</h3>
          <div class="track-state" id="ffState"><span class="pulse"></span><span class="txt" id="ffStateTxt">未开启</span></div>
          <div class="hint" style="margin:8px 0 4px">PC 端识别画面中的人脸并回传归一化坐标（TCP 18180），设备端闭环驱动云台平滑跟随；丢脸达到阈值后缓慢停止。与天眼推流、人形追踪互斥，默认开机不启动。</div>
          <div class="srow"><span class="slabel">PC 连接地址</span><span class="svalue" id="ffUrl">—</span></div>
          <div class="row">
            <button class="primary wide" id="ffStart">启动服务</button>
            <button class="wide" id="ffStop">停止服务</button>
          </div>
          <label for="ffKp">比例系数 Kp <span id="ffKpVal">2.40</span></label>
          <input type="range" id="ffKp" min="0.1" max="8" step="0.05" value="2.4">
          <label for="ffKd">微分系数 Kd <span id="ffKdVal">0.16</span></label>
          <input type="range" id="ffKd" min="0" max="2" step="0.01" value="0.16">
          <label for="ffLost">丢脸停止帧数 <span id="ffLostVal">6</span></label>
          <input type="range" id="ffLost" min="4" max="10" step="1" value="6">
          <label for="ffFps">预览回传帧率 <span id="ffFpsVal">5</span></label>
          <input type="range" id="ffFps" min="1" max="10" step="1" value="5">
          <div class="srow"><span class="slabel">垂直轴跟随</span><label class="switch"><input type="checkbox" id="ffTilt" checked><i></i></label></div>
          <div class="row">
            <button class="tinted wide" id="ffApply">应用并保存参数</button>
            <button class="wide" id="ffReset">恢复默认</button>
          </div>
          <div class="hint" id="ffTip">状态：读取中…</div>
        </section>
      </div>
    </section>
    <section class="view-panel inactive" data-view-panel="gimbal" aria-hidden="true" inert>
      <h2 class="section-title"><span class="no">06 /</span><span class="cn">云台调整</span>GIMBAL</h2>
      <div class="grid"></div>
    </section>
    <section class="view-panel inactive" data-view-panel="home" aria-hidden="true" inert>
      <h2 class="section-title"><span class="no">09 /</span><span class="cn">智能家居</span>HOME ASSISTANT</h2>
      <div class="grid"></div>
    </section>
    <!-- 运行日志：捕获设备 esp_log 串口输出，远程查看配网/IP/初始化等问题。
         面板直接写在 HTML 中，不依赖后面的"卡片搬迁"脚本。 -->
    <section class="view-panel inactive" data-view-panel="logs" aria-hidden="true" inert>
      <h2 class="section-title"><span class="no">10 /</span><span class="cn">运行日志</span>RUNTIME LOG</h2>
      <div class="grid">
        <section class="card">
          <h3><span class="ico">▤</span> 设备运行日志 CONSOLE</h3>
          <div class="log-toolbar">
            <div class="seg" id="logLevelSeg" role="group" aria-label="日志级别筛选">
              <button type="button" data-level="2" aria-pressed="true">信息+</button>
              <button type="button" data-level="3" aria-pressed="false">警告+</button>
              <button type="button" data-level="4" aria-pressed="false">仅错误</button>
              <button type="button" data-level="-1" aria-pressed="false">全部</button>
            </div>
            <span class="spacer"></span>
            <button type="button" id="logPauseBtn" aria-pressed="false">⏸ 暂停</button>
            <button type="button" id="logClearBtn" class="danger">清空</button>
          </div>
          <div class="log-terminal" id="logTerminal" role="log" aria-live="off" aria-label="设备运行日志">
            <div class="log-empty">等待日志…（切换到本页后自动开始接收）</div>
          </div>
          <div class="log-sub">
            <span class="dot-live off" id="logLiveDot"></span>
            <span id="logLiveText">未连接</span>
            <span>·</span>
            <span id="logCount">缓冲 0 条</span>
            <span>·</span>
            <span>每 2 秒增量刷新</span>
          </div>
          <div class="hint">仅显示后台启动之后的日志；更早的启动日志请用串口线查看。清空只影响显示缓冲，不影响设备运行。</div>
        </section>
        <!-- 审计日志：操作记录 + MCP 工具调用，既有 /api/logs 数据，此前无界面 -->
        <section class="card">
          <h3><span class="ico">▥</span> 操作与调用日志 AUDIT</h3>
          <div class="log-toolbar">
            <button type="button" id="auditRefreshBtn">↻ 刷新</button>
            <span class="spacer"></span>
            <span class="log-sub" style="margin:0">最近 64 条</span>
          </div>
          <div class="log-terminal" id="auditTerminal" role="log" aria-label="操作与调用日志">
            <div class="log-empty">点击刷新读取操作记录…</div>
          </div>
          <div class="hint">记录后台配置变更、OTA、重启、恢复出厂等操作，以及 MCP 工具调用摘要（成功/失败、耗时）。</div>
        </section>
      </div>
    </section>
    <section class="view-panel inactive" data-view-panel="maintenance" aria-hidden="true" inert>
      <h2 class="section-title"><span class="no">11 /</span><span class="cn">系统维护</span>MAINTENANCE</h2>
      <div class="grid"></div>
    </section>
    </div>
    <div class="foot">MOSS 550W · QUANTUM-CLASS TERMINAL · 复刻调试后台 · 仅供学习交流</div>
  </div>
  <div id="toast"></div>

<script>
const $ = id => document.getElementById(id);
// 将原有设备功能卡拆入独立视图；卡片 DOM id 保持原样，现有事件绑定继续有效。
[
  ['天眼 SKY-EYE','camera'],['人形追踪','tracking'],['云台调整','gimbal'],
  ['OLED 屏幕','display'],['HOME ASSISTANT','home'],
  ['系统与版本','maintenance'],['固件升级 FIRMWARE OTA','maintenance'],['系统维护','maintenance']
].forEach(([title,view])=>{
  const card=[...document.querySelectorAll('.view-panel .card')]
    .find(el=>el.querySelector('h3')?.textContent.includes(title));
  const target=document.querySelector(`[data-view-panel="${view}"] .grid`);
  if(card&&target) target.appendChild(card);
});
document.querySelector('.section-nav').addEventListener('click',e=>{
  const tab=e.target.closest('[data-view]');
  if(!tab)return;
  const view=tab.dataset.view;
  document.querySelectorAll('.section-nav [data-view]').forEach(b=>b.setAttribute('aria-selected',String(b===tab)));
  document.querySelectorAll('[data-view-panel]').forEach(panel=>{
    const inactive=panel.dataset.viewPanel!==view;
    panel.classList.toggle('inactive',inactive);
    panel.toggleAttribute('inert',inactive);
    panel.setAttribute('aria-hidden',String(inactive));
  });
  // 日志面板：进入才启动轮询，离开即停止，避免后台无谓请求占用设备资源
  if(view==='logs') startLogPolling(); else stopLogPolling();
});

// ===========================================================================
// 运行日志查看（设备 esp_log 捕获）
// ---------------------------------------------------------------------------
// 设计：每 2 秒按 since_seq 增量拉取，只追加新行；级别筛选/清空时重置游标全量重拉。
// 离开日志页停止轮询；暂停时保留已渲染内容。自动滚动仅在用户处于底部时生效。
// 依赖：api() 负责 GET 与登录；DELETE 用独立的 apiRaw()。
// ===========================================================================
let logTimer=null, logSince=0, logPaused=false, logLevel=2;
const LEVEL_CHAR=['V','D','I','W','E'];

// 支持任意 HTTP 方法的轻量请求（主要为 DELETE 清空日志），沿用统一 token 与错误处理
async function apiRaw(path, method){
  try{
    const headers={'X-Auth-Token':authToken,'X-Requested-With':'MOSS-Admin'};
    const r=await fetch(apiBase+path,{method,headers});
    if(r.status===401 && await ensureLogin()) return apiRaw(path,method);
    const j=await r.json();
    if(j.ok===false){toast('失败：'+(j.message||'未知错误'));return null;}
    return j;
  }catch(e){toast('连接失败');return null;}
}

// 渲染一条日志为 DOM 节点（文本用 textContent，杜绝 HTML 注入）
function appendLogRow(entry){
  const term=$('logTerminal');
  if(term.querySelector('.log-empty')) term.innerHTML='';
  const row=document.createElement('div');
  const lv=LEVEL_CHAR[entry.lvl]||'I';
  row.className='log-row lv-'+lv;
  const ln=document.createElement('span'); ln.className='ln'; ln.textContent=entry.seq;
  const lvEl=document.createElement('span'); lvEl.className='lv'; lvEl.textContent=lv;
  const tx=document.createElement('span'); tx.className='tx'; tx.textContent=entry.msg||'';
  row.append(ln,lvEl,tx);
  term.appendChild(row);
  // 仅当用户原本就在底部附近时自动滚动，避免打断历史查看
  const nearBottom=term.scrollHeight-term.scrollTop-term.clientHeight<40;
  if(nearBottom) term.scrollTop=term.scrollHeight;
}

async function pollRuntimeLog(){
  if(logPaused) return;
  try{
    const headers={'X-Auth-Token':authToken,'X-Requested-With':'MOSS-Admin'};
    const r=await fetch(apiBase+'/api/runtime-log?since='+logSince+'&level='+logLevel+'&limit=200',{headers});
    if(r.status===401){ if(await ensureLogin()) return pollRuntimeLog(); return; }
    const j=await r.json();
    if(j.ok===false) return;
    (j.entries||[]).forEach(appendLogRow);
    // 即使过滤后无新行，也要推进游标，避免重复拉取已被过滤的条目
    logSince=Math.max(logSince, j.latest||0);
    $('logCount').textContent='缓冲 '+(j.count||0)+' 条';
    setLogLive(true);
  }catch(e){ setLogLive(false); }
}

function setLogLive(on){
  $('logLiveDot').classList.toggle('off',!on);
  $('logLiveText').textContent=logPaused?'已暂停':(on?'接收中':'连接中断');
}

function startLogPolling(){
  if(logTimer) return;
  // 进入面板时重置游标，展示当前缓冲快照；之后增量
  logSince=0;
  $('logTerminal').innerHTML='<div class="log-empty">读取日志缓冲…</div>';
  pollRuntimeLog();
  logTimer=setInterval(pollRuntimeLog,2000);
}

function stopLogPolling(){
  if(logTimer){clearInterval(logTimer);logTimer=null;}
  setLogLive(false);
}

// 级别筛选：切换后清空并按新阈值全量重拉
$('logLevelSeg').addEventListener('click',e=>{
  const btn=e.target.closest('[data-level]');
  if(!btn)return;
  logLevel=parseInt(btn.dataset.level,10);
  $('logLevelSeg').querySelectorAll('button').forEach(b=>b.setAttribute('aria-pressed',String(b===btn)));
  if(logTimer) startLogPolling(); // 重置游标全量重拉
});

// 暂停/继续：暂停只停轮询，不清空已显示内容
$('logPauseBtn').onclick=()=>{
  logPaused=!logPaused;
  const b=$('logPauseBtn');
  b.textContent=logPaused?'▶ 继续':'⏸ 暂停';
  b.setAttribute('aria-pressed',String(logPaused));
  setLogLive(!logPaused);
};

// 清空：调用 DELETE 接口，前端同步清空显示
$('logClearBtn').onclick=async()=>{
  const j=await apiRaw('/api/runtime-log','DELETE');
  if(!j)return;
  $('logTerminal').innerHTML='<div class="log-empty">日志已清空，等待新日志…</div>';
  $('logCount').textContent='缓冲 0 条';
  logSince=0;
  toast('日志已清空');
};

// 审计日志：手动刷新，读取既有 /api/logs（操作记录 + MCP 调用）
$('auditRefreshBtn').onclick=async()=>{
  const j=await api('/api/logs'); if(!j)return;
  const term=$('auditTerminal');
  if(term.querySelector('.log-empty')) term.innerHTML='';
  else term.innerHTML='';
  const rows=[];
  (j.logs||[]).forEach(x=>rows.push({t:x.t,title:x.action||x.event||'操作',detail:x.detail||'',ok:x.ok!==false}));
  (j.mcp||[]).forEach(x=>rows.push({t:x.t,title:x.tool||'MCP',detail:x.detail||'',ok:x.ok!==false}));
  rows.sort((a,b)=>(b.t||0)-(a.t||0));
  if(rows.length===0){term.innerHTML='<div class="log-empty">暂无操作记录</div>';return;}
  rows.forEach(x=>{
    const row=document.createElement('div');
    row.className='log-row '+(x.ok?'lv-I':'lv-E');
    const ln=document.createElement('span'); ln.className='ln'; ln.textContent=x.t!=null?((x.t/1000)|0)+'s':'—';
    const lv=document.createElement('span'); lv.className='lv'; lv.textContent=x.ok?'·':'!';
    const tx=document.createElement('span'); tx.className='tx';
    tx.textContent=(x.title||'')+(x.detail?' — '+x.detail:'');
    row.append(ln,lv,tx); term.appendChild(row);
  });
  term.scrollTop=0;
};
let effect='auto', axis='h', dir=1, red=0, ledTouched=0;
let ledTarget='main', ledState=null;
let miscLoaded=false, orient=0, timeTouched=0, mqttLoaded=false, displayInfo=null;

// ---- 日夜主题切换 ----
const THEME_KEY = 'moss550w.theme';
function applyTheme(theme){
  const isLight=theme==='light';
  document.body.classList.toggle('light',isLight);
  const btn=$('dimBtn');
  btn.querySelector('span').textContent=isLight?'☾':'☀';
  btn.title=isLight?'切换到夜间模式':'切换到日间模式';
  btn.setAttribute('aria-label',btn.title);
  btn.setAttribute('aria-pressed',String(isLight));
  try{localStorage.setItem(THEME_KEY,isLight?'light':'dark')}catch(e){}
}
$('dimBtn').onclick=()=>applyTheme(document.body.classList.contains('light')?'dark':'light');
let savedTheme='dark';
try{savedTheme=localStorage.getItem(THEME_KEY)||'dark'}catch(e){}
applyTheme(savedTheme);

// ---- MOSS 之眼：随设备状态切换 ----
// idle=慢转 · busy=快转（聆听/说话/播报） · sky=天眼推流强红光 · off=离线熄灭
function setEye(mode){
  const eye = $('mossEye');
  eye.classList.toggle('sky', mode==='sky');
  eye.classList.toggle('busy', mode==='busy');
  eye.classList.toggle('off', mode==='off');
}

// ---- 固定顶栏：滚动超过 24px 收缩成紧凑条 ----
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
  $('ipText').textContent = host ? ('LINKED · ' + host) : 'LINK PENDING · 正在建立链接…';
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
// 天眼观看页地址：由 /api/status 的 skyeye_url 推导后缓存，供自动弹窗复用
const SKY_POP_KEY = 'moss550w.skyAutoPop';
let skyViewerUrl = '';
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
let otaPollTimer=null;
async function refreshOtaStatus(){
  const s=await api('/api/ota/status'); if(!s)return;
  $('otaCurrent').textContent=(s.current_version||'—')+' · '+(s.running_partition||'—');
  $('otaTarget').textContent=s.target_partition||'—';
  $('otaRollback').hidden=!s.rollback_available;
  const p=Math.max(0,Math.min(100,s.percent||0)); $('otaProgress').style.width=p+'%';
  $('otaStatus').textContent=s.active?`升级中 ${p}%（${Math.round((s.written||0)/1024)} / ${Math.round((s.total||0)/1024)} KB）`:s.last_error?('最近错误：'+s.last_error):'设备已就绪';
  if(s.active&&!otaPollTimer) otaPollTimer=setInterval(refreshOtaStatus,700);
  if(!s.active&&otaPollTimer){clearInterval(otaPollTimer);otaPollTimer=null;}
}
function otaHeaders(){return {'X-Auth-Token':authToken,'X-Requested-With':'MOSS-Admin','X-OTA-Force':$('otaForce').checked?'1':'0'};}
async function otaEnsureLogin(){if(authToken)return true;return await ensureLogin();}
$('otaUpload').onclick=async()=>{
  const file=$('otaFile').files[0]; if(!file){toast('请先选择 .bin 固件');return;} if(!await otaEnsureLogin())return;
  const x=new XMLHttpRequest(); x.open('POST',apiBase+'/api/ota/upload');
  Object.entries(otaHeaders()).forEach(([k,v])=>x.setRequestHeader(k,v)); x.setRequestHeader('Content-Type','application/octet-stream');
  x.upload.onprogress=e=>{if(e.lengthComputable)$('otaProgress').style.width=Math.round(e.loaded/e.total*100)+'%';};
  x.onload=()=>{let j={};try{j=JSON.parse(x.responseText)}catch{} if(x.status===200){toast(j.message||'固件写入成功，设备即将重启');$('otaStatus').textContent='等待设备重启…';setTimeout(()=>location.reload(),12000);}else toast('升级失败：'+(j.message||x.status));refreshOtaStatus();};
  x.onerror=()=>toast('上传失败：请检查设备连接'); x.send(file); otaPollTimer=setInterval(refreshOtaStatus,700);
};
$('otaDownload').onclick=async()=>{
  const url=$('otaUrl').value.trim(); if(!url.startsWith('http://')){toast('请输入 http:// 固件地址');return;} if(!await otaEnsureLogin())return;
  const headers=otaHeaders(); headers['Content-Type']='application/json';
  try{const r=await fetch(apiBase+'/api/ota/url',{method:'POST',headers,body:JSON.stringify({url})});const j=await r.json();if(!r.ok||j.ok===false)throw Error(j.message||r.status);toast(j.message||'已开始下载');otaPollTimer=setInterval(refreshOtaStatus,700);}catch(e){toast('下载失败：'+e.message);}
};
$('otaRollback').onclick=async()=>{if(!confirm('确定回滚到上一版本并重启？'))return;const j=await api('/api/ota/rollback',{});if(j)toast(j.message||'正在回滚');};
function setConn(online){
  $('connBadge').classList.toggle('off',!online);
  $('connLabel').textContent = online?'在线':'离线';
  setEye(online ? 'idle' : 'off');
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
  if(!window.__otaStatusLoaded){window.__otaStatusLoaded=true;refreshOtaStatus();}
  if(!wwLoaded) loadWakeWord();
  if(!miscLoaded){ miscLoaded=true; loadDisplay(); loadMqtt(); loadTime(); loadFaceFollow(); loadSkyQuality(); loadMotorInfo(); }
  // 追踪/时间/MQTT/人脸跟随状态每 5 次轮询刷新一次（约 10 秒），避免频繁请求
  if((window.__pollCount=(window.__pollCount||0)+1)%5===0){ loadTrack(); loadTime(); loadMqtt(); loadFaceFollow(); loadMotorInfo(); }
  $('devState').textContent = STATE_NAMES[s.device_state] ?? ('状态 '+s.device_state);
  $('voice').textContent = s.voice_detected?'检测中':'无';
  $('ip').textContent = s.ip;
  if(!apiBase) $('ipText').textContent = 'LINKED · ' + s.ip + ' · :8080';
  $('board').textContent = s.board;

  // MOSS 之眼状态：天眼推流 > 对话（聆听/说话/播报） > 空闲
  const st = s.device_state;
  if(s.skyeye) setEye('sky');
  else if(st===5 || st===6 || st===7) setEye('busy');
  else setEye('idle');

  // 系统与版本
  const v=s.version||{}, sy=s.system||{};
  $('fwVer').textContent = v.firmware||'—';
  $('hwVer').textContent = v.hardware||'—';
  $('chip').textContent = sy.chip||'—';
  $('idfVer').textContent = v.idf||'—';
  $('flashInfo').textContent = sy.flash_mb ? (sy.flash_mb+' MB') : '—';
  $('psramInfo').textContent = sy.psram ? ('可用 '+(sy.psram_free_kb??0)+' KB') : '无 PSRAM';
  $('cpuCores').textContent = sy.cores ?? '—';
  $('chipRevision').textContent = sy.chip_revision ?? '—';
  $('heap').textContent = (sy.heap_free_kb??0)+' KB';
  $('uptime').textContent = sy.uptime||'—';
  $('rssi').textContent = sy.wifi_rssi ? (sy.wifi_rssi+' dBm') : '未连接';
  $('minHeap').textContent = (sy.heap_min_kb??0)+' KB';

  // ---- 功耗电量圆形仪表盘 ----
  // 数据来自 /api/status 的 battery{level,charging,discharging,mv}；无电流字段，
  // 因此不虚构功率数字，电压/状态/阵营三行读数全部使用真实字段。
  const b=s.battery||{}, lvl=Math.max(0,Math.min(100, b.level??0));
  const gauge=$('batGauge');

  // 刻度环只在首次绑定时生成（48 格，每 6 格一根主刻度）
  if(!$('gTicks').childNodes.length){
    const ns='http://www.w3.org/2000/svg', frag=document.createDocumentFragment();
    for(let i=0;i<48;i++){
      const major=(i%6===0), r1=major?53:55, r2=59;
      const a=(i/48)*Math.PI*2 - Math.PI/2;   // 从 12 点方向顺时针
      const ln=document.createElementNS(ns,'line');
      ln.setAttribute('x1',(60+Math.cos(a)*r1).toFixed(2));
      ln.setAttribute('y1',(60+Math.sin(a)*r1).toFixed(2));
      ln.setAttribute('x2',(60+Math.cos(a)*r2).toFixed(2));
      ln.setAttribute('y2',(60+Math.sin(a)*r2).toFixed(2));
      ln.setAttribute('class', major?'g-tick major':'g-tick');
      frag.appendChild(ln);
    }
    $('gTicks').appendChild(frag);
  }

  // 电量弧：dashoffset = 周长 × (1 - 百分比)
  const CIRC=2*Math.PI*46;
  $('batArc').style.strokeDashoffset = (CIRC*(1-lvl/100)).toFixed(2);
  $('batPct').textContent = lvl;                // 中心大数只放数值，单位由 .g-unit 呈现
  gauge.classList.toggle('low', lvl>15 && lvl<=30);
  gauge.classList.toggle('critical', lvl<=15);
  gauge.classList.toggle('charging', !!b.charging);

  // 电压读数按阈值着色（3S 锂电：满 ≈12.6V，亏电 ≈10.5V）
  const mv=b.mv??0, voltEl=$('batMv');
  voltEl.textContent = (mv/1000).toFixed(2)+' V';
  voltEl.className = 'pv'+(mv>0 && mv<10500?' bad':(mv>0 && mv<11400?' warn':''));

  // 状态与阵营
  const statEl=$('batStat');
  statEl.textContent = b.charging?'充电中':(b.discharging?'放电中':(mv>0?'待机':'未检测'));
  statEl.className = 'pv'+(b.charging?' warn':'');
  $('batCell').textContent = mv>0?'3S Li-ion':'—';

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
    // 缓存观看页地址，供「开启天眼」自动弹大窗使用
    const viewerUrl=streamUrl.replace(/\/stream$/,'/');
    skyViewerUrl=viewerUrl;
    const snapshotUrl=streamUrl.replace(/\/stream$/,'/snapshot');
    $('skyTip').textContent=(running?'推流中：':'推流地址：')+streamUrl+' · 客户端 '+(s.skyeye_clients??0);
    preview.classList.toggle('hidden',!running);
    $('skyStandby').classList.toggle('hidden',running);   // 待机屏与实时画面互斥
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
    lc = l.sub_override ? (l.sub_color||'#00e5ff') : '#00e5ff';
    lp = l.sub_override ? (l.sub_period_ms||1000) : 1000;
    lb = l.sub_brightness ?? l.brightness ?? 255;
  }else{
    le = l.effect||'auto';
    lc = l.color||'#00e5ff';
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

// ---- 云台对准阈值（双轴对准后自动停转，阈值可调 0.05°~2.0°）----
let alignTouched=0;
async function loadMotorInfo(){
  const m = await api('/api/motor'); if(!m) return;
  if(Date.now()-alignTouched>6000 && document.activeElement!==$('alignThr')){
    const th = m.align_threshold_deg ?? 0.25;
    $('alignThr').value = Math.round(th*100);
    $('alignThrVal').textContent = th.toFixed(2)+'°';
  }
}
$('alignThr').oninput=e=>{ alignTouched=Date.now(); $('alignThrVal').textContent=(+e.target.value/100).toFixed(2)+'°'; };
$('alignThr').onchange=e=>{
  alignTouched=Date.now();
  api('/api/motor',{align_threshold_deg:+e.target.value/100})?.then(j=>{
    if(j){ toast('对准阈值已设为 '+(+e.target.value/100).toFixed(2)+'°'); }
  });
};

// ---- 天眼五档清晰度 ----
const SKY_Q_LABEL=['极速','流畅','跟随同档','高清','超清'];
async function loadSkyQuality(){
  const s = await api('/api/skyeye'); if(!s) return;
  const q = s.preset ?? 1;
  setSeg('skyQualitySeg','data-q',q);
  const eff = s.effective_fps ?? 0;
  $('skyQVal').textContent = (s.preset_label || SKY_Q_LABEL[q] || '—')
    + (s.running ? (' · ' + (eff>0 ? eff+'fps' : '无人观看自动停采')) : '');
}
$('skyQualitySeg').onclick=e=>{
  const b=e.target.closest('button'); if(!b) return;
  const q=+b.dataset.q; setSeg('skyQualitySeg','data-q',q);
  api('/api/skyeye',{preset:q})?.then(j=>{
    if(j){ toast('清晰度已切换：'+(j.preset_label||SKY_Q_LABEL[q])); loadSkyQuality(); }
  });
};

// ---- 天眼 / 重启 ----
// 自动弹窗偏好：默认开启，存 localStorage；关闭后只在卡片内嵌预览
const skyPopBox=$('skyAutoPop');
skyPopBox.checked = localStorage.getItem(SKY_POP_KEY) !== '0';
skyPopBox.onchange = () => localStorage.setItem(SKY_POP_KEY, skyPopBox.checked ? '1' : '0');

// 观看页地址：优先用状态接口推导的地址；设备端托管时回退到当前站点根
function viewerPageUrl(){
  if(skyViewerUrl) return skyViewerUrl;
  return /^https?:$/.test(location.protocol) ? location.origin + '/' : '';
}

$('skyBtn').onclick=()=>{
  const start=$('skyBtn').textContent==='开启天眼';
  // 关键点：window.open 必须在点击的同步调用栈内执行，放到 fetch 回调里会被弹窗拦截器拦下。
  // 因此先同步开一个占位窗（带加载提示），启动成功后再写入观看页；失败则关掉，不留空白页。
  let pup=null;
  if(start && skyPopBox.checked){
    try{
      pup=window.open('about:blank','_blank');
      if(pup){
        pup.document.write('<!doctype html><meta charset="utf-8"><title>MOSS 天眼</title>'
          + '<body style="margin:0;background:#04070d;color:#00e5ff;'
          + 'font:14px/1.6 ui-monospace,monospace;display:flex;align-items:center;'
          + 'justify-content:center;height:100vh;letter-spacing:2px">MOSS 天眼 · 正在建立链路…</body>');
        pup.document.close();
      }
    }catch(e){ pup=null; }
  }
  api('/api/skyeye',{start})?.then(j=>{
    if(!j){ if(pup) try{pup.close()}catch(e){} return; }
    if(pup){
      const url=viewerPageUrl();
      if(url){
        try{
          pup.opener=null;          // 断开 opener，防止观看页反向操纵后台
          pup.location.replace(url); // 用 replace，历史里不留 about:blank
        }catch(e){}
      }else{
        try{pup.close()}catch(e){}   // 无可用地址时不留空白页
      }
    }
    // 被拦截时给出明确提示，用户仍可点「直播页」手动打开
    toast(start
      ? (pup ? '天眼已开启 · 观看页已弹出'
             : (skyPopBox.checked ? '天眼已开启 · 弹窗被拦截，请点「直播页」' : '天眼已开启'))
      : '天眼已关闭');
  });
};
$('rebootBtn').onclick=()=>{
  if(!confirm('确定重启设备？当前对话与推流会中断。'))return;
  api('/api/reboot',{})?.then(j=>j&&toast('正在重启…'));
};
// 恢复出厂：需手动输入 FACTORY 二次确认，防误触；后端还会再校验一次
$('factoryResetBtn').onclick=()=>{
  const answer=prompt(
    '恢复出厂会清空所有 MOSS 自定义配置（后台口令、唤醒词、云台、相机、时间、MQTT、屏幕），'
    + '并把后台口令恢复为 moss-550w。\n'
    + 'Wi-Fi 配网与小智云端绑定会保留，设备随后自动重启。\n\n'
    + '请输入 FACTORY 确认：'
  );
  if(answer!=='FACTORY')return;
  const btn=$('factoryResetBtn');
  btn.disabled=true; btn.textContent='正在恢复出厂…';
  api('/api/factory/reset',{confirm:'FACTORY'})?.then(j=>{
    if(!j){ btn.disabled=false; btn.textContent='恢复出厂设置'; return; }
    localStorage.removeItem(TOKEN_KEY); // 口令已回默认，丢弃旧会话 token
    $('factoryTip').textContent='正在清空配置并重启，稍后用默认口令 moss-550w 重新登录…';
    toast('正在恢复出厂设置，设备即将重启');
  });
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

// ---- OLED 屏幕方向 / 熄屏 / 屏幕+灯光总开关 ----
let displayTouched=0;
async function loadDisplay(){
  const d = await api('/api/display'); if(!d) return;
  displayInfo=d;
  orient = d.orientation ?? 1;
  setSeg('orientSeg','data-o',orient);
  const sec = d.idle_timeout_sec ?? 30;
  if(Date.now()-displayTouched>6000){
    $('idleTimeout').value = Math.min(300, sec);
    $('idleTimeoutVal').textContent = sec===0 ? '常亮' : (sec>=300 ? '300 秒+' : sec+' 秒');
    $('masterAv').checked = d.master_on !== false;
  }
  if(!d.oled) $('displayTip').textContent='未检测到 OLED（或初始化失败），方向/熄屏设置不可用；总开关仍可控制灯光。';
}
function postDisplay(){
  displayTouched=Date.now();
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
$('masterAv').onchange=e=>{
  const on=e.target.checked;
  api('/api/display',{master_on:on})?.then(j=>{
    if(j){ toast(on ? '已开启屏幕与全部灯光' : '已关闭屏幕与全部灯光（重启保持）'); loadDisplay(); }
    else { e.target.checked=!on; }
  });
};

// ---- 人脸跟随（PC 回传坐标 -> 设备端闭环）----
function ffSlider(id,valId,fmt){
  $(id).addEventListener('input',()=>{ $(valId).textContent=fmt(+$(id).value); });
}
ffSlider('ffKp','ffKpVal',v=>v.toFixed(2));
ffSlider('ffKd','ffKdVal',v=>v.toFixed(2));
ffSlider('ffLost','ffLostVal',v=>String(v));
ffSlider('ffFps','ffFpsVal',v=>String(v));
let ffTouched=0;
async function loadFaceFollow(){
  const f = await api('/api/face-follow'); if(!f) return;
  const live=!!f.running;
  $('ffState').classList.toggle('live',live);
  $('ffStateTxt').textContent = live
    ? (f.client_connected ? (f.has_face ? '跟随中 · 已锁定人脸' : '已连接 · 等待人脸') : '服务运行中 · 等待 PC 连接')
    : '未开启';
  $('ffUrl').textContent = 'moss-follow.local:18180（'+(f.url||'—')+'）';
  if(Date.now()-ffTouched>6000){
    $('ffKp').value = f.kp ?? 2.4; $('ffKpVal').textContent = (+(f.kp ?? 2.4)).toFixed(2);
    $('ffKd').value = f.kd ?? 0.16; $('ffKdVal').textContent = (+(f.kd ?? 0.16)).toFixed(2);
    $('ffLost').value = f.lost_frames ?? 6; $('ffLostVal').textContent = String(f.lost_frames ?? 6);
    $('ffFps').value = f.preview_fps ?? 5; $('ffFpsVal').textContent = String(f.preview_fps ?? 5);
    $('ffTilt').checked = f.tilt_enabled !== false;
  }
  $('ffTip').textContent = '状态：'+(live ? ('运行中 · 丢脸 '+(f.missed??0)+'/'+(f.lost_frames??6)+' 帧 · 角度 '+(f.angle_h??0).toFixed(1)+'° / '+(f.angle_v??0).toFixed(1)+'°')
                                   : '未运行（与天眼推流 / 人形追踪互斥）')
    + ' · 参数版本 v'+(f.config_version??1);
}
$('ffStart').onclick=()=>api('/api/face-follow',{start:true})?.then(j=>{
  if(j){ toast('人脸跟随服务已启动'); loadFaceFollow(); }
  else { toast('启动失败：请先关闭天眼或人形追踪'); loadFaceFollow(); }
});
$('ffStop').onclick=()=>api('/api/face-follow',{start:false})?.then(j=>{
  if(j){ toast('人脸跟随服务已停止'); loadFaceFollow(); }
});
$('ffApply').onclick=()=>{
  ffTouched=Date.now();
  api('/api/face-follow',{
    kp:+$('ffKp').value, kd:+$('ffKd').value,
    lost_frames:+$('ffLost').value, preview_fps:+$('ffFps').value,
    tilt_enabled:$('ffTilt').checked
  })?.then(j=>{ if(j){ toast('跟随参数已保存并生效'); loadFaceFollow(); } });
};
$('ffReset').onclick=()=>{
  if(!confirm('恢复人脸跟随即出厂默认参数？')) return;
  api('/api/face-follow',{reset:true})?.then(j=>{ if(j){ toast('已恢复默认参数'); ffTouched=0; loadFaceFollow(); } });
};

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
