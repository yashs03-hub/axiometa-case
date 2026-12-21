// AX22 DEPARTURE BOARD -- LIVE. Fetches real departures over the LAN.
//
// The companion to ax22_departure_board, which renders the same layout from
// placeholder data. That sketch stays as the offline layout proof; this one
// is the networked build. Both are kept: the placeholder sketch can prove the
// glass without a server, a WiFi network, or a single API request.
//
// The device is a thin renderer by design. It holds no API credentials, does
// no truncation, and decides nothing about pacing:
//
//   * `w` (columns) and `n` (departures) travel in the query string, so the
//     Mac does the truncating. No strncpy here on an untrusted length, and a
//     different panel is a query-string change rather than a reflash.
//   * `e` arrives as a finished string -- a clock time, "On time", or
//     "Cancelled" -- so the branching stays off the MCU.
//   * `age` is elapsed SECONDS, not a timestamp. The ESP32-S3 has no RTC and
//     no guaranteed NTP sync, so it cannot compute now - fetched_at itself.
//   * `next_refresh` is obeyed, not hard-coded, so changing pacing strategy
//     is a server edit rather than a 300 KB reflash.
//   * The ring comes from GET /stations at boot, so adding a station to the
//     server's ring needs no reflash either.
//
// Two modes. A SHORT press refreshes; a LONG press (>=600ms) switches between
// rail departures and aircraft overhead. A hidden control nobody can find is a
// control nobody uses, so the footer always names what a hold will do.
// In sky mode the knob changes search radius rather than going dead.
//
// Server:  rtt serve --host <lan-ip> --port 8765 --sky   (in the rtt-cli repo)
// Design:  rtt-cli:docs/superpowers/specs/2026-12-19-rtt-departure-board-proxy-design.md
//
// PIN MAPPING -- empirically established, not guessed. The AX22 convention is
// IO0=CS, IO1=RST, IO2=DC, NOT the conventional CS/DC/RST. Established by
// flashing a six-way permutation sweep and reading back which rendered.
// Do not "tidy" these into the obvious order; the obvious order is wrong.
//
//   Display  AX22-0034, ST7735S 160x80 IPS, PORT 1
//     CS = P1_IO0 = 4    RST = P1_IO1 = 3    DC = P1_IO2 = 2
//     SCLK = SCK = 14    MOSI = MOSI = 12   (shared bus)
//
//   Encoder  PORT 2:  A = P2_IO1 = 6   B = P2_IO2 = 5   SW = P2_IO0 = 7

#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <SPI.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

#include "secrets.h"

static const int8_t TFT_CS = 4, TFT_RST = 3, TFT_DC = 2;
static const int8_t PIN_SCLK = 14, PIN_MOSI = 12;
static const uint8_t ENC_A = 6, ENC_B = 5, ENC_SW = 7;

// Must match the column budget below, and is sent to the server so the
// truncation happens there.
static const int COL_W = 26;
static const int N_DEP = 4;

// Column budget, 26 chars:
//   0-4 booked | 5 gap | 6-12 expected | 13 gap | 14-23 destination | 24-25 platform
static const int COL_T = 0, COL_E = 6, COL_D = 14, COL_P = 24;

static const int MAX_RING = 32;
static const uint32_t LONG_PRESS_MS = 600;  // hold this long to switch mode

// Must match RADII_KM in rtt/board.py; the server snaps anything else to the
// nearest of these, so sending an unlisted value silently changes the radius.
static const int RADII[] = { 20, 40, 80, 160 };
static const int N_RADII = sizeof(RADII) / sizeof(RADII[0]);
// Must clear the server's worst case: an OpenSky fetch (~2s) plus a route
// batch that spends its whole 3s budget, plus slack. At 6000 the board gave
// up on perfectly good responses that were merely late.
static const uint32_t HTTP_TIMEOUT_MS = 12000;
static const uint32_t SETTLE_MS = 400;      // knob must rest before we fetch

SPIClass tftSPI(FSPI);
Adafruit_ST7735 tft(&tftSPI, TFT_CS, TFT_DC, TFT_RST);

struct Station { char crs[5]; char name[40]; };
static Station ring[MAX_RING];
static int ringCount = 0;

