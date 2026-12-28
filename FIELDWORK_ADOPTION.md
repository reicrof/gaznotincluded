# Grenville adoption of Fieldwork recording and replay

A solo player or multiplayer host should be able to save the last 30 seconds after a bug, keep playing, then reproduce the incident offline. If the game crashes first, the next launch should offer the most recent verified history. A guest should be able to join, reconnect and leave without ever starting a recorder.

This is the implementation plan for Grenville against Fieldwork main `b5026f8`. It replaces the implementation sequence in the [earlier Grenville plan](GRENVILLE_REPLAY_PLAN.md). The [product goals](REPLAY_PLAN.md) and [initial design and tests](REPLAY_DESIGN_AND_TESTS.md) remain background. The test cases below are acceptance criteria for the work ahead.

## Implementation update

The [player guide](README.md#recording-recovery-and-match-review) describes the current controls. The rollout below records the original plan. Solo and hosted runs open Fieldwork’s viewer automatically at the end. Both use the same managed Fieldwork API. In a room only the host writes the recording. Private recovery remains local. With optional solo rewind, 40 MiB goes to rewind and 128 MiB to combined capture. Live sessions have no rewind. The settings screen uses Fieldwork actions and saves both binding slots across room changes.

## Scope and decisions

| Requirement | Behavior to ship |
| --- | --- |
| Ownership | Fieldwork owns the timeline, storage, validation, replay, seeking, crash handling, network observations and match viewer. Grenville owns checkpointable game state, game rules, input interpretation, drawing and integration tests. |
| Defaults | Enable automatic private history on fresh profiles in development, internal and packaged builds for solo, playing hosts and headless hosts. Persist an opt-out. |
| Multiplayer | Record the authority once. Joining, failed joins, guests and reconnecting guests have no recorder, replay writes or replay crash handler. Preserve client prediction and reconciliation. |
| Memory | One hard ceiling of **128 MiB per recording process**. Include checkpoint scratch, manual recording, pending exports, writer queues and any attached match store. Shorten history under pressure. Show the actual retained duration. |
| Retention | Request 300 seconds of history, a checkpoint every 30 seconds and five recent valid local crash reports per recording base. Allow the SDK to adjust spacing. Keep separate solo and host bases and avoid collisions between concurrent headless instances. |
| Safety | Local files only. Review trusted, compatible recordings offline. Never restore history into a live room or use a report to resume a network session. Keep RoomDirectory, Fieldwork source and the gameplay wire protocol unchanged. |

**Proposed rollout.** Ship private recovery first. Add host-local match review as an explicit option because it writes match files during normal play. Keep spectator transfers and guest downloads out of this first integration. Offer interactive rewind in a solo development profile once its memory cost is measured. These choices leave the automatic private recording default intact.

## How the features fit together

| Feature | Fieldwork mechanism | Grenville work |
| --- | --- | --- |
| Solo F5/F6 snapshot | A relocatable world image and the checkpoint callbacks | Keep the save slot separate from replay destinations. Restore references and live control preferences. |
| Private replay, recent clips and crash reports | One ordered history with restorable checkpoints, inputs, observations and verification after each completed interval | Supply a world root, a stable gameplay digest and any resolved inputs missing from engine capture. |
| Offline host playback | The same update loop running against an offline Fieldwork network session | Run the existing seat assignment, command processing, combat, physics and publication code. |
| Public match timeline | Fieldwork samples selected poses and events after physics and writes a `.fwm` file. Its viewer seeks without running gameplay. | Select what spectators can see, identify actors and render the sampled lodge scene. |
| Solo rewind and F12 scrubbing | The same game capture and restore callbacks, with separate in-memory undo records | Keep callbacks safe every tick. Budget the history explicitly and handle branching. |
| Guest network snapshots | Existing per-recipient updates and short prediction history | Keep the packet format, cadence and reconciliation logic. They omit state needed to resume a host. |

A private `.replay` can explain **why** a purchase was accepted. A public `.fwm` can show **what happened** at the shop. The two outputs share the completed simulation tick. Only the private recording needs an executable simulation.

Keep three clocks distinct. `fw_game_record_status` reports a half-open range `[first, end)` of recording intervals, including menu time. Version 4 replay seeks are relative to the visible clip start. Match review uses inclusive world ticks. A guest's input sequence is a separate counter. Log the relevant values together when a test fails.

## First end-to-end proof

Use one graphical host and one guest on a local direct connection. Deliver two valid ordered requests in one host update, with a purchase second, then repeat the second ID. Arrange for a rolling checkpoint after the first request is applied while the purchase is pending.

1. Record the run ID, slot, outstanding request IDs, wallet, inventory revision and held movement at that boundary in a test trace.
2. Let the next update consume the pending request. Delay subsequent movement past 15 ticks. Save a recent clip while the guest stays connected and the host continues simulating. Choose the clip start so Fieldwork restores the checkpoint with the purchase pending.
3. Close both processes. Open the clip with the same Grenville executable, without credentials or a running directory. Assert in the restore callback that the purchase is already queued. Seek back to interval zero and replay to the end. This catches a missing queue even if playing from the lobby would pass.
4. Require the same debit count, final inventory, first neutral movement tick and per-interval digest on each pass. Confirm the viewer opened no live connection and the guest wrote no replay artifacts.
5. Repeat with an isolated host fault before the second request is applied. Safe recovery must stop at the last completed interval. It must never invent a result for the interrupted request.

This case exercises both sides of the integration. Fieldwork knows which messages arrived. Only Grenville knows which requests were still waiting to affect the next tick.

## Implementation sequence

Complete steps 1–4 before enabling private host recording in step 5. Steps 5–6 form the first player-facing milestone. Steps 7 and 8 can then be verified independently. Keep the role table below as the target configuration throughout.

### 1. Verify the SDK and establish a baseline

**Files** — [build.zig](build.zig), [tests/replay.py](tests/replay.py), [tests/coop.py](tests/coop.py).

- At planning time the sibling checkout contains ABI 50, while its installed headers report ABI 48 and lack the public match headers. Rebuild the selected SDK before linking. Grenville's `zig build fieldwork` only checks the prebuilt installation.
- Extend the build check to cover `replay.h`, `network.h`, `match_replay.h`, `match_viewer.h` and the required public symbols. Catch a mismatched source and installed SDK in the existing editor build. Give the selected path and exact rebuild command on failure. Avoid a permanent check for one commit number.
- Keep the existing `-Dfieldwork` and `FIELDWORK` selection. Link the game and tests against matching installed headers and libraries. Keep recording code independent of private editor headers. Record the engine revision, game revision, optimization mode and lodge fingerprint with results.
- Run existing tests before migration. Preserve examples of the current solo save, manual recording, rejected file and two-player run in disposable profiles. Record failures separately from changes introduced during adoption.

**Exit check** — A stale installation fails with actionable guidance. A matching SDK builds the game and offscreen driver. Existing behavior has a recorded baseline.

### 2. Set policy once for each session

**Files** — [src/main.c](src/main.c), [src/grenville.h](src/grenville.h), [src/replay.c](src/replay.c), [src/session.c](src/session.c), [src/ui.c](src/ui.c).

Use one configuration function before both `fw_game_run_on_display` and `fw_game_run_headless`. Recompute it on every pass through the display loop. Resolve launch intent before connecting. A failed join can set `g->guest` to false and must still have capture disabled. Test the policy function in isolation first. Apply the managed allocation fix in step 3 before running any newly tagged session.

| Session | `recording.source` | `live_session` | Setup |
| --- | --- | --- | --- |
| Local home and solo play | `FW_RECORD_LOCAL` | false | Solo recording tag and base, separate `checkpoint.tag` for F5/F6. End the session before typing a room code. |
| Playing or headless host | `FW_RECORD_AUTHORITY` | true | Host tag and base. Bind only the successful listener. Leave save/load and rewind disabled. |
| Join screen, direct, room or relay guest | `FW_RECORD_DISABLED` | true | No tags, store or recorder. Stay disabled through failure, retries and disconnect. |
| Offline private host viewer | `FW_RECORD_VIEWER` | false | Same host tag, base and module, automatic capture off. Open only the offline session. |
| Character tools and public match viewer | `FW_RECORD_DISABLED` | false | No private capture. Public review reads a validated match file. |

- Explicitly initialize `config.recording`. Zero initialization selects the legacy path. Set `memory_limit`, `history_seconds`, `checkpoint_seconds`, `reports`, `automatic` and `allow_input`. Keep the role and tag stable even when automatic history is off.
- Read the saved preference before session creation. Document the SDK launch override for eligible sessions. `FW_REPLAY_MIB=0` disables automatic capture. A positive value requests it and can reduce the cap. No override may enable a guest or raise the ceiling. Do not persist a launch override.
- Provide a persistent toggle and status from the first playable increment. Change the setting at a world boundary with `fw_game_record_automatic`. Finish manual recording before toggling. Keep explicit manual recording available to eligible users with automatic history off. Give headless operators a startup status and an opt-out.
- Give incompatible world layouts new tags and separate versioned paths. Preserve older files. Keep `gameplay_file = lodge_file()` and reject incompatible maps, game builds, tick rates or modes before replacing the world.

**Exit check** — Cover every row in a launch policy test, including failed joins and an oversized environment override. Repeat the following sequence in one display lifetime after step 5, checking permissions, allocations, file changes and crash destinations at each boundary. Go from solo to failed join, guest, home, host and back to guest.

### 3. Make the authoritative world independently restorable

**Files** — [src/world.c](src/world.c), [src/grenville.h](src/grenville.h), [src/replay.c](src/replay.c), [src/routes.c](src/routes.c), [src/run.c](src/run.c), [src/session.c](src/session.c).

**Fix the allocation lifetime before enabling host capture.** `reset_world` currently opens a temporary match scope for any session where `opts.offline` is false. Ending that scope pops the allocator, which can abort on managed levels. A tagged host or viewer has a managed level even when automatic capture is off. Derive the allocation policy from the same session configuration. Use managed recycling for all managed worlds and retain temporary scopes only for unmanaged levels.

Keep `Simulation` as the registered root. Preserve the existing watched physics, route and navigation pointers. Prefer moving the following authoritative values into a small game-owned structure in the managed world, with a single live owner. If a value must stay outside, copy it during `checkpoint_saving` at **every** `fw_game_record_checkpoint` and restore it before the first network update.

| State to preserve and verify | Failure if omitted |
| --- | --- |
| Slot to logical peer mapping, reservation and ownership, run ID and `mp.lastRun` | A resumed player can be mistaken for a replacement, or an old command can leak into a rematch. |
| Last accepted input sequence, `continuous` command and `heard` tick per seat | Stale movement can be accepted or a held trigger can release on the wrong tick. |
| Pending request order, run, lobby flag, ID, command, count and duplicate watermark | A purchase can disappear or be applied twice. Preserve queue order across wraparound. |
| Local pending commands, menu state, aim settings, gameplay keys and timers | A frame after restore can replay an old click or lose a ready action. |
| Game rules, random streams, AI routes, weapon and inventory state, physics ownership and wave state | A plausible first frame can diverge later during combat or a wave transition. |

- Fieldwork checkpoints network peer lifetimes. Store Grenville's logical slot association without copying `App` or all of `Multiplayer`. Keep credentials, room codes, endpoints, sockets, renderer, audio handles, disk paths, prediction buffers and telemetry outside the image.
- Extend `replay_digest` field by field. Hash live queue entries in logical order, initialized command fields and gameplay decisions. Exclude addresses, padding, unused queue entries, wall time, loader progress and local graphics. Audit publication caches and keep only values that change a later verified operation.
- In `replay_restored` reacquire the root and registry, reattach audio occlusion, invalidate stale presentation references and preserve the offline network handle. Distinguish replay, quickload and rewind. Restore recorded inputs during verification and clear held controls when returning to live local input. Never write recorded preferences back to the user's profile.
- Measure checkpoint size in the lobby and during the busiest wave. Fieldwork needs room for two checkpoints, scratch space, staging and the input stream before automatic protection can start. If capture cannot fit, first remove presentation-only state from the managed world. Report a remaining size problem with the measured breakdown.

**Exit check** — Relocate a world with a pending purchase, a held chair and a reserved seat. Repeat restore, rematch, map reload and shutdown with both automatic settings. Require stable state, no allocator abort and no growth across rematches. Run the existing world ownership audit.

### 4. Capture only inputs that affect simulation

**Files** — [src/input.c](src/input.c), [src/ui.c](src/ui.c), [src/main.c](src/main.c), [src/replay.c](src/replay.c), [src/session.c](src/session.c).

| Input or observation | Integration rule |
| --- | --- |
| Local keys and pointer | Apply the same gameplay allowlist to `allow_input` and to mutations of `Simulation.keys`. The current implementation stores and hashes all 256 keys. Filtering log events alone leaves private input in checkpoints. Clear stale keys on focus or role changes. Audit mapped actions too. |
| Menu and loading decisions | Extend the existing `fw_game_external_event` path to hosts. Record the resolved action once at the boundary where it takes effect, including delayed `GO` after character loading, bot changes, settings and leave. Use initialized, versioned, pointer-free fields. Replay the action without depending on presentation timing. |
| Remote movement | Approve `FW_NET_INPUT` through the existing run and motion decoder. Current payload length is 10 bytes. Validate complete consumption with `fw_net_done`. |
| Remote ordered actions | Approve `FW_NET_EVENT` through the request decoder. Current lengths are 30 bytes or 36 with purchase metadata. Reject truncated, trailing or malformed data. Keep run, seat, duplicate and queue checks in normal gameplay. |
| Network lifecycle and results | Let Fieldwork record update and poll order, peer changes, relevant session state and `fw_net_publish` outcomes. Its pure filter also selects outbound event and datagram results. Exclude ignored cosmetic traffic and unclassified data. Verify that exclusion cannot alter gameplay. |
| Diagnostics and external decisions | Use `fw_net_telemetry` for `observe` and overlay reads. Retain `fw_net_stats` where fixed updates act on session state. Use `fw_net_host_decision` only for a real external boolean inside a fixed update. Use `fw_game_pointer_captured` when capture state affects commands. |

Share one pure message filter between capture and playback. A null filter would omit Grenville's raw commands. Reuse the wire decoders without modifying live protocol bytes. Do not feed decoded network commands into the external event stream a second time.

**Exit check** — Replay the same interaction at different render rates with the network overlay open and closed. Delay character loading deliberately. Verify one start action, identical input transitions and no mismatched network operation. Inject private sentinel text and excluded keys before a checkpoint and check both restored state and captured inputs.

### 5. Run private multiplayer playback through the normal game

**Files** — [src/session.c](src/session.c), [src/main.c](src/main.c), [src/replay.c](src/replay.c).

1. Call `fw_net_record_bind` after `fw_net_listen` or `fw_net_host_room` succeeds, before the first observed update. Disconnect through `fw_net_disconnect` on teardown. Bind a replacement listener afresh. Surface a bind failure and keep the live game playable with capture marked unavailable.
2. Add an offline host review launch path. Use `fw_net_replay_open` with the same filter before inspecting and playing the selected host file. Skip all live network setup, including certificate and directory configuration. Keep the authority gameplay branch active while suppressing live inputs, profile writes and recording controls.
3. Preserve the call order in `update` and `published`. Receive, validate and merge commands, run simulation, publish physics, synchronize props and transmit. Keep the current lobby transmission path. Exercise the same `fw_net_publish` calls and result-dependent branches offline.
4. Use `fw_game_replay_info` to show completion, errors and the first divergent interval with expected and actual hashes. Test forward and backward `fw_game_replay_seek` from the visible clip start, including any hidden checkpoint prefix. Exit to a fresh local session and restore live control settings.

**Exit check** — Pass the first end-to-end proof on a graphical host, then record on a headless host and review graphically. The viewer must work with the directory stopped, network credentials absent and no socket creation. No second simulation loop, packet log or gameplay replay parser is needed.

### 6. Expose saving, playback and crash recovery

**Files** — [src/ui.c](src/ui.c), [src/replay.c](src/replay.c), [src/main.c](src/main.c), [README.md](README.md).

- Show automatic status, retained time, manual recording, export progress and failures using `fw_game_record_status`. Copy borrowed paths before the next tick or control. Explain to guests that only the host can save gameplay.
- Provide release UI for manual start and stop, saving the last 30 seconds or all retained history, and opening local files from the offline menu. Keep Fieldwork console commands working wherever available. Do not open the developer console in live games.
- Queue `fw_game_replay_save` and wait for `exporting` to clear. Check `export_failed` and `saved_ticks` before reporting success. A manual stop leaves automatic protection active. Avoid blocking fixed updates on file writes. Drain pending work on explicit completion or shutdown.
- List reports through `fw_game_replay_report` with the appropriate base. Inspect in the matching offline session with `fw_game_replay_inspect`. Offer safe playback by default with `fw_game_replay_crash(game, index, false)` and individual deletion via `fw_game_replay_delete` outside playback. Never automatically rerun a faulting input.
- Allow an explicit, warned retry of one complete pending **solo** input. Label `FW_REPLAY_RETRIED` as unverified. A host report ends at the last complete interval. A guest-only fault has no local replay. A forced kill, storage failure or unsupported fault can leave no report.
- Preserve a previous valid destination when an export or manual write fails. If a rotation fails, show that capture has stopped, preserve the readable prefix and offer the SDK restart action. Avoid silent recovery claims.

**Exit check** — Use an extracted release package with a fresh profile and no console to save a clip, opt out, relaunch, re-enable, safely review a crash and delete its report. Confirm that quicksave, manual file, clip and remaining reports are independent.

### 7. Add host-local match review

**Files** — [src/main.c](src/main.c), [src/session.c](src/session.c), [src/view.c](src/view.c), [src/ui.c](src/ui.c). Keep pose extraction and drawing in a small game module if needed.

- When both automatic recording and host review are enabled, call `fw_match_store_open` under an exclusive per-host prefix before session creation. Set `config.recording.match_store` and `module.match_frame`. Use a separate disk quota, initially proposed at 512 MiB for testing. Measure the size of a full ten-player match before choosing the shipping quota. Leave transfers disabled. Close the store after disconnect.
- Set nonzero game, release, map and pose schema IDs. In the fixed update that enters `PREP` for a new run, call `fw_game_match_begin` once. Keep the ID outside the world. On the first transition to `WIN` or `LOSS` call `fw_game_match_finish` to include that tick. Poll `fw_match_status` before listing the result. Avoid starting another round in the finish tick.
- Have the read-only `match_frame` callback expose post-physics poses for players, enemies, furniture, loot, area effects and the ATV. Use nonzero match-local IDs, generations for reused slots and `FW_MATCH_CUT` for teleports. Never export private inventories, account identifiers, room codes, raw inputs or network metadata.
- Respect the SDK limits of 384 poses and 64 events per sample. The current maxima for the listed objects total 247 poses. Represent gunfire with shot and impact events. Prioritize objectives, kills and spawns, then shots, then coalesced impacts in stable order. Count omitted effects in tests. Do not add one pose per bullet.
- Open a validated reader and use `fw_match_viewer_init` for the timeline, camera, pause, step and scrub controls. Draw the lodge and actors from samples. Reserve and release a file while reading from a live store. Keep review offline and independent of `simulate`.
- If the store cannot open, keep private capture available and show the error. Test queue pressure, quota exhaustion, interrupted rounds and reopening the catalog. An incomplete match must never appear as a successful full round.

**Exit check** — Compare first, middle, last and randomly selected exact frames against the host trace. Check kills, furniture motion, ATV seats, teleports, score, actor reuse and final results. Verify no additional guest files or traffic and no interruption to private recovery when the match writer fails.

### 8. Validate solo rewind and the editor

**Files** — [src/main.c](src/main.c), [src/replay.c](src/replay.c), [src/lighting_editor.c](src/lighting_editor.c), [tests/editor.c](tests/editor.c).

- Keep `rewind_bytes` zero in live rooms and the default shipping profile. In an opt-in solo test profile, start with 96 MiB for the recorder and 32 MiB for rewind. Measure both the shortest playable private history and the number of restorable ticks with `fw_game_rewind_info`. Adjust the split within 128 MiB or leave rewind disabled if it does not fit.
- Keep `checkpoint_saving` idempotent for per-tick use. Test hold, release, forward scrub and branch after firing, a reload, picking up a chair and boarding the ATV. Verify restored ownership, ammo and timers. Clear stale presentation effects and controls without changing the verified world.
- Exercise F12, quickload, map replacement and editor exit. Confirm old recording segments close and automatic capture resumes at the next eligible boundary. No clip may silently bridge incompatible worlds. Preserve the existing lighting workflow and Ctrl+S map publishing.

**Exit check** — A branch discards the old future. A clip saved after the branch verifies in a fresh process. Every live session rejects local load, replay and rewind. Record the measured split and leave development rewind opt-in until the evidence supports a default.

## Verification and release

Extend [tests/replay.c](tests/replay.c), [tests/replay.py](tests/replay.py), [tests/coop.py](tests/coop.py) and [tests/editor.py](tests/editor.py). Keep all graphical tests offscreen with temporary profiles and map copies. Disable core dumps in isolated faulting children. Never modify the player's saves or take over the desktop.

**Make replay tests independent.** Existing replay tests force `FW_REPLAY_MIB` and assume legacy crash filenames. Run fresh defaults with the variable unset and discover reports through the SDK. Existing autoplay and playtest drivers can mutate waves and damage directly. For replay assertions, drive real routed inputs or encode necessary test decisions once through a test-only external event. Do not run the original scenario driver in the viewer. Use the same executable for capture and verification in each case.

Compare Fieldwork's per-interval verification against a separate test-only record of selected game facts. Include run, phase, wave, balance, health, ammo, kills, ownership, seat, peer sequence and queued request IDs. Keep the first failing interval, world tick, operation, expected and actual values and reproduction command. Avoid logging private payloads.

| Test group | Required evidence |
| --- | --- |
| Solo and checkpoint parity | Aim, fire, reload, switch gear, buy, move furniture, revive, power the lodge and drive the ATV. Compare F5/F6, manual replay, clip seek and rewind at equivalent boundaries. |
| Host continuity | Test 1, 4 and 9 guests, including a full five-wave game, defeat, victory and rematch. Lose and resume a chair holder or ATV rider. Replace a reserved player and check delayed damage and loot credit. |
| Impaired delivery | Use the existing 100 ms RTT, 15 ms jitter and 4% loss profile with duplicates and reordering. Check stale messages, FIFO wrap, duplicate purchases, the exact 15-to-16 tick transition, direct and local relay sessions. |
| Crash recovery | Fault solo and both host types during an update, after rollover and while manual capture and export overlap. Validate the safe prefix in a fresh process. Exercise one solo retry, five-report retention, deletion and a guest fault with zero guest reports. |
| Privacy and compatibility | Check guest status and filesystem changes under all environment overrides. Reject truncated files, changed lodge, incompatible tags and wrong session types without replacing a usable world. Check private input exclusions in all outputs. |
| Resource pressure | Test disabled, tiny, default and oversized budgets. Force slow writers, unavailable paths and full storage. Check shorter history, accurate errors, previous valid files, uninterrupted gameplay and no cap violation. |
| Viewer and editor | Seek repeatedly across checkpoints, pauses, final results, map edits and branch boundaries. Compare private verification and public poses separately. Confirm stale data never carries into the next session. |

### Existing commands to use during implementation

Run the SDK build in the selected Fieldwork checkout, then check and link it from Grenville. The existing commands below provide baseline coverage. Extend their assertions before treating them as adoption evidence.

```sh
(cd ../Fieldwork && zig build fieldwork)
zig build fieldwork
zig build
zig build test
zig build test-replay
zig build test-editor
zig build playtest
zig build test-network -- 1 --threaded
zig build test-network -- 2 --continuity --threaded
zig build test-network -- 4 --impaired --threaded
zig build test-network -- 9 --impaired --threaded
zig build test-network -- 1 --relay --threaded
zig build test-network -- 1 --playtest --threaded
zig build package -Doptimize=ReleaseFast
```

Use the existing local RoomDirectory binary for relay coverage. Repeat packaging with the matching ReleaseFast SDK. Run the installed game and extracted package separately from `editor_test`. If the SDK itself is in doubt, use Fieldwork's `test-recording`, `test-net-recording`, `test-net-crosswind-recording` and `test-net-replay-sdk` checks to isolate the boundary.

### Performance and completion criteria

- Compare capture off, automatic only, automatic with manual and overlapping clip export, and automatic with public review. Use the same seed, traffic, hardware and build for at least five paired runs. Include a two-hour ten-player soak with rematches and repeated exports.
- Report CPU per simulated second, p95 and p99 tick and frame times, physics waits, network jitter, peak recorder bytes, shortest retained duration and match disk consumption. Aim for less than 1% additional CPU for automatic history. Treat noise larger than that target as inconclusive.
- Block release on unexplained divergence, a guest recorder, unexpected replay network traffic, private data in a public file, memory above the cap, silent gaps or damage to previous valid files. Report skipped cases separately. A shorter visible range is acceptable when memory is tight.
- Update [README.md](README.md) and [ENGINE_NOTES.md](ENGINE_NOTES.md) with verified controls, file locations, compatibility limits and measurements. For a missing SDK capability, record a minimal reproduction, player impact and failing assertion separately. Continue independent work without adding a second recorder or modifying Fieldwork or RoomDirectory.

## Implementation references

The sibling Fieldwork checkout provides the [checkpoint and recovery contract](../Fieldwork/docs/checkpoints.md), [authority and match review contract](../Fieldwork/docs/networking.md), [recording API](../Fieldwork/src/fieldwork/replay.h), [network API](../Fieldwork/src/fieldwork/network.h), [match format](../Fieldwork/src/fieldwork/match_replay.h), [viewer API](../Fieldwork/src/fieldwork/match_viewer.h) and [standalone network recording test](../Fieldwork/tests/net_recording.c). Use Crosswind's [match integration](../Fieldwork/src/arena/replays.c) for lifecycle examples. Grenville requires its own raw message filter.
