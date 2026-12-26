---
name: visual-readability-review
description: >-
  Style-agnostic visual ergonomics, lighting comfort, and gameplay readability review
  protocol for 3D games, engine viewports, and rendered frames. Use this skill when
  the user or parent agent asks to review screenshots, evaluate lighting/post-process
  passes, inspect figure-ground separation, verify static vs. dynamic combat readability,
  audit first-person weapon/VFX framing, or run milestone visual QA across any art style.
---

# Visual Readability & Comfort Review Protocol

Perform structured, style-agnostic visual reviews that combine **deterministic photometric
measurement** with **ordered multi-modal inspection**. This skill evaluates physiological
eye comfort, value hierarchy, figure-ground separation, and spatial readability without
imposing any specific art style (realistic, stylized, gothic, sci-fi, cel-shaded, etc.).

## Core Principle: Universal Ergonomics + Optional Project Overlay

1. **Universal Layer (Always Enforced)**: Human visual comfort (avoiding black crush,
   blinding white clipping, pupil-pumping exposure, high-frequency ground flicker, and
   reticle clutter) applies across every genre and art style.
2. **Project Overlay (Context-Sensitive)**: Before judging color palette, stylization,
   or asset density, check whether the active workspace contains an Art Direction or
   LookDev document (for example `Docs/Art/*`, `ArtDirection.md`, or `LookDev.md`).
   Layer the project's intentional aesthetic goals on top of the universal baseline—never
   penalize intentional stylization unless it breaks physiological comfort or gameplay
   readability.

## Mandatory 4-Step Review Workflow

### Step 1: Select Condition Preset (By Lighting Condition, Not Art Style)

Pick the preset matching the captured scene's lighting and gameplay state:

- `greybox_blockout` — Early whitebox/greybox prototyping (exposure, shadow floor, value contrast).
- `balanced_midkey` — Standard indoor/outdoor exploration or moderate combat.
- `dark_interior` — Night scenes, dungeons, caves, or moody enclosed arenas.
- `bright_outdoor` — Daylight, snow, sunny vistas, or high-key stylized environments.
- `combat_vfx` — Active gunfire, explosions, spell bursts, or dense projectile frames.

For unusual visual targets (e.g. high-key pastel or deliberate neon), override individual
numeric thresholds rather than abandoning measurement.

### Step 2: Run Objective Photometric Audit & Generate 2x2 Diagnostic Plate

Never review from raw subjective impressions alone. Always run objective telemetry first:

- **When `ue427-agent-bridge` MCP is available**: Call `ue_media_analyze_frame` with
  `image_path`, `preset`, and `save_plate: true`.
- **Standalone / Other Engines / Batch Folders**: Run the bundled script
  [visual_audit.py](./scripts/visual_audit.py):
  ```bash
  python "<skill_dir>/scripts/visual_audit.py" "<image_or_folder>" --preset balanced_midkey
  ```
- When reviewing live Unreal scenes, pair `Lit` captures with `LightingOnly` and
  `BaseColor` captures if lighting vs. albedo responsibility is ambiguous.

### Step 3: Inspect the 2x2 Diagnostic Plate in Strict Order

Read the generated 2x2 diagnostic plate (`Original` | `Rec.709 Greyscale` | `6-Band Value Map` | `Saturation/Emissive Pop Isolation`) with `read_file` at `high` resolution, and evaluate **strictly in order** (fix higher-priority failures before nitpicking lower ones):

1. **Physiological Comfort & Dynamic Range (Original + Value Bands)**
   - Verify shadow floor (`L_p5`), highlight roll-off (`L_p99`), near-zero clipped white
     (`>245`) and crushed black (`<8`) outside tiny contact crevices or weapon anchors.
   - Check sky-to-ground / backdrop-to-foreground luminance ratio (target ~`1.8:1` to `3.5:1`)
     and watch for harsh high-luminance + high-saturation glare (`glare_highsat_pct`).
2. **Value-First Figure-Ground Separation (Rec.709 Greyscale Only)**
   - Cover color mentally by inspecting ONLY the top-right Greyscale panel.
   - Within 1 second, can a player distinguish: (a) walkable floor vs. walls/obstacles,
     (b) next navigation exit/landmark, (c) enemies/NPCs, and (d) interactables/pickups?
   - Check whether separation relies on solid value reversal, backlit fog separation,
     or subtle specular rim rather than messy full-body glow or crude outlines.
3. **Depth Compression & Low-Frequency Stage Discipline (Value Bands + Pop Isolation)**
   - Confirm distant geometry flattens cleanly into narrower value bands via atmospheric
     perspective/fog instead of competing with mid-ground combat.
   - Confirm static terrain and walls stay low-frequency and muted in the bottom-right
     Pop Isolation panel, reserving the high-chroma/emissive budget for interactive and
     dynamic combat signifiers.
4. **First-Person Weapon, VFX & Foveal Sanctuary (Applicable to FPS / Action)**
   - Confirm foreground weapons anchor cleanly in lower corners (`<= 30%` height) with
     crisp specular edge definition rather than washed-out diffuse brightening.
   - Confirm combat/weapon VFX prioritize chromatic pop, dark-collar framing, internal
     perforation (`>= 40%` negative space on large bursts), and tight Bloom radius—never
     veiling the center `15%–20%` reticle breathing zone.

### Step 4: Output Actionable Review Report

Deliver a concise, evidence-backed review containing:

1. **Overall Verdict & Key Metrics**: Preset used, `PASS / WARN / FAIL`, and exact
   numbers (`L_p5`, `L_p50`, `L_p99`, `crushed_black_pct`, `clipped_white_pct`,
   `sat_p50`, `pop_area_pct`, `center_minus_border`).
2. **Prioritized Findings (`P0` Comfort/Blinding/Unreadable → `P1` Separation/Clutter → `P2` Polish)**:
   Cite specific quadrants/regions of the diagnostic plate—never vague comments like
   "looks a bit dark" or "feels messy".
3. **Concrete Remediation Actions**: Map every finding to specific, adjustable engine
   parameters (exposure clamp, filmic shoulder/toe, skylight lower hemisphere bounce,
   fog start distance/color saturation, albedo/roughness ceilings, bloom threshold,
   or VFX perforation).

For exact preset threshold tables, terminology definitions, and engine parameter
ranges, consult [rubric-and-presets.md](./references/rubric-and-presets.md).