struct Dep { char t[8]; char e[12]; char d[28]; char p[4]; bool cancelled; };
static Dep deps[N_DEP];
static int depCount = 0;

static char boardName[40] = "";
static char boardAt[12] = "--:--:--";
static int  boardAge = 0;
static bool boardStale = false;
static int  nextRefresh = 120;
static bool haveBoard = false;
static char lastError[28] = "";

enum Mode { MODE_RAIL, MODE_SKY };
static Mode mode = MODE_RAIL;
static int radiusIdx = 1;            // 40 km

struct Ac { char cs[10]; char rt[10]; char fl[8]; char rng[8]; char vs[2]; };
static Ac acs[N_DEP];
static int acCount = 0;
static int skyCredits = -1;

static int idx = 0;

// ---- quadrature ---------------------------------------------------------
// Gray-code transition table. Counting edges on one channel cannot determine
// direction and drops steps when mechanical contacts bounce.
static const int8_t QTAB[16] = { 0,-1,+1,0, +1,0,0,-1, -1,0,0,+1, 0,+1,-1,0 };
static volatile int32_t qAccum = 0;
static volatile uint8_t qPrev = 0;
static volatile uint32_t swLast = 0;
static volatile uint32_t swDownAt = 0;
static volatile bool swShort = false;
static volatile bool swLong = false;

void IRAM_ATTR onQuad() {
  uint8_t s = (digitalRead(ENC_A) << 1) | digitalRead(ENC_B);
  qAccum += QTAB[(qPrev << 2) | s];
  qPrev = s;
}
// Both edges matter now: the falling edge starts the clock, the rising edge
// decides whether it was a tap or a hold. Reading only the press (as the
// earlier sketches do) cannot distinguish the two at all.
void IRAM_ATTR onSwitch() {
  uint32_t n = millis();
  if (digitalRead(ENC_SW) == LOW) {
    if (n - swLast < 40) return;              // debounce the press
    swLast = n;
    swDownAt = n;
  } else {
    if (swDownAt == 0) return;                // release without a clean press
    uint32_t held = n - swDownAt;
    swDownAt = 0;
    if (held < 40) return;                    // contact bounce, not a tap
    if (held >= LONG_PRESS_MS) swLong = true;
    else                      swShort = true;
  }
}

// ---- drawing ------------------------------------------------------------

static void at(int col, int y, const char *s, uint16_t colour) {
  tft.setTextSize(1);
  tft.setTextColor(colour);
  tft.setCursor(col * 6, y);
  tft.print(s);
}

static void splash(const char *line1, const char *line2, uint16_t colour) {
  tft.fillScreen(ST77XX_BLACK);
  at(0, 24, line1, colour);
  if (line2) at(0, 40, line2, 0x7BEF);
}

// A finished string from the server, so this only picks a colour for it.
static uint16_t statusColour(const Dep &d) {
  if (d.cancelled) return ST77XX_RED;
  // A bare clock time means a revised estimate; anything else is a status word.
  bool isClock = strlen(d.e) == 5 && isdigit((unsigned char)d.e[0]) && d.e[2] == ':';
  return isClock ? ST77XX_ORANGE : ST77XX_GREEN;
}

static void drawFooter() {
  char foot[32];
  if (lastError[0]) {
    at(0, 64, lastError, ST77XX_RED);
  } else if (boardStale) {
    snprintf(foot, sizeof foot, "STALE %ds old", boardAge);
    at(0, 64, foot, ST77XX_MAGENTA);
  } else {
    snprintf(foot, sizeof foot, "%s  +%ds", boardAt, boardAge);
    at(0, 64, foot, ST77XX_GREEN);
  }
  // Always name what a hold does -- this is the only affordance for it.
  if (mode == MODE_RAIL) {
    snprintf(foot, sizeof foot, "next %ds  hold=sky", nextRefresh);
  } else {
    snprintf(foot, sizeof foot, "%dkm c%d  hold=rail", RADII[radiusIdx], skyCredits);
  }
  at(0, 72, foot, 0x7BEF);
}

