// A restart asked for by a user: the only one there is with the battery in.
#pragma once

namespace c5lt {
// Restarts in a second, so the answer still gets out; a normal start next,
// also out of safe mode. Any task. Null on success, else why not (a fixed
// text, safe in JSON): never while a round is staged or runs. The session's
// rounds and passes are kept in RAM and are lost.
const char* restartSoon();
// The same without that check: a new firmware has been written.
bool restartNow();
}  // namespace c5lt
