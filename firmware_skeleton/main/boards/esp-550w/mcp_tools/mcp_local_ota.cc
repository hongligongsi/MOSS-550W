// ============================================================================
// 文件：mcp_tools/mcp_local_ota.cc
// 模块：本地 OTA MCP 工具（3 个）
// 职责：注册 self.LocalOTA.start/stop；start 需二次确认，开启时关闭天眼避免端口冲突；
//       真正启动独立 esp_http_server 托管精简 OTA 上传页，注册 POST /upload（esp_ota 写入）、
//       GET /Now（当前固件信息 JSON）、GET /status（OTA 运行状态）。
// 依据：反编译 FUN_4201b954 与日志 "需要再次询问是否'确认'开启本地OTA服务"；
//       mDNS moss-ota.local；V2.0 更新日志的本地 OTA + 固件回滚能力。
// 依赖：esp_http_server.h、esp_ota.h、esp_ota_ops.h、esp_partition.h、
//       esp_system.h、mdns.h、esp_netif.h、cJSON.h、mcp_server.h、mcp_skyeye.h。
// ============================================================================
#include "mcp_local_ota.h"
#include "mcp_server.h"
#include "mcp_skyeye.h"
#include "mcp_error.h"
#include "../mcp_logic.h"
#include "../mcp_log.h"
#include "../config.h"   // 统一版本定义 FW_VERSION / ESP550W_HW_VERSION
#include "../ota_logic.h"
#include "../action_guard.h"

#include <esp_log.h>
#include <esp_http_server.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_app_format.h>
#include <esp_system.h>
#include <esp_netif.h>
// IDF v6 将 mbedtls 的 sha256.h 移入 private 目录；改用通用的 md.h 接口
// （与 mcp_syskey.cc 一致），跨 IDF 版本稳定。
#include <mbedtls/md.h>
// ESP-IDF v6 已移除独立 mdns 组件：默认关闭，用 IP 访问；定义 CONFIG_ESP_550W_HAS_LEGACY_MDNS=1 可启用
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
#include <mdns.h>
#endif
#include <cJSON.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#define TAG "McpLocalOta"

// V2.1 激活看门狗：受限模式下拒绝所有非激活 MCP 工具调用
extern "C" bool IsRestrictedMode();
extern "C" const char* GetRestrictedReason();
#define CHECK_RESTRICTED() if (IsRestrictedMode()) return std::string(GetRestrictedReason());

