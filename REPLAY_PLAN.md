# Unified replay and always-on crash recording

Grenville should keep enough recent play to investigate a crash or save a bug after it happens. Solo games record locally. **Only the host records multiplayer matches.** Playback runs offline.

## In scope

- **Enable recording by default in every Grenville build from the start.** Solo players, hosts who also play and headless hosts start capturing automatically. Joining a room as a guest never enables capture.
- **Limit recorder memory to 128 MiB per recording process.** Share this limit across background capture, manual recording, checkpoint preparation and exports. Keep the most recent playable history that fits and show its actual duration.
- Unify how checkpoints, manual recordings and automatic crash recordings capture and replay gameplay.
- Preserve recent history across buffer rollovers. Keep crash protection active while a player records a longer session.
- Reproduce the host's decisions and the commands it applied for every player. Keep the live room running while recording.
- Verify recovery, accuracy, resource use and the effect on live play. Use Grenville for the first integration and keep RoomDirectory unchanged.

## Proposed approach

Fieldwork owns the recorder, storage, crash handling, validation and offline player. Grenville supplies game state and the decisions that affect each tick. Guests keep their existing short history for movement prediction. They allocate no replay buffer, support no manual recording and write no replay files.

Include player controls and privacy tests from the first milestone. Let players turn automatic recording off, keep that choice across launches and delete saved reports locally. Verify the default in the packaged game with the online developer console unavailable.

| While a guest is moving a chair | Expected evidence |
| --- | --- |
| The host crashes | Recover the host's last complete ticks and any fully sampled pending input. Inspect who held the chair and how physics moved it |
| The guest crashes | The host continues recording and can save the lead-up to the disconnect. There is no guest replay to diagnose local rendering or prediction |
| The same interaction happens in solo | Replay the local inputs and simulation from the most recent usable checkpoint before the clip |

Target five minutes of history, a checkpoint every 30 seconds and five local crash reports. Under pressure, shorten history before exceeding the memory limit. Keep reports local with automatic uploads off.

See the [implementation sequence and test plan](./REPLAY_DESIGN_AND_TESTS.md) for the proposed interfaces, failure rules, test cases and release criteria. The current [solo controls](./README.md#solo-replay-and-crash-recovery) remain the baseline.
