#include <Wire.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "MAX30105.h"
#include "spo2_algorithm.h"
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ================== PINS ==================
#define I2C_SDA 8
#define I2C_SCL 9
#define OLED_ADDR 0x3C

// ================== ESP-NOW ==================
#define ESPNOW_CHANNEL 1                 // must match ESP2
#define HEALTH_MAGIC 0x48454C54          // "HELT"
#define ROOM_MAGIC   0x524F4F4D          // "ROOM"
uint8_t broadcastAddr[] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

// Packet ESP1 -> ESP2 (must be identical in both sketches)
typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint8_t  state;        // 0 wait, 1 measuring, 2 finger lost, 3 result
  uint8_t  secondsLeft;
  uint8_t  finger;
  uint8_t  resultOk;
  uint8_t  healthy;
  int16_t  hr;
  int16_t  spo2;
  uint8_t  activity;     // 0 still, 1 light, 2 walking, 3 running
  float    speedKmh;
  uint32_t steps;
} HealthPacket;

// Packet ESP2 -> ESP1
typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint8_t  motion;         // PIR: 1 = motion now
  float    distanceCm;     // -1 = nothing in range
  uint32_t motionCount;
  uint32_t secSinceMotion; // 0xFFFFFFFF = never
  uint8_t  camOk;
  uint8_t  viewers;
} RoomPacket;

RoomPacket room;
volatile unsigned long lastRoomRx = 0;
bool roomLink() { return lastRoomRx && millis() - lastRoomRx < 3000; }

// ================== SETTINGS ==================
const uint32_t MEASURE_MS        = 30000;
const uint32_t WARMUP_MS         = 5000;
const int      MIN_GOOD_READINGS = 5;

const uint32_t FINGER_ON_IR   = 15000;
const uint32_t FINGER_OFF_IR  = 8000;
const uint32_t FINGER_LOST_MS = 3000;
const uint8_t  LED_BRIGHTNESS = 60;

const int HR_LOW = 60, HR_HIGH = 100, SPO2_LOW = 95;

const float STEP_THRESHOLD = 11.5;
const float WALK_STRIDE_M  = 0.70;
const float RUN_STRIDE_M   = 1.00;

// ================== OBJECTS ==================
#define SCREEN_W 128
#define SCREEN_H 64
Adafruit_SSD1306 display(SCREEN_W, SCREEN_H, &Wire, -1, 400000UL, 400000UL);
MAX30105 particleSensor;
Adafruit_MPU6050 mpu;

// ================== STATE ==================
enum State { ST_WAIT, ST_MEASURING, ST_FINGER_LOST, ST_RESULT };
State state = ST_WAIT;
unsigned long stateStart = 0;
enum Mood { MOOD_HAPPY, MOOD_SAD, MOOD_NEUTRAL };

// ================== PULSE DATA ==================
#define BUFFER_LEN 100
uint32_t irBuffer[BUFFER_LEN], redBuffer[BUFFER_LEN];
int bufIndex = 0;
int32_t spo2 = 0, heartRate = 0;
int8_t validSPO2 = 0, validHeartRate = 0;
bool fingerPresent = false, newCalc = false;
uint32_t lastIR = 0, lastRed = 0;
float irSmooth = 0;
unsigned long lastFingerSeen = 0;

// ================== RESULTS ==================
#define MAX_READINGS 40
float hrReadings[MAX_READINGS], spo2Readings[MAX_READINGS];
int hrCount = 0, spo2Count = 0;
unsigned long measureStart = 0;
int finalHR = 0, finalSpO2 = 0;
bool resultOk = false, healthy = false, fingerLiftedAfterResult = false;

// ================== MOTION ==================
enum Activity { ACT_STILL, ACT_LIGHT, ACT_WALKING, ACT_RUNNING };
const char *activityName[] = { "Still", "Light move", "Walking", "Running" };
Activity activity = ACT_STILL;
float accMag = 9.81, lpMag = 9.81, dynAccEma = 0, gyroEma = 0;
#define STEP_HIST 16
unsigned long stepTimes[STEP_HIST] = {0};
int stepHead = 0;
unsigned long totalSteps = 0, lastStepMs = 0;
bool stepArmed = true;
float cadence = 0, speedKmh = 0;