namespace {

// 当前固件元数据（编译时自动注入，若无则用 config.h 的统一常量）
#ifndef FW_PROJECT_NAME
#define FW_PROJECT_NAME OTA_PROJECT_NAME
#endif
#ifndef FW_VERSION
#define FW_VERSION "2.1"
#endif
#ifndef FW_DATE
#define FW_DATE __DATE__
#endif
#ifndef FW_TIME
#define FW_TIME __TIME__
#endif

// ---------------------------------------------------------------------------
// 精简 OTA 上传页：单文件选择 + 进度条 + 自动重启
// 不依赖任何外部 CDN，保证 ESP32 内嵌即可运行。
// ---------------------------------------------------------------------------
constexpr const char* kOtaHtml = R"OTA_HTML(<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MOSS 550W · 本地 OTA</title>
<style>
/* MOSS 550W HUD 风：深空黑底 + 天眼红标题 + 荧光青交互，与设备后台/配网页同一视觉语言。
   仅替换样式；下方 DOM id 与上传/回滚脚本保持原样，避免功能回归。 */
:root{color-scheme:dark;
  --bg:#04070d;--card:#0a111b;--card-2:#0c1522;
  --ink:#d9e6f2;--ink-2:#7f93a8;--ink-3:#43566a;
  --line:rgba(0,229,255,.15);--line-2:rgba(0,229,255,.34);
  --red:#ff3b3b;--cyan:#00e5ff;--green:#2ee6a8;
  --mono:ui-monospace,"SF Mono",Consolas,"Courier New",monospace}
*{box-sizing:border-box}
body{margin:0;color:var(--ink);font:14px -apple-system,"PingFang SC","Microsoft YaHei",sans-serif;
  min-height:100vh;display:grid;place-items:center;padding:24px;
  background:
    repeating-linear-gradient(0deg,rgba(0,229,255,.025) 0 1px,transparent 1px 40px),
    repeating-linear-gradient(90deg,rgba(0,229,255,.025) 0 1px,transparent 1px 40px),
    radial-gradient(900px 420px at 80% -10%,rgba(255,59,59,.08),transparent 60%),
    radial-gradient(700px 380px at 10% 12%,rgba(0,229,255,.06),transparent 60%),
    var(--bg)}
/* 卡面四角 HUD 括号，呼应后台卡片 */
.box{position:relative;background:linear-gradient(180deg,var(--card),var(--card-2));
  border:1px solid var(--line);border-radius:4px;padding:28px;max-width:420px;width:100%;
  box-shadow:0 0 0 1px rgba(0,0,0,.3),0 10px 30px rgba(0,0,0,.4)}
.box::before,.box::after{content:"";position:absolute;width:13px;height:13px;pointer-events:none}
.box::before{top:-1px;left:-1px;border-top:2px solid var(--line-2);border-left:2px solid var(--line-2)}
.box::after{bottom:-1px;right:-1px;border-bottom:2px solid var(--line-2);border-right:2px solid var(--line-2)}
h1{font-family:var(--mono);font-size:1.15rem;letter-spacing:1px;margin:0 0 4px;
  color:var(--red);text-shadow:0 0 16px rgba(255,59,59,.4)}
.sub{color:var(--ink-2);font-family:var(--mono);font-size:.7rem;letter-spacing:.5px;margin-bottom:20px}
.info{background:rgba(0,229,255,.05);border:1px solid var(--line);border-radius:4px;
  padding:14px;margin-bottom:16px;font-family:var(--mono);font-size:.72rem;line-height:1.7;color:var(--ink-2)}
.info p{margin:4px 0}
.info b{color:var(--cyan);font-weight:600}
.drop{border:1px dashed var(--line-2);border-radius:4px;padding:28px;text-align:center;cursor:pointer;
  transition:.2s;margin-bottom:14px;font-family:var(--mono);color:var(--ink-2);letter-spacing:.5px}
.drop:hover,.drop.active{border-color:var(--cyan);background:rgba(0,229,255,.06);color:var(--cyan)}
#file{display:none}
.btn{display:block;width:100%;padding:12px;border:1px solid var(--cyan);border-radius:4px;
  background:rgba(0,229,255,.1);color:var(--cyan);font-family:var(--mono);
  font-weight:600;font-size:.82rem;letter-spacing:1px;cursor:pointer;transition:.15s}
.btn:hover:not(:disabled){background:rgba(0,229,255,.2);box-shadow:0 0 18px rgba(0,229,255,.2)}
.btn:disabled{border-color:var(--ink-3);background:rgba(255,255,255,.03);color:var(--ink-3);cursor:not-allowed}
.btn.danger{border-color:var(--red);background:rgba(255,59,59,.1);color:var(--red)}
.btn.danger:hover:not(:disabled){background:rgba(255,59,59,.2);box-shadow:0 0 18px rgba(255,59,59,.2)}
.bar{height:6px;background:rgba(0,0,0,.4);border:1px solid var(--line);border-radius:3px;overflow:hidden;margin-top:14px}
.bar>i{display:block;height:100%;background:linear-gradient(90deg,var(--cyan),var(--green));width:0;
  transition:width .3s;box-shadow:0 0 12px var(--cyan)}
.msg{margin-top:14px;padding:10px;border:1px solid var(--line);border-radius:4px;
  font-family:var(--mono);font-size:.72rem;display:none}
.msg.ok{border-color:rgba(46,230,168,.4);background:rgba(46,230,168,.08);color:var(--green);display:block}
.msg.err{border-color:rgba(255,59,59,.4);background:rgba(255,59,59,.08);color:var(--red);display:block}
</style></head>
<body><div class="box">
<h1>MOSS 550W · 本地 OTA</h1>
<div class="sub">上传 .bin 固件进行本地升级（HTTP 明文，仅局域网）</div>
<div class="info" id="fwInfo">加载当前固件信息…</div>
<label class="drop" for="file" id="drop">📦 点击或拖拽选择固件 .bin 文件<input type="file" id="file" accept=".bin"></label>
<button class="btn" id="up" disabled>上传更新</button>
<button class="btn danger" id="rb" style="display:none;margin-top:10px" disabled>回滚到上一版本</button>
<div class="bar"><i id="prg"></i></div>
<div class="msg" id="msg"></div>
</div>
<script>
const $=id=>document.getElementById(id);
let file=null;
const drop=$('drop'),f=$('file');
['dragover','dragenter'].forEach(e=>drop.addEventListener(e,ev=>{ev.preventDefault();drop.classList.add('active')}));
['dragleave','dragend','drop'].forEach(e=>drop.addEventListener(e,ev=>{ev.preventDefault();drop.classList.remove('active')}));
drop.addEventListener('drop',ev=>{file=ev.dataTransfer.files[0];drop.textContent='📦 '+file.name+' ('+(file.size/1024/1024).toFixed(2)+' MB)';$('up').disabled=false});
f.addEventListener('change',()=>{file=f.files[0];drop.textContent='📦 '+file.name+' ('+(file.size/1024/1024).toFixed(2)+' MB)';$('up').disabled=false});
fetch('/Now').then(r=>r.json()).then(d=>{
  $('fwInfo').innerHTML=`<p>当前分区: <b>${d.ota_slot||'?'}</b> · 偏移 0x${(d.address||0).toString(16)}</p>`+
    `<p>固件名称: <b>${d.project_name||'?'}</b>　版本: <b>${d.version||'?'}</b></p>`+
    `<p>编译时间: ${d.date||'?'} ${d.time||'?'}</p>`+
    `<p>通道: <b>${d.channel||'?'}</b> · 目标分区容量: ${Math.round((d.target_size||0)/1024)} KB</p>`;
  if(d.rollback_available){ $('rb').style.display='block'; $('rb').disabled=false; }
}).catch(()=>$('fwInfo').innerHTML='<p style="color:#ff4d6a">⚠ 无法读取固件信息，请确认设备正常运行</p>');
function poke(){const iv=setInterval(()=>{fetch('/status').then(r=>{if(r.ok)return;clearInterval(iv);show('🔄 设备已重启，页面即将刷新…','ok');setTimeout(()=>location.reload(true),2000);}).catch(()=>{clearInterval(iv);show('🔄 设备已重启…','ok');setTimeout(()=>location.reload(true),2000);})},1500);}
$('rb').onclick=()=>{
  if(!confirm('确定回滚到上一版本？设备将重启。'))return;
  $('rb').disabled=true;
  fetch('/rollback',{method:'POST'}).then(r=>r.json()).then(d=>{ show(d.ok?'🔄 正在回滚，设备即将重启…':'❌ '+(d.message||'回滚不可用'), d.ok?'ok':'err'); if(d.ok) poke(); else $('rb').disabled=false; })
    .catch(()=>show('❌ 网络错误','err'));
};
$('up').onclick=()=>{
  if(!file)return;
  $('up').disabled=true;const x=new XMLHttpRequest();
  // 上传期间轮询设备端 /status，展示设备真实写入进度（ota_percent）
  const progPoll=setInterval(()=>{fetch('/status').then(r=>r.json()).then(s=>{if(s.ota_active){$('prg').style.width=(s.ota_percent||0)+'%';show('设备写入中 '+s.ota_percent+'%（'+Math.round((s.ota_written||0)/1024)+' / '+Math.round((s.ota_total||0)/1024)+' KB）','ok');}}).catch(()=>{});},400);
  x.open('POST','/upload',true);
  x.upload.onprogress=e=>{if(e.lengthComputable){const p=Math.round(e.loaded/e.total*100);if(!$('prg').style.width||parseInt($('prg').style.width)<=p)$('prg').style.width=p+'%';}};
  x.onload=()=>{clearInterval(progPoll);try{const d=JSON.parse(x.responseText);if(x.status===200){show('✅ '+d.message+'　等待设备重启…','ok');poke();}else show('❌ 上传失败 ('+x.status+') '+(d.message||x.responseText||''),'err');}catch(e){show('❌ 解析响应失败 ('+x.status+')','err');}$('up').disabled=false;};
  x.onerror=()=>{clearInterval(progPoll);show('❌ 网络错误','err');};
  x.send(file);
};
function show(m,t){$('msg').textContent=m;$('msg').className='msg '+t}
</script></body></html>)OTA_HTML";

