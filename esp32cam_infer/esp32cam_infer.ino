#include <WiFi.h>
#include <esp_camera.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include "esp_heap_caps.h"
#include <test2_inferencing.h>
#include "edge-impulse-sdk/dsp/image/image.hpp"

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

#define EI_CAMERA_RAW_FRAME_BUFFER_COLS 320
#define EI_CAMERA_RAW_FRAME_BUFFER_ROWS 240

WebServer server(80);
static bool debug_nn = false;
static bool is_camera_init = false;
uint8_t *snap_buf = NULL;

static ei_impulse_result_t last_result;
static bool has_result = false;
static unsigned long last_infer_ms = 0;
static const unsigned long INFER_INTERVAL_MS = 2000;

static camera_config_t camera_config = {
    .pin_pwdn = PWDN_GPIO_NUM,
    .pin_reset = RESET_GPIO_NUM,
    .pin_xclk = XCLK_GPIO_NUM,
    .pin_sscb_sda = SIOD_GPIO_NUM,
    .pin_sscb_scl = SIOC_GPIO_NUM,
    .pin_d7 = Y9_GPIO_NUM,
    .pin_d6 = Y8_GPIO_NUM,
    .pin_d5 = Y7_GPIO_NUM,
    .pin_d4 = Y6_GPIO_NUM,
    .pin_d3 = Y5_GPIO_NUM,
    .pin_d2 = Y4_GPIO_NUM,
    .pin_d1 = Y3_GPIO_NUM,
    .pin_d0 = Y2_GPIO_NUM,
    .pin_vsync = VSYNC_GPIO_NUM,
    .pin_href = HREF_GPIO_NUM,
    .pin_pclk = PCLK_GPIO_NUM,
    .xclk_freq_hz = 10000000,
    .ledc_timer = LEDC_TIMER_0,
    .ledc_channel = LEDC_CHANNEL_0,
    .pixel_format = PIXFORMAT_JPEG,
    .frame_size = FRAMESIZE_QVGA,
    .jpeg_quality = 12,
    .fb_count = 2,
    .fb_location = CAMERA_FB_IN_PSRAM,
    .grab_mode = CAMERA_GRAB_WHEN_EMPTY,
};

static int ei_camera_get_data(size_t offset, size_t length, float *out_ptr) {
    size_t pixel_ix = offset * 3;
    size_t pixels_left = length;
    size_t out_ptr_ix = 0;
    while (pixels_left != 0) {
        out_ptr[out_ptr_ix] = (snap_buf[pixel_ix + 2] << 16) + (snap_buf[pixel_ix + 1] << 8) + snap_buf[pixel_ix];
        out_ptr_ix++;
        pixel_ix += 3;
        pixels_left--;
    }
    return 0;
}

bool ei_camera_capture(uint32_t img_width, uint32_t img_height, uint8_t *out_buf) {
    if (!is_camera_init) return false;
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) return false;
    bool converted = fmt2rgb888(fb->buf, fb->len, PIXFORMAT_JPEG, out_buf);
    esp_camera_fb_return(fb);
    if (!converted) return false;
    if (img_width != EI_CAMERA_RAW_FRAME_BUFFER_COLS || img_height != EI_CAMERA_RAW_FRAME_BUFFER_ROWS) {
        ei::image::processing::crop_and_interpolate_rgb888(
            out_buf,
            EI_CAMERA_RAW_FRAME_BUFFER_COLS,
            EI_CAMERA_RAW_FRAME_BUFFER_ROWS,
            out_buf,
            img_width,
            img_height
        );
    }
    return true;
}

void run_inference() {
    size_t buf_size = EI_CAMERA_RAW_FRAME_BUFFER_COLS * EI_CAMERA_RAW_FRAME_BUFFER_ROWS * 3;
    snap_buf = (uint8_t *)heap_caps_malloc(buf_size, MALLOC_CAP_SPIRAM);
    if (!snap_buf) snap_buf = (uint8_t *)malloc(buf_size);
    if (!snap_buf) return;

    if (!ei_camera_capture(EI_CLASSIFIER_INPUT_WIDTH, EI_CLASSIFIER_INPUT_HEIGHT, snap_buf)) {
        free(snap_buf);
        return;
    }

    ei::signal_t signal;
    signal.total_length = EI_CLASSIFIER_INPUT_WIDTH * EI_CLASSIFIER_INPUT_HEIGHT;
    signal.get_data = &ei_camera_get_data;

    ei_impulse_result_t result = {0};
    EI_IMPULSE_ERROR err = run_classifier(&signal, &result, debug_nn);
    if (err == EI_IMPULSE_OK) {
        memcpy(&last_result, &result, sizeof(ei_impulse_result_t));
        has_result = true;
        Serial.printf("Inference: DSP=%dms Class=%dms |", result.timing.dsp, result.timing.classification);
        for (uint16_t i = 0; i < EI_CLASSIFIER_LABEL_COUNT; i++) {
            Serial.printf(" %s=%.3f", ei_classifier_inferencing_categories[i], result.classification[i].value);
        }
        Serial.println();
    } else {
        Serial.printf("Inference error: %d\n", err);
    }

    free(snap_buf);
}

