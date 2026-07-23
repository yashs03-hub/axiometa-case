# Axiometa Case Pipeline Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A pipeline that turns a declared `(module → port)` layout into a printable two-part Genesis Mini enclosure, exported as `.step` and `.stl`.

**Architecture:** Five decoupled stages (parts → place → envelope → cut → export) built on CadQuery/OCP. Module geometry is read from vendor STEP files; the board port-grid is a small set of provisional constants validated by a printed calibration coupon before any full case is committed to filament. Stage 3 (shell size) and stage 4 (cutouts) never reference each other's internals.

**Tech Stack:** Python 3.13 (miniconda3 base env), CadQuery 2.8.0 + OCP 7.9.3.1 (already installed), PyYAML, pytest.

## Global Constraints

- Python interpreter: miniconda3 base (`/Applications/miniconda3/bin/python3`); CadQuery + OCP provided by that env — do **not** add cadquery to `pyproject` dependencies (avoids a heavy reinstall).
- Units: millimetres throughout. Module local frame: PCB/connector centre = origin (0,0); components face +Z, pins face −Z; board-contact plane at local z=0.
- Print target: FDM 0.4 mm nozzle → wall = 2.4 mm, fit clearance = 0.3 mm.
- Fastening: M2 self-tapping into printed posts (boss OD 5.0, pilot Ø1.5, clearance Ø2.3).
- Lid: flat-top v1, screws only.
- All board-relative numbers in `board.py` are **PROVISIONAL** and marked as such; they are validated by the Task 8 coupon, never by a unit test.
- Every task ends green (`pytest` passes) and is committed.

---

## File structure

```
axiometa-case/
  pyproject.toml
  parts/                       # vendor STEP files, copied in Task 2
  src/axcase/
    __init__.py
    config.py                  # print params (Task 1)
    parts.py                   # stage 1: load + metadata (Tasks 2,3)
    board.py                   # port grid constants (Task 4)
    place.py                   # stage 2: placement transforms (Task 4)
    envelope.py                # stage 3: base shell (Task 5)
    cut.py                     # stage 4: windows + side features (Task 6)
    modules.yaml               # per-module side-feature declarations (Task 6)
    export.py                  # stage 5 (Task 7)
    cli.py                     # layout.yaml → files (Task 7)
    coupon.py                  # calibration plate (Task 8)
  layouts/
    demo.yaml
  tests/
    test_config.py test_parts.py test_place.py
    test_envelope.py test_cut.py test_export.py test_coupon.py
  out/                         # generated (gitignored)
```

---

### Task 1: Project scaffold + config

**Files:**
- Create: `pyproject.toml`, `src/axcase/__init__.py`, `src/axcase/config.py`, `tests/test_config.py`

**Interfaces:**
- Produces: module `axcase.config` with float constants `WALL, CLEARANCE, FLOOR, LID_THK, UNDER_BOARD, SCREW_BOSS_OD, SCREW_PILOT_D, SCREW_CLEAR_D`.

- [ ] **Step 1: Write the failing test**

```python
# tests/test_config.py
from axcase import config

def test_print_constants_present_and_sane():
    assert config.WALL == 2.4
    assert config.CLEARANCE == 0.3
    assert config.SCREW_PILOT_D < config.SCREW_CLEAR_D < config.SCREW_BOSS_OD
    assert config.FLOOR > 0 and config.LID_THK > 0
```

- [ ] **Step 2: Run test to verify it fails**

Run: `pytest tests/test_config.py -v`
Expected: FAIL — `ModuleNotFoundError: No module named 'axcase'`

- [ ] **Step 3: Create scaffold and implementation**

```toml
# pyproject.toml
[build-system]
requires = ["setuptools>=61"]
build-backend = "setuptools.build_meta"

[project]
name = "axcase"
version = "0.1.0"
requires-python = ">=3.10"
dependencies = ["PyYAML>=6"]

[tool.setuptools.packages.find]
where = ["src"]

[tool.pytest.ini_options]
pythonpath = ["src"]
```

```python
# src/axcase/__init__.py
"""Parametric enclosure generator for Axiometa Genesis Mini layouts."""
```

```python
# src/axcase/config.py
"""Print parameters. FDM 0.4 mm nozzle target. All mm."""
WALL = 2.4          # perimeter wall (6 x 0.4)
CLEARANCE = 0.3     # fit clearance around parts
FLOOR = 2.0         # base floor thickness
LID_THK = 2.4       # lid plate thickness
UNDER_BOARD = 4.0   # gap under board for connector tails
SCREW_BOSS_OD = 5.0 # M2 self-tapping boss outer Ø
SCREW_PILOT_D = 1.5 # pilot hole in boss
SCREW_CLEAR_D = 2.3 # clearance hole in lid
```