unsigned long lastMpuRead = 0, lastFrame = 0, lastSerial = 0, lastSend = 0;

// =====================================================
//                     ESP-NOW
// =====================================================
#if ESP_ARDUINO_VERSION_MAJOR >= 3
void onDataRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
#else
void onDataRecv(const uint8_t *mac, const uint8_t *data, int len) {
#endif
  if (len != sizeof(RoomPacket)) return;
  RoomPacket tmp;
  memcpy(&tmp, data, sizeof(tmp));
  if (tmp.magic != ROOM_MAGIC) return;
  room = tmp;
  lastRoomRx = millis();
}

void setupEspNow() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) { Serial.println("ESP-NOW init failed!"); return; }
  esp_now_register_recv_cb(onDataRecv);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, broadcastAddr, 6);
  peer.channel = ESPNOW_CHANNEL;
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
  Serial.print("ESP-NOW ready. My MAC: ");
  Serial.println(WiFi.macAddress());
}

void sendHealth() {
  HealthPacket p;
  p.magic = HEALTH_MAGIC;
  p.state = (uint8_t)state;
  unsigned long el = millis() - measureStart;
  p.secondsLeft = (state == ST_MEASURING && el < MEASURE_MS) ? (MEASURE_MS - el + 999) / 1000 : 0;
  p.finger = fingerPresent;
  p.resultOk = resultOk;
  p.healthy = healthy;
  p.hr = resultOk ? finalHR : -1;
  p.spo2 = resultOk ? finalSpO2 : -1;
  p.activity = (uint8_t)activity;
  p.speedKmh = speedKmh;
  p.steps = totalSteps;
  esp_now_send(broadcastAddr, (uint8_t *)&p, sizeof(p));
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
    if (r >= 7) display.drawPixel(cx + x, y + 1, SSD1306_BLACK);
  }
}

void drawNote(int x, int y) {
  display.fillCircle(x, y, 1, SSD1306_WHITE);
  display.drawFastVLine(x + 1, y - 6, 6, SSD1306_WHITE);
  display.drawLine(x + 1, y - 6, x + 4, y - 4, SSD1306_WHITE);
}

void drawSparkle(int x, int y) {
  display.drawFastHLine(x - 2, y, 5, SSD1306_WHITE);
  display.drawFastVLine(x, y - 2, 5, SSD1306_WHITE);
}

bool tooMuchMotion() {
  return activity == ACT_WALKING || activity == ACT_RUNNING || dynAccEma > 1.5;
}

// ---------- Footer: ESP2 room data ----------
String roomText() {
  if (!roomLink()) return "Room: no signal";
  String d = room.distanceCm < 0 ? String("--") : String((int)room.distanceCm);
  return String(room.motion ? "Room:MOTION " : "Room:clear ") + d + "cm";
}

void drawFooterText(const String &txt, bool invert) {
  display.drawFastHLine(0, 54, 128, SSD1306_WHITE);
  if (invert) {
    display.fillRect(0, 55, 128, 9, SSD1306_WHITE);
    display.setTextColor(SSD1306_BLACK);
  }
  printCentered(txt, 56, 1);
  display.setTextColor(SSD1306_WHITE);
}

void drawRoomFooter(unsigned long now) {
  bool alert = roomLink() && room.motion;
  drawFooterText(roomText(), alert && (now / 400) % 2);   // blinks on motion
}

// ---------- Screen 1: waiting ----------
void drawWaitScreen(unsigned long now) {
  printCentered("Please put your", 0, 1);
  printCentered("finger on sensor", 10, 1);
  unsigned long ph = now % 1000;
  bool beat = ph < 120 || (ph > 220 && ph < 320);
  int r = beat ? 6 : 5;
  drawHeart(64, 26, r, SSD1306_WHITE);
  drawFace(64, 26, r, MOOD_HAPPY, (now % 3000) < 150);
  printCentered(String("Motion: ") + activityName[activity], 45, 1);
  drawRoomFooter(now);
}

