// WIDS: wireless intrusion sensor. Stays associated to the IoT AP (for MQTT) and
// sniffs management frames on that channel in promiscuous mode:
//  * deauth/disassoc flood   -> {"type":"deauth_flood","count":N,"window_s":10}
//  * evil twin (our SSID from an unknown BSSID) -> {"type":"rogue_ap","ssid":..,"bssid":..}
// Suricata cannot see 802.11 management frames, so this covers a blind spot.
#include "esp_wifi.h"
#include "se_net.h"

static volatile uint32_t deauths = 0;
static uint8_t knownBssid[6];
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t rogue[6];
static volatile bool rogueSeen = false;

static void IRAM_ATTR sniff(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT) return;
  auto* p = (wifi_promiscuous_pkt_t*)buf;
  const uint8_t* f = p->payload;
  uint8_t subtype = f[0] & 0xF0;
  if (subtype == 0xC0 || subtype == 0xA0) { deauths = deauths + 1; return; }   // deauth / disassoc
  if (subtype != 0x80) return;                                                 // beacon
  const uint8_t* bssid = f + 16;
  const uint8_t* ie = f + 36;                                                  // 24 hdr + 12 fixed
  if (ie[0] != 0 || ie[1] != strlen(WIFI_SSID)) return;
  if (memcmp(ie + 2, WIFI_SSID, ie[1]) != 0) return;
  if (memcmp(bssid, knownBssid, 6) == 0) return;
  portENTER_CRITICAL_ISR(&mux);
  memcpy(rogue, bssid, 6);
  rogueSeen = true;
  portEXIT_CRITICAL_ISR(&mux);
}

void setup() {
  Serial.begin(115200);
  se::begin("wids");
  memcpy(knownBssid, WiFi.BSSID(), 6);
  wifi_promiscuous_filter_t filt = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT};
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&sniff);
  esp_wifi_set_promiscuous(true);
  Serial.printf("[wids] watching channel %d, AP %s\n", WiFi.channel(), WiFi.BSSIDstr().c_str());
}

void loop() {
  se::loop();
  static uint32_t win = 0;
  if (millis() - win >= 10000) {
    win = millis();
    uint32_t n = deauths;
    deauths = 0;
    if (n >= 20) {
      JsonDocument d;
      d["type"] = "deauth_flood"; d["count"] = n; d["window_s"] = 10;
      se::publishJson("event", d);
    }
  }
  if (rogueSeen) {
    char mac[18];
    portENTER_CRITICAL(&mux);
    snprintf(mac, sizeof mac, "%02x:%02x:%02x:%02x:%02x:%02x", rogue[0], rogue[1], rogue[2], rogue[3], rogue[4], rogue[5]);
    rogueSeen = false;
    portEXIT_CRITICAL(&mux);
    JsonDocument d;
    d["type"] = "rogue_ap"; d["ssid"] = WIFI_SSID; d["bssid"] = mac;
    se::publishJson("event", d);
    delay(5000);                                     // rate-limit
  }
}