static void drawSky() {
  tft.fillScreen(ST77XX_BLACK);

  at(0, 0, "SKY", ST77XX_YELLOW);
  char hdr[24];
  snprintf(hdr, sizeof hdr, "%dkm  cs route km", RADII[radiusIdx]);
  at(4, 0, hdr, ST77XX_WHITE);
  snprintf(hdr, sizeof hdr, "%02d", acCount);
  at(24, 0, hdr, ST77XX_CYAN);
  tft.drawFastHLine(0, 10, 160, ST77XX_BLUE);

  if (!haveBoard) {
    at(0, 30, lastError[0] ? lastError : "fetching...", 0x7BEF);
  } else if (acCount == 0) {
    at(0, 30, "empty sky", 0x7BEF);
  } else {
    // 0-6 callsign | 8-14 route | 16-20 level | 22-24 range km | 25 trend
    //
    // Range replaced ground speed here. "Is it above me" is the question an
    // overhead board answers, and speed does not address it; speed is still in
    // the payload for the simulator, which has room for it.
    for (int i = 0; i < acCount && i < N_DEP; i++) {
      int y = 14 + i * 11;
      at(0,  y, acs[i].cs,  ST77XX_WHITE);
      at(8,  y, acs[i].rt,  ST77XX_YELLOW);
      at(16, y, acs[i].fl,  ST77XX_GREEN);
      at(22, y, acs[i].rng, ST77XX_ORANGE);
      at(25, y, acs[i].vs,  ST77XX_CYAN);
    }
  }

  tft.drawFastHLine(0, 60, 160, ST77XX_BLUE);
  drawFooter();
}

static void drawRail() {
  tft.fillScreen(ST77XX_BLACK);

  // header
  at(0, 0, ringCount ? ring[idx].crs : "---", ST77XX_YELLOW);
  char nm[17];
  strncpy(nm, boardName[0] ? boardName : (ringCount ? ring[idx].name : ""), 16);
  nm[16] = 0;
  at(4, 0, nm, ST77XX_WHITE);
  char pos[8];
  snprintf(pos, sizeof pos, "%02d/%d", idx + 1, ringCount);
  at(21, 0, pos, ST77XX_CYAN);
  tft.drawFastHLine(0, 10, 160, ST77XX_BLUE);

  // departures
  if (!haveBoard) {
    at(0, 30, lastError[0] ? lastError : "fetching...", 0x7BEF);
  } else if (depCount == 0) {
    at(0, 30, "no departures", 0x7BEF);
  } else {
    for (int i = 0; i < depCount && i < N_DEP; i++) {
      int y = 14 + i * 11;
      at(COL_T, y, deps[i].t, ST77XX_WHITE);
      at(COL_E, y, deps[i].e, statusColour(deps[i]));
      at(COL_D, y, deps[i].d, ST77XX_WHITE);
      at(COL_P, y, deps[i].p, ST77XX_CYAN);
    }
  }

  // footer
  tft.drawFastHLine(0, 60, 160, ST77XX_BLUE);
  drawFooter();
}

static void draw() {
  if (mode == MODE_SKY) drawSky();
  else                  drawRail();
}

static void lamp(uint8_t r, uint8_t g, uint8_t b) { neopixelWrite(RGB_LED, r, g, b); }

// ---- network ------------------------------------------------------------

static bool httpGet(const char *path, JsonDocument &doc) {
  if (WiFi.status() != WL_CONNECTED) {
    strncpy(lastError, "wifi down", sizeof lastError - 1);
    return false;
  }
  char url[128];
  snprintf(url, sizeof url, "http://%s:%d%s", BOARD_HOST, BOARD_PORT, path);

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(url)) {
    strncpy(lastError, "bad url", sizeof lastError - 1);
    return false;
  }
  int code = http.GET();
  if (code != 200) {
    // A non-200 is informative on its own: 404 means the CRS is off the ring,
    // 503 means re-auth or quota, 502 means upstream. Show the number.
    snprintf(lastError, sizeof lastError, "HTTP %d", code);
    http.end();
    return false;
  }
  DeserializationError err = deserializeJson(doc, http.getStream());
  http.end();
  if (err) {
    snprintf(lastError, sizeof lastError, "json: %s", err.c_str());
    return false;
  }
  lastError[0] = 0;
  return true;
}

