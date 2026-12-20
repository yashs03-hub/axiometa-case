// AX22 DEPARTURE BOARD -- LAYOUT PROOF, PLACEHOLDER DATA
//
// *** THE DEPARTURES ON THIS SCREEN ARE NOT REAL. ***
// Nothing here talks to Realtime Trains. There is no WiFi, no HTTP client and
// no API call anywhere in this sketch, and `rtt serve` does not exist yet
// (rtt/board/ is unwritten). Every row is generated locally from the station
// index so the layout can be judged on real glass before the server is built.
// The footer says PLACEHOLDER permanently so this can never be mistaken for a
// live board.
//
// What it is actually for: validating section 7 of
//   rtt-cli:docs/superpowers/specs/2026-12-19-rtt-departure-board-proxy-design.md
// (in the rtt-cli repo, not this one). That
// section now claims w=26, n=4 for a 160x80 panel at the 6px base font. That
// is arithmetic, not evidence. This renders four rows at 26 columns so the
// claim can be checked by eye and corrected before any Python is written.
//
// Column budget, 26 chars:
//   0-4   booked time      "14:38"
//   5     gap
//   6-12  expected         "On time" / "14:41" / "CANCEL"
//   13    gap
//   14-23 destination      10 chars, truncated
//   24-25 platform         right-aligned
//
// Hardware, confirmed -- see section 2 of the spec. Do not reorder these.
//   Display AX22-0034 ST7735S 160x80, PORT 1: CS=4 RST=3 DC=2 SCLK=14 MOSI=12
//   Encoder PORT 2:                           A=6  B=5   SW=7

#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <SPI.h>

static const int8_t TFT_CS = 4, TFT_RST = 3, TFT_DC = 2;
static const int8_t PIN_SCLK = 14, PIN_MOSI = 12;
static const uint8_t ENC_A = 6, ENC_B = 5, ENC_SW = 7;

SPIClass tftSPI(FSPI);
Adafruit_ST7735 tft(&tftSPI, TFT_CS, TFT_DC, TFT_RST);

struct Station { const char *crs; const char *name; };
static const Station RING[] = {
  { "LEI", "Leicester" },                       { "LAN", "Lancaster" },
  { "BHM", "Birmingham New Street" },           { "NBR", "Narborough" },
  { "CBG", "Cambridge" },                       { "PRE", "Preston" },
  { "MAN", "Manchester Piccadilly" },           { "MCO", "Manchester Oxford Road" },
  { "EDB", "Edinburgh Waverley" },              { "GLC", "Glasgow Central" },
  { "EUS", "London Euston" },                   { "KGX", "London Kings Cross" },
  { "STP", "London St Pancras International" }, { "LST", "London Liverpool Street" },
  { "PAD", "London Paddington" },               { "VIC", "London Victoria" },
  { "WAT", "London Waterloo" },                 { "LBG", "London Bridge" },
  { "MYB", "London Marylebone" },               { "CHX", "London Charing Cross" },
  { "CST", "London Cannon Street" },            { "FST", "London Fenchurch Street" },
  { "BFR", "London Blackfriars" },
};
static const int NRING = sizeof(RING) / sizeof(RING[0]);

static const char *DESTS[] = {
  "Nottingham", "Sheffield", "Manchester", "Leeds", "Norwich",
  "Cardiff", "Bristol TM", "Glasgow C", "Edinburgh", "Brighton",
};

// quadrature, Gray-code table -- see station_ring sketch for rationale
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

static int idx = 0;
static uint32_t drawnAt = 0;

static void row(int slot, int y, const char *bt, const char *exp,
                const char *dest, const char *plat, uint16_t expCol) {
  tft.setTextSize(1);
  tft.setTextColor(ST77XX_WHITE);
  tft.setCursor(0, y);     tft.print(bt);                 // cols 0-4
  tft.setTextColor(expCol);
  tft.setCursor(6 * 6, y); tft.print(exp);                // cols 6-12
  tft.setTextColor(ST77XX_WHITE);
  char d[11];
  strncpy(d, dest, 10); d[10] = 0;
  tft.setCursor(14 * 6, y); tft.print(d);                 // cols 14-23
  tft.setTextColor(ST77XX_CYAN);
  tft.setCursor(24 * 6, y); tft.print(plat);              // cols 24-25
}

