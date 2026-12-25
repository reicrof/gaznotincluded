# Fieldwork requests from the Grenville playtest

Grenville uses the built-in fog, plume and shaft shaders from Fieldwork 1a104fc. Wind gusts affect outdoor snow, fog and the ambient mix. The mood shifts with the power failure and the repair. Collision and enemy sight remain independent of decorative fog.

The ten survivors and ground robot use Fieldwork skinning, layers, masks, two-bone IK and the offline F12 animation inspector. The particle pool now belongs to the level and borrows a fixed-tick clock. Grenville’s private patch no longer carries the older animation changes. See [the asset import notes](ASSET_IMPORT.md) for the reproducible conversion and engine proposal.

The pinned Fieldwork revision includes independent gain and pitch ramps. The ATV and generator change pitch without restarting their loops. The wind, ambient bed, generator, hearth, ATV and individual fires share one ambience bus. Grenville keeps the playback IDs in presentation state and updates the mix from the local listener and match state.

| Missing capability in this SDK | What it would improve |
| --- | --- |
| Profile-driven offline FBX import with staged GLB validation | Share the converter, cache and diagnostics between games. Each game would supply its own skeleton mapping, material rules and clip list. |
| Public callbacks for live-session F12 dock panels and save actions | Grenville could replace the two Linux linker hooks in `src/lighting_editor.c` and stop depending on the private workspace layout. The game already owns the lighting data and file. |
| Shadowed volumetric cones for local spotlights | The Engineer's flashlight could reveal drifting snow and dust in a blacked-out room. The existing sun shaft follows directional light. |
| Dynamic furniture in mixer occlusion queries | Pulling a shelf across a doorway could muffle footsteps and impacts. Fixed lodge walls already occlude spatial sound on host and guest. |
| More than ten visible local media, or a cheaper shared field for many nearby smoke clouds | Keep atmospheric details visible in crowded fights. The game submits grenade plumes first and retains the particle layer for every field. |

These are candidates for a future engine pass. None requires a change to RoomDirectory.
