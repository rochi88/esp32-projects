#include "web.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "app_state.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "events.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "web";

static const char kIndexHtml[] = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Person Watcher</title>
<style>
:root{color-scheme:light dark;--bg:#0f1115;--fg:#e6e6e6;--mut:#8a8f98;--card:#181b21;--line:#2a2e36;--ok:#3fb950;--warn:#f85149;--acc:#58a6ff}
*{box-sizing:border-box}body{margin:0;font:15px/1.4 system-ui,sans-serif;background:var(--bg);color:var(--fg)}
header{display:flex;align-items:center;justify-content:space-between;padding:12px 16px;border-bottom:1px solid var(--line)}
h1{font-size:17px;margin:0}main{display:grid;gap:16px;padding:16px;grid-template-columns:minmax(0,2fr) minmax(260px,1fr);max-width:1200px;margin:auto}
@media(max-width:800px){main{grid-template-columns:1fr}}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:12px}
#live{width:100%;aspect-ratio:4/3;background:#000;border-radius:6px;display:block;object-fit:contain}
.row{display:flex;justify-content:space-between;padding:4px 0;border-bottom:1px solid var(--line)}.row:last-child{border:0}
.mut{color:var(--mut)}.pill{padding:2px 8px;border-radius:99px;font-size:13px;font-weight:600}
.on{background:var(--warn);color:#fff}.off{background:var(--line);color:var(--mut)}.ok{background:var(--ok);color:#fff}
button{font:inherit;padding:6px 14px;border-radius:6px;border:1px solid var(--line);background:var(--acc);color:#fff;cursor:pointer}
button.dis{background:var(--line);color:var(--fg)}
#events{display:grid;gap:10px}#events figure{margin:0}#events img{width:100%;border-radius:6px;display:block}
figcaption{font-size:13px;color:var(--mut);padding-top:4px}
.bar{height:6px;background:var(--line);border-radius:3px;overflow:hidden;margin-top:6px}.bar i{display:block;height:100%;background:var(--acc)}
</style></head><body>
<header><h1>Person Watcher</h1><button id="arm">…</button></header>
<main>
<section class="card"><img id="live" alt="live camera">
<div class="mut" style="font-size:13px;margin-top:6px">Live stream: camera frames flow while radar sees motion or this page is open.</div></section>
<aside style="display:grid;gap:16px;align-content:start">
<section class="card" id="status">
<div class="row"><span>Person</span><span id="present" class="pill off">clear</span></div>
<div class="row"><span>Score</span><span id="score">–</span></div><div class="bar"><i id="sbar" style="width:0"></i></div>
<div class="row"><span>Radar</span><span id="radar" class="pill off">quiet</span></div>
<div class="row"><span>AI</span><span id="active">–</span></div>
<div class="row"><span>Speed</span><span id="perf">–</span></div>
<div class="row"><span>Alerts</span><span id="alerts">0</span></div>
<div class="row"><span>Uptime</span><span id="up">–</span></div>
</section>
<section class="card"><div style="margin-bottom:8px;font-weight:600">Recent alerts</div><div id="events"><span class="mut">None yet.</span></div></section>
</aside></main>
<script>
const $=id=>document.getElementById(id);
$('live').src=location.protocol+'//'+location.hostname+':81/stream';
let armed=null,lastIds='';
$('arm').onclick=()=>fetch('/arm?on='+(armed?0:1),{method:'POST'}).then(poll);
function fmtUp(s){const d=Math.floor(s/86400),h=Math.floor(s%86400/3600),m=Math.floor(s%3600/60);return(d?d+'d ':'')+h+'h '+m+'m'}
function when(e){return e.epoch?new Date(e.epoch*1000).toLocaleString():'uptime '+fmtUp(e.uptime)}
function poll(){fetch('/status').then(r=>r.json()).then(s=>{
armed=s.armed;$('arm').textContent=armed?'Armed — click to disarm':'Disarmed — click to arm';$('arm').className=armed?'':'dis';
$('present').textContent=s.present?'PERSON':'clear';$('present').className='pill '+(s.present?'on':'off');
$('score').textContent=s.active?Math.round(s.score*100)+'%':'–';$('sbar').style.width=(s.active?s.score*100:0)+'%';
$('radar').textContent=s.radar?'motion':'quiet';$('radar').className='pill '+(s.radar?'ok':'off');
$('active').textContent=s.active?'running':'sleeping';
$('perf').textContent=s.fps.toFixed(1)+' fps · '+s.infer_ms+' ms/inference';
$('alerts').textContent=s.alerts;$('up').textContent=fmtUp(s.uptime);
const ids=s.events.map(e=>e.id).join();if(ids!==lastIds){lastIds=ids;
$('events').innerHTML=s.events.length?s.events.map(e=>`<figure><a href="/event?id=${e.id}" target="_blank"><img loading="lazy" src="/event?id=${e.id}" alt="alert ${e.id}"></a><figcaption>#${e.id} · ${Math.round(e.score*100)}% · ${when(e)}</figcaption></figure>`).join(''):'<span class="mut">None yet.</span>';}
}).catch(()=>{})}
poll();setInterval(poll,1000);
</script></body></html>)HTML";

static esp_err_t index_get(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, kIndexHtml, sizeof(kIndexHtml) - 1);
}

