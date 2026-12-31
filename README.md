# Gaz Not Included • Grenville

Internal Fieldwork playtest for macOS with Metal and Linux x86-64 with Vulkan. From the source checkout, run `zig build run` to open the menu or `zig build solo` to spawn as Support. In the extracted package, run `./grenville` or `./grenville --solo` from the Grenville folder. Keep the executable, shaders and assets together. The game uses the Fieldwork preference directory for local settings.

Run `./grenville -h` or `zig build run -- --help` to list launch options.

Grenville runs physics on a worker thread by default. Existing commands with `--threaded` still work. Use `--single-threaded` for diagnostics. Shared F12 sessions always use the worker.

## Player names

Choose **Play solo**, **Host a room** or **Join with code** to edit your name. Solo players can clear the field and keep the numbered survivor label. Playing hosts and guests must supply a name. In the join dialog, Tab switches between name and room code. A duplicate leaves the destination in place. Edit the name and try again.

Names contain 1–32 Unicode code points after surrounding spaces are removed. Use at least one letter, number or emoji. Backspace deletes a complete visible character. For example, 👩🏽‍🚀 uses four code points. Rooms compare names without regard to case or alternate encodings of an accent. Spelling, accents and emoji are preserved. Leave the room to change your name. The last accepted choice is saved in `player-name.txt` in the local preference directory. Skipping the solo field, backing out, a refused connection and playback leave that value alone.

Use `./grenville --solo --name '山田🔥'`, `./grenville --host --name 'André'` or `./grenville --join CODE --name 'Ольга'`. The same option works with `--connect`. Headless guests and scripted playing hosts must provide it. Dedicated servers have no playing host. Names go to the game host, participants and match recordings. Directory lookup and reports do not include names.

Fieldwork rasterizes Noto text and Twemoji color glyphs on demand from `assets/ui/names/names.fwn`. The base pack covers Latin, Greek, combining marks and Emoji 14 through Twemoji Mozilla 0.7.0. Build the Fieldwork SDK with `-Dcjk=true` to include the optional Chinese, Japanese and Korean pack; Grenville packages it with its notice when present. Rosters, teammate labels, results and loading screens use a stable `Player <id>` label when a name cannot be displayed faithfully. The editable draft shows replacement glyphs, and names retain their original UTF-8 spelling. FreeType, HarfBuzz, utf8proc and LZFSE are statically linked into Fieldwork. No system fonts or shared text libraries are required. The package includes font and library notices. All names display left to right.

## First run

The home menu appears before the characters load. You can open Settings or Play solo immediately. The ready room and wardrobe show each survivor as it becomes available. If you select **Start run** early, the game waits for the remaining characters and starts automatically. Leave the room to cancel.

Pick **Play solo**, enter an optional name and choose a survivor and class. Start with one wave for a short run. Support carries the M1911, Assault starts with an axe, and Engineer has a shotgun and lights. Debug gear in the lobby places an equipment selection inside the hall and allows free purchases with B. Choose **AI crew** to add up to nine computer teammates. The debug host can use Escape to hold the timer, start a wave, grant cores, heal the team or enable invincibility.

Face north at spawn. After five seconds, reset the breaker beside the far door and restart the generator in the shed beyond that door for two shared cores. Look at each control from close range and press E. Press E at the red button by the purple dispenser or hit it to start a wave early. Survive the wave, collect cores from defeated robots and throw them into the purple intake. Press E at the counter to purchase gear and team upgrades. Solo and co-op both open the match replay before results. Press **Esc** to see the scores and return to the lobby.

Open **Settings → Controls and key bindings** to change keyboard and mouse controls. Choose **Movement** or **Gear / solo**, select a primary or alternate slot, then press the new key or mouse button. Delete clears a slot. Esc cancels capture. Clear a conflicting slot before assigning its key elsewhere. **Apply** saves both pages for solo and multiplayer. **Defaults** resets the draft. Menu navigation, the inventory wheel, editor shortcuts and spectator camera controls stay fixed.

| Default input | Action |
| --- | --- |
| WASD, Shift, Space | Move, sprint, jump |
| Left mouse | Fire, throw, eat an apple, punch, or release a charged axe strike |
| Right mouse, middle mouse | Aim, quick melee |
| R, wheel or number keys | Reload, switch inventory slot |
| E | Use, pick up, revive, board or leave ATV |
| Hold E | Grab or drag furniture |
| G | Drop the equipped gun or axe at your feet. Aim at it and press E to pick it up. |
| Hold Q for 0.4 s and release | Toss one item or throw a held prop |
| Tap Q while aiming at the ATV | Shove it from the ground. The item stays in your hand. |
| WASD and Space on ATV | Drive, steer and brake |
| Escape | Local menu. The simulation keeps running. |
| F5, F6 | Save or load the solo game |
| F11 | Cycle frame/network diagnostics, wireframe and normal view |
| F12 | Open the editor for lighting, sound and map tools, or return to play |

The compact F11 panel sits in the top-right corner. Offline it serializes a full authority update for one peer using the local player’s inventory: round/player state, loading data, enemies, props, loot, fields, projectiles, and the tracks/fall messages due on the current update. Scene pages use no delta baseline. Estimated KB/s per peer multiplies the encoded update by the actual send rate (`FW_TICK_RATE / SEND_INTERVAL`, currently 20 Hz), then divides by 1000. Counts include Fieldwork message framing; transport overhead and future input or one-shot events are measured only during a live connection.

## Solo rewind and timeline

Use `./grenville --solo --rewind` to enable rewind for a solo run. Live rooms never enable rewind.

- Hold **Backspace** to go back. Hold **Tab** at the same time to move forward through retained ticks. Release Backspace to continue from that moment and discard the later ticks.
- Open **F12**, then press **Tab** to enter the timeline. Drag the ruler, scroll to zoom, use **Left** and **Right** to step, or press **Space** or **K** to play and pause. At the newest tick, stepping forward advances the simulation. **Tab** returns to inspection. **F12** resumes at the selected tick. Moving a physical body also discards later ticks.
- Rewind and F12 end the current manual recording. Automatic history starts a new segment when play resumes. Rewind uses 40 MiB in addition to the 128 MiB shared between visual recording and private history. Busy scenes can retain fewer ticks.

## Shared F12 playtests

Start a dedicated server with editing enabled, then join using the code it prints.

```sh
./grenville --dedicated --editor
# On each player's machine, including the server machine
./grenville --join CODE
```

The first player to join controls **F12** and saving. Join first if you want that role, then share the code with people you trust. The dedicated server runs the game, keeps the draft and writes its own `grenville.glb` when the controller saves. In a development build the path can point into the source checkout. Use a disposable copy for experiments.

Press **F12** to pause everyone and open the editor. Everyone can choose Map or Live independently. Map edits are shared. Live inspection is read-only. The controller can save with **Ctrl+S** or press **F12** again and choose **R** to resume the current game, **P** to play the unsaved draft, **S** to save and play, or **Esc** to keep editing. Playing the draft starts a new round. Shared playtests disable match recording, rewind and personal lighting overrides. Use plain `--dedicated` for a regular game with recordings.

Open the Golden Eye, breaker, generator or wave button graph to see who is working on each node. Blue **Viewing** and amber **Editing** show current activity. Mint **Updated**, **Undone** or **Redone** shows who last changed a node and the server revision. Hover or select a node for details, including when the label collapses to a dot. These indicators never reserve a node. Draft values stay private until submitted, and activity stays out of the saved lodge.

If the controller quits, control passes to the earliest remaining connected player. A lost connection reserves the role during the 60-second reconnect window. If nobody remains, the next player takes control. Bots never get control. The draft stays on the server until it shuts down. A departure during confirmation or preparation returns everyone to editing so the new controller can review the draft.

Room editing works with matching collaboration-enabled builds, including ReleaseFast, and with direct `--connect` clients. Only the dedicated server passes `--editor`.

### Separate editor credentials

Use matching Debug builds of Grenville and Fieldwork. In a live game the SDK enables the F12 key in Debug builds. Run the **game** on each machine. A standalone editor can join as an extra author but has no running match to resume.

For a local two-player check, build the SDK and tools, then set up a temporary map and a separate identity for each player. Run these commands from the Grenville checkout with the current Fieldwork checkout alongside it.

```sh
(cd ../Fieldwork && zig build -j4 -Dsample=false -Doptimize=Debug fieldwork shared-f12)
zig build -j4 -Dfieldwork=../Fieldwork -Doptimize=Debug
team="$(mktemp -d)"
cp maps/grenville.glb "$team/lodge.glb"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 \
  -pkeyopt ec_param_enc:named_curve -nodes -days 1 -subj /CN=localhost \
  -addext 'subjectAltName=DNS:localhost,IP:127.0.0.1' \
  -keyout "$team/key.pem" -out "$team/cert.pem"
../Fieldwork/zig-out/tools/bin/fieldwork-f12 init "$team" "$team/lodge.glb" 45240 \
  "$team/cert.pem" "$team/key.pem" host:host player:guest
bin="$PWD/zig-out/bin/grenville"
FW_F12_SERVER="$team/server.f12" "$bin" --dedicated --loopback \
  --port 45241 --cert "$team/cert.pem" --key "$team/key.pem" &
server=$!
```

