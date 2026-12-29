# Grenville asset import

Grenville uses the prebuilt Fieldwork SDK selected by `build.zig`. The import reads the art in the original project's Assets folder. Blender runs offline. The game loads embedded GLBs and has no dependency on Blender, FBX, Unity or the original project.

## Rebuild the 3D assets

Run these commands from the source checkout. The default source is `../BatteriesNotInvited/Assets`. Set `UNITY_ASSETS` or pass `-Dunity-assets=/path/to/Assets` to use another checkout.

```sh
zig build reimport
zig build check-import
zig build test-rigs
zig build run -- --characters
```

The conversion was tested on Linux with Blender 4.0.2, its binary FBX importer, Python 3.12, NumPy 2.3.5 and Pillow 13.0.0. Blender's Python needs both packages. If they are missing, use a matching Python interpreter to install them in a private directory that the wrapper adds to Blender's search path.

```sh
python3.12 -m pip install --target build/blender-python numpy==2.3.5 pillow==13.0.0
```

For a different Blender executable, run `zig build reimport -Dblender=/path/to/blender`. Ordinary game builds use the checked-in conversions and need none of these authoring tools.

- `zig build reimport` stages the fourteen generated GLBs in a temporary directory under build. It calls Grenville's headless validator on the entire set before replacing changed files, then refreshes the game build.
- `zig build check-import` repeats conversion and validation and fails on byte differences. It leaves the installed game assets alone. Use matching Blender and Python package versions for byte comparisons.
- `zig build test-rigs` checks the installed assets with the installed Fieldwork library. It works without the original project, Blender or a GPU.
- `zig build test-editor` uses offscreen Vulkan rendering, simulated input and temporary settings to exercise the model picker, animation inspector, actual game rendering and lighting workflows.

## Character physics

Each full-body GLB has its own versioned `skins[meshNode.skin].extras.fieldwork.ragdoll` object. Open **F12 → Animation → Physics** in the character inspector. The save button names the active GLB. Save to the source tree before reimporting and check in that GLB. Each body references a bone by name. The offsets, sizes, densities, damping, axes, angular limits, soft stops and drive targets all travel with the model. The separate first-person arms have no ragdoll.

Use `zig build reimport` or `zig build check-import`. The wrapper copies the complete ragdoll object from each existing character into the new skin of the same filename, preserving the new art and its other metadata. It checks referenced bones and validates the staged bindings in Grenville before installing any files. Missing definitions, incompatible bones, unknown versions, invalid settings or a change to a source GLB during validation stop the import. Restore a missing source GLB from version control before retrying. Reopen the inspector after a reimport. An older open draft cannot overwrite a changed file.

The Blender script generates intermediate art. Always send its output to a staging directory. The wrapper performs the merge. `zig build test-rigs` validates the installed characters, then measures robot drops on a temporary copy with [fixed test settings](tests/robot_ragdoll.json). Changing an actor in F12 leaves the regression baseline intact. To measure a particular authored drop against those same thresholds, run `./zig-out/bin/grenville --check-assets assets`.

## What gets converted

