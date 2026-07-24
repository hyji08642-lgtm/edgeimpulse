#include <WiFi.h>
#include <esp_camera.h>
#include <WebServer.h>
#include <vector>
#include <map>

#define PWDN_GPIO_NUM    -1
#define RESET_GPIO_NUM   -1
#define XCLK_GPIO_NUM    10
#define SIOD_GPIO_NUM    40
#define SIOC_GPIO_NUM    39
#define Y9_GPIO_NUM      48
#define Y8_GPIO_NUM      11
#define Y7_GPIO_NUM      12
#define Y6_GPIO_NUM      14
#define Y5_GPIO_NUM      16
#define Y4_GPIO_NUM      18
#define Y3_GPIO_NUM      17
#define Y2_GPIO_NUM      15
#define VSYNC_GPIO_NUM   38
#define HREF_GPIO_NUM    47
#define PCLK_GPIO_NUM    13

#define MAX_PHOTOS 500

struct LabeledPhoto {
  uint8_t *buf;
  size_t len;
  String label;
};

LabeledPhoto photos[MAX_PHOTOS];
int photoCount = 0;

WebServer server(80);

static uint32_t crc32_table[256];

static void initCRC32() {
  for (uint32_t i = 0; i < 256; i++) {
    uint32_t crc = i;
    for (int j = 0; j < 8; j++) {
      if (crc & 1) crc = (crc >> 1) ^ 0xEDB88320;
      else crc >>= 1;
    }
    crc32_table[i] = crc;
  }
}

static uint32_t calcCRC32(const uint8_t *buf, size_t len) {
  uint32_t crc = 0xFFFFFFFF;
  for (size_t i = 0; i < len; i++) {
    crc = crc32_table[(crc ^ buf[i]) & 0xFF] ^ (crc >> 8);
  }
  return crc ^ 0xFFFFFFFF;
}

static void writeLE32(uint8_t *p, uint32_t v) {
  p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF;
  p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
}

static void writeLE16(uint8_t *p, uint16_t v) {
  p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF;
}

void writeData(const uint8_t *data, size_t len) {
  server.client().write(data, len);
}

