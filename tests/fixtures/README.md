# Grenville release 10 replay baseline

`solo-v10.fwm` is a public match from Grenville b3eb996 and Fieldwork 81ff402 on Linux x86-64 with worker physics. It contains ticks 1 through 55 on map revision `8f029b6c27de1914`. There is no private checkpoint. The companion `solo-v10.schema` is the generated world report for schema `162b365052b801b5` with 33 slots and 40 bytes per name.

Release 14 widens each roster row in the generated wire representation. The loader verifies the eight-byte legacy schema, expands all 33 rows and decodes the rest of the world unchanged. The surface journal still begins at the old offset in the original file.

Run `FW_TEST_OFFSCREEN=1 zig build -j4 test-world` to seek this recording out of order and compare the host ID and name in the public roster and the decoded world.

For playback from the Grenville checkout with a matching build, run

```sh
profile=$(mktemp -d)
HOME="$profile" XDG_DATA_HOME="$profile" FW_TEST_OFFSCREEN=1 zig-out/bin/grenville \
  --threaded --headless --review "$PWD/tests/fixtures/solo-v10.fwm" --ticks 55
```

The capture used the same isolated environment with `--threaded --headless --solo --ticks 55`. Keep these files unchanged when regenerating the current schema. Fieldwork's lobby test also contains an independent serialized roster with a 39-character ASCII host name.