- [ ] **Step 4: Install editable and run test**

Run: `pip install -e . && pytest tests/test_config.py -v`
Expected: PASS

- [ ] **Step 5: Commit**

```bash
git add pyproject.toml src/axcase/__init__.py src/axcase/config.py tests/test_config.py
git commit -m "feat: project scaffold and print config constants"
```

---

### Task 2: Stage 1 — load module STEP + envelope

**Files:**
- Create: `src/axcase/parts.py`, `tests/test_parts.py`
- Add: copy vendor STEP files into `parts/`

**Interfaces:**
- Produces: `PARTS_DIR: Path`; `@dataclass ModuleMeta(name:str, solid:cq.Workplane, dx:float, dy:float, dz:float, cx:float, cy:float, height:float)`; `load_module(name:str) -> ModuleMeta` (reads `PARTS_DIR/<name>.step`).

- [ ] **Step 1: Copy vendor parts**

```bash
mkdir -p parts
cp ~/Downloads/Axiometa-CAD/AX22-0003.step ~/Downloads/Axiometa-CAD/AX22-0011.step \
   ~/Downloads/Axiometa-CAD/AX22-0028.step ~/Downloads/Axiometa-CAD/AX22-0034.step \
   ~/Downloads/Axiometa-CAD/Gen-Mini-Cage.step parts/
ls parts/
```

- [ ] **Step 2: Write the failing test**

```python
# tests/test_parts.py
import pytest
from axcase.parts import load_module

def test_lcd_envelope_matches_known_dims():
    m = load_module("AX22-0034")
    assert m.dx == pytest.approx(30.6, abs=0.3)   # glass overhangs the 22 mm PCB
    assert m.dy == pytest.approx(22.0, abs=0.3)
    assert m.dz == pytest.approx(11.7, abs=0.3)

def test_encoder_is_tall():
    m = load_module("AX22-0003")
    assert m.dx == pytest.approx(22.0, abs=0.3)
    assert m.height == pytest.approx(28.0, abs=1.0)  # +Z max above board plane
```

- [ ] **Step 3: Run test to verify it fails**

Run: `pytest tests/test_parts.py -v`
Expected: FAIL — `ModuleNotFoundError: No module named 'axcase.parts'`

- [ ] **Step 4: Write implementation**

```python
# src/axcase/parts.py
"""Stage 1: load vendor module STEP files and extract metadata."""
from dataclasses import dataclass
from pathlib import Path
import cadquery as cq

PARTS_DIR = Path(__file__).resolve().parents[2] / "parts"

@dataclass
class ModuleMeta:
    name: str
    solid: cq.Workplane
    dx: float
    dy: float
    dz: float
    cx: float   # footprint (bbox) centre X in local frame
    cy: float   # footprint (bbox) centre Y in local frame
    height: float  # +Z max (top of tallest component)

def load_module(name: str) -> ModuleMeta:
    path = PARTS_DIR / f"{name}.step"
    solid = cq.importers.importStep(str(path))
    bb = solid.val().BoundingBox()
    return ModuleMeta(
        name=name, solid=solid,
        dx=bb.xlen, dy=bb.ylen, dz=bb.zlen,
        cx=(bb.xmin + bb.xmax) / 2, cy=(bb.ymin + bb.ymax) / 2,
        height=bb.zmax,
    )
```

- [ ] **Step 5: Run test to verify it passes**

Run: `pytest tests/test_parts.py -v`
Expected: PASS (import + tessellation takes a few seconds per file)

- [ ] **Step 6: Commit**

```bash
git add parts/ src/axcase/parts.py tests/test_parts.py
git commit -m "feat: stage 1 load module STEP and envelope metadata"
```

---

### Task 3: Stage 1 — geometry-derived top window rect

**Files:**
- Modify: `src/axcase/parts.py`
- Modify: `tests/test_parts.py`

**Interfaces:**
- Produces: `window_rect(m:ModuleMeta, clearance:float) -> tuple[float,float,float,float]` returning `(centre_x, centre_y, width, height)` in the module local frame — the opening that clears the module top, sized from the real envelope.

- [ ] **Step 1: Write the failing test**

