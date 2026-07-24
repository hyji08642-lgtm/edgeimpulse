#include <WiFi.h>
#include <esp_camera.h>
#include <WebServer.h>
#include <ESPmDNS.h>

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

#define MAX_PHOTOS 100
#define BURST_SIZE 20

struct Photo {
  uint8_t *buf;
  size_t len;
};
Photo photos[MAX_PHOTOS];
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

void sendZipResponse(const char *prefix) {
  if (photoCount == 0) {
    server.send(200, "text/plain", "No photos");
    return;
  }

  char zipName[64];
  snprintf(zipName, sizeof(zipName), "%s.zip", prefix);
  size_t nameLen = strlen(prefix) + 8;
  size_t localHeaderSize = 30 + nameLen;
  size_t centralDirEntrySize = 46 + nameLen;
  size_t dataSize = 0;
  for (int i = 0; i < photoCount; i++) dataSize += photos[i].len;
  size_t totalSize = photoCount * localHeaderSize + dataSize
    + photoCount * centralDirEntrySize + 22;

  server.setContentLength(totalSize);
  server.sendHeader("Content-Type", "application/zip");
  server.sendHeader("Content-Disposition", "attachment; filename=" + String(zipName));
  server.send(200, "application/zip", "");

  size_t offsets[MAX_PHOTOS];
  size_t currentOffset = 0;
  uint8_t headerBuf[46];

  for (int i = 0; i < photoCount; i++) {
    offsets[i] = currentOffset;
    char fname[32];
    snprintf(fname, sizeof(fname), "%s_%03d.jpg", prefix, i + 1);

    uint32_t crc = calcCRC32(photos[i].buf, photos[i].len);
    uint32_t sz = photos[i].len;

    memset(headerBuf, 0, sizeof(headerBuf));
    headerBuf[0] = 0x50; headerBuf[1] = 0x4B;
    headerBuf[2] = 0x03; headerBuf[3] = 0x04;
    writeLE16(headerBuf + 4, 20);
    writeLE16(headerBuf + 8, 0);
    writeLE32(headerBuf + 14, crc);
    writeLE32(headerBuf + 18, sz);
    writeLE32(headerBuf + 22, sz);
    writeLE16(headerBuf + 26, nameLen);
    writeData(headerBuf, 30);
    writeData((const uint8_t *)fname, nameLen);
    writeData(photos[i].buf, photos[i].len);

    currentOffset += localHeaderSize + sz;
  }

  size_t centralDirOffset = currentOffset;
  for (int i = 0; i < photoCount; i++) {
    char fname[32];
    snprintf(fname, sizeof(fname), "%s_%03d.jpg", prefix, i + 1);

    uint32_t crc = calcCRC32(photos[i].buf, photos[i].len);
    uint32_t sz = photos[i].len;

    memset(headerBuf, 0, sizeof(headerBuf));
    headerBuf[0] = 0x50; headerBuf[1] = 0x4B;
    headerBuf[2] = 0x01; headerBuf[3] = 0x02;
    writeLE16(headerBuf + 4, 20);
    writeLE16(headerBuf + 6, 20);
    writeLE16(headerBuf + 10, 0);
    writeLE32(headerBuf + 16, crc);
    writeLE32(headerBuf + 20, sz);
    writeLE32(headerBuf + 24, sz);
    writeLE16(headerBuf + 28, nameLen);
    writeLE32(headerBuf + 42, offsets[i]);
    writeData(headerBuf, 46);
    writeData((const uint8_t *)fname, nameLen);
  }

  memset(headerBuf, 0, sizeof(headerBuf));
  headerBuf[0] = 0x50; headerBuf[1] = 0x4B;
  headerBuf[2] = 0x05; headerBuf[3] = 0x06;
  writeLE16(headerBuf + 8, photoCount);
  writeLE16(headerBuf + 10, photoCount);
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
<title>XIAO CAM</title>
<style>
body{background:#111;color:#fff;font-family:sans-serif;text-align:center;padding:16px;margin:0}
h1{font-size:18px;margin:0 0 4px}
#count{font-size:13px;color:#888;margin-bottom:8px}
#stream{max-width:100%;border-radius:6px;border:1px solid #333;margin-bottom:10px}
.gallery{display:flex;flex-wrap:wrap;gap:6px;justify-content:center;margin-top:10px;padding:0 8px}
.gallery img{width:80px;height:60px;object-fit:cover;border-radius:4px;border:1px solid #444;cursor:pointer}
.prefix-row{margin:8px 0;display:flex;align-items:center;justify-content:center;gap:6px}
.prefix-row label{font-size:13px;color:#aaa}
.prefix-row input{background:#222;color:#fff;border:1px solid #444;border-radius:4px;padding:6px 8px;font-size:14px;width:140px;text-align:center}
.gallery img:hover{border-color:#fff}
.btn{padding:10px 16px;margin:4px;border:none;border-radius:6px;font-size:14px;cursor:pointer;min-width:120px;color:#fff}
.btn-snap{background:#FF9800}
.btn-burst{background:#4CAF50}
.btn-zip{background:#2196F3}
.btn-clear{background:#f44336}
.btn:disabled{opacity:0.5;cursor:not-allowed}
#status{margin-top:10px;font-size:13px;color:#aaa}
</style>
</head>
<body>
<h1>XIAO ESP32S3 Sense</h1>
<div id="count">0 / 100</div>
<img id="stream" src="/cam">
<div>
<button class="btn btn-snap" id="btnSnap" onclick="snap()">사진찍기</button>
<button class="btn btn-burst" id="btnBurst" onclick="burst()">20장연속촬영</button>
</div>
<div class="prefix-row">
<label>파일명</label>
<input type="text" id="prefix" value="photo" maxlength="20">
</div>
<div>
<button class="btn btn-zip" id="btnZip" onclick="downloadZip()">ZIP 다운로드</button>
<button class="btn btn-clear" id="btnClear" onclick="clearAll()">전체 지우기</button>
</div>
<div id="status"></div>
<div class="gallery" id="gallery"></div>
<script>
setInterval(()=>{document.getElementById('stream').src='/cam?'+Date.now()},300);

function st(msg){document.getElementById('status').textContent=msg;}

function renderGallery(cnt){
  const g=document.getElementById('gallery');g.innerHTML='';
  for(let i=0;i<cnt;i++){
    const img=document.createElement('img');
    img.src='/photo?id='+i+'&t='+Date.now();
    img.title='photo '+(i+1);
    g.appendChild(img);
  }
}

function up(){
  fetch('/count').then(r=>r.json()).then(d=>{
    document.getElementById('count').textContent=d.count+' / 100';
    document.getElementById('btnZip').disabled=d.count===0;
    renderGallery(d.count);
  });
}

function snap(){
  const btn=document.getElementById('btnSnap');
  btn.disabled=true;st('촬영 중...');
  fetch('/snap').then(r=>r.json()).then(d=>{
    st(d.count+' / 100 (1장 추가)');
    btn.disabled=false;up();
  }).catch(()=>{st('오류');btn.disabled=false;});
}

function burst(){
  const btn=document.getElementById('btnBurst');
  btn.disabled=true;st('연속 촬영 중...');
  fetch('/burst').then(r=>r.json()).then(d=>{
    st(d.count+' / 100 ('+d.added+'장 추가)');
    btn.disabled=false;up();
  }).catch(()=>{st('오류');btn.disabled=false;});
}

function clearAll(){
  if(!confirm('모든 사진을 삭제하시겠습니까?'))return;
  fetch('/clear').then(r=>r.json()).then(d=>{
    st('삭제 완료 ('+d.removed+'장)');
    up();
  });
}

function downloadZip(){
  const btn=document.getElementById('btnZip');
  const pfx=encodeURIComponent(document.getElementById('prefix').value.trim()||'photo');
  btn.disabled=true;st('ZIP 생성 중...');
  const a=document.createElement('a');
  a.href='/zip?name='+pfx;document.body.appendChild(a);a.click();a.remove();
  setTimeout(()=>{btn.disabled=false;st('');},1000);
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

void handlePhoto() {
  if (!server.hasArg("id")) { server.send(400, "text/plain", "missing id"); return; }
  int id = server.arg("id").toInt();
  if (id < 0 || id >= photoCount) { server.send(404, "text/plain", "not found"); return; }
  server.send_P(200, "image/jpeg", (const char *)photos[id].buf, photos[id].len);
}

void handleSnap() {
  int added = 0;
  if (photoCount < MAX_PHOTOS) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) {
      photos[photoCount].buf = (uint8_t *)malloc(fb->len);
      if (photos[photoCount].buf) {
        memcpy(photos[photoCount].buf, fb->buf, fb->len);
        photos[photoCount].len = fb->len;
        photoCount++;
        added = 1;
      }
      esp_camera_fb_return(fb);
    }
  }
  char buf[64];
  snprintf(buf, sizeof(buf), "{\"count\":%d,\"added\":%d}", photoCount, added);
  server.send(200, "application/json", buf);
}

void handleCount() {
  char buf[32];
  snprintf(buf, sizeof(buf), "{\"count\":%d}", photoCount);
  server.send(200, "application/json", buf);
}

void handleBurst() {
  int added = 0;
  for (int i = 0; i < BURST_SIZE && photoCount < MAX_PHOTOS; i++) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) continue;
    photos[photoCount].buf = (uint8_t *)malloc(fb->len);
    if (photos[photoCount].buf) {
      memcpy(photos[photoCount].buf, fb->buf, fb->len);
      photos[photoCount].len = fb->len;
      photoCount++;
      added++;
    }
    esp_camera_fb_return(fb);
    delay(50);
  }
  char buf[64];
  snprintf(buf, sizeof(buf), "{\"count\":%d,\"added\":%d}", photoCount, added);
  server.send(200, "application/json", buf);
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
  String name = server.arg("name");
  if (name.length() == 0) name = "photo";
  sendZipResponse(name.c_str());
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  initCRC32();

  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);
  delay(100);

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
  config.jpeg_quality = 15;
  config.fb_count = 2;

  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("Camera init failed: 0x%x\n", err);
    return;
  }
  Serial.println("Camera OK");

  sensor_t *s = esp_camera_sensor_get();
  s->set_framesize(s, FRAMESIZE_QVGA);

  WiFi.softAP("hyeonji", "12345678");
  Serial.println("AP started");
  Serial.print("SSID: hyeonji  PW: 12345678");
  Serial.print("  IP: ");
  Serial.println(WiFi.softAPIP());

  if (MDNS.begin("xiao")) {
    MDNS.addService("http", "tcp", 80);
    Serial.println("mDNS: http://xiao.local");
  }

  server.on("/", handleRoot);
  server.on("/cam", handleCam);
  server.on("/photo", handlePhoto);
  server.on("/snap", handleSnap);
  server.on("/count", handleCount);
  server.on("/burst", handleBurst);
  server.on("/clear", handleClear);
  server.on("/zip", handleZip);
  server.begin();
  Serial.println("HTTP server started");
}

void loop() {
  server.handleClient();
}