When the server reports **Grenville loaded**, run the clients in the same shell.

```sh
FW_SHARED_F12="$team/host.f12" "$bin" --connect 127.0.0.1 --port 45241 --ca "$team/cert.pem" &
FW_SHARED_F12="$team/guest.f12" "$bin" --connect 127.0.0.1 --port 45241 --ca "$team/cert.pem" &
```

1. Wait for both players to join. The host presses **F12** in the room or during a match. Both players can navigate and edit independently.
2. Move a dining set or a hall light. The changes appear in both players’ Map views. Live still shows the paused game. Press **F12** again on the host, then choose **R** to resume the paused game, **P** to play the draft without saving, **S** to save the server copy and play, or **Esc** to keep editing.
3. A successful play starts a fresh round with the connected players. Returning to F12 brings back the draft. If Grenville rejects the layout, correct it or undo the edit and try again. Playtest sessions keep recording, rewind and personal lighting overrides off so that every participant uses the same authored revision.
4. Close the clients, then run `kill "$server"` in that shell when you are done. Unsaved changes live only on the server.

For LAN play, use a certificate covering the server address, pass the server address to the editor tool with `--bind` and `--host`, and set `--name` to the certificate name. Omit `--loopback` from the game server. Give each client its own participant file and the public CA certificate. Update line two of that file to the client-local CA path. Use the LAN address for `--connect` and the local CA path for `--ca`. Keep the server configuration and private key on the host.

Use a Debug Fieldwork SDK for this test. Release builds disable F12 in live multiplayer sessions. Run `FW_TEST_OFFSCREEN=1 zig build -j4 -Dfieldwork=../Fieldwork -Doptimize=Debug test-shared` after building the tools to check the ready vote, stationary camera during a local and remote reload, cancellation, invalid placement recovery, unsaved restarts and a save on a disposable copy. The test uses two offscreen game clients and one headless server.

## Edit the starting map or inspect a run

In a source checkout, press **F12** during solo play. Choose **Map** or **Live** at the top, or press **Tab**. Each view has its own camera.

* **Map** shows the starting lodge. Move a chair, edit a lamp or change an interaction. The golden eye is present even if someone collected it during the match.
* **Live** shows the paused game. A chair pushed outdoors stays there. Inspect it or move it for this run. With rewind enabled, the timeline belongs to Live.

Use **Ctrl+Z** to undo, **Ctrl+Y** to redo and **Ctrl+S** to save the map without replacing the current run. On macOS, use **Cmd** in place of **Ctrl** for these shortcuts. Press **F12** to continue the same run.

Choose **Restart draft** or press **Ctrl+Enter** (**Cmd+Return** on macOS) to try the new layout. **R** restarts using the in-memory map, **S** saves and restarts, and **Esc** cancels. A restart replaces the current round. Unsaved edits remain in F12. Packaged games use personal marker layers when no editable GLB is available.

## Tune the lodge lighting

Outside shared playtests, start a solo game and press **F12**. Solo play pauses while you edit. In ordinary multiplayer the room stays live and other players keep their own lighting. Hold the right mouse button to look around, use WASD to fly, and use Q to descend. Space raises the camera when the timeline is hidden and toggles playback when it is visible.

1. Open **Lighting → Room** in the right dock. Drag **Powered** or **Blackout** to adjust the ambient brightness. The preview switches to the state you edit. **Game** follows the match, and **On** and **Off** let you compare the two states without changing electricity or spending cores.
2. Tune **Moonlight** and **Fog density** for both states. The fog color sliders apply to the state shown in the preview. Scroll over a slider for fine adjustments.
3. Under **Lamps**, select one of the 18 sources from the list, click its dot in the scene, or use the arrows. Click its name in the right dock to focus the camera. Edit intensity, radius, position and color. Position moves the light source. The brackets and fixtures stay in place.
4. Open **Power** to choose **Grid** or **Always on** for the selected lamp. Toggle **Shadows** and **Grid flicker** independently. **Pulse** controls the amplitude of the brightness cycle. **Sway** moves the source along its local X axis. Rates use radians per second and phase uses radians. The Power page previews pulse and sway while the solo match stays paused.
5. Choose **Save locally** or press **Ctrl+S** to keep a personal copy. The toolbar **Save** also saves lighting locally. Press **F12** to return to play. The grid preview ends on exit. **Revert** returns to the active save. **Map defaults** previews the map's lighting. **Load local** brings back a personal copy when one exists.

### Ship the lighting with the map

1. Run `zig build solo` in the source checkout and press **F12 → Lighting**. To publish an earlier personal save, click **Load local** first. Review both grid states.
2. Click **Save map defaults**. This updates [maps/grenville.glb](maps/grenville.glb) with both ambient brightness levels and fog colors, moonlight, fog density, and the settings for all 18 lamps. The preview power switch stays temporary. Grenville reopens the latest GLB, preserves unrelated edits, validates the result and replaces the file atomically. If another editor changed the lighting, restart before publishing.
3. Run `zig build package`. This validates the map file and includes it in the host archive under `dist/`. Lighting edits alone require no recompilation. The packaged game has personal saves only.

Personal saves follow the lighting. Moving furniture, editing walls or reordering nodes keeps a compatible override active. Changing a lamp transform, circuit, animation, shadows or environment settings starts players on the new defaults. **Load local** can still import a previous save, including saves from before the GLB migration.

On macOS the source build and package share `~/Library/Application Support/Grenville/GazNotIncluded/lighting.txt`. On Linux they share `$XDG_DATA_HOME/Grenville/GazNotIncluded/lighting.txt`, normally `~/.local/share/Grenville/GazNotIncluded/lighting.txt`. An unsaved draft stays available in F12 until you quit. The **Inspector** tab provides Fieldwork's separate marker tools. A light created through **+ Entity** stays in the local marker layer and only appears in the editor.

### Edit lodge interactions in F12

Run `zig build solo` from a source checkout. Open **F12 → Map**, then filter the hierarchy with `action=Start wave`. Select the button to edit its prompt, reach, aim tolerance and triggers. Both **Input → Use / grab → Press** and **Hit** start the same graph. Turn off **Hit** to require Use. Additional slots must use the same action as the control. Find all hit targets with `trigger=hit`.

Choose **Restart draft** to play the changes. The live match keeps its original settings. Lodge controls accept up to eight interactions each. Input uses the rebindable Use control. Open supplies requires a host-confirmed Use. The game attaches pickup, revive and the two ATV seats at runtime.

#### Edit the Golden Eye reward

Use the matching Fieldwork SDK (module ABI 84) and the updated [lodge map](maps/grenville.glb). In **F12 → Map**, select **IMN1 golden eye** and press **G** to see **Event 1**. Its [game actions](src/graphs.c) run in order on the host.

Hover a card to read its effect below the graph. **Compact** keeps the same icons and colors.

| Symbol | Card | What to edit |
| --- | --- | --- |
| Cyan bolt | On interaction | In World, select **Capture the eye**. Keep **Once** on. Use, hit, contact and proximity can trigger collection by a living player. Timers have no player. |
| Gold package | Spawn Item | Choose the item and launch velocity in `grenville.reward`. The default drops one unowned Gold Desert Eagle at the Eye with a velocity of (0, 0.65, 0) m/s. |
| Green shield | Mark Captured | Keep this after the drop. The shared capture flag hides the model and accent lights and prevents further collection. |
| Purple speaker | Play Cue | Pick a sound in `grenville.cue` for the particle burst, or remove the last action and clear the preceding **next** link to omit the cue. |

Keep failure outputs empty. A full loot pool leaves the Eye available to retry. Save and restart to try the new reward. The current map needs all four event graphs. Use the matching map when updating from an earlier build.

#### Duplicate a collectible

In World, select **IMN1 golden eye** and click **Duplicate**. Move the copy into open space and give it a distinct name. Clipboard paste also works. Change **model** under `grenville.control` to display the Eye, Gold Desert Eagle, M1911 or M4. Press **G** on the copy to change its own reward and cue. Keep **Entity** scope and **Once** enabled. Save and restart.

The original has a built-in plinth. Copies get their own stand, collider, interaction and lights. Collecting one hides only that prize for everyone. The lodge supports five collectibles in total. Power and waves use three of Fieldwork’s eight routes. Capture bits follow ascending collectible route numbers, independent of scene order.

#### Edit shared controls

Select a control in **F12 → Map** and press **G**. Keep **Global** scope on these three entries.

| Event | Channel | Behavior |
| --- | --- | --- |
| 2 · Circuit breaker | 1 | Check for an outage, enable the generator and play the breaker cue. |
| 3 · Generator | 1 | Check the breaker, restore the grid and lights, add shared cores and play the generator cue. Edit `grenville.award.amount` on **Add Cores** to change the default two cores. |
| 4 · Wave button | 2 | Use or hit the button during preparation or a break to start one wave and play the switch cue. |