// ---------- Screen 2: measuring ----------
void drawMeasuringScreen(unsigned long now) {
  unsigned long el = now - measureStart;
  int left = el >= MEASURE_MS ? 0 : (MEASURE_MS - el + 999) / 1000;

  if (tooMuchMotion() && (now / 300) % 2) printCentered("Hold still!", 0, 1);
  else if (el < WARMUP_MS)                printCentered("Getting ready...", 0, 1);
  else                                    printCentered("Measuring...", 0, 1);

  printCentered(String(left) + "s", 9, 2);

  float p = min(1.0f, el / (float)MEASURE_MS);
  display.drawRoundRect(4, 27, 120, 7, 3, SSD1306_WHITE);
  int pw = (int)(116 * p);
  if (pw > 0) display.fillRect(6, 29, pw, 3, SSD1306_WHITE);

  float t = now / 1000.0;
  int cx = 64 + (int)(sin(t * PI * 0.8) * 44);
  int cy = 41 - (int)(fabs(sin(t * PI * 2.4)) * 2);
  int r  = (now % 800) < 120 ? 5 : 4;
  drawHeart(cx, cy, r, SSD1306_WHITE);
  drawFace(cx, cy, r, MOOD_HAPPY, false);
  bool up = (now / 250) % 2;
  display.drawLine(cx - 2 * r, cy + 2, cx - 2 * r - 4, up ? cy - 3 : cy + 5, SSD1306_WHITE);
  display.drawLine(cx + 2 * r, cy + 2, cx + 2 * r + 4, up ? cy + 5 : cy - 3, SSD1306_WHITE);
  int nx = cx + (cx < 64 ? 18 : -22);
  int ny = 49 - (int)((now / 80) % 8);
  drawNote(nx, ny);

  drawRoomFooter(now);
}

// ---------- Screen 3: finger lost ----------
void drawFingerLostScreen(unsigned long now) {
  printCentered("Oops! Finger removed", 0, 1);
  printCentered("Let's try again", 10, 1);
  drawHeart(64, 27, 7, SSD1306_WHITE);
  drawFace(64, 27, 7, MOOD_SAD, false);
  drawRoomFooter(now);
}

String statusText() {
  if (!resultOk)            return "No clear reading";
  if (finalSpO2 < SPO2_LOW) return "Low oxygen :(";
  if (finalHR > HR_HIGH)    return "Heart rate high :(";
  if (finalHR < HR_LOW)     return "Heart rate low :(";
  return "Healthy heart! :)";
}

// ---------- Screen 4: result ----------
void drawResultScreen(unsigned long now) {
  Mood mood = !resultOk ? MOOD_NEUTRAL : (healthy ? MOOD_HAPPY : MOOD_SAD);
  float t = now / 1000.0;
  int hop = (mood == MOOD_HAPPY) ? (int)(fabs(sin(t * PI * 1.5)) * 3) : 0;
  int cx = 22, cy = 14 - hop;

  drawHeart(cx, cy, 9, SSD1306_WHITE);
  drawFace(cx, cy, 9, mood, (now % 4000) < 150);

  if (mood == MOOD_HAPPY && (now / 400) % 2) {
    drawSparkle(43, 4);
    drawSparkle(3, 44);
  } else if (mood == MOOD_SAD) {
    int ty = cy + 2 + (now / 100) % 22;
    display.fillCircle(43, ty, 1, SSD1306_WHITE);
    display.drawPixel(43, ty - 2, SSD1306_WHITE);
  } else if (mood == MOOD_NEUTRAL) {
    display.setTextSize(1);
    display.setCursor(41, 4);
    display.print("?");
  }

  display.setTextSize(1); display.setCursor(50, 0);  display.print("Heart rate");
  display.setTextSize(2); display.setCursor(50, 10);
  display.print(resultOk ? String(finalHR) : String("--"));
  display.setTextSize(1); display.print(" bpm");

  display.setTextSize(1); display.setCursor(50, 28); display.print("SpO2");
  display.setTextSize(2); display.setCursor(50, 38);
  display.print(resultOk ? String(finalSpO2) : String("--"));
  display.setTextSize(1); display.print(" %");

  // Footer cycles: status -> retry hint -> room data
  int phase = (now / 2500) % 3;
  if (phase == 0)      drawFooterText(statusText(), false);
  else if (phase == 1) drawFooterText("Lift finger to retry", false);
  else                 drawRoomFooter(now);
}