void sendZipResponse() {
  if (photoCount == 0) {
    server.send(200, "text/plain", "No photos");
    return;
  }

  String zipName = "gestures.zip";
  size_t totalSize = 0;

  std::map<String, std::vector<int>> classMap;
  for (int i = 0; i < photoCount; i++) {
    classMap[photos[i].label].push_back(i);
  }

  std::vector<std::pair<String, int>> flatList;
  for (auto &kv : classMap) {
    for (int idx : kv.second) {
      flatList.push_back({kv.first, idx});
    }
  }

  int entryCount = flatList.size();
  std::vector<size_t> localHeaderSizes(entryCount);
  std::vector<size_t> nameLens(entryCount);

  size_t totalDataBytes = 0;
  size_t totalLocalHeaders = 0;
  for (int i = 0; i < entryCount; i++) {
    String fname = flatList[i].first + "/" + flatList[i].first + "_" + String(i + 1) + ".jpg";
    nameLens[i] = fname.length();
    localHeaderSizes[i] = 30 + nameLens[i];
    totalLocalHeaders += localHeaderSizes[i];
    totalDataBytes += photos[flatList[i].second].len;
  }

  size_t centralDirSize = 0;
  for (int i = 0; i < entryCount; i++) {
    centralDirSize += 46 + nameLens[i];
  }
  totalSize = totalLocalHeaders + totalDataBytes + centralDirSize + 22;

  server.setContentLength(totalSize);
  server.sendHeader("Content-Type", "application/zip");
  server.sendHeader("Content-Disposition", "attachment; filename=" + zipName);
  server.send(200, "application/zip", "");

  std::vector<size_t> offsets(entryCount);
  size_t currentOffset = 0;
  uint8_t headerBuf[46];

  for (int i = 0; i < entryCount; i++) {
    offsets[i] = currentOffset;
    String fname = flatList[i].first + "/" + flatList[i].first + "_" + String(i + 1) + ".jpg";
    size_t nLen = nameLens[i];
    int photoIdx = flatList[i].second;

    uint32_t crc = calcCRC32(photos[photoIdx].buf, photos[photoIdx].len);
    uint32_t sz = photos[photoIdx].len;

    memset(headerBuf, 0, sizeof(headerBuf));
    headerBuf[0] = 0x50; headerBuf[1] = 0x4B;
    headerBuf[2] = 0x03; headerBuf[3] = 0x04;
    writeLE16(headerBuf + 4, 20);
    writeLE16(headerBuf + 8, 0);
    writeLE32(headerBuf + 14, crc);
    writeLE32(headerBuf + 18, sz);
    writeLE32(headerBuf + 22, sz);
    writeLE16(headerBuf + 26, nLen);
    writeData(headerBuf, 30);
    writeData((const uint8_t *)fname.c_str(), nLen);
    writeData(photos[photoIdx].buf, photos[photoIdx].len);

    currentOffset += localHeaderSizes[i] + sz;
  }

  size_t centralDirOffset = currentOffset;
  for (int i = 0; i < entryCount; i++) {
    String fname = flatList[i].first + "/" + flatList[i].first + "_" + String(i + 1) + ".jpg";
    size_t nLen = nameLens[i];
    int photoIdx = flatList[i].second;

    uint32_t crc = calcCRC32(photos[photoIdx].buf, photos[photoIdx].len);
    uint32_t sz = photos[photoIdx].len;

    memset(headerBuf, 0, sizeof(headerBuf));
    headerBuf[0] = 0x50; headerBuf[1] = 0x4B;
    headerBuf[2] = 0x01; headerBuf[3] = 0x02;
    writeLE16(headerBuf + 4, 20);
    writeLE16(headerBuf + 6, 20);
    writeLE16(headerBuf + 10, 0);
    writeLE32(headerBuf + 16, crc);
    writeLE32(headerBuf + 20, sz);
    writeLE32(headerBuf + 24, sz);
    writeLE16(headerBuf + 28, nLen);
    writeLE32(headerBuf + 42, offsets[i]);
    writeData(headerBuf, 46);
    writeData((const uint8_t *)fname.c_str(), nLen);
  }

  memset(headerBuf, 0, sizeof(headerBuf));
  headerBuf[0] = 0x50; headerBuf[1] = 0x4B;
  headerBuf[2] = 0x05; headerBuf[3] = 0x06;
  writeLE16(headerBuf + 8, entryCount);
  writeLE16(headerBuf + 10, entryCount);
  writeLE32(headerBuf + 12, currentOffset - centralDirOffset);
  writeLE32(headerBuf + 16, centralDirOffset);
  writeData(headerBuf, 22);
}

