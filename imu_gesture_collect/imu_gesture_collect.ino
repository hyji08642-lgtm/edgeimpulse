#include <WiFi.h>
#include <WebServer.h>
#include <Adafruit_BNO055.h>
#include <Adafruit_Sensor.h>

#define BNO_ADDR 0x29
Adafruit_BNO055 bno = Adafruit_BNO055(55, BNO_ADDR);

#define SAMPLE_RATE_HZ  100
#define WINDOW_MS       2000
#define ROWS_PER_SAMPLE (WINDOW_MS / (1000 / SAMPLE_RATE_HZ))
#define AXES            6
#define MAX_SAMPLES     30

struct IMUSample {
  String label;
  float *data;
  int rows;
};

IMUSample samples[MAX_SAMPLES];
int sampleCount = 0;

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

void writeData(const uint8_t *data, size_t len) {
  server.client().write(data, len);
}

String classLabel(int idx) {
  if (idx == 0) return "shake";
  if (idx == 1) return "wave";
  return "circle";
}

void collectSample(String label) {
  if (sampleCount >= MAX_SAMPLES) return;

  IMUSample &s = samples[sampleCount];
  s.label = label;
  s.data = (float *)ps_malloc(ROWS_PER_SAMPLE * AXES * sizeof(float));
  if (!s.data) return;
  s.rows = 0;

  unsigned long interval = 1000 / SAMPLE_RATE_HZ;
  unsigned long start = millis();
  unsigned long last = 0;

  while (millis() - start < WINDOW_MS) {
    unsigned long now = millis();
    if (now - last >= interval) {
      last = now;

      sensors_event_t accel, gyro;
      bno.getEvent(&accel, Adafruit_BNO055::VECTOR_ACCELEROMETER);
      bno.getEvent(&gyro, Adafruit_BNO055::VECTOR_GYROSCOPE);

      int r = s.rows;
      s.data[r * AXES + 0] = accel.acceleration.x;
      s.data[r * AXES + 1] = accel.acceleration.y;
      s.data[r * AXES + 2] = accel.acceleration.z;
      s.data[r * AXES + 3] = gyro.gyro.x;
      s.data[r * AXES + 4] = gyro.gyro.y;
      s.data[r * AXES + 5] = gyro.gyro.z;
      s.rows++;

      if (s.rows >= ROWS_PER_SAMPLE) break;
    }
  }
  sampleCount++;
}

int countByLabel(String label) {
  int c = 0;
  for (int i = 0; i < sampleCount; i++) {
    if (samples[i].label == label) c++;
  }
  return c;
}