```python
# add to tests/test_parts.py
from axcase.parts import window_rect
from axcase import config

def test_window_is_envelope_plus_two_clearances_centred_on_footprint():
    m = load_module("AX22-0034")
    cxw, cyw, w, h = window_rect(m, config.CLEARANCE)
    assert w == pytest.approx(m.dx + 2 * config.CLEARANCE, abs=1e-6)
    assert h == pytest.approx(m.dy + 2 * config.CLEARANCE, abs=1e-6)
    assert cxw == pytest.approx(m.cx, abs=1e-6)   # follows the LCD overhang
    assert cyw == pytest.approx(m.cy, abs=1e-6)
```

- [ ] **Step 2: Run test to verify it fails**

Run: `pytest tests/test_parts.py::test_window_is_envelope_plus_two_clearances_centred_on_footprint -v`
Expected: FAIL — `ImportError: cannot import name 'window_rect'`

- [ ] **Step 3: Write implementation**

```python
# add to src/axcase/parts.py
def window_rect(m: ModuleMeta, clearance: float) -> tuple[float, float, float, float]:
    """Top opening derived from the real envelope; centred on the footprint
    so an overhanging part (e.g. the LCD glass) stays covered."""
    return (m.cx, m.cy, m.dx + 2 * clearance, m.dy + 2 * clearance)
```

- [ ] **Step 4: Run test to verify it passes**

Run: `pytest tests/test_parts.py -v`
Expected: PASS

- [ ] **Step 5: Commit**

```bash
git add src/axcase/parts.py tests/test_parts.py
git commit -m "feat: stage 1 geometry-derived top window rect"
```

---

### Task 4: board grid + stage 2 placement

**Files:**
- Create: `src/axcase/board.py`, `src/axcase/place.py`, `tests/test_place.py`

**Interfaces:**
- Consumes: `ModuleMeta`, `window_rect` (Task 3).
- Produces:
  - `board.py`: `PORT_PITCH_X, PORT_PITCH_Y: float` (PROVISIONAL); `BOARD_L, BOARD_W, BOARD_THK: float` (PROVISIONAL); `USB_C: dict`; `@dataclass PortAnchor(name, x, y, rot=0.0)`; `port_anchors() -> dict[str, PortAnchor]` keyed `"P1".."P4"`.
  - `place.py`: `place_solid(m:ModuleMeta, a:PortAnchor) -> cq.Workplane`; `placed_window(m:ModuleMeta, a:PortAnchor, clearance:float) -> tuple[float,float,float,float]` (window rect in **world** frame).

- [ ] **Step 1: Write the failing test**

```python
# tests/test_place.py
import pytest
from axcase.board import port_anchors, PORT_PITCH_X, PORT_PITCH_Y
from axcase.parts import load_module
from axcase.place import place_solid, placed_window
from axcase import config

def test_four_anchors_form_symmetric_2x2_grid():
    a = port_anchors()
    assert set(a) == {"P1", "P2", "P3", "P4"}
    xs = sorted({round(p.x, 3) for p in a.values()})
    ys = sorted({round(p.y, 3) for p in a.values()})
    assert xs == [-PORT_PITCH_X / 2, PORT_PITCH_X / 2]
    assert ys == [-PORT_PITCH_Y / 2, PORT_PITCH_Y / 2]

def test_placed_solid_is_translated_to_anchor():
    m = load_module("AX22-0028")
    a = port_anchors()["P2"]
    moved = place_solid(m, a)
    bb = moved.val().BoundingBox()
    # local footprint centre cx,cy shifts by the anchor
    assert (bb.xmin + bb.xmax) / 2 == pytest.approx(m.cx + a.x, abs=0.2)
    assert (bb.ymin + bb.ymax) / 2 == pytest.approx(m.cy + a.y, abs=0.2)

def test_placed_window_tracks_anchor_and_overhang():
    m = load_module("AX22-0034")
    a = port_anchors()["P1"]
    cx, cy, w, h = placed_window(m, a, config.CLEARANCE)
    assert cx == pytest.approx(a.x + m.cx, abs=1e-6)
    assert cy == pytest.approx(a.y + m.cy, abs=1e-6)
    assert w == pytest.approx(m.dx + 2 * config.CLEARANCE, abs=1e-6)
```

- [ ] **Step 2: Run test to verify it fails**

Run: `pytest tests/test_place.py -v`
Expected: FAIL — `ModuleNotFoundError: No module named 'axcase.board'`

