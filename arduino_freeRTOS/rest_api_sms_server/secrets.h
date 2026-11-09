// Secrets for your local home network

// This is a "hard way" to configure your local WiFi network name and passphrase
// into the source code and the uploaded sketch.
//
// Using the WiFi Manager is preferred and avoids reprogramming when your network changes.
// See https://homeding.github.io/#page=/wifimanager.md

// ssid and passPhrase can be used when compiling for a specific environment as a 2. option.

// add you wifi network name and PassPhrase or use WiFi Manager
const char* ssid = "rochi";
const char* password = "dsl@5678";

// ESP-NOW link (added for the relay board <-> SMS board link).
// peerMac: the relay board's MAC, printed as "ESP-NOW: this board ..." on its serial monitor at boot.
// espnowKey: exactly 16 characters, the same on both boards.
const uint8_t peerMac[6] = {0x08, 0xD1, 0xF9, 0x37, 0x54, 0x64};
const char espnowKey[] = "8FM7fu9znuaXaULi";

// Weather nodes (esp32c3_supermini_weather_node): every ESP-NOW message is
// signed with this key. Use the same value in each node's secrets.h, at least 16 characters.
const char nodeKey[] = "change-me-to-a-long-random-node-key";
