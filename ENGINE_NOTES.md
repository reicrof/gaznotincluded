# Fieldwork requests from the Grenville playtest

Grenville uses the built-in fog, plume and shaft shaders from the installed Fieldwork SDK. Wind gusts affect outdoor snow, fog and the ambient mix. The mood shifts with the power failure and the repair. Collision and enemy sight remain independent of decorative fog.

The ten survivors and ground robot use Fieldwork skinning, layers, masks, two-bone IK and the offline F12 animation inspector. The particle pool now belongs to the level and borrows a fixed-tick clock. See [the asset import notes](ASSET_IMPORT.md) for the reproducible conversion and engine proposal.

Fieldwork includes independent gain and pitch ramps. The ATV and generator change pitch without restarting their loops. Grenville mixes the wind, ambient bed, generator, hearth, ATV and individual fires on the ambience and vehicle buses using the local listener and match state.

Release 13 registers a pure fixed-tick source in Fieldwork for snow, flurries, the chimney and permanent fires. The engine stores one 16-byte schedule per exact frame, reconstructs the surviving particles on seeks and falls back to explicit bursts when the pool fills. Power-dependent dust, grenade fields and contact spray still depend on the match.

Release 12 extends the Fieldwork sound catalog from release 11 with particle bursts and decals. Grenville supplies definitions and emits effects from gameplay and weather, including on a headless server. Fieldwork captures admitted bursts, marks and sounds, then restores them on exact seeks and during room playback. Grenville projects the recorded muzzle onto the selected first-person weapon at draw time. Only releases 1–11 need visual reconstruction from legacy contacts. The generated scene decoder clears host registry handles before the viewer samples actors.

Build Grenville and its shaders against the matching Fieldwork SDK listed in [the build instructions](README.md#source-checkout). Fieldwork manages session identities, the public recorder, review and room streaming. Both solo and multiplayer publish the same player roster for replay cameras and star attribution. Grenville records the generated simulation, indexes player cameras and marks gameplay events. The viewer decodes the simulation into a separate scene. Physical controls, session routes and local UI state stay outside the shared file.
The [recording guide](README.md#recording-recovery-and-match-review) covers the private and visual outputs.
Grenville registers its actions and supplies the lodge file and validation callback to F12. Fieldwork handles input selection, gesture timing, cooldowns and trigger dispatch. Grenville supplies moving positions and applies the results on the host. The F12 test edits a private GLB with injected input and fires at the button after restarting.

The host prepares reusable physics and navigation storage before the recorder sizes its input stream.
In the two-player Debug rotation test, this allowed a clip to be exported during manual and match recording.
The recorder reported a peak of 118,751,232 bytes during the sampled run, within the 128 MiB cap.
The test uses one-second checkpoints to exercise rotation in a short session.

In the solo Metal test, the initial 32 MiB rewind allocation retained about 81 ticks during a quiet stretch after firing. At 36 MiB the same scene held 251 ticks after a longer run. The reference image occupied 28,208,648 bytes and worker storage took 4,112,240 bytes. The combined 108 MiB public and private recorder could save a manual file and export a fresh clip after an F12 branch. These are observations from a short Debug test. Retention depends on changes to the world.

The recording checkpoint hook resolves pending F12 button releases before the next private recording starts. Replay verification covers a movement key released inside F12. The shared viewer has its own render state and lighting registry, and borrows the network reader only between updates. The loopback test changes the guest camera and playhead independently of the host, verifies the guest writes no match file and replays the authoritative session without reopening a room.

| Missing capability in this SDK | What it would improve |
| --- | --- |
| Profile-driven offline FBX import with staged GLB validation | Share the converter, cache and diagnostics between games. Each game would supply its own skeleton mapping, material rules and clip list. |
| Shadowed volumetric cones for local spotlights | The Engineer's flashlight could reveal drifting snow and dust in a blacked-out room. The existing sun shaft follows directional light. |
| Dynamic furniture in mixer occlusion queries | Pulling a shelf across a doorway could muffle footsteps and impacts. Fixed lodge walls already occlude spatial sound on host and guest. |
| More than ten visible local media, or a cheaper shared field for many nearby smoke clouds | Keep atmospheric details visible in crowded fights. The game submits grenade plumes first and retains the particle layer for every field. |

These are candidates for a future engine pass. None requires a change to RoomDirectory.
