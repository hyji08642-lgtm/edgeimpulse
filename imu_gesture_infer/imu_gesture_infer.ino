#include <test_inferencing.h>
#include <Adafruit_BNO055.h>
#include <Adafruit_Sensor.h>
#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include "esp_heap_caps.h"

#define BNO_ADDR 0x29
Adafruit_BNO055 bno = Adafruit_BNO055(55, BNO_ADDR);

void *ei_malloc(size_t size) {
  void *p = heap_caps_aligned_alloc(16, size, MALLOC_CAP_SPIRAM);
  if (!p) p = heap_caps_aligned_alloc(16, size, MALLOC_CAP_DEFAULT);
  return p;
}
void *ei_calloc(size_t n, size_t s) { void *p = ei_malloc(n*s); if (p) memset(p,0,n*s); return p; }
void ei_free(void *ptr) { heap_caps_free(ptr); }

static float ei_buffer[EI_CLASSIFIER_RAW_SAMPLE_COUNT * EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME];
static int ei_buf_idx = 0;

volatile float lastAccel[3] = {0};
volatile float lastGyro[3] = {0};

WebServer server(80);

int raw_feature_get_data(size_t offset, size_t length, float *out_ptr) {
  memcpy(out_ptr, ei_buffer + offset, length * sizeof(float));
  return 0;
}

void readSensor() {
  sensors_event_t a, g;
  bno.getEvent(&a, Adafruit_BNO055::VECTOR_ACCELEROMETER);
  bno.getEvent(&g, Adafruit_BNO055::VECTOR_GYROSCOPE);
  lastAccel[0] = a.acceleration.x; lastAccel[1] = a.acceleration.y; lastAccel[2] = a.acceleration.z;
  lastGyro[0] = g.gyro.x; lastGyro[1] = g.gyro.y; lastGyro[2] = g.gyro.z;
}

