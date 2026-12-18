#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "esp_camera.h"
#include "esp_http_server.h"
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ================== PINS ==================
#define OLED_SDA  41
#define OLED_SCL  42
#define OLED_ADDR 0x3C
#define PIR_PIN   14
#define TRIG_PIN  21
#define ECHO_PIN  47      // through 1k/2k voltage divider!

// Camera pins: Freenove ESP32-S3 WROOM CAM / ESP32-S3-EYE layout
#define PWDN_GPIO_NUM  -1
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM  15
#define SIOD_GPIO_NUM   4
#define SIOC_GPIO_NUM   5
#define Y2_GPIO_NUM    11
#define Y3_GPIO_NUM     9
#define Y4_GPIO_NUM     8
#define Y5_GPIO_NUM    10
#define Y6_GPIO_NUM    12
#define Y7_GPIO_NUM    18
#define Y8_GPIO_NUM    17
#define Y9_GPIO_NUM    16
#define VSYNC_GPIO_NUM  6
#define HREF_GPIO_NUM   7
#define PCLK_GPIO_NUM  13

// ================== WIFI / ESP-NOW ==================
#define AP_SSID "ESP2-CAM"
#define AP_PASS "change-me-123"       // min 8 characters; set your own before flashing
#define ESPNOW_CHANNEL 1              // must match ESP1
#define HEALTH_MAGIC 0x48454C54
#define ROOM_MAGIC   0x524F4F4D
uint8_t broadcastAddr[] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

// Same packet layouts as ESP1
typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint8_t  state;        // 0 wait, 1 measuring, 2 finger lost, 3 result
  uint8_t  secondsLeft;
  uint8_t  finger;
  uint8_t  resultOk;
  uint8_t  healthy;
  int16_t  hr;
  int16_t  spo2;
  uint8_t  activity;
  float    speedKmh;
  uint32_t steps;
} HealthPacket;

typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint8_t  motion;
  float    distanceCm;
  uint32_t motionCount;
  uint32_t secSinceMotion;
  uint8_t  camOk;
  uint8_t  viewers;
} RoomPacket;

HealthPacket esp1;
volatile unsigned long lastHealthRx = 0;
bool healthLink() { return lastHealthRx && millis() - lastHealthRx < 3000; }

const int HR_LOW = 60, HR_HIGH = 100, SPO2_LOW = 95;
const char *actShort[] = { "Still", "Moving", "Walking", "Running" };
const char *stateName[] = { "Waiting", "Measuring", "Finger lost", "Result" };

// ================== OLED ==================
#define SCREEN_W 128
#define SCREEN_H 64
Adafruit_SSD1306 display(SCREEN_W, SCREEN_H, &Wire, -1, 400000UL, 400000UL);
enum Mood { MOOD_HAPPY, MOOD_SAD, MOOD_NEUTRAL };

// ================== SENSOR DATA ==================
bool pirState = false;
unsigned long motionCount = 0, lastMotionMs = 0;
float distanceCm = -1;
int missCount = 0;
bool camOk = false;
volatile int viewers = 0;

unsigned long lastUltra = 0, lastSend = 0, lastFrame = 0, lastSerial = 0;

// =====================================================
//                     CAMERA + WEB
// =====================================================
#define PART_BOUNDARY "123456789000000000000987654321"
static const char *STREAM_TYPE = "multipart/x-mixed-replace;boundary=" PART_BOUNDARY;
static const char *STREAM_BOUNDARY = "\r\n--" PART_BOUNDARY "\r\n";
static const char *STREAM_PART = "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

static const char INDEX_HTML[] = R"rawliteral(
<!DOCTYPE html><html><head><meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP2 Cam</title>
<style>body{font-family:sans-serif;text-align:center;background:#111;color:#eee}
img{width:100%;max-width:640px;border-radius:10px}</style></head>
<body><h2>ESP2 Live Camera</h2><img id="s">
<script>document.getElementById('s').src='http://'+location.hostname+':81/stream';</script>
</body></html>)rawliteral";

esp_err_t indexHandler(httpd_req_t *req) {
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

esp_err_t streamHandler(httpd_req_t *req) {
  char part[64];
  esp_err_t res = httpd_resp_set_type(req, STREAM_TYPE);
  if (res != ESP_OK) return res;
  viewers++;
  while (true) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) { res = ESP_FAIL; break; }
    size_t hlen = snprintf(part, sizeof(part), STREAM_PART, fb->len);
    res = httpd_resp_send_chunk(req, STREAM_BOUNDARY, strlen(STREAM_BOUNDARY));
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, part, hlen);
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, (const char *)fb->buf, fb->len);
    esp_camera_fb_return(fb);
    if (res != ESP_OK) break;          // viewer closed the page
  }
  viewers--;
  return res;
}