- [ ] **Step 3: Write implementation**

```python
# src/axcase/board.py
"""Genesis Mini board port grid. ALL VALUES PROVISIONAL — validated by the
Task 8 calibration coupon, then corrected here in a single edit."""
from dataclasses import dataclass

PORT_PITCH_X = 26.0   # PROVISIONAL: 2x2 port centre spacing X
PORT_PITCH_Y = 26.0   # PROVISIONAL
BOARD_L = 58.4        # PROVISIONAL: board outline (from Gen-Mini-Cage frame)
BOARD_W = 58.4        # PROVISIONAL
BOARD_THK = 1.6       # PROVISIONAL
USB_C = {"edge": "+x", "z": 3.0, "w": 9.5, "h": 3.6}  # PROVISIONAL board USB-C

@dataclass(frozen=True)
class PortAnchor:
    name: str
    x: float
    y: float
    rot: float = 0.0

def port_anchors() -> dict[str, PortAnchor]:
    hx, hy = PORT_PITCH_X / 2, PORT_PITCH_Y / 2
    return {
        "P1": PortAnchor("P1", -hx,  hy),  # top-left  (PROVISIONAL corner map)
        "P2": PortAnchor("P2",  hx,  hy),  # top-right
        "P3": PortAnchor("P3", -hx, -hy),  # bottom-left
        "P4": PortAnchor("P4",  hx, -hy),  # bottom-right
    }
```

```python
# src/axcase/place.py
"""Stage 2: place modules onto board port anchors."""
import cadquery as cq
from .parts import ModuleMeta, window_rect
from .board import PortAnchor

def place_solid(m: ModuleMeta, a: PortAnchor) -> cq.Workplane:
    return (m.solid
            .rotate((0, 0, 0), (0, 0, 1), a.rot)
            .translate((a.x, a.y, 0)))

def placed_window(m: ModuleMeta, a: PortAnchor, clearance: float):
    cx, cy, w, h = window_rect(m, clearance)
    return (cx + a.x, cy + a.y, w, h)
```

- [ ] **Step 4: Run test to verify it passes**

Run: `pytest tests/test_place.py -v`
Expected: PASS

- [ ] **Step 5: Commit**

```bash
git add src/axcase/board.py src/axcase/place.py tests/test_place.py
git commit -m "feat: board port grid and stage 2 placement"
```

---

### Task 5: Stage 3 — base shell

**Files:**
- Create: `src/axcase/envelope.py`, `tests/test_envelope.py`

**Interfaces:**
- Consumes: `board.BOARD_L/BOARD_W/BOARD_THK/UNDER_BOARD`, `config.*`, list of `ModuleMeta`.
- Produces: `@dataclass Shell(base:cq.Workplane, lid_blank:cq.Workplane, inner_l:float, inner_w:float, lid_z:float)`; `build_shell(modules:list[ModuleMeta]) -> Shell`. `lid_z` = interior top (board plane + tallest module + clearance). Outer footprint = board outline + clearance + wall; corners filleted 3 mm to match the vendor cage language.

- [ ] **Step 1: Write the failing test**

```python
# tests/test_envelope.py
import pytest
from axcase.parts import load_module
from axcase.envelope import build_shell
from axcase import config, board

def test_shell_outer_footprint_wraps_board_plus_walls():
    mods = [load_module(n) for n in ("AX22-0034", "AX22-0028", "AX22-0011")]
    s = build_shell(mods)
    bb = s.base.val().BoundingBox()
    expect = board.BOARD_L + 2 * config.CLEARANCE + 2 * config.WALL
    assert bb.xlen == pytest.approx(expect, abs=0.05)

def test_shell_is_hollow():
    mods = [load_module("AX22-0028")]
    s = build_shell(mods)
    outer_vol = s.base.val().BoundingBox()
    box_vol = outer_vol.xlen * outer_vol.ylen * outer_vol.zlen
    assert s.base.val().Volume() < 0.6 * box_vol   # interior removed

def test_lid_z_clears_tallest_module():
    mods = [load_module("AX22-0028"), load_module("AX22-0003")]  # 11.5 and 36.5
    s = build_shell(mods)
    tallest = max(m.height for m in mods)
    assert s.lid_z >= tallest + config.CLEARANCE
```

- [ ] **Step 2: Run test to verify it fails**

Run: `pytest tests/test_envelope.py -v`
Expected: FAIL — `ModuleNotFoundError: No module named 'axcase.envelope'`

