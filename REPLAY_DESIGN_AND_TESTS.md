# Fieldwork replay design and verification

This proposal supports the [Grenville replay plan](./REPLAY_PLAN.md). Work starts in Fieldwork, then moves to Grenville against a rebuilt SDK. RoomDirectory keeps its current protocol and code.

**Recording roles.** Every Grenville build enables automatic capture for solo and the authoritative multiplayer host, including a host who also plays and a headless host. A match has just one recorder. Guests cannot record, export recent play or create a crash replay. Keep ordinary guest prediction and network synchronization unchanged.

**Hard memory limit.** Each recording process has one 128 MiB budget for all recorder allocations, including temporary storage and simultaneous exports. Five minutes is a target. Preserve the newest continuous, playable interval that fits. No benchmark results are assumed.

## The case to prove

A guest grabs a chair as a robot fires. The host applies the grab, simulates the chair and briefly loses contact with the guest. Trigger separate faults on the host and the guest in two runs. Only the host can produce the multiplayer recording.

| Moment | Evidence to retain | What the tester should see |
| --- | --- | --- |
| Before the grab | Host checkpoint with the roster, chair pose, physics state and held items | Offline play starts from the server's state |
| At the grab | Command accepted for the guest's seat, grab target and resulting physics digest | The same player acquires the chair on the same tick |
| While disconnected | Host's command fallback, reserved seat and loss or resume decisions | The replay follows the host's decisions even when packets were late or lost |
| Host fault | Last completed tick and any fully sampled pending input | Recover offline from the host report. Mark an interrupted operation as a retry if enough input survived |
| Guest fault | The host can export the lead-up to the disconnect and keep playing | No replay files appear on the guest. The host cannot reproduce a fault confined to guest rendering or prediction |

This is a simulation replay. The success criterion is the same sequence of game decisions and state at tick boundaries. GPU failures, driver faults and thread races may need separate diagnostics. A replay cannot guarantee the same crash on a second run.

## What to share

| Existing feature | Reuse | Change |
| --- | --- | --- |
| F5/F6 checkpoint | Relocatable world, build and map checks, restore callbacks | Use the same capture operation for periodic starting points. Keep the quicksave slot independent |
| Solo replay | Routed input, external events, fixed ticks, state digests, pending input retry | Produce one ordered stream with multiple consumers |
| Multiplayer snapshots | Existing seat filtering, acknowledgements, object pages and delivery order | Keep the network format. Capture commands and decisions at the host before sending tailored updates |
| RAM crash capture | Publication of completed and pending input, process crash handlers and safe file replacement | Retain several replayable intervals at once. Protect the previous history during rotation |
| Multiplayer prediction | Short local movement history and reconciliation | Leave this transient on guests. Never copy it into a recording |

The current [Grenville setup](./src/main.c) enables a checkpoint tag only in local play. [Replay callbacks](./src/replay.c) already rebind the simulation after restore. [Network delivery](./src/session.c) sends a different snapshot to each seat every three ticks. [Prediction](./src/client.c) replays up to 300 ms of local movement. A sequence of guest snapshots alone misses other players' private state and some decisions between updates.

In the sibling Fieldwork checkout, inspect `src/fieldwork/replay.c`, `replay_buffer.c`, `game.c`, `game_session.c`, `game_checkpoint.c` and `console.c`. The current recorder chooses a file or RAM. A full buffer discards the old segment. The graphical loop waits for physics on every recorded tick. The headless loop needs the same recording hooks. Starting a recording can change rewind history, so automatic checkpoints need a separate path.

## Proposed player controls

| Control | Expected behavior |
| --- | --- |
| `replay` | Show role, automatic capture status, oldest and newest usable tick, retained seconds, memory usage, manual recording status and any gap or error |
| `replay save` or `replay save 30` | Export available history or the last 30 seconds to a new file. Report actual length and path. Keep recording |
| `replay record` and `replay stop` | Start and finalize a separate manual file. Stopping manual capture leaves automatic protection armed. Report which operation stopped |
| `replay memory` and `replay watch` | Preserve the existing explicit RAM workflow when automatic capture is off. With automatic capture on, report its state and offer offline viewing of a saved copy |
| `replay play` and `replay crash` | Open the last manual recording or last recoverable crash offline. Allow selecting a named export or older report. Show compatibility failures before changing the world |
| Capture preference | Disable background capture, discard its RAM contents and keep existing files. Provide a separate local deletion action. Keep the existing environment override for tests |