void sendZipResponse() {
  if (sampleCount == 0) {
    server.send(200, "text/plain", "No samples");
    return;
  }

  String zipName = "imu_gestures.zip";
  size_t totalSize = 0;

  int entryCount = sampleCount;
  struct EntryInfo {
    String fname;
    size_t nameLen;
    size_t fileBytes;
    String csvContent;
  };

  EntryInfo entries[MAX_SAMPLES];
  for (int i = 0; i < entryCount; i++) {
    String name = samples[i].label + "/" + samples[i].label + "_" + String(i + 1) + ".csv";
    entries[i].fname = name;
    entries[i].nameLen = name.length();
    String csv = "";
    for (int r = 0; r < samples[i].rows; r++) {
      char line[128];
      snprintf(line, sizeof(line), "%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n",
        samples[i].data[r * AXES + 0],
        samples[i].data[r * AXES + 1],
        samples[i].data[r * AXES + 2],
        samples[i].data[r * AXES + 3],
        samples[i].data[r * AXES + 4],
        samples[i].data[r * AXES + 5]);
      csv += line;
    }
    entries[i].csvContent = csv;
    entries[i].fileBytes = csv.length();
  }

  size_t totalLocalHeaders = 0;
  size_t totalDataBytes = 0;
  size_t totalCentralDir = 0;
  for (int i = 0; i < entryCount; i++) {
    totalLocalHeaders += 30 + entries[i].nameLen;
    totalDataBytes += entries[i].fileBytes;
    totalCentralDir += 46 + entries[i].nameLen;
  }
  totalSize = totalLocalHeaders + totalDataBytes + totalCentralDir + 22;

  server.setContentLength(totalSize);
  server.sendHeader("Content-Type", "application/zip");
  server.sendHeader("Content-Disposition", "attachment; filename=" + zipName);
  server.send(200, "application/zip", "");

  size_t offsets[MAX_SAMPLES];
  size_t currentOffset = 0;
  uint8_t h[46];

  for (int i = 0; i < entryCount; i++) {
    offsets[i] = currentOffset;
    size_t nLen = entries[i].nameLen;
    uint32_t crc = calcCRC32((uint8_t *)entries[i].csvContent.c_str(), entries[i].fileBytes);
    uint32_t sz = entries[i].fileBytes;

    memset(h, 0, 46);
    h[0] = 0x50; h[1] = 0x4B; h[2] = 0x03; h[4] = 0x04;
    h[4] = 20; h[8] = 0; h[9] = 0;
    h[14] = crc & 0xFF; h[15] = (crc >> 8) & 0xFF; h[16] = (crc >> 16) & 0xFF; h[17] = (crc >> 24) & 0xFF;
    h[18] = sz & 0xFF; h[19] = (sz >> 8) & 0xFF; h[20] = (sz >> 16) & 0xFF; h[21] = (sz >> 24) & 0xFF;
    h[22] = sz & 0xFF; h[23] = (sz >> 8) & 0xFF; h[24] = (sz >> 16) & 0xFF; h[25] = (sz >> 24) & 0xFF;
    h[26] = nLen & 0xFF; h[27] = (nLen >> 8) & 0xFF;
    writeData(h, 30);
    writeData((uint8_t *)entries[i].fname.c_str(), nLen);
    writeData((uint8_t *)entries[i].csvContent.c_str(), entries[i].fileBytes);
    currentOffset += 30 + nLen + sz;
  }

  size_t centralDirOffset = currentOffset;
  for (int i = 0; i < entryCount; i++) {
    size_t nLen = entries[i].nameLen;
    uint32_t crc = calcCRC32((uint8_t *)entries[i].csvContent.c_str(), entries[i].fileBytes);
    uint32_t sz = entries[i].fileBytes;

    memset(h, 0, 46);
    h[0] = 0x50; h[1] = 0x4B; h[2] = 0x01; h[4] = 0x02;
    h[4] = 20; h[6] = 20; h[10] = 0; h[11] = 0;
    h[16] = crc & 0xFF; h[17] = (crc >> 8) & 0xFF; h[18] = (crc >> 16) & 0xFF; h[19] = (crc >> 24) & 0xFF;
    h[20] = sz & 0xFF; h[21] = (sz >> 8) & 0xFF; h[22] = (sz >> 16) & 0xFF; h[23] = (sz >> 24) & 0xFF;
    h[24] = sz & 0xFF; h[25] = (sz >> 8) & 0xFF; h[26] = (sz >> 16) & 0xFF; h[27] = (sz >> 24) & 0xFF;
    h[28] = nLen & 0xFF; h[29] = (nLen >> 8) & 0xFF;
    h[42] = offsets[i] & 0xFF; h[43] = (offsets[i] >> 8) & 0xFF; h[44] = (offsets[i] >> 16) & 0xFF; h[45] = (offsets[i] >> 24) & 0xFF;
    writeData(h, 46);
    writeData((uint8_t *)entries[i].fname.c_str(), nLen);
  }

  memset(h, 0, 46);
  h[0] = 0x50; h[1] = 0x4B; h[2] = 0x05; h[4] = 0x06;
  h[8] = entryCount & 0xFF; h[9] = (entryCount >> 8) & 0xFF;
  h[10] = entryCount & 0xFF; h[11] = (entryCount >> 8) & 0xFF;
  uint32_t cdSize = currentOffset - centralDirOffset;
  h[12] = cdSize & 0xFF; h[13] = (cdSize >> 8) & 0xFF; h[14] = (cdSize >> 16) & 0xFF; h[15] = (cdSize >> 24) & 0xFF;
  h[16] = centralDirOffset & 0xFF; h[17] = (centralDirOffset >> 8) & 0xFF; h[18] = (centralDirOffset >> 16) & 0xFF; h[19] = (centralDirOffset >> 24) & 0xFF;
  writeData(h, 22);
}

