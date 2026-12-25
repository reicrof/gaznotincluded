# Grenville entity migration

This local branch preserves the replay handoff from GazNotIncluded at `8f1a6f3` on top of `cb25be7`. The isolated reference at `489641e` adapts the F12 workspace test and builds with the linked engine. It leaves the original directory untouched.

## Lodge and grid

Use Fieldwork `173f586` or later. `src/lodge.c` uses the public document API for typed reads, edits, staged reread, revision checks and replacement. The scene has 77 authored IDs. The three layouts share 44 movable furniture definitions, ten spawn markers, four controls, 18 lamps and one sky. The GLB parts library remains independent. Static geometry batches and collision boxes keep their layout masks. The group command only runs on a grid edge. Power stages and their transition tick belong to the host and live in the match image. A late guest receives the last grid edge with the current stage. The state change is instantaneous.

The lighting panel still owns local preferences, draft preview and motion settings. Personal overrides never write the registry. The game resolves fixtures by component and tag, submits a single light per active slot and uses the same values to tint its glass. Only the F12 UI adapter and editor tests still reach into the engine workspace. The application no longer parses GLB lights or writes JSON.

## Verification

All runs use worker physics. Keep `FW_TEST_OFFSCREEN=1`, a temporary profile and the client Zig targets. The reference passed 299 gameplay checks, F12 and fresh-process replay. `GREN_CAPTURE="$PWD/build/captures" zig build test-editor` exercises all four power stages in the 1, 4 and 10 player layouts in addition to the normal test. Logs print camera, environment and lamp readings in hexadecimal for exact comparison. The reference manifest `build/before.sha256` has SHA-256 `5518121e863ad8aa1ca12f9680fd5438cc3c9ff138047ce857d82fdaa5f007ec`. Captures and profile data stay under ignored build paths.

The first migrated run matched all 12 sets of camera, sky and lamp inputs. Across 44,236,800 RGBA bytes the mean absolute channel delta was 0.00915 out of 255, maximum 9. Two runs of the unmodified game differed by 0.01320, maximum 13. The F12 suite also changes furniture and metadata under an existing personal lighting save, checks merge and conflict handling, reloads the result and verifies the distributed copy. Converting the controls and guest packet passed 299 gameplay checks plus a fresh-process replay, registry reuse, F5/F6, relocation, corrupt and stale input rejection and interrupted playback recovery.

The host packet is 984 of 1,024 bytes at maximum occupancy. The three-player loopback continuity check passed late entry, two outages, seat recovery, inventory and agreement at the end of the match.
