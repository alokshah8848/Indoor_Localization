// Shared Wi-Fi + MQTT helpers for all Arduino device roles.
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "config.h"

namespace se {

inline WiFiClient wifiClient;
inline PubSubClient mqtt(wifiClient);
inline String kind;                         // anchor | tag | decoy | wids
inline uint32_t lastStatus = 0;

inline String topic(const char* leaf) { return "secureedge/" + kind + "/" + DEVICE_ID + "/" + leaf; }

inline void connectWifi() {
  if (WiFi.status() == WL_CONNECTED) return;
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("[wifi] connecting to %s", WIFI_SSID);
  for (int i = 0; i < 60 && WiFi.status() != WL_CONNECTED; i++) { delay(250); Serial.print('.'); }
  Serial.printf("\n[wifi] %s ip=%s\n", WiFi.status() == WL_CONNECTED ? "ok" : "FAILED",
                WiFi.localIP().toString().c_str());
}

inline void connectMqtt() {
  if (mqtt.connected()) return;
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(1024);
  String lwt = topic("status");
  if (mqtt.connect(DEVICE_ID, DEVICE_ID, MQTT_PASS_FOR(DEVICE_ID), lwt.c_str(), 1, true, "{\"online\":false}")) {
    Serial.println("[mqtt] connected");
  } else {
    Serial.printf("[mqtt] failed rc=%d\n", mqtt.state());
    delay(1000);
  }
}

inline void begin(const char* k) {
  kind = k;
  connectWifi();
  connectMqtt();
}

inline void publishJson(const char* leaf, JsonDocument& doc, bool retain = false) {
  String out;
  serializeJson(doc, out);
  mqtt.publish(topic(leaf).c_str(), out.c_str(), retain);
}

// Call every loop(): keeps links alive and sends a heartbeat every 10 s.
inline void loop() {
  connectWifi();
  connectMqtt();
  mqtt.loop();
  if (millis() - lastStatus > 10000) {
    lastStatus = millis();
    JsonDocument d;
    d["online"] = true;
    d["ip"] = WiFi.localIP().toString();
    d["rssi"] = WiFi.RSSI();
    d["uptime"] = millis() / 1000;
    d["heap"] = ESP.getFreeHeap();
    publishJson("status", d, true);
  }
}

}  // namespace se