const char *html_page = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>IMU Gesture Collector</title>
<style>
*{box-sizing:border-box}
body{background:#111;color:#eee;font-family:sans-serif;text-align:center;padding:12px;margin:0}
h1{font-size:20px;margin:0 0 4px;color:#fff}
#sub{font-size:12px;color:#888;margin-bottom:12px}
.info{background:#1a1a2e;border-radius:8px;padding:10px;margin-bottom:12px;font-size:13px;color:#aaa}
.info span{color:#fff;font-weight:bold}
.gesture-grid{display:flex;flex-direction:column;gap:8px;margin-bottom:12px}
.gesture-btn{padding:18px;border:none;border-radius:10px;font-size:18px;font-weight:bold;cursor:pointer;color:#fff;display:flex;justify-content:space-between;align-items:center;transition:transform .1s}
.gesture-btn:active{transform:scale(0.97)}
.gesture-btn .count{font-size:24px;background:rgba(0,0,0,0.3);border-radius:8px;padding:2px 14px}
.gesture-btn:disabled{opacity:0.4;cursor:not-allowed;transform:none}
.btn-shake{background:#e74c3c}
.btn-wave{background:#2ecc71}
.btn-circle{background:#3498db}
.action-row{display:flex;gap:6px;justify-content:center;flex-wrap:wrap;margin:12px 0}
.btn{background:#444;color:#fff;border:none;border-radius:6px;padding:10px 16px;font-size:13px;cursor:pointer;min-width:90px}
.btn-dl{background:#9b59b6}
.btn-clear{background:#e74c3c}
#status{font-size:13px;color:#aaa;margin:8px 0;min-height:20px;padding:8px;background:#1a1a2e;border-radius:6px}
</style>
</head>
<body>
<h1>IMU Gesture Collector</h1>
<div id="sub">shake / wave / circle &mdash; BNO055</div>
<div class="info">
Collecting: <span>2 seconds</span> at <span>100 Hz</span> (6 axes: accel + gyro)<br>
Hold sensor still until countdown finishes.
</div>
<div id="status">Ready. Press a gesture button to record.</div>
<div class="gesture-grid">
<button class="gesture-btn btn-shake" onclick="record('shake')">shake <span class="count" id="c_shake">0</span></button>
<button class="gesture-btn btn-wave" onclick="record('wave')">wave <span class="count" id="c_wave">0</span></button>
<button class="gesture-btn btn-circle" onclick="record('circle')">circle <span class="count" id="c_circle">0</span></button>
</div>
<div class="action-row">
<button class="btn btn-dl" id="btnDl" onclick="downloadZip()">ZIP Download</button>
<button class="btn btn-clear" onclick="clearAll()">Clear All</button>
</div>
<script>
function st(msg){document.getElementById('status').textContent=msg;}
function record(cls){
  const btns=document.querySelectorAll('.gesture-btn');
  btns.forEach(b=>b.disabled=true);
  st('Recording '+cls+'... hold the gesture for 2 seconds');
  fetch('/collect?class='+cls).then(r=>r.json()).then(d=>{
    if(d.ok){
      st(cls+' recorded! (total: '+d.total+')');
    } else {
      st('Error: '+d.error);
    }
    btns.forEach(b=>b.disabled=false);
    updateCounts();
  }).catch(()=>{st('Connection error');btns.forEach(b=>b.disabled=false);});
}
function downloadZip(){
  const btn=document.getElementById('btnDl');
  btn.disabled=true;st('Generating ZIP...');
  const a=document.createElement('a');
  a.href='/zip';document.body.appendChild(a);a.click();a.remove();
  setTimeout(()=>{btn.disabled=false;st('');},2000);
}
function clearAll(){
  if(!confirm('Delete all samples?'))return;
  fetch('/clear').then(r=>r.json()).then(d=>{
    st('Cleared '+d.removed+' samples');
    updateCounts();
  });
}
function updateCounts(){
  fetch('/counts').then(r=>r.json()).then(d=>{
    document.getElementById('c_shake').textContent=d.shake;
    document.getElementById('c_wave').textContent=d.wave;
    document.getElementById('c_circle').textContent=d.circle;
    document.getElementById('btnDl').disabled=(d.total===0);
  });
}
updateCounts();
</script>
</body>
</html>
)rawliteral";

void handleRoot() {
  server.send(200, "text/html", html_page);
}

void handleCollect() {
  if (!server.hasArg("class")) { server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing class\"}"); return; }
  String label = server.arg("class");
  if (label != "shake" && label != "wave" && label != "circle") {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"invalid class\"}"); return;
  }
  if (sampleCount >= MAX_SAMPLES) {
    server.send(200, "application/json", "{\"ok\":false,\"error\":\"max samples reached\"}"); return;
  }

  collectSample(label);

  int total = countByLabel(label);
  char buf[128];
  snprintf(buf, sizeof(buf), "{\"ok\":true,\"label\":\"%s\",\"total\":%d}", label.c_str(), total);
  server.send(200, "application/json", buf);
}

void handleCounts() {
  int shake = countByLabel("shake");
  int wave = countByLabel("wave");
  int circle = countByLabel("circle");
  char buf[64];
  snprintf(buf, sizeof(buf), "{\"shake\":%d,\"wave\":%d,\"circle\":%d,\"total\":%d}",
    shake, wave, circle, shake + wave + circle);
  server.send(200, "application/json", buf);
}

void handleClear() {
  int removed = sampleCount;
  for (int i = 0; i < sampleCount; i++) {
    if (samples[i].data) free(samples[i].data);
  }
  sampleCount = 0;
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

  Wire.begin(5, 6);

  Serial.println("Init BNO055...");
  if (!bno.begin()) {
    Serial.println("BNO055 not found!");
    while (1) { delay(1000); }
  }
  Serial.println("BNO055 OK");
  delay(100);
  bno.setExtCrystalUse(true);

  WiFi.softAP("imu_gesture", "12345678");
  Serial.println("AP started");
  Serial.print("SSID: imu_gesture  PW: 12345678");
  Serial.print("  IP: ");
  Serial.println(WiFi.softAPIP());

  server.on("/", handleRoot);
  server.on("/collect", handleCollect);
  server.on("/counts", handleCounts);
  server.on("/clear", handleClear);
  server.on("/zip", handleZip);
  server.begin();
  Serial.println("Server started");
}

void loop() {
  server.handleClient();
}
