# Gaz Not Included • Grenville

Internal Fieldwork playtest for Linux x86-64. Run `./Play.sh` in this folder to open the menu, or `./Play.sh --solo` to spawn as Support. The packaged game needs Vulkan and zlib. Keep the executable, shaders and assets together. The game uses the Fieldwork preference directory for local settings.

## First run

Pick **Play solo** and choose a survivor and class. Start with one wave for a short run. Support carries the M1911, Assault starts with an axe, and Engineer has a shotgun and lights. Debug gear in the lobby places an equipment selection inside the hall and allows free purchases with B. Choose **AI crew** to add up to nine computer teammates. The debug host can use Escape to hold the timer, start a wave, grant cores, heal the team or enable invincibility.

Face north at spawn. After five seconds, reset the breaker beside the far door and restart the generator in the shed beyond that door for two shared cores. Look at each control from close range and press E. The red button by the purple dispenser starts a wave early. Survive the wave, collect cores from defeated robots and throw them into the purple intake. Press E at the counter to purchase gear and team upgrades. Winning or losing brings up results. The host can return everyone to the lobby for a new run.

| Input | Action |
| --- | --- |
| WASD, Shift, Space | Move, sprint, jump |
| Left mouse | Fire, throw, eat an apple, punch, or release a charged axe strike |
| Right mouse, middle mouse | Aim, quick melee |
| R, wheel or number keys | Reload, switch inventory slot |
| E | Use, pick up, revive, board or leave ATV |
| Hold E | Grab or drag furniture |
| Hold Q for 0.4 s and release | Toss one item or throw a held prop |
| WASD and Space on ATV | Drive, steer and brake |
| Escape | Local menu. The simulation keeps running. |

## Co-op

Use **Host a room**, then share the code shown in the ready room. Guests choose **Join with code**, enter the code and select **Ready**. The host starts when everyone is ready. All players must run the same build. The existing Fieldwork RoomDirectory and transport handle discovery, NAT traversal and relay. Internet rooms depend on the configured directory being reachable. The game does not start a directory or change the service. The host plays and owns the simulation. There is no host migration.

For an existing direct server certificate setup, run `./Play.sh --host --cert /path/cert.pem --key /path/key.pem --port 42000`. On each guest run `./Play.sh --connect HOST --ca /path/ca.pem --port 42000` with a hostname or address covered by that certificate. Keep the host key private.

To test relay routing, run `./Play.sh --join CODE --relay --net-stats` with the host’s actual code. The console reports the path Fieldwork established for each peer. Leave out `--relay` for normal room-code routing. Everyone needs the updated game because the network protocol changed.

### Guest controls and network diagnostics

Guests see movement, aiming, recoil and muzzle flashes locally. The host determines impacts, health, inventory, purchases and revives. The guest replays unacknowledged movement for up to 300 ms and blends small corrections. The movement estimate clips against the fixed lodge. Moving furniture, ramps and vehicle contacts can still cause corrections when the host resolves them.

The game sends a sequenced movement sample each tick. Reliable requests carry individual actions, including trigger presses, item use, purchases and lobby changes. The host checks each request against the current run and processes queued actions in order. It stops applying a guest’s held controls after 15 ticks without fresh input.

Every three ticks the host publishes a complete player and robot update for each guest, with that guest’s inventory. Separate updates carry furniture, dropped items and active smoke or fire. Each group refreshes on change and at least every 15 ticks during play. Guests discard out-of-order updates and clear predictions on run changes.

Use `--net-stats` to log round-trip time, jitter, bytes transferred and sampled queue depth. On a guest, `ack` is the mean delay from sending movement to receiving a host acknowledgment. `age` and `maxGap` measure ticks since the last update and the longest gap between updates. `maxCorrection` measures blended position corrections in metres. `snaps` counts larger position adjustments, including test teleports.

## Source checkout

