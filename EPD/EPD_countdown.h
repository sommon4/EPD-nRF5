#ifndef EPD_COUNTDOWN_H
#define EPD_COUNTDOWN_H

#include "GUI.h"

typedef struct {
    gui_countdown_t active;
    gui_countdown_t pending;
    uint16_t received;
} epd_countdown_t;

void epd_countdown_receive(epd_countdown_t* state, const uint8_t* payload, uint16_t length);
void epd_countdown_cancel_pending(epd_countdown_t* state);

#endif
