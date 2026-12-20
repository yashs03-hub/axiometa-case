// AX22 PROBE v4 -- Axiometa Genesis Mini (ESP32-S3)
//
// Purpose: resolve open question 1 of
//   rtt-cli:docs/superpowers/specs/2026-12-19-rtt-departure-board-proxy-design.md
// (in the rtt-cli repo, not this one) --
// are the encoder and LCD modules physically present and reachable?
//
// Why v4 exists. Probe v3 printed edges live, which meant a result only
// counted if the operator happened to be pressing during the window. Five
// runs produced "zero edges" that were really just empty windows -- the
// operator was away. v4 removes the timing coupling entirely:
//
//   1. Edge counts are CUMULATIVE and latched since boot. Press whenever;
//      the count is still there minutes later.
//   2. I2C is rescanned CONTINUOUSLY, not once at boot. The 0x08 responder
//      seen on 17/18 in early v3 runs and absent in later ones is
//      intermittent, and a boot-time scan can only ever miss it.
//   3. A summary table reprints every 5 s, so ONE read of the port at ANY
//      moment tells the whole story.
//   4. The RGB LED breathes, so the operator can confirm by eye that v4 is
//      the firmware actually running.

#include <Wire.h>

// ---- watched pins -------------------------------------------------------
// Excluded and why:
//   19,20     USB D-/D+        -- would drop the serial link
//   26..32    SPI flash        -- would crash the chip
//   35,36,37  possible PSRAM   -- ditto on octal parts
//   21        RGB_LED          -- we drive it
//   8,34,46   BAT_SENSE/STATUS/ENABLE -- onboard battery management, not
//             port pins, so no module can be sitting on them
static const uint8_t WATCH[] = {
  0, 1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18,
  33, 38, 39, 40, 41, 42, 43, 44, 45, 47, 48
};
static const int NW = sizeof(WATCH) / sizeof(WATCH[0]);

static uint8_t  lastLvl[NW];
static uint32_t edges[NW];        // cumulative, never reset
static uint32_t lastEdgeMs[NW];

// ---- candidate I2C buses ------------------------------------------------
// Pair 0 is the variant's real shared bus. The rest are each port's own IO
// pins, in case a module brings its own bus rather than using the shared one.
struct Bus { uint8_t sda, scl; const char *name; };
static const Bus BUSES[] = {
  { 10, 11, "SHARED (SDA=10 SCL=11)" },
  {  4,  3, "P1    (IO0=4  IO1=3 )" },
  {  7,  6, "P2    (IO0=7  IO1=6 )" },
  {  9, 16, "P3    (IO0=9  IO1=16)" },
  {  1, 17, "P4    (IO0=1  IO1=17)" },
  { 17, 18, "P4    (IO1=17 IO2=18)" },   // where v3 saw 0x08
};
static const int NB = sizeof(BUSES) / sizeof(BUSES[0]);

static uint32_t busHits[NB];      // cumulative successful scans per bus
static uint16_t busSeen[NB];      // bitmask of addresses 0x08..0x77 ever seen
static uint8_t  busLastAddr[NB];

static const char *pinLabel(uint8_t p) {
  switch (p) {
    case 4:  return "P1_IO0"; case 3:  return "P1_IO1"; case 2:  return "P1_IO2";
    case 7:  return "P2_IO0"; case 6:  return "P2_IO1"; case 5:  return "P2_IO2";
    case 9:  return "P3_IO0"; case 16: return "P3_IO1"; case 15: return "P3_IO2";
    case 1:  return "P4_IO0"; case 17: return "P4_IO1"; case 18: return "P4_IO2";
    case 10: return "SDA";    case 11: return "SCL";
    case 12: return "MOSI";   case 13: return "MISO";  case 14: return "SCK";
    case 45: return "USER_BUTTON  <<< CONTROL";
    default: return "-";
  }
}

static void armInputs() {
  for (int i = 0; i < NW; i++) {
    pinMode(WATCH[i], INPUT_PULLUP);
  }
  delay(20);
  for (int i = 0; i < NW; i++) {
    lastLvl[i] = digitalRead(WATCH[i]);
  }
}