// OTA 运行时状态
struct OtaCtx {
    httpd_handle_t server = nullptr;    // HTTP 服务句柄
    bool running = false;               // 服务是否启动
    bool mdns_added = false;            // mDNS 服务是否注册成功
    esp_ota_handle_t ota_handle = 0;  // 当前 OTA 写入句柄（0=空闲；IDF v6 起为 uint32_t）
    volatile bool ota_active = false;   // 是否正在执行 OTA 写入
    volatile size_t ota_total = 0;      // 当前 OTA 固件总大小（字节）
    volatile size_t ota_written = 0;    // 已写入字节数
    std::string ota_slot_name;          // 目标 OTA 分区名（ota_0 / ota_1）
    std::string last_error;             // 最近一次失败原因（供 /status 查询）
    std::string last_version;           // 最近一次成功上传的固件版本
    ota_logic::ImageInfo image_info;      // 当前镜像头元数据
    const esp_partition_t* target = nullptr;
    mbedtls_md_context_t sha_ctx{};
    bool sha_ctx_active = false;
    bool verify_sha = false;
    std::string expected_sha256;
};

OtaCtx g_ctx;
std::mutex g_session_mutex;

void SessionAbortLocked() {
    if (g_ctx.ota_handle != 0) {
        esp_ota_abort(g_ctx.ota_handle);
        g_ctx.ota_handle = 0;
    }
    if (g_ctx.sha_ctx_active) {
        mbedtls_md_free(&g_ctx.sha_ctx);
        g_ctx.sha_ctx_active = false;
    }
    g_ctx.ota_active = false;
    g_ctx.ota_written = 0;
    g_ctx.ota_total = 0;
    g_ctx.target = nullptr;
    g_ctx.verify_sha = false;
    g_ctx.expected_sha256.clear();
}

// ---------------------------------------------------------------------------
// 读取可选请求头（不存在时返回 false）
// ---------------------------------------------------------------------------
bool GetHeaderValue(httpd_req_t* req, const char* key, std::string& out) {
    char buf[96];
    if (httpd_req_get_hdr_value_str(req, key, buf, sizeof(buf)) != ESP_OK) return false;
    buf[sizeof(buf) - 1] = '\0';
    out = buf;
    return true;
}

// 从请求体精确读取 len 字节（对超时重试；连接中断返回 false）
bool RecvExact(httpd_req_t* req, char* buf, size_t len) {
    size_t got_total = 0;
    while (got_total < len) {
        int got = httpd_req_recv(req, buf + got_total, len - got_total);
        if (got == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (got <= 0) return false;
        got_total += static_cast<size_t>(got);
    }
    return true;
}

// 当前运行固件版本（优先取应用描述符，回退编译宏）
std::string RunningVersion() {
    const esp_app_desc_t* desc = esp_app_get_description();
    if (desc != nullptr && desc->version[0] != '\0') return std::string(desc->version);
    return std::string(FW_VERSION);
}

// ---------------------------------------------------------------------------
// 工具：统一 JSON 响应（复用 admin_server 模式）
// ---------------------------------------------------------------------------
esp_err_t SendJsonOta(httpd_req_t* req, cJSON* root) {
    char* text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (text == nullptr) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "json alloc failed");
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, text);
    free(text);
    return err;
}

std::string LocalIpStr() {
    esp_netif_t* n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!n) n = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (!n) return "0.0.0.0";
    esp_netif_ip_info_t i;
    if (esp_netif_get_ip_info(n, &i) != ESP_OK) return "0.0.0.0";
    char b[16]; snprintf(b, sizeof(b), IPSTR, IP2STR(&i.ip));
    return std::string(b);
}

// ---------------------------------------------------------------------------
// GET / —— 精简 OTA 上传页
// ---------------------------------------------------------------------------
esp_err_t HandleOtaRoot(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, kOtaHtml);
}