Build with `make -j6`. The default sibling checkout is `$HOME/code/Fieldwork`. Override it with `FIELDWORK=/absolute/path`. The Makefile takes an isolated archive of the pinned Fieldwork revision and applies the matching changes in `engine/fieldwork.patch`. It uses the existing Linux SDK dependencies. The patch mirrors changes already applied to the shared engine. Do not apply it a second time there.

- `make test` runs deterministic headless game checks. `./Play.sh --test --threaded` repeats them with threaded physics.
- `./Play.sh --defense` exercises five waves with a stationary automatic marksman, accelerated breaks and reserve refills. Damage and reloads use normal game rules.
- `bash tests/loopback.sh 9` runs one local host and nine guests on 127.0.0.1 using Fieldwork's development certificates in build/release/local-net. It checks input, wave start, layout and synchronized results, using a scripted enemy clear. Use 1 or 4 instead of 9 for smaller rosters.
- `python3 -B tests/coop.py 1` runs a host and one guest through five waves, results, a second start in the same room and a forced defeat. The test positions players and a chair, supplies cores, downs the host for a guest revive, shortens breaks and tops up reserves. Automated players use normal shooting and reload commands. Each peer must report matching results for both runs.
- `python3 -B tests/coop.py 9 --impaired --threaded` runs nine guests through the pinned Fieldwork test proxy. It simulates 100 ms round-trip latency, 15 ms one-way jitter, 4% packet loss, duplication and reordering. Direct tests use the same development certificates as the short loopback check.
- `python3 -B tests/coop.py 9 --relay` launches the existing Rust binary on loopback with a temporary certificate and configuration. It checks the actual relay path at both ends. The default binary is `../RoomDirectory/target/release/room-directory`. Set `ROOM_DIRECTORY` to override the path. This test requires OpenSSL and does not contact the public service.
- `make package` prepares dist/Grenville and its compressed archive.
- `./Play.sh --preview 1` opens a brief hands-off preview of the snowy lodge. Modes 2–8 show the ready room, first person, survivor selection, combat, store, settings and class selection.
- `./Play.sh --preview 9` shows two survivors walking with weapons. Use modes 10–21 for the twelve firearms in shop order, 22 for the axe, 23 for an M4 reload, 24 for the M1911 sights and 25 for automatic fire.

## Motion and effects

Near the generator, listen for the motor to fade out during a power cut and return after a repair. The generator reuses the ATV idle recording. Wind rises outdoors, the hearth is louder in the hall, and each fire grows quieter during its final two seconds. These sounds share the effects volume setting and fade independently.

Fieldwork provides two-bone inverse kinematics and the animated night sky and fog. The game owns the grip points, hand poses, stride, sway and reload timing in `src/motion.c` and `src/effects.c`. Each gun has a trigger grip, a support point, a magazine or chamber location and a muzzle. Changing a cosmetic grip does not change the host's hit tests.

The two porches use the same layout for the visible timbers, stone bases and physical obstacles. The checks cover both entrances, the shooting surfaces on all twenty posts and bases, and a player walking into a post. The fine decorative hardware has no separate colliders.

The scene uses Fieldwork particles for windblown snow, low mist, smoke, flames, sparks, dust and pickups. Moonlight changes over time. Lanterns, the hearth and the Engineer's flashlight provide local lighting. Some lights cast dynamic shadows to keep the rendering cost down.

## Playtest scope

This is a new game implementation built from the design documents. The GLB libraries combine offline conversions of the project's art with new gloves, sleeves and moving parts. The WAV effects are offline conversions of the project's recordings. No Unity runtime, project metadata, source scenes or music are included. Keep these project assets internal.

Characters use articulated mesh sections and procedural IK. Extreme poses may reveal seams or clipping. The feet follow the stride cycle and do not yet plant against individual steps or slopes. The cloud layer and depth and height fog are shader effects.

Vehicle handling is simplified. Weapons and melee use sampled collision. The host owns game state. Local tests cover simulated poor network conditions and a local relay. Public internet routing and play between physical machines still need a playtest. Vehicle suspension, the remaining debug tools, other platforms and final balancing are still open.
