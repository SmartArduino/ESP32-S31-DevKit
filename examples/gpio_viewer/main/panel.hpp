#pragma once

// 上游通用页面只展示到 GPIO49。板载页面以输入寄存器快照初始化，随后订阅原有事件流。
static void start_panel() {
    static AsyncWebServer panel(80);
    panel.on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
        request->send(200, "text/html; charset=utf-8", R"html(<!doctype html>
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>S31 GPIO</title><style>
body{background:#0d1825;color:#eff6ff;font:16px system-ui;margin:4vw}
main{display:grid;grid-template-columns:repeat(auto-fit,minmax(96px,1fr));gap:8px}
div{padding:10px;border-radius:8px;background:#223448}b{display:block;font-size:20px}
.high{color:#052d2b;background:#64e2c3}a{color:#97daff}
</style><h1>ESP32-S31 GPIO</h1><p id="status">Connecting…</p>
<main></main><p>GPIO61 = BOOT · — unavailable · <a>GPIOViewer</a></p>
<script>
const base='http://'+location.hostname+':8080/', statusLine=document.querySelector('#status');
document.querySelector('a').href=base;
const pins=[], stream=new EventSource(base+'events');
function show(i,v){
  if(!pins[i]){
    const box=document.createElement('div');
    box.id='gpio'+i;box.textContent='GPIO '+i;
    box.append(document.createElement('b'));document.querySelector('main').append(box);pins[i]=box;
  }
  pins[i].classList.toggle('high',v===1);
  pins[i].lastChild.textContent=v===1?'HIGH':v===0?'LOW':'—';
}
let generation=0, changed=new Set();
stream.onopen=async()=>{
  const id=++generation;changed.clear();
  try{
    const r=await fetch('/levels',{cache:'no-store'});
    const levels=await r.text();
    if(id!==generation)return;
    Array.from(levels,(v,i)=>{if(!changed.has(String(i)))show(i,Number(v))});
    pins.forEach(p=>document.querySelector('main').append(p));
    statusLine.textContent='Live · 100 ms';
  }catch{location.reload()}
};
stream.onerror=()=>{generation++;statusLine.textContent='Disconnected · retrying';pins.forEach((p,i)=>show(i,null))};
stream.addEventListener('gpio-state',e=>{
  for(const [i,pin] of Object.entries(JSON.parse(e.data))){changed.add(i);show(i,pin.v);}
});
</script>)html");
    });
    panel.on("/levels", HTTP_GET, [](AsyncWebServerRequest *request) {
        String levels;
        for (int i = 0; i < SOC_GPIO_PIN_COUNT; ++i) {
            if (!GPIO_IS_VALID_GPIO(i) ||
                gpio_viewer_detail::skipPinSampling(gpio_viewer_detail::readPinOwner(i), true)) {
                levels += '-';
            } else {
                levels += gpio_get_level(static_cast<gpio_num_t>(i)) ? '1' : '0';
            }
        }
        request->send(200, "text/plain", levels);
    });
    panel.begin();
    Serial.printf("S31 GPIO: http://%s/\n", WiFi.localIP().toString().c_str());
}
