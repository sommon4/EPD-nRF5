#ifndef __GUI_H
#define __GUI_H

#include "Adafruit_GFX.h"

typedef enum {
    MODE_PICTURE = 0,
    MODE_CALENDAR = 1,
    MODE_CLOCK = 2,
} display_mode_t;

typedef struct {
    uint32_t target;
    uint8_t width;
    uint8_t height;
    uint8_t bitmap[1024];
} gui_countdown_t;

enum { SG_FORECAST_DAYS = 7, SG_FORECAST_MISSING = 255 };

typedef struct {
    uint16_t first_day;
    uint8_t precipitation[SG_FORECAST_DAYS];
    int8_t temperature_c;
    uint32_t temperature_time;
} gui_rain_forecast_t;

typedef struct {
    display_mode_t mode;
    uint16_t color;
    uint16_t width;
    uint16_t height;
    uint32_t timestamp;
    uint8_t week_start;  // 0: Sunday, 1: Monday
    uint16_t voltage;
    char ssid[20];
    const gui_countdown_t* countdown;
    const gui_rain_forecast_t* rain;
} gui_data_t;

void DrawGUI(gui_data_t* data, buffer_callback callback, void* callback_data);

#endif
