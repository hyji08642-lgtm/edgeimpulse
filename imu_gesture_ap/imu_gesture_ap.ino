#include <WiFi.h>
#include <WebServer.h>
#include <Adafruit_BNO055.h>
#include <Adafruit_Sensor.h>

#define BNO_ADDR 0x29
Adafruit_BNO055 bno = Adafruit_BNO055(55, BNO_ADDR);

// ── configurable params ──
int gSampleRateHz = 100;
int gWindowMs = 2000;
#define MAX_SAMPLES 45
#define AXES 6

float *dataBuffer = NULL;
String labels[MAX_SAMPLES];
int rowCounts[MAX_SAMPLES];
int sampleCount = 0;

WebServer server(80);

// ── CRC / ZIP ──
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
static uint32_t calcCRC32(const uint8_t *b, size_t l) {
  uint32_t c = 0xFFFFFFFF;
  for (size_t i = 0; i < l; i++) c = crc32_table[(c ^ b[i]) & 0xFF] ^ (c >> 8);
  return c ^ 0xFFFFFFFF;
}


float *sdata(int i) { return dataBuffer + i * (gWindowMs / (1000 / gSampleRateHz)) * AXES; }

void sendZip() {
  if (sampleCount == 0) { server.send(200, "text/plain", "No data"); return; }
  Serial.printf("ZIP: %d samples\n", sampleCount);

  // Build CSV strings and calculate sizes
  String *csvs = new String[sampleCount];
  String *names = new String[sampleCount];
  uint32_t *crcs = (uint32_t*)ps_malloc(sampleCount * sizeof(uint32_t));
  size_t totalZip = 0;

  for (int i = 0; i < sampleCount; i++) {
    names[i] = labels[i] + "/" + labels[i] + "_" + String(i+1) + ".csv";
    float *d = sdata(i);
    for (int r = 0; r < rowCounts[i]; r++) {
      char ln[80];
      snprintf(ln,80,"%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n",
        d[r*6],d[r*6+1],d[r*6+2],d[r*6+3],d[r*6+4],d[r*6+5]);
      csvs[i] += ln;
    }
    crcs[i] = calcCRC32((const uint8_t*)csvs[i].c_str(), csvs[i].length());
    totalZip += 30 + names[i].length() + csvs[i].length();  // local header + data
    totalZip += 46 + names[i].length();                      // central dir entry
  }
  totalZip += 22; // EOCD

  Serial.printf("ZIP size: %u bytes\n", (unsigned)totalZip);
  uint8_t *zip = (uint8_t*)ps_malloc(totalZip);
  if (!zip) {
    server.send(500, "text/plain", "PSRAM alloc failed");
    delete[] csvs; delete[] names; free(crcs);
    return;
  }

  size_t pos = 0;
  size_t *offs = (size_t*)ps_malloc(sampleCount * sizeof(size_t));

  // Local file headers + data
  for (int i = 0; i < sampleCount; i++) {
    offs[i] = pos;
    uint32_t crc = crcs[i];
    uint32_t sz = csvs[i].length();
    uint16_t nl = names[i].length();

    uint8_t h[30] = {0};
    h[0]=0x50; h[1]=0x4B; h[2]=0x03; h[3]=0x04; h[4]=20;
    h[14]=crc&0xFF; h[15]=(crc>>8)&0xFF; h[16]=(crc>>16)&0xFF; h[17]=(crc>>24)&0xFF;
    h[18]=sz&0xFF; h[19]=(sz>>8)&0xFF; h[20]=(sz>>16)&0xFF; h[21]=(sz>>24)&0xFF;
    h[22]=sz&0xFF; h[23]=(sz>>8)&0xFF; h[24]=(sz>>16)&0xFF; h[25]=(sz>>24)&0xFF;
    h[26]=nl&0xFF; h[27]=nl>>8;
    memcpy(zip+pos, h, 30); pos += 30;
    memcpy(zip+pos, names[i].c_str(), nl); pos += nl;
    memcpy(zip+pos, csvs[i].c_str(), sz); pos += sz;
  }

  size_t cdStart = pos;

  // Central directory
  for (int i = 0; i < sampleCount; i++) {
    uint32_t crc = crcs[i];
    uint32_t sz = csvs[i].length();
    uint16_t nl = names[i].length();

    uint8_t h[46] = {0};
    h[0]=0x50; h[1]=0x4B; h[2]=0x01; h[3]=0x02; h[4]=20; h[5]=20;
    h[16]=crc&0xFF; h[17]=(crc>>8)&0xFF; h[18]=(crc>>16)&0xFF; h[19]=(crc>>24)&0xFF;
    h[20]=sz&0xFF; h[21]=(sz>>8)&0xFF; h[22]=(sz>>16)&0xFF; h[23]=(sz>>24)&0xFF;
    h[24]=sz&0xFF; h[25]=(sz>>8)&0xFF; h[26]=(sz>>16)&0xFF; h[27]=(sz>>24)&0xFF;
    h[28]=nl&0xFF; h[29]=nl>>8;
    h[42]=offs[i]&0xFF; h[43]=(offs[i]>>8)&0xFF; h[44]=(offs[i]>>16)&0xFF; h[45]=(offs[i]>>24)&0xFF;
    memcpy(zip+pos, h, 46); pos += 46;
    memcpy(zip+pos, names[i].c_str(), nl); pos += nl;
  }

  size_t cdSize = pos - cdStart;

  // EOCD
  uint8_t eocd[22] = {0};
  eocd[0]=0x50; eocd[1]=0x4B; eocd[2]=0x05; eocd[3]=0x06;
  eocd[8]=sampleCount&0xFF; eocd[9]=sampleCount>>8;
  eocd[10]=sampleCount&0xFF; eocd[11]=sampleCount>>8;
  eocd[12]=cdSize&0xFF; eocd[13]=(cdSize>>8)&0xFF; eocd[14]=(cdSize>>16)&0xFF; eocd[15]=(cdSize>>24)&0xFF;
  eocd[16]=cdStart&0xFF; eocd[17]=(cdStart>>8)&0xFF; eocd[18]=(cdStart>>16)&0xFF; eocd[19]=(cdStart>>24)&0xFF;
  memcpy(zip+pos, eocd, 22); pos += 22;

  Serial.printf("ZIP built: %u/%u bytes\n", (unsigned)pos, (unsigned)totalZip);

  // Send raw HTTP response (bypass WebServer.send for binary data)
  WiFiClient client = server.client();
  String header = "HTTP/1.1 200 OK\r\n";
  header += "Content-Type: application/zip\r\n";
  header += "Content-Disposition: attachment; filename=imu_gestures.zip\r\n";
  header += "Content-Length: " + String(totalZip) + "\r\n";
  header += "Connection: close\r\n\r\n";
  client.write((const uint8_t*)header.c_str(), header.length());
  client.write(zip, totalZip);
  client.stop();

  free(zip); free(offs); free(crcs);
  delete[] csvs; delete[] names;
  Serial.println("ZIP sent");
}