void drawScreen(unsigned long now) {
  display.clearDisplay();
  switch (state) {
    case ST_WAIT:        drawWaitScreen(now);       break;
    case ST_MEASURING:   drawMeasuringScreen(now);  break;
    case ST_FINGER_LOST: drawFingerLostScreen(now); break;
    case ST_RESULT:      drawResultScreen(now);     break;
  }
  display.display();
}

// =====================================================
//                      SENSORS
// =====================================================
void readMax30102() {
  particleSensor.check();
  while (particleSensor.available()) {
    uint32_t red = particleSensor.getFIFORed();
    uint32_t ir  = particleSensor.getFIFOIR();
    particleSensor.nextSample();

    redBuffer[bufIndex] = red;
    irBuffer[bufIndex]  = ir;
    lastIR = ir;
    lastRed = red;

    uint32_t level = max(ir, red);
    irSmooth = 0.8 * irSmooth + 0.2 * level;
    if (!fingerPresent && irSmooth > FINGER_ON_IR)      fingerPresent = true;
    else if (fingerPresent && irSmooth < FINGER_OFF_IR) fingerPresent = false;
    if (fingerPresent) lastFingerSeen = millis();

    bufIndex++;
    if (bufIndex >= BUFFER_LEN) {
      if (fingerPresent) {
        maxim_heart_rate_and_oxygen_saturation(irBuffer, BUFFER_LEN, redBuffer,
                                               &spo2, &validSPO2,
                                               &heartRate, &validHeartRate);
      } else {
        validSPO2 = validHeartRate = 0;
      }
      newCalc = true;
      for (int i = 25; i < BUFFER_LEN; i++) {
        redBuffer[i - 25] = redBuffer[i];
        irBuffer[i - 25]  = irBuffer[i];
      }
      bufIndex = 75;
    }
  }
}

void readMpu() {
  sensors_event_t a, g, tmp;
  mpu.getEvent(&a, &g, &tmp);
  float ax = a.acceleration.x, ay = a.acceleration.y, az = a.acceleration.z;
  float gx = g.gyro.x, gy = g.gyro.y, gz = g.gyro.z;

  accMag = sqrt(ax * ax + ay * ay + az * az);
  float gyroMag = sqrt(gx * gx + gy * gy + gz * gz);

  dynAccEma = 0.9 * dynAccEma + 0.1 * fabs(accMag - 9.81);
  gyroEma   = 0.9 * gyroEma   + 0.1 * gyroMag;
  lpMag     = 0.7 * lpMag     + 0.3 * accMag;

  unsigned long now = millis();
  if (stepArmed && lpMag > STEP_THRESHOLD && now - lastStepMs > 300) {
    stepTimes[stepHead] = now;
    stepHead = (stepHead + 1) % STEP_HIST;
    lastStepMs = now;
    totalSteps++;
    stepArmed = false;
  }
  if (lpMag < 10.3) stepArmed = true;

  int recent = 0;
  for (int i = 0; i < STEP_HIST; i++)
    if (stepTimes[i] && now - stepTimes[i] < 4000) recent++;
  cadence = (recent >= 3) ? recent / 4.0 : 0;

  float stride = cadence >= 2.5 ? RUN_STRIDE_M : WALK_STRIDE_M;
  speedKmh = cadence * stride * 3.6;

  if (cadence >= 2.5)                         activity = ACT_RUNNING;
  else if (cadence > 0)                       activity = ACT_WALKING;
  else if (dynAccEma > 0.4 || gyroEma > 0.3)  activity = ACT_LIGHT;
  else                                        activity = ACT_STILL;
}

