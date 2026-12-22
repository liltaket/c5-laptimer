// When the base station takes in firmware for itself, and when it starts it,
// next to the timer's update (ota_update.h). Writing it takes about as long
// as the timer's check, restart and trial, so it may come in during those:
// from Verify on every piece is at the timer, and the radio carries only
// short questions. It is started only once the timer's new image is kept. If
// that one fails, it is dropped and the base station stays as it is, so the
// timer never comes back to a base station that has changed meanwhile.
//
// What is written waits in memory only: a base station that loses its power
// starts its old image, as nothing has told the bootloader of the new one.
// No Arduino here: test/test_ota_link.cpp.
#pragma once

#include "ota_update.h"

namespace selfUpdate {

class Turn {
public:
    using Step = base::Updater::Step;
    enum class Go : uint8_t { No, Start, Drop };

    // An upload begins. race: Link::raceHold(). Null if it may, else why not.
    const char* begin(Step timer, const char* race) {
        written_ = false;
        beside_ = active(timer);
        return against(timer, race);
    }
    // Why the image may no longer come in or be started, null if it may.
    const char* against(Step timer, const char* race) const {
        if (active(timer)) return beside_ && timer >= Step::Verify ? nullptr : "the timer's update is running";
        if (beside_ && timer != Step::Done) return "the timer did not keep its new firmware";
        return race;
    }
    // The image is written and checked: step() says what to do with it.
    void written() { written_ = true; }
    bool waits() const { return written_; }
    // Start and Drop are said once; why with Drop.
    Go step(Step timer, const char* race, const char** why) {
        if (!written_) return Go::No;
        *why = against(timer, race);
        if (!*why && active(timer)) return Go::No;
        written_ = false;
        return *why ? Go::Drop : Go::Start;
    }

private:
    static bool active(Step s) { return s != Step::Idle && s != Step::Done && s != Step::Failed; }
    bool beside_ = false;    // it came in next to the timer's update
    bool written_ = false;
};

}  // namespace selfUpdate
