// AX22 LCD BRING-UP -- Axiometa Genesis Mini (ESP32-S3)
// Module: AX22-0034, IPS LCD 0.96", ST7735S, 160x80, 4-wire SPI, in PORT 1.
//
// WHY A PERMUTATION SWEEP RATHER THAN A FIXED MAPPING
//
// The vendor's product-page example for AX22-0034 reads:
//     TFT_CS 1 / TFT_RST 14 / TFT_DC 41 / TFT_MOSI 11 / TFT_SCLK 13
// Those pins DO NOT correspond to the Genesis Mini. Checked against this
// board's own variants/axiometa_genesis_mini/pins_arduino.h:
//     MOSI=12 MISO=13 SCK=14 | SDA=10 SCL=11 | P1: IO0=4 IO1=3 IO2=2
// so the example's MOSI=11 is this board's SCL, its SCLK=13 is MISO, its
// RST=14 is SCK, and GPIO 41 is not a port pin at all. That example belongs
// to a different board in the family (Genesis One). Copying it verbatim
// would clock SPI out of the I2C pins and silently do nothing.
//
// What IS known for certain on a Genesis Mini with the module in Port 1:
//     SCLK -> SCK  = 14   (shared bus)
//     MOSI -> MOSI = 12   (shared bus)
//     CS, DC, RST  -> P1_IO0=4, P1_IO1=3, P1_IO2=2, in an UNKNOWN order.
//
// Three signals over three pins is six orderings. ST7735 has no practical
// read-back path here, so software cannot tell which is right -- but an eye
// can. This sweeps all six, ~5 s each, labelling every attempt on screen and
// over serial. Whichever one renders is the answer; report the number back.
//
// Permutation 1 is the conventional order (CS=IO0, DC=IO1, RST=IO2) and is
// the most likely to be correct, so it is tried first.

#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <SPI.h>

// Genesis Mini shared SPI
static const int8_t PIN_SCLK = 14;   // SCK
static const int8_t PIN_MOSI = 12;   // MOSI

// Port 1 IO pins
static const int8_t P1_0 = 4;
static const int8_t P1_1 = 3;
static const int8_t P1_2 = 2;

// Encoder, confirmed present in Port 2 by probe v4 capture
static const uint8_t ENC_A = 6;      // P2_IO1
static const uint8_t ENC_B = 5;      // P2_IO2
static const uint8_t ENC_SW = 7;     // P2_IO0, presumed push switch
static volatile uint32_t encEdges = 0;

struct Perm { int8_t cs, dc, rst; const char *desc; };
static const Perm PERMS[] = {
  { P1_0, P1_1, P1_2, "CS=IO0(4) DC=IO1(3) RST=IO2(2)" },   // conventional
  { P1_0, P1_2, P1_1, "CS=IO0(4) DC=IO2(2) RST=IO1(3)" },
  { P1_1, P1_0, P1_2, "CS=IO1(3) DC=IO0(4) RST=IO2(2)" },
  { P1_1, P1_2, P1_0, "CS=IO1(3) DC=IO2(2) RST=IO0(4)" },
  { P1_2, P1_0, P1_1, "CS=IO2(2) DC=IO0(4) RST=IO1(3)" },
  { P1_2, P1_1, P1_0, "CS=IO2(2) DC=IO1(3) RST=IO0(4)" },
};
static const int NP = sizeof(PERMS) / sizeof(PERMS[0]);

// Distinct colour per attempt, so the screen alone identifies the winner
static const uint16_t BG[] = {
  ST77XX_RED, ST77XX_GREEN, ST77XX_BLUE,
  ST77XX_YELLOW, ST77XX_MAGENTA, ST77XX_CYAN
};
static const char *BGNAME[] = { "RED", "GREEN", "BLUE", "YELLOW", "MAGENTA", "CYAN" };

SPIClass tftSPI(FSPI);

static void tryPerm(int i) {
  const Perm &p = PERMS[i];

  Serial.println();
  Serial.printf("---- ATTEMPT %d/%d ----\n", i + 1, NP);
  Serial.printf("  %s\n", p.desc);
  Serial.printf("  expect a solid %s screen reading \"%d\"\n", BGNAME[i], i + 1);

  tftSPI.end();
  tftSPI.begin(PIN_SCLK, -1, PIN_MOSI);

  Adafruit_ST7735 tft(&tftSPI, p.cs, p.dc, p.rst);
  tft.initR(INITR_MINI160x80);        // 160x80 variant, per the product page
  tft.setRotation(3);
  tft.invertDisplay(false);

  tft.fillScreen(BG[i]);

  // big attempt number, impossible to misread across the room
  tft.setTextColor(ST77XX_BLACK);
  tft.setTextSize(6);
  tft.setCursor(8, 18);
  tft.print(i + 1);

  tft.setTextSize(1);
  tft.setCursor(52, 20);
  tft.printf("CS=%d", p.cs);
  tft.setCursor(52, 34);
  tft.printf("DC=%d", p.dc);
  tft.setCursor(52, 48);
  tft.printf("RST=%d", p.rst);

  tft.setCursor(8, 68);
  tft.print("AX22-0034 P1");
}

void IRAM_ATTR onEnc() { encEdges++; }

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 2500) { delay(10); }

  Serial.println();
  Serial.println("##### AX22-0034 LCD BRING-UP (Port 1) #####");
  Serial.printf("chip   : %s rev %d\n", ESP.getChipModel(), ESP.getChipRevision());
  Serial.println("panel  : ST7735S 160x80 IPS, 4-wire SPI");
  Serial.printf("SPI    : SCLK=%d MOSI=%d (Genesis Mini shared bus)\n",
                PIN_SCLK, PIN_MOSI);
  Serial.println("sweep  : 6 CS/DC/RST orderings on P1 {4,3,2}, ~5s each");
  Serial.println();
  Serial.println(">>> WATCH THE SCREEN. Report the number that appears. <<<");
  Serial.println("###########################################");

  // keep the confirmed encoder live during the sweep
  pinMode(ENC_A, INPUT_PULLUP);
  pinMode(ENC_B, INPUT_PULLUP);
  pinMode(ENC_SW, INPUT_PULLUP);
  attachInterrupt(ENC_A, onEnc, CHANGE);
  attachInterrupt(ENC_B, onEnc, CHANGE);
  attachInterrupt(ENC_SW, onEnc, CHANGE);
}

void loop() {
  static int i = 0;
  static uint32_t cycle = 0;

  tryPerm(i);

  // hold the image, reporting encoder activity so both tracks stay visible
  uint32_t until = millis() + 5000;
  while (millis() < until) {
    neopixelWrite(RGB_LED, 0, (i % 2) ? 12 : 0, (i % 2) ? 0 : 12);
    delay(250);
  }

  i++;
  if (i >= NP) {
    i = 0;
    cycle++;
    Serial.printf("\n===== swept all %d orderings (cycle %lu). "
                  "encoder edges so far: %lu =====\n",
                  NP, cycle, encEdges);
    Serial.println("If the screen stayed dark through every attempt, the module "
                   "is not in P1, is unseated, or needs its backlight driven.");
  }
}
