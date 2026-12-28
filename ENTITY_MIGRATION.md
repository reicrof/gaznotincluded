# Grenville entity migration on Fieldwork ABI 56

These measurements describe the earlier entity migration. The [current SDK requirements](README.md#source-checkout) cover managed replay.

The measurements below describe the original entity port at Grenville
`01d19bc` and Fieldwork `a931fc1`. The subsequent recording integration uses
new solo v4 and host v1 files. See the [current recording guide](README.md#recording-recovery-and-match-review)
for the new paths, controls, recovery and offline match review.

The original macOS build used local changes on Grenville `main` at
`e8e946465d1be648a635367d9993053caf4befd2` and the Fieldwork checkout at
`0282abf9c1176fc364956f51693a52d68ff3a1e3` with its local GLB optimizations,
read-only node support and shader preload changes. The grid and match use
existing public APIs. We rebuilt the Debug and ReleaseFast SDKs to match the
headers without editing Fieldwork source. The local build used Zig 0.16.0,
Apple A18 Pro and Metal. See the [build commands](README.md#source-checkout).

## What changed

- The [lighting panel](src/lighting_editor.c) uses the public
  `fw_editor_panel_t` interface. F12 supplies the camera, dock bounds,
  UI clock, selection, mouse capture and Save. Personal settings and the
  stock marker layer each retain their own save path. The animation
  inspector continues to use `editor_tool`.
- The production binary links the SDK directly. Only the test build
  redirects the game's display, mouse capture and two-bone IK calls.
  Metal ground mist uses Fieldwork's shader compiler and SDL GPU bindings.
  The [package](tools/package.sh) selects shaders for its host.
- The [lodge](src/lodge.c) uses the public `fw_map_file` API, including
  read-only typed fields on meshes and parent nodes. Rebuild Fieldwork
  first. The ABI version alone does not identify this reader change.
  The same catalog is registered on the game module and used for opening
  the source, validating a package and reviewing staged F12 edits.
- The seven groups and 2,981 children have stable UUIDs. The six original
  groups keep all their nodes, transforms and mesh data. Four new control
  markers replace constants for the start button, dispenser, breaker and
  generator. The [map guide](README.md#map-contents) lists each component.
  The only original top-level extra retained in the stock map is
  Fieldwork’s native `collision` role on the 329 box colliders.
- The game resolves glass references against lamp IDs and batches static
  art and walls for each team size. The 44 movable bodies bind their IDs,
  tag and `grenville.furniture` component in placement 1 for each match.
  Static geometry stays out of the match registry. Spawn and control
  records still feed the game directly.

## Lighting and power

The [grid](src/power.c) binds 18 authored lamp IDs and the powered sky ID
in placement 1 when the level loads. Each lamp has a Fieldwork point
light. The sky combines an environment and a directional light for the moon.
The other sky, moon and fog markers supply profile values. All 19 members
keep their IDs across match restarts. This step keeps the existing GLB
and personal lighting format.

Grenville owns the repair sequence. At match tick 300 the mains fail.
Resetting the breaker unlocks the generator. Starting it restores power.
One tagged state change on `grenville.grid` switches the lamps and sky
when supply changes. The blackout profile leaves always-on lamps enabled,
changes ambient light and fog, and scales moonlight to 31 percent.
The renderer samples each lamp once for the light and its fixture glass.
Pulse, sway, flicker, weather and moving spotlights stay in the game.

F12 drafts, personal settings and newly published map defaults affect the
local view. They leave the loaded simulation and network state alone.
Restart the game to bind a published map as the new baseline.

## Match entities

The [match registry](src/entities.c) binds a full Fieldwork handle to each
game record. Components and tags share the names below. Generated objects
use the lodge placement. They have no fabricated GLB UUIDs. Only the
furniture binds authored IDs in the per-match group.

| Component | Capacity | Lifetime and responsibilities |
| --- | ---: | --- |
| `grenville.player` | 10 | The occupied seat owns the carry grip, carried prop and vehicle links. A reserved seat keeps its body and ID. A replacement gets a fresh generation. |
| `grenville.robot` | 40 | Each slot keeps a navigation agent across waves on the host. The component records its activity, wave, kind and target player. |
| `grenville.furniture` | 44 | Authored slot and kind, with host physics and navigation obstacles. |
| `grenville.atv` | 1 | The vehicle points to the current driver and passenger. Grenville retains the driving model. |
| `grenville.loot` | 128 | Pickups, dropped gear and thrown explosives carry an item type, spawn serial and optional owner. |
| `grenville.projectile` | 256 | Rounds with travel time carry their weapon, spawn serial and firing player. Instant hits use rays. |
| `grenville.area` | 24 | Lingering fire and smoke keep the thrower's ID for attribution. |

The game reserves 522 registry entries, including 19 for the level grid.
[Match teardown](src/world.c) retires the group and drains pending records
before destroying physics and navigation. The level grid survives.
[Drawing](src/view.c) sorts entity IDs with poses and carries them through
character skins, equipment, drone parts, the ATV, furniture, indicator
boxes on robots and pickups. Static geometry and cosmetic effects stay
anonymous.

[Combat](src/combat.c) uses fixed storage in the relocatable simulation.
A bitmap selects the lowest free projectile slot and iterates live rounds
in deterministic order. Each birth gets a serial, including replacements
within a tick. Expired handles queue for cleanup and a reused slot drains
pending removals before rebinding. The registry recycles component storage.

## Synchronization and compatibility

The [host](src/session.c) sends the repair stage, the last power change,
player generations and an eight-bit projectile page mask in each main
snapshot. The largest fixture uses 1,005 of 1,024 bytes. Furniture, areas,
loot and active projectile pages use separate stamped datagrams. Empty
projectile pages need no datagrams. Guests clear those slots from the
snapshot mask unless they already received a newer page.

Guests validate a whole page before applying it. They bind their own
handles to accepted records without simulating contacts, hits or navigation.
Player generations prevent delayed attacks from crediting new occupants.
The match number, page stamps and spawn serials prevent a late packet or
interpolation from reviving a previous item. A temporary disconnect
preserves a reservation. A permanent departure retires the player and
detaches outstanding attacks.

Protocol `0x474e4910` uses Fieldwork's player registry to identify snapshot recipients and share public names.
Protocol `0x474e490f` added host-confirmed shop interactions and separate shove and throw requests. The separate historical
Grenville branch used `0x474e490c` with a different wire layout.
The original entity port used `grenville-solo-v3`. Keep its saves and
recordings with the original game and map. Current builds use a separate
`quicksave-v6.bin` slot.


## Original ABI 56 lodge migration

The following commands apply to that historical checkout. The converter
predates editable surface boxes, scenery bodies and the six fixture roles.
For the current map, use the [F12 map editor](README.md#map-contents).

```sh
python3 tools/migrate_lodge.py old-lodge.glb converted.glb
zig-out/bin/grenville --check-lighting converted.glb
```

The converter creates a new file and refuses to overwrite an existing
destination. It assigns initial UUIDs from unique original node names,
resolves glass using the original lamp slots, and preserves unrelated
extras and the binary chunk. Keep those UUIDs through future edits.
The converter also adds Use interactions to the four control markers and
links their existing solids to the matching roles. The original ABI 56
conversion preserved layouts, furniture and player starts on arm64. The original personal lighting fingerprint
remained `45ad0d9f9d3397d7`.

## Verification

Run `zig build -j4 test-editor` and `zig build -j4 test-replay` separately.
Both passed offscreen using worker physics, temporary maps and private
Application Support directories. The ownership audit passed. The panel
test dragged a slider into the viewport, lost focus, selected a new blank
marker, saved both files and framed a lamp. The suite also checked all
twelve guns, eleven animation rigs, lamp previews, compatibility with old
preferences, GLB preservation, renamed and reordered nodes, invalid
components, duplicate IDs, dangling fixture links and stale edits.
The editor suite also checks ownership of all 44 furniture draws, remote
survivors, a skinned robot, a drone, the ATV and two kinds of pickups
in every combination of three layouts and four power stages. It checks
the first-person arms and weapon parts against the local player ID.
The F12 preview left the live lamp enabled while showing a blackout.
Both fresh and upgraded profiles kept a published always-on lamp lit
through a real outage.

Replay checked 44 furniture IDs and 19 grid IDs across a restart.
A save made between breaker reset and generator start contained a live
pickup, projectile and smoke field. All three retained their owners after
quickload and world relocation. A fresh process played through the tick
300 outage and verified the projectile had expired. The suite also
rejected damaged and mismatched input and recovered an interrupted update.

During the earlier ABI 55 grid migration, an offscreen Metal test compared
the working tree immediately before and after the grid change. The three
layouts and four stages produced identical renderer inputs for the camera,
environment, sun, scene lights and 25 glass or indicator surfaces in all
12 cases. The comparison did not read back pixels. The earlier
`af4fbf2` reference captures were unavailable. The in-game suite also
checks that switching the group causes no level arena growth.

The offline snapshot fixture fills all 522 slots, including every player
and projectile. It rejects a truncated frame and stale or damaged object
pages. It checks replacement of a pickup with the same item and birth
tick, retirement of a projectile page, reuse of a reserved seat and
cleanup when the next match starts.

Run the co-op checks separately from the checkout with the ReleaseFast
install and its staged network fixtures.

```sh
GRENVILLE_BIN=zig-out/release/bin python3 -B tests/coop.py 2 --continuity --threaded
GRENVILLE_BIN=zig-out/release/bin python3 -B tests/coop.py 9 --impaired --threaded
```

Three local players agreed through late joins and two automatic resumes.
The reservation retained its ID, both guests checked power state and the
outage tick, and a final departure released the seat. An earlier test
expected to read inventory from an already retired player. The updated
test checks inventory throughout the shove and verifies retirement after
departure.

Two ten-player attempts encountered macOS sleep during combat. All nine
guests reconnected, but the team lost wave five. Rejoining during combat
leaves a player downed until revival. The five-wave script expects a win
and does not revive an entire disconnected team.

On AC power, running the same test under `caffeinate -is` kept the host
awake until the test exited. All nine guests agreed with the host on a
five-wave win with 120 kills, then on a fresh match after a restart.
The proxy dropped 9,724 of 249,785 UDP packets. All guests reported zero
rejected messages.

Both the installed Debug executable and the extracted ReleaseFast package
rendered 90 solo ticks with worker physics and offscreen Metal. The archive
included 42 MSL files and a standalone map. In the extracted folder the following checks passed.

```sh
./grenville --check-assets assets
./grenville --check-lighting maps/grenville.glb
SDL_AUDIODRIVER=dummy ./grenville --test --threaded
./grenville --defense --threaded
./grenville --playtest --threaded
```

Both Debug and ReleaseFast passed 716 gameplay checks with worker physics.
Both packaged five-wave runs ended in victory. The solo
playtest finished at 400.4 simulated seconds with 30 kills. Desktop input,
Linux/Vulkan, public relays, distribution signing and notarization were
outside this run.

## Performance

The [pool check](src/checks.c) runs once to warm the registry, then
31 times at full capacity for all three transient types. It checks the
read checksum, verifies stale handles and measures allocation positions
in both the level and engine arenas. Neither grew after warm-up.

The extracted macOS arm64 ReleaseFast build on Apple A18 Pro measured
the following headless times with worker physics. These samples describe
this run and are not fixed pass thresholds.

| Operation | Median | p95 |
| --- | ---: | ---: |
| Typed projectile component read, 16,384 reads per sample | 3.05 ns | 3.11 ns |
| Fill and retire all 408 transient records, including cleanup | 121 µs | 122 µs |

For a whole-game comparison, both the pre-stage-2 tree and this build
used the same ABI 56 ReleaseFast SDK, map and assets. One warm-up per
build preceded seven timed runs each of `./grenville --playtest --threaded`.
The order alternated each pair. Every gameplay log matched, including the
victory at 400.4 simulated seconds with 30 kills and 36 shots.

| Headless five-wave run | Median wall time | Range |
| --- | ---: | ---: |
| Before match entities | 1,082.9 ms | 1,032.6–1,118.1 ms |
| With match entities | 1,089.3 ms | 1,032.1–1,133.1 ms |

The 0.6% difference is small relative to the spread. These measurements
include process startup and exclude GPU rendering. They do not establish
a change in frame rate.

## Build artifacts

| Artifact | SHA-256 |
| --- | --- |
| Source and packaged lodge | `73bc06261eefdd7f9431549d280e1d02da0ee39a98c006a0dcb1fdded28faa28` |
| ReleaseFast Fieldwork library | `c4030dec7ca7266e6e1a1131d5eab5c80309ce43328f4a0a3bde7c73b2118767` |
| Ground mist MSL | `1f4d1f93cd6829553677da95b0e76d6053c0e6a3cb998ee91f900967170cbf2e` |
| ReleaseFast arm64 executable | `89e689b482df722e14069e01ac24087675baf55c6e6f3832bb31623d00b6fb17` |
| Local arm64 archive | `0880a6ddf6ed11a16d32f8856a1e75db22bd5f78ce524cee02f11de37c25c4e0` |

For rollback, restore the previous executable, matching Fieldwork SDK,
shaders, map and preference snapshot together. Keep recordings and slots
with the build that created them. The original `e8e9464` build requires
its earlier Linux toolchain and matching editor headers.
