# Grenville migration to Fieldwork match recording

**Migration to Fieldwork ABI 59** · The implemented engine contract is in Fieldwork’s `docs/match-replays.md`. The original plan below records the cutover and review checks.

Keep the [player experience](README.md#recording-recovery-and-match-review) unchanged. Victory, defeat and **End run** open the same viewer paused in first person. Each viewer controls its own camera and timeline. Escape returns to results. A host ending review dismisses it for the room. Keep all replay menus, download prompts and recorder settings out of Grenville.

## What remains in the game

| Responsibility | Grenville code after migration |
| --- | --- |
| Signal boundaries | Call `fw_game_match_begin(game, version(g))` once on entry to preparation. Call `fw_game_match_finish(game)` once when play becomes victory, defeat or ended. Supply the active version on a committed restore into play. |
| Supply snapshots | Keep `gren_match_sample` as a read-only projection of published actors, the lodge, the ATV, props, drops and areas. Preserve stable IDs, generations, cuts, prop rotations and seekable weapon state. |
| Mark significant events | Pass resolved game events to `fw_game_match_mark`. Own their numeric meanings, labels and optional ranking. |
| Render | Decode the exact frame into separate render state. Reuse lodge geometry, lighting, character poses, hands and weapon drawing. Fieldwork supplies the playhead, selected actor, camera and toolbar. |

## 1. Establish a working SDK baseline

Save isolated solo and host release 2 fixtures before removing either path. Include a final result, shot, reload, rotating chair and power change. Retain a release 1 fixture for backward playback. Record expected poses and results independently of the viewer.

Grenville currently defaults to the sibling Fieldwork installation under `zig-out`. The F12 build installs its SDK under `zig-out/engine`. Use the same source and install for headers, libraries, assets and shader tools. Check the proposed managed-match feature macro and compile/link a small API probe in [build.zig](build.zig). Rebuild against the new ABI. Do not switch the default SDK during planning.

The F12 source uses game-defined pose words and event IDs. Keep game ID `0x4752454e`, lodge fingerprint and schema 1. Map `health`, `weapon` and `action` to `attributes[0]`, `[1]` and `[2]` in that order. Keep `score` separate. Centralize the mapping in [review.c](src/review.c). Confirm release 2 compatibility by decoding the fixtures. Keep release 1's missing action detail at zero. If a payload meaning changes, version the change and keep the old decoder.

The F12 SDK currently stages audio and UI assets. Grenville also checks for `bin/assets/network` and uses `assets/network/directory.pem`. Preserve the existing trusted directory asset in game packaging before switching SDKs. Verify the packaged game independently of the optional Fieldwork test tree.

## 2. Replace both capture paths together

Configure managed review once per session with the existing solo or host profile prefix, 512 MiB retention per prefix and paused first-person playback. Use the same calls in gameplay regardless of how the writer is attached.

Preserve the current memory envelope. Allow up to 128 MiB for recording normally. With optional 36 MiB rewind, cap combined capture at 108 MiB to stay within the current 144 MiB total. Let Fieldwork measure and charge its queue within that limit. The previous 76 MiB private allocation failed to start a manual recording while protecting recovery checkpoints. Include that case in the migration tests.

- In [run.c](src/run.c), begin in `start` after the new run and roster are established, before emitting opening markers. In `simulate`, use the existing transition from play to `WIN`, `LOSS` or `ENDED` after final cleanup. Mark the result before finish. Wave breaks, individual deaths and guest departures do not end the run. Leave scores, lobby transitions and rematch policy here.
- For restored solo games, the proposed `match_resume` hook returns the version when `playing(g)` is true and an empty version otherwise. Fieldwork schedules the segment. Remove recording work from `replay_restored`. Keep private relocation, input restoration and deterministic hashes in [replay.c](src/replay.c).
- In [session.c](src/session.c), associate the network session once through `fw_net_bind_game(game, net, version(g), gameplay_message)`. Preserve the gameplay allowlist, authenticated connection lifecycle and ordinary network updates. Keep guest capture disabled. Let Fieldwork handle eligibility and review on the bound session.

### Marker decisions

| ID | Mark at | Retain |
| --- | --- | --- |
| 1 · Shot | Accepted trigger in [weapons](src/combat.c) | Shooter and count, once per trigger |
| 2 · Robot destroyed | Lethal transition in [damage_bot](src/combat.c) | Robot ID and position before removal |
| 3 · Spawn | Initial crew, new arrivals and [wave creation](src/run.c) | Actor ID, generation and position |
| 4 · Hit | Confirmed hit in [weapons or projectiles](src/combat.c) | Scoring player and hit count. Preserve one scored hit per multi-pellet shot. |
| 5 · Objective | [Phase and wave changes](src/run.c) or [grid_set_stage](src/power.c) | Existing packed phase, power and wave, including the terminal result |

Use match-local actor IDs. Emit at the authoritative decision once. Remove counter comparisons once fixture coverage proves marker parity. Keep explicit cuts for teleports. Exclude wallet, inventory, peer identity, commands and private history.

## 3. Hand presentation and cleanup to Fieldwork

| File | Delete or replace | Keep |
| --- | --- | --- |
| [history.c](src/history.c) | Match store open/close, queue size estimate, forced arming for visual capture | Profile policy and private history, manual capture, crash recovery and verification |
| [main.c](src/main.c) | Solo sampling in `published`, `match_transition`, review pumping, reader startup, `OPEN_REVIEW` and the ID handoff between display sessions | Simulation, physics publication, display navigation and ordinary results |
| [review.c](src/review.c) | `begin_match`, `solo_frame`, `solo_restore`, reader and store management, network review, viewer initialization, polling, input and toolbar code | Snapshot mapping, marker descriptions and rendering callbacks |
| [grenville.h](src/grenville.h) | `Launch.store`, `matchId`, review-only flags, reader, viewer, pending IDs, sample clock and synthetic Tab state | Game-owned render resources outside the saved world |
| [input.c](src/input.c), [ui.c](src/ui.c) | Viewer routing, input suppression specific to review and replay overlay branch | Normal controls, **End run**, results and lobby UI |
| [view.c](src/view.c) | Live camera and scene branches that inspect the viewer handle | Scene rendering, ADS field of view, selected body hiding and viewmodel |
| [session.c](src/session.c) | Review setup/teardown and exact-file recovery on room failure | Normal failure reporting and return to menu |

Adapt `display_frame` to consume a borrowed exact frame and target. Supply separate drawing state and lighting registry to the engine's render hook. Rebuild on layout changes and reset animation history on cuts or backward seeks. Never advance live physics or mutate the checkpoint root while drawing a replay.

Map `--review latest` to a newest-compatible request under the host prefix. Forward explicit paths and validated legacy download paths as file requests. Preserve private `--host-replay` and `--host-crash` separately. A failed room must reopen its own validated recording, even if another file is newer.

## 4. Prove the cutover

Run offscreen with disposable profiles and worker physics. Set `FW` to the rebuilt F12 source tree. These commands target its current installation layout.

```sh
export FW_TEST_OFFSCREEN=1
zig build -j4 -Dfieldwork="$FW" -Dfieldwork-sdk="$FW/zig-out/engine" test
zig build -j4 -Dfieldwork="$FW" -Dfieldwork-sdk="$FW/zig-out/engine" test-replay
zig build -j4 -Dfieldwork="$FW" -Dfieldwork-sdk="$FW/zig-out/engine" test-recording
zig build -j4 -Dfieldwork="$FW" -Dfieldwork-sdk="$FW/zig-out/engine" test-editor
zig build -j4 -Dfieldwork="$FW" -Dfieldwork-sdk="$FW/zig-out/engine" test-network -- 9 --threaded
```

- Adapt [the offscreen driver](tests/replay.c) to send real controls and inspect the public rendering callbacks. Move store accounting, stale-reader races and transport fault injection into Fieldwork tests.
- [Solo](tests/replay.py) must pass from home and direct launch with private history on and off, rewind, quickload, all endings and rematch. Check first and final frames, AI target switching, free flight while paused and private verification without nested review.
- [Co-op](tests/recording.py) must pass for playing and dedicated hosts. Check one file per run, no guest writes, independent seeks, reconnect, guest dismissal, host dismissal, interrupted-room recovery and a clean second match. Repeat with nine guests.
- Compare current private save and export behavior under rewind pressure. Reject a migration that loses manual saves or changes a verified digest. Keep the existing gameplay protocol unless a compatibility test demonstrates a wire change is needed.

**Removal check.** The following search should return no matches in production game code. Also remove the synthetic Tab event and the manual sample clock. Keep the existing private verification API. Switch the SDK and remove both adapters in the same change. Keep the prior build available until the parity checks pass.

```sh
rg -n 'fw_match_(begin|capture|finish|store_|list|status|reserve|release|open|close|reader_|seek|viewer_)|fw_net_replay_(enable|review_)|[.]match_id|gren_review_pump|solo_frame|solo_restore' src
```
