// AX22 STATION RING -- Axiometa Genesis Mini (ESP32-S3)
//
// The departure board of
//   rtt-cli:docs/superpowers/specs/2026-12-19-rtt-departure-board-proxy-design.md
// (that spec lives in the rtt-cli repo, not this one -- it is not duplicated
// here, so there is only ever one copy to drift), minus the network: the real
// 23-station ring from section 8, navigated with the real encoder, rendered
// on the real display. No WiFi, no API, no quota spent. It exists to prove
// the hardware half end to end so section 12's open questions can be closed.
//
// PIN MAPPING -- empirically established, not guessed.
// A six-way CS/DC/RST permutation sweep on Port 1 was flashed and the operator
// reported which ordering rendered. Attempt 2 won, so the AX22 convention is
// IO0=CS, IO1=RST, IO2=DC -- NOT the conventional IO0/IO1/IO2 = CS/DC/RST.
// Do not "tidy" these into the obvious order; the obvious order is wrong.
//
//   Display  AX22-0034, ST7735S 160x80 IPS, 4-wire SPI, PORT 1
//     CS   = P1_IO0 = 4      SCLK = SCK  = 14  (shared)
//     RST  = P1_IO1 = 3      MOSI = MOSI = 12  (shared)
//     DC   = P1_IO2 = 2
//
//   Encoder  PORT 2, confirmed by quadrature capture (6^ 5^ 6v 5v 6^ 5^)
//     A    = P2_IO1 = 6
//     B    = P2_IO2 = 5
//     SW   = P2_IO0 = 7
//
// The vendor's product-page example for AX22-0034 (CS=1 RST=14 DC=41 MOSI=11
// SCLK=13) is for a different board in the family and must not be used here --
// on a Genesis Mini those pins are SCL, MISO and SCK.

#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <SPI.h>

static const int8_t TFT_CS   = 4;    // P1_IO0
static const int8_t TFT_RST  = 3;    // P1_IO1
static const int8_t TFT_DC   = 2;    // P1_IO2
static const int8_t PIN_SCLK = 14;
static const int8_t PIN_MOSI = 12;

static const uint8_t ENC_A  = 6;     // P2_IO1
static const uint8_t ENC_B  = 5;     // P2_IO2
static const uint8_t ENC_SW = 7;     // P2_IO0

SPIClass tftSPI(FSPI);
Adafruit_ST7735 tft(&tftSPI, TFT_CS, TFT_DC, TFT_RST);

// Section 8 of the spec: encoder ring order, named stations then London termini
struct Station { const char *crs; const char *name; };
static const Station RING[] = {
  { "LEI", "Leicester" },
  { "LAN", "Lancaster" },
  { "BHM", "Birmingham New Street" },
  { "NBR", "Narborough" },
  { "CBG", "Cambridge" },
  { "PRE", "Preston" },
  { "MAN", "Manchester Piccadilly" },
  { "MCO", "Manchester Oxford Road" },
  { "EDB", "Edinburgh Waverley" },
  { "GLC", "Glasgow Central" },
  { "EUS", "London Euston" },
  { "KGX", "London Kings Cross" },
  { "STP", "London St Pancras International" },
  { "LST", "London Liverpool Street" },
  { "PAD", "London Paddington" },
  { "VIC", "London Victoria" },
  { "WAT", "London Waterloo" },
  { "LBG", "London Bridge" },
  { "MYB", "London Marylebone" },
  { "CHX", "London Charing Cross" },
  { "CST", "London Cannon Street" },
  { "FST", "London Fenchurch Street" },
  { "BFR", "London Blackfriars" },
};
static const int NRING = sizeof(RING) / sizeof(RING[0]);

// ---- quadrature decoding ------------------------------------------------
// Table-driven Gray-code decode. A naive "count edges on A" approach loses
// steps and cannot tell direction; this reads the 2-bit state transition and
// yields +1 / -1 / 0, rejecting the illegal double-transitions that mechanical
// contacts produce when they bounce.
static const int8_t QTAB[16] = {
   0, -1, +1,  0,
  +1,  0,  0, -1,
  -1,  0,  0, +1,
   0, +1, -1,  0
};
static volatile int32_t qAccum = 0;
static volatile uint8_t qPrev  = 0;
static volatile uint32_t swLast = 0;
static volatile bool swPressed = false;