In a live room, only the host can record and export. Keep load, seek, step, timescale, rewind and playback unavailable to every live participant. Provide capture status, recent export, a persistent on/off setting and local report deletion through the game UI. Guest status should explain that only the host records. Keep release restrictions on developer tools intact. Offer report playback from the offline menu. During playback protect the selected report from replacement if the pending input crashes again.

## Implementation sequence

These stages describe engineering dependencies. The first feature delivery covers all builds. Run the release checks as each path becomes available.

### 1. Establish the build defaults and measure the current recorder

Define the default and player controls alongside the first integration tests. Start solo and host sessions with a fresh profile, no `FW_REPLAY_MIB` and no console input. Check that capture starts at the first safe simulation boundary and the first complete tick is recoverable. Repeat with a saved preference to disable capture. Verify that the preference applies before the first tick and survives a restart and role change. A guest always has capture disabled, regardless of settings.

Test the actual packaged game early. Run without the online developer console. Exercise the settings and deletion controls, check the local files and scan for excluded data. Include an offscreen, isolated crash and a fresh offline relaunch with the identical binary. A headless host should report the active policy through its startup log and support an explicit configuration override because it skips the graphical preferences.

Fieldwork currently records routed keys before [Grenville handles them](./src/input.c). End any previous capture before opening the join screen. Exclude private text and room-code keys from events and checkpoint state, including keys held across a transition. On the host, record admission by seat without connection details.

Run the same seeded solo fight with capture off, current RAM capture on, and a prototype that reads completed state at normal physics publication. Compare tick digests, physics wait time, frame times, world size and bytes per second. Include worker physics, a dedicated headless host and a rendered guest in the baseline measurements.

Separate the monotonic recording sequence from the simulation tick. Pause, rewind and a match restart can repeat or move the simulation tick backwards. Define the clock for a requested clip as recorded time, including menu intervals. Log both sequence and simulation tick.

**Exit evidence** — A repeatable offscreen benchmark, automated checks for the build default and privacy controls, and a trace showing when inputs become recoverable and each result becomes verifiable. Any change in the order of physics, input or network publication needs a fix and a repeat run.

### 2. Separate capture from restore in Fieldwork

Add an optional recording policy to the game configuration with role, format tag, history duration, byte budget, checkpoint cadence and report limit. Keep existing checkpoint controls opt-in. Authorize capture only for explicitly configured solo and host roles. Check that permission before allocating or arming a recorder, including through console, environment and API entry points. Preserve the session guard and the existing rebindable keys.

Use one capture path for graphical and headless loops. Collect input and resolved events in order. Publish a complete input sample before simulation when possible. Append the game digest once worker physics has published the result and before a later event can change the hashed state. Never read a world while the worker is changing it. Give background writers private immutable copies.

Write a versioned recording with build, module, game, map revision, tick rate, role, schema, checkpoint index, event ranges and integrity checks. Each entry names its recording sequence and simulation tick. Validate offsets, lengths and limits before allocating or restoring. Keep existing quicksaves separate. Keep the current replay reader where compatible and explain mismatches clearly.

**Exit evidence** — Existing solo recordings made with the test build replay through the new path. Games without a recording policy keep their existing controls and costs. Only the live host can capture. No live participant can restore or alter time, even through a direct API call.

### 3. Keep a continuous rolling window

Start with a checkpoint and append inputs, resolved events and result digests. Prepare another checkpoint every 30 seconds at a safe boundary. Retain the checkpoint at or before the cutoff and all subsequent events. Publish a replacement only when its checkpoint and first complete interval are usable. Retire whole old ranges only after all readers release them.

| Example at 05m17s | Expected result with a five minute target |
| --- | --- |
| Oldest visible time | 00m17s |
| Required checkpoint | 00m00s, followed by 17 seconds of hidden simulation to reach the visible start |
| At 05m30s | Once the 00m30s checkpoint is valid and no reader needs the earlier range, retire the 00m00s range |
| Crash during rotation | Read the last published continuous range, even if the new checkpoint is incomplete |

Enforce a single ceiling of **134,217,728 bytes** before allocation. Account for pages and alignment, metadata, checkpoints, event data, temporary copies, crash publication records and writer queues. Count shared blocks once and keep them charged while pinned. A five minute window at 30 second spacing can require eleven retained checkpoints plus a replacement in progress. Reserve space for the next checkpoint and tick inside the cap before accepting more history or exports.

Audit Fieldwork's `world.c` and `game_checkpoint.c` for full snapshot copies, pointer relocation tables and temporary encoding buffers. Prefer one immutable snapshot shared by writers. Charge every recorder-owned copy and scratch allocation even when borrowed from another allocator. Track the underlying game's normal world and independent F5 save separately. Test both operations running together.