void startWebServers() {
  httpd_handle_t webServer = NULL, streamServer = NULL;
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();

  cfg.server_port = 80;
  httpd_uri_t indexUri = { .uri = "/", .method = HTTP_GET, .handler = indexHandler, .user_ctx = NULL };
  if (httpd_start(&webServer, &cfg) == ESP_OK) httpd_register_uri_handler(webServer, &indexUri);

  cfg.server_port = 81;
  cfg.ctrl_port += 1;
  httpd_uri_t streamUri = { .uri = "/stream", .method = HTTP_GET, .handler = streamHandler, .user_ctx = NULL };
  if (httpd_start(&streamServer, &cfg) == ESP_OK) httpd_register_uri_handler(streamServer, &streamUri);
}

bool initCamera() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer   = LEDC_TIMER_0;
  c.pin_d0 = Y2_GPIO_NUM;  c.pin_d1 = Y3_GPIO_NUM;  c.pin_d2 = Y4_GPIO_NUM;  c.pin_d3 = Y5_GPIO_NUM;
  c.pin_d4 = Y6_GPIO_NUM;  c.pin_d5 = Y7_GPIO_NUM;  c.pin_d6 = Y8_GPIO_NUM;  c.pin_d7 = Y9_GPIO_NUM;
  c.pin_xclk = XCLK_GPIO_NUM;  c.pin_pclk = PCLK_GPIO_NUM;
  c.pin_vsync = VSYNC_GPIO_NUM; c.pin_href = HREF_GPIO_NUM;
  c.pin_sccb_sda = SIOD_GPIO_NUM; c.pin_sccb_scl = SIOC_GPIO_NUM;
  c.pin_pwdn = PWDN_GPIO_NUM;  c.pin_reset = RESET_GPIO_NUM;
  c.xclk_freq_hz = 20000000;
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size   = FRAMESIZE_QVGA;      // 320x240 - smooth over the hotspot
  c.jpeg_quality = 12;
  c.fb_count     = 2;
  c.fb_location  = CAMERA_FB_IN_PSRAM;
  c.grab_mode    = CAMERA_GRAB_LATEST;
  if (!psramFound()) {
    Serial.println("No PSRAM! Set Tools -> PSRAM -> OPI PSRAM");
    c.fb_count = 1;
    c.fb_location = CAMERA_FB_IN_DRAM;
    c.frame_size = FRAMESIZE_QQVGA;
  }
  esp_err_t err = esp_camera_init(&c);
  if (err != ESP_OK) {
    Serial.printf("Camera init failed: 0x%x\n", err);
    return false;
  }
  return true;
}

// =====================================================
//                      ESP-NOW
// =====================================================
#if ESP_ARDUINO_VERSION_MAJOR >= 3
void onDataRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
#else
void onDataRecv(const uint8_t *mac, const uint8_t *data, int len) {
#endif
  if (len != sizeof(HealthPacket)) return;
  HealthPacket tmp;
  memcpy(&tmp, data, sizeof(tmp));
  if (tmp.magic != HEALTH_MAGIC) return;
  esp1 = tmp;
  lastHealthRx = millis();
}

void setupWifiAndEspNow() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID, AP_PASS, ESPNOW_CHANNEL);
  Serial.print("Hotspot: "); Serial.print(AP_SSID);
  Serial.print("  ->  open http://"); Serial.println(WiFi.softAPIP());

  if (esp_now_init() != ESP_OK) { Serial.println("ESP-NOW init failed!"); return; }
  esp_now_register_recv_cb(onDataRecv);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, broadcastAddr, 6);
  peer.channel = ESPNOW_CHANNEL;
  peer.ifidx = WIFI_IF_AP;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
}

void sendRoom() {
  RoomPacket p;
  p.magic = ROOM_MAGIC;
  p.motion = pirState;
  p.distanceCm = distanceCm;
  p.motionCount = motionCount;
  p.secSinceMotion = motionCount == 0 ? 0xFFFFFFFF : (millis() - lastMotionMs) / 1000;
  p.camOk = camOk;
  p.viewers = viewers < 0 ? 0 : viewers;
  esp_now_send(broadcastAddr, (uint8_t *)&p, sizeof(p));
}

// =====================================================
//                      SENSORS
// =====================================================
float readDistanceCm() {
  digitalWrite(TRIG_PIN, LOW);  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH); delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  unsigned long dur = pulseIn(ECHO_PIN, HIGH, 30000);   // ~5 m timeout
  if (dur == 0) return -1;
  float cm = dur * 0.0343 / 2.0;
  if (cm < 2 || cm > 400) return -1;
  return cm;
}