// ---------------------------------------------------------------------------
// GET /Now —— 当前固件信息（原厂页面 onload 自动 fetch 此路由）
// ---------------------------------------------------------------------------
esp_err_t HandleNow(httpd_req_t* req) {
    const esp_partition_t* running = esp_ota_get_running_partition();
    // IDF v6: esp_ota_get_state_partition 需 2 参且返回状态，此处用「下一个可写分区」
    const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);

    cJSON* root = cJSON_CreateObject();
    if (running) {
        cJSON_AddNumberToObject(root, "address", running->address);
        // offset 显示为 0xHEX，保持整型即可
        const char* slot_name = (running->label[0]) ? running->label : "unknown";
        cJSON_AddStringToObject(root, "ota_slot", slot_name);
    } else {
        cJSON_AddNumberToObject(root, "address", 0);
        cJSON_AddStringToObject(root, "ota_slot", "unknown");
    }
    // 目标分区（下一个要刷的）：OTA 分区对（ota_0 / ota_1）交替
    if (target) {
        const char* t = (target->label[0]) ? target->label : "ota_next";
        // 同时告诉用户"下一个要刷到哪个分区"
        cJSON_AddStringToObject(root, "next_slot", t);
    }
    cJSON_AddStringToObject(root, "project_name", FW_PROJECT_NAME);
    cJSON_AddStringToObject(root, "version", RunningVersion().c_str());
    cJSON_AddStringToObject(root, "date", FW_DATE);
    cJSON_AddStringToObject(root, "time", FW_TIME);

    // 自定义 OTA 通道信息：客户端据此确认连的是本复刻板型而非官方云端 OTA
    cJSON_AddStringToObject(root, "channel", OTA_CHANNEL_NAME);
    cJSON_AddStringToObject(root, "board", ESP550W_BOARD_TYPE);
    if (target) cJSON_AddNumberToObject(root, "target_size", target->size);

    // 回滚可用性：当前分区处于 PENDING_VERIFY 说明新固件尚未确认，可回滚到上一版
    bool pending_verify = false;
    if (running) {
        esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
        if (esp_ota_get_state_partition(running, &st) == ESP_OK &&
            st == ESP_OTA_IMG_PENDING_VERIFY) {
            pending_verify = true;
        }
    }
    cJSON_AddBoolToObject(root, "rollback_available", pending_verify);
    return SendJsonOta(req, root);
}

// ---------------------------------------------------------------------------
// GET /status —— OTA 服务运行状态 + 上传进度（前端轮询用）
// ---------------------------------------------------------------------------
esp_err_t HandleOtaStatus(httpd_req_t* req) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "running", g_ctx.running);
    bool active = false;
    size_t written = 0, total = 0;
    LocalOtaSessionProgress(active, written, total);
    cJSON_AddBoolToObject(root, "ota_active", active);

    // 升级进度：前端可在上传期间轮询此接口显示设备端真实写入百分比
    const int percent = total > 0 ? static_cast<int>(written * 100 / total) : 0;
    cJSON_AddNumberToObject(root, "ota_written", static_cast<double>(written));
    cJSON_AddNumberToObject(root, "ota_total", static_cast<double>(total));
    cJSON_AddNumberToObject(root, "ota_percent", percent);
    const std::string slot = LocalOtaSessionSlot();
    const std::string last_error = LocalOtaSessionError();
    cJSON_AddStringToObject(root, "ota_slot", slot.c_str());
    cJSON_AddStringToObject(root, "channel", OTA_CHANNEL_NAME);
    cJSON_AddStringToObject(root, "board", ESP550W_BOARD_TYPE);
    cJSON_AddStringToObject(root, "last_error", last_error.c_str());
    cJSON_AddStringToObject(root, "ip", LocalIpStr().c_str());
    return SendJsonOta(req, root);
}

// CORS 预检：电脑托管页需跨域 POST 固件与自定义 SHA/强制版本请求头。
esp_err_t HandleOtaOptions(httpd_req_t* req) {
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers",
                       "Content-Type, X-OTA-Force, X-Firmware-SHA256");
    httpd_resp_set_hdr(req, "Access-Control-Max-Age", "86400");
    httpd_resp_set_hdr(req, "Content-Length", "0");
    return httpd_resp_send(req, nullptr, 0);
}

// ---------------------------------------------------------------------------
// POST /upload —— 固件上传（HTTP 层）：校验与 esp_ota 写入统一走文件尾部的
//   LocalOtaSession* 会话 API（后台 /api/ota/upload 复用同一套内核），本函数只负责
//   收流与回响应。流程：首 288 字节 → Begin（校验+begin+写头）→ 4KB 循环收/写 →
//   Finish（SHA256/esp_ota_end/切分区）→ 回 JSON → 1 秒后重启。
// ---------------------------------------------------------------------------
// HTTP 状态码 → 原因短语（会话校验失败统一映射）
const char* StatusText(int status) {
    switch (status) {
        case 409: return "409 Conflict";
        case 413: return "413 Payload Too Large";
        case 500: return "500 Internal Server Error";
        case 503: return "503 Service Unavailable";
        default:  return "400 Bad Request";
    }
}