Limit all entry points to the same budget. The existing `replay memory` command requests 256 MiB and the buffer adds its own header. Route these through the policy. Clamp larger requests, including `FW_REPLAY_MIB=256`, to the remaining allowed capacity and show the effective limit. Continue to support explicit zero to disable automatic capture. Use smaller limits for stress tests.

Under pressure, retire the oldest complete ranges while keeping a valid starting checkpoint. Report the reduced duration. Refuse or cancel an export if its pinned data would prevent safe rotation. Never fall back to an unbounded allocation. If even a checkpoint and one tick cannot fit, report the failure and preserve the previous valid report.

A map, module or eligible role change starts a new compatible range. Mark any gap explicitly. In games with rewind, preserve the history needed by a recorded branch or start a new range at that branch. Automatic capture must leave gameplay rewind intact.

**Exit evidence** — Forced small buffers rotate repeatedly without losing all history at a boundary. A failed checkpoint, slow export or oversized event never exposes an incomplete range as verified.

### 4. Share the stream between manual saves and crash recovery

Give RAM history, manual disk recording and recent exports independent lifetimes. Export from the preceding checkpoint with a hidden lead-in. Start manual recording from its own valid boundary. An export must release pinned data promptly. If its writer falls behind, fail that export explicitly while keeping gameplay and crash capture running.

Prepare the crash destination and immutable description of the last valid ranges before a fault. Extend the current platform handler to save only published bytes using its safe operations. Avoid allocations, locks, formatting, game callbacks or new worker jobs in the handler. Preserve the original termination behavior. Finalize metadata, log excerpts and any available crash diagnostics on the next launch.

Use unique local files per run and process. Commit a new report before rotating older ones. Preserve the existing quicksave, manual file and previous good report on failure. Retain only approved gameplay fields. Exclude credentials, connection tokens, addresses, room codes, chat, voice and unrestricted logs. Keep reports local. Normal exit releases RAM. Power loss and an uncatchable kill can leave no new report.

**Exit evidence** — A player can save the last 30 seconds during a longer manual recording, stop that recording and still recover a later crash. Each file opens independently in a fresh process.

### 5. Integrate Grenville solo and the multiplayer host

Rebuild the Fieldwork SDK and set the solo and host policies in both launch paths. Keep the current [saved simulation](./src/grenville.h) and [menu event handling](./src/replay.c). Exercise the path from main menu through F12, new matches, F5/F6 and a crash. Review [match lifetime](./src/world.c) before enabling checkpointable storage on a live host. Keep audio and socket handles outside every checkpoint.

On the host, record the command applied to each seat after merging requests, continuous input and any timeout fallback. Capture roster changes, reserved seats, replacements, disconnects and host overrides at their actual execution points. [Lobby and bot decisions](./src/run.c) currently depend on live peer slots. Give offline simulation an equivalent seat mask. Recompute deterministic combat and physics once. Avoid replaying both an action and the outcome it already produces.

Apply roster events in the original `receive()` order before local control and simulation. Preserve the effects of a disconnect on ATV seats, held objects, actions and player positions. Reproduce ownership changes to projectiles and loot when a seat is reassigned. Fieldwork currently accepts external events between updates, while Grenville polls during an update. Add an ordered capture point for the host's receive and command phases. Moving an event by one tick fails verification.

For a tick with a guest purchase, record the seat, request identity and merged command. Run ordinary purchase validation in offline host simulation. Compare the resulting inventory, team balance and purchase count with the live trace. A duplicate request must never spend twice.

**Exit evidence** — A fresh offline process reproduces a full five-wave host recording including the same roster, authority decisions and digests. Playback starts with no network service or credentials. The original host keeps its tick rate and admission policy during capture.

### 6. Keep guests outside the recorder

Grenville reuses a display across sessions. Determine recording permission from the requested launch role before initialization. Never infer permission from a false guest flag. It can also be false while joining, after a failed connection or during disconnection. Joining by code, direct connection and relay must all enter with recording disabled.

Before entering a guest session, close the preceding recording, finish or cancel pending exports, unpublish the crash buffer and release its storage safely. Retain existing saved files. Reject guest capture attempts through configuration, environment, console and public API. Do not install a replay crash handler, collect local commands, store received snapshots for playback or request a host recording on the guest's behalf.

Keep guest movement prediction and reconciliation in [the existing client code](./src/client.c). No replay traffic or new RoomDirectory protocol is needed. When the player later launches solo or hosts a room, apply the saved preference and create a fresh checkpoint.

