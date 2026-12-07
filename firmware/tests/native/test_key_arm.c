/* key_arm.h — the button guard (7f74aa1, review 6dde7fc): a key low since
 * power-up never becomes a hold; it arms only after 500 ms of continuous
 * release; chatter re-starts that wait; BOOT and the mapped key are
 * independent. */
#include <assert.h>
#include <stdio.h>

#include "key_arm.h"

#define MS 1000LL
#define ARM (500 * MS)

int main(void) {
    key_arm_t k;
    /* held from power-up for 12 s (the bench wipe): never counts */
    key_arm_init(&k, false);
    for (int64_t t = 0; t <= 12000 * MS; t += 25 * MS)
        assert(!key_arm_step(&k, true, t, ARM));
    assert(!k.armed && k.was_low);
    /* released: still not armed before 500 ms, then a press counts */
    int64_t t = 12000 * MS;   /* first released sample at t + 25 ms */
    for (int64_t d = 25 * MS; d < 25 * MS + ARM; d += 25 * MS)
        assert(!key_arm_step(&k, false, t + d, ARM) && !k.armed);
    assert(!key_arm_step(&k, false, t + 25 * MS + ARM, ARM) && k.armed);
    assert(key_arm_step(&k, true, t + 50 * MS + ARM, ARM));

    /* chatter: one high sample between lows doesn't arm (review 7a) */
    key_arm_init(&k, false);
    for (int i = 0; i < 100; i++) {
        bool low = (i % 3) != 0;   /* mostly low, a high every 3rd sample */
        assert(!key_arm_step(&k, low, i * 25 * MS, ARM));
    }
    assert(!k.armed);

    /* released from the start: arms after 500 ms, was_low stays false */
    key_arm_init(&k, false);
    assert(!key_arm_step(&k, false, 0, ARM));
    assert(!key_arm_step(&k, false, ARM, ARM) && k.armed && !k.was_low);

    /* slow poll (500 ms in the saving profiles) arms by time, not by count */
    key_arm_init(&k, false);
    (void)key_arm_step(&k, false, 0, ARM);
    (void)key_arm_step(&k, false, 500 * MS, ARM);
    assert(k.armed);

    /* independent keys (review 7b): a shorted external button stays unarmed,
     * BOOT arms and works */
    key_arm_t boot, btn;
    key_arm_init(&boot, false);
    key_arm_init(&btn, false);
    for (int64_t s = 0; s <= 1000 * MS; s += 25 * MS) {
        (void)key_arm_step(&boot, false, s, ARM);
        assert(!key_arm_step(&btn, true, s, ARM));
    }
    assert(boot.armed && !btn.armed);
    assert(key_arm_step(&boot, true, 1025 * MS, ARM));

    /* an unmapped key is armed from the start and never low */
    key_arm_init(&k, true);
    assert(!key_arm_step(&k, false, 0, ARM) && k.armed);

    printf("test_key_arm: OK\n");
    return 0;
}
