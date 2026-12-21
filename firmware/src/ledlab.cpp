// The LED lab: a page at /ledlab to light any LED in any colour and level,
// to tell which LED is where and which levels are right, with the estimated
// current and the timer's temperature beside it. What it shows and its
// limits: signals.h (Lab) and leds.h.
//
//   GET  /ledlab        the page
//   GET  /api/leds/lab  {"lab":{...},"power":{...}}
//   POST /api/leds/lab  level=0..255&px=<17 x rrggbb>, or off=1
#include "ledlab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "hw_json.h"
#include "leds.h"
#include "power.h"

namespace ledlab {
namespace {

const char* kTag = "ledlab";

const char kPage[] = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>LED lab</title>
<style>
body{font:15px system-ui,sans-serif;margin:16px;background:#111;color:#eee;max-width:900px}
h1{font-size:20px;margin:0 0 12px}
.row{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin:10px 0}
button{font:inherit;padding:8px 12px;border:1px solid #555;border-radius:6px;background:#222;color:#eee}
button.on{border-color:#eee}
.leds{display:grid;grid-template-columns:repeat(auto-fill,minmax(92px,1fr));gap:8px}
.led{border:1px solid #444;border-radius:8px;padding:6px;text-align:center}
.led b{display:block;height:34px;border-radius:6px;margin-bottom:4px;cursor:pointer;line-height:34px;color:#000}
.led input{width:100%;box-sizing:border-box;font:12px system-ui;background:#000;color:#eee;border:1px solid #333;border-radius:4px}
.stats{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:6px;margin:12px 0}
.stats div{background:#1b1b1b;border-radius:6px;padding:6px 8px}
.stats span{display:block;font-size:12px;color:#999}
.warn{color:#f80}
canvas{width:100%;height:80px;background:#1b1b1b;border-radius:6px}
</style></head><body>
<h1>LED lab</h1>
<div class="row">Level <input id="level" type="range" min="0" max="255" value="48"> <b id="levelv">48</b>/255</div>
<div class="row" id="colours"></div>
<div class="row">
<button id="all">All on</button><button id="none">All off</button>
<button id="prev">&lt; One</button><button id="next">One &gt;</button>
<button id="end">End lab</button>
</div>
<div class="leds" id="leds"></div>
<div class="row"><button id="copy">Copy names</button><span id="copied"></span></div>
<div class="stats" id="stats"></div>
<canvas id="temp" width="900" height="80"></canvas>
<script>
const N=17,$=id=>document.getElementById(id);
const presets={white:'#ffffff',red:'#ff0000',green:'#00ff00',blue:'#0000ff',amber:'#ff7800',cyan:'#00c8ff'};
let colour='#ffffff',px=Array(N).fill(null),one=-1,timer=0,temps=[];
let names=JSON.parse(localStorage.ledNames||'[]');
for(const [k,v] of Object.entries(presets)){const b=document.createElement('button');b.textContent=k;b.style.borderBottom='4px solid '+v;b.onclick=()=>{colour=v;mark();};b.dataset.c=v;$('colours').append(b);}
const pick=document.createElement('input');pick.type='color';pick.value=colour;pick.oninput=()=>{colour=pick.value;mark();};$('colours').append(pick);
function mark(){for(const b of $('colours').children)b.classList?.toggle('on',b.dataset.c===colour);}
for(let i=0;i<N;i++){const d=document.createElement('div');d.className='led';
d.innerHTML=`<b id="b${i}">${i}</b><input id="n${i}" placeholder="name">`;$('leds').append(d);
d.querySelector('b').onclick=()=>{px[i]=px[i]?null:colour;one=-1;send();};
const n=d.querySelector('input');n.value=names[i]||'';n.oninput=()=>{names[i]=n.value;localStorage.ledNames=JSON.stringify(names);};}
function draw(){for(let i=0;i<N;i++){const b=$('b'+i);b.style.background=px[i]||'#222';b.style.color=px[i]?'#000':'#888';}}
function send(){draw();clearTimeout(timer);timer=setTimeout(post,120);}
function post(){const lv=$('level').value;const hex=px.map(c=>(c||'#000000').slice(1)).join('');
fetch('/api/leds/lab',{method:'POST',body:`level=${lv}&px=${hex}`}).then(r=>r.json()).then(show).catch(()=>{});}
$('level').oninput=()=>{$('levelv').textContent=$('level').value;send();};
$('all').onclick=()=>{px.fill(colour);one=-1;send();};
$('none').onclick=()=>{px.fill(null);one=-1;send();};
function step(d){one=(one+d+N)%N;px.fill(null);px[one]=colour;send();}
$('prev').onclick=()=>step(-1);$('next').onclick=()=>step(1);
$('end').onclick=()=>{px.fill(null);draw();fetch('/api/leds/lab',{method:'POST',body:'off=1'}).then(r=>r.json()).then(show);};
$('copy').onclick=()=>{const t=JSON.stringify(names.map((n,i)=>({led:i,name:n||''})));navigator.clipboard?.writeText(t);$('copied').textContent=t;};
function stat(k,v,w){return `<div class="${w?'warn':''}"><span>${k}</span>${v}</div>`;}
function show(j){const l=j.lab||{},p=j.power||{};
if(p.temp_c!=null){temps.push(p.temp_c);if(temps.length>600)temps.shift();}
$('stats').innerHTML=[stat('lab',l.on?`on, ${Math.floor(l.left_s/60)}:${String(l.left_s%60).padStart(2,'0')} left`:(l.hot?'ended: too hot':'off'),l.hot),
stat('LEDs, estimated',`${l.est_ma} mA of ${l.budget_ma}`+(l.limited?' (limited)':''),l.limited),
stat('timer temperature',p.temp_c!=null?p.temp_c.toFixed(1)+' °C':'?',p.temp_c>=70),
stat('power',p.source||'?'),stat('PoE',p.poe_mv!=null?(p.poe_mv/1000).toFixed(1)+' V':'?'),
stat('5 V (VBUS)',p.vbus_mv!=null?p.vbus_mv+' mV':'?'),stat('system',p.sys_mv!=null?p.sys_mv+' mV':'?'),
stat('battery',p.bat_mv!=null?p.bat_mv+' mV, '+(p.bat_pct??'?')+' %':'?'),stat('charging',(p.charge||'?')+(p.charge_ma!=null?', '+p.charge_ma+' mA':''))].join('');
const c=$('temp'),g=c.getContext('2d');g.clearRect(0,0,c.width,c.height);if(temps.length<2)return;
const lo=Math.min(...temps)-1,hi=Math.max(...temps)+1;g.strokeStyle='#f80';g.beginPath();
temps.forEach((t,i)=>{const x=i*c.width/599,y=c.height-(t-lo)/(hi-lo)*c.height;i?g.lineTo(x,y):g.moveTo(x,y);});g.stroke();
g.fillStyle='#999';g.fillText(hi.toFixed(0)+' °C',4,12);g.fillText(lo.toFixed(0)+' °C',4,c.height-4);}
function poll(){fetch('/api/leds/lab').then(r=>r.json()).then(show).catch(()=>{});}
mark();draw();poll();setInterval(poll,1000);
</script></body></html>)HTML";

esp_err_t sendJson(httpd_req_t* req, const char* status, const char* json, size_t n) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, (ssize_t)n);
}

esp_err_t page(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, kPage, sizeof kPage - 1);
}

esp_err_t status(httpd_req_t* req) {
    leds::LabStatus l = leds::labStatus();
    hw::Power p;
    power::snapshot(p);
    char out[96 + hw::kPartCap];
    int n = snprintf(out, sizeof out,
                     "{\"lab\":{\"on\":%s,\"level\":%u,\"est_ma\":%d,\"budget_ma\":%d,\"limited\":%s,\"hot\":%s,"
                     "\"left_s\":%lu},\"power\":",
                     l.on ? "true" : "false", l.level, l.estMa, l.budgetMa, l.limited ? "true" : "false",
                     l.hot ? "true" : "false", (unsigned long)l.leftS);
    size_t m = n > 0 && (size_t)n < sizeof out ? hw::formatPower(p, out + n, sizeof out - n - 1) : 0;
    if (!m) return sendJson(req, "500 Internal Server Error", "{\"ok\":false}", 12);
    n += (int)m;
    out[n++] = '}';
    return sendJson(req, "200 OK", out, (size_t)n);
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

esp_err_t set(httpd_req_t* req) {
    char body[160];
    size_t total = req->content_len, got = 0;
    if (total >= sizeof body) return sendJson(req, "400 Bad Request", "{\"ok\":false}", 12);
    while (got < total) {
        int n = httpd_req_recv(req, body + got, total - got);
        if (n <= 0) return ESP_FAIL;
        got += (size_t)n;
    }
    body[got] = 0;
    char v[2 * 3 * sig::kLeds + 1];
    if (httpd_query_key_value(body, "off", v, sizeof v) == ESP_OK) {
        leds::labOff();
        return status(req);
    }
    sig::Lab lab;
    char lv[8];
    char* end = nullptr;
    long level = httpd_query_key_value(body, "level", lv, sizeof lv) == ESP_OK ? strtol(lv, &end, 10) : -1;
    bool ok = end && end != lv && !*end && level >= 0 && level <= 255 &&
              httpd_query_key_value(body, "px", v, sizeof v) == ESP_OK && strlen(v) == sizeof v - 1;
    for (int i = 0; ok && i < 3 * sig::kLeds; ++i) {
        int hi = hexDigit(v[2 * i]), lo = hexDigit(v[2 * i + 1]);
        ok = hi >= 0 && lo >= 0;
        lab.rgb[i / 3][i % 3] = (uint8_t)(hi * 16 + lo);
    }
    if (!ok) {
        static const char kBad[] = "{\"ok\":false,\"error\":\"need level=0..255&px=17 x rrggbb, or off=1\"}";
        return sendJson(req, "400 Bad Request", kBad, sizeof kBad - 1);
    }
    lab.level = (uint8_t)level;
    leds::lab(lab);
    return status(req);   // the frame shows within a few ms; the next poll has its estimate
}

void add(httpd_handle_t server, const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*)) {
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = method;
    u.handler = handler;
    if (httpd_register_uri_handler(server, &u) != ESP_OK) ESP_LOGE(kTag, "cannot register %s", uri);
}

}  // namespace

void registerHandlers(httpd_handle_t server) {
    add(server, "/ledlab", HTTP_GET, page);
    add(server, "/api/leds/lab", HTTP_GET, status);
    add(server, "/api/leds/lab", HTTP_POST, set);
}

}  // namespace ledlab