**Exit evidence** — Repeated switches between solo, a failed join, a connected guest, host and guest leave no recorder allocations or active replay crash target on the guest. Guest movement and reconnects still work. A host export replays the match up to and beyond the guest's departure.

### 7. Verify the same default across all builds

Repeat the full workflow on a clean install and an upgrade from an existing Grenville profile. Verify that players can disable background capture independently of manual replay. Document local paths, commands, report deletion, host-only multiplayer recording and diagnostic limits in Grenville's README and Fieldwork's checkpoint and agent guides. Report retained time and cost for solo and host runs.

**Exit evidence** — All builds record solo and host sessions by default and exclude guests. Record results and logs for each required case. Flag failures, correct them and repeat the affected checks with the same default.

## How to test it

### Test method

1. Give each process a temporary profile, identical private map copy, unique recording paths and a recorded build identity. Use offscreen rendering, dummy audio and worker physics. Run fault injection only in isolated child processes with core dumps disabled.
2. During a scripted solo or host run, write a test-only reference trace independently of the replay writer. Record the ordered inputs and a per-tick digest plus human-readable checks for seats, health, ammunition, purchases, wave and chair position. Keep the reference trace out of performance runs. On guests, check recorder allocation counters and file creation without saving gameplay.
3. After checking live behavior, shut down only the test harness's peers and temporary directory server. Replay in a fresh process with network entry points instrumented to fail on use. Verify every completed tick. Compare selected checkpoints restored at different addresses with uninterrupted playback. Repeat from the earliest retained point, near the middle and just before the fault.
4. On a mismatch report the first sequence, tick, role, phase, expected value and observed value. Force a known divergent input in a test fixture with valid framing to prove that the checker catches the first wrong tick. Test damaged files separately.
5. Record the source presentation mode. Grenville skips some particles headlessly while Fieldwork hashes effects. Compare gameplay digests across headless and graphical runs. Check effects separately for like-for-like runs so a graphical viewer can display a headless recording without weakening the gameplay check.

### Required cases

| Group | Setup and action | Pass condition |
| --- | --- | --- |
| Build defaults | Test each Grenville optimization mode with a matching Fieldwork SDK, including packaged release binaries. Start solo, host and guest with fresh and upgraded profiles. Leave the environment override unset | Solo and host start recording automatically. A forced fault after the first completed tick produces a usable local report only on a recording process |
| Player controls | With online developer tools unavailable, export a clip, switch capture off, change roles, restart, delete a selected report and re-enable capture | Disabling frees the rolling history and prevents a new automatic report. The preference persists. Manual replay and unrelated files survive. Re-enabling starts fresh history |
| Format and ownership | Relocate the world. Truncate, corrupt or reorder chunks. Change build, role, tick rate, GLB and version separately | Compatible restores advance correctly. Invalid files leave the active world, old report and quicksave usable |
| Rolling history | Use a tiny deterministic budget for 100 rotations, then run 15 minutes at full scale. Save clips on either side of a checkpoint | No missing or duplicated sequence. After warm-up, a 30 second clip at 60 Hz shows 1,800 recorded intervals. A short history reports its real length |
| Hard cap | Measure every allocation and release. Exercise exact-fit and one-byte-over requests, legacy 256 MiB overrides, rollover with a stalled export, a concurrent manual writer and an F5 save in solo | Peak recorder allocation never exceeds 134,217,728 bytes, including temporary copies. No untracked fallback allocations. A shortened clip reports its real duration and replays cleanly |
| Overload | Fail checkpoint creation, exhaust the event budget, pin an export, stall its writer, fill the disk and deny writes | No blocked game loop or silent gap. RAM stays bounded. The last good range survives, or the recorder reports exactly why capture stopped |
| Concurrent recording | Start manual capture, export recent play, cross two rotations, stop manual capture, then crash | Manual file, clip and crash replay each open and match their ranges. F5 data remains intact |
| Fatal faults | Abort before first sample, during input, before and after physics publication, on a worker, during rotation and during export | Preserve the last complete prefix. Retry at most one fully sampled pending input. Never label a retry verified. An early fault cannot destroy an earlier report |
| Termination and retention | Clean exit, explicit disable, forced kill, two processes faulting in one profile, six reports and a crash during playback | No false new report on clean exit or forced kill. Unique files survive concurrent writes. Keep the five newest valid reports under the proposed policy. Protect the report being investigated |
| Solo gameplay | Record from menu, move, fire, reload, buy, move furniture, board ATV, enter F12, quickload, restart and cancel playback | Digests agree in each compatible range. Controls and sensitivity return correctly. No stuck fire or movement. F12 and F5/F6 keep their actions |
| Other Fieldwork games | Run Foundry and Switchyard, exercise pause, rewind across a checkpoint, branching and module or map changes | Rewind remains independent. Old and new worlds never mix. Games with recording disabled retain their controls |
| Multiplayer host | Test 1, 4 and 9 guests. Include bots, revive, chair collision, duplicate purchases, five waves, restart and a reserved seat | Same host trace on replay. No duplicated spending or kills. Restart and admissions agree. No new traffic from the recorder |
| Host under network loss | Delay, reorder, duplicate and drop updates. Include a late join, two outages, chair grab, ATV seat loss and replacement across a checkpoint | Offline playback reproduces the host's decisions and state on the same ticks with zero network calls. Live guests still reconnect and move normally |
| Guest exclusion | Test direct, code and relay connections. Force capture through environment, settings, console and API. Switch roles in one process, including a failed join | Zero guest recorder allocations, active replay crash handlers, saved clips or replay writes. Prior files are unchanged. Solo and host capture resume from fresh checkpoints |
| Live isolation | Attempt live load, play, rewind and time changes through console and API. Crash only a guest, then separately crash a host | Forbidden operations leave room state unchanged. Guest crash writes no replay. The host continues and can save the disconnect. A host crash produces a local report |
| Privacy | Enter a known room code, hold the last key across the transition and seed synthetic credentials. Decode host and solo events, checkpoint key state and metadata | No code keystrokes, stale held keys, seeded secrets, raw socket data or unapproved text in recordings. No automatic upload |