void handleRoot() {
    String html = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>XIAO INFER</title>
<style>
body{background:#111;color:#fff;font-family:sans-serif;text-align:center;padding:16px;margin:0}
h1{font-size:18px;margin:0 0 4px}
#stream{max-width:100%;border-radius:6px;border:1px solid #333;margin-bottom:8px}
#result{background:#1a1a2e;border-radius:8px;padding:12px;margin:8px auto;max-width:340px;font-size:14px;text-align:left}
#result div{margin:4px 0}
.label{color:#888}
.bar-bg{background:#333;height:16px;border-radius:8px;overflow:hidden;margin:2px 0}
.bar-fill{height:100%;border-radius:8px;transition:width 0.5s}
.bar-high{background:#4CAF50}
.bar-med{background:#FF9800}
.bar-low{background:#f44336}
</style>
</head>
<body>
<h1>XIAO ESP32S3 Sense</h1>
<img id="stream" src="/cam">
<div id="result">Loading...</div>
<script>
setInterval(()=>{document.getElementById('stream').src='/cam?'+Date.now()},200);
setInterval(()=>{
  fetch('/infer').then(r=>r.json()).then(d=>{
    const r=document.getElementById('result');
    if(d.error){r.innerHTML=d.error;return;}
    let h='';
    d.predictions.forEach(p=>{
      const pct=(p.value*100).toFixed(1);
      const cls=pct>50?'bar-high':pct>20?'bar-med':'bar-low';
      h+='<div><span class="label">'+p.label+'</span> <b>'+pct+'%</b></div>';
      h+='<div class="bar-bg"><div class="bar-fill '+cls+'" style="width:'+pct+'%"></div></div>';
    });
    h+='<div style="margin-top:8px;color:#666;font-size:11px">'+d.timing+'</div>';
    r.innerHTML=h;
  }).catch(()=>{});
},1000);
</script>
</body>
</html>
)rawliteral";
    server.send(200, "text/html", html);
}

void handleCam() {
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) { server.send(500, "text/plain", "err"); return; }
    server.send_P(200, "image/jpeg", (const char *)fb->buf, fb->len);
    esp_camera_fb_return(fb);
}

void handleInfer() {
    if (!has_result) {
        server.send(200, "application/json", "{\"error\":\"wait\"}");
        return;
    }
    String json = "{\"predictions\":[";
    for (uint16_t i = 0; i < EI_CLASSIFIER_LABEL_COUNT; i++) {
        if (i > 0) json += ",";
        json += "{\"label\":\"";
        json += ei_classifier_inferencing_categories[i];
        json += "\",\"value\":";
        json += String(last_result.classification[i].value, 5);
        json += "}";
    }
    json += "],";
    json += "\"timing\":\"DSP:" + String(last_result.timing.dsp) + "ms Class:" + String(last_result.timing.classification) + "ms\"";
    json += "}";
    server.send(200, "application/json", json);
}

void setup() {
    Serial.begin(115200);

    camera_config.pin_d0 = Y2_GPIO_NUM;
    camera_config.pin_d1 = Y3_GPIO_NUM;
    camera_config.pin_d2 = Y4_GPIO_NUM;
    camera_config.pin_d3 = Y5_GPIO_NUM;
    camera_config.pin_d4 = Y6_GPIO_NUM;
    camera_config.pin_d5 = Y7_GPIO_NUM;
    camera_config.pin_d6 = Y8_GPIO_NUM;
    camera_config.pin_d7 = Y9_GPIO_NUM;
    camera_config.pin_xclk = XCLK_GPIO_NUM;
    camera_config.pin_pclk = PCLK_GPIO_NUM;
    camera_config.pin_vsync = VSYNC_GPIO_NUM;
    camera_config.pin_href = HREF_GPIO_NUM;
    camera_config.pin_sccb_sda = SIOD_GPIO_NUM;
    camera_config.pin_sccb_scl = SIOC_GPIO_NUM;
    camera_config.pin_pwdn = PWDN_GPIO_NUM;
    camera_config.pin_reset = RESET_GPIO_NUM;

    esp_err_t err = esp_camera_init(&camera_config);
    if (err != ESP_OK) {
        Serial.printf("Camera init failed: 0x%x\n", err);
        return;
    }
    is_camera_init = true;
    Serial.println("Camera OK");

    sensor_t *s = esp_camera_sensor_get();
    s->set_framesize(s, FRAMESIZE_QVGA);

    Serial.printf("Free RAM: %u  Free PSRAM: %u\n",
        heap_caps_get_free_size(MALLOC_CAP_DEFAULT),
        heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    WiFi.softAP("hyeonji", "12345678");
    Serial.print("AP: hyeonji IP: ");
    Serial.println(WiFi.softAPIP());

    if (MDNS.begin("xiao")) {
        MDNS.addService("http", "tcp", 80);
    }

    server.on("/", handleRoot);
    server.on("/cam", handleCam);
    server.on("/infer", handleInfer);
    server.begin();
}

void loop() {
    server.handleClient();
    unsigned long now = millis();
    if (has_result == false || now - last_infer_ms >= INFER_INTERVAL_MS) {
        run_inference();
        last_infer_ms = now;
    }
}

#if !defined(EI_CLASSIFIER_SENSOR) || EI_CLASSIFIER_SENSOR != EI_CLASSIFIER_SENSOR_CAMERA
#error "Invalid model for current sensor"
#endif
