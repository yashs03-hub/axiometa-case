// AX22 WIFI SCAN -- diagnostic for a failed join on ax22_departure_live.
//
// The ESP32-S3 radio is 2.4 GHz ONLY. A 5 GHz network is not "weak" or
// "misconfigured" from the board's point of view, it is invisible: the scan
// returns nothing for it, which looks identical to a wrong password if you are
// only reading the join result. This sketch separates those two cases.
//
// It RESCANS AND REPRINTS every 8 seconds, so one read of the port at any
// moment tells the whole story. Printing a verdict once in setup() makes the
// result depend on the operator listening at the right instant -- the exact
// mistake probe_v3 made with live edge counts, and v4 fixed with latching.
//
// It prints the target SSID's visibility, RSSI, channel and auth mode without
// printing any network's name -- the target shows as <target>, everything else
// as other-N -- so a diagnostic log carries no identifying information.

#include <WiFi.h>
#include "secrets.h"

static const char *authName(wifi_auth_mode_t m) {
  switch (m) {
    case WIFI_AUTH_OPEN:            return "open";
    case WIFI_AUTH_WEP:             return "WEP";
    case WIFI_AUTH_WPA_PSK:         return "WPA";
    case WIFI_AUTH_WPA2_PSK:        return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-ent";
    case WIFI_AUTH_WPA3_PSK:        return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/WPA3";
    default:                        return "?";
  }
}

static void scan() {
  Serial.println("\n##### AX22 WIFI SCAN #####");
  Serial.println("radio: ESP32-S3, 2.4 GHz only -- 5 GHz networks cannot appear below");

  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true);
  delay(200);

  int n = WiFi.scanNetworks(/*async=*/false, /*show_hidden=*/true);
  Serial.printf("networks visible: %d\n", n);

  bool found = false;
  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    bool isTarget = (ssid == WIFI_SSID);
    if (isTarget) found = true;
    Serial.printf("  %-9s rssi %4d dBm  ch %2d  %-10s %s\n",
                  isTarget ? "<target>" : "other",
                  WiFi.RSSI(i), WiFi.channel(i), authName(WiFi.encryptionType(i)),
                  ssid.length() == 0 ? "(hidden)" : "");
  }

  Serial.println();
  if (found) {
    Serial.println("VERDICT: the target SSID IS visible on 2.4 GHz.");
    Serial.println("  So a failed join is credentials, auth mode, or AP client limits --");
    Serial.println("  not the band. Check the password and whether the AP is WPA3-only.");
  } else {
    Serial.println("VERDICT: the target SSID is NOT visible to this radio.");
    Serial.println("  Most likely it is 5 GHz only, or its 2.4 GHz band is disabled,");
    Serial.println("  or the name differs (case and spaces are significant).");
    Serial.println("  Enable 2.4 GHz on the AP, or join a 2.4 GHz guest network.");
  }
  Serial.println("##########################");
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 2500) delay(10);
  scan();
}

void loop() {
  neopixelWrite(RGB_LED, 0, 6, 6);
  delay(400);
  neopixelWrite(RGB_LED, 0, 0, 0);
  delay(400);
  static uint32_t last = 0;
  if (millis() - last > 8000) { last = millis(); scan(); }
}
