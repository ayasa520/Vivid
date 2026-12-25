# Scene renderer golden tests: input vector and workflow

A rendered frame is a function of the scene assets and an **input vector**. The golden harness
pins every field of that vector, so two runs of one scenario are byte-identical and any
difference is a behavior change. This file is the authoritative list of those fields, how each
one is pinned, and how the harness is used day to day.

Scheduling policy (2026-09-19): [WORKLIST's active schedule](../../../we-official/catalog/mismatch/WORKLIST.md#active-schedule)
selects implementation work. The generated COVERAGE-MATRIX and its historical "fixture work
queue" label describe coverage candidates, not a requirement to implement or add a fixture for
every uncovered page. Reuse existing inputs for the chosen repair; add only missing coverage
of that behavior. The observations below retain their original limits and do not automatically
reopen accepted code or resume old investigation sequences. Required regression gates remain
in force; unchanged completed gates are not replayed for documentation-only work.

## Workflow

```sh
tools/vivid.sh build direct-run                 # builds libVividScene.so and the native tests
tools/vivid.sh test                             # ctest: scene_identity, lockstep_contract, daemon tests
tools/vivid.sh golden run --tier quick          # 5 priority wallpapers + media capsule, ~55 s
tools/vivid.sh golden run --tier fixtures       # 116 feature-isolated scenes: before commit
tools/vivid.sh golden run --tier full           # marker-covering workshop set
tools/vivid.sh golden run --tier all            # every installed scene wallpaper (nightly / manual)
tools/vivid.sh golden init --tier all           # determinism self-check + mechanism markers
tools/vivid.sh golden packet --run <id> --id <wallpaper>   # bounded review packet for one failure
tools/vivid.sh golden promote --run <id> --ids <wallpaper> --reason "..."   # accept a change
tools/vivid.sh golden bisect-run --tier quick   # exit code for `git bisect run`
```

A run compares every sampled frame with the machine-local baseline under `.build/golden/`:

1. exact SHA-256 match → pass;
2. otherwise a pixel comparison against the tier tolerance (exact by default; video-textured
   wallpapers are `tolerant`) with a heat map and hot tiles for the packet;
3. the structural frame trace (`trace/draw-NNNNNN.json`) is diffed and names the command,
   texture input or uniform that changed. Reconstructed targets also record the actual
   retained image's allocation revision/generation, so stale same-size bindings fail even
   when pixels and dimensions are equal;
4. new `ERROR`/`WARN`/Vulkan-validation witnesses fail the run.

A failure whose change is intended is accepted with `promote`; the reason and renderer commit
are recorded in the baseline's `history.json`. Multimodal review, when needed at all, looks at the
packet's composite image (baseline | candidate | delta plus crops), not at raw captures.

The baseline is captured from an accepted Vivid version and may contain existing mistakes.
Golden detects changes against that version; it does not prove equivalence to the intended
behavior. Each selected repair needs an independent expectation from applicable behavioral
evidence and an actual consumer. Preserve an incorrect old result as a negative observation,
verify the correction, review its trace difference and explicitly promote the intended change.
Do not undo a supported repair just to match old pixels. Report correctness evidence separately
from regression results; unverified behavior remains unknown even when every tier is green.

The current collector's `validation` array contains Vulkan error-severity messages.
Vulkan warning lines are retained in `witnesses`; an empty `validation` array does not
establish that there were no warnings. Distinguish inherited witnesses from new diagnostics.

Baselines and runs are machine-local (`.build/golden/`, ignored by git) because Workshop content
and GPU-specific pixels are not repository material. Scenarios, tiers, the fixture generator and
this document are committed.

### Mixed color glyphs and first-frame text controls

The existing `fixture:text-static` also contains three mixed Noto Color Emoji U+1F600/A
owners over a black strip, using the unchanged `fixture` vector. White, tinted and half-alpha
owners distinguish palette RGB preservation from ordinary glyph tint and alpha blending.
The independent expectation comes from the font's embedded bitmap and the text sampling
contract. The original multiline text and its upper image region remain unchanged.
See the [bounded color-text acceptance](../../../we-official/catalog/mismatch/history/2026-09-20-color-glyphs.md#acceptance)
for the selected font, negative input and first-frame transport controls. This does not
accept every color font, glyph edge, effect or HDR route.

Three adjacent asset-font owners additionally select Twemoji Mozilla U+1F600/A with the
same white, tinted and half-alpha settings. Their independent expected RGB comes from the
asset's CPAL palette, and the original Noto/upper regions remain exact. These consumers
distinguish correct font selection from a visible glyph supplied by another face, and
actual painted content from an empty base-outline metric. The
[bounded asset-font acceptance](../../../we-official/catalog/mismatch/history/2026-09-20-font-selection.md#acceptance)
retains both the old wrong-font negative and a candidate that passed quick but lost the
color glyph. Complex sequences and other font formats remain outside this selected input.

When constructing a control capture, take initial `user_properties` from the source scenario.
The current capture manifest can contain values mutated by later events; copying them as
initial state changes the vector. Match copied project inputs by their actual referenced
file bytes and effective vector, then link configured PNGs/traces to the gate candidate.
Golden tier captures currently omit the producer-config argument, so they must not be
described as configured captures solely because their output matches a configured run.

### Bone animation track participation

`fixture:bone-animation-mask` uses the Samurai tutorial's unchanged model and texture.
Four owners display the bind pose, the base clip, the cape clip and base followed by cape.
The `bone-animation-mask` scenario runs 90 steps at 30 Hz, with twelve samples and matching
draw traces. Its observation script reads clip frames and all 17 local bone matrices.
Disabled cape tracks must preserve the bind or earlier-layer pose; enabled tracks must
still animate. Full local matrices and actual `g_Bones` values expose all pose channels.
The bind owner applies a finite angular impulse to bone 5 at step 30. The same-frame
matrix and void return are logged; steps 30/31/32 distinguish deferred motion from an
immediate pose write. The other three owners exercise the ordinary rotation spring's
response to their existing animation. This covers the selected unconstrained spring and
ordinary track participation, not the model's other constraints or full animation/physics
interaction. Independent numerical expectations and actual bone-palette checks are
recorded with the [selected iteration](../../../we-official/catalog/mismatch/history/2026-09-21-bone-angular-input.md).

The same bind owner applies positive and negative combined-axis impulses to bone 7 at
steps 30 and 60. Its authored limits fix relative X/Y rotation at zero and bound relative
Z rotation to ±20 degrees. Samples 60/61/62 additionally expose the negative boundary;
same-frame logs retain the original pose. The existing animation owners exercise the
limited spring under changing parent/animation poses. The
[angle-limit iteration](../../../we-official/catalog/mismatch/history/2026-09-21-bone-rotation-limits.md)
records independent velocity correction and actual palette checks.

The unchanged model also enables downward gravity with mass 20 on bone 6 and limits its
relative Z rotation to ±20 degrees. The same twelve samples observe that spring and the
response of its child, bone 7, under all four animation owners. No additional scenario or
asset variant is needed. Local bone observations use the current Mat4 column-major `m`
array; actual `g_Bones` uploads verify that both spring responses reach the skinned draw.
The same model configures rigid rotation on cape bone 8 and rope bone 16. Both retain
angular displacement without a spring restoring force; bone 16 also responds to authored
gravity. Existing parent motion and the twelve samples expose both rigid responses without
an additional input. Local poses and actual skinning uploads are checked independently;
the other fifteen bones stay exact. The [rigid-rotation acceptance](../../../we-official/catalog/mismatch/history/2026-09-24-bone-rigid-rotation.md#acceptance)
records the numerical and draw boundary. Rigid translation, direct rigid impulses/resets,
torque limits, axis locks and broader owner/clock combinations remain separately unverified.

### Fractional frame seeks and loop endpoints

`fixture:animation-fractional-seek` reuses the existing fixed three-bone head consumer
with its original model, texture, material and additive weight. Its scenario runs thirty
steps at 30 Hz and samples every image and complete trace. The first twelve steps retain
six half-frame positions and six integer controls selected through a percentage slider. The first seek occurs in
init; immediate pause isolates its pose, and later updates call the same percentage helper.
Local bone observations and actual `g_Bones` uploads distinguish fractional poses from
integer truncation. [Asset provenance](fixtures/assets/head-seek-source.md) pins the inputs.

[Q49](../../../we-official/catalog/mismatch/history/2026-09-25-animation-fractional-seek.md#acceptance)
verifies twelve independent poses, preserves all six integer image/trace controls and
joins twelve complete-config pairs to the gate. Its NOBASE report and old truncation
negative are retained before explicit promotion. The 124 preceding fixtures / 981 frames
stay exact. This input covers finite in-range frame seeks, not frame readback, out-of-range
arguments, complete looping or other animation/physics combinations.

Steps 12–19 play two four-step sequences from positions 118.5 and 118.75.
Playback advances before the first pose query, so steps 12 and 16 sample positions 119.5
and 119.75, followed by the first three positions after wrap. These inputs distinguish
the authored terminal pose from incorrectly using frame zero as the final interval's
second sample. The later input block below covers direct paused seeks into that interval;
exact clock rounding remains separately unverified. The original twelve inputs and their
observations remain unchanged.

[The loop endpoint acceptance](../../../we-official/catalog/mismatch/history/2026-09-25-animation-loop-boundary.md#acceptance)
joins all twenty image/full-trace pairs to a complete-config capture. Its two terminal
samples reject early wrapping, while the following samples verify forward playback after
wrap. Only the eight added samples are promoted; the twelve preceding samples stay exact.

The last ten steps pause the layer and seek directly to 119, 119.125, 119.25, 119.5,
119.75, 119.875, 119.99, 119, 118.5 and 0. The six positions inside the final interval
must remain distinct from its starting pose. The four controls preserve ordinary seeks
before and after that sequence. Local-pose observations and actual skinning uploads
provide the consumer; exact endpoint, out-of-range and other playback modes are outside
this selected input.

[The full-interval seek acceptance](../../../we-official/catalog/mismatch/history/2026-09-25-animation-terminal-seek.md#acceptance)
verifies ten independent poses and all thirty complete-config/gate PNG/full-trace pairs.
Only the ten appended samples are promoted; the preceding twenty stay exact. The six
fractional requests change only their bone palettes, with all four controls unchanged.

### Bone translation spring

`fixture:bone-translation-spring` reuses the Jelly Simple tutorial's two-bone model and
drag script. Its `bone-translation-spring` scenario fixes 30 Hz and 330 steps, with pointer
down at step 5, a horizontal move at step 6, and release at step 15. The original seven
samples retain the initial pose, held displacement and return. At step 180, two directional
impulses add `(120, -60, 30)` and `(-30, 20, -10)` to velocity; same-frame logs check that
the displayed pose stays unchanged and valid calls return `undefined`. Seven additional
samples observe subsequent motion. A further impulse at step 270 starts a separate motion;
two numeric resets at step 273 check method presence, void returns, same-frame pose and
the unaffected root bone. Eight appended samples observe reset and its subsequent response
with retained pose history. Per-frame logs retain the local bone position. This input
covers the selected ordinary translation spring, directional input with zero angular input
and numeric reset, not all constraints or selectors. [Asset provenance](fixtures/assets/jelly-simple-source.md) pins the
model and texture. The retained old failure and independent numerical/draw acceptance
belong to the [spring record](../../../we-official/catalog/mismatch/history/2026-09-21-bone-translation-spring.md)
and [directional-impulse record](../../../we-official/catalog/mismatch/history/2026-09-21-bone-directional-impulse.md).
The [reset record](../../../we-official/catalog/mismatch/history/2026-09-21-bone-physics-reset.md)
tracks the appended input's negative and acceptance separately.

### Whole-target copy admission fixture

`fixture:copy-extents` uses the complete default `fixture` vector. Its ordinary image cases
cover larger, smaller, implicit and equal-size sources. Independently seeded target colors,
a following equal-size copy and actual shader readers expose rejection without inventing
scaled or cropped results. Q01 accepts twelve numerical candidate/control pairs and three
exact full-config PNG/trace links. The first baseline is an explicit `Q01:` promotion from
`20260919-q01-consumer-r1`, with 180 expected ERROR lines retained; all 116 previous fixtures
remain exact. The initial `fit=32` input failed its intended smaller-source expectation and
remains excluded in `20260919-q01-fixtures-r0`. See the
[bounded acceptance](../../../we-official/catalog/mismatch/history/2026-09-19-copy-extents.md#acceptance).

### Script source preservation fixture

`fixture:script-source` uses `fixture-script-source`: 960×540, 60 lockstep steps at 30 fps,
with samples/traces at 4/29/59 and the complete fixed input vector. Sixteen ordinary callback
cases return strings containing module keywords, strict text, NBSP, templates and regexp text,
or exercise declaration/import boundaries. Independent numeric code-point expectations are
read by image visibility scripts from the actual candidate text properties. Local storage
checks bytes that identical glyphs cannot distinguish; green candidate/control draws expose
the consumers in both pixels and traces.

Q02 accepts 16 exact callback/property pairs, 48 numerical marker pairs and three exact
full-config PNG/trace links. `20260919-q02-fixtures-r1` supplies its first explicit promotion;
117 prior fixtures retain all 909 exact frames. Preserve the earlier unused source-material
marker input and rejected declaration cases without promoting them. The quick run's existing
cursorClick error moves only its source line and has a separate explicit promotion with the
old baseline archived. See the [bounded acceptance](../../../we-official/catalog/mismatch/history/2026-09-19-script-source.md#acceptance).

### Console output fixture

`fixture:console-log` uses the complete default `fixture` vector and consumes the actual
runtime log. Its `log_expectations` maps an explicit line prefix to the complete ordered
list of expected lines, including repeats and trailing spaces. Golden fails when that
output is missing, partial or different, even if pixels have not changed. Only fixtures
declaring this field add that check; ordinary INFO lines do not become global witnesses.

The input covers primitive, Unicode and percent text, ordered object/array conversion,
an empty argument list and a later update call. Local storage records return value,
conversion order and caught exception identity. The accepted pre-edit DSO fails with an
empty log list in `20260919-q03-baseline-r0`; preserve it as the negative observation.
Q03 accepts the four exact messages and full-config callback observations, with three exact
PNG/trace links to `20260919-q03-fixtures-r0`. That run supplies the fixture's first explicit
promotion; all 118 previous fixtures / 912 frames remain exact. See the
[bounded acceptance](../../../we-official/catalog/mismatch/history/2026-09-19-console-log.md#acceptance).

### Material init writes through the existing band shaders

`fixture:init-property-write` derives a small input from the bulk fixture's pass graph and
image/text band shaders, using the ordinary 60-step `fixture` vector. Its init callbacks
directly assign a scalar or angular property and return undefined, or return a numeric
replacement. The scalar-return case first writes a different value so that return precedence
is observable. Flagged and unflagged scalar returns retain their distinct units.

Updates only record the resulting property; they do not rewrite it. Independent authored
control colors expose the values consumed by actual shader passes at steps 0, 29 and 59.
Twenty required log lines also retain the initial arguments and first update values. The
original bulk state sequence remains separate. This fixture covers the
selected cold image/text material initialization, not arbitrary owner lifetimes or bindings.
The [bounded acceptance](../../../we-official/catalog/mismatch/history/2026-09-24-init-property-write.md#acceptance)
retains the old overwrite, complete configured consumers and the explained full-tier change.

### Vec4 construction through the bulk material fixture

Q04 restores Vec4 use in `fixture:effect-material-bulk`, keeping its 32-state scenario and
existing scalar/Vec2 bulk admission. Ten ordinary constructor/component forms reach direct
image/text material writes; independent four-component tuples drive the control bands.
The zero/scalar/two/three-argument, Vec2/Vec3/Vec4-copy, string and writable-w cases are
constructor coverage, not a claim that all Vec4 math methods exist.

The unchanged accepted DSO again records 31 ReferenceErrors in `20260919-q04-baseline-r0`.
Preserve that failure and the earlier M58 inputs. Complete configured R1 verifies 2,344
bulk checks, 62 constructed-value records, 64 paired consumer regions and 62 visible Vec4
markers. Its 64 PNGs and traces exactly match the fixture gate capture; twelve samples have
the intended new constructor color values, with unchanged structural traces. Material-apply
logs identify `g_Quad` and the independent control marker writes because retained material
values are outside the trace's updater-uniform records. These twelve intended samples are
explicitly promoted after full passes eleven entries / 43 exact frames; 118 unaffected
fixtures / 851 frames remain exact. The existing quick error's source-line move has a
separate explicit promotion, with both prior baselines archived. See
[Q04's acceptance](../../../we-official/catalog/mismatch/history/2026-09-19-vec4.md#acceptance).

Q08 extends the same fixture at phases 10–15 with `Vec4.multiply`: scalar two, one half,
zero, a Vec4 operand, a plain component operand and the source vector itself. The original
constructor and bulk readback checks run first. The product then reaches the same image/text
`g_Quad` material, with independent expected tuples driving the control bands. Twelve exact
log lines, local-storage identity/input checks and the rendered bands observe the method.
The 32-phase scenario, other phases, assets and shaders are unchanged.

Preserve `20260920-q08-baseline-r0`: the old renderer emits six missing-function errors
and none of the twelve result lines. Its unchanged quad bands are a negative observation,
not a correct baseline for multiplication. Other vector methods, exceptional operands and
material getter prototype identity are outside this input. Detailed outcomes and gates
belong to the [iteration record](../../../we-official/catalog/mismatch/history/2026-09-20-vec4-multiply.md).

Q09 uses phases 16–22 of that same vector for scalar/component add, subtract and divide,
followed by one add→subtract→divide chain. Explicit finite inputs and nonzero divisors
produce independent expected tuples. The chain records intermediate vectors after later
calls, so input mutation cannot hide behind a correct final result. Fourteen exact
`VEC4_ARITHMETIC` lines join the existing product output expectations; prior constructor,
multiply and bulk observations remain intact.

Preserve `20260920-q09-baseline-r0`, which reports seven missing-function errors and no
arithmetic result lines while retaining the earlier product logs and samples. See the
[selected input and outcomes](../../../we-official/catalog/mismatch/history/2026-09-20-vec4-arithmetic.md).
This input does not cover exceptional operands, nonfinite values, getter prototype identity
or every vector method.

Q10 adds one `Vec2.perpendicular` input at phase 23, after the existing bulk/name checks.
The source `(0.25,0.5)` must yield `(0.5,-0.25)` through the actual image/text `g_Pair`
materials. Independently authored controls expose reversed direction, while two exact
`VEC2_PERPENDICULAR` log lines and storage records check the returned value, new instance
and unchanged input. The scenario, other phases and shaders remain unchanged; this input
does not validate every Vec2 method or exceptional values. Outcomes belong to the
[iteration record](../../../we-official/catalog/mismatch/history/2026-09-20-vec2-perpendicular.md).

Q12 uses phases 24/25 for direct `Vec4.length` and `normalize` calls on
`[0.125,0.25,0.25,0.5]`. Independent results `0.625` and `[0.2,0.4,0.4,0.8]` feed
the paired scalar/quad controls. Actual results drive both gain bands and the quad material
on image/text owners after the prior bulk checks. Four exact result logs, source/identity
records and numerical rendered regions distinguish the missing methods from a correct result.
The calls use separate phases; preserve `20260920-q12-baseline-r0` and its two missing-method
errors. Zero/nonfinite inputs and other methods are outside this finite input. See the
[iteration record](../../../we-official/catalog/mismatch/history/2026-09-20-vec4-normalization.md).

Q13 extends the same bulk input at phases 21/22/27/31 with ordinary angular scalar
readback, read/write round trips and direct numeric assignments. Public values are degrees;
the existing angle shader must retain float32 radians. Readback divided by 180 drives both
gain bands, with independent control gains 0.5/-0.125/-0.25/0.25. Eight exact result logs,
storage records, unconverted scalar controls and actual angle draws expose both sides of
the unit boundary, including the existing recreated image/text owners. Preserve the
getter-only `20260920-q13-baseline-r0` and paired-write `20260920-q13-baseline-r1` negatives.
Dynamic bindings, exceptional conversions and wider owners remain outside this input.
Detailed outcomes belong to the [iteration record](../../../we-official/catalog/mismatch/history/2026-09-20-material-angular-getter.md).

Q48 appends phases 32–37 for `Vec4.mix`, retaining every original event and sample in the
first 320 steps. At Q48 the scenario ran 380 steps with 76 image/trace samples. Scalar
zero, one-quarter and one weights, followed by three distinct per-component Vec4 weights,
drive the existing image/text quad materials and independent control bands. All values
are finite binary fractions in the documented interpolation range. Twelve exact log
lines, stored result/input identities and actual draw values distinguish a fresh correct
result from a missing method or an in-place operation. These inputs cover this operation;
other vector methods and exceptional arguments retain their separate boundaries. The
[iteration record](../../../we-official/catalog/mismatch/history/2026-09-25-vec4-mix.md)
preserves the original six missing-method failures and verification evidence.

Q51 appends phases 38–43 for `Vec4.dot`, preserving the preceding 380 steps and 76 samples.
The scenario now runs 440 steps with 88 samples, and its phase slider permits 0–43. Four
basis vectors, a signed sum and a same-instance operand drive both scalar gain stages of
the image/text owners. Twelve exact log records, retained input vectors, material readback,
48 actual gain draws and independent control colors establish the selected operation.
The [iteration record](../../../we-official/catalog/mismatch/history/2026-09-25-vec4-dot.md#acceptance)
retains the missing-method negatives, input-range correction and original 157-file baseline.
Other methods and exceptional operands remain outside these finite inputs.

### Camera-path pose fixture

`fixture:camera-path-pose` uses `fixture-camera-path-pose`: 960×600, 61 lockstep steps
at 30 fps, with snapshots/traces at 0/15/30/45/60. One keyframe interval varies eye,
center and up over two seconds; its segment lasts 1000 seconds and zoom stays one.
The input reuses the image/effect material consumer from the earlier path-pose work.

The material consumes `g_ViewProjectionMatrix` to project four fixed world points and
separately checks `g_EyePosition`. Explicit sample weights 0/0.203125/0.5/0.796875/1
and independent look-at projection produce its expected values. Five candidate bands
are paired with constant control bands; raster placement stays fixed so an incorrect
camera cannot hide the diagnostic. The scalar curve, projection and sample clock must
be checked against these expectations before accepting a new baseline.

The old linear renderer rejects both quarter samples while the endpoints and midpoint
pass. Preserve that negative observation and the earlier shader-compilation input failure.
This fixture covers a finite ordinary interval, not segment transitions, overrun, fades,
every camera combination or dynamic general.zoom. Detailed evidence and acceptance are
in the [iteration record](../../../we-official/catalog/mismatch/history/2026-09-20-camera-path-pose.md).

### Dynamic general zoom fixture

`fixture:general-zoom` reuses `fixture-camera-path-pose` and its projection material with
a constant camera-path pose and selected zoom of two. One ordinary `general.zoom` script
returns 0.5/0.75/1.25/2.5/0.5; independent expected products are 1/1.5/2.5/5/1.
Six exact log lines check initialization and raw previous values. Four projected world
points and a separate frame-eye band check the values that reach the shader.

The old renderer emits none of those callback lines and retains the initial projection
at steps 15/30/45. Preserve `20260920-q07-baseline-r0` as that negative observation.
The initial and restored samples remain controls. Inspect the target pass's projection
matrix and compare the consumer with the independent expectations before promotion;
matching an old Vivid image alone does not establish correct zoom behavior.
Timeline, user-binding, combined, invalid-value and perspective variants are outside this
ordinary-script input. See the [iteration record](../../../we-official/catalog/mismatch/history/2026-09-20-general-zoom.md).

### Music capsule media regression

`2938612768` is included in both `quick` and `full`. Its default scenario is
`music-capsule-media`, including when selected through `--ids`, `video-tolerant` or `all`.
The 600-step sequence clicks the expanded cover at steps 30/32, delivers a 512×512
procedural cover at step 120, and removes it at step 360. Steps 100, 300 and 599 record
both pixels and structural traces. Its complete graphics/audio settings and empty saved
property map are pinned from the accepted media capture; scene time advances at 1/30 s.
The cover lives in `scenarios/assets/media-checker.png` and can be reproduced with
`fixtures/generate.py`'s `procedural_image("checker", (512, 512))` helper.

On a new machine, record only the missing healthy baseline, then run the gate:

```sh
tools/vivid.sh golden run --ids 2938612768 --update-baseline
tools/vivid.sh golden run --tier quick
```

A missing baseline returns a nonzero exit code. Do not record a baseline with fault
injection enabled. This wallpaper retains the video-tolerant pixel policy; exact trace
comparison detects the reference-size regression in the background and cover projection
uniforms. Passing the pixel tolerance does not mean the pixels are identical.

## Lockstep mode

`capture_vivid_scene.py --lockstep` loads the renderer with `WESCENE_LOCKSTEP=1`:

- the renderer's periodic frame timer never runs and a slow frame never re-requests a draw;
- every draw is one `vivid_scene_producer_step()`; the published frame carries a
  `render_sequence` that must equal the step number, proving no draw was skipped or duplicated;
- scene time advances by exactly `WESCENE_FIXED_DT` per draw (default 1/fps);
- inputs for a step are applied, then `vivid_scene_producer_flush()` drains both renderer
  threads in message order, then the step is drawn — so an event always lands on the draw it was
  scheduled for;
- capture starts only after `vivid_scene_producer_wait_scene_ready()`, i.e. the parsed scene is
  installed and scripts initialized. Step `n` is the `(n+1)`-th draw at scene time `(n+1)*dt`.

The unit test `lockstep_contract_test` checks the timer gate, the swapchain publish numbering
and the determinism helpers without a GPU.

## Input vector

The `attachment-texture` scenario extends `image-transform-blend` with one authored
attachment and two visible markers. Nine states vary receiver size, reference translation,
quarter-turn rotation and doubled scale at fixed camera and zero parallax. Matrix origin
and point results drive the marker positions; exact log expectations also check all nine
components against independently established coordinates. The original Mat4 and blending
consumers remain present. This input covers the selected ordinary query, not every Mat3
method, selector or camera mode.

The first ninety steps retain those attachment states and the original Mat4 translation
consumer. Steps 90–135 append 46 finite operations covering the complete selected Mat4
method set: construction helpers, arithmetic, point/direction transforms, inverse,
decomposition, normal matrix and value methods. Returned components drive the existing
disc origin. `fixtures/mat4_cases.json` stores independent expected components, and the
fixture logs value types, repeated results, retained inputs and independent storage.
The scenario samples 56 PNGs and 55 complete traces; the old PNG-only step 89 is preserved.
The [Mat4 record](../../../we-official/catalog/mismatch/history/2026-09-25-mat4-methods.md)
joins those draws to a resolved-position control and keeps the missing-method negative.
Q54 accepts all 46 returned results and 535 components, with 56 exact PNGs and 55 exact
full traces linking the complete-config consumer to the gate. All 1,023 preceding
fixture samples remain exact; only the 46 new samples are explicitly promoted after
their independent consumer review. This input does not cover exceptional matrices,
arbitrary native transfer or other script classes.

Each field: what it is → where it comes from at runtime → how the harness pins it.

### Frame clock and ordering
- Draw count between samples → renderer timer → lockstep (one draw per step).
- Scene step `dt` → measured frame duration → `WESCENE_FIXED_DT` (scenario `dt`, default 1/fps).
- Order of input/property/media messages vs. the draw → two independent looper threads →
  `flush()` barrier before each step.
- Scene installation vs. first sampled draw → asynchronous load → `wait_scene_ready()`.
- Frame publication → latest-wins ring → `render_sequence` check per step.

### Calendar time
- `engine.timeOfDay`, scripts' `Date`/`Date.now`, `performance.now` → process clock →
  `WESCENE_FIXED_EPOCH` (scenario `epoch`) plus scene time; `TZ=UTC`.
- Script timers (`setTimeout`/`setInterval`), property animations, puppet/model animation,
  camera paths, texture animations → scene time → follow from the fixed step.

### Randomness
- Particle emission ranges, probabilities, prewarm → thread-local engines → seeded with
  `WESCENE_RANDOM_SEED` on the load thread (parse/prewarm) and the render thread (per-frame
  emission) at every scene install.
- `Math.random` → seeded generator installed by the deterministic prelude.
- Per-particle noise (turbulence, sprite frame choice) → hashes of particle state → already
  independent of thread scheduling.

### Inputs (all fixed by the scenario)
- Output size, render scale, fill mode, fps, playback speed, quality switches (reflections,
  volumetrics, shadows, post-processing, anti-aliasing, texture resolution).
- Pointer position and button state, per step (`events`).
- User properties: initial snapshot and per-step changes. A live change is visible on the draw
  after the step it precedes (one-draw latency).
- Media state (title, artist, playback, thumbnail path) and its changes. Scenario thumbnail
  paths are relative to the scenario JSON, for initial state and later events; missing files
  fail the capture before rendering. Absolute paths remain supported.
- Audio spectrum: 128 values (64 left + 64 right) per step from a fixture (`sweep`, `silence`
  or a JSON file). Without a fixture the spectrum is all zeros and the audio paths are not tested.
- Resize and pause/resume events (`lifecycle` scenario).

### Persistent state (isolated per run)
- Script `localStorage`, the shader/texture/package caches → `XDG_CACHE_HOME` and the renderer
  cache path point into a fresh temporary directory (`--cache-dir` to reuse one deliberately).

### Environment (recorded in the manifest; a change means "rebuild baselines", not "regression")
- GPU name, vendor, Vulkan driver id, driver UUID; `libVividScene.so` SHA-256; renderer and
  repository commits; fontconfig font list hash; `TZ`, `LC_ALL`; the scenario hash.

### Not pinned
- Video textures: the decoder is paced by its own pipeline clock. Wallpapers whose logs show a
  decoder graph are classified `tolerant` by `golden init`; their pixels are compared with a wide
  tolerance and their frame traces stay exact. Driving the decoder from scene time is the open
  follow-up that would move them to the exact class.

## Fixtures

`fixtures/generate.py` builds one minimal scene per feature into `.build/golden/fixtures/`
(the `fixtures` tier regenerates them on every run): every official effect on a checker layer,
particle presets, text layers with clock / cursor / audio scripts, property animations in the
three modes, user-property bindings, camera parallax, disabled clearing. Fixtures reference the
shared Wallpaper Engine assets through `VIVID_SCENE_ASSETS_DIR` (defaulting to the Steam install
next to the Workshop root) and carry only procedurally generated textures.
`COVERAGE-MATRIX.md` maps every official scene documentation page to the fixtures or workshop
markers that cover it; regenerate it with `coverage_matrix.py`.

## Observations recorded by the fixtures

- **2026-09-21 — matrix translation results consumed by image position.**
  `image-transform-blend` retains its three layers and uses a Mat4 translation read, Vec3
  copy/arithmetic and chained translation write to position the disc at `(780,540,0)`.
  Three exact log expectations check return identity, an independent vector and the final
  position. The old renderer logs a false setter identity and throws at vector copying.
  The accepted candidate matches an independently authored literal-position control in
  all three configured PNGs and traces; actual disc MVP translation is `-0.1875`.
  These configured results and generated inputs match the fixtures gate. Full trace review
  confines the intended change to layer 2's MVP X translation; the three changed frames
  are explicitly promoted. The remaining 120 fixtures / 922 frames, quick 23 frames and
  full 43 frames stay exact. The inherited click diagnostic's source-line relocation has
  a separate explicit promotion. Old baselines and rejected observations remain preserved.
  A separate configured public Jelly sample confirms actual bone-drag consumption; its
  missing spring recovery remains an open capability. This fixture's Mat4 page mapping
  does not accept all matrix methods, representation details or physics simulation.

- **2026-09-19 — live combo selection and conditional effects (WORKLIST C16.2 / M68/M69, accepted).**
  `effect-live-topology` uses 54 independent image/text pairs across thirteen phases:
  literal combo layer/effect selection, callback-driven selection, retained raw effect
  records and freshly constructed records. Fixed scenario choices include `true`, `false`,
  numeric-looking strings, leading/trailing spaces and Unicode, followed by an unchanged
  final choice. Controls use explicit scenario choices and condition-free resources.
  Accepted renderer `be3ccd2` fails 60 literal-selector checks and twelve callback/input
  checks among 3,393 checks, plus 66 of 702 pixel pairs. Its 1,176 topology/sampler checks
  pass: retained objects keep their constructed records while new objects consume their
  new raw combos; wrapped combos stay unwrapped. Diagnostic errors, warnings and validation
  messages are zero. All thirteen PNGs and 45 traces match golden run
  `20260919-live-topology-input-r0`, whose NOBASE result precedes an explicit first baseline.
  This records the existing defects; it does not accept their behavior. Preserve R0's
  nonexistent material-name observer and R1's earlier input without callback panels.
  The two-file repair separates literal selector and notification equality from expression
  equality. All 3,393 script checks / 702 pixel pairs / 1,176 topology checks now pass;
  all 702 control regions and 156 topology panels remain exact. The configured candidate
  matches thirteen golden PNGs / 45 traces. The complete text review localizes 37 changed
  traces to 26 selector owners and diagnostic text; all other per-layer commands and
  resource metadata stay unchanged. Quick/116 fixtures/full accept 972 samples with one
  explicit candidate promotion covering nine changed samples. All 115 previous fixtures /
  893 samples remain exact, and the entire original baseline plus history is archived.
  Four existing tests pass; 1,160 build warnings remain recorded. This adds bounded coverage
  of the combo page: 87 fixture-covered pages and 53 uncovered runtime pages remain in the
  generated matrix. Other property types, empty conditions, full unchanged/removed-key
  policy, reentrancy and broader topology remain open.
  Exact unsigned `12511af` contains the accepted two-file repair; its source/signature,
  clean renderer and unchanged accepted DSO/configuration are verified.

- **2026-09-19 — created script notifications (WORKLIST C62.1 / M67, accepted).**
  `created-script-properties` uses static, init-created, live-created and recreated
  image/text owners, plain user bindings, alpha scripts, material options and layer/effect
  visibility. Unchanged renderer `08bf730` broadcasts an empty property delta after each
  creation and reapplies existing bindings. A manually written alpha changes from 0.25 to
  0.75 after an unrelated plain creation; new init results and authored script options are
  overwritten. The corrected full-config input records 1,166 failures among 3,018 script
  checks and 172 unequal pairs among 420 independent pixel comparisons, with zero errors,
  warnings or validation messages. Its 15 PNGs / 37 traces match golden input run
  `20260919-created-properties-input-r1` exactly; the explicit first promotion records
  the accepted renderer before repair. Removing creation-triggered dispatch now passes all
  3,018 script checks and 420 pixel pairs; all 420 independent control regions remain exact.
  The configured candidate matches every golden PNG and trace. Only the driver text and
  static/init visibility owners change structural commands; all other per-layer commands
  and resource metadata stay exact after accounting for shifted global command indices.
  Retained tint/alpha values require the script and pixel oracles because the structural
  trace does not expose them completely. Quick/115 fixtures/full accept 959 samples with
  one reviewed M67 candidate promotion; all 114 preceding fixtures / 878 samples remain
  exact, and the entire prior baseline plus its history is archived. Exact unsigned
  `be3ccd2` and its clean renderer are verified. Preserve R0's missing scriptProperties declaration,
  driver-first init assumption, errors and failed missing-storage validation. Those fixture
  corrections are not renderer fixes. This input covers the previously uncovered `init`
  page within ordinary creation scope; active property-callback creation, unrelated or
  removed property keys, additional owners and asset/media/exception timing remain separate.

- **2026-09-19 — effect record admission (WORKLIST M64–M66, accepted).**
  `fbo-record-admission` covers 48 literal type/condition cases; `effect-pass-conditions`
  covers 37 material/copy/swap cases with original override indices and compact selectors;
  `effect-bind-admission` covers 53 binding condition/type/index cases. The accepted repair
  passes 20,464 script checks, 2,400 independent image/text pixel pairs and 1,696 actual
  sampler checks through cold setup, recreation and text relayout. Every control region
  stays unchanged. Verified unsigned renderer `08bf730` contains the five-file repair.
  A matching GPU repeat verifies 720 named-prefix clears, 130 submissions
  and 1,306 completed target lifetimes. Quick/114 fixtures/full accept 944 samples through
  four explicit promotions; all preceding 111 fixtures / 852 samples stay pixel-exact.

  Preserve the first defective baselines: M64 had 292 wrong pixel pairs; M65 had 632 material
  checks / 224 pixel pairs fail and four excluded-body errors. The R0 fixture gate exposed
  M66 when `effect-fluidsimulation` retained a binding to its newly excluded normal target.
  M66's separately pinned R0 reproduction has 256 wrong sampler/pixel pairs and 18 missing
  targets. Its binding parser was unchanged from accepted source. The accepted fluid trace
  removes the normal pass and two unused conditional metadata bindings; all three images
  and remaining command fields are exact. The rejected fluid error was repaired, not promoted.
  Raw construction JSON preserves uint64 values during recreation. Actual format support,
  live user-property topology, admitted unresolved/negative/duplicate slots and other
  owner/lifetime routes remain outside this acceptance. No uncovered user-property page is
  claimed by testing static instance combos; the matrix's 55-page runtime queue remains.

Findings the fixtures made visible; they are pinned as baseline behavior until verified against
the official player and changed deliberately:

- `fbo-dimensions` and `shared-fbo-dimensions` reproduce WORKLIST M62/M63 on unchanged
  `6438872`. The first input has 25 typed sizing cases on image/text owners, including
  authored axes, fit caps, scale, numeric admission/narrowing and minimum dimensions.
  The second keeps a named target alive across overlapping owner deletion/recreation,
  surviving readers and owners with different divisors. All 512 script checks pass,
  but 498 of 664 dimension checks fail. The reader encodes sampled target extents in
  red/green bytes while consuming its color; 656 numeric PNG checks agree with actual
  sampler extents and resolution/texel uniforms. The diagnostic logs retain 136/9 ERROR
  witnesses, including the incorrect rejection of legal 2×2 targets. A recreated short
  text's first acquisition correctly keeps the existing taller target; it is not a repair.
  Later setup incorrectly adopts the new owner's divisor and skips reconstruction when
  reference axes change without changing physical extents. Those branches require both
  dimension and allocation evidence. Original R0 sizing assertions looked up duplicate
  owner names and failed fifty checks; R1 gives replacements distinct names, keeping
  effect IDs/shared targets unchanged. Preserve R0; that fixture correction is not a
  renderer fix. Golden input run `20260918-fbo-dimensions-input-r1` reports only two
  missing baselines, with 48 PNGs / 120 traces exactly linked to the valid diagnostics.
  Its explicit first promotions record the known M62/M63 behavior before production edits;
  no existing baseline is reconstructed. The accepted fifteen-file candidate now passes
  all 512 script / 664 dimension / 656 numeric PNG checks, with zero diagnostic errors or
  warnings. An independent GPU capture matches all 48 PNGs / 120 traces and joins 240
  submissions / 10,247 actual shader draws to 131 completed target lifetimes. Its 142
  surviving-reader draws use the current allocation, including generations 24/27/30 at
  equal 2×2 dimensions. An in-memory stale-generation negative control fails the normal
  trace gate without changing pixels, extents or uniforms. Nineteen candidate promotions
  retain every old baseline; full passes 43 exact samples, and only two cursor-ripple
  samples among 804 previous fixture samples change, as fit stops enlarging their source.
  Exact unsigned renderer commit `47c80b9` and its clean worktree are verified. Preserve the configuration-pin rejection
  and its explicit successor: the changed live selection/two empty saved records alter
  none of 183 explicitly requested projects' settings; diagnostic captures retain their
  original full configuration. The GPU validator's first version incorrectly required
  live lookup names on 475 detached transient output bindings; its corrected version
  verifies their actual retained attachments and lifetimes, keeping strict name checks
  for persistent effect targets. Literal admitted zero scale, both-zero fit ratios,
  oversized/source narrowing and wider owner/conditional/naming/recovery branches remain
  outside these inputs.
- `destroy-callback-clears` accepts the ordinary WORKLIST C07.3/C46.1 layer-callback
  boundary on unchanged `6438872`; it exposes no new renderer defect. Twenty phases
  cover visible/hidden image/text owners, hidden effects and final same-batch reader
  deletion. Eight destroy callbacks append 26 ordered requests; their target clears execute
  after source removal.
  All 270 script checks, 56 live paired regions and 24 source-deleted pairs pass; the
  independent controls use direct shader writes, and the uncleared third target retains
  its seed. The full-config observer repeats forty PNGs and one hundred traces exactly,
  joining 200 submissions / 2,537 actual shader draws and 120 surviving-reader draws to
  66 completed target lifetimes. In the last batch, six targets have only pending-clear
  owners: frame 172 submits their clears and frame 173 retires them. Output/shadow and
  the controller's glyph/shared-white images account for the final four tracked images.
  Run `20260918-destroy-clear-fixtures-r0` adds only `NOBASE` for this new scenario;
  all 108 prior fixtures / 764 samples stay exact. Its forty frames and one hundred
  traces match the diagnostic and receive an explicit C07.3/C46.1 first-baseline
  promotion. No prior baseline is overwritten, no renderer change or repair is claimed,
  and the wider callback/reacquisition/owner/lifetime and C16.2 dimension branches remain open.
- `effect-named-clears` reproduces missing method/membership and actual image/text target
  clears on `fb89806`, WORKLIST M59: 316 checks / 188 failures across 32 phases and 64
  samples. The first configured capture is retained before any golden baseline. Phase 27
  also restores all API image target bands as black, with new target initialization in
  the log; allocation generations and submission lifetime require explicit investigation
  under C07.3. Its original third-target seed expectation omitted owner setup: complete
  four-component clear strings request a reset when effect counts change. C16.2 owns that
  automatic setup behavior independently of named calls. Preserve R0 and record any oracle
  correction explicitly; neither a corrected control nor a new baseline is a renderer repair.
  R1 explicitly corrects phase 26/27 to complete-string setup colors and adds owner deletion
  after the last requested clears. `effect-clear-setup` never calls a named function and
  reproduces M60's missed cold/same-size resets; its third target is explicitly seeded.
  `effect-clear-history` uses partial strings and reproduces M61's lost third-target seed
  across hidden effects, independently of automatic reset flags. The three configured
  R1 inputs total 760 checks / 376 known method failures and 192 samples; first golden run
  `20260918-effect-clear-initial-r0` records all three missing baselines with 192 exact
  diagnostic PNG links and 288 exact trace links. The accepted R0 candidate passes all
  760 checks and 192 exact independent pairs, with unchanged control regions. A Vulkan
  capture repeats those pixels/traces and verifies 310 requested clears, 960 submissions
  and 104 target lifetimes after completed final use. The main input distinguishes A,A,B
  order for two consecutive calls; setup never clears its nonstring third target. All
  six image FBO generations survive owner/effect hiding and discarded shader writes.
  Final deletion releases every clear target; the controller's glyph and shared white
  texture account for the two remaining non-target images. The deletion call is queued:
  final clears submit in frame 312 and actual owners retire in frame 313. Requests from
  destroy callbacks were not covered there; `destroy-callback-clears` above adds the
  ordinary layer event. Other callback and wider setup/owner/permutation contexts remain open.
  Quick/108 fixtures/full accept 11,660 acquisitions / 830 samples through seven explicit
  promotions, with all previous baselines archived. All 105 earlier fixtures / 572 samples
  stay exact; fluidsimulation gains six first-frame declared setup clears, and the two
  effect-selection inputs retain additional hidden image FBO allocations. Those trace
  changes are explicit M60/M61 promotions, not baseline reconstruction.
  One dimension observation remains C16.2: after relayout and recreation with authored
  text `FX`, frame 292 renders the new text source at 311×359 while its six reused named
  effect targets remain 311×717. Both the unchanged baseline and candidate show this.
  Exact API/control colors do not accept those dimensions; shared-name setup/resize timing
  needs independent evidence. No new defect or closure is assigned from this observation.
- `effect-material-bulk` reproduces missing bulk method/membership and consuming values
  on `e38fdaa`, tracked as WORKLIST M58. Its 32-phase input reports 2,344 checks / 408
  failures, with independently encoded scalar/vector/angle colors on image/text owners.
  Named targets retain all eight bands across the command hole. Hidden writes, later
  visibility, relayout and recreation are explicit states. Ordinary angular readback is
  recorded separately and is not the shader-value oracle or an accepted conversion claim.
  The initial R2 input also exposes `Vec4 is not defined`: 31 failed updates and one
  completed phase. At that M58 checkpoint the corrected input used explicit four-component
  objects while Vec2/Vec3 used their constructors, and Vec4.md was uncovered. Q04 above
  later restores and accepts only the selected constructor/component scope through this
  same consumer. R0/R1 shader syntax failures and both failed storage inspections remain.
  R3's repeated source binding did not retain every band. R4 then used the standard text
  uniform `g_Alpha` as a custom backing name: submitted traces write 1 even though the
  material reads 0.125. R5 uses `g_RasterAlpha` for the same public collision test; R6
  increases marker sensitivity and avoids saturation in the recreated angular consumer.
  All corrections preserve the earlier captures and precede the first golden baseline.
  M58 is accepted with all 2,344 checks and 64 exact consumer pairs. A separate metadata
  version transition from sixteen format-3 records to format 4 matches the cold candidate's
  metadata and all 64 PNGs/traces. Quick/105 fixtures/full accept 638 samples with two
  explicit promotions; both old baselines are archived and the previous 104 fixtures /
  508 samples remain exact. No golden baseline is rebuilt. Verified unsigned renderer
  `fb89806` contains the exact accepted change. Its ordinary
  angular getter records 1.5707963705062866 after a bulk input of 90; the shader marker
  independently verifies radians in the draw. This is WORKLIST C44.1, pending native
  public getter/ordinary setter/dynamic-writer evidence. It is not an accessor acceptance.
  Q13 separately accepts ordinary scalar get/set units. Q15 reuses the same fixture's
  phases 21/22/27 to observe ordinary material update callbacks: two cold image/text
  scripts feed their incoming value into the existing gain bands and return their public
  angle to the angle pass; two companion scripts retain an unflagged scalar. A shared
  ready marker follows the original bulk checks, avoiding incidental callback-order
  assumptions. The independent controls and fixed scenario remain unchanged. Recreated
  phase-31 materials keep their original unscripted configurations, so they do not add
  callback coverage. Init-result drawing and animation/user/mixed writers remain separate.
- `effect-material-selection` and `effect-material-name` reproduce M56/M57 on `ef5aa11`.
  The initial golden run `20260918-effect-api-initial-r0` retains both sixteen-phase input
  vectors before any renderer changes. Image/text shader consumers expose command-position
  indexing, last/empty material-name selection, missing material counts and live effect
  name/conversion/script differences. M56/M57 now repair those ordinary consumers: all 2,240
  checks and 64 paired pixel samples pass through relayout, hiding and recreation, with
  unchanged independent control regions. Quick/104 fixtures/full accept 574 samples using
  three explicit promotions; all three prior baselines are archived. Fixture traces change
  only status text glyph counts and atlas extents. Actual material writes are verified by
  apply logs, submitted draws and independent marker colors because retained constants are
  absent from updater uniform traces. Accepted renderer `e38fdaa` contains the verified
  candidate. Both full-config R0/R1 diagnostics remain preserved.
  M56 R0's control scripts depended on `thisObject.tag` before the material-owner contract
  was established. R1 retains 160 observations of the owning layer name with an undefined
  tag; independently authored per-pass tags isolate that earlier selection/name acceptance.
  Q14 revisits this specific observation using the public material-property contract. The six
  cold-owner selection scripts now read their actual material tag to choose the level band,
  with independent API-driven regions and authored colors as controls. Exact result logs
  additionally observe material membership and the separate `thisLayer` name. Those six
  scripts also assign undefined and null to the declared scalar level, checking unchanged
  readback and continued numeric draws; the error/warning gate detects rejected writes.
  This input covers a concrete initialization write exposed by the owner correction. Phase 15's
  recreated controls retain the original fixed-tag scripts and their readback observations;
  they do not extend the new read-driven scope to arbitrary creation or lifetime cases.
  The old-renderer negative remains recorded separately. The explicit shared phase preserves
  the separate C62.1 initialization observation.
- `layer-effect-selection` and `layer-effect-selection-lifecycle` expose M55 on `e65483e`:
  image/text layer proxies have neither `getEffect` nor `getEffectCount`, and the runtime
  selection key uses the effect resource title instead of its scene instance name. The
  unchanged-source diagnostics record 392 failed membership checks. Two first baselines
  retain all 40 samples before the repair. M55 adds exact named/indexed selection,
  null results for rejected inputs and counts that include hidden effects. Each query is
  encoded in rendered status text; real tint/tag shaders and named output targets pair API
  consumers with independent effect-script controls. The ten states include duplicate,
  numeric, omitted, empty, Unicode and wrapped names, hidden owners, text relayout and
  dynamic recreation. All 4,226 script checks and forty consuming pixel pairs pass through
  240 submissions and 2,870 actual draws. Quick/102 fixtures/full are accepted with four
  explicit promotions and all four prior baselines archived. WORKLIST C46.2 is accepted;
  C46.1's other effect APIs remain open. The accepted renderer commit is `ef5aa11`.
  The initial controller font overlapped the consumer region and is retained in the R0/R1
  diagnostics. The corrected controller ends at row 111 and comparisons start at row 145.
  The lifecycle control also restarts at its authored phase zero after creation, until another
  property event arrives; the corrected fixture supplies its current input through `shared`
  before the new control's first update. This explicitly changes only that control's phase-5
  samples, preserving the original baseline and rejected candidate. Native initialization
  applicability remains a separate WORKLIST C62.1 observation.
  Two observation limits are retained: the current `console.log` host hook emits no record,
  so diagnostics persist query data in isolated localStorage; structural traces record
  updater uniform writes but omit retained material constants. Target/pass traces, material
  apply logs and paired pixel equality jointly verify the actual consumers. These limits
  are registered in WORKLIST and are not hidden by baseline replacement.
- `named-target-retirement` exposes M54 on `400a024`: obsolete destination names and
  pooled target images remain after both complete owner-deletion batches. The initial
  diagnostic records four unreferenced names and twelve transient images / 278,528 bytes
  in each empty phase. The candidate retires them after completed final use while retaining
  hidden/shared owners and inputs selected again later. `named-target-parent-retirement`
  adds two cycles of first/last-child setup, nested collision names and surviving parents;
  a size write alone does not reselect targets until the parent boundary callback runs.
  `named-target-dependency-retirement` keeps an actual private-target reader alive after
  its source owner is removed, then exercises shared text, multiline relayout and reset.
  All three configured pairs retain 60 exact samples, 600 submissions and 3280 actual
  draws per side. Every target destruction follows its completed final GPU use, and each
  final empty phase retains only the output and shadow atlas. The existing effect texture
  fixture changes only its tracked image count; all 344 previous fixture samples stay exact.
  Their first accepted baselines and that resource-only change are explicitly promoted for
  M54, with the previous baseline archived. Arbitrary callback reacquisition, full glyph/video
  lifetime and overlapping reloads remain separate WORKLIST C07.3/C07.4 branches.
  The original controller also exposes an independent `getEffectCount()` absence: 200 script update
  errors are preserved in `named-target-retirement/baseline-extent-r0`, without a baseline.
  The current status probe records the method's `undefined` type instead of calling it.
  WORKLIST C46.2 / M55 now owns native applicability and consuming API verification.
  Adding the methods deliberately changes this status text from `undefined` to `function`;
  the other named-target consumers must remain exact.
- `owner-destroy-callback` exposes M53 on `ecf860e`: deleting a model whose material script
  was registered after a surviving layer script crashes when its destroy callback creates
  another scripted image. Run `20260917-owner-destroy-baseline-r0` stops at draw 41 and
  records no baseline. The full-config debugger reproduction identifies a moved-from null
  script entry during nested property dispatch. M53 now removes registry list nodes without
  moving surviving instances. This fixture retains a hidden shared model and invokes its
  later removal; `owner-destroy-callback-batches` repeats two lifetimes and removes both
  remaining image owners in each final batch. The configured diagnostics verify 360
  submissions / 700 actual draws, callback identity, retired timers/uniforms and six source
  image releases after completed final use. All 35 samples equal the golden captures.
  Both new entries receive their first complete baselines through explicit `M53:` promotions
  after report/trace and runtime review; the original crash has no baseline and remains
  preserved. All 95 earlier fixtures stay exact. Final quick, 97-fixture and full gates pass
  all 410 samples exactly. Numeric layer IDs can repeat after deletion; separate script
  identities and resource generations distinguish the new lifetime. General callbacks,
  video/target/parent retirement and overlapping reloads remain open in WORKLIST.
  The accepted renderer change is `400a024`.
- `fixture:userprop-color` authors a `genericimage2` material without `VERSION`; that branch
  consumes brightness/alpha and has no RGB-tint consumer. The renderer does copy authored
  combos. An isolated full-config control with `VERSION=1` preserves initial white output
  and applies live RGB multiplication to the complete image, with the background unchanged.
  The [bounded color-consumer diagnosis](../../../we-official/catalog/mismatch/history/2026-09-20-image-color-selection.md#result)
  retains the original input and rejects the earlier claim that the renderer never defines
  the combo. This observation does not accept the public Tint-effect tutorial or other shaders.
- The official `fluidsimulation/effect.json` is not strict JSON (trailing commas); the generator
  normalizes its copy, as the editor does when saving a project.
- The geometry-shader particle pipelines emit a Vulkan validation warning about an output
  location without a matching fragment input (recorded as a witness).
- Live user-property changes take effect on the draw after the one they precede.
- `material-pass-shader` compares an instanced shader override with an independently authored
  resolved material. On `02f80eb`, the override panel still draws the base shader while the
  control draws the selected shader. The initial run `20260917-material-pass-shader-baseline-r0`
  records this M52 reproduction; it is not accepted correct output. The generator's explicit
  `files`, layer `model` and `instance` declarations preserve independent fixture inputs.
  The additional `material-pass-*` fixtures expose ignored raster overrides, replaced nested
  records, empty texture selections and effect instance indexing across commands. Independent
  resolved panels also cover shape program selection, script-created replacements and the
  actual scene reflection output. Depth occlusion fixtures turn state differences into pixel
  differences. M52 now resolves these inputs before typed material interpretation: all 87
  candidate samples match the independently authored panels, and every control half stays
  unchanged. The 21 intended fixture failures in `20260917-material-input-fixtures-r0` are
  explicitly promoted after complete trace and configured pixel comparison; the original
  runs remain defect observations. The existing 66 fixtures stay exact, quick passes all
  six entries and full `20260917-material-input-full-r0` passes all eleven entries exactly.
  `material-pass-usertexture-record` now uses `fixture-material-input-events`: a gradient at
  load, rings at step 20, and authored reset at step 40. The earlier `fixture-material-inputs`
  run has no applied events and stays historical. Fixture selection now generates the current
  index before choosing the scenario, so an explicit fixture id uses its declared input vector.
  `asset_files` imports reusable authored fixture shaders; `objects` and `camera` admit explicit
  owner and view controls alongside generated image/text layers. The initial command-index
  capture with unequal copy extents is excluded; its corrected baseline uses two declared
  matching FBOs and has no Vulkan-validation witnesses. Unequal-copy behavior remains a
  separate open command case. The raw-input audit distinguishes an omitted null child from
  the direct control's explicit null binding, while preserving deeper nulls in copied records.
- M51's two `material-texture-retirement` fixtures cycle shared user selections, retain
  a hidden peer, revisit released inputs and reset to the authored texture. The effect
  variant also keeps its source material alive through private drawing. Initial runs
  `20260917-084621` and `20260917-085113` on `5ad1cb0` retain both unused replacement
  images after reset. The accepted repair returns the direct scene from five tracked
  images to three and the effect scene from seventeen to fifteen; destination-image
  residency is a separate boundary. All 28 samples, commands, inputs and uniforms stay
  exact. Run `20260917-090335` is explicitly promoted for M51, preserving both initial
  runs; GPU observations confirm completed final use before each imported-image release.
  The music-capsule scenario also releases unused placeholders and its removed thumbnail:
  `20260917-090203` is promoted for the resource-only change, and full run
  `20260917-090911` passes all eleven entries. These fixtures do not close the complete
  material API, video retirement or arbitrary callback/deletion behavior.
  The accepted renderer change is `02f80eb`.