static void draw() {
  const Station &s = RING[idx];
  tft.fillScreen(ST77XX_BLACK);

  // header
  tft.setTextSize(1);
  tft.setTextColor(ST77XX_YELLOW);
  tft.setCursor(0, 0);  tft.print(s.crs);
  tft.setTextColor(ST77XX_WHITE);
  char nm[17]; strncpy(nm, s.name, 16); nm[16] = 0;
  tft.setCursor(4 * 6, 0); tft.print(nm);
  tft.setTextColor(ST77XX_CYAN);
  tft.setCursor(21 * 6, 0); tft.printf("%02d/%d", idx + 1, NRING);
  tft.drawFastHLine(0, 10, 160, ST77XX_BLUE);

  // four placeholder departures, derived from the index -- NOT real data
  for (int i = 0; i < 4; i++) {
    int mins = 38 + i * 17 + idx * 3;
    char bt[6], exp[8], plat[3];
    snprintf(bt, sizeof bt, "%02d:%02d", 14 + (mins / 60), mins % 60);

    uint16_t col = ST77XX_GREEN;
    int kind = (idx + i) % 4;
    if (kind == 0)      { snprintf(exp, sizeof exp, "On time"); }
    else if (kind == 1) { snprintf(exp, sizeof exp, "%02d:%02d",
                                   14 + (mins + 3) / 60, (mins + 3) % 60);
                          col = ST77XX_ORANGE; }
    else if (kind == 2) { snprintf(exp, sizeof exp, "CANCEL");
                          col = ST77XX_RED; }
    else                { snprintf(exp, sizeof exp, "On time"); }

    snprintf(plat, sizeof plat, "%d", 1 + ((idx + i) % 9));
    row(i, 14 + i * 11, bt, exp, DESTS[(idx * 3 + i) % 10], plat, col);
  }

  // footer -- permanent honesty marker
  tft.drawFastHLine(0, 60, 160, ST77XX_BLUE);
  tft.setTextColor(ST77XX_MAGENTA);
  tft.setTextSize(1);
  tft.setCursor(0, 64);
  tft.print("PLACEHOLDER - no API");
  tft.setTextColor(0x7BEF);
  tft.setCursor(0, 72);
  tft.print("w=26 n=4  turn=station");
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 2000) delay(10);

  Serial.println("\n##### AX22 DEPARTURE BOARD (LAYOUT PROOF) #####");
  Serial.println("*** DEPARTURES SHOWN ARE PLACEHOLDER, NOT REAL ***");
  Serial.println("no WiFi, no HTTP, no API call in this sketch.");
  Serial.println("purpose: judge w=26 n=4 from spec section 7 on real glass.");
  Serial.printf("display CS=%d RST=%d DC=%d SCLK=%d MOSI=%d | encoder A=%d B=%d SW=%d\n",
                TFT_CS, TFT_RST, TFT_DC, PIN_SCLK, PIN_MOSI, ENC_A, ENC_B, ENC_SW);
  Serial.println("###############################################");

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

  draw();
  Serial.printf("[%02d/%d] %s\n", idx + 1, NRING, RING[idx].crs);
}

void loop() {
  noInterrupts(); int32_t a = qAccum; interrupts();
  if (a >= 4 || a <= -4) {
    int steps = a / 4;
    noInterrupts(); qAccum -= steps * 4; interrupts();
    idx = (idx + steps) % NRING;
    if (idx < 0) idx += NRING;
    draw();
    Serial.printf("[%02d/%d] %s  %s\n", idx + 1, NRING, RING[idx].crs, RING[idx].name);
  }
  if (swPressed) {
    swPressed = false;
    Serial.printf("  PRESS -> would refresh %s (no API wired)\n", RING[idx].crs);
    tft.fillRect(0, 64, 160, 8, ST77XX_BLACK);
    tft.setTextColor(ST77XX_WHITE);
    tft.setTextSize(1);
    tft.setCursor(0, 64);
    tft.print("PRESS (no API yet)");
    drawnAt = millis();
  }
  if (drawnAt && millis() - drawnAt > 900) { drawnAt = 0; draw(); }
  delay(5);
}