esp_err_t HandleUpload(httpd_req_t* req) {
    if (LocalOtaSessionActive()) {
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
        return httpd_resp_send(req, "OTA already in progress", HTTPD_RESP_USE_STRLEN);
    }

    auto fail = [&](int st, const std::string& msg) -> esp_err_t {
        LocalOtaSessionSetError(msg);
        httpd_resp_set_status(req, StatusText(st));
        // 电脑端托管页跨域推送时浏览器会读这些响应，统一放行
        httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
        return httpd_resp_send(req, msg.c_str(), HTTPD_RESP_USE_STRLEN);
    };

    int content_len = req->content_len;  // HTTPD_DEFAULT_CONFIG 已默认带 Content-Length 解析
    if (content_len < static_cast<int>(ota_logic::kMinImageSize)) {
        return fail(400, "firmware image is too small or Content-Length is missing");
    }

    // 可选请求头：X-OTA-Force: 1（同版本/降级强制）、X-Firmware-SHA256（整包校验）
    bool force = false;
    std::string header_value;
    if (GetHeaderValue(req, "X-OTA-Force", header_value) && header_value == "1") force = true;
    std::string expected_sha256;
    GetHeaderValue(req, "X-Firmware-SHA256", expected_sha256);

    // 先收前 288 字节镜像头（此时尚未擦写分区，校验失败无副作用）
    std::vector<uint8_t> head(ota_logic::kMinImageSize);
    if (!RecvExact(req, reinterpret_cast<char*>(head.data()), head.size())) {
        return fail(400, "connection lost while reading image header");
    }

    std::string err;
    int status = 400;
    if (!LocalOtaSessionBegin(static_cast<size_t>(content_len), head.data(), head.size(),
                              force, expected_sha256,
                              status, err)) {
        return fail(status, err);
    }

    // Begin 完成无副作用校验与分区准备；完整镜像流从头部开始送入会话。
    bool write_ok = LocalOtaSessionWrite(head.data(), head.size());
    size_t remaining = static_cast<size_t>(content_len) - head.size();
    constexpr size_t kChunk = 4096;
    std::vector<uint8_t> buf(kChunk);
    while (write_ok && remaining > 0) {
        int want = static_cast<int>(std::min(kChunk, remaining));
        int got = httpd_req_recv(req, reinterpret_cast<char*>(buf.data()), want);
        if (got == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (got <= 0) { write_ok = false; break; }
        write_ok = LocalOtaSessionWrite(buf.data(), static_cast<size_t>(got));
        remaining -= static_cast<size_t>(got);
        // 每写入约 64KB 打一条进度日志
        bool active = false;
        size_t written = 0, total = 0;
        LocalOtaSessionProgress(active, written, total);
        if (write_ok && (written & 0xFFFF) < kChunk) {
            ESP_LOGI(TAG, "ota progress: %zu / %zu (%.1f%%)",
                     written, total, total ? 100.0 * written / total : 0.0);
        }
    }

    if (!write_ok) {
        size_t written = 0, total = 0;
        LocalOtaSessionProgress(written, total);
        ESP_LOGE(TAG, "upload/write failed at %zu/%zu", written, total);
        LocalOtaSessionAbort();
        return fail(500, "ota write failed or connection lost");
    }

    LocalOtaResult result;
    if (!LocalOtaSessionFinish(status, err, result)) return fail(status, err);

    ESP_LOGI(TAG, "OTA complete: wrote %zu bytes to %s (v%s), restarting in 1s...",
             static_cast<size_t>(content_len), result.slot.c_str(), result.version.c_str());

    // 10. 回 JSON 成功响应 → 1 秒后重启（让 HTTP 响应先发出去）
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "message", "OTA 升级成功，即将自动重启");
    cJSON_AddStringToObject(root, "ota_slot", result.slot.c_str());
    cJSON_AddNumberToObject(root, "address", result.address);
    cJSON_AddStringToObject(root, "project_name", result.project_name.c_str());
    cJSON_AddStringToObject(root, "version", result.version.c_str());
    cJSON_AddStringToObject(root, "date", result.date.c_str());
    cJSON_AddStringToObject(root, "time", result.time.c_str());
    cJSON_AddStringToObject(root, "channel", OTA_CHANNEL_NAME);
    if (!result.sha256.empty()) cJSON_AddStringToObject(root, "sha256", result.sha256.c_str());
    esp_err_t send_rc = SendJsonOta(req, root);

    xTaskCreate([](void*) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }, "ota_restart", 2048, nullptr, 10, nullptr);

    return send_rc;
}

// ---------------------------------------------------------------------------
// POST /rollback —— 回滚到上一个 OTA 分区（需 bootloader 开启 APP_ROLLBACK）
// 仅在当前固件处于 PENDING_VERIFY（尚未确认）时允许，返回后延迟执行并重启。
// ---------------------------------------------------------------------------
esp_err_t HandleRollback(httpd_req_t* req) {
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    bool can_rollback = running != nullptr &&
                        esp_ota_get_state_partition(running, &state) == ESP_OK &&
                        state == ESP_OTA_IMG_PENDING_VERIFY;
    if (!can_rollback) {
        cJSON* root = cJSON_CreateObject();
        cJSON_AddBoolToObject(root, "ok", false);
        cJSON_AddStringToObject(root, "message", "no pending-verify OTA image to roll back");
        httpd_resp_set_status(req, "409 Conflict");
        return SendJsonOta(req, root);
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "message", "rolling back and rebooting");
    esp_err_t rc = SendJsonOta(req, root);

    xTaskCreate([](void*) {
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_ota_mark_app_invalid_rollback_and_reboot();
        esp_restart();   // 回滚 API 返回（失败）时的兜底
    }, "ota_rollback", 2048, nullptr, 10, nullptr);
    return rc;
}

// ---- URI 注册表 ----
httpd_uri_t kOtaUris[] = {
    { "/*",        HTTP_OPTIONS, HandleOtaOptions, nullptr },
    { "/",         HTTP_GET,   HandleOtaRoot,   nullptr },
    { "/Now",      HTTP_GET,   HandleNow,       nullptr },
    { "/upload",   HTTP_POST,  HandleUpload,    nullptr },
    { "/status",   HTTP_GET,   HandleOtaStatus, nullptr },
    { "/rollback", HTTP_POST,  HandleRollback,  nullptr },
};

