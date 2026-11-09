#pragma once

// The weather node's side of the ESP-NOW protocol in node_protocol.h.
//
// The node never connects to WiFi. To find the controller it broadcasts a
// HELLO on the channel that worked last time, then on channels 1-13, until
// the controller answers with a HELLO_ACK. That answer gives the
// controller's MAC, its channel and a session for the READINGs that follow.

#include "node_protocol.h"

struct NodeLinkStatus {
    bool joined;
    uint8_t channel;
    uint8_t controllerMac[6];
    uint8_t controllerId[NODE_ID_LEN];
    uint32_t joins;     // successful joins since boot
    uint32_t sent;      // READINGs the controller's radio acknowledged
    uint32_t failed;    // READINGs that weren't acknowledged
};

// Start WiFi (not connected) and ESP-NOW. Call once from setup().
void nodeLinkBegin(const char *key, uint16_t intervalS);

// One discovery sweep over the channels. Returns true once joined.
bool nodeLinkJoin();

bool nodeLinkJoined();

// Forget the session, so the next nodeLinkJoin() starts over.
void nodeLinkLeave();

// Handle messages from the controller. Call often from loop(): a REJOIN
// (the controller rebooted and lost the session) makes the node leave.
void nodeLinkPoll();

// Sign and send a reading. The header is filled in here. After 3 failures
// in a row the node leaves, so it searches for the controller again.
bool nodeLinkSendReading(NodeReading &reading);

NodeLinkStatus nodeLinkStatus();