**Match progress** owns both channels for one round. One player can reset the breaker and another can start the generator. Each graph shows its own last successful path and player. Conditions read the current power stage or wave phase for both the prompt and activation.

Keep the condition before the required effect. **Add Cores** is optional and can appear once after **Restore Power**. **Play Cue** is optional after an effect. Removing either node removes that reward or sound. The timed outage and automatic wave countdown run independently of the controls.

### Map contents

In **F12**, click a model linked to a map marker to select that marker in the inspector. If the inspector shows interactions, choose **Entity** to edit the transform. In solo from a source checkout, clicking the model opens **Edit GLB** automatically. Save or undo local edits first. Use **X-ray** to select a marker behind the model or **Live** to inspect the running object.

In a source checkout, open **F12 → Map → Markers**. Search for a name such as `Pine tree 01`, `Camp crate 01` or `Hall north light`. Use **Tags** to filter by **Tree**, **Bush**, **Crate**, **Lighting**, **Geometry** or **Collider**. The live hierarchy also shows individual names for movable props such as `Chair 01`.

Select a marker to change its name or transform in the inspector. Under **Components**, use the Grenville component’s `body` setting to choose `none` (visual only), `sensor` (passable) or `solid` (blocks movement and navigation). Trees and camp crates start solid. Bushes, lanterns and light sources start as sensors. Many walls and floors share a separate collider across several visual pieces. Move that collider too when changing the layout. Choose **Restart draft** to play the changes.

The lodge uses Fieldwork’s versioned `extras.fieldwork` records and the [Grenville catalog](src/lodge.c). Each group has an identity transform and a `grenville.group` role. The role determines how the game reads its children. Display names can change. Preserve the authored UUID when moving or renaming an object and give each duplicate a new UUID. Coordinates use metres with Y up.

| Group role | Components and authoring rules |
| --- | --- |
| Geometry | `grenville.surface` gives a `fieldwork.box` its layout mask, body, tile, tint and optional lamp UUID or breaker indicator. |
| Colliders | `grenville.collider` selects layouts for a standalone solid `fieldwork.box`. Set `control` on exactly one solid per role in each layout for hit and contact triggers. |
| Props | `grenville.scenery` selects a reusable part in `assets/grenville.glb`. The body follows the visual box unless `body_size` specifies a smaller or larger box in metres. Use `body_offset` to shift its center in world axes. Each of the 44 movable objects has the `grenville.furniture` component and tag, a unique slot and a kind. |
| SpawnPoints | `grenville.spawn` identifies the ten player starts by slot. |
| Lighting | `fieldwork.light` supplies the light settings. The **Lighting** panel controls the 18 `grenville.lamp` lights. Use the GLB inspector for the two porch searchlights, hearth and campfire lights, and two beacons. Keep one `grenville.fixture` per role. Lamp housings and glass have their own transforms. |
| Environment | `fieldwork.environment` supplies fog color. `grenville.sky` identifies the powered or blackout mode and its ambient multiplier. `grenville.moon` and `grenville.fog` supply moonlight and density. |
| Controls | `grenville.control` sets the interaction point for each role, one each for `button`, `store`, `breaker` and `generator`, plus one to five `eye` markers. Attach `fieldwork.interaction` entries here. The gold eye and its two lights follow the `eye` marker. Keep its scale uniform. Move the original pedestal and collider separately. |

The lodge binds its 18 lamps and one sky entity to the `grenville.grid` tag when the level loads. At five seconds the mains fail. Resetting the breaker brings the generator control online. Starting the generator restores power. Only a change in supply switches the group between `powered` and `blackout`. Lamps on the always-on circuit stay lit. F12 previews and personal lighting saves affect your view only.

The `layouts` bits 1, 2 and 4 select teams of 1–3, 4–6 and 7–10 respectively. Use 7 for all layouts. Keep starts, controls and movable prop centers within ±44 m on X and Z and 0–15 m on Y. Each movable prop dimension must be between 0.05 and 10 m.

Run `zig-out/bin/grenville --check-lighting maps/grenville.glb` to validate the scene and lighting before packaging.

### Snow and tracks

In F12, search for `component=fieldwork.surface` and select **Snowfield 01**. Change its `preset` to `snow`, `mud`, `sand` or `none`. F12 previews the draft with existing contacts. The map explicitly sets thickness and recovery. These survive a preset switch. Type `Preset` or `-1` to inherit either value, or tune wetness, grain, ripples, softness and pressure individually. Save the map and restart the round to apply changes to gameplay.

The shipped 96 m square uses `half_opening = 20 0 17` to keep the hall and porch clear. For a separate patch, disable the original and choose **Surfaces → Surface layer**. Place it on top of an axis-aligned solid box that contains the whole patch. The lodge supports one active receiver per layout. For older custom maps, move the old `grenville.surface` cover, thickness and recovery settings to a `fieldwork.surface` component on the same box, with `preset` replacing `cover`. Set its dimensions and cutout to match the deck.

- `thickness` is in metres, up to 0.35. The default 0.08 leaves movement unchanged. Above 0.10, grounded survivors lift their feet higher and slow down, and the ATV loses power. Collision stays on the firm ground.
- `recovery` is in seconds, up to 600. The default is 90. Zero keeps impressions until the oldest contacts leave the 8,129-entry ring.
- Survivors and grounded robots leave different prints. Landings press both boots into the surface, fast strides scuff the powder, and four suspension contacts cut tire tracks. Sliding bodies and ground impacts displace the same material. Each planted boot kicks up flakes and a small puff. Its toe scuff adds no second burst. Reversing tires and sliding bodies kick material back along their tracks. Impacts produce larger bursts. Snow puffs, wet clods and sand clouds use the same marks in live play and match review.
- The host sends recent marks and refreshes older ranges for reconnects. Current public matches append up to 8,129 contacts to the generated world. Only the surface journal is shared for tracks. Wheel interpolation and collision queries stay local. Playback requires the current release, schema and a compatible map.

See [ground.c](src/ground.c) for game-specific contact rules and brush slots. The Fieldwork SDK owns presets, placement, trail sampling, the journal, displacement, shadows and texture cache. After a seek or a sudden change of view, fresh nearby contacts appear first and older detail fills in over several frames. Movement uses the current simulation throughout.

## Weapons, supplies and transport

Dropping a weapon on foot leaves its loaded rounds and reserves intact. Anyone with a free slot who doesn't already carry that weapon can take it. The host awards it to the first successful pickup.

Bullets chip fixed surfaces, frag grenades leave blast marks, smoke canisters leave dust and Molotovs leave a glowing scorch. These marks fade over time. They are cosmetic effects, so a late joiner can see an active fire without seeing its original scorch.

Each firearm has its own draw speed, inertia, recoil, sight transition and zoom. Try a quick turn with the 9mm, then the M249. The heavier gun trails the turn and takes longer to settle when you stop. The hunting rifle and M107 use higher magnification with slower mouse movement.

The support hand opens before reaching for a magazine, closes around it and returns to the fore-end. Reloading an empty magazine-fed gun adds a slide or bolt pull. On a partial reload the hand returns directly to its grip. Shotguns stay raised between shell insertions and can fire between them. The small bars below the ammo counter show each pocket or the shotgun shell supply. A white cross confirms a hit and a red one confirms a kill on the host.

When aiming, put the **top of the front blade** on the target. It lines up with the rear notch or the centre of the rear ring. Firing during the raise completes the transition. Recoil moves the gun straight back along that line. Aimed bullets have no random spread. Each aimed shotgun blast places one pellet on the sight line and spreads the others evenly around it. Hip fire keeps each weapon's usual spread. Nearby cover still blocks shots, and bullets take time to reach moving targets.

An M1911 starts with 35 rounds. Support has an additional empty reserve pocket. A two-core refill fills spare magazines and shell supplies for all carried weapons. You still need to reload. Throw a core toward the front of the dispenser. A visible throw within 1.55 metres is drawn into the intake. The host credits it once, and everyone sees the team total. Hover over unavailable items to see why a purchase would fail. If a teammate spends the balance first, check the new price and retry.

| Shared upgrade | Cores | Benefit for the rest of the run |
| --- | ---: | --- |
| Premium Gas | 8 | 30% more powered speed and acceleration, plus 30% more ballistic rise at the same takeoff speed |
| Field Refill | 10 | Adds one magazine or tube of reserve ammunition to each carried gun after each wave |
| Wave Healing | 12 | Heals 20% of maximum health after each wave |

Wave rewards apply once to living, connected players. The last wave counts. The prices follow the design defaults. A new run resets all three upgrades and the shared balance.

Hold E on the same piece of furniture for 0.18 seconds. Aim to swing it, release E to let it go, or keep E held and release a charged Q to throw. Chairs and logs have an 8 m/s throw limit. Other liftable furniture has a 6 m/s limit. Heavy pieces drag horizontally.

