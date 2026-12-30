#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include "webpage.h"

// ============================ CONFIG =======================================

// ---- WiFi hotspot ----
const char* AP_SSID = "TestBench";
const char* AP_PASS = "testbench";       // at least 8 characters

// ---- Pins ----
const int PIN_MOTOR_L   = 25;
const int PIN_MOTOR_R   = 26;
const int PIN_DRV_SLEEP = 27;              // set to -1 if not connected
const int PIN_BTN[4]    = {16, 17, 18, 19}; // profile 1, 2, 3, manual
const int PIN_POT       = 34;
const int PIN_LED       = 2;
const int PIN_BTN_LED[4] = {21, 22, 23, 33}; // LEDs for profile 1, 2, 3, manual

// ---- Motor PWM ----
const uint32_t PWM_FREQ = 20000;           // 20 kHz = inaudible PWM whine
const uint8_t  PWM_BITS = 10;
const uint32_t PWM_MAX  = (1UL << PWM_BITS) - 1;

// Duty limits, in percent of the PWM range. "0-100 %" in profiles is mapped
// onto MIN_PCT..MAX_PCT so that 1 % already spins and 100 % never overdrives.
//   MIN_PCT: duty just above where a running motor stalls, so 1 % keeps it
//            turning. Measured on 5 V: large stalls < 59.5 %, small < 58 %.
//   KICK_PCT: duty used for a short start pulse from rest - a bit above the
//            measured start-from-rest duty (large 69 %, small 60 %).
//            Only used when it is higher than the requested level.
//   MAX_PCT: top of the range. Watch motor temperature on long runs at 100 %;
//            lower this if a motor gets more than warm.
const uint8_t  MAX_PCT[2]  = {85, 85};     // left (large), right (small)
const uint8_t  MIN_PCT[2]  = {62, 60};     // left (large), right (small)
const uint8_t  KICK_PCT[2] = {78, 68};     // left (large), right (small)
const uint16_t KICK_MS     = 80;           // start pulse length

// ---- Inputs ----
const uint16_t DEBOUNCE_MS  = 30;
const uint8_t  POT_DEADBAND = 3;           // pot below this % = motor off

// ---- Profiles ----
const int     NUM_PROFILES    = 3;
const int     MAX_STEPS       = 20;
const uint8_t PROFILE_VERSION = 1;         // bump if Profile struct changes

// ============================ TYPES & STATE ================================

struct Step {
  uint8_t  left;    // 0-100 %
  uint8_t  right;   // 0-100 %
  uint32_t ms;      // step duration
};

struct Profile {
  char    name[24];
  uint8_t repeats;  // how many times to run the step list; 0 = loop forever
  uint8_t stepCount;
  Step    steps[MAX_STEPS];
};

struct Motor {
  int      pin;
  uint8_t  target;      // requested level 0-100 %
  uint8_t  lastTarget;
  uint32_t kickUntil;
  uint32_t lastDuty;
};

struct Button {
  int      pin;
  bool     stable;
  bool     lastRead;
  uint32_t changedAt;
};

enum Mode { MODE_IDLE, MODE_PROFILE, MODE_MANUAL };

Profile profiles[NUM_PROFILES];
Motor   motors[2] = { {PIN_MOTOR_L, 0, 0, 0, 0}, {PIN_MOTOR_R, 0, 0, 0, 0} };
Button  buttons[4];

Mode     mode          = MODE_IDLE;
int      activeProfile = -1;
int      stepIndex     = 0;
int      repeatsDone   = 0;
uint32_t stepStart     = 0;
uint8_t  manualMotor   = 0;   // 0 = left, 1 = right, 2 = both
uint8_t  potPct        = 0;
float    potFiltered   = 0;

WebServer   server(80);
DNSServer   dns;
Preferences prefs;

// ============================ MOTORS =======================================

uint32_t pctToDuty(int motor, uint8_t pct) {
  if (pct == 0) return 0;
  if (pct > 100) pct = 100;
  uint32_t scaled = MIN_PCT[motor] + (uint32_t)pct * (MAX_PCT[motor] - MIN_PCT[motor]) / 100;
  return scaled * PWM_MAX / 100;
}

void setMotor(int i, uint8_t pct) {
  motors[i].target = pct > 100 ? 100 : pct;
}

