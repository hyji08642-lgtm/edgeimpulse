#include <test_inferencing.h>
#include <Adafruit_BNO055.h>
#include <Adafruit_Sensor.h>
#include <Wire.h>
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
static bool collecting = false;

int raw_feature_get_data(size_t offset, size_t length, float *out_ptr) {
  memcpy(out_ptr, ei_buffer + offset, length * sizeof(float));
  return 0;
}

void setup() {
  Serial.begin(115200);
  while (!Serial) delay(10);
  Serial.println("IMU Gesture Inference");

  Wire.begin(5, 6);
  if (!bno.begin()) { Serial.println("BNO055 ERR"); while(1); }
  delay(100);
  bno.setExtCrystalUse(true);
  Serial.println("BNO055 OK");
  Serial.println("Send any char to start collecting (2s)...");
}

void loop() {
  if (Serial.available()) {
    Serial.read();
    collecting = true;
    ei_buf_idx = 0;
    Serial.println("GO!");
  }

  if (!collecting) return;

  static unsigned long lastRead = 0;
  unsigned long now = millis();

  if (now - lastRead >= EI_CLASSIFIER_INTERVAL_MS) {
    lastRead = now;

    sensors_event_t a, g;
    bno.getEvent(&a, Adafruit_BNO055::VECTOR_ACCELEROMETER);
    bno.getEvent(&g, Adafruit_BNO055::VECTOR_GYROSCOPE);

    int idx = ei_buf_idx * EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME;
    ei_buffer[idx]   = a.acceleration.x;
    ei_buffer[idx+1] = a.acceleration.y;
    ei_buffer[idx+2] = a.acceleration.z;
    ei_buffer[idx+3] = g.gyro.x;
    ei_buffer[idx+4] = g.gyro.y;
    ei_buffer[idx+5] = g.gyro.z;
    ei_buf_idx++;

    if (ei_buf_idx >= EI_CLASSIFIER_RAW_SAMPLE_COUNT) {
      collecting = false;

      signal_t signal;
      signal.total_length = EI_CLASSIFIER_RAW_SAMPLE_COUNT * EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME;
      signal.get_data = &raw_feature_get_data;

      ei_impulse_result_t result = {0};
      EI_IMPULSE_ERROR res = run_classifier(&signal, &result, false);

      if (res != EI_IMPULSE_OK) {
        Serial.printf("ERR: %d\n", res);
        Serial.println("Send any char to retry...");
        return;
      }

      float maxVal = 0;
      int maxIdx = 0;
      for (int i = 0; i < EI_CLASSIFIER_LABEL_COUNT; i++) {
        Serial.printf("%s: %.3f  ", ei_classifier_inferencing_categories[i], result.classification[i].value);
        if (result.classification[i].value > maxVal) {
          maxVal = result.classification[i].value;
          maxIdx = i;
        }
      }
      Serial.printf("=> %s (%.1f%%)\n", ei_classifier_inferencing_categories[maxIdx], maxVal * 100);
      Serial.printf("DSP %dms, Infer %dms\n", result.timing.dsp, result.timing.classification);
      Serial.println("Send any char to retry...");
    }
  }
}