// ---------------------------------------------------------------------------
// OTA HTTP server 启停（内部实现，供 start/stop MCP 工具调用）
// 端口策略：先试 80（原厂 mDNS: moss-ota.local），失败回退到 8080。
// ---------------------------------------------------------------------------
esp_err_t OtaServerStart() {
    if (g_ctx.running) return ESP_OK;

    // 启动前确保天眼已停（两者抢 80 端口 + OV2640 摄像头资源）
    if (IsSkyEyeRunning()) {
        SetSkyEyeRunning(false);
        ESP_LOGI(TAG, "SkyEye stopped to free port 80 for OTA");
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    // 控制套接字端口需全局唯一（32768 配网 / 32769 后台 / 32770 天眼）
    cfg.ctrl_port = ESP_HTTPD_DEF_CTRL_PORT + 3;
    cfg.max_uri_handlers = 8;          // 5 条业务路由 + OPTIONS + 预留
    cfg.stack_size = 6144;              // esp_ota_write 在回调内执行，栈要够
    cfg.recv_wait_timeout = 30;         // 上传大文件时延长等待（秒）
    cfg.lru_purge_enable = true;

    esp_err_t err = httpd_start(&g_ctx.server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "port 80 busy (0x%x), retrying port 8080", err);
        cfg.server_port = 8080;
        err = httpd_start(&g_ctx.server, &cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "httpd_start failed on 8080 too: 0x%x", err);
            g_ctx.server = nullptr;
            return err;
        }
    }

    for (auto& uri : kOtaUris) {
        err = httpd_register_uri_handler(g_ctx.server, &uri);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register %s failed: 0x%x", uri.uri, err);
            httpd_stop(g_ctx.server);
            g_ctx.server = nullptr;
            return err;
        }
    }

    // mDNS: moss-ota.local
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
    err = mdns_init();
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
        mdns_hostname_set("moss-ota");
        mdns_instance_name_set("MOSS 550W Local OTA");
        mdns_service_add(nullptr, "_http", "_tcp", cfg.server_port, nullptr, 0);
        g_ctx.mdns_added = true;
        ESP_LOGI(TAG, "OTA mDNS at http://moss-ota.local (port %u)", cfg.server_port);
    } else {
        ESP_LOGW(TAG, "mDNS init failed: 0x%x; use IP directly %s",
                 err, LocalIpStr().c_str());
    }
#else
    (void)LocalIpStr();
    ESP_LOGI(TAG, "mDNS disabled (IDF v6): use device IP directly");
#endif

    g_ctx.running = true;
    ESP_LOGI(TAG, "OTA server started on port %u", cfg.server_port);
    return ESP_OK;
}

void OtaServerStop() {
    if (!g_ctx.running) return;

    // 若 OTA 正在上传，先 abort 避免分区写一半断电后下次无法启动
    if (LocalOtaSessionActive()) {
        ESP_LOGW(TAG, "aborting in-progress OTA write");
        LocalOtaSessionAbort();
    }

    if (g_ctx.server != nullptr) {
        httpd_stop(g_ctx.server);
        g_ctx.server = nullptr;
    }
    if (g_ctx.mdns_added) {
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
        mdns_service_remove("_http", "_tcp");
#endif
        g_ctx.mdns_added = false;
    }

    g_ctx.running = false;
    ESP_LOGI(TAG, "OTA server stopped");
}

}  // namespace

