#include "check.h"
#include "power.h"

int main(void) {
    power_t p; power_init(&p, 1000);
    CHECK_EQ(power_check(&p, 1000, false, false, false), POWER_STAY_AWAKE);
    CHECK_EQ(power_check(&p, 1000 + POWER_UNLINKED_SLEEP_MS - 1, false, false, false), POWER_STAY_AWAKE);
    CHECK_EQ(power_check(&p, 1000 + POWER_UNLINKED_SLEEP_MS, false, false, false), POWER_SLEEP_UNLINKED);
    CHECK_EQ(power_check(&p, 1000 + POWER_UNLINKED_SLEEP_MS, false, false, true), POWER_STAY_AWAKE);
    CHECK_EQ(power_check(&p, 1000, true, true, false), POWER_SLEEP_BATTERY);

    // linked: only input idleness counts
    power_note_link(&p, 5000);
    CHECK_EQ(power_check(&p, 1000 + POWER_IDLE_SLEEP_MS - 1, true, false, false), POWER_STAY_AWAKE);
    CHECK_EQ(power_check(&p, 1000 + POWER_IDLE_SLEEP_MS, true, false, false), POWER_SLEEP_IDLE);
    power_note_input(&p, 2000);
    CHECK_EQ(power_check(&p, 1000 + POWER_IDLE_SLEEP_MS, true, false, false), POWER_STAY_AWAKE);

    // timer wrap
    power_init(&p, 0xFFFFFF00u);
    CHECK_EQ(power_check(&p, 0x100u, false, false, false), POWER_STAY_AWAKE);
    CHECK_DONE();
}
