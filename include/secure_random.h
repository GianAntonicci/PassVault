#ifndef SECURE_RANDOM_H
#define SECURE_RANDOM_H

#include <WiFi.h>
#include <esp_random.h>
#include <bootloader_random.h>

// esp_random() is only a true RNG while the RF subsystem runs. With the radio off, the SAR ADC noise
// source is enabled around the read instead. bootloader_random_enable() conflicts with WiFi/RF and the
// ADC, so it must never be enabled while WiFi is active; the mode check below guarantees that.
void secureRandom(void* buf, size_t len) {
  bool radioOff = WiFi.getMode() == WIFI_OFF;
  if (radioOff) bootloader_random_enable();
  esp_fill_random(buf, len);
  if (radioOff) bootloader_random_disable();
}

uint32_t secureRandomBelow(uint32_t bound) {
  uint32_t limit = UINT32_MAX - UINT32_MAX % bound;
  uint32_t value;
  do secureRandom(&value, sizeof(value)); while (value >= limit);
  return value % bound;
}

#endif
