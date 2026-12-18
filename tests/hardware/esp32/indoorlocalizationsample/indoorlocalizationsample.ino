// Step 1: Include necessary Wi-Fi and Math libraries
#include <WiFi.h>
#include <math.h>

// Step 2: Define Wi-Fi credentials
const char* ssid     = "YOUR_WIFI_SSID";      // set before flashing
const char* password = "YOUR_WIFI_PASSWORD";  // set before flashing, do not commit

// Step 3: RSSI Calibration Parameters for Distance Estimation
const int RSSI_1M = -45;             // Signal strength at 1 meter (dBm)
const float PATH_LOSS_EXPONENT = 3.0; // Indoor environment factor (2.7 to 3.5 typical)

// Step 4: Moving Average Filter buffer to smooth noisy RSSI readings
const int SAMPLE_SIZE = 10;
int rssiSamples[SAMPLE_SIZE];
int sampleIndex = 0;
bool bufferFull = false;

// Step 5: Function to calculate estimated distance using Log-Distance Path Loss model
float calculateDistance(float rssi) {
  if (rssi == 0) return -1.0;
  return pow(10.0, (RSSI_1M - rssi) / (10.0 * PATH_LOSS_EXPONENT));
}

// Step 6: Function to smooth out raw RSSI readings
int getSmoothedRSSI(int newRSSI) {
  rssiSamples[sampleIndex] = newRSSI;
  sampleIndex = (sampleIndex + 1) % SAMPLE_SIZE;
  if (sampleIndex == 0) bufferFull = true;

  int count = bufferFull ? SAMPLE_SIZE : sampleIndex;
  long sum = 0;
  for (int i = 0; i < count; i++) {
    sum += rssiSamples[i];
  }
  return sum / count;
}

// Step 7: Helper function to map Wi-Fi Channels to exact Frequencies (MHz)
int getChannelFrequency(int channel) {
  if (channel >= 1 && channel <= 13) {
    return 2412 + (channel - 1) * 5; // 2.4 GHz band
  } else if (channel == 14) {
    return 2484;
  }
  return 0;
}

// Step 8: Helper function to convert RSSI dBm into approximate signal quality percentage
int getSignalQuality(int rssi) {
  if (rssi <= -100) return 0;
  if (rssi >= -50) return 100;
  return 2 * (rssi + 100);
}

void setup() {
  // Initialize Serial communication at 115200 baud rate for the PC console
  Serial.begin(115200);
  delay(1000);

  Serial.println("\n==================================================");
  Serial.println("     ESP32 INDOOR LOCALIZATION CONSOLE INITIALIZING");
  Serial.println("==================================================");

  // Set Wi-Fi mode to Station (client)
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);

  Serial.print("Connecting to Access Point: ");
  Serial.println(ssid);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println("\n\n[STATUS]: Wi-Fi Connection Established Successfully!");
  Serial.println("==================================================");
}

void loop() {
  if (WiFi.status() == WL_CONNECTED) {
    // Capture all available network and router data points from ESP32
    int rawRSSI           = WiFi.RSSI();
    int smoothRSSI        = getSmoothedRSSI(rawRSSI);
    float estimatedDist   = calculateDistance(smoothRSSI);
    String bssid          = WiFi.BSSIDstr();
    int channel           = WiFi.channel();
    int frequency         = getChannelFrequency(channel);
    IPAddress ip          = WiFi.localIP();
    IPAddress subnet      = WiFi.subnetMask();
    IPAddress gateway     = WiFi.gatewayIP();
    IPAddress dns         = WiFi.dnsIP();
    int quality           = getSignalQuality(smoothRSSI);
    wifi_power_t txPower  = WiFi.getTxPower();

    // PrintFormatted Terminal Console View
    Serial.println("\n-----------------[ ROUTER & POSITION DATA ]-----------------");
    
    // Connected Network Info
    Serial.print(" Target SSID        : "); Serial.println(ssid);
    Serial.print(" Router BSSID (MAC) : "); Serial.println(bssid);
    Serial.print(" Wi-Fi Channel      : "); Serial.print(channel); 
    Serial.print(" ("); Serial.print(frequency); Serial.println(" MHz)");
    
    // Signal Metrics & Distance Estimation
    Serial.print(" Raw Signal (RSSI)  : "); Serial.print(rawRSSI); Serial.println(" dBm");
    Serial.print(" Filtered RSSI      : "); Serial.print(smoothRSSI); Serial.println(" dBm");
    Serial.print(" Signal Quality     : "); Serial.print(quality); Serial.println(" %");
    Serial.print(" ESTIMATED DISTANCE : "); Serial.print(estimatedDist, 2); Serial.println(" meters");
    
    // ESP32 Connection Properties
    Serial.print(" ESP32 Local IP     : "); Serial.println(ip);
    Serial.print(" Subnet Mask        : "); Serial.println(subnet);
    Serial.print(" Gateway IP         : "); Serial.println(gateway);
    Serial.print(" DNS Server IP      : "); Serial.println(dns);
    Serial.print(" TX Power Level     : "); Serial.print(txPower * 0.25); Serial.println(" dBm");
    Serial.print(" ESP32 MAC Address  : "); Serial.println(WiFi.macAddress());
    
    Serial.println("------------------------------------------------------------");
  } else {
    Serial.println("\n[WARNING]: Wi-Fi Disconnected! Attempting reconnect...");
    WiFi.reconnect();
  }

  delay(1000); // Refresh data output every 1 second
}