- [ ] **Step 3: Write implementation**

```python
# src/axcase/envelope.py
"""Stage 3: parametric base shell around the placed modules + board."""
from dataclasses import dataclass
import cadquery as cq
from . import config, board
from .parts import ModuleMeta

@dataclass
class Shell:
    base: cq.Workplane
    lid_blank: cq.Workplane
    inner_l: float
    inner_w: float
    lid_z: float

def build_shell(modules: list[ModuleMeta]) -> Shell:
    inner_l = board.BOARD_L + 2 * config.CLEARANCE
    inner_w = board.BOARD_W + 2 * config.CLEARANCE
    outer_l = inner_l + 2 * config.WALL
    outer_w = inner_w + 2 * config.WALL

    board_plane_z = config.FLOOR + config.UNDER_BOARD + board.BOARD_THK
    tallest = max((m.height for m in modules), default=10.0)
    lid_z = board_plane_z + tallest + config.CLEARANCE
    total_h = lid_z

    outer = cq.Workplane("XY").box(outer_l, outer_w, total_h, centered=(True, True, False))
    cavity = (cq.Workplane("XY").workplane(offset=config.FLOOR)
              .box(inner_l, inner_w, total_h, centered=(True, True, False)))
    base = outer.cut(cavity).edges("|Z").fillet(3.0)

    lid_blank = (cq.Workplane("XY").workplane(offset=lid_z)
                 .box(outer_l, outer_w, config.LID_THK, centered=(True, True, False))
                 .edges("|Z").fillet(3.0))

    return Shell(base=base, lid_blank=lid_blank,
                 inner_l=inner_l, inner_w=inner_w, lid_z=lid_z)
```

- [ ] **Step 4: Run test to verify it passes**

Run: `pytest tests/test_envelope.py -v`
Expected: PASS

- [ ] **Step 5: Commit**

```bash
git add src/axcase/envelope.py tests/test_envelope.py
git commit -m "feat: stage 3 parametric base shell"
```

---

### Task 6: Stage 4 — cut top windows + side features

**Files:**
- Create: `src/axcase/cut.py`, `src/axcase/modules.yaml`, `tests/test_cut.py`

**Interfaces:**
- Consumes: `Shell` (Task 5), `placed_window` (Task 4), `PortAnchor`, `ModuleMeta`.
- Produces: `load_side_features(name:str) -> list[dict]`; `cut_windows(lid:cq.Workplane, placements:list[tuple[ModuleMeta,PortAnchor]], lid_z:float) -> cq.Workplane`; `cut_side_features(base:cq.Workplane, placements, outer_l:float, outer_w:float) -> cq.Workplane`.
- A "placement" is a `(ModuleMeta, PortAnchor)` pair. Empty ports are simply absent from the list → solid lid there.

- [ ] **Step 1: Create the side-feature declarations**

```yaml
# src/axcase/modules.yaml
# Wall-facing features a top-down silhouette cannot see. Written once per
# module type, reused forever. edge in {+x,-x,+y,-y}; z = height above board
# plane; w,h in mm. These four modules expose none by default (USB-C lives on
# the board, declared in board.py; the encoder knob exits the top window).
AX22-0003: {side_features: []}
AX22-0011: {side_features: []}
AX22-0028: {side_features: []}
AX22-0034: {side_features: []}
```

- [ ] **Step 2: Write the failing test**

```python
# tests/test_cut.py
import pytest
from axcase.parts import load_module
from axcase.board import port_anchors
from axcase.envelope import build_shell
from axcase.cut import cut_windows, load_side_features

def test_side_features_load_returns_list():
    assert load_side_features("AX22-0034") == []

def test_window_actually_opens_the_lid():
    m = load_module("AX22-0028")
    a = port_anchors()["P1"]
    s = build_shell([m])
    solid_vol = s.lid_blank.val().Volume()
    cut = cut_windows(s.lid_blank, [(m, a)], s.lid_z)
    assert cut.val().Volume() < solid_vol   # material removed

def test_empty_layout_leaves_lid_solid():
    m = load_module("AX22-0028")
    s = build_shell([m])
    same = cut_windows(s.lid_blank, [], s.lid_z)
    assert same.val().Volume() == pytest.approx(s.lid_blank.val().Volume(), abs=1e-6)
```

- [ ] **Step 3: Run test to verify it fails**

Run: `pytest tests/test_cut.py -v`
Expected: FAIL — `ModuleNotFoundError: No module named 'axcase.cut'`

