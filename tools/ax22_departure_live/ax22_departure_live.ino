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
// Server:  rtt serve --host <lan-ip> --port 8765   (in the rtt-cli repo)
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
static const uint32_t HTTP_TIMEOUT_MS = 6000;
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

static int idx = 0;

// ---- quadrature ---------------------------------------------------------
// Gray-code transition table. Counting edges on one channel cannot determine
// direction and drops steps when mechanical contacts bounce.
static const int8_t QTAB[16] = { 0,-1,+1,0, +1,0,0,-1, -1,0,0,+1, 0,+1,-1,0 };
static volatile int32_t qAccum = 0;
static volatile uint8_t qPrev = 0;
static volatile uint32_t swLast = 0;
static volatile bool swPressed = false;

void IRAM_ATTR onQuad() {
  uint8_t s = (digitalRead(ENC_A) << 1) | digitalRead(ENC_B);
  qAccum += QTAB[(qPrev << 2) | s];
  qPrev = s;
}
void IRAM_ATTR onSwitch() {
  uint32_t n = millis();
  if (n - swLast < 40) return;
  swLast = n;
  if (digitalRead(ENC_SW) == LOW) swPressed = true;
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

static void draw() {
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
  snprintf(foot, sizeof foot, "next %ds  press=refresh", nextRefresh);
  at(0, 72, foot, 0x7BEF);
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

static void refresh() {
  lamp(0, 0, 12);                   // blue while fetching
  bool ok = fetchBoard();
  draw();
  if (!ok)             lamp(12, 0, 0);    // red    -- error, showing last good
  else if (boardStale) lamp(12, 0, 12);   // magenta-- stale fallback
  else                 lamp(0, 12, 0);    // green  -- fresh
}

static bool connectWifi() {
  WiFi.mode(WIFI_STA);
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
    Serial.println("wifi: FAILED");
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
    idx = (idx + steps) % ringCount;
    if (idx < 0) idx += ringCount;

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
    Serial.printf("[%02d/%d] %s\n", idx + 1, ringCount, ring[idx].crs);
  }

  if (dirty && millis() - turnedAt > SETTLE_MS) {
    dirty = false;
    refresh();
    lastFetch = millis();
  }

  if (swPressed) {
    swPressed = false;
    Serial.printf("  PRESS -> refresh %s\n", ring[idx].crs);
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
