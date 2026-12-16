#include "check.h"
#include "battery.h"

int main(void) {
    CHECK_EQ(battery_percent(3000), 0);
    CHECK_EQ(battery_percent(3300), 0);
    CHECK_EQ(battery_percent(3800), 40);
    CHECK_EQ(battery_percent(3850), 50);
    CHECK_EQ(battery_percent(4200), 100);
    CHECK_EQ(battery_percent(4400), 100);
    for (uint16_t mv = 3000; mv < 4300; mv++) CHECK(battery_percent(mv) <= battery_percent((uint16_t)(mv + 1)));

    battery_t b; battery_init(&b);
    battery_sample(&b, 3900);
    CHECK_EQ(b.mv, 3900); CHECK(!b.low); CHECK(!b.critical);
    battery_sample(&b, 3100);                 // one TX-burst sag barely moves it
    CHECK(b.mv > 3650); CHECK(!b.critical);
    for (int i = 0; i < 30; i++) battery_sample(&b, 3400);
    CHECK(b.low); CHECK(!b.critical);
    for (int i = 0; i < 30; i++) battery_sample(&b, 3520);   // inside hysteresis band
    CHECK(b.low);
    for (int i = 0; i < 30; i++) battery_sample(&b, 3600);
    CHECK(!b.low);
    for (int i = 0; i < 30; i++) battery_sample(&b, 3200);
    CHECK(b.critical); CHECK(b.low);
    CHECK_DONE();
}