Aim at the front or rear seat to board. The driver steers, and the rear passenger can fire. Slow down below 3 m/s on level ground to dismount. The host samples the ground at four wheels and checks the leading edge of the chassis against obstacles. At 2.5, 5 and 8 m/s of closing speed, ramming deals 1, 2 and 3 damage respectively. Another hit requires separation and a 0.75-second cooldown. Only a living driver earns credit. A downed rider lands beside the ATV when space permits. If every nearby landing spot is blocked, look for them in the main hall.

## Co-op

Use **Host a room**, enter a name, then share the code shown in the ready room. Guests choose **Join with code**, enter a name and the code and select **Ready**. The host starts when everyone is ready. All players must run the same build. The existing Fieldwork RoomDirectory and transport handle discovery, NAT traversal and relay. Internet rooms depend on the configured directory being reachable. The game does not start a directory or change the service. The host plays and owns the simulation. There is no host migration.

Run `./grenville --dedicated` to host without a window or a local player. Once the directory lists the room, the terminal prints its code and a `./grenville --join CODE` command to share with friends. Direct servers using `--cert` and `--key` skip the directory and use `--connect HOST` instead.

The server reserves the control seat, leaving nine spots for players. In both ordinary and shared F12 rooms, a run starts when at least one human is connected and everyone has selected **Ready**. Players can cancel before the last vote. At results, everyone selects **Return to lobby** for another run. An empty server waits in the lobby. Scripted co-op tests and playtests still control a playing host.

For an existing direct server certificate setup, run `zig build run -- --host --cert /path/cert.pem --key /path/key.pem --port 42000`. On each guest run `zig build run -- --connect HOST --ca /path/ca.pem --port 42000` with a hostname or address covered by that certificate. Keep the host key private.

To test relay routing, run `zig build run -- --join CODE --relay --net-stats` with the host’s actual code. The console reports the path Fieldwork established for each peer. Leave out `--relay` for normal room-code routing. Everyone needs the updated game because the network protocol changed.

### Loading a round

After the ready vote or a shared F12 restart, the loading screen names the players still preparing the lodge. The preparation minute, physics and match recording begin once every participating human has confirmed the same run and map. Bots, spectators, disconnected reservations and the dedicated control seat never hold up the start.

New joins pause during loading. If a participant disconnects, reports a different map or fails to load within 30 seconds of simulation time, everyone returns to the ready room. The message identifies the affected player. Resolve any map mismatch and vote again. Each attempt has a fresh run number, so an old reply cannot start the next run.

### Late arrivals and reconnection

A room accepts up to ten survivors including the host, reserved seats and any debug crew. Join during preparation or intermission to start alive. Join during a wave to appear downed in the hall, where a teammate can revive you with E. New arrivals use Support and receive the starting loadout. The original roster fixes the entrances and wave size until the next run.

Leave the client open through a network interruption. Fieldwork retries automatically and the host reserves the seat for 60 seconds by default. A successful resume keeps the player's class, gear, loaded ammunition, spare magazines and score. The same arrival rules apply. Closing the session or letting the reservation expire ends that identity. Fresh joins stop at results.

### Guest controls and network diagnostics

Guests see movement, aiming, recoil and muzzle flashes locally. The host determines impacts, health, inventory, purchases and revives. The guest replays unacknowledged movement for up to 300 ms and blends small corrections. The movement estimate clips against the fixed lodge. Moving furniture, ramps and vehicle contacts can still cause corrections when the host resolves them.

The game sends a sequenced movement sample each tick. Reliable requests carry individual actions, including trigger presses, item use, purchases and lobby changes. The host checks each request against the current run and phase before applying it. A delayed vote to leave results cannot mark a player ready for the next run. It stops applying a guest’s held controls after 15 ticks without fresh input.

Every three ticks the host publishes a complete player and robot update for each guest, with that guest’s inventory. Separate updates carry furniture, dropped items and active smoke or fire. Each group refreshes on change and at least every 15 ticks during play. Guests discard out-of-order updates and clear predictions on run changes. Remote reloads convey the visible magazine and shell animation cues while ammunition counts remain private. The largest uncompressed snapshot uses 1,013 of 1,024 bytes. Run the full-roster check in `zig build test` after changing the wire format.

#### Preventing guest jitter

- A resting capsule can settle below its nominal height or slightly inside a wall. Predict only the requested displacement from the confirmed pose. Forcing it back to an ideal contact on each tick makes the camera bounce as the host corrects it.
- During a stall, replay at most the first 18 pending inputs. Sliding that window forward can apply a later turn or stop at the wrong position. If input history wraps, resume from the next complete host pose.
- Keep received timers intact. Advance Fieldwork animation clocks at the fixed tick rate and sample them with the render fraction. The hands, weapon and progress bar share one reload phase. The same rule keeps a robot’s windup aligned with the warning bar. The display can lead the last confirmation by up to 100 ms. Only the host completes an action.
- Keep player identities, inventory, damage and purchases discrete. Reset presentation history on a new occupant, respawn, seat transition, reconnect or map change. Sample the vehicle and its passengers together. Keep the local look direction responsive.

`zig build test` covers stationary contact, input history wrap, all thirteen firearms, eye capture and pickup, irregular update timing, seat changes, reused player slots and robot windups. Use `test-shared` for two offscreen views of the same reload and `test-network -- 9 --impaired --threaded` for packet loss and reordering.

Use `--net-stats` to log round-trip time, jitter, bytes transferred and sampled queue depth. On a guest, `ack` is the mean delay from sending movement to receiving a host acknowledgment. `age` and `maxGap` measure ticks since the last update and the longest gap between updates. `maxCorrection` measures blended position corrections in metres. `snaps` counts larger position adjustments, including test teleports.

### Robot attacks and cover

The host uses Fieldwork navigation for walkers and heavies. Each step checks the full body against the lodge and current furniture. Closing a passage can redirect a robot to another door. Blocking all entrances gives robots a reason to push furniture aside. Moving furniture and ramps use conservative bounding boxes, so some tight gaps may look passable.

- Contact robots sprint when they see a survivor. A window gives them sight but blocks their feet.
- A laser tracks one survivor for 0.3 seconds. Get behind cover or break its sight with smoke before it fires.
- Stop a kamikaze before its 0.65-second fuse expires or move outside three metres. Solid cover shields the blast. Smoke alone cannot stop an armed fuse.
- The heavy commits to a direction for its 0.8-second windup. Sidestep the 120-degree swing or get more than 2.2 metres away.
- Drones can use open windows. They track for 0.55 seconds, fire nine pellets, recoil up to 12.5 metres over a quarter second, then regain control during recovery.

The laser uses a centre ray and eight parallel rays around its edge. A door frame can catch the outside of the beam even when the centre looks clear. The robot seeks a better firing angle in that case.

The chevron points toward the most imminent attack. Its bar fills as the robot charges. For a heavy or a kamikaze it warns about the danger area, even when intervening cover will absorb the hit. All damage, cover tests and robot movement run on the host.

### Five-wave playtest

Run `zig build playtest` for the automated solo trial. Use `python3 -B tests/coop.py 1 --playtest --threaded` from a built checkout for a real-time local host and guest. The solo simulation processes every 60 Hz tick without waiting for wall time. Both paths preserve the full preparation minute and all four one-minute intermissions. Neither enables debug gear, tops up inventory, grants money, moves actors by script or clears enemies directly.

The Support host walks to the breaker and generator, attempts a core pickup and deposit between waves, and buys ammunition at the dispenser when reserves get low. Each defender aims at visible heads with the starting pistol. The report includes health, ammo, balance, deposits, purchases, time and team results. The driver has precise aim and knows the map. Use human runs to judge difficulty and discoverability.

In a solo five-wave trial the Support player needed 37 shots for 30 kills. The starting 35 rounds would have run out. The player deposited three cores and bought one refill. In a two-player direct trial the team used 65 shots for 40 kills and deposited four cores. This supports keeping the two-core refill for now. Both runs collected too few cores to judge the late upgrades. A team that prioritizes salvage should test the upgrade prices next.

## Recording, recovery and match review

Release 17 retains only custom visual effects in the generated world; event sound IDs and particle-only sparks are no longer stored there. Live play and review use one camera-motion record per player, including the host camera. Only current public recordings are supported. Each roster keeps the full UTF-8 player name, and Fieldwork owns recorded sounds, particles and decals. The private checkpoint tags are `grenville-solo-v20` and `grenville-host-v17`. Previous files remain untouched and require their matching executable. All peers need protocol `0x474e4914` and the matching Fieldwork SDK.

Every solo and co-op run records automatically from preparation through victory, defeat or **End run**. Results show each survivor's enemies killed, hits, shots and accuracy. Accuracy is the percentage of shots that hit an enemy. Each shotgun shell counts once, even when several pellets hit. Select **View replay** to open the Fieldwork timeline paused in first person. You can follow any player, including AI teammates, or fly around the lodge. In co-op, only the host records. Each guest streams the replay with independent camera and playback controls.

| Control | Action |
| --- | --- |
| Tab | Cycle through the players present at this point in the match |
| C | Switch between first person, free flight and orbit |
| WASD, E, Q | Fly horizontally, up or down, even while paused |
| Hold right mouse, scroll | Look around or orbit, adjust orbit distance |
| Space | Play, pause or restart from the last frame |
| Left, Right | Step one tick backward or forward |
| Up, Down | Change speed |
| Drag the timeline | Seek to another moment |
| Results or Esc | Pause and return to your results. View replay resumes at that point. |

