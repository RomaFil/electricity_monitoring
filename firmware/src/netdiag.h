#pragma once

// Network check: why heartbeats fail while the board has power and Wi-Fi (the yellow "no link" gaps on
// the dashboard). The result travels inside the heartbeat body, see netdiag_core.h for the fields.
//
// One round also runs right after the first good heartbeat of every start. It gives the normal values
// to compare with, and it runs this code while a new version is still on trial: a crash in it sends
// the board back to the golden copy.

// After every heartbeat attempt: success or the error text of the failure.
void netdiagResult(bool ok, const char *error);
// From the main loop right after a heartbeat, when its TLS memory is already free. May block for a few
// seconds (about 12 at worst), at most once per 5 minutes of a failure streak.
void netdiagAfterHeartbeat(bool ok);
// Extra fields for the heartbeat JSON (each with a leading comma), "" if there is nothing to tell.
const char *netdiagJson();