// Poll every watched pin once and latch any change.
static void pollEdges() {
  for (int i = 0; i < NW; i++) {
    uint8_t v = digitalRead(WATCH[i]);
    if (v != lastLvl[i]) {
      lastLvl[i] = v;
      edges[i]++;
      lastEdgeMs[i] = millis();
    }
  }
}

// Scan one candidate bus, then hand the pins back to the edge watcher.
static void scanBus(int b) {
  Wire.end();
  Wire.begin(BUSES[b].sda, BUSES[b].scl, 50000);
  bool found = false;
  for (uint8_t a = 0x08; a <= 0x77; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      found = true;
      busLastAddr[b] = a;
      busSeen[b] |= (1 << ((a - 0x08) % 16));
      Serial.printf("  !! I2C HIT  bus=%s  addr=0x%02X  t=%lus\n",
                    BUSES[b].name, a, millis() / 1000);
    }
  }
  if (found) busHits[b]++;
  Wire.end();
  // restore both pins to the watcher
  pinMode(BUSES[b].sda, INPUT_PULLUP);
  pinMode(BUSES[b].scl, INPUT_PULLUP);
  delay(5);
  for (int i = 0; i < NW; i++) {
    if (WATCH[i] == BUSES[b].sda || WATCH[i] == BUSES[b].scl) {
      lastLvl[i] = digitalRead(WATCH[i]);   // don't count the scan as an edge
    }
  }
}

static void summary() {
  uint32_t total = 0;
  for (int i = 0; i < NW; i++) total += edges[i];

  Serial.println();
  Serial.println("================ AX22 PROBE v4 SUMMARY ================");
  Serial.printf("uptime %lus    TOTAL EDGES: %lu\n", millis() / 1000, total);

  Serial.println("-- pins with activity --");
  bool any = false;
  for (int i = 0; i < NW; i++) {
    if (edges[i]) {
      any = true;
      Serial.printf("  GPIO %-2u %-24s edges=%-6lu last=%lus ago  now=%u\n",
                    WATCH[i], pinLabel(WATCH[i]), edges[i],
                    (millis() - lastEdgeMs[i]) / 1000, lastLvl[i]);
    }
  }
  if (!any) Serial.println("  (none yet -- press the button / turn the knob)");

  Serial.println("-- I2C --");
  for (int b = 0; b < NB; b++) {
    if (busHits[b]) {
      Serial.printf("  %s  hits=%lu  lastAddr=0x%02X\n",
                    BUSES[b].name, busHits[b], busLastAddr[b]);
    }
  }
  bool anyBus = false;
  for (int b = 0; b < NB; b++) if (busHits[b]) anyBus = true;
  if (!anyBus) Serial.println("  (no responder on any candidate bus so far)");
  Serial.println("=======================================================");
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 2500) { delay(10); }

  Serial.println();
  Serial.println("########## AX22 PROBE v4 ##########");
  Serial.printf("chip  : %s rev %d | flash %.1f MB | PSRAM %.1f MB\n",
                ESP.getChipModel(), ESP.getChipRevision(),
                ESP.getFlashChipSize() / 1048576.0,
                ESP.getPsramSize() / 1048576.0);
  Serial.printf("watching %d GPIOs, scanning %d candidate I2C buses\n", NW, NB);
  Serial.println("Edge counts are CUMULATIVE -- press at ANY time, it latches.");
  Serial.println("###################################");

  armInputs();

  Serial.print("idle: ");
  for (int i = 0; i < NW; i++) Serial.printf("%u:%u ", WATCH[i], lastLvl[i]);
  Serial.println("\n");
  summary();
}

void loop() {
  static uint32_t lastScan = 0, lastSum = 0, lastBreath = 0;
  static int nextBus = 0;
  static uint8_t phase = 0;

  pollEdges();                      // hot path, every iteration

  uint32_t now = millis();

  // visible proof-of-life: breathe the RGB LED
  if (now - lastBreath >= 30) {
    lastBreath = now;
    phase += 2;
    uint8_t v = phase < 128 ? phase : (255 - phase);
    neopixelWrite(RGB_LED, 0, v / 6, v / 3);
  }

  // one bus per second, round-robin, so an intermittent device gets caught
  if (now - lastScan >= 1000) {
    lastScan = now;
    scanBus(nextBus);
    nextBus = (nextBus + 1) % NB;
  }

  if (now - lastSum >= 5000) {
    lastSum = now;
    summary();
  }
}
