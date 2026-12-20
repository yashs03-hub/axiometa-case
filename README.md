# axiometa-case

Parametric enclosure generator for Axiometa Genesis Mini module layouts.
See docs/superpowers/specs/ for the design.

## `tools/` — AX22 bring-up sketches

Arduino sketches for the AX22 modules the enclosure is being designed around.
Their headers record the established pin mapping, which the vendor's own
product-page example gets wrong for this board.

| Sketch | What it does |
|---|---|
| `ax22_probe_v4` | Finds which modules are present. Cumulative latched edge counters, so a result does not depend on the operator pressing during the capture window |
| `ax22_lcd_bringup` | Six-way CS/DC/RST permutation sweep on Port 1; whichever ordering renders is the answer |
| `ax22_station_ring` | Encoder plus display end to end, Gray-code quadrature, 23-station ring |
| `ax22_departure_board` | Departure-board layout proof. Placeholder data, no network — proves the glass with no server and no API request |
| `ax22_departure_live` | The networked build: fetches real departures from `rtt serve` over the LAN |

**The pin mapping is counter-intuitive.** The AX22 display convention is
`IO0=CS, IO1=RST, IO2=DC` — not the conventional CS/DC/RST. It was established
empirically and cannot be inferred, so do not tidy it into the obvious order.

### Building

```sh
arduino-cli lib install ArduinoJson        # ax22_departure_live only
arduino-cli compile --fqbn esp32:esp32:axiometa_genesis_mini tools/<sketch>
arduino-cli upload -p /dev/cu.usbmodem11201 \
  --fqbn esp32:esp32:axiometa_genesis_mini tools/<sketch>
```

`ax22_departure_live` needs a `secrets.h` next to it — copy
`secrets.h.example` and fill in your network and the host running `rtt serve`.
**This repository is public**, so `secrets.h` is gitignored and no real SSID or
password may be committed.
