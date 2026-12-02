#include "EPD_countdown.h"

#include <string.h>

enum { BEGIN_COUNTDOWN = 0, CONTINUE_COUNTDOWN = 1, CLEAR_COUNTDOWN = 255 };

void epd_countdown_cancel_pending(epd_countdown_t* state) {
    state->pending.target = 0;
    state->received = 0;
}

void epd_countdown_receive(epd_countdown_t* state, const uint8_t* payload, uint16_t length) {
    if (length == 0) return;

    if (payload[0] == CLEAR_COUNTDOWN && length == 1) {
        state->active.target = 0;
        epd_countdown_cancel_pending(state);
        return;
    }

    if (payload[0] == BEGIN_COUNTDOWN) {
        epd_countdown_cancel_pending(state);
        if (length < 7 || payload[5] == 0 || payload[6] == 0) return;
        uint32_t target = (uint32_t)payload[1] << 24 | (uint32_t)payload[2] << 16 |
                          (uint32_t)payload[3] << 8 | payload[4];
        if (target == 0) return;
        state->pending.target = target;
        state->pending.width = payload[5];
        state->pending.height = payload[6];
        payload += 7;
        length -= 7;
    } else if (payload[0] == CONTINUE_COUNTDOWN && state->pending.target != 0) {
        payload++;
        length--;
    } else {
        return;
    }

    uint16_t row_bytes = (state->pending.width + 7u) / 8u;
    uint16_t expected = row_bytes * state->pending.height;
    if (expected > sizeof(state->pending.bitmap) || length > expected - state->received) {
        epd_countdown_cancel_pending(state);
        return;
    }
    memcpy(state->pending.bitmap + state->received, payload, length);
    state->received += length;
    if (state->received == expected) {
        state->active = state->pending;
        epd_countdown_cancel_pending(state);
    }
}