const char *html_page = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Gesture Collector</title>
<style>
*{box-sizing:border-box}
body{background:#111;color:#eee;font-family:sans-serif;text-align:center;padding:12px;margin:0}
h1{font-size:20px;margin:0 0 2px;color:#fff}
#subtitle{font-size:12px;color:#888;margin-bottom:8px}
#stream{max-width:100%;border-radius:8px;border:2px solid #333;margin-bottom:10px;background:#000}
.class-btns{display:flex;gap:6px;justify-content:center;flex-wrap:wrap;margin-bottom:8px}
.class-btn{padding:14px 20px;border:none;border-radius:8px;font-size:16px;font-weight:bold;cursor:pointer;color:#fff;flex:1;min-width:100px;transition:transform .1s}
.class-btn:active{transform:scale(0.95)}
.class-btn span{display:block;font-size:11px;font-weight:normal;opacity:0.8;margin-top:2px}
.class-btn:disabled{opacity:0.4;cursor:not-allowed;transform:none}
.btn-fist{background:#e74c3c}
.btn-palm{background:#2ecc71}
.btn-peace{background:#3498db}
.stats{display:flex;gap:8px;justify-content:center;flex-wrap:wrap;margin-bottom:8px}
.stat{background:#1a1a2e;border-radius:6px;padding:6px 14px;font-size:13px;min-width:70px}
.stat .num{font-size:20px;font-weight:bold}
.stat .lbl{font-size:11px;color:#888}
.stat-fist .num{color:#e74c3c}
.stat-palm .num{color:#2ecc71}
.stat-peace .num{color:#3498db}
.action-row{display:flex;gap:6px;justify-content:center;flex-wrap:wrap;margin:8px 0}
.btn{background:#444;color:#fff;border:none;border-radius:6px;padding:10px 16px;font-size:13px;cursor:pointer;min-width:90px}
.btn-dl{background:#9b59b6}
.btn-clear{background:#e74c3c}
.btn-auto{background:#f39c12}
#status{font-size:12px;color:#aaa;margin:6px 0;min-height:18px}
.gallery{display:flex;flex-wrap:wrap;gap:5px;justify-content:center;margin-top:8px;padding:0}
.gallery .thumb{width:72px;height:54px;border-radius:4px;overflow:hidden;position:relative;border:2px solid #333;flex-shrink:0}
.gallery .thumb img{width:100%;height:100%;object-fit:cover;display:block}
.gallery .thumb .tag{position:absolute;bottom:0;left:0;right:0;background:rgba(0,0,0,0.7);font-size:9px;padding:1px 3px;text-align:center}
.tag-fist{color:#e74c3c}
.tag-palm{color:#2ecc71}
.tag-peace{color:#3498db}
</style>
</head>
<body>
<h1>Gesture Collector</h1>
<div id="subtitle">fist / palm / peace</div>
<img id="stream" src="/cam">
<div class="class-btns">
<button class="class-btn btn-fist" onclick="capture('fist')">fist <span id="c_fist">0</span></button>
<button class="class-btn btn-palm" onclick="capture('palm')">palm <span id="c_palm">0</span></button>
<button class="class-btn btn-peace" onclick="capture('peace')">peace <span id="c_peace">0</span></button>
</div>
<div class="action-row">
<button class="btn btn-auto" id="btnAuto" onclick="toggleAuto()">Auto</button>
<button class="btn btn-dl" onclick="downloadZip()">ZIP Download</button>
<button class="btn btn-clear" onclick="clearAll()">Clear All</button>
</div>
<div id="status">Ready</div>
<div class="gallery" id="gallery"></div>
<script>
let autoMode = false;
let autoInterval = null;
function st(msg){document.getElementById('status').textContent=msg;}
function cap(cls){
  fetch('/capture?class='+cls).then(r=>r.json()).then(d=>{
    st(d.label+': '+d.count);
    up();
  }).catch(()=>st('Error'));
}
function capture(cls){
  if(autoMode) return;
  const btns=document.querySelectorAll('.class-btn');
  btns.forEach(b=>b.disabled=true);
  cap(cls);
  btns.forEach(b=>b.disabled=false);
}
function toggleAuto(){
  autoMode=!autoMode;
  const btn=document.getElementById('btnAuto');
  const btns=document.querySelectorAll('.class-btn');
  if(autoMode){
    btn.style.background='#e67e22';
    btn.textContent='Stop';
    st('Auto mode: rotating through classes');
    btns.forEach(b=>b.disabled=true);
    let clsIdx=0;
    const classes=['fist','palm','peace'];
    autoInterval=setInterval(()=>{
      cap(classes[clsIdx]);
      clsIdx=(clsIdx+1)%classes.length;
    },600);
  } else {
    btn.style.background='#f39c12';
    btn.textContent='Auto';
    if(autoInterval){clearInterval(autoInterval);autoInterval=null;}
    btns.forEach(b=>b.disabled=false);
    st('Auto mode off');
  }
}
function downloadZip(){
  const btn=event.target;
  btn.disabled=true;st('Generating ZIP...');
  const a=document.createElement('a');
  a.href='/zip';document.body.appendChild(a);a.click();a.remove();
  setTimeout(()=>{btn.disabled=false;st('');},2000);
}
function clearAll(){
  if(!confirm('Delete all photos?'))return;
  fetch('/clear').then(r=>r.json()).then(d=>{
    st('Cleared '+d.removed+' photos');
    up();
  });
}
function renderGallery(photos){
  const g=document.getElementById('gallery');g.innerHTML='';
  const classes=['fist','palm','peace'];
  for(let i=0;i<photos.length;i++){
    const div=document.createElement('div');
    div.className='thumb';
    const img=document.createElement('img');
    img.src='/photo?id='+i+'&t='+Date.now();
    div.appendChild(img);
    const tag=document.createElement('div');
    tag.className='tag tag-'+photos[i];
    tag.textContent=photos[i];
    div.appendChild(tag);
    g.appendChild(div);
  }
}
function up(){
  fetch('/stats').then(r=>r.json()).then(d=>{
    for(const cls of ['fist','palm','peace']){
      document.getElementById('c_'+cls).textContent=d[cls]||0;
    }
    if(d.gallery) renderGallery(d.gallery);
  });
}
up();
</script>
</body>
</html>
)rawliteral";

void handleRoot() {
  server.send(200, "text/html", html_page);
}

void handleCam() {
  camera_fb_t *fb = esp_camera_fb_get();
  if (!fb) { server.send(500, "text/plain", "err"); return; }
  server.send_P(200, "image/jpeg", (const char *)fb->buf, fb->len);
  esp_camera_fb_return(fb);
}

void handleCapture() {
  if (!server.hasArg("class")) { server.send(400, "text/plain", "missing class"); return; }
  String label = server.arg("class");
  if (label != "fist" && label != "palm" && label != "peace") {
    server.send(400, "text/plain", "invalid class"); return;
  }
  int added = 0;
  if (photoCount < MAX_PHOTOS) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) {
      photos[photoCount].buf = (uint8_t *)malloc(fb->len);
      if (photos[photoCount].buf) {
        memcpy(photos[photoCount].buf, fb->buf, fb->len);
        photos[photoCount].len = fb->len;
        photos[photoCount].label = label;
        photoCount++;
        added = 1;
      }
      esp_camera_fb_return(fb);
    }
  }
  int count = 0;
  for (int i = 0; i < photoCount; i++) {
    if (photos[i].label == label) count++;
  }
  char buf[128];
  snprintf(buf, sizeof(buf), "{\"label\":\"%s\",\"count\":%d,\"added\":%d}", label.c_str(), count, added);
  server.send(200, "application/json", buf);
}

void handleStats() {
  int c_fist = 0, c_palm = 0, c_peace = 0;
  for (int i = 0; i < photoCount; i++) {
    if (photos[i].label == "fist") c_fist++;
    else if (photos[i].label == "palm") c_palm++;
    else if (photos[i].label == "peace") c_peace++;
  }
  String resp = "{\"fist\":" + String(c_fist) + ",\"palm\":" + String(c_palm) + ",\"peace\":" + String(c_peace) + ",\"gallery\":[";
  for (int i = 0; i < photoCount; i++) {
    if (i > 0) resp += ",";
    resp += "\"" + photos[i].label + "\"";
  }
  resp += "]}";
  server.send(200, "application/json", resp);
}

void handlePhoto() {
  if (!server.hasArg("id")) { server.send(400, "text/plain", "missing id"); return; }
  int id = server.arg("id").toInt();
  if (id < 0 || id >= photoCount) { server.send(404, "text/plain", "not found"); return; }
  server.send_P(200, "image/jpeg", (const char *)photos[id].buf, photos[id].len);
}

void handleClear() {
  int removed = photoCount;
  for (int i = 0; i < photoCount; i++) free(photos[i].buf);
  photoCount = 0;
  char buf[64];
  snprintf(buf, sizeof(buf), "{\"removed\":%d}", removed);
  server.send(200, "application/json", buf);
}

void handleZip() {
  sendZipResponse();
}

void setup() {
  Serial.begin(115200);
  delay(3000);

  initCRC32();

  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);

  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 10000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_QVGA;
  config.grab_mode = CAMERA_GRAB_LATEST;
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.jpeg_quality = 12;
  config.fb_count = 2;

  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("Camera init failed: 0x%x\n", err);
    return;
  }
  Serial.println("Camera OK");

  sensor_t *s = esp_camera_sensor_get();
  s->set_framesize(s, FRAMESIZE_QVGA);
  s->set_quality(s, 12);

  WiFi.softAP("gesture_collect", "12345678");
  Serial.println("AP started");
  Serial.print("SSID: gesture_collect  PW: 12345678");
  Serial.print("  IP: ");
  Serial.println(WiFi.softAPIP());

  server.on("/", handleRoot);
  server.on("/cam", handleCam);
  server.on("/capture", handleCapture);
  server.on("/stats", handleStats);
  server.on("/photo", handlePhoto);
  server.on("/clear", handleClear);
  server.on("/zip", handleZip);
  server.begin();
  Serial.println("HTTP server started");
}

void loop() {
  server.handleClient();
}