// ============================================================================
// Shared OTA write session (used by local OTA HTTP and the admin API)
// ============================================================================
bool LocalOtaSessionBegin(size_t total_size, const uint8_t* head, size_t head_len,
                          bool force, const std::string& expected_sha256,
                          int& status, std::string& err) {
    std::lock_guard<std::mutex> lock(g_session_mutex);
    status = 400;
    err.clear();
    if (g_ctx.ota_active) {
        status = 409;
        err = "another OTA session is already active";
        return false;
    }
    if (head == nullptr || head_len < ota_logic::kMinImageSize) {
        err = "invalid firmware image header";
        return false;
    }
    const ota_logic::ImageInfo info = ota_logic::ParseImageHeader(head, head_len);
    if (!info.valid) {
        err = "invalid firmware image header";
        return false;
    }
    if (info.project_name != FW_PROJECT_NAME) {
        err = "firmware project name mismatch (not this board)";
        return false;
    }
    if (!force && !info.version.empty() &&
        ota_logic::CompareVersions(info.version, RunningVersion()) <= 0) {
        status = 409;
        err = "firmware version is not newer than running version (use X-OTA-Force: 1)";
        return false;
    }

    const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
    if (target == nullptr) {
        status = 503;
        err = "no OTA update partition";
        return false;
    }
    if (!ota_logic::SizeFits(total_size, target->size)) {
        status = 413;
        err = "firmware size out of range for OTA partition";
        return false;
    }

    std::string expected = expected_sha256;
    if (!expected.empty()) {
        if (expected.size() != 64 || !std::all_of(expected.begin(), expected.end(),
                [](unsigned char c) { return std::isxdigit(c) != 0; })) {
            err = "X-Firmware-SHA256 must contain 64 hexadecimal characters";
            return false;
        }
        std::transform(expected.begin(), expected.end(), expected.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    }

    if (!expected.empty()) {
        const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
        if (md == nullptr) {
            status = 500;
            err = "SHA256 is unavailable";
            return false;
        }
        mbedtls_md_init(&g_ctx.sha_ctx);
        if (mbedtls_md_setup(&g_ctx.sha_ctx, md, 0) != 0 ||
            mbedtls_md_starts(&g_ctx.sha_ctx) != 0) {
            mbedtls_md_free(&g_ctx.sha_ctx);
            status = 500;
            err = "SHA256 initialization failed";
            return false;
        }
        g_ctx.sha_ctx_active = true;
    }

    esp_err_t rc = esp_ota_begin(target, OTA_SIZE_UNKNOWN, &g_ctx.ota_handle);
    if (rc != ESP_OK) {
        if (g_ctx.sha_ctx_active) {
            mbedtls_md_free(&g_ctx.sha_ctx);
            g_ctx.sha_ctx_active = false;
        }
        g_ctx.ota_handle = 0;
        status = 500;
        err = "ota begin failed";
        return false;
    }

    g_ctx.last_error.clear();
    g_ctx.ota_total = total_size;
    g_ctx.ota_written = 0;
    g_ctx.ota_slot_name = target->label[0] ? target->label : "?";
    g_ctx.target = target;
    g_ctx.image_info = info;
    g_ctx.expected_sha256 = expected;
    g_ctx.verify_sha = !expected.empty();
    g_ctx.ota_active = true;
    ESP_LOGI(TAG, "OTA session started: %zu bytes, %s v%s -> %s",
             total_size, info.project_name.c_str(), info.version.c_str(),
             g_ctx.ota_slot_name.c_str());
    status = 200;
    return true;
}

bool LocalOtaSessionWrite(const uint8_t* data, size_t len) {
    std::lock_guard<std::mutex> lock(g_session_mutex);
    if (!g_ctx.ota_active || g_ctx.ota_handle == 0 || (data == nullptr && len != 0)) return false;
    if (len == 0) return true;
    if (len > g_ctx.ota_total - g_ctx.ota_written) {
        g_ctx.last_error = "received more data than Content-Length";
        return false;
    }
    if (esp_ota_write(g_ctx.ota_handle, data, len) != ESP_OK) {
        g_ctx.last_error = "esp_ota_write failed";
        return false;
    }
    if (g_ctx.sha_ctx_active && mbedtls_md_update(&g_ctx.sha_ctx, data, len) != 0) {
        g_ctx.last_error = "SHA256 update failed";
        return false;
    }
    g_ctx.ota_written += len;
    return true;
}

bool LocalOtaSessionFinish(int& status, std::string& err, LocalOtaResult& out) {
    std::lock_guard<std::mutex> lock(g_session_mutex);
    status = 500;
    err.clear();
    if (!g_ctx.ota_active || g_ctx.ota_handle == 0) {
        status = 409;
        err = "no active OTA session";
        return false;
    }
    if (g_ctx.ota_written != g_ctx.ota_total) {
        status = 400;
        err = "firmware upload is incomplete";
        g_ctx.last_error = err;
        SessionAbortLocked();
        return false;
    }

    std::string digest_hex;
    if (g_ctx.sha_ctx_active) {
        uint8_t digest[32];
        if (mbedtls_md_finish(&g_ctx.sha_ctx, digest) != 0) {
            g_ctx.last_error = "SHA256 finalization failed";
            err = g_ctx.last_error;
            SessionAbortLocked();
            return false;
        }
        char hex[65]{};
        for (size_t i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
        digest_hex.assign(hex, 64);
        mbedtls_md_free(&g_ctx.sha_ctx);
        g_ctx.sha_ctx_active = false;
        if (digest_hex != g_ctx.expected_sha256) {
            status = 400;
            err = "firmware sha256 mismatch";
            g_ctx.last_error = err;
            SessionAbortLocked();
            return false;
        }
    }

    const esp_ota_handle_t handle = g_ctx.ota_handle;
    g_ctx.ota_handle = 0;
    esp_err_t rc = esp_ota_end(handle);
    if (rc != ESP_OK) {
        status = 500;
        err = "ota end failed (image verify failed)";
        g_ctx.last_error = err;
        g_ctx.ota_active = false;
        g_ctx.target = nullptr;
        return false;
    }
    if (g_ctx.target == nullptr || esp_ota_set_boot_partition(g_ctx.target) != ESP_OK) {
        status = 500;
        err = "set boot partition failed";
        g_ctx.last_error = err;
        g_ctx.ota_active = false;
        g_ctx.target = nullptr;
        return false;
    }

    out.version = g_ctx.image_info.version;
    out.project_name = g_ctx.image_info.project_name;
    out.date = g_ctx.image_info.date;
    out.time = g_ctx.image_info.time;
    out.sha256 = digest_hex;
    out.address = g_ctx.target->address;
    out.slot = g_ctx.ota_slot_name;
    g_ctx.last_version = out.version;
    g_ctx.last_error.clear();
    g_ctx.ota_active = false;
    g_ctx.target = nullptr;
    g_ctx.verify_sha = false;
    g_ctx.expected_sha256.clear();
    status = 200;
    return true;
}

void LocalOtaSessionAbort() {
    std::lock_guard<std::mutex> lock(g_session_mutex);
    SessionAbortLocked();
}

bool LocalOtaSessionActive() {
    std::lock_guard<std::mutex> lock(g_session_mutex);
    return g_ctx.ota_active;
}

void LocalOtaSessionProgress(size_t& written, size_t& total) {
    std::lock_guard<std::mutex> lock(g_session_mutex);
    written = g_ctx.ota_written;
    total = g_ctx.ota_total;
}

void LocalOtaSessionProgress(bool& active, size_t& written, size_t& total) {
    std::lock_guard<std::mutex> lock(g_session_mutex);
    active = g_ctx.ota_active;
    written = g_ctx.ota_written;
    total = g_ctx.ota_total;
}

std::string LocalOtaSessionSlot() {
    std::lock_guard<std::mutex> lock(g_session_mutex);
    return g_ctx.ota_slot_name;
}

std::string LocalOtaSessionError() {
    std::lock_guard<std::mutex> lock(g_session_mutex);
    return g_ctx.last_error;
}

void LocalOtaSessionSetError(const std::string& error) {
    std::lock_guard<std::mutex> lock(g_session_mutex);
    g_ctx.last_error = error;
}

const char* LocalOtaLastVersion() {
    return g_ctx.last_version.c_str();
}

// ============================================================================
// 开机确认（防止新固件启动后因未确认被 bootloader 自动回滚）
// ============================================================================
void LocalOtaConfirmBoot() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (running == nullptr) return;
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            ESP_LOGI(TAG, "OTA image confirmed valid, rollback cancelled");
        } else {
            ESP_LOGW(TAG, "esp_ota_mark_app_valid_cancel_rollback failed");
        }
    }
}

// ============================================================================
// MCP 工具注册
// ============================================================================
static bool g_local_ota_running = false;  // 与 g_ctx.running 同步，供 MCP 工具查询

