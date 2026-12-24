// Rescue timer: proximity, movement reset, helper switch, token change and timeout.
#include <assert.h>
#include <stdio.h>
#include "coop_rescue.h"

int main(void) {
    Rescue r = {0};
    float fallen[3] = {0, 0, 0}, helper[3] = {1, 0, 0};
    assert(!rescue_look(&r, 1000, 7, 1, fallen, helper));
    assert(!rescue_look(&r, 3999, 7, 1, fallen, helper));
    assert(rescue_look(&r, 4000, 7, 1, fallen, helper));

    helper[0] = 1.6f;   // 0.6 m: more than half a metre, the hold starts over
    assert(!rescue_look(&r, 4500, 7, 1, fallen, helper));
    assert(!rescue_look(&r, 7499, 7, 1, fallen, helper));
    assert(rescue_look(&r, 7500, 7, 1, fallen, helper));

    helper[0] = 3.1f;   // outside three metres: no progress
    assert(!rescue_look(&r, 8000, 7, 1, fallen, helper));
    helper[0] = 1;
    assert(!rescue_look(&r, 9000, 7, 1, fallen, helper));
    assert(rescue_look(&r, 12000, 7, 1, fallen, helper));

    assert(!rescue_look(&r, 12100, 8, 1, fallen, helper));   // new down token
    assert(rescue_look(&r, 15100, 8, 1, fallen, helper));

    assert(!rescue_look(&r, 42100, 8, 1, fallen, helper));   // 30 s window expired
    assert(!rescue_look(&r, 42200, 9, 1, fallen, helper));   // new token restarts the window
    assert(!rescue_look(&r, 43000, 9, 2, fallen, helper));   // helper changed: hold restarts
    assert(rescue_look(&r, 46000, 9, 2, fallen, helper));

    fallen[2] = 0.4f;   // 0.4 m movement is within the half-metre tolerance
    assert(rescue_look(&r, 46001, 9, 2, fallen, helper));
    fallen[2] = 0.6f;   // more than half a metre from the hold's origin restarts it
    assert(!rescue_look(&r, 46002, 9, 2, fallen, helper));
    assert(!rescue_look(&r, 49001, 9, 2, fallen, helper));
    assert(rescue_look(&r, 49002, 9, 2, fallen, helper));

    puts("Rescue proximity, movement, helper, token and timeout checks passed");
    return 0;
}