// Applies targets to PWM, adding a short kick when a motor starts from rest.
void updateMotors() {
  uint32_t now = millis();
  for (int i = 0; i < 2; i++) {
    Motor &m = motors[i];
    if (m.lastTarget == 0 && m.target > 0) m.kickUntil = now + KICK_MS;
    m.lastTarget = m.target;

    uint32_t duty = pctToDuty(i, m.target);
    if (m.target > 0 && (int32_t)(m.kickUntil - now) > 0) {
      uint32_t kickDuty = (uint32_t)KICK_PCT[i] * PWM_MAX / 100;
      if (kickDuty > duty) duty = kickDuty;   // never kick below the target
    }

    if (duty != m.lastDuty) {
      ledcWrite(m.pin, duty);
      m.lastDuty = duty;
    }
  }
}

// ============================ PROFILES (storage) ===========================

void setDefaultProfile(int id) {
  Profile &p = profiles[id];
  memset(&p, 0, sizeof(Profile));
  switch (id) {
    case 0:  // ramp up on the large motor
      strcpy(p.name, "Ramp (left)");
      p.repeats = 1;
      for (int k = 0; k < 5; k++) p.steps[p.stepCount++] = { (uint8_t)(20 * (k + 1)), 0, 5000 };
      break;
    case 1:  // low vs high frequency
      strcpy(p.name, "Left vs right");
      p.repeats = 1;
      p.steps[p.stepCount++] = { 70, 0, 10000 };
      p.steps[p.stepCount++] = { 0, 0, 2000 };
      p.steps[p.stepCount++] = { 0, 70, 10000 };
      break;
    default: // on/off pulses
      strcpy(p.name, "Pulses");
      p.repeats = 10;
      p.steps[p.stepCount++] = { 100, 0, 1000 };
      p.steps[p.stepCount++] = { 0, 0, 1000 };
      break;
  }
}

void saveProfile(int id) {
  char key[4];
  snprintf(key, sizeof(key), "p%d", id);
  prefs.putBytes(key, &profiles[id], sizeof(Profile));
}

void loadProfiles() {
  prefs.begin("bench", false);
  bool fresh = prefs.getUChar("ver", 0) != PROFILE_VERSION;
  for (int i = 0; i < NUM_PROFILES; i++) {
    char key[4];
    snprintf(key, sizeof(key), "p%d", i);
    if (fresh || prefs.getBytesLength(key) != sizeof(Profile)) {
      setDefaultProfile(i);
      saveProfile(i);
    } else {
      prefs.getBytes(key, &profiles[i], sizeof(Profile));
    }
  }
  prefs.putUChar("ver", PROFILE_VERSION);
}

// ============================ RUN MODES ====================================

void stopAll() {
  mode = MODE_IDLE;
  activeProfile = -1;
  setMotor(0, 0);
  setMotor(1, 0);
  Serial.println("Stopped");
}

void applyStep() {
  const Step &s = profiles[activeProfile].steps[stepIndex];
  setMotor(0, s.left);
  setMotor(1, s.right);
  stepStart = millis();
}

void startProfile(int id) {
  if (id < 0 || id >= NUM_PROFILES || profiles[id].stepCount == 0) return;
  stopAll();
  mode = MODE_PROFILE;
  activeProfile = id;
  stepIndex = 0;
  repeatsDone = 0;
  applyStep();
  Serial.printf("Running profile %d: %s\n", id + 1, profiles[id].name);
}

void startManual(uint8_t motor) {
  stopAll();
  manualMotor = motor > 2 ? 0 : motor;
  mode = MODE_MANUAL;
  Serial.printf("Manual mode, motor %d\n", manualMotor);
}

void updateProfile() {
  if (mode != MODE_PROFILE) return;
  const Profile &p = profiles[activeProfile];
  if (millis() - stepStart < p.steps[stepIndex].ms) return;

  stepIndex++;
  if (stepIndex >= p.stepCount) {
    stepIndex = 0;
    repeatsDone++;
    if (p.repeats != 0 && repeatsDone >= p.repeats) {
      Serial.println("Profile finished");
      stopAll();
      return;
    }
  }
  applyStep();
}

void updateManual() {
  if (mode != MODE_MANUAL) return;
  setMotor(0, (manualMotor == 0 || manualMotor == 2) ? potPct : 0);
  setMotor(1, (manualMotor == 1 || manualMotor == 2) ? potPct : 0);
}

