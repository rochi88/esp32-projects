// 5.8 GHz microwave motion sensor: a single digital OUT pin.
#pragma once

void radar_init();
bool radar_motion();  // false when no radar is configured
