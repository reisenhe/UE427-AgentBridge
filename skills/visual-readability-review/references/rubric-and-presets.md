# Visual Ergonomics Rubric, Presets & Remediation Reference

Load this reference when calibrating custom preset thresholds, writing detailed review
feedback, or translating visual findings into concrete engine parameter changes.

---

## 1. Style-Agnostic Optical Presets (Rec.709 sRGB 0–255)

| Preset | Typical Use | `L_p5` Min | `L_p50` Range | `L_p99` Max | Crushed `<8` Max | Clipped `>245` Max | `Sat_p50` Max | `PopArea` Max | High-Sat Glare Max |
|---|---|---:|---|---:|---:|---:|---:|---:|---:|
| `greybox_blockout` | Whitebox/greybox lighting & value pass | 10 | 42 – 140 | 215 | 1.5% | 0.5% | 0.35 | 5.0% | 1.0% |
| `balanced_midkey` | Standard exploration & balanced scenes | 7 | 28 – 78 | 195 | 2.5% | 0.3% | 0.45 | 3.5% | 0.8% |
| `dark_interior` | Dungeons, night, moody enclosed arenas | 6 | 18 – 58 | 185 | 4.0% | 0.25% | 0.42 | 3.0% | 0.6% |
| `bright_outdoor` | Daylight, snow, high-key stylized worlds | 10 | 62 – 135 | 215 | 2.0% | 0.6% | 0.48 | 4.0% | 1.2% |
| `combat_vfx` | Active firing, explosions, dense projectiles | 6 | 24 – 100 | 235 | 3.5% | 1.5% | 0.58 | 20.0% | 4.5% |

Metric definitions:
- `L_p5 / L_p50 / L_p95 / L_p99`: Rec.709 perceptual luminance percentiles (`0.2126R + 0.7152G + 0.0722B`, scaled `0–255`).
- `PopArea`: Percentage of pixels with HSV `S > 0.65` AND `V > 0.45` (emissives, combat signifiers, VFX accents).
- `High-Sat Glare`: Percentage of pixels with `L > 150` AND `S > 0.60` (neon/fluorescent eye-strain zone).
- `Center vs. Border`: Mean luminance of central `30%x30%` reticle box minus outer `20%` frame border.

---

## 2. Core Review Vocabulary (Precision Naming)

Use these terms in review reports so engineers and artists share an unambiguous mental model:

1. **Filmic Highlight Roll-off & Soft Luminance Ceiling** — Compressing bright snow/sky/lights gently into sRGB `175–205` instead of clipping hard to `255`.
2. **Lifted Ambient Floor with Foreground Black Anchoring** — Keeping world shadows readable (`15–55`) while reserving `<15` dark anchors for foreground crevices/weapons so the frame stays crisp without washing out.
3. **Depth-Based Atmospheric Value & Contrast Compression** — Flattening distant geometry into narrower mid-value bands via fog/inscattering so backgrounds never compete with combat silhouettes.
4. **Chroma-Luminance Decoupling (Path-to-White)** — High-saturation hues stay mid/dark; high-luminance highlights desaturate naturally toward cream/white; green/cyan atmospheric fog stays strictly low-chroma (`S <= 0.40–0.45`).
5. **Value-First Figure-Ground Separation** — Walkable floors, walls, enemies, and exits separate cleanly in pure greyscale via value reversal, backlit separation planes, and controlled specular rim.
6. **Chromatic Quarantine & Pop Budget** — Taxing static environments to low saturation so `<1–3%` high-chroma screen area makes interactables and threats pop effortlessly without mobile-style visual clutter.
7. **Low-Frequency Stage Discipline** — Keeping floor and wall albedos calm (low internal luminance noise, broad roughness gradients) so high-speed camera motion never shimmers or hides projectiles.
8. **Luminance Funnel & Diegetic Signifiers** — Guiding navigation via dark framing + backlit portal haze + warm/cool contrast rather than floating arrows; grounding pickups/interactables in dark housings + thin emissive filigree or crisp anisotropic vertical beacons.
9. **Foreground Value Anchoring & Specular Edge Readability** — Anchoring first-person weapons in darker diffuse bands while defining silhouette and weight via thin chamfered specular highlights.
10. **Perforated VFX & Foveal Sanctuary** — Designing large combat bursts with `>= 40%` negative space/cutouts, tight bloom radius, and an unobstructed `15%–20%` central reticle breathing zone.