// ============================ INPUTS =======================================

void onButtonPress(int i) {
  if (i < 3) {
    if (mode == MODE_PROFILE && activeProfile == i) stopAll();
    else startProfile(i);
  } else {
    if (mode == MODE_MANUAL) stopAll();
    else startManual(manualMotor);
  }
}

void updateButtons() {
  uint32_t now = millis();
  for (int i = 0; i < 4; i++) {
    Button &b = buttons[i];
    bool r = digitalRead(b.pin);
    if (r != b.lastRead) { b.lastRead = r; b.changedAt = now; }
    if (now - b.changedAt > DEBOUNCE_MS && r != b.stable) {
      b.stable = r;
      if (r == LOW) onButtonPress(i);   // pressed (active low)
    }
  }
}

void readPot() {
  static uint32_t last = 0;
  if (millis() - last < 20) return;
  last = millis();
  potFiltered += (analogRead(PIN_POT) - potFiltered) * 0.2f;   // smoothing
  int pct = (int)(potFiltered * 100.0f / 4095.0f + 0.5f);
  potPct = pct < POT_DEADBAND ? 0 : (pct > 100 ? 100 : pct);
}

void updateLed() {
  // Onboard status LED: off idle, on during a profile, blinking in manual
  if (mode == MODE_IDLE)         digitalWrite(PIN_LED, LOW);
  else if (mode == MODE_PROFILE) digitalWrite(PIN_LED, HIGH);
  else                           digitalWrite(PIN_LED, (millis() / 300) % 2);

  // Button LEDs: the running profile's LED, or the manual LED, is on
  for (int i = 0; i < 3; i++)
    digitalWrite(PIN_BTN_LED[i], (mode == MODE_PROFILE && activeProfile == i) ? HIGH : LOW);
  digitalWrite(PIN_BTN_LED[3], mode == MODE_MANUAL ? HIGH : LOW);
}

// ============================ WEB ==========================================

const char* modeName() {
  switch (mode) {
    case MODE_PROFILE: return "profile";
    case MODE_MANUAL:  return "manual";
    default:           return "idle";
  }
}

void handleRoot() {
  server.send_P(200, "text/html", INDEX_HTML);
}

void handleStatus() {
  char buf[200];
  snprintf(buf, sizeof(buf),
    "{\"mode\":\"%s\",\"profile\":%d,\"step\":%d,\"repeat\":%d,"
    "\"left\":%d,\"right\":%d,\"pot\":%d,\"manualMotor\":%d}",
    modeName(), activeProfile, stepIndex, repeatsDone,
    motors[0].target, motors[1].target, potPct, manualMotor);
  server.send(200, "application/json", buf);
}

void handleGetProfiles() {
  String j = "{\"maxSteps\":" + String(MAX_STEPS) + ",\"profiles\":[";
  for (int i = 0; i < NUM_PROFILES; i++) {
    const Profile &p = profiles[i];
    if (i) j += ',';
    j += "{\"name\":\"" + String(p.name) + "\",\"repeats\":" + String(p.repeats) + ",\"steps\":[";
    for (int k = 0; k < p.stepCount; k++) {
      if (k) j += ',';
      j += "{\"l\":" + String(p.steps[k].left) + ",\"r\":" + String(p.steps[k].right) +
           ",\"ms\":" + String(p.steps[k].ms) + "}";
    }
    j += "]}";
  }
  j += "]}";
  server.send(200, "application/json", j);
}

