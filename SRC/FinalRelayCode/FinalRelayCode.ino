#include <Adafruit_BMP280.h>
#include <Wire.h>
#include "SSD1306Wire.h"
#include <esp_now.h>
#include <WiFi.h>
#include <Adafruit_NeoPixel.h>
#include <esp_wifi.h>

#define RelayPin 2
#define BUZZER_PIN 7
#define LED_PIN 5
#define LED_COUNT 1

Adafruit_NeoPixel strip(LED_COUNT, LED_PIN, NEO_GRB + NEO_KHZ800);

#define NO_DATA_TIMEOUT 5000

unsigned long lastDataTime = 0;

String Status = "";
int RcvLen = 0;

SSD1306Wire display(0x3c, 8, 9);

#include "Arimo_Bold_28.h"
#define DO_PRINT(a) doPrint(a, #a);

typedef struct struct_message {
  float b;
  float Tmp;
  float Tgt;
  char Buf[150];
} struct_message;

struct_message myData;

// -------------------------
// INACTIVITY TIMER VARIABLES
// -------------------------
unsigned long lastActivityTime = 0;
bool displayOn = true;
String lastStatus = "";
float lastTgt = -999;

// -------------------------
// DISPLAY CONTROL FUNCTIONS
// -------------------------
void turnDisplayOn() {
  if (!displayOn) {
    display.displayOn();
    displayOn = true;
  }
  lastActivityTime = millis();
}

void turnDisplayOff() {
  if (displayOn) {
    display.clear();
    display.setFont(ArialMT_Plain_16);
    display.drawString(10, 20, "SLEEPING");
    display.display();
    delay(3000);
    display.clear();
    display.display();
    display.displayOff();
    displayOn = false;
  }
}

// -------------------------
// CHECK FOR TRIGGER CHANGES
// -------------------------
void checkActivity() {
  bool changed = false;

  // Normal Status changes only count when we have valid data
  if (RcvLen > 0 && Status != lastStatus) {
    changed = true;
  }

  // SYNC FAIL should wake the display ONCE
  if (RcvLen == 0 && Status == "SYNC FAIL" && lastStatus != "SYNC FAIL") {
    changed = true;
  }

  // Treat target changes as activity only if real change (ignore float noise)
  if (fabs(myData.Tgt - lastTgt) > 0.05) {
    changed = true;
  }

  if (changed) {
    turnDisplayOn();
    lastStatus = Status;
    lastTgt = myData.Tgt;
  }

  if (millis() - lastActivityTime > 15000) {
    turnDisplayOff();
  }
}


// -------------------------
// ESP-NOW RECEIVE CALLBACK
// -------------------------
void OnDataRecv(const esp_now_recv_info *info, const uint8_t *incomingData, int len) {
  struct_message newData;
  memcpy(&newData, incomingData, sizeof(newData));

  bool changed = false;

  if (newData.b != myData.b) changed = true;
  if (fabs(newData.Tmp - myData.Tmp) > 0.05) changed = true;
  if (fabs(newData.Tgt - myData.Tgt) > 0.05) changed = true;

  memcpy(&myData, &newData, sizeof(myData));

  RcvLen = len;
  lastDataTime = millis();

  if (changed) {
    turnDisplayOn();
  }
}

void onNoDataReceived() {
  RcvLen = 0;
}

void setup() {
  Serial.begin(115200);

  Serial.println("STARTING");

  readMacAddress();  // Comment this line out when MAC address has been determined
  strip.begin();
  strip.show();

  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  pinMode(RelayPin, OUTPUT);
  digitalWrite(RelayPin, LOW);

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  esp_wifi_set_channel(6, WIFI_SECOND_CHAN_NONE);

  if (esp_now_init() != ESP_OK) {
    return;
  }

  esp_now_register_recv_cb(OnDataRecv);

  display.init();
  display.flipScreenVertically();
  display.setContrast(255);
  display.setFont(ArialMT_Plain_16);
  display.drawString(30, 20, "START");
  display.display();
  delay(2000);

  Status = "HEATING OFF";
  lastDataTime = millis();

  STATUSRGB(0, 0, 0);

  lastActivityTime = millis();
  lastStatus = Status;
  lastTgt = myData.Tgt;

  delay(2000);
  turnDisplayOff();
}

void loop() {

  if (millis() - lastDataTime > NO_DATA_TIMEOUT) {
    onNoDataReceived();
    lastDataTime = millis();
  }

  if (myData.b == 1) {
    STATUSRGB(0, 255, 0);
    digitalWrite(RelayPin, HIGH);
    if (RcvLen > 0) Status = "HEATING ON";
    if (displayOn) DO_PRINT(Arimo_Bold_28);
  } else {
    STATUSRGB(0, 0, 0);
    digitalWrite(RelayPin, LOW);
    if (RcvLen > 0) Status = "HEATING OFF";
    if (displayOn) DO_PRINT(Arimo_Bold_28);
  }

  if (RcvLen == 0) {
    STATUSRGB(255, 0, 0);
    Serial.println("SYNC FAILED");
    if (Status != "SYNC FAIL") {
      Status = "SYNC FAIL";
      if (displayOn) DO_PRINT(Arimo_Bold_28);
      DoBeep();
    }
  }

  checkActivity();

  delay(500);
}

// -------------------------
// PRINTING (GUARDED)
// -------------------------
void doPrint(const uint8_t *font, String fontname) {

  if (!displayOn) return;

  display.clear();
  display.setFont(ArialMT_Plain_16);
  display.drawString(10, 0, Status);

  display.setFont(font);
  display.drawString(0, 10, "Cur: " + String(myData.Tmp, 1));
  display.drawString(0, 37, "Set: " + String(myData.Tgt, 1));
  display.display();
  Serial.println("Current Temp from Base = " + String(myData.Tmp, 1) + "    Target Temp from Base = " + String(myData.Tgt, 1));
}

void doPrint(const char *font, String fontname) {
  if (!displayOn) return;
  doPrint(static_cast<const uint8_t *>(reinterpret_cast<const void *>(font)), fontname);
}

void STATUSRGB(int R, int G, int B) {
  strip.setPixelColor(0, strip.Color(R, G, B));
  strip.show();
}

void DoBeep() {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(20);
  digitalWrite(BUZZER_PIN, LOW);
}


//// FIND MAC ADDRESS OF THIS RECEIVER BOARD - Procedure call COMMENTED OUT FOR NORMAL OPERATION
//// USE THIS MAC ADDRESS IN THE BASE STATION CODE
void readMacAddress() {
  WiFi.mode(WIFI_STA);
  WiFi.STA.begin();
  delay(2000);
  uint8_t baseMac[6];
  esp_err_t ret = esp_wifi_get_mac(WIFI_IF_STA, baseMac);
  if (ret == ESP_OK) {
    Serial.printf("%02x:%02x:%02x:%02x:%02x:%02x\n",
                  baseMac[0], baseMac[1], baseMac[2],
                  baseMac[3], baseMac[4], baseMac[5]);
  } else {
    Serial.println("Failed to read MAC address");
  }
}