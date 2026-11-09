#pragma once

// Network activity on the board's LED:
//   slow blink   WiFi is not connected
//   off          WiFi is connected and idle
//   short flash  a request arrived
//   fast blink   an SMS is being sent

// Start the LED task. Call once from setup(), before connecting to WiFi.
void statusLedBegin();

// Flash once to show a request arrived.
void statusLedFlash();

// Blink fast while the modem is busy.
void statusLedSetBusy(bool busy);