- [ ] **Step 4: Write implementation**

```python
# src/axcase/cut.py
"""Stage 4: openings. Top windows from placed silhouettes; side features
from per-module declarations."""
from pathlib import Path
import yaml
import cadquery as cq
from . import config
from .parts import ModuleMeta, window_rect
from .board import PortAnchor

_YAML = Path(__file__).resolve().parent / "modules.yaml"

def load_side_features(name: str) -> list[dict]:
    data = yaml.safe_load(_YAML.read_text())
    return data.get(name, {}).get("side_features", []) or []

def cut_windows(lid: cq.Workplane, placements: list[tuple[ModuleMeta, PortAnchor]],
                lid_z: float) -> cq.Workplane:
    result = lid
    for m, a in placements:
        cx, cy, w, h = window_rect(m, config.CLEARANCE)
        cutter = (cq.Workplane("XY").workplane(offset=lid_z - 1.0)
                  .center(cx + a.x, cy + a.y)
                  .box(w, h, config.LID_THK + 2.0, centered=(True, True, False)))
        result = result.cut(cutter)
    return result

def cut_side_features(base: cq.Workplane,
                      placements: list[tuple[ModuleMeta, PortAnchor]],
                      outer_l: float, outer_w: float) -> cq.Workplane:
    result = base
    half = {"+x": (outer_l / 2, 0), "-x": (-outer_l / 2, 0),
            "+y": (0, outer_w / 2), "-y": (0, -outer_w / 2)}
    for m, a in placements:
        for f in load_side_features(m.name):
            ex, ey = half[f["edge"]]
            cutter = (cq.Workplane("XY").workplane(offset=f["z"])
                      .center(a.x + ex, a.y + ey)
                      .box(f["w"], f["h"], 2 * config.WALL + 2.0,
                           centered=(True, True, True)))
            result = result.cut(cutter)
    return result
```

- [ ] **Step 5: Run tests to verify they pass**

Run: `pytest tests/test_cut.py -v`
Expected: PASS

- [ ] **Step 6: Commit**

```bash
git add src/axcase/cut.py src/axcase/modules.yaml tests/test_cut.py
git commit -m "feat: stage 4 top windows and side-feature cutouts"
```

---

### Task 7: Stage 5 — export + CLI

**Files:**
- Create: `src/axcase/export.py`, `src/axcase/cli.py`, `layouts/demo.yaml`, `tests/test_export.py`

**Interfaces:**
- Consumes: all prior stages.
- Produces: `export_shape(shape:cq.Workplane, path:Path) -> None` (writes `.step` or `.stl` by suffix); `build_case(layout:dict) -> dict[str,cq.Workplane]` returning `{"base":..., "lid":...}`; `run(layout_path:Path, out_dir:Path) -> list[Path]`. CLI: `python -m axcase.cli <layout.yaml> [--out out/<name>]`.
- Layout dict shape: `{"board": str, "ports": {"P1": "AX22-0034", "P2": "empty", ...}}`.

- [ ] **Step 1: Create the demo layout**

```yaml
# layouts/demo.yaml
board: genesis-mini
ports:
  P1: AX22-0034   # LCD
  P2: AX22-0028   # RGB LED
  P3: empty
  P4: AX22-0011   # DHT11
```

- [ ] **Step 2: Write the failing test**

```python
# tests/test_export.py
import yaml
from pathlib import Path
from axcase.export import build_case, run

def test_build_case_returns_base_and_lid():
    layout = {"board": "genesis-mini",
              "ports": {"P1": "AX22-0028", "P2": "empty",
                        "P3": "empty", "P4": "AX22-0011"}}
    parts = build_case(layout)
    assert set(parts) == {"base", "lid"}
    assert parts["base"].val().Volume() > 0
    assert parts["lid"].val().Volume() > 0

def test_run_writes_four_files(tmp_path):
    lp = tmp_path / "l.yaml"
    lp.write_text(yaml.safe_dump(
        {"board": "genesis-mini",
         "ports": {"P1": "AX22-0028", "P2": "empty", "P3": "empty", "P4": "empty"}}))
    out = tmp_path / "out"
    written = run(lp, out)
    names = {p.name for p in written}
    assert names == {"base.step", "base.stl", "lid.step", "lid.stl"}
    for p in written:
        assert p.exists() and p.stat().st_size > 0
```

- [ ] **Step 3: Run test to verify it fails**