void updateDistance() {
  float cm = readDistanceCm();
  if (cm < 0) {
    if (++missCount >= 3) distanceCm = -1;
  } else {
    missCount = 0;
    distanceCm = (distanceCm < 0) ? cm : 0.6 * distanceCm + 0.4 * cm;
  }
}

void updatePir(unsigned long now) {
  bool p = digitalRead(PIR_PIN);
  if (p && !pirState) {
    motionCount++;
    Serial.println(">>> PIR: motion detected!");
  }
  if (p) lastMotionMs = now;
  pirState = p;
}

// =====================================================
//                      DRAWING
// =====================================================
void printCentered(const String &txt, int y, uint8_t size) {
  int16_t x1, y1; uint16_t w, h;
  display.setTextSize(size);
  display.getTextBounds(txt, 0, y, &x1, &y1, &w, &h);
  display.setCursor((SCREEN_W - w) / 2, y);
  display.print(txt);
}

void drawHeart(int cx, int cy, int r, uint16_t color) {
  display.fillCircle(cx - r, cy, r, color);
  display.fillCircle(cx + r, cy, r, color);
  display.fillTriangle(cx - 2 * r, cy + r / 3, cx + 2 * r, cy + r / 3,
                       cx, cy + 2 * r + r / 2, color);
}

void drawFace(int cx, int cy, int r, uint8_t mood, bool blink) {
  int eyeY = cy + r / 3, eyeDX = (r * 4) / 5, eyeR = max(1, r / 4);
  for (int s = -1; s <= 1; s += 2) {
    int ex = cx + s * eyeDX;
    if (blink) display.drawFastHLine(ex - eyeR, eyeY, eyeR * 2 + 1, SSD1306_BLACK);
    else       display.fillCircle(ex, eyeY, eyeR, SSD1306_BLACK);
  }
  int mouthY = cy + r + r / 4, mw = max(2, r / 2), depth = max(1, r / 3);
  for (int x = -mw; x <= mw; x++) {
    int curve = (depth * (mw * mw - x * x)) / (mw * mw);
    int y;
    if (mood == MOOD_HAPPY)    y = mouthY + curve;
    else if (mood == MOOD_SAD) y = mouthY + depth - curve;
    else                       y = mouthY + depth / 2;
    display.drawPixel(cx + x, y, SSD1306_BLACK);
  }
}

String healthStatus() {
  if (!esp1.resultOk)        return "No clear read";
  if (esp1.spo2 < SPO2_LOW)  return "Low oxygen :(";
  if (esp1.hr > HR_HIGH)     return "HR high :(";
  if (esp1.hr < HR_LOW)      return "HR low :(";
  return "Healthy :)";
}

String activityLine() {
  uint8_t a = esp1.activity < 4 ? esp1.activity : 0;
  if (a >= 2) return String(actShort[a]) + " " + String(esp1.speedKmh, 1) + "km/h";
  return String(actShort[a]) + " st:" + String((unsigned long)esp1.steps);
}