// POST /api/profiles  fields: id, name, repeats, steps="L,R,ms;L,R,ms;..."
void handleSaveProfile() {
  if (!server.hasArg("id") || !server.hasArg("steps")) {
    server.send(400, "text/plain", "missing id or steps");
    return;
  }
  int id = server.arg("id").toInt();
  if (id < 0 || id >= NUM_PROFILES) {
    server.send(400, "text/plain", "bad id");
    return;
  }

  Profile p;
  memset(&p, 0, sizeof(Profile));

  // Name: keep printable characters that are safe inside JSON/HTML
  String name = server.arg("name");
  int n = 0;
  for (unsigned int c = 0; c < name.length() && n < (int)sizeof(p.name) - 1; c++) {
    char ch = name[c];
    if (ch >= 32 && ch < 127 && ch != '"' && ch != '\\' && ch != '<' && ch != '>') p.name[n++] = ch;
  }
  if (n == 0) snprintf(p.name, sizeof(p.name), "Profile %d", id + 1);

  p.repeats = (uint8_t)constrain(server.arg("repeats").toInt(), 0L, 255L);

  String s = server.arg("steps");
  int start = 0;
  while (start < (int)s.length() && p.stepCount < MAX_STEPS) {
    int end = s.indexOf(';', start);
    if (end < 0) end = s.length();
    String item = s.substring(start, end);
    int c1 = item.indexOf(',');
    int c2 = item.indexOf(',', c1 + 1);
    if (c1 > 0 && c2 > c1) {
      Step st;
      st.left  = (uint8_t)constrain(item.substring(0, c1).toInt(), 0L, 100L);
      st.right = (uint8_t)constrain(item.substring(c1 + 1, c2).toInt(), 0L, 100L);
      st.ms    = (uint32_t)constrain(item.substring(c2 + 1).toInt(), 50L, 3600000L);
      p.steps[p.stepCount++] = st;
    }
    start = end + 1;
  }
  if (p.stepCount == 0) {
    server.send(400, "text/plain", "no valid steps");
    return;
  }

  if (mode == MODE_PROFILE && activeProfile == id) stopAll();
  profiles[id] = p;
  saveProfile(id);
  Serial.printf("Saved profile %d (%d steps)\n", id + 1, p.stepCount);
  server.send(200, "text/plain", "ok");
}

void handleRun() {
  int id = server.hasArg("id") ? server.arg("id").toInt() : -1;
  if (id < 0 || id >= NUM_PROFILES || profiles[id].stepCount == 0) {
    server.send(400, "text/plain", "bad id");
    return;
  }
  startProfile(id);
  server.send(200, "text/plain", "ok");
}

void handleStop() {
  stopAll();
  server.send(200, "text/plain", "ok");
}

void handleManual() {
  uint8_t m = server.hasArg("motor") ? (uint8_t)server.arg("motor").toInt() : manualMotor;
  startManual(m);
  server.send(200, "text/plain", "ok");
}

// Anything unknown (incl. phone captive-portal checks) -> redirect to the page
void handleNotFound() {
  server.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/", true);
  server.send(302, "text/plain", "");
}

void setupWeb() {
  server.on("/",             HTTP_GET,  handleRoot);
  server.on("/api/status",   HTTP_GET,  handleStatus);
  server.on("/api/profiles", HTTP_GET,  handleGetProfiles);
  server.on("/api/profiles", HTTP_POST, handleSaveProfile);
  server.on("/api/run",      HTTP_POST, handleRun);
  server.on("/api/stop",     HTTP_POST, handleStop);
  server.on("/api/manual",   HTTP_POST, handleManual);
  server.onNotFound(handleNotFound);
  server.begin();
}

// ============================ SETUP / LOOP =================================

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\nVibration test bench starting");

  // Motors off first thing
  for (int i = 0; i < 2; i++) {
    ledcAttach(motors[i].pin, PWM_FREQ, PWM_BITS);
    ledcWrite(motors[i].pin, 0);
  }
  if (PIN_DRV_SLEEP >= 0) {
    pinMode(PIN_DRV_SLEEP, OUTPUT);
    digitalWrite(PIN_DRV_SLEEP, HIGH);   // PS high = driver boards awake
  }

  for (int i = 0; i < 4; i++) {
    buttons[i] = { PIN_BTN[i], HIGH, HIGH, 0 };
    pinMode(PIN_BTN[i], INPUT_PULLUP);
  }
  pinMode(PIN_LED, OUTPUT);
  for (int i = 0; i < 4; i++) {
    pinMode(PIN_BTN_LED[i], OUTPUT);
    digitalWrite(PIN_BTN_LED[i], LOW);
  }
  analogReadResolution(12);
  potFiltered = analogRead(PIN_POT);

  loadProfiles();

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  delay(100);
  IPAddress ip = WiFi.softAPIP();
  dns.start(53, "*", ip);   // captive portal: every hostname -> us
  setupWeb();

  Serial.printf("WiFi \"%s\" up, open http://%s\n", AP_SSID, ip.toString().c_str());
}

void loop() {
  dns.processNextRequest();
  server.handleClient();
  updateButtons();
  readPot();
  updateProfile();
  updateManual();
  updateMotors();
  updateLed();
}
