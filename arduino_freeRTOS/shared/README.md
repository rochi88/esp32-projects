# Shared files

Source files used by more than one sketch. Arduino only compiles files inside a sketch's own folder, so each sketch keeps a copy. **This folder holds the master copies.**

| File | Used by | Purpose |
|------|---------|---------|
| `link.h`, `link.cpp` | relay_board_api_server, rest_api_sms_server | ESP-NOW link between the relay board and the SMS board: encrypted peer, status and relay commands |
| `sensor.h`, `sensor.cpp` | relay_board_api_server, rest_api_sms_server, esp32c3_supermini_weather_node | DHT22 reading task |
| `node_protocol.h`, `node_protocol.cpp` | rest_api_sms_server, esp32c3_supermini_weather_node | Weather node messages, HMAC signing, node IDs |

## Changing a shared file

1. Edit the file **here**, not in a sketch folder.
2. Copy it into the sketches:

   ```bash
   ./sync.sh            # updated: rest_api_sms_server/link.cpp, ...
   ```

3. Compile every sketch that uses it (`make compile` in each folder) and flash them all. Boards running different versions of `link.*` or `node_protocol.*` may not understand each other. If you change a message struct, raise `LINK_VERSION` or `NODE_VERSION`.

`./sync.sh --check` (or `make check-shared` in any of the sketches) lists sketch copies that differ from this folder and exits with 1 if any do. If you edited a sketch's copy by mistake, copy that file back here before running `./sync.sh`, or your edit is overwritten.