Run: `pytest tests/test_export.py -v`
Expected: FAIL — `ModuleNotFoundError: No module named 'axcase.export'`

- [ ] **Step 4: Write implementation**

```python
# src/axcase/export.py
"""Stage 5: assemble a full case from a layout and export STEP + STL."""
from pathlib import Path
import yaml
import cadquery as cq
from .parts import load_module
from .board import port_anchors
from .envelope import build_shell
from .cut import cut_windows, cut_side_features

def export_shape(shape: cq.Workplane, path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    cq.exporters.export(shape, str(path))

def build_case(layout: dict) -> dict:
    anchors = port_anchors()
    placements = []
    for port, name in layout["ports"].items():
        if name and name != "empty":
            placements.append((load_module(name), anchors[port]))
    modules = [m for m, _ in placements] or [load_module("AX22-0028")]
    shell = build_shell(modules)
    lid = cut_windows(shell.lid_blank, placements, shell.lid_z)
    base = cut_side_features(shell.base, placements,
                             shell.inner_l + 2 * 2.4, shell.inner_w + 2 * 2.4)
    return {"base": base, "lid": lid}

def run(layout_path: Path, out_dir: Path) -> list[Path]:
    layout = yaml.safe_load(Path(layout_path).read_text())
    parts = build_case(layout)
    out_dir = Path(out_dir)
    written = []
    for name, shape in parts.items():
        for ext in ("step", "stl"):
            p = out_dir / f"{name}.{ext}"
            export_shape(shape, p)
            written.append(p)
    return written
```

```python
# src/axcase/cli.py
"""CLI: python -m axcase.cli <layout.yaml> [--out DIR]"""
import argparse
from pathlib import Path
from .export import run

def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("layout", type=Path)
    ap.add_argument("--out", type=Path, default=None)
    args = ap.parse_args()
    out = args.out or Path("out") / args.layout.stem
    written = run(args.layout, out)
    print("wrote:")
    for p in written:
        print(f"  {p}")

if __name__ == "__main__":
    main()
```

- [ ] **Step 5: Run tests, then smoke-test the CLI**

Run: `pytest tests/test_export.py -v`
Expected: PASS

Run: `python -m axcase.cli layouts/demo.yaml`
Expected: prints four paths under `out/demo/`; files exist.

- [ ] **Step 6: Commit**

```bash
git add src/axcase/export.py src/axcase/cli.py layouts/demo.yaml tests/test_export.py
git commit -m "feat: stage 5 export and CLI"
```

---

### Task 8: Calibration coupon (the print-first gate)

**Files:**
- Create: `src/axcase/coupon.py`, `tests/test_coupon.py`
- Modify: `src/axcase/cli.py` (add `--coupon` flag)

**Interfaces:**
- Consumes: `board.*`, `config.*`.
- Produces: `build_coupon() -> cq.Workplane` — a thin plate (thickness = FLOOR) spanning the board outline, with the 4 port openings at the grid anchors and a USB-C slot on the declared edge, so it can be dropped onto the real board to check pitch and USB-C alignment before any full case is printed.

- [ ] **Step 1: Write the failing test**

```python
# tests/test_coupon.py
import pytest
from axcase.coupon import build_coupon
from axcase import board, config

def test_coupon_is_a_thin_plate():
    c = build_coupon()
    bb = c.val().BoundingBox()
    assert bb.zlen == pytest.approx(config.FLOOR, abs=1e-6)
    assert bb.xlen == pytest.approx(board.BOARD_L, abs=0.05)

def test_coupon_has_holes():
    c = build_coupon()
    plain = board.BOARD_L * board.BOARD_W * config.FLOOR
    assert c.val().Volume() < plain   # openings removed
```

- [ ] **Step 2: Run test to verify it fails**

Run: `pytest tests/test_coupon.py -v`
Expected: FAIL — `ModuleNotFoundError: No module named 'axcase.coupon'`

- [ ] **Step 3: Write implementation**

