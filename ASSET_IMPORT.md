# Grenville asset import

Grenville uses the Fieldwork revision pinned in the Makefile. The import reads the art in the original project's Assets folder. Blender runs offline. The game loads embedded GLBs and has no dependency on Blender, FBX, Unity or the original project.

## Rebuild the 3D assets

Run these commands from the source checkout. The default source is `$HOME/code/BatteriesNotInvited/Assets`. Override `UNITY_ASSETS` to point to another checkout.

```sh
make -j6
make reimport UNITY_ASSETS="$HOME/code/BatteriesNotInvited/Assets"
make check-import
make test-rigs
./Play.sh --characters
```

The conversion was tested on Linux with Blender 4.0.2, its binary FBX importer, Python 3.12, NumPy 2.3.5 and Pillow 13.0.0. Blender's Python needs both packages. If they are missing, use a matching Python interpreter to install them in a private directory that the wrapper adds to Blender's search path.

```sh
python3.12 -m pip install --target build/blender-python numpy==2.3.5 pillow==13.0.0
```

For a different Blender executable, build Grenville first, then run `python3 -B tools/reimport.py /path/to/Assets --blender /path/to/blender` followed by `make`. Ordinary game builds use the checked-in conversions and need none of these authoring tools.

- `make reimport` stages the twelve generated GLBs in a temporary directory under build. It calls Grenville's headless validator on the entire set before replacing changed files, then refreshes the game build.
- `make check-import` repeats conversion and validation and fails on byte differences. It leaves the installed game assets alone. Use matching Blender and Python package versions for byte comparisons.
- `make test-rigs` checks the installed assets with the pinned Fieldwork library. It works without the original project, Blender or a GPU.
- `make test-editor` uses a Vulkan window and temporary settings to exercise the model picker, animation inspector, actual game rendering and lighting workflows.

## What gets converted

| Game output | Source and processing |
| --- | --- |
| `assets/grenville.glb` | 59 named rigid parts, including all twelve firearms, the axe, moving weapon parts, three pines, scenery, lodge props, the ATV, pickups and four drone components. |
| `assets/actor00.glb` through `actor09.glb` | Ten survivor meshes from Polygon Generic and Polygon Shops, head attachments, original skin weights and retargeted female or male animation clips. Their order matches the wardrobe. |
| `assets/actor10.glb` | Ground robot mesh and the common 50-joint rig. The game adds attack poses, the visor, armor and weapons. The flying drone keeps its rigid rotors. |

The explicit catalog in `tools/import_assets.py` selects the assets used by Grenville. It rejects missing or ambiguous source filenames. The script never reads a built Unity player, controller, prefab, scene or script. Source FBXs, OBJ files, texture sources and project metadata remain outside Grenville. The existing first-person gloves, sleeves, casings and other game-authored parts live separately in `assets/equipment.glb`. This pass leaves audio, interface art and particle textures in place.

## What needed attention

1. **Rigid geometry and pivots.** Bake object transforms and triangulate the meshes. Rotate to Fieldwork's right-handed Y-up frame. Normalize weapon length and apply the per-model forward correction. Scale props into the lodge renderer's existing bounds. Split magazines and slides, bolts, cylinders, barrels or pumps using mesh names. Keep the inventory's part IDs and check the complete set before export. The drone files use a small subset of OBJ.
2. **The M1911.** Its ASCII FBX cannot go through this Blender binary FBX importer. A reader specific to this asset resolves geometry-to-model links, X rotation, translation, polygon indices and per-corner UVs. It does not implement the full ASCII format. Check new ASCII files separately.
3. **Materials.** Several source texture paths are empty, including the canoe, wood pile and mountain range. Resolve the palette PNG by asset family and preserve UV seams. Embed a downsampled copy up to 512 pixels on the long edge. Blender can warn about unsupported user properties. The importer uses geometry, transforms, weights and animation tracks.
4. **Skinning.** Resolve the Synty armature and check the rest hierarchy and joint locations against the reference within one millimetre. Convert rest points to metres with the character facing negative Z. Use parent-relative rest offsets and inverse bind matrices. Preserve original vertex indices across splits for normals and UVs. Keep the four strongest influences per vertex, renormalize and reject unweighted vertices. Hair, hats and beards arrive as separate head-local meshes and receive full Head weight.
5. **Retargeting.** The Kevin Iglesias motion files have different names, bone rolls and a 100-fold root scale. Map the major limbs, spine, clavicles and finger groups explicitly. Transfer each joint's rest-relative world rotation into the destination basis, then recover parent-relative rotations. Keep the destination bone lengths. Use the motion scale correction for the falling body's hip height. Remove world travel, keep the feet near the floor during grounded motion and let Grenville move the collision body.
6. **Baking.** Sample at 30 Hz with both endpoints. Keep adjacent quaternion signs consistent. Export linear translation and rotation tracks into one indexed, single-primitive skinned mesh with embedded textures. Each rig has 31 named clips, including directional locomotion, jumps, falling, landings, hits, downing, melee, throws, grips and three firearm families. Mesh variants can share identical motion data through Fieldwork.
7. **Validation.** `./build/grenville --check-assets assets` decodes the rigid library, then decodes every rig and creates its local motion cache. It uses the same clip names, upper-body and finger masks, and four limb bindings as gameplay. At the midpoint of each clip it checks scale, solves each limb back to its current contact within one millimetre and finishes a skin palette. This catches import mistakes. Real gameplay grips can still hit reach limits.

## Inspect the result

Run `./Play.sh --characters`. Use **A** and **D** to choose a model. Press **F12** and select **Animation** in the bottom bar or click the character. The arrows step through clips. Play, scrub, change the rate, turn the model and select a joint to see its axes. Orange bars show the upper-body mask. The solved preview layers finger grips on firearm clips. Use **Show base** to inspect the original baked motion. F12 returns to the viewer and Escape exits it.

Use `./Play.sh --preview 9` to check two moving teammates with actual weapon grips, and `./Play.sh --preview 26` for robot attachments. The normal F12 lighting editor stays available in the game. Fieldwork restricts its animation workspace to offline sessions.

## Could Fieldwork automate FBX import?

Yes. The repeatable part works in this checkout today. The pinned SDK already provides GLB decoding, animation layers, IK, skin rendering, picking and an F12 skeleton inspector. It has no direct FBX loader. The SDK describes its input in `docs/character-animation.md`.

A good first engine addition would be an **offline import command** shared by the editor and continuous integration.

- Have a project profile list source files, mesh selectors, unit and axis conventions, material paths, skeleton aliases, clips, root motion policy and target GLB names. Keep Grenville's inventory IDs, motion mapping and attachment choices in the game profile.
- Run a versioned conversion worker outside the engine process. A headless Blender worker is sufficient for the binary files here. Evaluate a general FBX decoder covering ASCII and binary before expanding the asset-specific fallback. Report missing texture references, unexpected bind differences and unsupported channels per file.
- Validate staged output with the engine's actual decoders. Add per-project checks for required sockets, clip names, scale, reach and loop boundaries. Cache by source and texture hashes, profile, converter version and SDK asset contract. Publish successful conversions and preserve the last good import on failure.
- Expose **Reimport** and the diagnostics in an offline F12 asset panel. Reuse the existing animation preview to review skeletons, contacts and scale before accepting an unfamiliar rig. Rebind model handles and masks together on reload.

An unfamiliar skeleton still needs an approved mapping and a visual review. Grip placement, gameplay timing, terrain foot planting and collision rules remain game decisions. No RoomDirectory or network protocol change is needed.
