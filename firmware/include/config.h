#pragma once
#include <cstring>
#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Copy include/secrets.h.example to include/secrets.h and fill it in"
#endif

#ifndef DEVICE_ID
#define DEVICE_ID "X0"
#endif

// BLE: anchors advertise as "SE-<id>"; tags only accept names with this prefix.
#define ANCHOR_NAME_PREFIX "SE-"
// Tag reporting window. Shorter = faster updates, noisier RSSI.
#define TAG_WINDOW_MS 1000
#define MAN_DOWN_MS 60000
#define PIN_SOS_BUTTON 9      // ESP32-C3 BOOT button doubles as SOS for testing
#define PIN_BUZZER 3
#define PIN_DHT 4