void IRAM_ATTR onQuad() {
  uint8_t s = (digitalRead(ENC_A) << 1) | digitalRead(ENC_B);
  qAccum += QTAB[(qPrev << 2) | s];
  qPrev = s;
}

void IRAM_ATTR onSwitch() {
  uint32_t now = millis();
  if (now - swLast < 40) return;        // debounce
  swLast = now;
  if (digitalRead(ENC_SW) == LOW) swPressed = true;
}

static int idx = 0;
static bool flash = false;
static uint32_t flashUntil = 0;

static void draw() {
  const Station &s = RING[idx];

  tft.fillScreen(flash ? ST77XX_WHITE : ST77XX_BLACK);
  uint16_t fg = flash ? ST77XX_BLACK : ST77XX_WHITE;

  // position in the ring, top right
  tft.setTextSize(1);
  tft.setTextColor(flash ? ST77XX_BLACK : ST77XX_CYAN);
  tft.setCursor(112, 4);
  tft.printf("%02d/%02d", idx + 1, NRING);

  // CRS, the headline
  tft.setTextSize(4);
  tft.setTextColor(flash ? ST77XX_BLACK : ST77XX_YELLOW);
  tft.setCursor(6, 14);
  tft.print(s.crs);

  // station name, wrapped at 26 chars (160px / 6px per char at size 1)
  tft.setTextSize(1);
  tft.setTextColor(fg);
  const char *n = s.name;
  int len = strlen(n);
  if (len <= 26) {
    tft.setCursor(6, 52);
    tft.print(n);
  } else {
    int cut = 26;
    while (cut > 0 && n[cut] != ' ') cut--;
    if (cut == 0) cut = 26;
    char a[32];
    strncpy(a, n, cut); a[cut] = 0;
    tft.setCursor(6, 48); tft.print(a);
    tft.setCursor(6, 58); tft.print(n + cut + 1);
  }

  // footer
  tft.drawFastHLine(0, 69, 160, flash ? ST77XX_BLACK : ST77XX_BLUE);
  tft.setTextColor(flash ? ST77XX_BLACK : ST77XX_GREEN);
  tft.setCursor(6, 72);
  tft.print(flash ? "REFRESH" : "turn=select  press=refresh");
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 2000) { delay(10); }

  Serial.println();
  Serial.println("##### AX22 STATION RING #####");
  Serial.println("display: AX22-0034 ST7735S 160x80, PORT 1");
  Serial.printf("  CS=%d(P1_IO0) RST=%d(P1_IO1) DC=%d(P1_IO2) SCLK=%d MOSI=%d\n",
                TFT_CS, TFT_RST, TFT_DC, PIN_SCLK, PIN_MOSI);
  Serial.printf("encoder: PORT 2  A=%d B=%d SW=%d\n", ENC_A, ENC_B, ENC_SW);
  Serial.printf("ring   : %d stations\n", NRING);
  Serial.println("#############################");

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
  Serial.printf("[%02d/%d] %s  %s\n", idx + 1, NRING, RING[idx].crs, RING[idx].name);
}

void loop() {
  static uint32_t lastBeat = 0;

  // 4 quadrature counts per detent on a detented encoder
  noInterrupts();
  int32_t a = qAccum;
  interrupts();

  if (a >= 4 || a <= -4) {
    int steps = a / 4;
    noInterrupts();
    qAccum -= steps * 4;
    interrupts();

    idx = (idx + steps) % NRING;
    if (idx < 0) idx += NRING;          // wrap, per spec section 8
    draw();
    Serial.printf("[%02d/%d] %s  %s\n", idx + 1, NRING,
                  RING[idx].crs, RING[idx].name);
  }

  if (swPressed) {
    swPressed = false;
    flash = true; flashUntil = millis() + 220;
    draw();
    Serial.printf("  PRESS -> refresh %s\n", RING[idx].crs);
  }
  if (flash && millis() > flashUntil) {
    flash = false;
    draw();
  }

  if (millis() - lastBeat >= 2000) {
    lastBeat = millis();
    neopixelWrite(RGB_LED, 0, 6, 2);
    delay(20);
    neopixelWrite(RGB_LED, 0, 0, 0);
  }
}
