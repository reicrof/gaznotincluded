# Grenville entity migration

This local branch preserves the replay handoff from GazNotIncluded at `8f1a6f3` on top of `cb25be7`. The isolated reference at `489641e` adapts the F12 workspace test and builds with the linked engine. It leaves the original directory untouched.

## Lodge and grid

Use Fieldwork `173f586` or later. `src/lodge.c` uses the public document API for typed reads, edits, staged reread, revision checks and replacement. The scene has 77 authored IDs. The three layouts share 44 movable furniture definitions, ten spawn markers, four controls, 18 lamps and one sky. The GLB parts library remains independent. Static geometry batches and collision boxes keep their layout masks. The group command only runs on a grid edge. Power stages and their transition tick belong to the host and live in the match image. A late guest receives the last grid edge with the current stage. The state change is instantaneous.

The lighting panel still owns local preferences, draft preview and motion settings. Personal overrides never write the registry. The game resolves fixtures by component and tag, submits a single light per active slot and uses the same values to tint its glass. Only the F12 UI adapter and editor tests still reach into the engine workspace. The application no longer parses GLB lights or writes JSON.

## Verification

All runs use worker physics. Keep `FW_TEST_OFFSCREEN=1`, a temporary profile and the client Zig targets. The reference passed 299 gameplay checks, F12 and fresh-process replay. `GREN_CAPTURE="$PWD/build/captures" zig build test-editor` exercises all four power stages in the 1, 4 and 10 player layouts in addition to the normal test. Logs print camera, environment and lamp readings in hexadecimal for exact comparison. The reference manifest `build/before.sha256` has SHA-256 `5518121e863ad8aa1ca12f9680fd5438cc3c9ff138047ce857d82fdaa5f007ec`. Captures and profile data stay under ignored build paths.

The first migrated run matched all 12 sets of camera, sky and lamp inputs. Across 44,236,800 RGBA bytes the mean absolute channel delta was 0.00915 out of 255, maximum 9. Two runs of the unmodified game differed by 0.01320, maximum 13. The F12 suite also changes furniture and metadata under an existing personal lighting save, checks merge and conflict handling, reloads the result and verifies the distributed copy. Converting the controls and guest packet passed 299 gameplay checks plus a fresh-process replay, registry reuse, F5/F6, relocation, corrupt and stale input rejection and interrupted playback recovery.

The host packet is 984 of 1,024 bytes at maximum occupancy. The three-player loopback continuity check passed late entry, two outages, seat recovery, inventory and agreement at the end of the match.

## Runtime objects

The registry belongs to the game host. Each room or match owns a cleanup group. The server and standalone simulation attach bodies and navigation to live IDs. Guests reconstruct local IDs from validated snapshots and object pages. Rendering carries the IDs through rigid boxes, sorted part batches and skinned model batches. A failed or inactive shot has no membership. An authenticated outage keeps the host's reserved pawn, while a released seat cannot inherit another player's projectiles.

| Objects | Component and use |
| --- | --- |
| `lodge.props`, `lodge.chairs` | `grenville.carry` references one authored definition and controls grab and lift rules. The physics body and navigation obstacles use the same ID. |
| `lodge.players`, `lodge.atv`, `lodge.drops` | `grenville.interaction` supplies enabled and radius for revives, boarding and pickup. A weapon in a hand or magazine belongs to its holder until dropped. |
| `lodge.robots` | `grenville.robot` gates robot decisions. Only live robots have IDs. Each wave creates fresh navigation state. |
| `lodge.zones` | Smoke opacity tests and fire damage use the radius on the live area. Grenades, thrown cores and weapons enter the drop pool. |
| `lodge.rounds` | `grenville.ballistics` drives travel speed. Immediate ray attacks and their tracers, flashes, particles and decals remain combat and presentation effects. |

The fixed update reconciles the active slots. The component pools own the new rules. Existing match records hold authoritative poses and network fields. The packet format is `0x474e490c`. Pickups and zones have monotonically assigned birth numbers per match so even a lost empty page cannot preserve an old item's identity. Handles never travel over the network. Personal lighting, static part instances, UI poses and editor previews stay outside the match group.

The final F12 run checked all 44 furniture owners, the ATV and all third-person characters in each of the 12 frames. Renderer input traces matched the original SHA-256 `b5395d0bd3c5c00a4a40acc365fe269a7e2717387ed50c101d218a264d1f2b12`. Pixel differences averaged 0.00937 out of 255 with a maximum of 8. Debug passed 412 checks including all transient pools populated simultaneously, same-slot replacement and removal. Fresh-process replay verified 38 intervals after a match rotation and a relocated quickload. Recovery verified 147 intervals and retried the interrupted input. Both five-wave ReleaseFast scripts won with 30 kills. The regular playtest deposited three cores and bought a refill.

## Query measurements

Build the engine and client with `-Doptimize=ReleaseFast` and run `GREN_ENTITY_BENCH=1 FW_TEST_OFFSCREEN=1 zig-out/bin/grenville --threaded --test`. The opt-in fixture uses the actual game registry with all 40 robots, 128 drops, 256 rounds and 24 hazard areas active. Eight warmups precede 61 batches, each with 1,024 sweeps. The ID path shuffles 44 furniture handles. The tag path includes query setup, filtering, traversal and toggling all 24 chairs. The checksum validates the expected count and values. The first run measured 5.63 / 6.70 ns median / p95 per component read and 343.13 / 451.39 ns per whole chair update. The level allocation cursor did not grow. These measurements are local diagnostics.

The ten-player direct loopback run completed five waves with 120 kills and 1,334 shots, then restarted with empty scores. All nine clients agreed with the host. A subsequent cleanup drains pending handles before reusing their records. The updated binary passed the late join and two-outage run again and all 414 optimized checks. The second measurement was 5.66 / 7.36 ns per component read and 376.39 / 475.05 ns per full chair update, again with zero level growth.
