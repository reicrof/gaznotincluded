# Grenville replay integration plan

## Goal and dependency

Use Fieldwork's public replay SDK to recover a solo game or the host's view of a co-op match. Let a playtester save what just happened while the game keeps running. Guests participate normally without running a recorder.

This plan supersedes the Grenville portions of the earlier combined replay drafts. The [Fieldwork replay plan](../Fieldwork/docs/replay-plan.md) covers the engine work in the sibling checkout. Begin integration after the engine demonstrates network playback, bounded capture, crash recovery and release controls using its own test games. Use the installed SDK and matching executable for each test.

Grenville keeps its game state checkpointable, verifies game rules deterministically, declares inputs the engine cannot identify and tests real gameplay. Configuration and UI should be thin bindings to the SDK. Keep RoomDirectory and the wire protocol unchanged.

## Product policy

| Setting | Grenville behavior |
| --- | --- |
| All builds | Automatic capture starts by default in development, internal and shipped builds, including headless hosts |
| Solo | Record locally. Keep F5/F6, manual recordings, recent clips and crash reports independent |
| Multiplayer host | One recorder per match, covering the authority's view of all players. Both a playing host and a dedicated host qualify |
| Guest and join screen | No automatic or manual recording, clip export, replay crash handler, recorder allocation or replay file writes. Keep normal prediction and reconciliation |
| Recorder budget | **128 MiB maximum per recording process** across all consumers, including staging, pinned exports and queued writes. No override can raise it |
| Retention | Target five minutes with checkpoints every 30 seconds. Shorten history when necessary and show the actual duration. Keep the five latest valid local crash reports |
| Privacy and playback | Local files only, no automatic upload. Replay trusted recordings offline with a compatible build, schema and lodge GLB revision |

A host can save the lead-up to a guest disconnect. A guest-only rendering or prediction fault has no local replay. A host crash does not transfer the room to another player.

## Integration steps

### G1. Bind the SDK and select the recording role

Use the installed headers and libraries already consumed by [build.zig](./build.zig). Check the SDK feature or version at build time and explain how to rebuild a missing or outdated SDK. Keep replay code on exported headers. Do not extend the existing private F12 hooks for this work.

In [main.c](./src/main.c), set the policy once per session in the graphical and headless launch paths. Supply separate compatible schema tags for local and host playback. Keep `live_session` for all live network sessions. Bind only a confirmed server to the authority recorder. Retain the explicit opt-out and clamp every memory request to the game ceiling through SDK policy.

The display survives session changes. Select the role from the launch intent before startup. A false `g->guest` alone can also mean joining, disconnected or failed. End the old recorder before opening the join screen. Test direct, code and relay joins. Returning to an eligible session starts a fresh range and respects the saved setting.

**Done when** the same executable can switch solo, failed join, guest, host and guest without a stale crash destination or guest replay allocation. A fresh release profile captures solo and host play without developer tools or setup.

### G2. Preserve the small amount of host state outside the world

Reuse [Simulation](./src/grenville.h), [the replay callbacks](./src/replay.c), [the GLB compatibility check](./src/lodge.c) and Fieldwork's entity, physics and navigation restore. Audit [world.c](./src/world.c) for allocations that currently use temporary match scopes whenever a session is online. Use the SDK's managed lifetime for a recording host. Leave guest storage and audio resources outside the saved world.

A clip can start halfway through a run. Capture the following game-owned values at **each** independently restorable checkpoint. Prefer keeping them in the managed simulation when they affect future ticks.

| Game state | Why it matters |
| --- | --- |
| Seat to logical peer mapping, occupied and reserved seats, run identifier | [Lobby and bot rules](./src/run.c) use reserved seats. A returning player and a replacement have different ownership rules |
| Last accepted input sequence, held command and last heard tick per seat | [Host input handling](./src/session.c) rejects stale movement and releases held input after more than 15 ticks of silence |
| Pending requests in order, their run and lobby flags, and last enqueued request ID | A purchase may be accepted into the queue before the checkpoint and applied after it. Preserve the queue and its duplicate filter |
| Local pending controls, menu actions, aim settings and simulation timers | The first restored tick must match the original without a duplicate click or a stuck trigger |
| Any publication state that affects an observed send result | A successful snapshot publish gates object updates. Check whether page suppression affects verified calls and retain only the required logical state |

Do not copy the entire `App` or `Multiplayer` struct. Use the SDK's logical peer IDs and restore the seat mapping through the public API. Reacquire the simulation, registry, audio occlusion references and offline network session after load. Keep socket handles, addresses, credentials, room codes, diagnostic counters and guest prediction history outside the image.

**Done when** a checkpoint taken with a purchase waiting, a chair held and a seat reserved resumes identically after relocation, without restoring a live network connection.

### G3. Reuse the existing host simulation

Declare the permitted gameplay input and reliable request formats used in [session.c](./src/session.c). Exclude private text, room-code keystrokes and unclassified datagrams. Let Fieldwork capture its delivered messages, peer lifetimes, session state and relevant send results. Avoid logging a second copy of commands derived from those messages.

For offline host playback, bind Fieldwork's offline session to the existing network interface. Run the same `receive`, validation, seat assignment, command merge, combat and physics code in the same order. Never call live listen, connect or directory functions during playback. Keep diagnostics such as RTT and UI polling outside deterministic gameplay.