// =====================================================
//                 MEASUREMENT LOGIC
// =====================================================
float trimmedMean(float *v, int n) {
  float tmp[MAX_READINGS];
  for (int i = 0; i < n; i++) tmp[i] = v[i];
  for (int i = 1; i < n; i++) {
    float k = tmp[i]; int j = i - 1;
    while (j >= 0 && tmp[j] > k) { tmp[j + 1] = tmp[j]; j--; }
    tmp[j + 1] = k;
  }
  int drop = n / 5;
  float sum = 0; int c = 0;
  for (int i = drop; i < n - drop; i++) { sum += tmp[i]; c++; }
  return c ? sum / c : 0;
}

void printMotion() {
  Serial.printf(" | Motion: %-10s acc:%5.2f gyro:%5.2f steps:%lu cadence:%.1f/s speed:%.1f km/h\n",
                activityName[activity], dynAccEma, gyroEma,
                (unsigned long)totalSteps, cadence, speedKmh);
}

void printRoom() {
  if (!roomLink()) { Serial.println("    [ESP2 ROOM] no signal"); return; }
  Serial.print("    [ESP2 ROOM] PIR: ");
  Serial.print(room.motion ? "MOTION" : "clear ");
  Serial.print("  Dist: ");
  if (room.distanceCm < 0) Serial.print("--"); else Serial.print(room.distanceCm, 1);
  Serial.printf(" cm  Motions: %lu  Last: ", (unsigned long)room.motionCount);
  if (room.secSinceMotion == 0xFFFFFFFF) Serial.print("never");
  else Serial.printf("%lus ago", (unsigned long)room.secSinceMotion);
  Serial.printf("  Cam: %s  Viewers: %u\n", room.camOk ? "OK" : "ERR", room.viewers);
}

void startMeasurement() {
  state = ST_MEASURING;
  measureStart = millis();
  hrCount = spo2Count = 0;
  bufIndex = 0;
  validHeartRate = validSPO2 = 0;
  newCalc = false;
  lastFingerSeen = millis();
  Serial.println("\n>>> Finger detected! Measuring for 30 seconds - keep still...");
}

void handleReading() {
  unsigned long el = millis() - measureStart;
  bool hrGood = validHeartRate && heartRate > 30 && heartRate < 220;
  bool spGood = validSPO2 && spo2 > 70 && spo2 <= 100;

  const char *verdict;
  if (el < WARMUP_MS)          verdict = "skipped (warming up)";
  else if (tooMuchMotion())    verdict = "skipped (moving)";
  else if (!hrGood && !spGood) verdict = "skipped (invalid)";
  else {
    if (hrGood && hrCount < MAX_READINGS)   hrReadings[hrCount++] = heartRate;
    if (spGood && spo2Count < MAX_READINGS) spo2Readings[spo2Count++] = spo2;
    verdict = "RECORDED";
  }

  Serial.printf("[MEASURE %2lus] HR:%4ld bpm (%s) SpO2:%4ld %% (%s) IR:%6lu RED:%6lu IRs:%6.0f -> %s",
                el / 1000, (long)heartRate, hrGood ? "ok" : "bad",
                (long)spo2, spGood ? "ok" : "bad",
                (unsigned long)lastIR, (unsigned long)lastRed, irSmooth, verdict);
  printMotion();
  printRoom();
}