// Ring comes from the server so adding a station needs no reflash.
static bool fetchRing() {
  JsonDocument doc;
  if (!httpGet("/stations", doc)) return false;

  JsonArray arr = doc["stations"].as<JsonArray>();
  ringCount = 0;
  for (JsonObject s : arr) {
    if (ringCount >= MAX_RING) break;
    strncpy(ring[ringCount].crs, s["crs"] | "", sizeof ring[0].crs - 1);
    ring[ringCount].crs[sizeof ring[0].crs - 1] = 0;
    strncpy(ring[ringCount].name, s["name"] | "", sizeof ring[0].name - 1);
    ring[ringCount].name[sizeof ring[0].name - 1] = 0;
    ringCount++;
  }
  Serial.printf("ring: %d stations from server\n", ringCount);
  return ringCount > 0;
}

static bool fetchBoard() {
  if (!ringCount) return false;
  char path[64];
  snprintf(path, sizeof path, "/board/%s?w=%d&n=%d", ring[idx].crs, COL_W, N_DEP);

  JsonDocument doc;
  if (!httpGet(path, doc)) return false;

  strncpy(boardName, doc["name"] | "", sizeof boardName - 1);
  boardName[sizeof boardName - 1] = 0;
  strncpy(boardAt, doc["at"] | "--:--:--", sizeof boardAt - 1);
  boardAt[sizeof boardAt - 1] = 0;
  boardAge = doc["age"] | 0;
  boardStale = doc["stale"] | false;
  nextRefresh = doc["next_refresh"] | 120;
  if (nextRefresh < 30) nextRefresh = 30;   // never hammer, whatever arrives

  depCount = 0;
  for (JsonObject d : doc["dep"].as<JsonArray>()) {
    if (depCount >= N_DEP) break;
    Dep &x = deps[depCount];
    strncpy(x.t, d["t"] | "", sizeof x.t - 1); x.t[sizeof x.t - 1] = 0;
    strncpy(x.e, d["e"] | "", sizeof x.e - 1); x.e[sizeof x.e - 1] = 0;
    strncpy(x.d, d["d"] | "", sizeof x.d - 1); x.d[sizeof x.d - 1] = 0;
    strncpy(x.p, d["p"] | "", sizeof x.p - 1); x.p[sizeof x.p - 1] = 0;
    x.cancelled = d["c"] | false;
    depCount++;
  }
  haveBoard = true;
  Serial.printf("[%02d/%d] %s  %d departures  age=%ds%s\n",
                idx + 1, ringCount, ring[idx].crs, depCount, boardAge,
                boardStale ? "  STALE" : "");
  return true;
}

static bool fetchSky() {
  char path[48];
  snprintf(path, sizeof path, "/sky?r=%d&n=%d", RADII[radiusIdx], N_DEP);

  JsonDocument doc;
  if (!httpGet(path, doc)) return false;

  strncpy(boardAt, doc["at"] | "--:--:--", sizeof boardAt - 1);
  boardAt[sizeof boardAt - 1] = 0;
  boardAge = doc["age"] | 0;
  boardStale = doc["stale"] | false;
  nextRefresh = doc["next_refresh"] | 240;
  if (nextRefresh < 30) nextRefresh = 30;
  skyCredits = doc["credits"] | -1;

  acCount = 0;
  for (JsonObject a : doc["ac"].as<JsonArray>()) {
    if (acCount >= N_DEP) break;
    Ac &x = acs[acCount];
    strncpy(x.cs,  a["cs"]  | "", sizeof x.cs  - 1); x.cs[sizeof x.cs - 1]   = 0;
    strncpy(x.rt,  a["rt"]  | "", sizeof x.rt  - 1); x.rt[sizeof x.rt - 1]   = 0;
    strncpy(x.fl,  a["fl"]  | "", sizeof x.fl  - 1); x.fl[sizeof x.fl - 1]   = 0;
    // Range without a unit: "km" is in the header, and the two columns it
    // would cost are the difference between fitting a route and not.
    int km = a["km"] | -1;
    if (km < 0) snprintf(x.rng, sizeof x.rng, "---");
    else        snprintf(x.rng, sizeof x.rng, "%d", km);
    strncpy(x.vs,  a["vs"]  | " ", sizeof x.vs  - 1); x.vs[sizeof x.vs - 1]   = 0;
    acCount++;
  }
  haveBoard = true;
  Serial.printf("[SKY %dkm] %d aircraft  credits=%d%s\n",
                RADII[radiusIdx], acCount, skyCredits,
                boardStale ? "  STALE" : "");
  return true;
}