New matches record silent tracers, laser beams, impact sparks, bullet holes, explosion light and smoke, scorch marks, core deposits and interaction sparks. Robot charge, hit and recovery animations follow the recorded attack timers. Snow, fires, embers, chimney smoke and drifting particles follow the scene clock. In first person you also see weapon motion, hit and kill markers, incoming damage and attack warnings. Pause freezes the effects. Fieldwork records particles and decals, including on dedicated servers. It stores one schedule for snow, flurries, chimney smoke and the three permanent fires. Impacts, grenade smoke, temporary fires and power-dependent dust retain their recorded bursts. When an exact frame loads after a seek, the viewer restores all active bursts and marks with their recorded ages.

Grenville records gameplay sounds with Fieldwork’s FX catalog. Shots, reloads, footsteps and impacts follow the recorded action and the replay camera. The ATV, power and fires follow the recorded scene. Pausing stops the scene audio. Jumping, stepping or dragging previews a nearby one-shot once, with loops and speech off. Guests can hear a recorded sound while dragging through footage that has yet to load. The compact timeline samples very busy matches and leaves out spatial detail until the full frame arrives.

Each player can switch between results and replay independently. When the host returns to the lobby the review ends for everyone. A guest leaving during play does not end the run. A headless host serves the same review without a local viewer. If the room fails during play, the graphical host tries to open that run offline. Closing the game normally finalizes the captured portion for later playback. A crash, forced shutdown or storage failure can leave no playable file.

**Who can see what** — Participants reviewing a completed match can inspect the entire recorded simulation, including **everyone’s inventory, enemy targets and actions outside the original camera**. During play the host still sends each guest only their permitted updates. Raw input, peer routes, device settings, menus, crash reports and private input recordings stay local. Finishing a round does not publish the file.

Solo and hosted recordings each have a 512 MiB disk budget. The writer stores a full generated record once per second and compresses the changes between ticks with LZFSE. A committed rewind cuts the discarded future from the retained match. Quickloading seals the old segment and resumes from the restored world. If space runs out Fieldwork can retain a shorter continuous interval. Check the first available tick before assuming a recording starts at the beginning.

### Private history

Solo and host sessions keep rolling history by default. Fieldwork requests five minutes with checkpoints every 30 seconds and keeps five recent crash reports per base. By default, capture uses up to 128 MiB including pending exports and match storage buffers. F12, world replacement and a new session can start separate segments. In the solo development console, use `replay record`, `replay stop`, `replay save 30`, `replay play` or `replay crash safe`.

On macOS the profile is in `~/Library/Application Support/Grenville/GazNotIncluded/`. On Linux it is in `${XDG_DATA_HOME:-$HOME/.local/share}/Grenville/GazNotIncluded/`.

| File | Contents |
| --- | --- |
| `quicksave-v20.bin` | F5 and F6 solo save slot |
| `solo-v20.replay`, `host-v17.replay` | Last completed manual recordings |
| `<base>.clip.replay` | Last completed clip for that profile |
| `<base>.crash.*.replay` | Local crash reports |
| `solo-v20-*.fwm`, `host-v17-*.fwm` | Generated world records, camera index and event markers including the final result for a completed match |
| `grenville-controls.txt` | Keyboard and mouse bindings |

Use only trusted private recordings with their original executable and map. The current paths leave previous saves and private recordings untouched. An F12 map publication changes the map fingerprint. Public review requires the current game release and generated schema, plus a compatible lodge.

### Command line

Use `--review latest` to reopen the newest compatible host recording, or pass a path to a specific match. No flags are needed to record a solo or hosted run. Add `--record` for a private manual file. Use `--no-history` to skip private history while still recording the visual match. Use `--history-base /existing/folder/name` for a dedicated profile and repeat it for playback. Concurrent default hosts use separate prefixes when the first is busy. For private direct tests, `--loopback` restricts the certificate-based host to 127.0.0.1.

```sh
./grenville --host-replay manual
./grenville --host-replay clip
./grenville --host-crash
./grenville --headless --host-replay /path/to/host-v17.replay
./grenville --review latest
./grenville --review /path/to/solo-v20-000.fwm
./grenville --review /path/to/host-v17-000.fwm
```

Offline verification uses no credentials, room directory or network connection. A private host playback runs the authoritative simulation and verifies each interval. Match review uses a separate read-only scene assembled from sampled poses. It omits private inventories, credentials, commands and network metadata.

The host resolves Use with the aim in the ordered command. A guest opens supplies only after receiving the host's reply for this run. Push and throw share a binding. If the ATV moves out of reach before the host receives a shove, that press is cancelled. Throwing requires a fresh press.

Co-op still sends each guest a tailored snapshot every three ticks. All peers need protocol `0x474e4914`. Fieldwork assigns session player IDs and reliably shares the roster. Match cameras follow recorded player IDs and favorite stars identify the reviewer even while watching another player. Furniture, loot, areas and in-flight rounds travel on separate pages. A reconnect retains the original seat while a new occupant gets a fresh generation. Local quickload and playback stay disabled in a live room.

## Gold reflections

The 1.5 m gold eye turns once every eight seconds above the northwest plinth. Its rotation follows the simulation clock, including pauses and replay seeks. Capturing it drops the Desert Eagle and leaves a downlight at the plinth. The weapon gets its highlights from the scene wherever you take it. The roof reduces daylight and sky reflections in the cabin, while the lamps still glint on the slide.

The map has two independent reflection markers. Select them in F12 to adjust the volumes.

| Marker | Half-extents in metres | Fade | Face size |
| --- | --- | --- | --- |
| Northwest gold reflection | 3.5 × 2.5 × 3.5 | 0.65 m | 256 px |
| Lodge interior reflection | 20 × 3.1 × 17 | 1.5 m | 128 px |

Move the northwest marker with the eye if you relocate the prize. The cubes capture the fixed scenery and sky. Moving actors, the prize, muzzle flashes and swaying trees stay out of the captures. Outside the boxes the weapon fades back to the environment. Both cubes use a steady version of the active power preset. An outage or restoration refreshes them once. Normal weather, camera motion and weapon animation reuse them.

Compare `render reflections off` and `render reflections on` at the same camera position. In F12 press **F8** to inspect the geometry, **[** and **]** to browse ranges, **P** to change probes, **C** to preview fixed contributors and **T** to read the six faces. Readback can briefly pause rendering.

Run the offscreen comparison using a matching Fieldwork SDK.

```sh
FW_TEST_OFFSCREEN=1 zig build -j4 -Dfieldwork-sdk=../Fieldwork/zig-out/engine test-probes -- --capture build/probes --benchmark
```