void RegisterLocalOtaTools() {
    auto& mcp = McpServer::GetInstance();

    // 1. LocalOTA.start —— 需二次确认才真正开启
    mcp.AddTool("self.LocalOTA.start",
        "开启本地OTA升级服务。开启后可在浏览器打开 http://moss-ota.local 上传固件，"
        "需要用户明确确认后才能开启，开启会暂时关闭天眼服务",
        PropertyList({
            Property("confirm", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            std::string confirm = p["confirm"].value<std::string>();
            // 二次确认：允许前后空白，必须明确包含"确认"二字，防止 AI 误触导致服务异常
            if (!mcp_logic::IsConfirmed(confirm)) {
                McpLogCall("self.LocalOTA.start", "confirm required", false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "需要再次询问用户是否确认开启本地OTA服务",
                    "请先向用户说明影响，待用户明确回复后以 confirm=\"确认\" 重新调用");
            }
            if (g_ctx.running || g_local_ota_running) {
                return mcp_err::WithHint(mcp_err::kConflict, "本地OTA服务已在运行",
                                         "可直接打开页面升级，或先调用 self.LocalOTA.stop 关闭");
            }
            // 描述承诺：启动 OTA 前先关闭天眼，释放 80 端口；若仍有观看客户端则拒绝并提示
            if (IsSkyEyeRunning()) {
                if (!SetSkyEyeRunning(false)) {
                    McpLogCall("self.LocalOTA.start", "skyeye clients connected", false,
                               static_cast<int>(McpUptimeMs() - t0));
                    return mcp_err::WithHint(mcp_err::kConflict,
                        "启动本地OTA前需要关闭天眼，但天眼仍有客户端正在观看",
                        "请先关闭天眼网页，再重新调用 self.LocalOTA.start");
                }
            }
            // 动作互斥：长时独占动作（天眼/OTA）同一时刻只允许一个
            if (!ActionGuard::GetInstance().Acquire("local_ota")) {
                const std::string owner = ActionGuard::GetInstance().Owner();
                return mcp_err::WithHint(mcp_err::kBusy,
                    "其它独占动作正在进行：" + owner,
                    owner == "skyeye" ? "请先调用 self.SkyEye.stop 关闭天眼后再试"
                                      : "请先停止占用独占动作的服务后重试");
            }
            esp_err_t err = OtaServerStart();
            if (err != ESP_OK) {
                ActionGuard::GetInstance().Release("local_ota");
                char buf[128];
                snprintf(buf, sizeof(buf), "OTA 服务启动失败 (0x%x)：端口可能被配网 portal 占用", err);
                McpLogCall("self.LocalOTA.start", std::string("failed: ") + buf, false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kInternal, buf,
                                         "请检查 80 端口占用（配网/HTTP 服务），或重启设备后重试");
            }
            g_local_ota_running = true;
            McpLogCall("self.LocalOTA.start", "started", true,
                       static_cast<int>(McpUptimeMs() - t0));
            return std::string("本地OTA服务已启动，请在浏览器打开 http://moss-ota.local 或 http://") +
                   LocalIpStr() +
                   "（若 80 端口被占用会 fallback 到 8080）";
        });

    // 2. LocalOTA.stop —— 关闭 OTA 服务
    mcp.AddTool("self.LocalOTA.stop",
        "关闭本地OTA升级服务",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            if (!g_ctx.running && !g_local_ota_running) {
                return mcp_err::WithHint(mcp_err::kNotRunning, "本地OTA服务未在运行",
                                         "无需关闭；如需升级请先调用 self.LocalOTA.start");
            }
            OtaServerStop();
            g_local_ota_running = false;
            ActionGuard::GetInstance().Release("local_ota");
            McpLogCall("self.LocalOTA.stop", "stopped");
            return std::string("本地OTA服务已关闭");
        });

    // 3. LocalOTA.rollback —— 回滚到上一个 OTA 分区（复刻扩展）
    mcp.AddTool("self.LocalOTA.rollback",
        "回滚到升级前的固件并重启。仅在刚升级的新固件尚未确认（PENDING_VERIFY）时可用，"
        "需要用户明确确认后执行",
        PropertyList({
            Property("confirm", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            std::string confirm = p["confirm"].value<std::string>();
            if (!mcp_logic::IsConfirmed(confirm)) {
                McpLogCall("self.LocalOTA.rollback", "confirm required", false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "需要再次询问用户是否确认回滚固件",
                    "请先向用户说明会回滚并重启，待用户明确回复后以 confirm=\"确认\" 重新调用");
            }
            const esp_partition_t* running = esp_ota_get_running_partition();
            esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
            if (running == nullptr || esp_ota_get_state_partition(running, &state) != ESP_OK ||
                state != ESP_OTA_IMG_PENDING_VERIFY) {
                McpLogCall("self.LocalOTA.rollback", "no pending verify image", false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kNotRunning,
                    "当前没有可回滚的待确认固件",
                    "回滚仅在刚升级完成且尚未确认的 PENDING_VERIFY 状态可用");
            }
            McpLogCall("self.LocalOTA.rollback", "rollback requested", true,
                       static_cast<int>(McpUptimeMs() - t0));
            esp_err_t rc = esp_ota_mark_app_invalid_rollback_and_reboot();
            if (rc != ESP_OK) {
                char buf[96];
                snprintf(buf, sizeof(buf), "回滚失败 (0x%x)", rc);
                return mcp_err::WithHint(mcp_err::kInternal, buf,
                                         "请确认分区表启用了 APP_ROLLBACK_ENABLE 后重试");
            }
            return std::string("已请求回滚，设备即将重启到上一版本");
        });

    ESP_LOGI("McpLocalOta", "本地OTA 3 个工具已注册");
}