static esp_err_t status_get(httpd_req_t* req) {
  char buf[1024];
  int n = std::snprintf(
      buf, sizeof(buf),
      "{\"armed\":%s,\"radar\":%s,\"active\":%s,\"present\":%s,\"score\":%.3f,"
      "\"fps\":%.2f,\"infer_ms\":%d,\"alerts\":%lu,\"uptime\":%lld,\"events\":[",
      g_state.armed ? "true" : "false", g_state.radar ? "true" : "false",
      g_state.active ? "true" : "false", g_state.present ? "true" : "false",
      static_cast<double>(g_state.score.load()), static_cast<double>(g_state.fps.load()),
      g_state.infer_ms.load(), static_cast<unsigned long>(g_state.alerts.load()),
      static_cast<long long>(esp_timer_get_time() / 1000000));
  AlertInfo ev[kMaxEvents];
  const size_t count = events_list(ev, kMaxEvents);
  for (size_t i = 0; i < count && n < static_cast<int>(sizeof(buf)) - 100; ++i) {
    n += std::snprintf(buf + n, sizeof(buf) - n,
                       "%s{\"id\":%lu,\"score\":%.3f,\"epoch\":%lld,\"uptime\":%lu}",
                       i ? "," : "", static_cast<unsigned long>(ev[i].id),
                       static_cast<double>(ev[i].score), static_cast<long long>(ev[i].epoch),
                       static_cast<unsigned long>(ev[i].uptime_s));
  }
  n += std::snprintf(buf + n, sizeof(buf) - n, "]}");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, buf, n);
}

static bool query_int(httpd_req_t* req, const char* key, long* out) {
  char q[64], v[16];
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) return false;
  if (httpd_query_key_value(q, key, v, sizeof(v)) != ESP_OK) return false;
  *out = std::strtol(v, nullptr, 10);
  return true;
}

static esp_err_t event_get(httpd_req_t* req) {
  long id;
  uint8_t* jpg = nullptr;
  size_t len = 0;
  if (!query_int(req, "id", &id) || id <= 0 ||
      !events_copy_jpeg(static_cast<uint32_t>(id), &jpg, &len, nullptr)) {
    return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no such alert");
  }
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400");
  const esp_err_t err = httpd_resp_send(req, reinterpret_cast<const char*>(jpg), len);
  free(jpg);
  return err;
}

static esp_err_t arm_post(httpd_req_t* req) {
  long on;
  if (!query_int(req, "on", &on)) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "need ?on=0|1");
  g_state.armed = on != 0;
  ESP_LOGI(TAG, "alerts %s", on ? "armed" : "disarmed");
  return httpd_resp_sendstr(req, on ? "armed" : "disarmed");
}

#define PART_BOUNDARY "watcherframe"
static esp_err_t stream_get(httpd_req_t* req) {
  httpd_resp_set_type(req, "multipart/x-mixed-replace;boundary=" PART_BOUNDARY);
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  ++g_state.stream_clients;  // tells the vision task to produce JPEG frames
  uint32_t seq = 0;
  esp_err_t err = ESP_OK;
  int64_t idle_since = esp_timer_get_time();
  while (err == ESP_OK) {
    uint8_t* jpg = nullptr;
    size_t len = 0;
    if (!frame_copy_if_new(&seq, &jpg, &len)) {
      if (esp_timer_get_time() - idle_since > 15 * 1000000LL) break;  // pipeline stalled
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    idle_since = esp_timer_get_time();
    char hdr[96];
    const int hn = std::snprintf(hdr, sizeof(hdr),
                                 "\r\n--" PART_BOUNDARY "\r\nContent-Type: image/jpeg\r\n"
                                 "Content-Length: %u\r\n\r\n",
                                 static_cast<unsigned>(len));
    err = httpd_resp_send_chunk(req, hdr, hn);
    if (err == ESP_OK) err = httpd_resp_send_chunk(req, reinterpret_cast<const char*>(jpg), len);
    free(jpg);
  }
  --g_state.stream_clients;
  return err;
}

void web_start() {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.server_port = 80;
  cfg.ctrl_port = 32768;
  cfg.lru_purge_enable = true;
  httpd_handle_t ui = nullptr;
  if (httpd_start(&ui, &cfg) == ESP_OK) {
    const httpd_uri_t routes[] = {
        {"/", HTTP_GET, index_get, nullptr},
        {"/status", HTTP_GET, status_get, nullptr},
        {"/event", HTTP_GET, event_get, nullptr},
        {"/arm", HTTP_POST, arm_post, nullptr},
    };
    for (const auto& r : routes) httpd_register_uri_handler(ui, &r);
  } else {
    ESP_LOGE(TAG, "UI server failed to start");
  }

  httpd_config_t scfg = HTTPD_DEFAULT_CONFIG();
  scfg.server_port = 81;
  scfg.ctrl_port = 32769;
  scfg.max_open_sockets = 3;
  scfg.lru_purge_enable = true;
  httpd_handle_t stream = nullptr;
  if (httpd_start(&stream, &scfg) == ESP_OK) {
    const httpd_uri_t s = {"/stream", HTTP_GET, stream_get, nullptr};
    httpd_register_uri_handler(stream, &s);
  } else {
    ESP_LOGE(TAG, "stream server failed to start");
  }
  ESP_LOGI(TAG, "web UI on :80, stream on :81/stream");
}
