#include <Adafruit_BMP280.h>
#include <Wire.h>
#include <esp_now.h>
#include <WiFi.h>
#include <Adafruit_NeoPixel.h>
#include <esp_wifi.h>
#include <WiFiClient.h>
#include <WebServer.h>
#include <time.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <math.h>

// ================== Hardware & Objects ==================
HardwareSerial nextion(1);
Adafruit_BMP280 bmp;

#define BUZZER_PIN 3
#define STATUS_LED_PIN 4
#define LED_COUNT 1

char ssid[] = "YOUR SSID";
char pass[] = "YOUR PASSWORD";

Adafruit_NeoPixel strip(LED_COUNT, STATUS_LED_PIN, NEO_GRB + NEO_KHZ800);

// =================== For Nextion Dim ================
int lastActivityState = 1;
unsigned long DimTimer = 0;
bool DimActive = false;
bool ScreenTouch = false;

// For time display in status
String nowStr = "FAIL";

// ================== Timing ==================
#define EXE_INTERVAL 5000  // Update interval for Relay Station
unsigned long lastExecutedMillis = 0;

// ================== Encoder Pins ==================
const int ROTARY_ENCODER_A_PIN = 5;
const int ROTARY_ENCODER_B_PIN = 6;

// ================== Encoder State ==================
volatile float encoderValue = 0.0;
int lastReportedValue = 1.0;
static int lastEncoderValue = 0.0;

long TimeOfLastDebounce = 0;
const int DelayofDebounce = 2;

int PreviousCLK;
int PreviousDT;

volatile bool encoderChanged = false;

// ================== Thermostat State ==================
String RealTemp = "9";
String State = "";
float Target = 9.0;
float CTemp = 0.0;

float Offsetvalue = 1.018;  // Temperature Offset setting to fine tune Current temperature from BMP280
float hysteresis = 0.1;     // Change this if Req
int HeatON = 0;

// Manual override: true between schedule events
bool manualOverride = false;
unsigned long manualOverrideTime = 0;

// ================== Web Server ==================
WebServer server(80);

// ================== ESP-NOW ==================
uint8_t broadcastAddress[] = { 0xac, 0xa7, 0x04, 0xbf, 0x01, 0xf4 }; // CHANGE THIS FOR MAC ADDRESS OF RELAY STATION ESP32

typedef struct struct_message {
  float b;
  float Tmp;
  float Tgt;
  char Buf[150];
} struct_message;

struct_message myData;
esp_now_peer_info_t peerInfo;

// ================== Schedule ==================
struct ScheduleEntry {
  String day;
  String start;
  String stop;
  float startTemp;
  float endTemp;
};

ScheduleEntry schedule[40];
int scheduleCount = 0;

// Track last schedule event (minutes since midnight)
int lastScheduleEventMinutes = -1;

// ================== Date/Time Helper ==================
String getDateTimeString() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return "No time";
  char buffer[40];
  strftime(buffer, sizeof(buffer), "%a %d %b • %H:%M", &timeinfo);
  return String(buffer);
}

// ================== LittleFS Persistence ==================
void saveSchedule() {
  File f = LittleFS.open("/schedule.json", "w");
  if (!f) {
    Serial.println("Failed to open schedule.json for writing");
    return;
  }

  f.println("[");
  for (int i = 0; i < scheduleCount; i++) {
    f.println("  {");
    f.println("    \"day\": \"" + schedule[i].day + "\",");
    f.println("    \"start\": \"" + schedule[i].start + "\",");
    f.println("    \"startTemp\": " + String(schedule[i].startTemp, 1) + ",");
    f.println("    \"stop\": \"" + schedule[i].stop + "\",");
    f.println("    \"endTemp\": " + String(schedule[i].endTemp, 1));
    if (i < scheduleCount - 1)
      f.println("  },");
    else
      f.println("  }");
  }
  f.println("]");
  f.close();

  Serial.println("Schedule saved to LittleFS");
}

void loadSchedule() {
  if (!LittleFS.exists("/schedule.json")) {
    Serial.println("schedule.json not found — creating empty file");
    saveSchedule();
    return;
  }

  File f = LittleFS.open("/schedule.json", "r");
  if (!f) {
    Serial.println("Failed to open schedule.json for reading");
    return;
  }

  String json = f.readString();
  f.close();

  scheduleCount = 0;

  int idx = 0;
  while (true) {
    int objStart = json.indexOf("{", idx);
    if (objStart < 0) break;
    int objEnd = json.indexOf("}", objStart);
    if (objEnd < 0) break;

    String obj = json.substring(objStart, objEnd + 1);

    auto extractString = [&](const char* key) {
      int p = obj.indexOf(key);
      if (p < 0) return String("");

      int q = obj.indexOf("\"", p + strlen(key));
      if (q < 0) return String("");

      int r = obj.indexOf("\"", q + 1);
      if (r < 0) return String("");

      return obj.substring(q + 1, r);
    };

    ScheduleEntry e;

    e.day = extractString("\"day\"");
    e.start = extractString("\"start\"");
    e.stop = extractString("\"stop\"");

    int p;

    p = obj.indexOf("\"startTemp\"");
    if (p >= 0) {
      int comma = obj.indexOf(",", p);
      String val = obj.substring(obj.indexOf(":", p) + 1, comma);
      e.startTemp = val.toFloat();
    }

    p = obj.indexOf("\"endTemp\"");
    if (p >= 0) {
      String val = obj.substring(obj.indexOf(":", p) + 1);
      e.endTemp = val.toFloat();
    }

    if (scheduleCount < 40) {
      schedule[scheduleCount++] = e;
    }

    idx = objEnd + 1;
  }

  Serial.println("Schedule loaded from LittleFS");
}