const char html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>IMU Gesture AI</title>
<style>
*{box-sizing:border-box}
body{background:#0d1117;color:#e6edf3;font-family:system-ui,sans-serif;text-align:center;padding:16px;margin:0}
h1{font-size:20px;margin:0 0 4px;color:#58a6ff}
#sub{font-size:12px;color:#7d8590;margin-bottom:12px}
#sensor-box{background:#161b22;border:1px solid #30363d;border-radius:10px;padding:10px;margin-bottom:12px;font-size:13px;font-family:monospace;line-height:1.8}
.s-lbl{color:#7d8590;display:inline-block;width:50px}
.ax{color:#f85149} .ay{color:#3fb950} .az{color:#58a6ff}
.gx{color:#d29922} .gy{color:#bc8cff} .gz{color:#39c5cf}
#cd{font-size:56px;font-weight:bold;padding:20px;margin:10px 0;border-radius:14px;min-height:100px;display:flex;align-items:center;justify-content:center;background:#161b22;border:2px solid #30363d;transition:all .3s}
#cd.go{background:#1a3d1a;border-color:#3fb950;color:#3fb950}
#cd.count{background:#3d2e00;border-color:#d29922;color:#d29922}
#cd.idle{color:#7d8590}
#detect-btn{width:100%;max-width:300px;padding:18px;font-size:20px;font-weight:bold;border:none;border-radius:12px;cursor:pointer;color:#fff;background:linear-gradient(135deg,#238636,#2ea043);transition:all .2s;margin:8px 0}
#detect-btn:active{transform:scale(.97)}
#detect-btn:disabled{opacity:0.4;cursor:not-allowed}
#result-box{margin-top:16px;display:none}
#result-box.show{display:block}
#best{font-size:32px;font-weight:bold;margin:8px 0;text-transform:uppercase}
.bars{max-width:400px;margin:0 auto}
.bar-row{display:flex;align-items:center;gap:10px;margin:6px 0}
.bar-name{width:70px;text-align:right;font-size:14px;font-weight:bold}
.bar-track{flex:1;height:24px;background:#21262d;border-radius:6px;overflow:hidden}
.bar-fill{height:100%;border-radius:6px;transition:width .5s ease;display:flex;align-items:center;justify-content:flex-end;padding-right:8px;font-size:11px;color:#fff;font-weight:bold}
.bf-c{background:linear-gradient(90deg,#1f6feb,#58a6ff)}
.bf-s{background:linear-gradient(90deg,#da3633,#f85149)}
.bf-w{background:linear-gradient(90deg:#2ea043,#3fb950)}
#timing{font-size:11px;color:#7d8590;margin-top:8px}
</style>
</head>
<body>
<h1>IMU Gesture AI</h1>
<div id="sub">Edge Impulse TinyML &mdash; shake / wave / circle</div>
<div id="sensor-box">
  <span class="s-lbl">AX</span><span class="ax" id="ax">0.00</span>
  <span class="s-lbl">AY</span><span class="ay" id="ay">0.00</span>
  <span class="s-lbl">AZ</span><span class="az" id="az">0.00</span> m/s&sup2;<br>
  <span class="s-lbl">GX</span><span class="gx" id="gx">0.00</span>
  <span class="s-lbl">GY</span><span class="gy" id="gy">0.00</span>
  <span class="s-lbl">GZ</span><span class="gz" id="gz">0.00</span> rad/s
</div>
<div id="cd" class="idle">Ready</div>
<button id="detect-btn" onclick="detect()">Detect Gesture</button>
<div id="result-box">
  <div id="best"></div>
  <div class="bars" id="bars"></div>
  <div id="timing"></div>
</div>
<script>
var labels=['circle','shake','wave'];
var colors=['bf-c','bf-s','bf-w'];
var barsDiv=document.getElementById('bars');
labels.forEach(function(l,i){
  barsDiv.innerHTML+='<div class="bar-row"><div class="bar-name">'+l+'</div><div class="bar-track"><div class="bar-fill '+colors[i]+'" id="bar-'+i+'" style="width:0%">0%</div></div></div>';
});
var polling=false;
setInterval(function(){
  if(!polling)fetch('/sensor').then(r=>r.json()).then(d=>{
    ax.textContent=d.ax.toFixed(2);ay.textContent=d.ay.toFixed(2);az.textContent=d.az.toFixed(2);
    gx.textContent=d.gx.toFixed(2);gy.textContent=d.gy.toFixed(2);gz.textContent=d.gz.toFixed(2);
  }).catch(()=>{});
},150);
function detect(){
  var btn=document.getElementById('detect-btn');
  var cd=document.getElementById('cd');
  var rb=document.getElementById('result-box');
  btn.disabled=true;rb.classList.remove('show');
  cd.className='count';cd.textContent='3';
  setTimeout(()=>{cd.textContent='2';},600);
  setTimeout(()=>{cd.textContent='1';},1200);
  setTimeout(()=>{
    cd.className='go';cd.textContent='GO!';
    polling=true;
    fetch('/detect').then(r=>r.json()).then(d=>{
      polling=false;
      cd.className='idle';
      if(d.err){cd.textContent='Error';btn.disabled=false;return;}
      var bestIdx=0,bestVal=0;
      for(var i=0;i<d.labels.length;i++){
        if(d.values[i]>bestVal){bestVal=d.values[i];bestIdx=i;}
      }
      cd.textContent=d.labels[bestIdx].toUpperCase()+'!';
      var best=document.getElementById('best');
      best.textContent=d.labels[bestIdx]+'  '+(bestVal*100).toFixed(1)+'%';
      best.style.color=['#58a6ff','#f85149','#3fb950'][bestIdx];
      rb.classList.add('show');
      for(var i=0;i<d.labels.length;i++){
        var bar=document.getElementById('bar-'+i);
        var pct=(d.values[i]*100).toFixed(1);
        bar.style.width=Math.max(pct,2)+'%';
        bar.textContent=pct+'%';
      }
      document.getElementById('timing').textContent='DSP '+d.dsp+'ms / Infer '+d.infer+'ms';
      btn.disabled=false;
    }).catch(e=>{polling=false;cd.textContent='Error';btn.disabled=false;});
  },1800);
}
</script>
</body>
</html>
)rawliteral";

void handleRoot() { server.send(200, "text/html", html); }

void handleSensor() {
  char b[128];
  snprintf(b, 128, "{\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,\"gx\":%.3f,\"gy\":%.3f,\"gz\":%.3f}",
    lastAccel[0], lastAccel[1], lastAccel[2], lastGyro[0], lastGyro[1], lastGyro[2]);
  server.send(200, "application/json", b);
}

void handleDetect() {
  ei_buf_idx = 0;
  unsigned long t0 = millis();
  unsigned long last = 0;

  while (millis() - t0 < (unsigned long)(EI_CLASSIFIER_RAW_SAMPLE_COUNT * EI_CLASSIFIER_INTERVAL_MS)) {
    unsigned long now = millis();
    if (now - last >= (unsigned long)EI_CLASSIFIER_INTERVAL_MS) {
      last = now;
      readSensor();
      int idx = ei_buf_idx * EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME;
      ei_buffer[idx]   = lastAccel[0];
      ei_buffer[idx+1] = lastAccel[1];
      ei_buffer[idx+2] = lastAccel[2];
      ei_buffer[idx+3] = lastGyro[0];
      ei_buffer[idx+4] = lastGyro[1];
      ei_buffer[idx+5] = lastGyro[2];
      ei_buf_idx++;
    }
  }

  signal_t signal;
  signal.total_length = EI_CLASSIFIER_RAW_SAMPLE_COUNT * EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME;
  signal.get_data = &raw_feature_get_data;

  ei_impulse_result_t result = {0};
  EI_IMPULSE_ERROR res = run_classifier(&signal, &result, false);

  if (res != EI_IMPULSE_OK) {
    server.send(200, "application/json", "{\"err\":1}");
    return;
  }

  String json = "{\"labels\":[";
  for (int i = 0; i < EI_CLASSIFIER_LABEL_COUNT; i++) {
    if (i) json += ",";
    json += "\"" + String(ei_classifier_inferencing_categories[i]) + "\"";
  }
  json += "],\"values\":[";
  for (int i = 0; i < EI_CLASSIFIER_LABEL_COUNT; i++) {
    if (i) json += ",";
    json += String(result.classification[i].value, 5);
  }
  json += "],\"dsp\":" + String(result.timing.dsp);
  json += ",\"infer\":" + String(result.timing.classification) + "}";

  server.send(200, "application/json", json);
}

void setup() {
  Serial.begin(115200);

  Wire.begin(5, 6);
  if (!bno.begin()) { Serial.println("BNO055 ERR"); while(1); }
  delay(100);
  bno.setExtCrystalUse(true);
  Serial.println("BNO055 OK");

  readSensor();

  WiFi.softAP("XIAO-IMU", "12345678");
  Serial.print("AP: XIAO-IMU  IP: ");
  Serial.println(WiFi.softAPIP());

  server.on("/", handleRoot);
  server.on("/sensor", handleSensor);
  server.on("/detect", handleDetect);
  server.begin();
  Serial.println("Ready");
}

void loop() {
  static unsigned long lastRead = 0;
  unsigned long now = millis();
  if (now - lastRead >= 20) { lastRead = now; readSensor(); }
  server.handleClient();
}
