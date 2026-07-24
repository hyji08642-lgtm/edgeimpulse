#include <Adafruit_BNO055.h>
#include <Adafruit_Sensor.h>

#define BNO_ADDR 0x29
Adafruit_BNO055 bno = Adafruit_BNO055(55, BNO_ADDR);

void setup() {
  Serial.begin(115200);
  delay(3000);

  Wire.begin(5, 6);
  if (!bno.begin()) {
    Serial.println("ERR:BNO055_FAIL");
    while (1) delay(1000);
  }
  delay(100);
  bno.setExtCrystalUse(true);

  Serial.println("OK");
}

void loop() {
  sensors_event_t a, g;
  bno.getEvent(&a, Adafruit_BNO055::VECTOR_ACCELEROMETER);
  bno.getEvent(&g, Adafruit_BNO055::VECTOR_GYROSCOPE);

  Serial.print(a.acceleration.x, 3);
  Serial.print(',');
  Serial.print(a.acceleration.y, 3);
  Serial.print(',');
  Serial.print(a.acceleration.z, 3);
  Serial.print(',');
  Serial.print(g.gyro.x, 3);
  Serial.print(',');
  Serial.print(g.gyro.y, 3);
  Serial.print(',');
  Serial.println(g.gyro.z, 3);
}
