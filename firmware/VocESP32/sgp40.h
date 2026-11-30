// Sensirion SGP40 VOC sensor, read straight over I2C (address 0x59).
// measureRaw() returns the raw signal (SRAW_VOC): higher = cleaner air.
// Per the datasheet, doubling the VOC concentration lowers it by about 870 ticks.
#pragma once
#include <Arduino.h>
#include <Wire.h>

namespace sgp40 {

static const uint8_t ADDR = 0x59;

static uint8_t crc8(const uint8_t *d, int n) {
  uint8_t crc = 0xFF;
  for (int i = 0; i < n; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
  }
  return crc;
}

static bool readWord(uint16_t &out) {
  if (Wire.requestFrom(ADDR, (uint8_t)3) != 3) return false;
  uint8_t b[3];
  for (int i = 0; i < 3; i++) b[i] = Wire.read();
  if (crc8(b, 2) != b[2]) return false;
  out = (uint16_t)(b[0] << 8) | b[1];
  return true;
}

// Is the sensor there and healthy? (built-in self test, takes ~320 ms)
static bool selfTest() {
  Wire.beginTransmission(ADDR);
  Wire.write(0x28);
  Wire.write(0x0E);
  if (Wire.endTransmission() != 0) return false;
  delay(330);
  uint16_t r;
  if (!readWord(r)) return false;
  return (r >> 8) == 0xD4;
}

// One measurement. rh = relative humidity %, t = temperature C used for compensation
// (no humidity sensor on this board, so the defaults 50 % / 25 C are used).
static bool measureRaw(uint16_t &sraw, float rh = 50.0f, float t = 25.0f) {
  uint16_t rhT = (uint16_t)constrain(rh * 65535.0f / 100.0f, 0.0f, 65535.0f);
  uint16_t tT = (uint16_t)constrain((t + 45.0f) * 65535.0f / 175.0f, 0.0f, 65535.0f);
  uint8_t cmd[8] = {0x26, 0x0F, (uint8_t)(rhT >> 8), (uint8_t)rhT, 0, (uint8_t)(tT >> 8), (uint8_t)tT, 0};
  cmd[4] = crc8(cmd + 2, 2);
  cmd[7] = crc8(cmd + 5, 2);
  Wire.beginTransmission(ADDR);
  Wire.write(cmd, 8);
  if (Wire.endTransmission() != 0) return false;
  delay(30);
  return readWord(sraw);
}

}  // namespace sgp40