```python
# src/axcase/coupon.py
"""Calibration coupon: a thin plate matching the board outline with the 4
port openings and USB-C slot, printed FIRST to validate the PROVISIONAL board
constants before committing filament to a full case."""
import cadquery as cq
from . import config, board

def build_coupon() -> cq.Workplane:
    plate = cq.Workplane("XY").box(board.BOARD_L, board.BOARD_W, config.FLOOR,
                                   centered=(True, True, False))
    for a in board.port_anchors().values():
        opening = (cq.Workplane("XY").center(a.x, a.y)
                   .box(22.0 + 2 * config.CLEARANCE, 22.0 + 2 * config.CLEARANCE,
                        config.FLOOR + 2.0, centered=(True, True, True)))
        plate = plate.cut(opening)
    ex = board.BOARD_L / 2
    usb = (cq.Workplane("XY").workplane(offset=config.FLOOR / 2)
           .center(ex, 0)
           .box(board.USB_C["w"], board.USB_C["h"], config.FLOOR + 2.0,
                centered=(True, True, True)))
    return plate.cut(usb)
```

Add to `src/axcase/cli.py` inside `main()`, before the existing `out = ...` line:

```python
    if args.__dict__.get("coupon"):
        from .export import export_shape
        from .coupon import build_coupon
        base = args.out or Path("out") / "coupon"
        c = build_coupon()
        for ext in ("step", "stl"):
            export_shape(c, base / f"coupon.{ext}")
        print(f"wrote coupon to {base}")
        return
```

And add the flag next to the other `add_argument` calls:

```python
    ap.add_argument("--coupon", action="store_true", help="emit calibration plate only")
```

- [ ] **Step 4: Run tests and emit the coupon**

Run: `pytest tests/test_coupon.py -v`
Expected: PASS

Run: `python -m axcase.cli layouts/demo.yaml --coupon`
Expected: writes `out/coupon/coupon.step` and `.stl`.

- [ ] **Step 5: Commit**

```bash
git add src/axcase/coupon.py src/axcase/cli.py tests/test_coupon.py
git commit -m "feat: calibration coupon generator and --coupon CLI flag"
```

- [ ] **Step 6: HUMAN GATE — print and measure**

Print `out/coupon/coupon.stl`. Drop it onto the real Genesis Mini board. Check:
1. Do the 4 port openings line up with the 4 sockets?
2. Does the USB-C slot line up with the board's USB-C?

If not, measure the true pitch / board outline / USB-C position with calipers and update the PROVISIONAL constants in `board.py`. Re-run the coupon until it fits. **Only then** print a full case. This gate replaces the absolute-dimension unit tests that cannot exist without the physical board.

---

## Self-review

**Spec coverage:**
- §2.1 vendor CAD → Task 2 (load + envelope). ✓
- §2.2 layout spec → Task 7 (`layouts/demo.yaml`, `build_case`). ✓
- §3.1 stage 1 metadata → Tasks 2, 3. ✓
- §3.2 stage 2 place → Task 4. ✓
- §3.3 stage 3 envelope → Task 5. ✓
- §3.4 stage 4 cut (top windows + side features) → Task 6. ✓
- §3.5 stage 5 export → Task 7. ✓
- §4 board grid + calibration coupon → Tasks 4 and 8. ✓
- §5 confirmed params (M2 posts, FDM, 0.3 clearance, flat-top) → Task 1 `config.py`; flat-top realised in Task 5 `lid_z`. ✓
- §6 outputs (base/lid step+stl, coupon) → Tasks 7, 8. ✓
- §7 testing (per-stage tests, print-verify) → every task + Task 8 gate. ✓
- §9 out-of-scope items → not implemented, correct.

**Known simplifications carried from spec §9 / geometry findings (not gaps):**
- Screw-boss posts are defined in `config.py` but the base does not yet place them — deferred to a v1.1 task once the coupon fixes board mount positions; noted so a reviewer does not mistake it for an omission. Lid currently closes by press-fit onto the cavity until boss positions are pinned.
- Windows are geometry-derived bounding rects, not convex-hull silhouettes (spec §9 v2 refinement).

**Placeholder scan:** no TBD/TODO in code steps; every code step shows complete code. The one intentional human placeholder is the Task 8 print gate, which is a required manual action, not unwritten code.

**Type consistency:** `ModuleMeta` fields (`dx,dy,dz,cx,cy,height`) consistent across Tasks 2–6; `PortAnchor(name,x,y,rot)` consistent Tasks 4–8; `window_rect`/`placed_window` return `(cx,cy,w,h)` consistently; `build_case` returns `{"base","lid"}` matching `run`'s file loop.

## Deferred to v1.1 (explicitly, so they are not lost)
1. Place M2 screw-boss posts + matching lid clearance holes once Task 8 fixes board mount-hole positions.
2. Convex-hull / top-face-projection silhouette windows (spec §9).
3. Per-module lid bosses so short modules aren't deep wells (from the mixed-height finding).