This saves nine paired 720p views and the northwest cube faces. Debug builds also check and save the F12 inspector, which requires live development shortcuts. The test checks rotation, empty reload travel and the change in slide brightness between outdoors, the cabin and a power cut. The benchmark separately samples 600 warm frames per mode with readback disabled. Add `--height 1080 --runs 2` to time two 1080p runs in opposite order. Without arguments, `test-probes` checks normal cache reuse and power transitions. See the [scene geometry implementation notes](FIELDWORK_SCENE_GEOMETRY_PLAN.md#implementation-notes-and-measurements).

## Ambient occlusion

Grenville enables Fieldwork GTAO with a 0.6 m radius and 0.85 strength. Compare the same view with `render gtao off` and `render gtao on` in the console. The effect applies to the world before ground mist and the first-person weapon.

To measure the effect, build with the matching Fieldwork SDK described below. On macOS use a ReleaseFast SDK. The benchmark runs offscreen with worker physics, temporary preferences and fixed ticks.

```sh
FW_TEST_OFFSCREEN=1 zig build -j4 -Doptimize=ReleaseFast bench-gtao -- --output build/gtao-720 --capture
FW_TEST_OFFSCREEN=1 zig build -j4 -Doptimize=ReleaseFast bench-gtao -- --height 1080 --output build/gtao-1080
```

The driver compares the lodge during a blackout, the exterior and a robot attack. After 60 warmup frames, each run switches every 12 frames for 240 frames. It drops the first two intervals of each block to clear the previous GPU submission. A second run uses the opposite order so each retained tick has a matched pair. Four rounds give 800 pairs per scene. The driver checks draw counts and volume counts and writes `frames.csv`. Optional PNGs come from separate untimed runs. The reported frame intervals include simulation and rendering and exclude display presentation.

Before optimizing the ground mist, a MacBook Neo (A18 Pro, Metal, AC power, ReleaseFast) measured a paired median GTAO cost of 0.41–0.47 ms at 720p and 0.86–1.15 ms at 1080p across the three views.

### Exterior frame budget

At 1920 × 1080 or more pixels, exterior cameras render local volumes at one quarter of the width and height. Indoor cameras and smaller targets use half size. The world, shadows and GTAO keep their original settings. This applies to all local volumes in an exterior view, including smoke and light shafts. The lower sampling rate can soften small details. Use `render volume_resolution half` outside to compare, and `render volume_resolution quarter` to restore the exterior setting.

The four ground mist banks take 3–8 samples per clipped ray at a target spacing of 1.8 m. The two porches use 4–8 samples at 1.5 m to keep detail in moving searchlight cones. Plumes and moonbeams keep eight fixed samples. The shader skips noise lookups above the maximum possible mist height except where the porch has suspended haze. Rebuild the Fieldwork SDK and Grenville shaders together.

Open **F12 → View → Volume sampling** to select a named effect, adjust its sampling and compare it in play. **Show heatmap** isolates that effect and shows samples per ray on the blue-to-red scale. Close the panel to restore the lighting inspector. Sampling changes last for the session. **Reset** restores one effect and **Reset all** restores every effect. To ship new defaults, update [atmosphere.c](src/atmosphere.c).

For a 60 fps check, keep GTAO enabled throughout preview 27. The fixed camera faces the lodge. The sweep turns 360 degrees from the same position and tilts down toward the snow. Each round measures 600 consecutive frames after 60 warmup frames. The summary counts intervals longer than 1/60 second. Compare runs at similar system load.

```sh
FW_TEST_OFFSCREEN=1 zig build -j4 -Doptimize=ReleaseFast bench-gtao -- --height 1080 --exterior fixed --output build/exterior-fixed --capture
FW_TEST_OFFSCREEN=1 zig build -j4 -Doptimize=ReleaseFast bench-gtao -- --height 1080 --exterior sweep --output build/exterior-sweep --capture
```

## Source checkout

Use **Zig 0.16.0** with a matching native Fieldwork SDK. Rebuild the SDK and shaders together for Fieldwork plugin ABI 87 with deterministic ambient particles, catalog sounds, particles and decals, scene decoding, surface layers, scene geometry, the animator, GTAO, shared editor, `fw_map_source_hash` and `tools/fieldwork-shader`. Grenville needs the editor, IK, navigation, managed matches, networking, input injection and the world and ragdoll radial impulse APIs. Only the packet impairment tests need the optional Fieldwork test tree.

With an extracted SDK, run `zig build -j4 -Dfieldwork-sdk=/path/to/engine`. The game, its shaders, the analyzer and `package` use the installed SDK. Shared F12 tests need the separate server tools.

Set `-Dfieldwork=/path/to/Fieldwork` or the `FIELDWORK` environment variable to select a checkout. Otherwise the build tries an ignored `build/fieldwork` link, then the sibling `../Fieldwork` or `../fieldwork`. Linux prefers the uppercase spelling and macOS prefers lowercase.

### Linux

Run these commands in Grenville to build the game, run the headless checks and make an optimized package.

```sh
zig build -j4
FW_TEST_OFFSCREEN=1 zig build -j4 test
zig build -j4 -Doptimize=ReleaseFast -p zig-out/release package
```

Zig builds the Fieldwork SDK from source with the same optimization mode in Grenville’s build cache. This leaves the engine checkout’s installed SDK alone. Fieldwork tracks its own dependencies, so rebuilding picks up source changes. To use an existing installation, pass `-Dfieldwork-sdk=../Fieldwork/zig-out/engine`. Rebuild that installation yourself after engine changes. The Linux archive on x86-64 is `dist/Grenville-linux-x86_64.tar.gz`.

### macOS

Install the Xcode Command Line Tools. Fieldwork’s host shader compiler converts Grenville’s ground mist to Metal Shading Language with the engine’s resource bindings. Build the SDK once and after each engine change.

```sh
(cd ../fieldwork && zig build -j4 fieldwork)
zig build -j4
```

To package an optimized build using a separate SDK prefix, run the following commands.

```sh
(cd ../fieldwork && zig build -j4 -Doptimize=ReleaseFast -p zig-out/release fieldwork)
zig build -j4 -Doptimize=ReleaseFast -Dfieldwork-sdk=../fieldwork/zig-out/release/engine -p zig-out/release package
```

The macOS package is a command-line game folder, for example `dist/Grenville-macos-arm64.tar.gz` on Apple silicon.

### Running and testing

After building the optimized SDK above, run `zig build -j4 -Doptimize=ReleaseFast -Dfieldwork-sdk=../fieldwork/zig-out/release/engine -p zig-out/release test-ground` to compare identical offscreen views. The test saves PNG files in `build/ground/`, reports 90 frames after 30 warm-up frames and keeps capture readback out of the measurements. The `walk` case uses real player input, then checks that a guest sees a single puff per step even when a packet is repeated. The other cases lay down reproducible tracks. The `busy` case exercises a full ring with staggered ages. The `cluster` case concentrates 8,129 impressions in a patch about two metres across. The `clusterdrive` case adds four wheel segments per frame and evicts the oldest impressions throughout the measurement. The `busyseek` and `clusterseek` cases jump backwards during a rebuild and hold the clock still. They check that the mask settles and that uploads stop. The driver reports the first and slowest surface updates and how many frames the rebuild took. To capture more views after building, run `GRENVILLE_BIN=zig-out/release/bin python3 -B tests/ground.py deep wide-bare wide`.

The following targets work on both platforms.

```sh
zig build
zig build run
zig build solo
```

The first command builds `zig-out/bin/grenville`. The second opens the menu. The third starts solo play. Pass game options after `--`, for example `zig build run -- --preview 24`. To launch an existing build, change into `zig-out/bin` and run `./grenville` or `./grenville --solo`.

Grenville links Fieldwork statically and builds `assets.zip` alongside the executable using the SDK's `tools/fieldwork-assets`. Keep the ZIP alongside the game. Maps, shaders and engine startup files stay loose. The ZIP omits the authoring model `motion.glb`. Edit the tracked files under `assets/` and rebuild. Unchanged builds reuse the cached archive.

On first launch or when the game data changes, Fieldwork expands the ZIP in a worker thread into a per-user cache. Set `FW_ASSET_TRACE=1` to see the directory. Close the game before removing a cache version. Source builds link `zig-out/bin/map-source` to `maps/` and `character-source` to `assets/` for F12 saves. Packages ship validated runtime copies.

Grenville’s scripted players use Fieldwork action IDs. A press, release or tap reaches the next fixed update. Tests wait for the host’s interaction prompt when a button has multiple uses. The editor, binding and viewer tests use Fieldwork’s window input helpers to exercise physical controls. Scripted scenarios still own setup, aiming and unbound lobby or purchase commands.

- In Grenville, `zig build fieldwork` compiles and links a small client against the required Fieldwork APIs. `zig build assets` stages the shaders and runtime assets.
- `zig build -j4 analyze` runs Fieldwork’s Clang static analyzer on the game and test drivers. Rebuild the SDK to install `tools/analyze.py` and `fieldwork/nullability.h`. Set `CLANG` to select a Clang executable.
- `zig build playtest` runs a complete five-wave solo game headlessly.
- `zig build test-network` runs a host and one guest. Use `zig build test-network -- 2 --continuity --threaded` to exercise reconnects. The co-op and editor scripts use Python 3. The networking tests use OpenSSL to create temporary loopback certificates.
- `zig build reimport` rebuilds the 3D art from the source project. See [the offline import guide](ASSET_IMPORT.md) for prerequisites, conversion details and the proposed Fieldwork importer.
- `zig build test` validates every rig, checks world ownership and headless recording of every effect kind, runs deterministic checks with worker physics and completes the five-wave defense. For diagnosing a threading failure, `-Dcompare-physics=true` adds a single-threaded comparison.
- `zig build -j4 -Doptimize=ReleaseFast -p zig-out/release test-rigs` reports median and p95 CPU time across 150 ticks of 128 simultaneous robot falls. Run this target alone for comparisons. The timer excludes rendering, loading and the second view of each tick.
- Declare clips with their duration in `src/sound_bank.def`. Define bursts and decals in [the FX catalog](src/catalog.h). Use `cue` or `effect` for one-shot contacts, `record_sound` for standalone gameplay sounds and `ambient_tick` for continuous emitters. Keep fixed scenery in `weather` and bump its revision in `gren_effects` when placement changes. Emit on headless hosts too. Fieldwork records, streams and restores the resulting pools. Exercise new effects in [the replay tests](tests/replay.c) through the exact viewer frame. Run `zig build test-replay` and `zig build test-recording` to compare live and replay output, including paused seeks and camera changes.
- Run `zig build test-replay-contract` for the ownership audit, relocation, damage checks, private continuation, solo and hosted review and offscreen image tests. Inspect `zig-out/replay-contract.json`. Run `zig build world-schema` to save the generated field list and pass `-Dworld-baseline=/path/to/previous.schema` to the contract target to compare revisions.
- Run `FW_CONTRACT_TICKS=18000 zig build test-world` for five minutes of synthetic movement with one and ten players. The report includes capture time, writer CPU, reserved memory, queue high-water mark, file size, open time and random-seek latency. The driver waits when the queue exceeds 48 ticks so it can test the full duration without pacing the run in real time. Combat, debris and fresh effects increase the amount of changed data.
- `SDL_AUDIODRIVER=dummy zig-out/bin/grenville --test --threaded` includes the full-pool stress check. It reports median and p95 component read times and the cost of creating and retiring 408 transient entities. Run in ReleaseFast for timings.
- `zig build test-recording` runs direct loopback recording, offline host verification, guest exclusion, checkpoint rotation with a pending purchase, backward seeking, safe crash recovery and visual match review. Offscreen players switch cameras, fly while paused and seek independently. The test checks results and replay navigation after a win, defeat and manual end, a rematch on the same listener and offline playback after a simulated room failure. It uses OpenSSL 3 for disposable localhost certificates. Set `OPENSSL` to select the executable.
- `zig build test-replay` runs the console and worker physics offscreen. It checks solo results and reopening the same replay after a manual end, defeat and victory, switching to a teammate, rematches and private playback across results. It exercises remapping, backwards and forwards solo rewind, F12 ruler dragging, stepping and clip playback after resuming. It restores live match records, owner IDs and transient slots across quickload and world relocation. It uses a temporary profile and map, checks playback in a fresh process, rejects damaged or incompatible recordings and recovers an interrupted update after a deliberate abort in a child process.
- Set `GREN_ENTITY_BENCH=1` with `zig build test` to time furniture reads and tagged edits. Set `GREN_CAPTURE=/tmp/grenville-frames` with `zig build test-editor` to save twelve offscreen RGBA frames. Add `GREN_CAPTURE_ONLY=1` to stop after capture.
- `zig build test-editor` uses offscreen Metal on macOS or Vulkan on Linux. It simulates input in a private profile and keeps the desktop and mouse free. It moves and renames a pine, checks its trunk collider after restart, and verifies entity IDs on rendered models, parts and boxes across three layouts and four power stages. It also checks both wrists, finger movement, full and partial reloads, and both sight mounts on every gun including recoil. It also covers the eleven full-body rigs, F12 animation inspector, slider capture, focus loss, shared lighting and marker saves, map publishing, upgrades, fresh installs and invalid files. Run it after rebuilding Fieldwork.
- `zig build run -- --defense` exercises five waves with a stationary automatic marksman, accelerated breaks and reserve refills. Damage and reloads use normal game rules.
- `bash tests/loopback.sh 9` runs one local host and nine guests on 127.0.0.1. It checks input, wave start, layout and synchronized results, using a scripted enemy clear. Use 1 or 4 instead of 9 for smaller rosters.
- `python3 -B tests/coop.py 1` runs a host and one guest through five waves, results, a second start in the same room and a forced defeat. The test positions players and a chair, supplies cores, downs the host for a guest revive, shortens breaks and tops up reserves. Automated players use normal shooting and reload commands. Each peer must report matching results for both runs.
- `zig build test-network -- 9 --impaired --threaded` runs nine guests through the Fieldwork test proxy. It simulates 100 ms round-trip latency, 15 ms one-way jitter, 4% packet loss, duplication and reordering.
- `python3 -B tests/coop.py 9 --relay` launches the existing Rust binary on loopback with a temporary certificate and configuration. It checks the actual relay path at both ends. The default binary is `../RoomDirectory/target/release/room-directory`. Set `ROOM_DIRECTORY` to override the path. This test requires OpenSSL and does not contact the public service.
- `zig build test-network -- 1 --interactions --threaded` delays real loopback traffic by 200 ms round trip. It checks a quick turn from the shop to a revive, opening the shop, a rejected ATV shove and a subsequent deliberate throw.
- `zig build test-network -- 2 --continuity --threaded` admits a guest during combat, interrupts the connection twice and admits a second guest during intermission. It checks revives, retained stats and ammunition, a fresh loadout, a guest dropping a partially loaded pistol for the host and a remote ATV shove.
- `SDL_AUDIODRIVER=dummy zig build run -- --test --threaded` also loads the sound bank, checks weapon and bite timing, tests stereo and headphone modes, runs the ATV mix and binds a guest acoustic world.
- `zig build package` prepares `dist/Grenville` and its compressed archive. Use `zig build package -Doptimize=ReleaseFast` for an optimized game.
- `zig build run -- --preview 1` opens a brief hands-off preview of the snowy lodge. Modes 2–8 show the ready room, first person, survivor selection, combat, store, settings and class selection.
- `zig build run -- --preview 9` shows two survivors walking with weapons. Use modes 10–21 for the twelve firearms in shop order, 22 for the axe, 23 for an M4 reload, 24 for the M1911 sights and 25 for automatic fire. Preview 26 stages the four special attacks with player damage disabled.

Run `FW_TEST_OFFSCREEN=1 zig build -j4 test-names` for isolated name entry, preferences, validation, host and guest retry, and old and new replay checks. Append `-- --local` to limit this run to entry, solo play and replay. The network harness compares participant IDs and exact UTF-8 spellings on all peers. With the sibling Rust RoomDirectory release executable or `ROOM_DIRECTORY` set, the name suite also exercises room-code retry.

For a native Linux sanitizer run, use `FW_TEST_OFFSCREEN=1 zig build -j4 -Dsanitize=true -p build/name-check test-world` and repeat with `test-names`. Omit `-Dfieldwork-sdk` so the build instruments the engine and game together. Keep this prefix separate from distributable binaries.

After packaging, run `FW_TEST_OFFSCREEN=1 python3 -B tests/package_names.py dist/Grenville-linux-x86_64.tar.gz` with Python 3.12 or newer. Substitute the local archive name on other platforms. This checks the extracted game, bundled fonts, notices, linked libraries, preferences and current recordings with system font discovery disabled.

## Code organization

- [launch.c](src/launch.c) parses and validates options. [main.c](src/main.c) owns the Fieldwork callbacks and session lifetime.
- [run.c](src/run.c) advances the match and players. [interactions.c](src/interactions.c) handles target selection, use actions, carried props and contact events.
- [character_assets.c](src/character_assets.c) decodes and binds rigs. [motion.c](src/motion.c) builds pose inputs. [characters.c](src/characters.c) evaluates full-body motion and [character_arms.c](src/character_arms.c) solves first-person arms.
- [falls.c](src/falls.c) reconstructs cosmetic robot bodies from release records. Recording and replay store those inputs. The solver and its collision scene stay outside the checkpoint.

## Motion and effects

Run `zig build run -- --characters` to inspect the ten survivors and ground robot. Use **A** and **D** to switch models. Press **F12**, then select **Animation** or click the character. Step through 31 clips, scrub the timeline, turn the model and select individual bones. Press F12 again to return, then Escape to quit.

In **Animation**, use the tabs at the top right.

- **Animation** lets you switch models, scrub or play a clip, and turn the model. From the first survivor choose **Previous model** to reach the robot.
- **Physics** pauses the clip and captures that pose. With **Select limb** active, click a white pivot or the mesh to inspect a body and its parent joint. Picking the mesh also works with shapes hidden. Switch back to **Animation** to resume editing at the release frame.

### Use the animation timeline

**Animation** and **Physics** share the F12 timeline below the character. In Animation, select the exact pose you want to release. In Physics, that pose becomes tick zero of the fall. The ruler initially covers five seconds and extends during playback. Returning to Animation takes you back to the chosen pose.

Press **Space** or **K** to play or pause at the current frame. Click the speed beside the step buttons to cycle through **1×**, **1.25×**, **1.5×** and **2×**. Switching tabs or clips keeps the chosen speed. In Animation, press **Ctrl+Left/Right** (**Cmd+Left/Right** on macOS) to switch clips. Use **Left** and **Right** or the timeline step buttons to move one 60 Hz tick at a time. Drag the ruler to pause and seek, scroll over it to zoom, and drag the overview to pan. The gameplay clock stays paused.

Select a tick after release and drag a joint or body slider. The inspector simulates again from the original clip pose to the selected tick. The previous pose stays visible while **Updating** shows progress. Resetting the selected limb uses the same tick, so you can compare it with the last save. At tick zero the body is still in the release pose.

**Push limb** records each impulse at its tick and at the same spot on the struck limb. Rewinding and playing forward repeats the pushes. A new push after rewinding replaces later pushes. A drop can record up to 256 pushes. **Reset pose**, changing the scene, or leaving Physics clears the drop and its pushes while keeping your edits.

### Preview robot drops

The inspector uses each character’s soft stops and drives. Robot previews and gameplay drops use three substeps per 60 Hz tick and 20 solver iterations per substep. The release tests check rebound, toe penetration, joint separation and sleep. Survivors use the authoritative gameplay world.

- Choose a **Scene** in Physics. **Flat** starts from rest. **Stairs** has five steps and **Slope** curves down to a flat landing. Both raised scenes start the character moving to the right at 2.3 m/s. Set **Speed** to zero for a stationary release. Changing speed recalculates the selected tick.
- Select **Hips** at the top of **Bodies** to edit the pelvis, or click the pelvis on the robot. The pelvis is the root, so it has no parent joint. Click any section header to expand or collapse it.
- **Motion** sets the bend of a hinge or the twist and tilt of a ball joint. The robot starts with about 30° of neck turn in each direction and 25° of tilt. On the angle meter, red marks the resistance zones, mint marks the neutral target and white shows the current angle.
- In **Resistance**, **Stiffness** pulls a joint toward its rest pose, **Damping** resists motion and **Strength** limits how much torque they can apply. Zero Strength turns off the return drive. For a heavy impact, pause after the push and try raising Strength. Its range includes the attached limbs in the release pose, so the shoulder accounts for the whole arm. The range stays fixed throughout the fall.
- **Physical properties** controls density. **Collision shape** shows the collider type and dimensions.
- Turn on **Advanced** to edit the rotation axis, angles in radians, soft stops, rest targets, torque limit, angular drag and collider dimensions. The switch applies to every section and character. It preserves the current frame and draft.
- **Undo** and **Redo** work per character. A slider drag counts as one edit. Use **Cmd+Z** or **Cmd+Shift+Z** on macOS and **Ctrl+Z** or **Ctrl+Y** elsewhere. The selected tick stays in place.
- **Reset to saved** restores the selected body and its parent joint together. Undo reverses the entire reset. If a joint prevents the preview from starting, use **Reset [joint] and retry**.
- **Save GLB** writes the robot’s changes to the tracked [character file](assets/actor10.glb). The toolbar shows the active filename and marks unsaved changes with a dot. Use **Cmd+S** or **Ctrl+S** to save the selected character. Drafts survive model changes and closing F12. Quitting warns about unsaved changes, including other characters. The scene and release speed stay local to the preview.
- Startup registers all ten survivor GLB revisions with Fieldwork. A changed survivor file invalidates older private replays and checkpoints. Cosmetic robot edits leave them compatible.
- Source builds read the character files in `assets/` directly. Restart gameplay to pick up saved edits. Packaged copies are read-only in the inspector. The old global `ragdoll-soft-v1.txt` and `ragdoll-v1.txt` preferences are left alone and no longer override a character. See [reimporting art](ASSET_IMPORT.md#character-physics) for preservation rules.

Each foot has a flat collider from heel to toe and a hinge that lets the ankle flex forward and back. Click a foot in **Select limb** mode to adjust its ankle. The inspector, fallen robots and downed survivors share the same thirteen bodies, six ball joints and six hinges.

[Fallen robots](src/falls.c) stay on the ground between waves. The newest 64 remain until the run ends. Each additional ground robot death starts a four-second fade on the oldest remaining body, including its equipment and shadows. On the results screen all remaining bodies fade out. The next run starts with a clear lodge. Up to 64 older bodies can finish fading alongside the newest 64. Fallen robots have no gameplay ID. They cannot block shots, navigation or player movement. Drones keep their flight behavior.

Frag grenades and bomb robots apply a four-metre radial impulse to newly killed robots, sleeping robots, downed survivors and furniture. The impulse falls off with distance, respects solid cover and accelerates each limb according to its mass. Furniture uses a lower peak impulse to account for its lighter colliders. A shot that reaches a fallen robot can wake it and kick the struck limb. In solo play or on a host rendering the robot scene, fast furniture can also wake a robot by sweeping across its centre. A hit leaves the fade schedule unchanged.

Guests receive repeat updates for visible bodies so late arrivals can see earlier kills. Public matches store the release poses and a rolling history of up to 16 blasts and 32 shot or furniture paths over the 3.5-second window. When a group fills, further cosmetic reactions in that group are skipped until a slot expires. Gameplay damage and world impulses still apply. The generated world keeps all actors, items, falls and recorded impacts. Rewind and review reconstruct the robot scene from the surviving releases and impacts. Limb contacts can differ from live play. A private replay additionally verifies the authoritative survivor bodies.

Downed survivors use the host's physics world, even on a headless host. All avatars use the skeleton in `assets/actor00.glb` for authoritative motion. Keep the matching `assets.zip` with the server. Each avatar uses the physical settings in its own file. Limbs share a collision layer with each other and the lodge. Shots and blasts can move the limbs without dealing extra damage. Limbs cannot push upright players or furniture. The projected pelvis sets the downed camera and revive location. Guests and match review use this position with the downed animation. A successful revive requires standing room, restores the upright controller once and blends the physical pose into animation over 24 ticks.

Fieldwork solves the 50-joint full-body rigs and a separate 62-joint first-person arm rig. Grenville blends motion by movement direction and speed, then layers upper-body actions and finger grips. Robot gear follows the solved skeleton. The first-person rig also handles the axe, punches, frag and smoke grenades, Molotovs, apples and cores.

Tune per-weapon inertia in `src/gear.c`. In `src/motion.c`, a fixed-step spring responds to turns, changes in travel, landings and shots. The renderer interpolates the motion and keeps the sights on the aim axis during ADS. The magazine, chamber, wrist targets and finger poses share one reload clock. `src/characters.c` poses the finger joints before Fieldwork solves the wrists. The host resolves shots in `src/combat.c` independently of cosmetic hand poses.

The two porches use the same layout for the visible timbers, stone bases and physical obstacles. The checks cover both entrances, the shooting surfaces on all twenty posts and bases, and a player walking into a post. The fine decorative hardware has no separate colliders.

### Sound and acoustic volumes

In solo play, press **F12** and choose **Tags → Sound** in the hierarchy, or search for a room by name. Select **Main hall** and play **Footstep** or **Pistol**. **This room** previews your selection from anywhere. Compare with a side room and **No reverb**. Switch to **Camera** and fly through a doorway to test transitions. The main hall has a 1.55-second decay and the four side rooms start at 0.46 seconds. Outside is dry. Footsteps, gunfire and impacts send 50% to the room processor. UI and continuous ambience stay dry.

Choose a preset, then use **Amount** to raise or lower both the early reflections and the tail. **Decay** adjusts their duration. Open **Advanced** to tune space size, damping, reflections, tail, fade and priority. Higher priority wins overlaps.

**Add → Acoustic volume** places a new room at the camera. Press **F** to frame it. Drag **Move** or **Resize** handles, or type the exact center and full size. **Go inside** moves the camera to the center of the room. Press F12 to resume with the edits active.

The normal toolbar handles undo, redo and saving. **Save** (Cmd+S on macOS, Ctrl+S elsewhere) writes acoustic changes to [maps/grenville.rooms](maps/grenville.rooms) in a checkout. Packaged games keep changes in the player's Grenville preferences under `grenville.rooms`. Editing only rooms leaves the GLB and local marker files untouched.

Each gun alternates between two recorded shots. Empty magazine reloads add a slide or bolt pull and return. Listen for individual shell insertions, the final hinge closing on the over/under, and different warning sounds for each robot attack. Footsteps and jump landings change from wood to snow outside the lodge. **Effects** controls these cues and the ATV. **Ambience** separately controls indoor air, outdoor wind, fires and the generator. Its default is 40%. **Interface** controls menu presses and the softer highlight sound when you move between controls with the pointer or navigate the home menu with the arrow keys.

Select **Settings → Spatial sound → Headphones** to enable Fieldwork binaural audio. Speakers use stereo panning. Listen for metallic footsteps outside a door, the heavier tread of a brute, and a louder wind bed when stepping outside. The lodge walls muffle spatial sounds. The ATV blends its engine loops with speed and throttle. The motor rises from 0.85× at idle to 1.30× at speed. Tire noise stays at its recorded pitch and follows grounded lateral slip.

Near the generator, listen for the motor to drop an octave as it fades out during a power cut. It spins back up after a repair. The generator reuses the ATV idle recording. Wind rises outdoors, the hearth is louder in the hall, and each fire grows quieter during its final two seconds. These sounds share the effects volume setting and fade independently.

Two powered spotlights sweep the north and south approaches. During a blackout the spotlights and grid-connected lanterns go out, the sky and moonlight dim, and the hearth, repair beacon and Engineer's flashlight stay visible. Wind moves the mist through the trees. The build compiles `shaders/ground_mist.frag` with the SDK's shader compiler. To regenerate the impact atlas, run `python3 -B tools/bake_impacts.py`.

## Playtest scope

This is a new game implementation built from the design documents. The GLB libraries combine offline conversions of the project's art with new gloves, sleeves and moving parts. Sound effects combine original project recordings with edited CC0 material. See the [recording and mix credits](assets/fx/SOURCES.md). No Unity runtime, project metadata, source scenes or music are included. Keep these project assets internal.

The converted characters use skeletal animation. Extreme weapon angles can still cause clipping. Feet follow the baked stride without terrain-specific planting on steps or slopes. The cloud layer and distance fog are shader effects. Local mist, fire smoke, grenade plumes, generator steam and shafts of moonlight use the Fieldwork volume shaders. Preview 27 shows the porch and preview 28 shows the blackout. See [engine follow-up](ENGINE_NOTES.md).

The ATV uses a game-side suspension model with bounded pitch and roll. It can jump but cannot flip over. Chassis, weapon and melee queries use samples, so very narrow contacts may be missed. Local tests cover simulated poor network conditions and a local relay. Public internet routing, play between physical machines, subjective audio levels and final balance need human playtesting.