// ── last sensor reading (for live display) ──
volatile float lastAccel[3] = {0};
volatile float lastGyro[3] = {0};
volatile unsigned long lastSensorMs = 0;

void readSensor() {
  sensors_event_t a, g;
  bno.getEvent(&a, Adafruit_BNO055::VECTOR_ACCELEROMETER);
  bno.getEvent(&g, Adafruit_BNO055::VECTOR_GYROSCOPE);
  lastAccel[0] = a.acceleration.x; lastAccel[1] = a.acceleration.y; lastAccel[2] = a.acceleration.z;
  lastGyro[0] = g.gyro.x; lastGyro[1] = g.gyro.y; lastGyro[2] = g.gyro.z;
  lastSensorMs = millis();
}

// ── HTML page ──
const char html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>IMU Gesture</title>
<style>
*{box-sizing:border-box}
body{background:#111;color:#eee;font-family:monospace;text-align:center;padding:12px;margin:0}
h1{font-size:18px;margin:0 0 2px;color:#fff}
#sub{font-size:11px;color:#888;margin-bottom:8px}
#sensor-box{background:#0a0a1a;border:1px solid #333;border-radius:8px;padding:10px;margin-bottom:8px;font-size:13px;line-height:1.6}
#sensor-box .val{font-weight:bold}
#sensor-box .ax{color:#e74c3c} #sensor-box .ay{color:#2ecc71} #sensor-box .az{color:#3498db}
#sensor-box .gx{color:#e67e22} #sensor-box .gy{color:#f1c40f} #sensor-box .gz{color:#9b59b6}
.s-row{display:flex;gap:8px;justify-content:center;margin-bottom:8px;font-size:12px}
.s-row label{color:#888}
.s-row select,.s-row input{background:#222;color:#fff;border:1px solid #444;border-radius:4px;padding:4px 6px;font-size:12px;width:70px;text-align:center}
#cd{font-size:48px;font-weight:bold;padding:16px;margin:8px 0;border-radius:10px;min-height:80px;display:flex;align-items:center;justify-content:center;background:#1a1a2e}
.btn-grid{display:flex;gap:8px;margin:8px 0}
.btn-grid button{flex:1;padding:14px;border:none;border-radius:8px;font-size:16px;font-weight:bold;cursor:pointer;color:#fff}
.btn-grid button:disabled{opacity:0.4}
.s1{background:#e74c3c} .s2{background:#2ecc71} .s3{background:#3498db}
.stats{display:flex;gap:8px;justify-content:center;margin:8px 0}
.stat{background:#1a1a2e;border-radius:6px;padding:4px 12px;min-width:50px;font-size:12px}
.stat .n{font-size:18px;font-weight:bold}
.c1 .n{color:#e74c3c} .c2 .n{color:#2ecc71} .c3 .n{color:#3498db}
#st{font-size:12px;color:#888;margin:6px 0;min-height:16px}
.actions{display:flex;gap:6px;justify-content:center;margin:6px 0}
.btn{background:#555;color:#fff;border:none;border-radius:5px;padding:8px 14px;font-size:12px;cursor:pointer}
.dl{background:#8e44ad} .cl{background:#c0392b}
</style>
</head>
<body>
<h1>IMU Gesture Collector</h1>
<div id="sub">shake / wave / circle &mdash; BNO055</div>
<div class="s-row">
  <label>Duration <select id="dur">
    <option value="1000">1s</option><option value="2000" selected>2s</option><option value="3000">3s</option>
  </select></label>
  <label>Rate <select id="freq">
    <option value="50">50Hz</option><option value="100" selected>100Hz</option><option value="200">200Hz</option>
  </select></label>
</div>
<div id="cd">Press a button</div>
<div class="btn-grid">
<button class="s1" id="b1" onclick="r(1)">SHAKE</button>
<button class="s2" id="b2" onclick="r(2)">WAVE</button>
<button class="s3" id="b3" onclick="r(3)">CIRCLE</button>
</div>
<div class="stats">
<div class="stat c1">shake<div class="n" id="c1">0</div></div>
<div class="stat c2">wave<div class="n" id="c2">0</div></div>
<div class="stat c3">circle<div class="n" id="c3">0</div></div>
</div>
<div id="st">Press button, wait for GO!, then do the gesture.</div>
<div class="actions">
<button class="btn dl" id="dlb" onclick="dl()">ZIP Download</button>
<button class="btn cl" onclick="cl()">Clear</button>
</div>
<script>
function r(cls){
  let lb={1:'shake',2:'wave',3:'circle'};
  let btns=[b1,b2,b3]; btns.forEach(b=>b.disabled=true);
  let dur=parseInt(document.getElementById('dur').value);
  let fr=parseInt(document.getElementById('freq').value);
  let cd=document.getElementById('cd');
  cd.style.background='#f39c12';
  cd.textContent='3';setTimeout(()=>{cd.textContent='2';},600);
  setTimeout(()=>{cd.textContent='1';},1200);
  setTimeout(()=>{
    cd.style.background='#2ecc71';cd.textContent='GO!';
    document.getElementById('st').textContent='Recording '+lb[cls]+' ('+(dur/1000)+'s)...';
    fetch('/record?c='+cls+'&ms='+dur+'&hz='+fr).then(r=>r.json()).then(d=>{
      if(d.ok){document.getElementById('st').textContent=d.l+' saved (#'+d.n+')';up();}
      else{document.getElementById('st').textContent='Error: '+d.e;}
    });
  },1800);
  setTimeout(()=>{cd.style.background='#1a1a2e';cd.textContent='Done';btns.forEach(b=>b.disabled=false);},dur+2500);
}
function dl(){let a=document.createElement('a');a.href='/zip';document.body.appendChild(a);a.click();a.remove();}
function cl(){if(!confirm('Delete all?'))return;fetch('/clear').then(r=>r.json()).then(d=>{document.getElementById('st').textContent='Cleared '+d.n;up();});}
function up(){
  fetch('/cnt').then(r=>r.json()).then(d=>{
    c1.textContent=d[0];c2.textContent=d[1];c3.textContent=d[2];
    dlb.disabled=(d[0]+d[1]+d[2]==0);
  });
}
up();
</script>
</body>
</html>
)rawliteral";

void handleRoot() { server.send(200, "text/html", html); }

void handleSensor() {
  char b[128];
  snprintf(b,128,"{\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,\"gx\":%.3f,\"gy\":%.3f,\"gz\":%.3f}",
    lastAccel[0], lastAccel[1], lastAccel[2], lastGyro[0], lastGyro[1], lastGyro[2]);
  server.send(200, "application/json", b);
}

void handleRecord() {
  if (!server.hasArg("c")) { server.send(200,"application/json","{\"ok\":0,\"e\":\"no c\"}"); return; }
  int cls = server.arg("c").toInt();
  if (cls<1||cls>3) { server.send(200,"application/json","{\"ok\":0,\"e\":\"bad c\"}"); return; }
  static const char *ln[]={"shake","wave","circle"};
  if (sampleCount>=MAX_SAMPLES) { server.send(200,"application/json","{\"ok\":0,\"e\":\"full\"}"); return; }

  int hz = server.hasArg("hz") ? server.arg("hz").toInt() : gSampleRateHz;
  int ms = server.hasArg("ms") ? server.arg("ms").toInt() : gWindowMs;
  if (hz<10) hz=10; if (hz>500) hz=500;
  if (ms<200) ms=200; if (ms>10000) ms=10000;

  int rowsNeeded = ms / (1000 / hz);
  if (rowsNeeded < 5) rowsNeeded = 5;
  Serial.printf("REC: %s %dms %dhz\n", ln[cls-1], ms, hz);

  labels[sampleCount] = ln[cls-1];
  int maxRows = gWindowMs / (1000 / gSampleRateHz);
  if (rowsNeeded > maxRows) rowsNeeded = maxRows;
  float *d = sdata(sampleCount);
  int rows = 0;

  unsigned long t0 = millis(), last = 0;
  unsigned long interval = 1000 / hz;
  while (millis() - t0 < (unsigned long)ms && rows < maxRows) {
    unsigned long now = millis();
    if (now - last >= interval) {
      last = now;
      readSensor();
      int r = rows * 6;
      d[r] = lastAccel[0]; d[r+1] = lastAccel[1]; d[r+2] = lastAccel[2];
      d[r+3] = lastGyro[0]; d[r+4] = lastGyro[1]; d[r+5] = lastGyro[2];
      rows++;
    }
  }
  rowCounts[sampleCount] = rows;
  sampleCount++;

  int n = 0;
  for (int i = 0; i < sampleCount; i++) { if (labels[i] == ln[cls-1]) n++; }
  Serial.printf("SAVED: %s idx=%d total=%d rows=%d\n", ln[cls-1], sampleCount-1, n, rows);
  char buf[128];
  snprintf(buf,128,"{\"ok\":1,\"l\":\"%s\",\"n\":%d}", ln[cls-1], n);
  server.send(200, "application/json", buf);
}

void handleCounts() {
  int c[3]={0};
  for(int i=0;i<sampleCount;i++){if(labels[i]=="shake")c[0]++;else if(labels[i]=="wave")c[1]++;else c[2]++;}
  char b[32]; snprintf(b,32,"[%d,%d,%d]",c[0],c[1],c[2]);
  server.send(200,"application/json",b);
}

void handleClear() { int n=sampleCount; sampleCount=0; char b[32]; snprintf(b,32,"{\"n\":%d}",n); server.send(200,"application/json",b); }
void handleZip() { sendZip(); }

void setup() {
  Serial.begin(115200);
  delay(3000);

  int bufSize = MAX_SAMPLES * (gWindowMs / (1000 / gSampleRateHz)) * AXES;
  dataBuffer = (float*)ps_calloc(bufSize, sizeof(float));
  if (!dataBuffer) { Serial.println("PSRAM fail"); while(1); }

  initCRC32();
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);

  Wire.begin(5, 6);
  if (!bno.begin()) { Serial.println("ERR:BNO055"); while(1); }
  delay(100); bno.setExtCrystalUse(true);
  Serial.println("BNO055 OK");

  // read sensor once to validate
  readSensor();

  WiFi.softAP("XIAO-IMU", "12345678");
  Serial.print("AP: XIAO-IMU PW: 12345678 IP: ");
  Serial.println(WiFi.softAPIP());

  server.on("/", handleRoot);
  server.on("/sensor", handleSensor);
  server.on("/record", handleRecord);
  server.on("/cnt", handleCounts);
  server.on("/clear", handleClear);
  server.on("/zip", handleZip);
  server.begin();
  Serial.println("Ready");
}

void loop() {
  static unsigned long lastRead = 0;
  unsigned long now = millis();
  if (now - lastRead >= 10) { lastRead = now; readSensor(); }
  server.handleClient();
}