Reuse the existing menu callback for choices resolved during presentation. Submit any additional game-only result once through the public external event API. Extend `replay_digest` with the game-owned state identified in G2 in a stable order. Hash initialized fields and logical identities. Skip pointers, padding, UI clocks and diagnostics.

**Done when** the host trace matches in a fresh offline process, including network timeouts, duplicate requests, lost and resumed players and a seat replacement. If reproducing a Fieldwork network call would require a private shim, supply an engine reproducer and resolve the missing public capability in Fieldwork.

### G4. Connect player controls and document the limitations

Use the SDK's recording settings, status, export and report actions through [Grenville's UI](./src/ui.c). Provide a persistent capture toggle, visible retained duration, save recent play and local report deletion. Open replays from the offline menu. Keep guest capture controls unavailable and explain that the host records. A headless host reports capture status through its startup log and accepts an explicit opt-out.

Keep the standard `replay record`, `replay stop`, `replay save 30`, `replay play` and `replay crash` behavior wherever the console is available. Update the [player guide](./README.md#solo-replay-and-crash-recovery) and [engine notes](./ENGINE_NOTES.md) once verified. Explain that stopping the manual file leaves automatic protection active and that a changed build or lodge may invalidate saved files.

**Done when** a packaged build can save a clip, disable and re-enable background capture, view a local report and delete it without enabling online developer tools.

## Game-specific acceptance tests

Extend [the offscreen driver](./tests/replay.c), [the isolated runner](./tests/replay.py) and [the co-op harness](./tests/coop.py). Use temporary per-process profiles and private maps. Disable core dumps for deliberate faults in isolated test children. Keep worker physics and offscreen rendering. Record an independent test trace on the host or solo process. Guests report only the ordinary test results and recorder status.

| Scenario | What must pass |
| --- | --- |
| Solo firefight | From the menu, start a wave, aim, fire, reload, change gear, buy, move a chair and board the ATV. Verify every completed tick, ammunition, health, balance, ownership and wave state in a fresh process |
| Purchase across a checkpoint | Queue two purchases, repeat a request ID and take a checkpoint with one purchase pending. Replay from that checkpoint. Confirm exactly one debit per accepted purchase and identical inventory |
| Held movement and packet loss | Delay, duplicate and reorder messages across the 15-tick timeout. Verify the first neutral movement tick and the decision to reject stale inputs |
| Reconnect and replacement | Lose a player holding furniture or riding the ATV. Check seat reservation, release and resume. Reassign a seat and verify old bullets, drops and area damage cannot credit the new player |
| Full match | Run 1, 4 and 9 guests. Include bots, revive, five waves and a restart. Compare the host's roster, kills, shots, deposits, upgrades and result at the same ticks during offline playback |
| Guest exclusion | Attempt capture via settings, console, API and environment while joining and playing. Crash a guest in isolation. Verify zero replay storage or files on that guest. Host continues and can export the disconnect |
| Host crash | Interrupt a tick during a chair grab or attack. Relaunch the same binary offline without the directory or peers. Verify all completed ticks and distinguish an optional pending retry from a verified result |
| Concurrent saves and pressure | Export the last 30 seconds while recording a long file. Cross two rotations and stop manual capture. Recover a later crash. All three files and the independent quicksave survive within the 128 MiB recorder limit |
| Compatibility and privacy | Test F12, F5/F6, a changed map, a damaged file and a synthetic room code held across a role change. Bad files leave the current world usable. No private text or codes survive |
| Shipping defaults | Test fresh and upgraded profiles in Debug, ReleaseSafe, ReleaseFast and ReleaseSmall with matching SDKs. Unset `FW_REPLAY_MIB` for default tests, then test zero and an oversized request. Verify the actual extracted package separately from `editor_test` |

The current automated drivers override settings or use headless hosts. Add a graphical host run and a run with the packaged executable. Open a headless host recording in the graphical viewer. Compare authoritative gameplay independently of optional particles and effects. The viewer must make zero real network calls.

### Baseline commands

Run from the Grenville checkout after installing the matching SDK. These are existing baselines. Extend their assertions to cover the cases above during implementation.

```sh
zig build test
zig build test-replay
zig build test-editor
zig build test-network -- 1 --threaded
zig build test-network -- 4 --threaded --impaired
zig build test-network -- 9 --threaded
zig build test-network -- 2 --threaded --continuity
zig build test-network -- 1 --threaded --relay
zig build test-network -- 1 --threaded --playtest
zig build package -Doptimize=ReleaseFast
```

The relay test can use the existing local RoomDirectory binary. Use matching SDK and game optimization settings when testing packages. Playback requires no directory service.

### Release evidence

Compare capture off, automatic history and automatic plus manual recording. Run at least five paired trials with the same map, seed, hardware and traffic. Include a two-hour soak and a ten-player room. Report CPU time, p95 and p99 frame and tick times, physics waits, network jitter, peak recorder bytes and shortest retained duration. Aim for under 1% additional CPU time per simulated second. Report inconclusive measurements when noise exceeds that target.

Fail on any recorder memory overshoot, any guest replay storage, unexpected recording traffic, unreported missing intervals or unexplained state mismatch. A shorter playable window under memory pressure is acceptable. Preserve the first failing tick and test logs. Report skipped cases. The game integration is complete when these checks pass through the public SDK without game-owned recording infrastructure.
