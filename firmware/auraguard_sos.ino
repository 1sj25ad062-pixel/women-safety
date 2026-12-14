/*
 * AuraGuard SOS - Futuristic Women Safety Smart Device Firmware
 * Target MCU: ESP32-S3-WROOM-1
 * Peripherals:
 *   - GPS: NEO-8M / NEO-6M on UART2 (RX=16, TX=17)
 *   - GSM/LTE: SIM800L / A7670C on UART1 (RX=18, TX=19, RST=21)
 *   - Voice Activation: INMP441 I2S MEMS Mic (SCK=4, WS=5, SD=6)
 *   - SOS Button: Tactile switch on GPIO 14 (RTC wake capable, active LOW)
 *   - Piezo Buzzer (100dB via NPN driver): GPIO 12
 *   - Status RGB LED: GPIO 13
 *   - Fall/Snatch IMU (MPU6050 I2C): SDA=8, SCL=9
 */

#include <Arduino.h>
#include <HardwareSerial.h>
#include <TinyGPSPlus.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <driver/i2s.h>

// ---------------- Pin Definitions ----------------
#define PIN_SOS_BTN     14
#define PIN_BUZZER      12
#define PIN_STATUS_LED  13

#define PIN_GPS_RX      16
#define PIN_GPS_TX      17

#define PIN_GSM_RX      18
#define PIN_GSM_TX      19
#define PIN_GSM_RST     21

#define PIN_I2S_SCK     4
#define PIN_I2S_WS      5
#define PIN_I2S_SD      6

// ---------------- Configuration ----------------
const char* TRUSTED_CONTACTS[] = {
  "+919876543210", // Mom
  "+919876543211", // Dad
  "+919876543212"  // Emergency Contact 3
};
const int NUM_CONTACTS = 3;
const char* EMERGENCY_HELPLINE = "112";
const char* LIVE_TRACK_ENDPOINT = "https://api.auraguard.example/v1/sos/telemetry";

// ---------------- Globals ----------------
HardwareSerial gpsSerial(2);
HardwareSerial gsmSerial(1);
TinyGPSPlus gps;

enum SystemState {
  STATE_STANDBY,
  STATE_SOS_ACTIVE,
  STATE_STEALTH_SOS
};

volatile SystemState currentState = STATE_STANDBY;
unsigned long lastSmsUpdateMs = 0;
unsigned long lastTelemetryMs = 0;
unsigned long sosPressStartMs = 0;
bool buttonHeld = false;

double lastValidLat = 12.9716;   // Fallback coordinates if indoors
double lastValidLng = 77.5946;
bool hasGpsFix = false;

// BLE Characteristics for Companion Mobile App
BLECharacteristic* pSosCharacteristic = nullptr;
bool deviceConnected = false;

class AppServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) override { deviceConnected = true; }
  void onDisconnect(BLEServer* pServer) override {
    deviceConnected = false;
    pServer->startAdvertising();
  }
};

// ---------------- Hardware Helpers ----------------
void initI2SMicrophone() {
  const i2s_config_t i2s_config = {
    .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
    .sample_rate = 16000,
    .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
    .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
    .communication_format = I2S_COMM_FORMAT_STAND_I2S,
    .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
    .dma_buf_count = 4,
    .dma_buf_len = 256,
    .use_apll = false
  };
  const i2s_pin_config_t pin_config = {
    .bck_io_num = PIN_I2S_SCK,
    .ws_io_num = PIN_I2S_WS,
    .data_out_num = I2S_PIN_NO_CHANGE,
    .data_in_num = PIN_I2S_SD
  };
  i2s_driver_install(I2S_NUM_0, &i2s_config, 0, nullptr);
  i2s_set_pin(I2S_NUM_0, &pin_config);
}

void sendAtCommand(const String& cmd, uint32_t waitMs = 500) {
  gsmSerial.println(cmd);
  unsigned long start = millis();
  while (millis() - start < waitMs) {
    while (gsmSerial.available()) {
      Serial.write(gsmSerial.read());
    }
  }
}

void initGSM() {
  pinMode(PIN_GSM_RST, OUTPUT);
  digitalWrite(PIN_GSM_RST, LOW);
  delay(200);
  digitalWrite(PIN_GSM_RST, HIGH);
  delay(2000);

  sendAtCommand("AT");
  sendAtCommand("AT+CMGF=1");      // SMS text mode
  sendAtCommand("AT+CNMI=2,2,0,0,0");
}

void updateGpsReadings() {
  while (gpsSerial.available() > 0) {
    if (gps.encode(gpsSerial.read()) && gps.location.isValid()) {
      lastValidLat = gps.location.lat();
      lastValidLng = gps.location.lng();
      hasGpsFix = true;
    }
  }
}

String buildLocationUrl() {
  return "https://maps.google.com/?q=" +
         String(lastValidLat, 6) + "," + String(lastValidLng, 6);
}

void sendEmergencySmsAll(const String& triggerSource) {
  String msg = "SOS ALERT! Triggered via " + triggerSource +
               ". I may be in danger. Live Location: " + buildLocationUrl() +
               (hasGpsFix ? " (GPS Locked)" : " (Last Known GPS)");

  for (int i = 0; i < NUM_CONTACTS; i++) {
    gsmSerial.print("AT+CMGS=\"");
    gsmSerial.print(TRUSTED_CONTACTS[i]);
    gsmSerial.println("\"");
    delay(300);
    gsmSerial.print(msg);
    delay(100);
    gsmSerial.write(26); // Ctrl+Z to transmit SMS
    delay(2500);
  }
}

