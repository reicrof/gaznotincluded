# One scene geometry contract for Fieldwork

**Status** — Implemented in Fieldwork and integrated into Grenville. The design and rollout below record the original baseline and acceptance criteria. Implementation notes and measured results follow at the end.

## Decision

Give every submitted batch the same way to describe **what it does in the scene**. Keep the efficient data formats for map placements, repeated boxes, named mesh parts and animated skins. Resolve their behavior once, before any camera culls them. Cameras, shadows, probes, decals, picking and editor diagnostics consume that result.

The test of the design is simple. Replace a lodge wall built from boxes with a GLB part. With equivalent material, placement, surface data and policy, the wall still reflects in the eye, casts the same shadow, accepts the same bullet mark and remains selectable. The change belongs in the wall's authoring code. No renderer feature should need a patch.

**Ship in two milestones.** First prove the contract with static reflections in a mixed scene, including one working Grenville probe. Then finish moving the other consumers onto the contract and retire the old switches. Both milestones are part of the feature.

[Author API](#what-a-game-author-writes) · [Engine design](#one-implementation-behind-the-api) · [Probe capture](#capture-is-a-view-of-the-submitted-space) · [Grenville](#grenville-as-the-first-client) · [Rollout](#delivery-order-and-merge-gates) · [Tests](#required-tests)

## Why this needs an engine change

These observations come from the local working trees based on Fieldwork `617187f` and Grenville `c6be511`. Paths starting with `G/` refer to this repository. Engine source paths below are relative to `../Fieldwork/src/fieldwork/`. Engine test and documentation paths start at `../Fieldwork/`.

| Today's behavior | Design consequence |
| --- | --- |
| `draw.h` already puts maps, rigid batches, parts and models in one `fw_scene_draw_t`. `rendering/renderer.c` plans the view tree before drawing it. | Extend the existing scene submission and planning step. Keep a single source of poses, IDs and materials. |
| `rendering/renderer_probes.c` builds a capture scene from maps and environment, then draws maps and sky. `rendering/renderer_decals.c` already discovers maps and fixed boxes. `rendering/renderer_shadow.c` caches stable maps separately from moving casters. | These features currently disagree about which objects constitute the fixed world. Share that decision. Keep each feature's own visibility and cache rules. |
| `G/src/lodge.c` builds three layouts from authored data. `G/src/view.c` submits fixed boxes and groups movable and fixed parts by asset. `G/tests/editor.c` explicitly checks for zero map draws. | A loaded map file, a GPU map placement and a fixed surface are three different things. Grenville must work with zero map draws. |
| The current Grenville scene has PBR enabled and zero probes. A temporary offscreen 256 px probe at the eye captured **six faces on every one of seven frames**. The lower half of the gold looked nearly black. | The probe missed the scenery. Separately, `scene_key()` includes fog range and sun intensity, both animated in `G/src/power.c`. Fix the image and the refresh rate independently. |

The measured filtered cube occupied 4,194,288 bytes. This excludes temporary color, depth and upload storage. The experiment used software Vulkan. Use these figures for correctness checks. Measure GPU timing separately.

### Why keep typed batches?

A repeated box needs one mesh and a compact array of poses. A GLB part carries authored materials and optional shape keys. A character may need a different joint palette per instance. Flattening all three into a single mesh format would force the engine to recreate those distinctions during drawing. Adding boxes directly to the current probe loop would leave every future pass responsible for rediscovering the same rules.

Use this design rule in review. A new geometry source supplies its data, bounds, supported operations and draw implementation in one place. A new pass asks the shared scene for eligible ranges. Only operations that actually need a new representation, such as intersecting a skinned triangle, should require specialized code.

## What a game author writes

Keep the four typed arrays as the only submission storage. Each batch or map placement gets a trailing `geometry` member of the same type. A static wall takes one declaration regardless of its source. Changing the mesh requires changing only its typed payload.

```c
// C11 SDK example. All arrays here live in the level or frame arena.
fw_rigid_batch_t *boxes = fw_scene_rigid_batches(scene, ctx->frame, 2);
boxes[0] = fw_rigid_boxes(walls, wall_count);
boxes[0].geometry = fw_geometry_static();
boxes[1] = fw_rigid_boxes(loose_props, prop_count);
boxes[1].entities = prop_ids;
boxes[1].geometry = fw_geometry_movable();
boxes[1].geometry.enable |= FW_GEOMETRY_PICK;

fw_part_batch_t *parts = fw_alloc_push_struct_array(ctx->frame, fw_part_batch_t, 2);
parts[0] = (fw_part_batch_t){.part = beams, .poses = beam_poses,
                            .count = beam_count, .geometry = fw_geometry_static()};
parts[1] = (fw_part_batch_t){.part = prize, .poses = prize_pose,
                            .count = 1, .geometry = fw_geometry_movable()};
scene->parts = (fw_parts_t){.batches = parts, .count = 2};
```

The prize can stay still for a whole match and disappear in one tick. It is movable for caching purposes. Its gold samples the room, while the room's cubemap stays free of the prize. A fixed decorative mirror can instead use `fw_geometry_static()` and set `geometry.disable |= FW_GEOMETRY_CAPTURE`. Both cases use the ordinary PBR material.

### Public rules

Add `fw_geometry_policy_t` in a small dependency-free public header shared by `draw.h`, `parts.h` and `animation.h`. Expose it through the normal SDK include chain. Keep `fw_geometry_static()` and `fw_geometry_movable()` as value-returning inline helpers. A policy contains a mobility enum and two unsigned masks, `enable` and `disable`.

| Setting | Contract |
| --- | --- |
| Mobility | `AUTO` uses the source default. `STATIC` means stable between deliberate edits. `MOVABLE` permits arbitrary changes each frame. Changes to static data still invalidate affected caches. |
| `VISIBLE` | Draw in world cameras and eligible secondary views. Overlay placement comes from the existing overlay API. |
| `CAST_SHADOW` | Contribute to applicable light views, even off camera. Static casters may reuse depth. Shadow reception stays a material and lighting concern. |
| `CAPTURE` | Appear inside static probe images. Sampling those images depends on PBR, renderer settings and spatial influence. |
| `PICK` | Participate in scene rays using the available hit representation. An invisible query proxy can opt into picking alone. |
| `DECALS` | Allow marks. Fixed receivers use world projection. Movable receivers use supported local surfaces and entity bindings. |

Resolve source defaults, apply explicit mobility, derive dependent defaults, then apply overrides. Reject overlapping masks, unknown bits and explicitly requested unsupported capabilities. Static capture requires static mobility. Disabling visibility suppresses inherited shadow and capture passes. Explicit shadow-only or capture-only contributions are allowed. Picking and marks stay independent. An inspector must show the result and the reason for each exclusion.

| Input | Default behavior after migration |
| --- | --- |
| Stable uploaded map | Static, visible, casts, captured, world marks when a surface exists. Existing collider and editor selection rules apply. Transient `moving_blocks` uploads default to movable. |
| Rigid boxes | Movable, visible, casts. Opt into rays. Static boxes join captures and world projection. Preserve anonymous box hits and pick-only proxies. |
| Named GLB parts | Movable, visible, casts. Preserve picking for eligible entity-backed instances loaded with surface data. Static parts join captures. World projection requires a usable local surface. |
| Skinned models | Movable, visible, casts. Use `pick_skin` and the displayed pose for hits. Support existing bound marks. Reject static capture of live skins in this release. |
| First-person equipment | Can sample the world's lighting. Never enters world caches, rays, shadow lists or primary visibility reports. |

A policy applies to a batch or placement. Split mixed instances by policy while keeping parallel poses and IDs aligned. Preserve authored submesh materials, node IDs and placement transforms. Split an uploaded mesh into placements or authored ranges where distinct policies are genuinely needed. A missing optional surface disables that default capability and appears in diagnostics. Explicitly enabling it must produce an actionable validation error.

## One implementation behind the API

### 1. Resolve the entire scene before culling

Introduce a CPU-only resolver under `geometry/`. Give it a small internal descriptor per nonempty batch or placement, containing the source kind and index, borrowed typed range, resolved policy, supported capabilities, material and surface references, bounds provider and identity. Keep per-instance data in the existing arrays. Zero-count ranges and unpopulated streamed map slots remain legal.

* Use the same pure resolution functions in `geometry/picking.c` and the renderer. A CPU query needs neither GPU visibility data nor a second scene build to discover policy. Expose a read-only SDK query by source kind and batch index for tools, tests and the F12 inspector. Return resolved mobility, supported and enabled masks, and diagnostic codes by value.
* Extend `plan_view()` and `plan_geometry()` in `rendering/renderer.c` to build a frame-local plan for each submitted space. Validate the full view tree, including hidden branches. Preserve atlas repacking, checked capacity arithmetic, overlay separation and the existing retry on overflow.
* Each pass selects eligible ranges, culls with its own view, then dispatches to the existing map, rigid, part or skin drawing code. Keep instancing, palette grouping, solved poses, material bindings and required upload order. A single asset can appear in both static and movable batches. Never merge away the distinction.
* Preserve the current per-view mask width. Process cube faces as separate views using the camera draw slot. Keep sun and local shadow indices local to their lighting plan. This avoids hard-coding twelve extra probe bits or multiplying every object's camera data by six.
* Retain no borrowed pointers after submission. Renderer caches own only derived storage and durable identifiers. Keep simulation, collision shapes, asset ownership and replay schemas unchanged. No second object registry, duplicate scenery draw, conversion to a synthetic map or per-object heap allocation.

### 2. Give derived data precise lifetimes

Treat identity, geometry and appearance as separate inputs. Use stable upload generations, authored placement IDs and entity generations where available. Allow anonymous instances. Use value-based signatures for their effective data. Distinguish duplicate placements and repeated entities. A frame array offset identifies a draw within that frame only.

| Derived data | Rebuild when |
| --- | --- |
| Local mesh and surface acceleration data | Geometry, retained surface data or asset generation changes. |
| World receiver index | Eligible membership, local surface, instance transform or supported deformation changes. A lamp changing color leaves the index intact. |
| Fixed local shadow depth | Caster membership, depth-producing geometry, transforms, cutout coverage or light projection changes. A tint-only edit leaves cached depth intact. |
| Probe image | Captured geometry, transforms, effective materials, stable lighting, capture center, resolution or revision changes. |
| Camera visibility and moving draws | Evaluate with the current view and published poses each frame. |

Compute each needed signature once per space. Start with a conservative scene-wide signature per consumer. A changed static wall may invalidate both probes. Use value comparisons over meaningful fields, canonicalize defaults, exclude padding and addresses, and reuse asset-level content generations. Keep signatures stable across scratch relocation and harmless reorderings of independent opaque batches. Preserve order where it affects output. Never hash raw texture or vertex buffers every frame. Add spatial invalidation only if profiles justify its complexity.

## Milestone 1 — Reflections that see the whole fixed world

### Capture is a view of the submitted space

1. Pass the prepared root geometry from `renderer.c` into `gpu_prepare_probes()` before `encode_view()`. Preserve the primary scene's probe slots, explicit-first ordering, map placement translations and PBR feature gate. Skip capture work and its signature entirely with no enabled slots.
2. Replace the maps-only frame in `renderer_probes.c` with a capture view over eligible ranges. Factor frustum classification and instance packing out of `renderer_visibility.c`. Use the six existing cube bases and face frusta. A wall behind the player can be the most visible object in a mirror. The main camera's occlusion result and the probe's influence box are both invalid capture culling bounds.
3. Dispatch `gpu_draw_maps`, `gpu_draw_rigid` and `gpu_draw_assets` through the same world draw routine as the camera. Reuse effective transforms, palettes, part weights, tints, material textures, emission, face orientation and depth tests. Bind the nonrecursive PBR pipelines. Preserve sky, linear HDR capture, roughness prefiltering and box projection. Keep camera shadows, live actors, windows, decals, particles, volumes, UI, exposure and bloom out of the capture.
4. Share immutable mesh ranges. Reserve safe transient instance and uniform ranges for all encoded views, or cycle a dedicated upload buffer only on refresh. Never overwrite an in-flight face or the later camera and first-person streams. Keep capture scratch bounded and release it after encoding. Do not increment primary visibility, selection, camera draw or shadow counters for probe work.
5. Publish a new cube only after all six faces and mip levels are complete. On recoverable refresh failure keep the last complete result for that space, or fall back to ordinary PBR on first use. Report the error, leave the slot dirty and bound retries. On submission failure or device loss invalidate affected GPU data. A replacement world must never sample the previous world's cube.

### Separate steady lighting from animation

Add an optional frame-borrowed `scene->probe_lighting`. Its proposed `fw_probe_lighting_t` contains an optional environment and a span of steady local lights. This describes the lighting **during capture**. It adds no lamps to normal views.

* With no override, preserve the resolved scene environment, time-zero weather and authored map lights. Ordinary `scene->lights` stay live-only. With an override use its environment if supplied and add its stable fixtures to authored map fixtures. Give each fixture a single source. Resolve map bindings once using the existing precedence rules.
* Compute the lighting signature from the exact values passed to capture. Include relevant effective sun, sky, fog, interior, finishes and enabled fixture properties. Ignore camera position, weather time, shadow bookkeeping, unused union members, animation clocks and post-processing. Keep real changes to the default environment observable.
* Preserve the two stable slots and 64–512 power-of-two face sizes, default 256. A center, resolution or manual `revision` change dirties that slot. Extents and blend changes update sampling uniforms only. Unchanged frames must perform zero capture draws, uploads and filtering.
* Use `defer_probe_capture` while dragging. Keep the last completed image for the same world. On commit compare once, on cancel reuse unchanged data. Disable or remove slots cleanly. Release obsolete images, including after reload and world replacement.

### Authoring and diagnostics

Keep the existing F12 **Reflection probe** marker, its box gizmo and the `probe`, `probe_blend` and `probe_resolution` fields. Reuse `maps/lighting.c` validation. Expose a read-only `fw_map_asset_t` probe accessor so a custom map loader can copy validated descriptors from `fw_map_file_asset(file)` before closing the file. Apply placement origin once. A game that already submits that placement can continue using `use_map_probes`. Avoid registering a marker twice.

Add a read-only F12 view showing selected source, placement or entity, mobility, resolved participation and reasons for exclusions. For each probe show center, box, resolution, last refresh reason, contributor counts by source, faces this frame, filtered bytes and peak scratch. Include a capture-only visibility preview and face thumbnails on demand. Repeated refreshes should identify the changing input, such as a material tint or sun intensity. Keep readback out of normal frames.

### Grenville as the first client

| Location | Planned change |
| --- | --- |
| `G/src/lodge.c` and `G/maps/grenville.glb` | Author one standard probe near the northwest eye as an independent marker. Copy the decoded descriptor into the presentation data for the active map. Preserve strict typed lodge groups, current map validation, zero render-map placements and all three layout choices. |
| `G/src/poses.h` and `G/src/view.c` | In `mesh()` and `grouped()` group by part **and** policy. Size batch and offset storage for the resulting groups instead of assuming 240 groups. Keep owners aligned. Mark stable lodge art, ground, pedestal and fixed decorations static. Leave swaying trees movable in the first release. |
| `G/src/power.c` and `G/src/lighting.c` | Resolve the powered or outage preset once. Derive a steady, representative moon and fog sample and unmodulated fixture values from it. Derive the live environment and lamps with wind, pulse, sway and flicker afterward. Use the same steady source for `lighting_glass()`. |
| `G/src/view.c` and `G/src/lighting_editor.c` | Submit the steady sample to probes. Keep `golden_eye()`, `eagle_lights()`, pickup lamps and other transient effects live-only. Keep the eye, shards, dropped gun, players, movable furniture and vehicles out of captures. Preserve normal shadows, lighting and interaction. Defer refresh through edits. |

Start the trial at the eye marker near `(-27.65, 1.93, -26.35)` with half-extents `(3.5, 2.5, 3.5)` metres, 0.65 m fade and 256 px faces. Inspect each face for clipping through the pedestal or walls and move the center into free space if needed. Keep the marker alive after capture so the dropped pistol reflects the same surroundings. Check first-person reload inside, across and outside the fade. Outside the volume the weapon returns to normal environment lighting. Reserve the second slot for a measured interior need.

Hold gold materials, bevels, exposure and accent lights constant for the first comparison. Save matched probe-off and probe-on images of the eye, dropped weapon and held slide from several angles. Look for recognizable ground and wall shapes, highlights that move with the viewer, readable engraving, and no image of the eye left after pickup. A dark night scene may still need art direction. Evaluate lighting changes separately.

## Milestone 2 — Finish adopting the contract

| Consumer | Implementation and boundary |
| --- | --- |
| Camera, secondary views and occlusion | Use resolved visible ranges in `renderer_visibility.c`, `renderer_occlusion.c` and `scene_window.c`. Compute per-view frusta and clipping. Only trusted opaque occluders may hide other geometry. Preserve the primary camera's entity report and first-person depth clear. |
| Sun and local shadows | Replace map-only fixed membership and `same_maps()` in `renderer_shadow.c` with the fixed caster signature. Split mixed instance ranges between the fixed and moving atlases. Keep local update intervals, projection changes, sun coverage and transient-map behavior. Test that each caster enters the correct depth layer exactly once. |
| World and attached decals | Extend `renderer_decals.c` and `decal_surface.c` to index eligible static part transforms alongside map and box surfaces. Reuse retained local trees from `fw_renderer_load_pickable_parts`. Support undeformed parts first. Diagnose unavailable or deformed static receivers. Keep moving and skinned marks bound to live owners. Picking a static surface must never also generate a moving mark. |
| Rays and selection | Apply the policy in `geometry/picking.c` before testing candidates. Keep `fw_scene_ray_next` ordering, continuation, tags, normals, skin weights and display poses. Preserve fixed physics hits and existing editor node selection. Render-map triangles alone must never start blocking gameplay rays. |
| Skylight | Route existing map enclosures and rigid opening blockers through supported capabilities in `renderer_skylight.c` and `skylight.c`. Report missing enclosure data. A combined enclosure bake from arbitrary batches is a separate lighting algorithm and outside this release. |
| Lifetime and playback | Build from the same published scene for play, editor, rewind and review. Recompute signatures on seek. Stage replacement data with the candidate level, switch only on activation and keep the active plan intact on failure. No GPU handles, caches, mutable counters or emitted events enter saved gameplay state. |

### Compatibility and removal

Translate `FW_RIGID_DRAW`, `FW_RIGID_PICK`, `FW_RIGID_STATIC`, `FW_RIGID_NO_DECALS`, `no_pick` and `no_decals` at the resolver boundary only. An all-zero policy preserves legacy input semantics during migration. Specifically keep an old zero-flags rigid batch hidden. Document the intentional expansion of fixed rigid participation in probes and shadow caching. Honor old opt-outs, reject contradictory explicit overrides and allow compatible constructor defaults.

Append fields for source migration. Bump `FW_GAME_PLUGIN_ABI` in `reload.h` for changed public layouts, rebuild host, modules and SDK together and reject stale plugins. Compile old and new sample clients against the packaged headers. Migrate engine callers, optional samples, tests, Grenville and SDK examples. Deprecate old controls for one SDK transition, then remove them at the next announced breaking release with its own ABI bump. The compatibility translator is the only temporary layer.

## Delivery order and merge gates

Each row is a reviewable change. Land engine support before switching the game to it. Keep the existing rendering baseline runnable between changes.

| Order | Work | Evidence required to advance |
| --- | --- | --- |
| 1. Characterize behavior | Extend `test/tests/pbr.c`, `visibility.c` and `bench_probes.c`. Build equivalent map, box and part fixtures, plus mixed and zero-map scenes. Save matched Grenville frames and counters. | Existing behavior is recorded. A separate reproducer demonstrates missing geometry and refreshes from animated lighting. |
| 2. Introduce policy | Add public types, the pure resolver, validation, compatibility translation, SDK export and ABI checks. Wire camera eligibility through the prepared plan. | Table-driven tests cover every default, override, invalid pair, pick-only case and mixed batch. Existing clients compile and camera output matches. |
| 3. Share view planning | Factor view selection, packing and drawing. Run probe faces through that path. Retain current capture exclusions. | An offscreen fixed emitter appears through the mirror using each source. A movable blocker stays absent. Two probes, a portal, shadows and a weapon render together without corrupted buffers. |
| 4. Stabilize and author probes | Add steady lighting, precise keys, map asset access, deferred editing, reason counters and failure handling. | The refresh matrix below passes. Marker validation, save, undo, redo and reload agree with runtime. |
| 5. Integrate Grenville | Classify batches and lamps, add one probe, extend `G/tests/editor.c` and the offscreen capture driver. Keep `!scene->map_count` and replace the raw flag assertion with a resolved-policy assertion. | **Milestone 1.** All three layouts and four power stages pass. Capture, pickup, reload and re-drop preserve gameplay and deliver a visible improvement. |
| 6. Migrate remaining consumers | Move shadows, then rays and decals, then occlusion and skylight capability checks. Split into separate reviews with the same fixture. | Replacing a wall's representation preserves supported behavior. Fixed and moving casters never double draw. No missed picks, doubled marks or stale surfaces. |
| 7. Finish the SDK | Ship the inspector, examples, migration guide and benchmark report. Audit source-specific flags outside adapters. Update `docs/modules.md`, `rendering.md`, `lighting.md`, `effects.md`, `mesh-parts.md`, `skylight.md` and `G/README.md`. | **Milestone 2.** A new client builds a mixed scene using only the packaged SDK. All in-tree clients use one policy. Schedule the compatibility removal against a named SDK release. |

### Required tests

Use a mirror facing a colored wall behind the camera. Swap only the wall representation. Assert region colors with a tolerance and inspect depth with an intervening fixed occluder. Repeat without any map placement using a part receiver. Check mirrored and nonuniform transforms, material changes, an empty streamed slot and repeated instances of the same asset. Keep `test/tests/pbr.c` coverage for box projection, overlap and the existing moving blocker.

| Test event | Expected `probe_faces` and outcome |
| --- | --- |
| No probes, PBR off or `FW_RENDER_REFLECTIONS` off | 0. No resident filtered cubes after teardown. |
| One enabled cold slot, then 600 rendered frames with moving camera, changing wind, flicker, swaying trees and live actors | 6 once, then 0 on every frame with unchanged steady inputs. |
| Capture eye, drop or fire weapon, toggle first-person view | 0 for these events alone. No stale prize, muzzle flash or UI in the cube. |
| Change influence extents or fade, reorder independent opaque batches or relocate scratch | 0. The influence changes immediately where applicable. |
| Move a probe, change resolution or bump its revision | 6 for that slot only. With two warm probes its neighbor stays cached. |
| Add, remove, move or reload a fixed contributor, change its finish, or commit a different steady lighting preset | 6 per affected slot once, then 0. Unchanged effective power stages reuse the cube. |
| Drag a marker or light, cancel, then repeat and commit | 0 while deferred, 0 on cancel, one refresh per dirty slot on commit. |
| Seek across an outage, return to the same recorded frame, restart a layout or fail a candidate load | Match a cold render of the target state. Never mix worlds. A rejected candidate leaves active images valid. |

For the other passes, run `test/tests/parts.c`, `occlusion.c`, `portals.c` and `visibility.c` with the shared fixture. Compare primary entity reports and images with occlusion on and off. Verify attached marks follow a moving owner and disappear on destruction, world marks survive cache rebuilds, and stale IDs never identify a recycled entity. Check near-capacity atlas repacking, repeated reloads and allocation failures.

### Performance and verification

Measure on the same hardware, build, resolution, map, camera path and ticks. Compare the old engine without probes, new engine without probes, one cached probe and forced refreshes separately. Use paired runs after warmup, exclude readback, and report CPU and GPU frame times, median and p95, draw counts, upload bytes, fixed shadow reuse and peak memory. Time first-use shader compilation separately. Keep the software renderer for correctness tests.

Proposed review thresholds are **zero extra draw calls** with probes off, **zero capture work** on a cache hit beyond eligibility and key checks, and investigation of repeatable regressions over **3%** in median or p95 with probes disabled. Verify one filtered 256 px cube stays near 4 MiB and repeated edits reach a memory plateau. If a power transition hitches, measure a lower face size first. Consider scheduling complete replacement captures across frames only with evidence of a remaining spike.

Run these commands during implementation, one preset at a time. In Fieldwork use `--base REV` on the focused preset for committed changes. Also build a clean engine-only checkout without `test/`.

```sh
# From Fieldwork
python3 test/tools/test_quiet.py quick
python3 test/tools/test_quiet.py focused
python3 test/tools/test_quiet.py full
zig build -j4
zig build -j4 -Dsample=false package-sdk

# From GazNotIncluded, against that Debug SDK
export FW_TEST_OFFSCREEN=1
zig build -j4 -Dfieldwork-sdk=../Fieldwork/zig-out/engine test
zig build -j4 -Dfieldwork-sdk=../Fieldwork/zig-out/engine test-editor
zig build -j4 -Dfieldwork-sdk=../Fieldwork/zig-out/engine test-replay-contract
```

**Rollback.** If the visual or performance gate fails, leave the Grenville marker disabled and preserve current gold and direct lighting. The engine feature switch isolates probe sampling and capture. Revert a failing consumer migration independently while keeping the common resolver and its tests. Never ship a Grenville-only capture path.

**Done means** an SDK user can build a mixed room, add a probe in F12, understand why an object appears in each pass, and change that object's representation without reimplementing lighting, selection or surface rules. The engine example and Grenville must demonstrate this using the same API.

## Implementation notes and measurements

Fieldwork now resolves a `fw_geometry_policy_t` for each submitted range. The range index points back into the existing typed arrays. A view keeps the resolved operations and capabilities, and the CPU query `fw_scene_geometry` exposes the same decision outside the renderer. The SDK includes a mixed room example in `draw.h`. The migration guide in `docs/rendering.md` covers legacy flags through ABI 75 and schedules their removal for ABI 76.

Grenville reads two markers from `maps/grenville.glb`. **Northwest gold reflection** is centered at `(-27.65, 1.93, -26.35)` m with half-extents `(3.5, 2.5, 3.5)` m and a 0.65 m fade. **Lodge interior reflection** is centered at `(0, 2.65, 0)` m with half-extents `(20, 3.1, 17)` m and a 1.5 m fade. The roof attenuates the outdoor environment separately from the local lights. The Eagle has no attached light sources. The submitted space has zero map placements. One fixed box batch and six fixed GLB part batches supply the scenery. The eye and both weapon views sample the ordinary PBR reflection path. Moving vegetation, actors and the prize itself stay out of the cube. A replacement level changes `probe_space`.

Open F12 and press F8 for the geometry inspector. Use `[` and `]` to browse ranges, `P` to switch slots, `C` to preview contributors and `T` to read back the faces on demand. To reproduce the comparison with a matching Debug SDK, run the following in Grenville.

```sh
FW_TEST_OFFSCREEN=1 zig build -j4 -Dfieldwork-sdk=../Fieldwork/zig-out/engine test-probes -- --capture build/probes --benchmark
```

The capture driver saves nine pairs at matched poses, the six northwest cube faces and the inspector. It stages the prize states so each run uses the same camera path. The normal game tests exercise the capture and pickup rules.

In the two-probe Vulkan run, the percentage of sampled pixels that changed in the comparison region was 66.9% head-on, 39.0% oblique, 99.1% for the drop, 47.7% held, 74.9% reloading, 68.6% in the fade region, 0% outside, 59.8% indoors and 17.2% indoors without power. The check samples every fourth pixel in each direction and counts summed absolute RGB differences above 15. The regions include some surrounding scenery. A separate check on the slide requires brightness to fall by at least half entering the lodge and again on loss of power.

### Capture work

The 256 px and 128 px filtered HDR cubes occupy 4,194,288 and 1,048,560 bytes including mipmaps, just under 5 MiB combined. The northwest source and depth targets require another 4,456,432 bytes during capture. Old and new textures can coexist during replacement. These counts exclude driver overhead, in-flight resources and staging. The northwest refresh issued 25 draws across six faces and uploaded 108,748 bytes of instances. Mipmap generation and roughness filtering add GPU work.

With the normal cache, both slots refresh on frame 0, blackout at frame 630 and restoration at frame 632. Switching between the two unpowered stages preserves the lighting. All 600 measured warm frames require zero capture faces, draws and instance uploads, including camera movement, flicker, wind, the drop, pickup and reload. Forcing the revision to change produces 634 refreshes per slot in 634 frames. The separate image comparison triggers its blackout on frame 240.

### Earlier one-probe Linux baseline

Linux, GeForce RTX 3060 Ti, offscreen Vulkan, 1280 × 720, Debug, worker physics. The baseline used Fieldwork `07b3279` and Grenville `082b474` with the same camera driver. The comparison builds applied the geometry changes while keeping the animation and replay code at that baseline. We ran the four modes in forward order and then in reverse, with 30 warmup frames per run. The table pools 1,200 frames per mode with readback disabled. Values are median / p95 in milliseconds.

| Mode | Frame with GPU synchronization | Main-thread CPU | Wait for GPU idle |
| --- | ---: | ---: | ---: |
| Original, no probe | 6.582 / 10.231 | 3.479 / 4.653 | 2.573 / 4.019 |
| Unified, no probe | 6.436 / 9.459 | 3.444 / 4.620 | 2.591 / 3.559 |
| Unified, cached probe | 6.615 / 9.731 | 3.576 / 4.609 | 2.613 / 4.231 |
| Unified, forced refresh | 11.077 / 18.473 | 6.892 / 8.527 | 3.629 / 5.945 |

All four modes issued exactly 52,835 non-shadow draws per 600 measured frames, median 95. Shadow draws fell from 21,655 to 21,391 with fixed depth reuse. The synchronized median increased by 0.18 ms from disabled to cached. A forced refresh every frame added 4.46 ms over the cached median.

Temporary instrumentation used the thread CPU clock and waited for GPU idle after each presentation. The wait measures outstanding work, including scheduling and driver costs. It excludes GPU work that overlapped the CPU. The standard `--benchmark` switch leaves the queue running and reports presentation intervals. One integrated ABI 75 run measured 4.59 / 6.19 ms disabled, 4.72 / 6.50 ms cached and 8.72 / 12.25 ms forced. Concurrent builds and tests affected wall times, especially p95. These runs establish draw counts and the cost of repeated refreshes on this machine. They do not isolate shader compilation or device timestamps, measure process-wide peak memory, or simulate GPU allocation failure.

### Two probes on the MacBook Neo

Apple A18 Pro, AC power, offscreen Metal, ReleaseFast, worker physics. Both the SDK and game used the same optimization level. Each size ran in order disabled, cached, forced, then in reverse. Each row pools 1,200 presentation intervals after 30 warmup frames per run. The path visits the eye, the drop, the first-person gun, the reload and the boundary of the outdoor volume. Cabin and blackout images use the separate capture pass. All modes issued a median 101 non-shadow draws plus 37 shadow draws.

| Size | Mode | Median ms | p95 ms | p99 ms | Frames over 16.67 ms |
| --- | --- | ---: | ---: | ---: | ---: |
| 1280 × 720 | Disabled | 9.751 | 13.037 | 18.604 | 25 |
| 1280 × 720 | Cached | 9.952 | 13.283 | 21.015 | 26 |
| 1280 × 720 | Forced | 24.788 | 29.890 | 34.789 | 1177 |
| 1920 × 1080 | Disabled | 15.021 | 16.629 | 17.832 | 57 |
| 1920 × 1080 | Cached | 15.345 | 16.744 | 18.390 | 64 |
| 1920 × 1080 | Forced | 25.695 | 30.237 | 36.598 | 1200 |

Cached sampling added 0.201 ms and 0.324 ms to the respective medians. 720p leaves more headroom for a 60 Hz target. The forced mode deliberately recaptures all 12 faces every frame to measure sustained refresh work. A real power transition causes a single refresh. The benchmark excludes display synchronization and image readback.

Reproduce with a ReleaseFast SDK. Run once per height.

```sh
for height in 720 1080; do
  FW_TEST_OFFSCREEN=1 zig build -j4 -Doptimize=ReleaseFast -Dfieldwork-sdk=../Fieldwork/zig-out/engine test-probes -- --height "$height" --benchmark --runs 2
done
```