static void refresh() {
  lamp(0, 0, 12);                   // blue while fetching
  bool ok = (mode == MODE_SKY) ? fetchSky() : fetchBoard();
  draw();
  if (!ok)             lamp(12, 0, 0);    // red    -- error, showing last good
  else if (boardStale) lamp(12, 0, 12);   // magenta-- stale fallback
  else                 lamp(0, 12, 0);    // green  -- fresh
}

// esp_wifi's reason codes distinguish failures that look identical from the
// outside: 15 and 202 mean the password was rejected, 201 means the AP was
// never seen, 203/204 mean it saw us and refused. Without this, a failed join
// is a guessing game between four very different problems.
static const char *wifiReason(uint8_t r) {
  switch (r) {
    case 1:   return "UNSPECIFIED";
    case 2:   return "AUTH_EXPIRE";
    case 4:   return "ASSOC_EXPIRE";
    case 6:   return "NOT_AUTHED";
    case 8:   return "ASSOC_LEAVE";
    case 15:  return "4WAY_HANDSHAKE_TIMEOUT -> wrong password";
    case 201: return "NO_AP_FOUND";
    case 202: return "AUTH_FAIL -> wrong password";
    case 203: return "ASSOC_FAIL";
    case 204: return "HANDSHAKE_TIMEOUT";
    case 205: return "CONNECTION_FAIL";
    default:  return "(see esp_wifi_types.h)";
  }
}

static void onWifiEvent(WiFiEvent_t e, WiFiEventInfo_t info) {
  if (e == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    uint8_t r = info.wifi_sta_disconnected.reason;
    Serial.printf("wifi: disconnected, reason %u %s\n", r, wifiReason(r));
  }
}

static bool connectWifi() {
  WiFi.mode(WIFI_STA);
  // Must fully stop any in-flight attempt first. Calling begin() while the
  // station is still connecting is refused outright ("sta is connecting,
  // cannot set config"), which made every retry after the first a no-op.
  WiFi.disconnect(true);
  delay(250);
  WiFi.setAutoReconnect(false);
  WiFi.onEvent(onWifiEvent, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("wifi: joining %s", WIFI_SSID);
  uint32_t until = millis() + 20000;
  while (WiFi.status() != WL_CONNECTED && millis() < until) {
    lamp(8, 4, 0);
    delay(250);
    lamp(0, 0, 0);
    delay(250);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() != WL_CONNECTED) {
    Serial.printf("wifi: FAILED, status %d (4=WL_CONNECT_FAILED, "
                  "6=WL_DISCONNECTED, 1=WL_NO_SSID_AVAIL)\n", WiFi.status());
    return false;
  }
  Serial.printf("wifi: %s  rssi %d dBm\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
  return true;
}

// ---- lifecycle ----------------------------------------------------------

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 2000) delay(10);

  Serial.println("\n##### AX22 DEPARTURE BOARD (LIVE) #####");
  Serial.printf("server : http://%s:%d\n", BOARD_HOST, BOARD_PORT);
  Serial.printf("asking : w=%d n=%d\n", COL_W, N_DEP);
  Serial.println("short press = refresh | hold 600ms = rail <-> sky");
  Serial.println("no API credentials on this device; the Mac holds them.");
  Serial.println("#######################################");

  tftSPI.begin(PIN_SCLK, -1, PIN_MOSI);
  tft.initR(INITR_MINI160x80);
  tft.setRotation(3);
  tft.invertDisplay(false);

  pinMode(ENC_A, INPUT_PULLUP);
  pinMode(ENC_B, INPUT_PULLUP);
  pinMode(ENC_SW, INPUT_PULLUP);
  qPrev = (digitalRead(ENC_A) << 1) | digitalRead(ENC_B);
  attachInterrupt(ENC_A, onQuad, CHANGE);
  attachInterrupt(ENC_B, onQuad, CHANGE);
  attachInterrupt(ENC_SW, onSwitch, CHANGE);

  splash("connecting wifi", WIFI_SSID, ST77XX_YELLOW);
  if (!connectWifi()) {
    splash("wifi failed", "check secrets.h", ST77XX_RED);
    lamp(16, 0, 0);
    return;                          // loop() retries
  }

  splash("fetching ring", BOARD_HOST, ST77XX_YELLOW);
  if (!fetchRing()) {
    splash("no server", lastError, ST77XX_RED);
    lamp(16, 0, 0);
    return;
  }

  refresh();
}