### Existing commands and new coverage

From Fieldwork, run the focused groups sequentially. Use network checks when changing networking. Check for skipped groups and use `--base REV` when the relevant changes have already been committed. Run focused memory and thread sanitizer tests on rotation, publication and writer lifetimes separately from signal-handler tests.

```sh
python3 tools/test_quiet.py test-checkpoint test-module test-replay-memory test-replay test-editor
python3 tools/test_quiet.py test-network
zig build fieldwork
```

From Grenville, run these baselines after rebuilding the SDK. The relay test uses the existing local RoomDirectory binary and temporary certificates.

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
```

These commands cover existing behavior. Extend Fieldwork's `tests/replay_memory.c` with rolling continuity while retaining overflow checks for legacy single segments. Extend [the console harness](./tests/replay.c) and [isolated runner](./tests/replay.py) for clips and crashes. Add host capture, offline playback, network-call counters, host trace comparison and guest exclusion checks to [the co-op harness](./tests/coop.py). Exercise a graphical host and a graphical guest separately because the existing co-op runner starts headless processes.

The current isolated runner sets `FW_REPLAY_MIB` for every scenario and runs `editor_test`. Add a separate path that removes the variable from the child environment and launches the game executable. Test `FW_REPLAY_MIB=0` separately as an explicit override. Pair SDK and game builds for `Debug`, `ReleaseSafe`, `ReleaseFast` and `ReleaseSmall`. Only the Debug SDK enables online developer tools. Verify the extracted package from `zig build package -Doptimize=ReleaseFast` with the matching release SDK and temporary profiles. Keep this check independent of the editor test hooks.

### Performance and release criteria

Compare capture off, current RAM capture where supported, rolling capture and rolling plus manual recording. Use identical builds, seeds, machines, frame settings and network impairment. Alternate order across at least five paired runs after warm-up. Repeat at peak action, including a ten-player room. Run a two-hour soak for leaks and timer drift.

| Measurement | Release check |
| --- | --- |
| Accuracy | Every completed interval matches its source. Gaps and unverified retries are visible |
| Retention | Aim for 18,000 intervals at 60 Hz. Measure the shortest usable window after warm-up in solo and on each host. Shorter history is acceptable under memory pressure if the retained range is valid and reported accurately |
| Memory | Hard maximum of 128 MiB per recording process including staging, pinned chunks and queues. Zero replay storage on guests. Any overshoot, even during rotation, fails the test |
| CPU and pacing | Aim for under 1% extra process CPU time per simulated second. Report median and p95/p99 frame, tick and physics wait times. Investigate any extra missed 60 Hz deadlines or rollover spikes |
| I/O and network | No recurring replay writes during RAM-only play. No extra network messages. Measure export latency, snapshot age, correction count and jitter against baseline |

If measurement noise exceeds the CPU target, report it as inconclusive and repeat longer runs. Keep a results table with hardware, SDK and game revisions, scenario, retained seconds, peak bytes, overhead, first mismatch, failures and skipped checks. Preserve the original failing trace when rerunning a case. A green co-op match alone cannot establish that replay works.