void drawScreen(unsigned long now) {
  display.clearDisplay();
  display.setTextSize(1);

  // ---------- TOP: my room data ----------
  if (pirState) {
    bool inv = (now / 300) % 2;
    if (inv) { display.fillRect(0, 0, 128, 10, SSD1306_WHITE); display.setTextColor(SSD1306_BLACK); }
    printCentered("! MOTION DETECTED !", 1, 1);
    display.setTextColor(SSD1306_WHITE);
  } else {
    display.setCursor(0, 1);
    display.printf("ROOM PIR:clear x%lu", motionCount);
  }

  display.setTextSize(1);
  display.setCursor(0, 12);
  if (distanceCm < 0) display.print("Dist: --");
  else                display.printf("Dist:%3dcm", (int)distanceCm);
  display.setCursor(80, 12);
  display.print(!camOk ? "Cam:ERR" : (viewers > 0 ? "Cam:LIVE" : "Cam:OK"));

  // proximity bar (fuller = closer, 0-200 cm)
  display.drawRect(0, 21, 128, 5, SSD1306_WHITE);
  if (distanceCm >= 0) {
    float close = constrain(1.0 - distanceCm / 200.0, 0.0, 1.0);
    int w = (int)(124 * close);
    if (w > 0) display.fillRect(2, 22, w, 3, SSD1306_WHITE);
  }
  display.drawFastHLine(0, 28, 128, SSD1306_WHITE);

  // ---------- BOTTOM: ESP1 health data ----------
  int hcx = 12, hcy = 37;
  if (!healthLink()) {
    drawHeart(hcx, hcy, 5, SSD1306_WHITE);
    drawFace(hcx, hcy, 5, MOOD_NEUTRAL, false);
    display.setCursor(28, 33); display.print("ESP1 health");
    display.setCursor(28, 45); display.print("no signal...");
    display.display();
    return;
  }

  Mood mood = MOOD_HAPPY;
  int hop = 0, r = 5;
  if (esp1.state == 3) mood = esp1.resultOk ? (esp1.healthy ? MOOD_HAPPY : MOOD_SAD) : MOOD_NEUTRAL;
  if (esp1.state == 2) mood = MOOD_SAD;
  if (esp1.state == 1) {                         // dancing while measuring
    hop = (int)(fabs(sin(now / 1000.0 * PI * 2.4)) * 2);
    r = (now % 800) < 120 ? 6 : 5;
  }
  drawHeart(hcx, hcy - hop, r, SSD1306_WHITE);
  drawFace(hcx, hcy - hop, r, mood, (now % 3000) < 150);

  display.setTextSize(1);
  display.setCursor(28, 31);
  switch (esp1.state) {
    case 0:
      display.print("Waiting finger");
      display.setCursor(28, 42);
      if (esp1.resultOk) display.printf("Last:%dbpm %d%%", esp1.hr, esp1.spo2);
      else               display.print("No result yet");
      break;
    case 1: {
      display.printf("Measuring %2ds", esp1.secondsLeft);
      int pw = (int)(96 * (30 - esp1.secondsLeft) / 30.0);
      display.drawRect(28, 42, 98, 7, SSD1306_WHITE);
      if (pw > 0) display.fillRect(29, 44, pw, 3, SSD1306_WHITE);
      break;
    }
    case 2:
      display.print("Finger removed!");
      display.setCursor(28, 42); display.print("Retrying...");
      break;
    case 3:
      if (esp1.resultOk) display.printf("HR:%d SpO2:%d%%", esp1.hr, esp1.spo2);
      else               display.print("HR:-- SpO2:--");
      display.setCursor(28, 42); display.print(healthStatus());
      break;
  }
  display.setCursor(28, 54);
  display.print(activityLine());

  display.display();
}

// =====================================================
//                      SERIAL
// =====================================================
void printStatus() {
  Serial.print("[ESP2 ROOM] PIR: ");
  Serial.print(pirState ? "MOTION" : "clear ");
  Serial.print("  Dist: ");
  if (distanceCm < 0) Serial.print("--"); else Serial.print(distanceCm, 1);
  Serial.printf(" cm  Motions: %lu  Cam: %s  Viewers: %d\n",
                motionCount, camOk ? "OK" : "ERR", viewers);

  if (!healthLink()) { Serial.println("    [ESP1 HEALTH] no signal"); return; }
  Serial.printf("    [ESP1 HEALTH] State: %-11s Finger: %s",
                stateName[esp1.state < 4 ? esp1.state : 0], esp1.finger ? "yes" : "no ");
  if (esp1.state == 1) Serial.printf("  Time left: %ds", esp1.secondsLeft);
  if (esp1.resultOk)   Serial.printf("  HR: %d bpm  SpO2: %d %%  (%s)",
                                     esp1.hr, esp1.spo2, healthStatus().c_str());
  Serial.printf("  | %s  speed: %.1f km/h  steps: %lu\n",
                actShort[esp1.activity < 4 ? esp1.activity : 0],
                esp1.speedKmh, (unsigned long)esp1.steps);
}

// =====================================================
//                    SETUP & LOOP
// =====================================================
void setup() {
  Serial.begin(115200);
  delay(1000);

  pinMode(PIR_PIN, INPUT);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  Wire.begin(OLED_SDA, OLED_SCL);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("OLED not found (try 0x3D)");
  }
  display.setTextColor(SSD1306_WHITE);
  display.clearDisplay();
  printCentered("Hello!", 12, 2);
  printCentered("Starting camera...", 40, 1);
  display.display();

  camOk = initCamera();
  setupWifiAndEspNow();
  if (camOk) startWebServers();

  Serial.println("ESP2 ready.");
}

void loop() {
  unsigned long now = millis();

  updatePir(now);

  if (now - lastUltra >= 100) { lastUltra = now; updateDistance(); }
  if (now - lastSend  >= 500) { lastSend  = now; sendRoom(); }
  if (now - lastFrame >= 100) { lastFrame = now; drawScreen(now); }
  if (now - lastSerial >= 1000) { lastSerial = now; printStatus(); }
}