---

## 3. Diagnostic Symptom -> Concrete Remediation Cheat Sheet

| Diagnostic Symptom | Likely Root Cause | Engine-Agnostic Fix | UE4.27 Concrete Parameters |
|---|---|---|---|
| `L_p5 < 6` or `crushed_black_pct` high in world shadows | Pure-black ambient/lower sky hemisphere or overly dark exposure/toe | Lift shadow fill & bounce without raising foreground diffuse | `SkyLight`: `bLowerHemisphereIsBlack=false`, set muted `LowerHemisphereColor`; `PostProcessVolume`: `Film.BlackClip=0`, lower `Film.Toe` (`0.42–0.50`), slight `Shadows.Offset` (`+0.005..0.015`) |
| `clipped_white_pct > 0.5%` or `L_p99 > 215` (non-burst) | Unclamped sky/sun/albedo or overly aggressive exposure/bloom | Cap brightest material albedo (`<= 0.72` linear), strengthen filmic shoulder, throttle sky radiance | `PostProcessVolume`: raise `Film.Shoulder` (`0.35–0.50`), lower `Film.Slope` (`0.78–0.85`), clamp `AutoExposureMin/MaxBrightness` tightly; cap snow/plaster linear Albedo `<= 0.70` |
| `contrast_std < 18` (flat / washed-out grey) | Uniform omnidirectional lighting, excessive fog at 0m, or identical face lighting | Re-angle key light for 3-value plane read; push fog start past foreground | Adjust `DirectionalLight` Yaw/Pitch so top/front/side read 3 distinct values; set `ExponentialHeightFog.StartDistance` (`500–2000 cm`); keep key-to-fill ~`2:1–3.5:1` |
| Static floor/walls glow brightly in **Pop Isolation** quadrant | Over-saturated environment albedo textures or colored ambient lights | Desaturate static environment base color (`S <= 0.30`); rely on subtle lighting temperature for mood | Add saturation scalar in environment Master Material (`S <= 0.30` for large surfaces including red floors/carpets); reduce `FogInscatteringColor` saturation (`<= 0.40` for green/cyan) |
| Enemies/interactables vanish in **Rec.709 Greyscale** panel | Same value band as backdrop; high-frequency background noise | Insert lighter fog/floor bounce behind dark actors (or dark framing behind bright actors); lower floor albedo contrast | Add mild `ExponentialHeightFog` / Volumetric Fog backing; raise walkable floor `15–30` sRGB above peripheral walls; add subtle top/back rim lighting or reflection capture on entities |
| Large hazy glow smears across screen / hides reticle | Low bloom threshold, wide bloom kernels, or opaque additive VFX | Raise bloom threshold, cut wide mip weights, perforate VFX alphas (`>= 40%` cutouts) | `PostProcessVolume`: `BloomThreshold = 1.0–1.5`, `BloomIntensity = 0.20–0.45`, lower `Bloom4–6Size`; drive steady weapon glow via chroma (`Emissive 1.2–4.0`) rather than raw white over-exposure |
| `center_minus_border` strongly negative in dark scene, or overly bright center in snow | Unbalanced framing or bright background glued to crosshair | Frame dark scenes with subtle vignette/architecture; break bright vistas with mid-grey focal landmarks | `PostProcessVolume`: subtle `VignetteIntensity = 0.15–0.30`; keep FP weapons anchored in bottom corners (`<= 30%` height) outside central `15%–20%` reticle radius |