void loop() {
  static uint32_t lastFetch = 0, turnedAt = 0;
  static bool dirty = false;

  // No WiFi or no ring yet: keep trying rather than sitting dead.
  if (WiFi.status() != WL_CONNECTED) {
    delay(2000);
    if (connectWifi() && (ringCount || fetchRing())) refresh();
    return;
  }
  if (!ringCount) {
    delay(2000);
    if (fetchRing()) refresh();
    return;
  }

  // 4 quadrature counts per detent
  noInterrupts(); int32_t a = qAccum; interrupts();
  if (a >= 4 || a <= -4) {
    int steps = a / 4;
    noInterrupts(); qAccum -= steps * 4; interrupts();

    if (mode == MODE_SKY) {
      // The knob keeps a job in sky mode: it walks the radius set. Clamped
      // rather than wrapped, so spinning hard does not jump 160km -> 20km.
      radiusIdx += steps;
      if (radiusIdx < 0) radiusIdx = 0;
      if (radiusIdx >= N_RADII) radiusIdx = N_RADII - 1;
    } else {
      idx = (idx + steps) % ringCount;
      if (idx < 0) idx += ringCount;
    }

    // Redraw the header immediately so the knob feels live, but hold the
    // fetch until it settles -- otherwise spinning across the ring would fire
    // a request per detent and burn the daily budget in one turn.
    haveBoard = false;
    depCount = 0;
    boardName[0] = 0;
    strncpy(lastError, "...", sizeof lastError - 1);
    draw();
    turnedAt = millis();
    dirty = true;
    if (mode == MODE_SKY) Serial.printf("[SKY] radius %dkm\n", RADII[radiusIdx]);
    else Serial.printf("[%02d/%d] %s\n", idx + 1, ringCount, ring[idx].crs);
  }

  if (dirty && millis() - turnedAt > SETTLE_MS) {
    dirty = false;
    refresh();
    lastFetch = millis();
  }

  if (swLong) {
    swLong = false;
    swShort = false;                 // a hold must not also count as a tap
    mode = (mode == MODE_SKY) ? MODE_RAIL : MODE_SKY;
    haveBoard = false;
    depCount = acCount = 0;
    boardName[0] = 0;
    lastError[0] = 0;
    Serial.printf("  HOLD -> %s mode\n", mode == MODE_SKY ? "SKY" : "RAIL");
    draw();
    refresh();
    lastFetch = millis();
  }

  if (swShort) {
    swShort = false;
    Serial.printf("  PRESS -> refresh %s\n",
                  mode == MODE_SKY ? "sky" : ring[idx].crs);
    refresh();
    lastFetch = millis();
  }

  if (!dirty && millis() - lastFetch > (uint32_t)nextRefresh * 1000UL) {
    refresh();
    lastFetch = millis();
  }

  // Age ticks locally between fetches so the footer stays honest about how
  // old what you are reading is.
  static uint32_t lastTick = 0;
  if (haveBoard && millis() - lastTick > 1000) {
    lastTick = millis();
    boardAge++;
    tft.fillRect(0, 64, 160, 8, ST77XX_BLACK);
    char foot[32];
    if (boardStale) {
      snprintf(foot, sizeof foot, "STALE %ds old", boardAge);
      at(0, 64, foot, ST77XX_MAGENTA);
    } else {
      snprintf(foot, sizeof foot, "%s  +%ds", boardAt, boardAge);
      at(0, 64, foot, ST77XX_GREEN);
    }
  }

  delay(5);
}
