// DECOY: a fake IoT device. Real system components never contact it, so ANY access
// is suspicious. Every hit is reported to the Pi. Planted honeytoken credentials
// (shown on /config) raise a high-risk alert wherever they are used later.
#include <WebServer.h>
#include <DHT.h>
#include "se_net.h"

WebServer web(80);
WiFiServer telnet(23);
DHT dht(PIN_DHT, DHT22);

static const char* PERSONA = "SmartGas Controller GX-200";
static const char* HONEY_USER = "svc_backup";
static const char* HONEY_PASS = "Gr33nV4lve!";   // must match security.honeytokens in config/site.yaml

static void report(const char* service, const String& src, uint16_t port, const String& path,
                   const String& cred = "") {
  JsonDocument d;
  d["service"] = service;
  d["src"] = src;
  d["port"] = port;
  d["path"] = path;
  if (cred.length()) d["cred"] = cred;
  se::publishJson("access", d);
  Serial.printf("[decoy] %s from %s %s\n", service, src.c_str(), path.c_str());
}

static void pageRoot() {
  report("http", web.client().remoteIP().toString(), 80, web.uri());
  web.send(200, "text/html",
           String("<html><head><title>") + PERSONA + "</title></head><body style='font-family:sans-serif'>"
           "<h2>" + PERSONA + "</h2><p>Firmware 2.3.1 &middot; Valve status: OPEN</p>"
           "<form method='POST' action='/login'>User <input name='u'> Password <input name='p' type='password'>"
           "<button>Login</button></form><!-- maintenance: /config --></body></html>");
}

static void pageConfig() {
  report("http", web.client().remoteIP().toString(), 80, web.uri());
  web.send(200, "text/plain",
           String("# backup service account (do not remove)\nbackup_user=") + HONEY_USER +
           "\nbackup_pass=" + HONEY_PASS + "\nmqtt_broker=10.42.0.1\n");
}

static void pageLogin() {
  String cred = web.arg("u") + ":" + web.arg("p");
  report("http", web.client().remoteIP().toString(), 80, "/login", cred);
  web.send(401, "text/plain", "Invalid credentials");
}

static void handleTelnet() {
  WiFiClient c = telnet.accept();
  if (!c) return;
  String src = c.remoteIP().toString();
  c.setTimeout(15000);
  c.print("\r\nGX-200 login: ");
  String u = c.readStringUntil('\n'); u.trim();
  c.print("Password: ");
  String p = c.readStringUntil('\n'); p.trim();
  report("telnet", src, 23, "login", u + ":" + p);
  delay(800);
  c.print("\r\nLogin incorrect\r\n");
  c.stop();
}

void setup() {
  Serial.begin(115200);
  dht.begin();
  se::begin("decoy");
  web.on("/", pageRoot);
  web.on("/config", pageConfig);
  web.on("/login", HTTP_POST, pageLogin);
  web.onNotFound(pageRoot);
  web.begin();
  telnet.begin();
}

void loop() {
  se::loop();
  web.handleClient();
  handleTelnet();
  static uint32_t last = 0;
  if (millis() - last > 15000) {                    // believable telemetry
    last = millis();
    JsonDocument d;
    float t = dht.readTemperature();
    d["temp_c"] = isnan(t) ? 24.0 + random(-10, 10) / 10.0 : t;
    d["gas_ppm"] = 180 + random(0, 40);
    d["valve"] = "open";
    se::publishJson("telemetry", d);
  }
}
