# Grenville sound effects

The active files, gains and near distances are in [sound_bank.def](../../src/sound_bank.def). The game loads local WAVs and needs no network access. Each named WAV is a mono 48 kHz, 16-bit mix. Keep the original numbered files with the project.

## Firearms

The reports and mechanical recordings come from Ben Jaszczak and the team behind [The Free Firearm Sound Library](https://github.com/buddingmonkey/FreeFirearmsSFXLibrary/tree/beb2f4041f3d6740fa0aeaf0e71159bd65a78c1b). The [library license](https://github.com/buddingmonkey/FreeFirearmsSFXLibrary/blob/beb2f4041f3d6740fa0aeaf0e71159bd65a78c1b/LICENSE) is CC0 1.0. Track names refer to the prepared and master sheets in that collection.

Each report in the table uses a single microphone channel from one unprocessed shot. The edits reduce boxy midrange and distant range reflections, add a short burst of filtered noise for body and preserve the initial crack. There are no added echo taps or pitched bass oscillators. The table lists the master tracks and the real recording used for each in-game weapon.

| Game weapon | Files (also with the _b suffix) | Master track | Recorded firearm |
| --- | --- | --- | --- |
| M1911 | m1911 | A_37 | 1911 |
| 9mm Pistol | nine | X_41 | Walther PPQ |
| Snub Revolver | snub | V_26 | Smith & Wesson 642 |
| Uzi | uzi | G_25 | Carl Gustav M45 |
| AK74 | ak | C_45 | AK-47 |
| M4 | m4 | D_28 | AR-15 |
| M249 | saw | D_29 | AR-15, behind the shooter |
| M107 | m107 | M_20 | Mosin Nagant |
| Hunting Rifle | hunt | W_26 | Tikka T3 |
| Benelli M4 | benelli | O_19 | Benelli Nova |
| Over / Under | double | H_18 | Charles Daly |
| Field Shotgun | field | K_19 | Winchester Model 12 |

The Gold Desert Eagle has two alternating reports, `eagle.wav` and `eagle_b.wav`. Each mixes an original Sound effect with the corresponding Snub and M107 takes above. The robot impact in `eagle_hit.wav` layers a separate Sound effect over `metal_hit.wav`. The reload uses the pistol magazine and slide cues below.

| Action | Master tracks |
| --- | --- |
| Pistol magazine out and in, dry fire, slide pull and return | A_3, A_4, A_19, A_24 |
| Rifle magazine out and in, bolt pull and return | D_3, D_4, D_14 |
| Revolver open, speedloader, close | V_0, V_2, V_12 |
| Hinge, shell handling, feeding and pump | H_0, H_1, H_3, H_7 |

## Foley, interaction and combat

These external recordings are also [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/).

- The landing sounds use two edits of sidequesting’s [running jumps on a wooden floor](https://freesound.org/people/sidequesting/sounds/501838/). The outdoor versions combine the low part of those contacts with xkeril’s [boots on snow](https://freesound.org/people/xkeril/sounds/611277/).
- FOSSarts’ [soft button click 2](https://freesound.org/people/FOSSarts/sounds/750587/) and [soft button click 5](https://freesound.org/people/FOSSarts/sounds/750590/) supply the short presses and releases in click, ok, back and denied. The quieter highlight in tick blends a filtered release with el_boss’ [Playing Card Slide Left](https://freesound.org/people/el_boss/sounds/571574/).
- Kenney's Impact Sounds, RPG Audio and Sci-Fi Sounds cover wood and snow footsteps, cloth, equipment, impacts, robots and explosions. The [combat collection](https://github.com/GeorgeQLe/assets-sfx-combat) includes the pack licenses.
- Kenney's Interface Sounds and UI Audio supply equipment switches, round cues, warnings and mechanical accents. The [UI collection](https://github.com/GeorgeQLe/assets-sfx-ui) includes the pack licenses.
- Anthousai's [apple - bite 01.wav](https://freesound.org/people/Anthousai/sounds/398756/) supplies the two bite edits.
- Iwan Gabovitch's [bamboo swish](https://opengameart.org/content/swish-bamboo-stick-weapon-swhoshes) and artisticdude's [heavy cloth](https://opengameart.org/content/rpg-sound-pack) supply the melee and throw layers. The [OpenSpades Free Assets credits](https://github.com/DeathByDenim/openspades-free-pak/blob/1e6b28721a2e5e51f84a572d101079bf186c66d5/License/Credits-pak001-Free.md) identify these recordings as Spade/Miss and Grenade/Throw.

The numbered WAVs are Grenville's existing internal assets. The active originals are 10, 12, 14 through 16 and 31 through 34. The new winter_air loop uses band-limited noise and filtered wind from 13. The room_air loop uses soft, slowly modulated filtered noise. Both loops crossfade at their wrap points. The drone volley, frag blast and brake mixes also use material from 2, 4 and 34 respectively. Keep the project recordings and their derivatives internal.

## Timing and tuning

Use Effects for actions and vehicles, Ambience for air, fire and generator loops, and Interface for menus. A dedicated local bus keeps close sounds audible in crowded fights. The game uses the lodge footprint to choose wood or snow, so the transition is approximate near porches and doorways.

The Interface setting controls both hover and click volume. Mouse highlighting follows changes of control, with a 72 ms minimum interval. A click fades out a highlight and suppresses another for 110 ms. Landings alternate per player and suppress ordinary stride contacts during the first 120 ms of impact.

Fire and kick start on the same accepted shot. The local guest predicts the report and the host excludes that guest from the flash broadcast. For reloads, compare load_sound in src/audio.c with reload_pose in src/motion.c. The clock restarts for each shell. The hinge closes only on the final shell. The return of a bolt or slide follows its own marker, so a partial magazine change has no rack. The smash and clash clips contain about 120 ms of lead time to put contact near the middle of a 320 ms swing.

Run `SDL_AUDIODRIVER=dummy zig build test` to check clip loading, reload markers, alternate takes, spatial audio and ambience. Rebuild both host and guests when changing the sound table. Its order assigns the sound IDs sent in effect packets.
