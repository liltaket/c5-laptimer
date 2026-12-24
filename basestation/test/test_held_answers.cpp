// Questions that wait for news (common/held_answers.h).
#include <stdio.h>

#include <initializer_list>
#include <memory>

#include "held_answers.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// As NetworkClient: copies share the connection, the last one closes it.
struct Client {
    std::shared_ptr<bool> there;
    bool connected() const { return there && *there; }
};
using Held = base::HeldAnswers<Client>;
static Client page() { return {std::make_shared<bool>(true)}; }

int main() {
    constexpr uint32_t kMost = Held::kMostMs;
    for (uint32_t t0 : {1000u, 0xFFFFFFF0u}) {   // and over the turn of the clock
        Held all;
        Held::Held h;
        CHECK(all.hold(page(), 7, 1, kMost, t0) && all.hold(page(), 8, 1, 9999, t0 + 10));
        CHECK(!all.next(1, t0 + kMost - 1, &h) && all.count() == 2);
        // As long as it asked for, and never longer than the most.
        CHECK(all.next(1, t0 + kMost, &h) && h.since == 7);
        CHECK(!all.next(1, t0 + kMost, &h));
        CHECK(all.next(1, t0 + 10 + kMost, &h) && h.since == 8 && !all.count());
    }
    {   // News is told to all that do not know it, the oldest first.
        Held all;
        Held::Held h;
        all.hold(page(), 1, 5, kMost, 0);
        all.hold(page(), 2, 6, kMost, 0);
        all.hold(page(), 3, 5, kMost, 0);
        CHECK(all.next(6, 1, &h) && h.since == 1);
        CHECK(all.next(6, 1, &h) && h.since == 3);
        CHECK(!all.next(6, 1, &h) && all.count() == 1);
    }
    {   // No more than the places, and one given back can be used.
        Held all;
        Held::Held h;
        for (unsigned i = 0; i < Held::kPlaces; ++i) CHECK(all.hold(page(), i, 1, kMost, i));
        CHECK(!all.hold(page(), 99, 1, kMost, 9));
        CHECK(all.next(1, kMost, &h) && h.since == 0);
        CHECK(all.hold(page(), 99, 1, kMost, kMost));
    }
    {   // A page that left gives its place back, with no answer; an answered connection ends with the server's copy.
        Held all;
        Held::Held h;
        Client gone[2] = {page(), page()};
        std::weak_ptr<bool> stays;
        all.hold(gone[0], 1, 1, kMost, 0);
        { Client c = page(); stays = c.there; all.hold(c, 2, 1, kMost, 0); }
        all.hold(gone[1], 3, 1, kMost, 0);
        *gone[0].there = *gone[1].there = false;
        CHECK(!all.next(1, 1, &h) && all.count() == 1);
        CHECK(gone[0].there.use_count() == 1 && gone[1].there.use_count() == 1 && !stays.expired());
        CHECK(all.next(2, 1, &h) && h.since == 2 && !all.count());
        h = Held::Held();
        CHECK(stays.expired());
    }
    printf("held answers: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