void finishMeasurement() {
  resultOk = hrCount >= MIN_GOOD_READINGS && spo2Count >= MIN_GOOD_READINGS;
  if (resultOk) {
    finalHR   = (int)round(trimmedMean(hrReadings, hrCount));
    finalSpO2 = (int)round(trimmedMean(spo2Readings, spo2Count));
    healthy   = finalHR >= HR_LOW && finalHR <= HR_HIGH && finalSpO2 >= SPO2_LOW;
  }
  state = ST_RESULT;
  fingerLiftedAfterResult = false;

  Serial.println("\n=========== FINAL RESULT ===========");
  Serial.printf("Good readings used : HR %d, SpO2 %d\n", hrCount, spo2Count);
  if (resultOk) {
    Serial.printf("Average Heart Rate : %d bpm\n", finalHR);
    Serial.printf("Average SpO2       : %d %%\n", finalSpO2);
  } else {
    Serial.println("Not enough good readings - please try again (keep finger still).");
  }
  Serial.printf("Status             : %s\n", statusText().c_str());
  Serial.println("====================================\n");
}

// =====================================================
//                    SETUP & LOOP
// =====================================================
void setup() {
  Serial.begin(115200);
  delay(1000);
  Wire.begin(I2C_SDA, I2C_SCL);

  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("OLED not found (try 0x3D)");
    while (1) delay(10);
  }
  display.setTextColor(SSD1306_WHITE);
  display.clearDisplay();
  printCentered("Hello!", 20, 2);
  display.display();

  if (!particleSensor.begin(Wire, I2C_SPEED_FAST)) {
    display.clearDisplay(); printCentered("MAX30102 missing!", 28, 1); display.display();
    Serial.println("MAX30102 not found!");
    while (1) delay(10);
  }
  particleSensor.setup(LED_BRIGHTNESS, 4, 2, 100, 411, 4096);

  if (!mpu.begin(0x68, &Wire)) {
    display.clearDisplay(); printCentered("MPU6050 missing!", 28, 1); display.display();
    Serial.println("MPU6050 not found!");
    while (1) delay(10);
  }
  mpu.setAccelerometerRange(MPU6050_RANGE_8_G);
  mpu.setGyroRange(MPU6050_RANGE_500_DEG);
  mpu.setFilterBandwidth(MPU6050_BAND_21_HZ);

  setupEspNow();

  Serial.println("ESP1 ready. Waiting for finger...");
  delay(1200);
}

void loop() {
  unsigned long now = millis();

  readMax30102();

  if (now - lastMpuRead >= 20) {
    lastMpuRead = now;
    readMpu();
  }

  bool fingerGone = !fingerPresent && (now - lastFingerSeen) > FINGER_LOST_MS;

  switch (state) {
    case ST_WAIT:
      if (fingerPresent) startMeasurement();
      break;
    case ST_MEASURING:
      if (fingerGone) {
        state = ST_FINGER_LOST; stateStart = now;
        Serial.println("!!! Finger removed - measurement cancelled.");
        break;
      }
      if (newCalc) { newCalc = false; handleReading(); }
      if (now - measureStart >= MEASURE_MS) finishMeasurement();
      break;
    case ST_FINGER_LOST:
      if (now - stateStart > 2500) state = ST_WAIT;
      break;
    case ST_RESULT:
      if (fingerGone) fingerLiftedAfterResult = true;
      if (fingerLiftedAfterResult && fingerPresent) startMeasurement();
      break;
  }
  if (state != ST_MEASURING) newCalc = false;

  if (now - lastSend >= 500) {           // send my data to ESP2
    lastSend = now;
    sendHealth();
  }

  if (state != ST_MEASURING && now - lastSerial >= 1000) {
    lastSerial = now;
    const char *name = state == ST_WAIT ? "WAIT  " : state == ST_RESULT ? "RESULT" : "LOST  ";
    Serial.printf("[%s] Finger:%s IR:%6lu RED:%6lu IRs:%6.0f",
                  name, fingerPresent ? "yes" : "no ",
                  (unsigned long)lastIR, (unsigned long)lastRed, irSmooth);
    printMotion();
    printRoom();
  }

  if (now - lastFrame >= 80) {
    lastFrame = now;
    drawScreen(now);
  }
}