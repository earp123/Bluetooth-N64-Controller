#include "check.h"
#include "combo.h"

int main(void) {
    n64_state_t s = {0};
    CHECK(!combo_pair_pressed(&s));
    s.b.l = s.b.r = s.b.z = s.b.dpad_up = 1;
    CHECK(combo_pair_pressed(&s));
    s.b.z = 0;
    CHECK(!combo_pair_pressed(&s));

    combo_t c = {0};
    CHECK(!combo_update(&c, true, 100, 3000));
    CHECK(!combo_update(&c, true, 3099, 3000));
    CHECK(combo_update(&c, true, 3100, 3000));
    CHECK(!combo_update(&c, true, 9000, 3000));      // once per hold
    CHECK(!combo_update(&c, false, 9001, 3000));
    CHECK(!combo_update(&c, true, 9002, 3000));
    CHECK(combo_update(&c, true, 12002, 3000));
    CHECK_DONE();
}