// ================== Simple Web Page (HTML) ==================
const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <title>Heating</title>
  <meta name="viewport" content="width=device-width, initial-scale=1.0, viewport-fit=cover">
 <style>
  :root { 
    color-scheme: dark;
    touch-action: manipulation;
  }
  * {
    box-sizing: border-box;
    -webkit-tap-highlight-color: transparent;
    touch-action: manipulation;
  }
  body {
    margin: 0;
    padding: 0;
    font-family: -apple-system, BlinkMacSystemFont, "SF Pro Text", system-ui, sans-serif;
    background-color: #111;
    color: #fff;
    transition: background-color 0.8s ease;
    display: block;
  }
  body.heat-on {
    background-color: #7a0000;
  }
  body.in-schedule:not(.heat-on) {
    background-color: #003366;
  }
  .wrapper {
    width: 100%;
    max-width: 380px;
    padding: 20px 18px 28px;
    margin: 0 auto;
  }
  .title {
    font-size: 40px;
    font-weight: 700;
    text-align: center;
    margin-bottom: 6px;
    letter-spacing: 0.03em;
  }
  .datetime {
    font-size: 18px;
    text-align: center;
    margin-bottom: 8px;
    opacity: 0.8;
  }
  .nav {
    text-align: center;
    margin-bottom: 16px;
    display: flex;
    justify-content: center;
    gap: 10px;
  }
  .nav button {
    border-radius: 999px;
    border: none;
    padding: 8px 16px;
    font-size: 16px;
    font-weight: 500;
    color: #fff;
    background: #333;
    cursor: pointer;
  }
  .nav button.primary {
    background: linear-gradient(135deg, #ff8a00, #ff3b30);
  }
  .card {
    background: rgba(20,20,20,0.95);
    border-radius: 18px;
    padding: 20px 16px 24px;
    box-shadow: 0 14px 30px rgba(0,0,0,0.55);
  }
  .row {
    display: flex;
    justify-content: space-between;
    align-items: baseline;
    margin-bottom: 14px;
  }
  .label {
    font-size: 16px;
    opacity: 0.75;
  }
  .value.real {
    font-size: 48px;
    font-weight: 700;
  }
  .value.target {
    font-size: 40px;
    font-weight: 600;
    color: #ff8a00;
  }
  .slider-container { margin: 22px 0 14px; }
  .slider-label-row {
    display: flex;
    justify-content: space-between;
    font-size: 14px;
    opacity: 0.7;
    margin-bottom: 6px;
  }
  input[type=range] {
    -webkit-appearance: none;
    width: 100%;
    height: 20px;
    border-radius: 999px;
    background: #2a2a2a;
    outline: none;
    touch-action: none;
  }
  input[type=range]::-webkit-slider-runnable-track {
    height: 20px;
    border-radius: 999px;
    background: linear-gradient(90deg, #ff8a00, #ff3b30);
  }
  input[type=range]::-webkit-slider-thumb {
    -webkit-appearance: none;
    width: 30px;
    height: 30px;
    border-radius: 50%;
    background: #fff;
    border: 3px solid #111;
    margin-top: -5px;
    box-shadow: 0 0 0 4px rgba(255,255,255,0.15);
  }
  .buttons-row {
    display: flex;
    justify-content: space-between;
    gap: 12px;
    margin-top: 14px;
  }
  .pill-btn {
    flex: 1;
    border-radius: 999px;
    border: none;
    padding: 12px 0;
    font-size: 18px;
    font-weight: 600;
    color: #fff;
    background: #333;
    box-shadow: 0 8px 18px rgba(0,0,0,0.5);
    touch-action: manipulation;
  }
  .pill-btn.inc { background: linear-gradient(135deg, #ff8a00, #ff3b30); }
  .pill-btn.dec { background: #444; }
  .status {
    margin-top: 14px;
    font-size: 14px;
    opacity: 0.7;
    text-align: center;
  }
  .override {
    margin-top: 6px;
    font-size: 13px;
    text-align: center;
    color: #ffcc00;
  }
  #schedTable th {
    padding-left: 0;
    text-align: left;
  }
  #schedTable td {
    padding-left: 0;
  }
  #schedTable th {
    font-weight: 600;
    letter-spacing: 0.5px;
  }
</style>
</head>
<body>
  <div class="wrapper">
    <div class="title">Heating</div>
    <div class="datetime" id="dateTime">--</div>
    <div class="nav">
      <button class="primary" onclick="location.href='/'">Heating</button>
      <button onclick="location.href='/schedule'">Schedule</button>
    </div>

    <div class="card">
      <div class="row">
        <div class="label">TEMPERATURE</div>
        <div class="value real" id="realTemp">--.-°C</div>
      </div>

      <div class="row">
        <div class="label">TARGET</div>
        <div class="value target" id="targetTemp">--.-°C</div>
      </div>

      <div class="slider-container">
        <div class="slider-label-row">
          <span>0°C</span><span>35°C</span>
        </div>
        <input id="targetSlider" type="range" min="0" max="35" step="0.5" value="9">
      </div>

      <div class="buttons-row">
        <button class="pill-btn dec" id="btnDec">-0.5</button>
        <button class="pill-btn inc" id="btnInc">+0.5</button>
      </div>

      <div class="status" id="statusText">Syncing…</div>
      <div class="override" id="overrideText"></div>
    </div>
    <h3 style="margin-top:25px; text-align:center;">Weekly Schedule</h3>
    <table id="schedTable" style="width:100%; font-size:14px; border-collapse:collapse;">
    </table>

  </div>

<script>
  const realTempEl = document.getElementById('realTemp');
  const targetTempEl = document.getElementById('targetTemp');
  const slider = document.getElementById('targetSlider');
  const btnInc = document.getElementById('btnInc');
  const btnDec = document.getElementById('btnDec');
  const statusText = document.getElementById('statusText');
  const dateTimeEl = document.getElementById('dateTime');
  const overrideText = document.getElementById('overrideText');

  let isDragging = false;
  let lastSentTarget = null;

  function formatTemp(v) { return v.toFixed(1) + '°C'; }

  function sendTarget(t) {
    t = Math.max(0, Math.min(35, t));
    t = Math.round(t * 2) / 2;
    if (lastSentTarget !== null && Math.abs(lastSentTarget - t) < 0.01) return;
    lastSentTarget = t;
    statusText.textContent = 'Updating…';
    fetch('/setTarget?value=' + encodeURIComponent(t), { cache: 'no-store' })
      .then(() => statusText.textContent = 'Synced')
      .catch(() => statusText.textContent = 'Connection issue');
  }

  let throttleTimer = null;

  slider.addEventListener('pointerdown', () => {
    isDragging = true;
  });

  window.addEventListener('pointerup', () => {
    isDragging = false;
  });

  slider.addEventListener('input', () => {
    const t = parseFloat(slider.value);
    targetTempEl.textContent = formatTemp(t);

    if (!throttleTimer) {
      throttleTimer = setTimeout(() => {
        sendTarget(t);
        throttleTimer = null;
      }, 120);
    }
  });

  slider.addEventListener('change', () => {
    const t = parseFloat(slider.value);
    sendTarget(t);
    setTimeout(() => isDragging = false, 150);
  });

  btnInc.addEventListener('click', () => {
    isDragging = true;
    let t = parseFloat(slider.value) + 0.5;
    t = Math.min(35, t);
    slider.value = t;
    targetTempEl.textContent = formatTemp(t);
    sendTarget(t);
    setTimeout(() => isDragging = false, 200);
  });

  btnDec.addEventListener('click', () => {
    isDragging = true;
    let t = parseFloat(slider.value) - 0.5;
    t = Math.max(0, t);
    slider.value = t;
    targetTempEl.textContent = formatTemp(t);
    sendTarget(t);
    setTimeout(() => isDragging = false, 200);
  });

  function pollState() {
    fetch('/state', { cache: 'no-store' })
      .then(r => r.json())
      .then(data => {
        const real = Number(data.real || 0);
        const target = Number(data.target || 0);
        const heatOn = Number(data.heatOn || 0);
        const override = Number(data.override || 0);
        const inSchedule = Number(data.inSchedule || 0);

        realTempEl.textContent = formatTemp(real);
        targetTempEl.textContent = formatTemp(target);

        if (!isDragging) slider.value = target;

        document.body.classList.toggle('heat-on', heatOn === 1);
        document.body.classList.toggle('in-schedule', inSchedule === 1);
        statusText.textContent = 'Synced';

        if (data.datetime) {
          dateTimeEl.textContent = data.datetime;
        } else {
          dateTimeEl.textContent = "--";
        }

        if (override === 1) {
          overrideText.textContent = "Manual override active until next schedule change";
        } else {
          overrideText.textContent = "";
        }
      })
      .catch(() => statusText.textContent = 'Connection issue');
  }

  function loadScheduleTable() {
    fetch('/scheduleTable')
      .then(r => r.json())
      .then(data => {
        const tbl = document.getElementById('schedTable');
        tbl.innerHTML = `
          <tr>
            <th style="text-align:left;">Day</th>
            <th>Start</th>
            <th>Temp</th>
            <th>End</th>
            <th>Temp</th>
          </tr>
        `;

        data.forEach(e => {
          tbl.innerHTML += `
            <tr>
              <td>${e.day}</td>
              <td>${e.start}</td>
              <td>${e.startTemp.toFixed(1)}°C</td>
              <td>${e.stop}</td>
              <td>${e.endTemp.toFixed(1)}°C</td>
            </tr>
          `;
        });
      });
  }

  setInterval(pollState, 500);
  pollState();
  loadScheduleTable();
</script>

</body>
</html>
)rawliteral";

// ================== Schedule Page HTML ==================
const char schedule_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <title>Schedule</title>
  <meta name="viewport" content="width=device-width, initial-scale=1.0, viewport-fit=cover">
  <style>
    :root {
      color-scheme: dark;
      touch-action: manipulation;
    }
    * {
      box-sizing: border-box;
      -webkit-tap-highlight-color: transparent;
      touch-action: manipulation;
    }
    html, body {
      margin: 0;
      padding: 0;
      font-family: -apple-system, BlinkMacSystemFont, "SF Pro Text", system-ui, sans-serif;
      background-color: #111;
      color: #fff;
      -webkit-text-size-adjust: 100%;
    }
    .wrapper {
      width: 100%;
      max-width: 420px;
      padding: 20px 18px 28px;
      margin: 0 auto;
    }
    .title {
      font-size: 32px;
      font-weight: 700;
      text-align: center;
      margin-bottom: 6px;
      letter-spacing: 0.03em;
    }
    .nav {
      text-align: center;
      margin-bottom: 16px;
      display: flex;
      justify-content: center;
      gap: 10px;
    }
    .nav button {
      border-radius: 999px;
      border: none;
      padding: 8px 16px;
      font-size: 16px;
      font-weight: 500;
      color: #fff;
      background: #333;
      cursor: pointer;
    }
    .nav button.primary {
      background: linear-gradient(135deg, #ff8a00, #ff3b30);
    }
    .card {
      background: rgba(20,20,20,0.95);
      border-radius: 18px;
      padding: 16px 14px 18px;
      box-shadow: 0 14px 30px rgba(0,0,0,0.55);
      margin-bottom: 18px;
    }
    label {
      display: block;
      font-size: 14px;
      margin-bottom: 4px;
      opacity: 0.8;
    }
    select, input[type=time], input[type=number] {
      width: 100%;
      padding: 8px 10px;
      border-radius: 10px;
      border: 1px solid #444;
      background: #222;
      color: #fff;
      font-size: 16px;
      margin-bottom: 10px;
      outline: none;
    }
    input[type=number]::-webkit-outer-spin-button,
    input[type=number]::-webkit-inner-spin-button {
      -webkit-appearance: none;
      margin: 0;
    }
    .row-2 {
      display: flex;
      gap: 10px;
    }
    .row-2 > div {
      flex: 1;
    }
    button.add-btn {
      width: 100%;
      border-radius: 999px;
      border: none;
      padding: 10px 0;
      font-size: 16px;
      font-weight: 600;
      color: #fff;
      background: linear-gradient(135deg, #34c759, #0a9f4a);
      cursor: pointer;
      margin-top: 4px;
    }
    table {
      width: 100%;
      border-collapse: collapse;
      font-size: 14px;
    }
    th, td {
      padding: 6px 2px;
      text-align: left;
    }
    th {
      font-weight: 600;
      letter-spacing: 0.5px;
      border-bottom: 1px solid #333;
    }
    tr:nth-child(even) {
      background: rgba(255,255,255,0.02);
    }
    .del-btn {
      border: none;
      background: transparent;
      color: #ff3b30;
      font-size: 16px;
      cursor: pointer;
      padding: 0 4px;
    }
    .del-btn:active {
      transform: scale(0.9);
    }
    .status {
      margin-top: 6px;
      font-size: 13px;
      opacity: 0.8;
      text-align: center;
    }
  </style>
</head>
<body>
  <div class="wrapper">
    <div class="title">Schedule</div>
    <div class="nav">
      <button onclick="location.href='/'">Heating</button>
      <button class="primary" onclick="location.href='/schedule'">Schedule</button>
    </div>

    <div class="card">
      <label for="day">Day</label>
      <select id="day">
        <option value="Mon">Mon</option>
        <option value="Tue">Tue</option>
        <option value="Wed">Wed</option>
        <option value="Thu">Thu</option>
        <option value="Fri">Fri</option>
        <option value="Sat">Sat</option>
        <option value="Sun">Sun</option>
      </select>

      <div class="row-2">
        <div>
          <label for="start">Start time</label>
          <input id="start" type="time" value="07:00">
        </div>
        <div>
          <label for="stop">Stop time</label>
          <input id="stop" type="time" value="22:00">
        </div>
      </div>

      <div class="row-2">
        <div>
          <label for="startTemp">Start temp (°C)</label>
          <input id="startTemp" type="number" step="0.5" min="0" max="35" value="20">
        </div>
        <div>
          <label for="endTemp">End temp (°C)</label>
          <input id="endTemp" type="number" step="0.5" min="0" max="35" value="5">
        </div>
      </div>

      <button class="add-btn" id="addBtn">Add / Update</button>
      <div class="status" id="statusText">Ready</div>
    </div>

    <table id="schedTable">
      <thead>
        <tr>
          <th>Day</th>
          <th>Start</th>
          <th>Temp</th>
          <th>End</th>
          <th>Temp</th>
          <th></th>
        </tr>
      </thead>
      <tbody></tbody>
    </table>
  </div>

<script>
  const statusEl = document.getElementById('statusText');
  const tblBody = document.querySelector('#schedTable tbody');

  function loadSchedule() {
    fetch('/getSchedule')
      .then(r => r.json())
      .then(data => {
        tblBody.innerHTML = '';
        data.forEach((e, idx) => {
          const tr = document.createElement('tr');
          tr.innerHTML = `
            <td>${e.day}</td>
            <td>${e.start}</td>
            <td>${e.startTemp.toFixed(1)}°C</td>
            <td>${e.stop}</td>
            <td>${e.endTemp.toFixed(1)}°C</td>
            <td style="text-align:right;">
              <button class="del-btn" onclick="delSchedule(${idx})">✕</button>
            </td>
          `;
          tblBody.appendChild(tr);
        });
      });
  }

  function delSchedule(id) {
    statusEl.textContent = 'Deleting…';
    fetch('/delSchedule?id=' + encodeURIComponent(id))
      .then(r => r.text())
      .then(t => {
        if (t === 'OK') {
          statusEl.textContent = 'Deleted';
          loadSchedule();
        } else {
          statusEl.textContent = 'Error deleting';
        }
      })
      .catch(() => statusEl.textContent = 'Connection issue');
  }

  document.getElementById('addBtn').addEventListener('click', () => {
    const day = document.getElementById('day').value;
    const start = document.getElementById('start').value;
    const stop = document.getElementById('stop').value;
    const startTemp = parseFloat(document.getElementById('startTemp').value || '0');
    const endTemp = parseFloat(document.getElementById('endTemp').value || '0');

    statusEl.textContent = 'Saving…';

    const qs = new URLSearchParams({
      day,
      start,
      stop,
      startTemp,
      endTemp
    }).toString();

    fetch('/addSchedule?' + qs)
      .then(r => r.text())
      .then(t => {
        if (t === 'OK') {
          statusEl.textContent = 'Saved';
          loadSchedule();
        } else if (t === 'Full') {
          statusEl.textContent = 'Schedule full';
        } else {
          statusEl.textContent = 'Error saving';
        }
      })
      .catch(() => statusEl.textContent = 'Connection issue');
  });

  loadSchedule();
</script>

</body>
</html>
)rawliteral";

// ================== ESP-NOW callback ==================
void OnDataSent(const esp_now_send_info_t* info, esp_now_send_status_t status) {
  Serial.print("\r\nLast Packet Send Status:\t");
  Serial.println(status == ESP_NOW_SEND_SUCCESS ? "Delivery Success" : "Delivery Fail");
}

// ================== Encoder ISR ==================
void IRAM_ATTR handleEncoderChange() {
  encoderChanged = true;
}

// ================== Button ISR (if used) ==================
void IRAM_ATTR handleButtonPress() {
  unsigned long currentTime = millis();
  if (currentTime - TimeOfLastDebounce > DelayofDebounce) {
    TimeOfLastDebounce = currentTime;
    Serial.println("Button Pressed!");
  }
}

// ================== Non-blocking Beep ==================
unsigned long beepUntil = 0;

void DoBeep() {
  digitalWrite(BUZZER_PIN, HIGH);
  beepUntil = millis() + 20;
}

void updateBeep() {
  if (beepUntil && millis() > beepUntil) {
    digitalWrite(BUZZER_PIN, LOW);
    beepUntil = 0;
  }
}

// ================== Non-blocking NeoPixel fade ==================
bool fadeActive = false;
uint32_t fadeStartColor = 0;
uint32_t fadeEndColor = 0;
unsigned long fadeStartTime = 0;
unsigned long fadeDuration = 300;

uint8_t lerp8(uint8_t a, uint8_t b, float t) {
  return a + (b - a) * t;
}

void STATUSRGB(int R, int G, int B) {
  strip.setBrightness(100);
  fadeStartColor = strip.getPixelColor(0);
  fadeEndColor = strip.Color(R, G, B);
  fadeStartTime = millis();
  fadeActive = true;
}

void updateFade() {
  if (!fadeActive) return;

  unsigned long now = millis();
  float t = float(now - fadeStartTime) / float(fadeDuration);
  if (t >= 1.0f) {
    t = 1.0f;
    fadeActive = false;
  }

  uint8_t sr = (fadeStartColor >> 16) & 0xFF;
  uint8_t sg = (fadeStartColor >> 8) & 0xFF;
  uint8_t sb = fadeStartColor & 0xFF;

  uint8_t er = (fadeEndColor >> 16) & 0xFF;
  uint8_t eg = (fadeEndColor >> 8) & 0xFF;
  uint8_t eb = fadeEndColor & 0xFF;

  uint8_t r = lerp8(sr, er, t);
  uint8_t g = lerp8(sg, eg, t);
  uint8_t b = lerp8(sb, eb, t);

  strip.setPixelColor(0, strip.Color(r, g, b));
  strip.show();
}

// ================== Nextion helper ==================
void sendCommand(const char* cmd) {
  nextion.print(cmd);
  nextion.write(0xFF);
  nextion.write(0xFF);
  nextion.write(0xFF);
}

void sendCommandStat(const char* cmd) {
  nextion.print(cmd);
  nextion.write(0xFF);
  nextion.write(0xFF);
  nextion.write(0xFF);
}

// ================== Temperature + Heating Logic ==================
void getTemp() {
  float adjusted = CTemp;
  RealTemp = String(adjusted, 2);
  Serial.println(" Current Temperature = " + String(RealTemp) + "   " + String(Offsetvalue, 4));

  myData.Tmp = adjusted;
  myData.Tgt = Target;

  CTemp = adjusted;

  float temp = CTemp;
  float upper = Target + hysteresis;
  float lower = Target - hysteresis;

  if (!HeatON && temp <= lower) {
    HeatON = 1;
    STATUSRGB(0, 255, 0);
    myData.b = 1;
    State = "HEATING ON";
    String cmdState = "t4.txt=\"" + State + "\"";
    sendCommand(cmdState.c_str());
    String cmdC = "t5.txt=\"" + nowStr + "\"";
    sendCommandStat(cmdC.c_str());
  } else if (HeatON && temp >= upper) {
    HeatON = 0;
    STATUSRGB(0, 0, 0);
    myData.b = 0;
    State = "HEATING OFF";
    String cmdState = "t4.txt=\"" + State + "\"";
    sendCommand(cmdState.c_str());
    String cmdD = "t5.txt=\"" + nowStr + "\"";
    sendCommandStat(cmdD.c_str());
  }

  esp_now_send(broadcastAddress, (uint8_t*)&myData, sizeof(myData));
  delay(10);
  esp_now_send(broadcastAddress, (uint8_t*)&myData, sizeof(myData));
}

// Day sorting helper
int dayIndex(const String& d) {
  if (d == "Mon") return 0;
  if (d == "Tue") return 1;
  if (d == "Wed") return 2;
  if (d == "Thu") return 3;
  if (d == "Fri") return 4;
  if (d == "Sat") return 5;
  if (d == "Sun") return 6;
  return 7;
}

// ================== Web Handlers ==================
void handleRoot() {
  server.sendHeader("Content-Type", "text/html; charset=utf-8");
  server.send_P(200, "text/html", index_html);
}

void handleState() {
  String dt = getDateTimeString();

  bool inSchedule = false;
  time_t now = time(nullptr);
  struct tm timeinfo;
  if (localtime_r(&now, &timeinfo)) {
    char dayStr[4];
    strftime(dayStr, sizeof(dayStr), "%a", &timeinfo);
    int minutesNow = timeinfo.tm_hour * 60 + timeinfo.tm_min;

    for (int i = 0; i < scheduleCount; i++) {
      if (schedule[i].day == dayStr) {
        int sh = schedule[i].start.substring(0, 2).toInt();
        int sm = schedule[i].start.substring(3, 5).toInt();
        int eh = schedule[i].stop.substring(0, 2).toInt();
        int em = schedule[i].stop.substring(3, 5).toInt();
        int startMin = sh * 60 + sm;
        int endMin = eh * 60 + em;
        if (minutesNow >= startMin && minutesNow < endMin) {
          inSchedule = true;
          break;
        }
      }
    }
  }

  String json = "{";
  json += "\"real\":" + String(CTemp, 1) + ",";
  json += "\"target\":" + String(Target, 1) + ",";
  json += "\"heatOn\":" + String(HeatON) + ",";
  json += "\"override\":" + String(manualOverride ? 1 : 0) + ",";
  json += "\"inSchedule\":" + String(inSchedule ? 1 : 0) + ",";
  json += "\"datetime\":\"" + dt + "\"";
  json += "}";

  server.send(200, "application/json", json);
}

void handleSetTarget() {
  if (!server.hasArg("value")) {
    server.send(400, "text/plain", "Missing value");
    return;
  }

  float t = server.arg("value").toFloat();
  if (t < 0) t = 0;
  if (t > 35) t = 35;
  t = round(t * 2.0f) / 2.0f;

  Target = t;
  encoderValue = Target * 4.0f;

  manualOverride = true;

  if (!DimActive) {
    sendCommand("dim=100");
    DimActive = true;
  }
  DimTimer = millis();

  DoBeep();

  server.send(200, "text/plain", "OK");
}

void handleGetSchedule() {
  String json = "[";
  for (int i = 0; i < scheduleCount; i++) {
    json += "{";
    json += "\"day\":\"" + schedule[i].day + "\",";
    json += "\"start\":\"" + schedule[i].start + "\",";
    json += "\"stop\":\"" + schedule[i].stop + "\",";
    json += "\"startTemp\":" + String(schedule[i].startTemp, 1) + ",";
    json += "\"endTemp\":" + String(schedule[i].endTemp, 1);
    json += "}";
    if (i < scheduleCount - 1) json += ",";
  }
  json += "]";
  server.send(200, "application/json", json);
}

void handleAddSchedule() {
  if (scheduleCount >= 40) {
    server.send(400, "text/plain", "Full");
    return;
  }

  ScheduleEntry& e = schedule[scheduleCount++];
  e.day = server.arg("day");
  e.start = server.arg("start");
  e.stop = server.arg("stop");
  e.startTemp = server.arg("startTemp").toFloat();
  e.endTemp = server.arg("endTemp").toFloat();

  saveSchedule();

  // Force re-evaluation so new temps apply immediately
  lastScheduleEventMinutes = -1;
  manualOverride = false;

  server.send(200, "text/plain", "OK");
}

void handleDelSchedule() {
  int id = server.arg("id").toInt();
  if (id < 0 || id >= scheduleCount) {
    server.send(400, "text/plain", "Invalid");
    return;
  }

  for (int i = id; i < scheduleCount - 1; i++) {
    schedule[i] = schedule[i + 1];
  }
  scheduleCount--;

  saveSchedule();

  // Force re-evaluation after deletion
  lastScheduleEventMinutes = -1;
  manualOverride = false;

  server.send(200, "text/plain", "OK");
}

void handleScheduleTable() {
  int order[40];
  for (int i = 0; i < scheduleCount; i++) order[i] = i;

  for (int i = 0; i < scheduleCount - 1; i++) {
    for (int j = i + 1; j < scheduleCount; j++) {
      int di = dayIndex(schedule[order[i]].day);
      int dj = dayIndex(schedule[order[j]].day);

      if (dj < di || (dj == di && schedule[order[j]].start < schedule[order[i]].start)) {
        int tmp = order[i];
        order[i] = order[j];
        order[j] = tmp;
      }
    }
  }

  String json = "[";
  for (int k = 0; k < scheduleCount; k++) {
    int i = order[k];
    json += "{";
    json += "\"day\":\"" + schedule[i].day + "\",";
    json += "\"start\":\"" + schedule[i].start + "\",";
    json += "\"stop\":\"" + schedule[i].stop + "\",";
    json += "\"startTemp\":" + String(schedule[i].startTemp, 1) + ",";
    json += "\"endTemp\":" + String(schedule[i].endTemp, 1);
    json += "}";
    if (k < scheduleCount - 1) json += ",";
  }
  json += "]";

  server.send(200, "application/json", json);
}

// ================== Schedule evaluation ==================
void evaluateSchedule() {
  time_t now = time(nullptr);
  struct tm timeinfo;
  if (!localtime_r(&now, &timeinfo)) return;

  char dayStr[4];
  strftime(dayStr, sizeof(dayStr), "%a", &timeinfo);

  int minutesNow = timeinfo.tm_hour * 60 + timeinfo.tm_min;

  nowStr = String(timeinfo.tm_hour < 10 ? "0" : "") + String(timeinfo.tm_hour) + ":" + String(timeinfo.tm_min < 10 ? "0" : "") + String(timeinfo.tm_min);

  int latestEventMinutes = -1;
  float latestEventTemp = Target;

  // Find the most recent schedule event for today
  for (int i = 0; i < scheduleCount; i++) {
    if (schedule[i].day == dayStr) {

      int sh = schedule[i].start.substring(0, 2).toInt();
      int sm = schedule[i].start.substring(3, 5).toInt();
      int eh = schedule[i].stop.substring(0, 2).toInt();
      int em = schedule[i].stop.substring(3, 5).toInt();

      int startMin = sh * 60 + sm;
      int endMin = eh * 60 + em;

      if (minutesNow >= startMin && startMin > latestEventMinutes) {
        latestEventMinutes = startMin;
        latestEventTemp = schedule[i].startTemp;
      }

      if (minutesNow >= endMin && endMin > latestEventMinutes) {
        latestEventMinutes = endMin;
        latestEventTemp = schedule[i].endTemp;
      }
    }
  }

  // No schedule active → nothing to do
  if (latestEventMinutes == -1) return;

  // NEW: Always clear manual override when a schedule event becomes active
  if (latestEventMinutes != lastScheduleEventMinutes) {
    lastScheduleEventMinutes = latestEventMinutes;
    manualOverride = false;
  }

  // If override is cleared, schedule controls temperature
  if (!manualOverride) {
    Target = latestEventTemp;
    encoderValue = Target * 4.0f;
    Serial.println("Schedule → Target=" + String(Target, 1));
  }
}


// ================== Setup ==================
void setup() {
  Serial.begin(115200);
  delay(200);

  // Nextion
  nextion.begin(115200, SERIAL_8N1, 20, 21);
  delay(200);

  // I2C
  Wire.begin(8, 9);
  delay(200);

  Serial.println("STARTING UP");

  // Encoder pins
  pinMode(ROTARY_ENCODER_A_PIN, INPUT_PULLUP);
  pinMode(ROTARY_ENCODER_B_PIN, INPUT_PULLUP);

  // Buzzer
  pinMode(BUZZER_PIN, OUTPUT);

  // NeoPixel
  strip.begin();
  strip.show();

  // ================== LittleFS ==================
  if (!LittleFS.begin(true)) {
    Serial.println("LittleFS mount failed — formatting");
  } else {
    Serial.println("LittleFS mounted");
  }

  // Load schedule from flash
  loadSchedule();

  // ================== WiFi ==================
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setHostname("esp-heating");
  WiFi.begin(ssid, pass);

  while (WiFi.status() != WL_CONNECTED) {
    Serial.print("*");
    delay(50);
  }

  Serial.println("\nConnected. IP:");
  Serial.println(WiFi.localIP());
  Serial.println(WiFi.getHostname());
  Serial.print("DNS: ");
  Serial.println(WiFi.dnsIP());
  Serial.println(WiFi.macAddress());
  Serial.println("Channel = " + String(WiFi.channel()));

  // mDNS
  if (!MDNS.begin("esp-heating")) {
    Serial.println("mDNS start failed");
  } else {
    Serial.println("mDNS responder started");
  }

  // ================== NTP ==================
  configTime(0, 0, "time.google.com");
  Serial.println("Waiting for time...");

  time_t now = time(nullptr);
  while (now < 1700000000) {
    delay(200);
    Serial.print(".");
    now = time(nullptr);
  }

  // UK timezone
  setenv("TZ", "GMT0BST,M3.5.0/1,M10.5.0/2", 1);
  tzset();

  Serial.println();
  if (now < 1700000000) {
    Serial.println("NTP sync failed!");
  } else {
    Serial.println("Time synced successfully");
  }

  // ================== Web Server ==================
  server.on("/", HTTP_GET, handleRoot);
  server.on("/state", HTTP_GET, handleState);
  server.on("/setTarget", HTTP_GET, handleSetTarget);

  server.on("/schedule", HTTP_GET, []() {
    server.send_P(200, "text/html", schedule_html);
  });

  server.on("/getSchedule", HTTP_GET, handleGetSchedule);
  server.on("/addSchedule", HTTP_GET, handleAddSchedule);
  server.on("/delSchedule", HTTP_GET, handleDelSchedule);
  server.on("/scheduleTable", HTTP_GET, handleScheduleTable);

  server.begin();
  Serial.println("Web server started");

  // ================== ESP-NOW ==================
  uint8_t primary;
  wifi_second_chan_t second;
  esp_wifi_get_channel(&primary, &second);
  esp_wifi_set_channel(primary, WIFI_SECOND_CHAN_NONE);

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed!");
    return;
  }

  memset(&peerInfo, 0, sizeof(peerInfo));
  memcpy(peerInfo.peer_addr, broadcastAddress, 11);
  peerInfo.channel = primary;
  peerInfo.encrypt = false;
  esp_now_add_peer(&peerInfo);

  Serial.println("ESP-NOW ready");

  // ================== BMP280 ==================
  delay(1000);
  bmp.begin(0x76);
  delay(1000);

  bmp.setSampling(
    Adafruit_BMP280::MODE_NORMAL,
    Adafruit_BMP280::SAMPLING_X1,
    Adafruit_BMP280::SAMPLING_X16,
    Adafruit_BMP280::FILTER_X16,
    Adafruit_BMP280::STANDBY_MS_500);

  // ================== Encoder Task ==================
  attachInterrupt(digitalPinToInterrupt(ROTARY_ENCODER_A_PIN), handleEncoderChange, CHANGE);

  PreviousCLK = digitalRead(ROTARY_ENCODER_A_PIN);
  PreviousDT = digitalRead(ROTARY_ENCODER_B_PIN);

  xTaskCreatePinnedToCore(readEncoderTask, "readEncoderTask", 10000, NULL, 1, NULL, 0);

  // ================== Startup Beeps ==================
  DoBeep();
  delay(200);
  DoBeep();

  // Initial temp read
  getTemp();
  State = "INITIALISING";

  String cmdE = "t5.txt=\"" + nowStr + "\"";
  sendCommandStat(cmdE.c_str());

  sendCommand("dim=100");
  DimActive = true;
  DimTimer = millis();

  delay(2000);
}

// ================== Encoder task ==================
void readEncoderTask(void* pvParameters) {
  for (;;) {
    if (encoderChanged) {
      encoderChanged = false;

      int currentCLK = digitalRead(ROTARY_ENCODER_A_PIN);
      int currentDT = digitalRead(ROTARY_ENCODER_B_PIN);

      if (PreviousCLK == 0 && currentCLK == 1) {
        if (currentDT == 0) {
          if (encoderValue > 0) encoderValue--;
        } else {
          if (encoderValue < 240) encoderValue++;
        }
      } else if (PreviousCLK == 1 && currentCLK == 0) {
        if (currentDT == 1) {
          if (encoderValue > 0) encoderValue--;
        } else {
          if (encoderValue < 121) encoderValue++;
        }
      }

      PreviousCLK = currentCLK;
      PreviousDT = currentDT;

      if (lastEncoderValue != encoderValue) {
        lastEncoderValue = encoderValue;
        DoBeep();
        sendCommand("dim=100");
        DimActive = true;
        DimTimer = millis();
        Serial.println(String(myData.Tgt));
      }
      manualOverride = true;
      manualOverrideTime = millis();
      
    }
    vTaskDelay(pdMS_TO_TICKS(1));
  }
}

// ================== Main Loop ==================
void loop() {
  server.handleClient();
  updateBeep();
  updateFade();


  // BMP280 read (non-blocking interval)
  static unsigned long lastTempRead = 0;
  if (millis() - lastTempRead > 5000) {
    lastTempRead = millis();
    float raw = bmp.readTemperature();
    CTemp = raw * Offsetvalue;
  }

  // Serial offset adjust
  if (Serial.available() > 0) {
    String input = Serial.readStringUntil('\n');
    Offsetvalue = input.toFloat();
    Serial.print("OffsetValue updated to: ");
    Serial.println(Offsetvalue, 4);
  }

  // Schedule check every 10s
  static unsigned long lastCheck = 0;
  if (millis() - lastCheck > 10000) {
    lastCheck = millis();
    evaluateSchedule();
  }

  // Nextion auto-dim
  if (DimActive && millis() - DimTimer >= 10000) {
    sendCommand("dim=0");
    DimActive = false;
  }

  // Nextion touch handler
  static String buffer = "";
  static uint8_t ffCount = 0;
  while (nextion.available()) {
    char c = nextion.read();

    if (c == 0xFF) {
      ffCount++;
      if (ffCount == 3) {
        buffer.trim();

        if (buffer.indexOf("b0") >= 0) {
          ScreenTouch = true;
          sendCommand("dim=100");
          DimActive = true;
          DimTimer = millis();
          Serial.println("TOUCHED");
        }

        buffer = "";
        ffCount = 0;
      }
    } else {
      ffCount = 0;
      buffer += c;
    }
  }

  // Periodic temp update
  unsigned long currentMillis = millis();
  if (currentMillis - lastExecutedMillis >= EXE_INTERVAL) {
    lastExecutedMillis = currentMillis;

    getTemp();

    String cmd = "t0.txt=\"" + String(CTemp, 1) + "\"";
    sendCommand(cmd.c_str());

    String cmd4 = "t4.txt=\"" + State + "\"";
    sendCommand(cmd4.c_str());

    String cmdF = "t5.txt=\"" + nowStr + "\"";
    sendCommandStat(cmdF.c_str());

    Serial.println(State);
    Serial.println("Current Time = " + nowStr);
  }

  // Encoder → Target display
  static unsigned long lastT1 = 0;
  if (millis() - lastT1 > 150) {
    lastT1 = millis();

    Target = round((encoderValue / 4.0) * 2) / 2.0;

    String cmd2 = "t1.txt=\"" + String(Target, 1) + "\"";
    sendCommand(cmd2.c_str());
  }
}