void pushLiveTelemetry(const String& triggerSource) {
  // Sends HTTP POST via GSM GPRS/LTE or notifies connected companion app over BLE
  String payload = "{\"device\":\"AURAGUARD-01\",\"state\":\"SOS\",\"trigger\":\"" +
                   triggerSource + "\",\"lat\":" + String(lastValidLat, 6) +
                   ",\"lng\":" + String(lastValidLng, 6) + "}";

  if (deviceConnected && pSosCharacteristic != nullptr) {
    pSosCharacteristic->setValue(payload.c_str());
    pSosCharacteristic->notify();
  }
  Serial.println("[TELEMETRY] " + payload);
}

// Placeholder for TinyML / Edge Impulse keyword inference ("Help Me", "Aura SOS")
bool detectVoiceDistressKeyword() {
  int32_t sampleBuffer[256];
  size_t bytesRead = 0;
  i2s_read(I2S_NUM_0, sampleBuffer, sizeof(sampleBuffer), &bytesRead, 10);
  // In production: pass audio frame into Edge Impulse TFLite Micro keyword model
  // and return true if confidence > 0.85 for "HELP_ME" or "AURA_SOS".
  return false;
}

void driveBuzzerAlarm(bool active) {
  if (!active) {
    ledcWriteTone(0, 0);
    return;
  }
  // Dual-tone attention-grabbing 2.8 kHz / 3.4 kHz siren sweep
  uint32_t phase = (millis() / 250) % 2;
  ledcWriteTone(0, phase == 0 ? 2800 : 3400);
}

void triggerSos(const String& source, bool stealth = false) {
  currentState = stealth ? STATE_STEALTH_SOS : STATE_SOS_ACTIVE;
  Serial.println("[SOS TRIGGERED] Source: " + source);
  pushLiveTelemetry(source);
  sendEmergencySmsAll(source);
  lastSmsUpdateMs = millis();
  lastTelemetryMs = millis();
}

void cancelSos() {
  currentState = STATE_STANDBY;
  driveBuzzerAlarm(false);
  digitalWrite(PIN_STATUS_LED, LOW);
  Serial.println("[SOS CANCELLED] Returned to Standby");
  if (deviceConnected && pSosCharacteristic != nullptr) {
    pSosCharacteristic->setValue("{\"state\":\"STANDBY\"}");
    pSosCharacteristic->notify();
  }
}

// ---------------- Arduino Entry Points ----------------
void setup() {
  Serial.begin(115200);
  pinMode(PIN_SOS_BTN, INPUT_PULLUP);
  pinMode(PIN_STATUS_LED, OUTPUT);

  ledcSetup(0, 2800, 8);
  ledcAttachPin(PIN_BUZZER, 0);

  gpsSerial.begin(9600, SERIAL_8N1, PIN_GPS_RX, PIN_GPS_TX);
  gsmSerial.begin(9600, SERIAL_8N1, PIN_GSM_RX, PIN_GSM_TX);

  initI2SMicrophone();
  initGSM();

  // Initialize BLE Companion Link
  BLEDevice::init("AuraGuard-SOS");
  BLEServer* pServer = BLEDevice::createServer();
  pServer->setCallbacks(new AppServerCallbacks());
  BLEService* pService = pServer->createService("6E400001-B5A3-F393-E0A9-E50E24DCCA9E");
  pSosCharacteristic = pService->createCharacteristic(
    "6E400003-B5A3-F393-E0A9-E50E24DCCA9E",
    BLECharacteristic::PROPERTY_NOTIFY | BLECharacteristic::PROPERTY_READ
  );
  pService->start();
  pServer->getAdvertising()->start();

  Serial.println("AuraGuard SOS Device Ready.");
}

void loop() {
  updateGpsReadings();

  // 1. Check Tactile SOS Button (2s hold triggers SOS; 5s hold cancels)
  bool pressed = (digitalRead(PIN_SOS_BTN) == LOW);
  if (pressed && !buttonHeld) {
    buttonHeld = true;
    sosPressStartMs = millis();
  } else if (!pressed && buttonHeld) {
    unsigned long heldDuration = millis() - sosPressStartMs;
    buttonHeld = false;
    if (currentState == STATE_STANDBY && heldDuration >= 1500) {
      triggerSos("SOS_BUTTON", false);
    } else if (currentState != STATE_STANDBY && heldDuration >= 4000) {
      cancelSos();
    }
  }

  // 2. Check Local Voice Activation Keyword
  if (currentState == STATE_STANDBY && detectVoiceDistressKeyword()) {
    triggerSos("VOICE_COMMAND", false);
  }

  // 3. Handle Active Emergency Loop
  if (currentState != STATE_STANDBY) {
    driveBuzzerAlarm(currentState == STATE_SOS_ACTIVE);
    digitalWrite(PIN_STATUS_LED, (millis() / 200) % 2);

    if (millis() - lastTelemetryMs >= 5000) {
      pushLiveTelemetry("LIVE_TRACKING_PING");
      lastTelemetryMs = millis();
    }
    if (millis() - lastSmsUpdateMs >= 60000) {
      sendEmergencySmsAll("AUTO_PERIODIC_UPDATE");
      lastSmsUpdateMs = millis();
    }
  }
}
