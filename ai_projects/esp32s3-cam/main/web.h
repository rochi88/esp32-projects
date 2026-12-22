// Web UI on port 80 (page, status JSON, alert snapshots, arm toggle) and the
// MJPEG live stream on port 81, so a open stream never blocks the UI.
#pragma once

void web_start();
