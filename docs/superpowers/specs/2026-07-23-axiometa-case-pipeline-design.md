# Axiometa Genesis Mini — parametric case pipeline

**Date:** 2026-07-23
**Status:** design approved, pre-implementation

## 1. Goal

A repeatable pipeline. The user declares which AX22 modules sit in which of the
Genesis Mini's four ports; the pipeline emits a printable two-part enclosure as
both `.step` (editable B-rep) and `.stl` (mesh). Re-running with a different
module layout must produce a correct case with no hand-editing of geometry.

## 2. Inputs

### 2.1 Vendor CAD (authoritative geometry)
KiCad-exported STEP files, one per module, in `~/Downloads/Axiometa-CAD/`
(copied into the repo under `parts/`):

| File | Module | True envelope (mm) | Notes |
|------|--------|--------------------|-------|
| AX22-0003 | Rotary encoder / passthrough | 22.0 × 22.0 × 36.5 | tall central shaft, needs round hole + cap clearance |
| AX22-0011 | DHT11 temp/humidity | 22.0 × 22.4 × 23.5 | sensor grille faces up |
| AX22-0028 | RGB LED (5×5 WS2812) | 22.0 × 22.4 × 11.5 | low profile, light-transmissive window |
| AX22-0034 | 0.96" LCD | 30.6 × 22.0 × 11.7 | **glass overhangs +X beyond the 22 mm PCB** |
| Gen-Mini-Cage | Vendor bezel frame ("Quad Gen") | 58.4 sq × 8.8 | reference for the enclosure design language, **not** the board |

Shared module interface (verified from geometry): each module is a 22 mm PCB
with **4 corner mounting holes** and **downward-facing 5-pin headers**.
Components face +Z, pins face −Z, PCB centre = local origin (0,0).

### 2.2 Layout spec (user-facing surface)
`layout.yaml`:
```yaml
board: genesis-mini
ports:
  P1: AX22-0034   # LCD
  P2: AX22-0028   # RGB LED
  P3: empty
  P4: AX22-0011   # DHT11
```
The user edits this directly, or states the layout in words and the assistant
writes it.

## 3. Architecture

Five stages, each an independently testable unit:

```
layout.yaml ─▶ [1 parts]    load each AX22 STEP once; cache metadata
            ─▶ [2 place]    transform each module onto its board port anchor
            ─▶ [3 envelope] union placed solids → hull → parametric shell
            ─▶ [4 cut]      top windows from silhouette; side features from declared list
            ─▶ [5 export]   base.step / lid.step + base.stl / lid.stl
```

Design rule: **stage 3 (shell size) and stage 4 (cutouts) are decoupled.**
Changing the shell style never touches cutout logic; adding a module never
touches the shell. This is what lets the pipeline survive module/port swaps.

### 3.1 Stage 1 — parts
For each module STEP: import via CadQuery/OCP, resolve placements, compute:
- top silhouette (2D outline projected onto XY), used for the lid window;
- total height (+Z max) above the board plane;
- corner-hole positions (the 4 mounting holes), used for retention posts.

Metadata is cached keyed on file content hash — STEP import + tessellation is
the slow step; re-runs with a new layout are near-instant.

### 3.2 Stage 2 — place
Each module transforms from its local origin to a **board port anchor**. The
board frame is a 2×2 grid of anchors plus a USB-C edge. See §4.

### 3.3 Stage 3 — envelope
Union the placed module solids; take the outer hull in XY; offset by
`wall + clearance` to form the perimeter walls. Floor sits below the board on
standoffs (pins face down and need clearance underneath). Lid is a flat top
plane (flat-top v1).

### 3.4 Stage 4 — cut
- **Top windows:** each module's true top silhouette, offset outward by
  `clearance`, cut through the lid. Geometry-derived — no hand numbers. Covers
  the LCD overhang, encoder shaft, LED array automatically.
- **Side features:** a small declared list per module type for wall-facing
  features that a top-down silhouette cannot see (USB-C mouth, encoder knob
  height, buttons). Written once per module, reused forever. Schema:
  ```yaml
  AX22-0034:
    side_features:
      - {name: usb_c, edge: +x, offset_z: 2.0, w: 9.0, h: 3.5}
  ```

### 3.5 Stage 5 — export
Emit `base` and `lid` as both `.step` and `.stl` into `out/<layout-name>/`.

## 4. Board / port-grid model

The board is not in the vendor CAD, so the port grid is parameterised by four
quantities: `port_pitch_x`, `port_pitch_y`, the port-1 corner, and the USB-C
edge. Resolution plan:

1. **Provisional values** derived from the `Gen-Mini-Cage` inner geometry and
   the 22 mm module footprint (the 58.4 mm square frame bezels a 2×2 grid).
2. **Calibration coupon first.** The pipeline emits a thin plate carrying the 4
   port openings + USB-C slot (~5 min print). The user test-fits it on the real
   board and reports fit before any full shell is printed. This is the
   hardware equivalent of a failing test made to pass — it de-risks the pitch
   before committing filament and time to a full case.

`board.py` holds the four constants with the provisional values and a one-line
override, so a corrected pitch after the coupon test is a single edit.

## 5. Confirmed parameters

| Parameter | Value | Rationale |
|-----------|-------|-----------|
| Fastening | M2 self-tapping into printed posts | re-openable, no inserts; 3.0 mm boss, 1.6 mm pilot |
| Printer | FDM 0.4 mm nozzle | wall = 2.4 mm (6 perimeters) |
| Fit clearance | 0.3 mm | tuned for 0.4 mm FDM; exposed as a parameter |
| Lid | flat-top v1 | all modules face +Z; planar silhouette windows |

All four are module-independent parameters in a single `config.py`, retunable
after the first test print.

## 6. Outputs

```
out/<layout-name>/
  base.step  base.stl
  lid.step   lid.stl
  coupon.step coupon.stl      # calibration plate
```

## 7. Testing strategy

- **Per-stage unit tests** (pytest): stage 1 metadata against known module
  dimensions (e.g. AX22-0034 envelope = 30.6 × 22.0 × 11.7 ± tolerance);
  stage 2 placement math; stage 4 that each declared side-feature produces a
  through-hole in the shell.
- **Assembly assertions:** union has no gap larger than clearance; every module
  top silhouette is fully cleared by its window; screw posts do not intersect
  any module solid.
- **Print-verify:** calibration coupon before any full case; then a single-
  module case before a full 4-port case.

## 8. Project layout

```
axiometa-case/
  parts/                 # vendor STEP files (copied from ~/Downloads/Axiometa-CAD)
  src/axcase/
    parts.py             # stage 1
    place.py             # stage 2
    envelope.py          # stage 3
    cut.py               # stage 4
    export.py            # stage 5
    board.py             # port grid constants + calibration
    config.py            # print params (§5)
    modules.yaml         # per-module side-feature declarations
  layouts/               # user layout.yaml files
  out/                   # generated .step/.stl
  tests/
  docs/superpowers/specs/
```

## 9. Out of scope (v1) / future

- **Angled-front / desk-clock tilt** for the LCD — deferred to v2 as a shell
  parameter; would move windows onto a tilted plane.
- **Snap-fit or friction lids** — v1 is screws only.
- **Non-2×2 boards** — the grid model generalises but v1 targets the 4-port
  Genesis Mini.
- **Ventilation / cable strain relief** — added per-module later if needed.

## 10. Dependencies

CadQuery 2.8.0 + OCP 7.9.3.1 (already installed in the miniconda3 env). No new
dependencies. Optional: build123d for a friendlier API on the same kernel.