| Game output | Source and processing |
| --- | --- |
| `maps/grenville.glb` | Named Fieldwork entities for the lodge surfaces, colliders, scenery, movable props, controls, spawn points, lights and environment. The art converter leaves this file alone. |
| `assets/grenville.glb` | 59 named rigid parts, including the twelve shop firearms, the axe, moving weapon parts, three pines, scenery, lodge props, the ATV, pickups and four drone components. |
| `assets/IMN1.glb` | Bevelled, extruded version of `PlayerLogos/IMN1.png` with a thicker IMN pulse, dark inner walls and three 24K gold finishes. The mesh is one unit wide. |
| `assets/desert_eagle.glb` | Original Grenville model with a fixed barrel rib, exposed chamber, bevelled slide, black grip panels and the eye’s gold finishes. The [reload compilation](https://www.youtube.com/watch?v=d96arQkDohE&t=14s) supplied visual references for the profile and action. |
| `assets/actor00.glb` through `actor09.glb` | Ten survivor meshes from Polygon Generic and Polygon Shops, head attachments, original skin weights and retargeted female or male animation clips. Their order matches the wardrobe. |
| `assets/actor10.glb` | Ground robot mesh and the common 50-joint rig. The game adds attack poses, the visor, armor and weapons. The flying drone keeps its rigid rotors. |
| `assets/arms.glb` | The first-person arm mesh from `Character_FPSHands_01` with separately articulated glove fingers, 62 joints, a winter coat and 31 clips. |
| `assets/sights.glb` | Five generated parts for a rear notch, rear aperture, front blade and two paint inserts. The mount origin marks the top of the blade, the notch lip or the centre of the aperture. |

The eye and Eagle are standalone assets outside the Unity conversion. Keep their named nodes when editing them. The Eagle faces down local −Z and is one unit long. The GLB includes original `Fire`, `Reload` and `Tactical reload` clips for preview. During play, `src/motion.c` drives the `Frame`, `Magazine` and `Slide` from Grenville’s firing and reload timers so both hands follow the moving parts. The rear sight moves with the slide and the front sight stays on the barrel.

The explicit catalog in `tools/import_assets.py` selects the assets used by Grenville. It rejects missing or ambiguous source filenames. The script never reads a built Unity player, controller, prefab, scene or script. Source FBXs, OBJ files, texture sources and project metadata remain outside Grenville. Grenville loads the cartridge, shotgun shell and core from the existing `assets/equipment.glb`.

The first-person source omits the unweighted jaw. The importer checks the remaining bind points and parents and maps weights by joint name. The coat bands follow the arms in the rest pose. The source glove groups the middle, ring and little fingers. `glove_digits` replaces that strip on each hand, reuses the middle finger chain and adds three joints each for the ring and little fingers. The new chains inherit the middle finger's clip rotations for actions such as throwing. Grenville poses each digit separately when holding a gun. The seven-edge seam check guards against changes in the source glove topology.

For each gun, `src/motion.c` defines grip and sight offsets as fractions of the converted length and sight height in metres. After changing a gun mesh, inspect those offsets in the rendered view and run `zig build test` and `zig build test-editor`.

## What needed attention

1. **Rigid geometry and pivots.** Bake object transforms and triangulate the meshes. Rotate to Fieldwork's right-handed Y-up frame. Normalize weapon length and apply the per-model forward correction. Scale props into the lodge renderer's existing bounds. Split magazines and slides, bolts, cylinders, barrels or pumps using mesh names. Keep the inventory's part IDs and check the complete set before export. The drone files use a small subset of OBJ.
2. **The M1911.** Its ASCII FBX cannot go through this Blender binary FBX importer. A reader specific to this asset resolves geometry-to-model links, X rotation, translation, polygon indices and per-corner UVs. It does not implement the full ASCII format. Check new ASCII files separately.
3. **Materials.** Several source texture paths are empty, including the canoe, wood pile and mountain range. Resolve the palette PNG by asset family and preserve UV seams. Embed a downsampled copy up to 512 pixels on the long edge. Blender can warn about unsupported user properties. The importer uses geometry, transforms, weights and animation tracks.
4. **Skinning.** Resolve the Synty armature and check the rest hierarchy and joint locations against the reference within one millimetre. Convert rest points to metres with the character facing negative Z. Use parent-relative rest offsets and inverse bind matrices. Preserve original vertex indices across splits for normals and UVs. Keep the four strongest influences per vertex, renormalize and reject unweighted vertices. Hair, hats and beards arrive as separate head-local meshes and receive full Head weight.
5. **Retargeting.** The Kevin Iglesias motion files have different names, bone rolls and a 100-fold root scale. Map the major limbs, spine, clavicles and finger groups explicitly. Transfer each joint's rest-relative world rotation into the destination basis, then recover parent-relative rotations. Keep the destination bone lengths. Use the motion scale correction for the falling body's hip height. Remove world travel, keep the feet near the floor during grounded motion and let Grenville move the collision body.
6. **Baking.** Sample at 30 Hz with both endpoints. Keep adjacent quaternion signs consistent. Export linear translation and rotation tracks into one indexed, single-primitive skinned mesh with embedded textures. Each rig has 31 named clips, including directional locomotion, jumps, falling, landings, hits, downing, melee, throws, grips and three firearm families. Mesh variants can share identical motion data through Fieldwork.
7. **Validation.** `./zig-out/bin/grenville --check-assets assets` decodes the rigid library, then decodes every rig and creates its local motion cache. It uses the same clip names, upper-body and finger masks, and four limb bindings as gameplay. At the midpoint of each clip it checks scale, solves each limb back to its current contact within one millimetre and finishes a skin palette. This catches import mistakes. Real gameplay grips can still hit reach limits.

## Inspect the result

Run `zig build run -- --characters`. Use **A** and **D** to choose a model. Press **F12** and select **Animation** in the bottom bar or click the character. Use **Ctrl+Left/Right** (**Cmd+Left/Right** on macOS) to switch clips. Plain **Left/Right** steps through frames. Play, scrub, change the rate, turn the model and select a joint to see its axes. Orange bars show the upper-body mask. The solved preview layers finger grips on firearm clips. Use **Show base** to inspect the original baked motion. F12 returns to the viewer and Escape exits it.

Use `zig build run -- --preview 9` to check two moving teammates with actual weapon grips, and `zig build run -- --preview 26` for robot attachments. The normal F12 lighting editor stays available in the game. Fieldwork restricts its animation workspace to offline sessions.

## Could Fieldwork automate FBX import?

Yes. The repeatable part works in this checkout today. The SDK already provides GLB decoding, animation layers, IK, skin rendering, picking and an F12 skeleton inspector. It has no direct FBX loader. The SDK describes its input in `docs/character-animation.md`.

A good first engine addition would be an **offline import command** shared by the editor and continuous integration.

- Have a project profile list source files, mesh selectors, unit and axis conventions, material paths, skeleton aliases, clips, root motion policy and target GLB names. Keep Grenville's inventory IDs, motion mapping and attachment choices in the game profile.
- Run a versioned conversion worker outside the engine process. A headless Blender worker is sufficient for the binary files here. Evaluate a general FBX decoder covering ASCII and binary before expanding the asset-specific fallback. Report missing texture references, unexpected bind differences and unsupported channels per file.
- Validate staged output with the engine's actual decoders. Add per-project checks for required sockets, clip names, scale, reach and loop boundaries. Cache by source and texture hashes, profile, converter version and SDK asset contract. Publish successful conversions and preserve the last good import on failure.
- Expose **Reimport** and the diagnostics in an offline F12 asset panel. Reuse the existing animation preview to review skeletons, contacts and scale before accepting an unfamiliar rig. Rebind model handles and masks together on reload.

An unfamiliar skeleton still needs an approved mapping and a visual review. Grip placement, gameplay timing, terrain foot planting and collision rules remain game decisions. No RoomDirectory or network protocol change is needed.
