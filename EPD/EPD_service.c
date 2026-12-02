/* Copyright (c) 2012 Nordic Semiconductor. All Rights Reserved.
 *
 * The information contained herein is property of Nordic Semiconductor ASA.
 * Terms and conditions of usage are described in detail in NORDIC
 * SEMICONDUCTOR STANDARD SOFTWARE LICENSE AGREEMENT.
 *
 * Licensees are granted free, non-transferable use of the information. NO
 * WARRANTY of ANY KIND is provided. This heading must NOT be removed from
 * the file.
 *
 */

#include "EPD_service.h"

#include <string.h>

#include "EPD_countdown.h"
#include "app_scheduler.h"
#include "ble_srv_common.h"
#include "main.h"
#include "nrf_delay.h"
#include "nrf_gpio.h"
#include "nrf_log.h"
#include "nrf_pwr_mgmt.h"
#include "sdk_macros.h"

#if defined(S112)
#define EPD_CFG_52811 {0x14, 0x13, 0x06, 0x05, 0x04, 0x03, 0x02, SSD1683_420_BWR, 0xFF, 0x12, 0x07}
#define EPD_CFG_52810 {0x14, 0x13, 0x12, 0x11, 0x10, 0x0F, 0x0E, 0x02, 0xFF, 0x0D, 0x02}
#else
#define EPD_CFG_DEFAULT {0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x03, 0x09, 0x03}
// #define EPD_CFG_DEFAULT {0x05, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x01, 0x07}
#endif

static epd_countdown_t countdown;
static gui_rain_forecast_t singapore_forecast;
static uint16_t completed_refreshes;

// Clock refresh policy: a full three-colour refresh on the hour and after any change
// from the portal; a black/white differential refresh for the other minutes.
enum { PARTIAL_UNTESTED = 0, PARTIAL_WORKING = 1, PARTIAL_DISABLED = 2 };
enum { PARTIAL_MIN_MS = 300, PARTIAL_MAX_MS = 12000 };
static uint8_t partial_variant = 4;  // 0: full every minute, 1: 90 C, 2: built-in sensor, 3: partial_temp,
                                     // 4: waveform table partial_lut (default)
static uint8_t partial_temp = 25;    // mode 3 waveform temperature, degrees C
static int8_t sensor_temp = -128;    // last built-in sensor reading, -128 = not read
static uint8_t partial_state;
static uint16_t partial_busy_ms;
static uint16_t partial_count;
static uint16_t full_count;
static uint32_t shown_minute;  // timestamp of the face now on the panel, 0 = unknown
static bool needs_full = true;

#define CLOCK_REFRESH_TAG 0xA0
static uint8_t stored_clock_refresh(const epd_config_t* config) {
    uint8_t value = config->clock_refresh;
    return (value & 0xF8) == CLOCK_REFRESH_TAG && (value & 0x07) <= 4 ? value & 0x07 : 4;
}

// Mode 4 waveform table for SSD1683 black/white mode (0x32, 227 bytes): five LUT blocks
// (LUTC, LUTBB, LUTWB, LUTBW, LUTWW) of six 7-byte rows {RP, A, B, C, D, SR_AB, SR_CD};
// each phase byte = VS << 6 | frames, VS 00 VSS, 01 VSH1 (black), 10 VSL (white).
// Then two reserved rows, FR (0x02 = 50 Hz) and two XON bytes. Layout: Waveshare
// EPD_4in2_V2 / Adafruit SSD1683_GRAY4_LUT. Only pixels that change are driven.
// Tested on this clock (2 Dec 2026): VSH1 drives to white and VSL to black (the opposite of
// GxEPD2's SSD1680 table), and pixels turning white need an extra phase to lose a grey trace.
enum { LUT_ROW = 7, LUT_BLOCK = 6 * LUT_ROW, LUT_SIZE = 227, LUT_FRAMES = 15, LUT_REPEAT = 2, LUT_WHITE_EXTRA = 30 };
static uint8_t partial_lut[LUT_SIZE];
static bool partial_lut_uploaded;

static void partial_lut_default(void) {
    // LUTC, LUTBB, LUTWB (black -> white: VSH1), LUTBW (white -> black: VSL), LUTWW
    static const uint8_t vs[5] = {0, 0, 1, 2, 0};
    memset(partial_lut, 0, sizeof(partial_lut));
    for (uint8_t block = 0; block < 5; block++) {
        uint8_t* row = &partial_lut[block * LUT_BLOCK];
        row[0] = LUT_REPEAT;
        row[1] = (uint8_t)(vs[block] << 6 | LUT_FRAMES);
        row[2] = (uint8_t)((block == 2 ? 1 << 6 : 0) | LUT_WHITE_EXTRA);  // extra phase, white only
        row[5] = 1;
        row[6] = 1;
    }
    partial_lut[224] = 0x02;
    partial_lut_uploaded = false;
}

static int16_t partial_waveform_temp(void) {
    switch (partial_variant) {
        case 2: return EPD_TEMP_SENSOR;
        case 3: return partial_temp;
        default: return 90;
    }
}

typedef struct {
    epd_model_t* epd;
    bool previous;
} epd_plane_t;

static void epd_write_plane(void* user, uint8_t* black, uint8_t* color, uint16_t x, uint16_t y, uint16_t w,
                            uint16_t h) {
    UNUSED_PARAMETER(color);
    epd_plane_t* plane = (epd_plane_t*)user;
    plane->epd->drv->write_plane(plane->epd, plane->previous, black, x, y, w, h);
}

static bool epd_use_partial(epd_model_t* epd, const epd_gui_update_event_t* event, bool is_clock, bool want_full) {
    uint32_t now = event->timestamp;
    return is_clock && !event->force && !want_full && partial_variant && partial_state != PARTIAL_DISABLED &&
           epd->drv->write_plane && epd->drv->refresh_bw && shown_minute && now > shown_minute &&
           now % 3600 != 0 && now / 3600 == shown_minute / 3600;
}

static uint32_t rle_decompress_from(const uint8_t* src, uint32_t src_len, uint32_t* src_pos, uint8_t* dst,
                                    uint32_t dst_len) {
    uint32_t dst_pos = 0;
    while (*src_pos < src_len && dst_pos < dst_len) {
        uint8_t control = src[*src_pos];  // peek, don't consume yet
        if (control & 0x80) {             // repeat run
            uint32_t count = (control & 0x7F) + 3;
            if (*src_pos + 1 >= src_len) break;    // need value byte
            if (dst_pos + count > dst_len) break;  // won't fit — retry later
            (*src_pos)++;                          // consume control
            (*src_pos)++;                          // consume value
            uint8_t value = src[*src_pos - 1];
            for (uint32_t j = 0; j < count; j++) dst[dst_pos++] = value;
        } else {  // literal run
            uint32_t count = control + 1;
            if (*src_pos + 1 + count > src_len) break;  // need all literal bytes
            if (dst_pos + count > dst_len) break;       // won't fit — retry later
            (*src_pos)++;                               // consume control
            for (uint32_t j = 0; j < count; j++) dst[dst_pos++] = src[(*src_pos)++];
        }
    }
    return dst_pos;
}

static void epd_gui_update(void* p_event_data, uint16_t event_size) {
    epd_gui_update_event_t* event = (epd_gui_update_event_t*)p_event_data;
    ble_epd_t* p_epd = event->p_epd;

    bool is_clock = p_epd->config.display_mode == MODE_CLOCK;
    EPD_GPIO_Init();
    epd_model_t* epd = epd_init((epd_model_id_t)p_epd->config.model_id);
    gui_data_t data = {
        .mode = (display_mode_t)p_epd->config.display_mode,
        .color = epd->color,
        .width = epd->width,
        .height = epd->height,
        .timestamp = event->timestamp,
        .voltage = EPD_ReadVoltage(),
        .week_start = p_epd->config.week_start,
        .countdown = &countdown.active,
        .rain = &singapore_forecast,
    };
    uint16_t dev_name_len = sizeof(data.ssid) - 1;
    if (!is_clock)
        sd_ble_gap_device_name_get((uint8_t*)data.ssid, &dev_name_len);

    // Read and clear the flag first, so a portal write during this refresh forces the next one.
    bool want_full = needs_full;
    needs_full = false;
    bool full = true;
    if (epd_use_partial(epd, event, is_clock, want_full) && (partial_variant != 4 || epd->drv->refresh_lut)) {
        // Previous plane: the face now on the panel. Current plane: the new face.
        // Both use the same battery, weather and countdown data, so only the time differs.
        epd_plane_t plane = {epd, true};
        data.timestamp = shown_minute;
        DrawGUI(&data, epd_write_plane, &plane);
        plane.previous = false;
        data.timestamp = event->timestamp;
        DrawGUI(&data, epd_write_plane, &plane);
        partial_busy_ms = partial_variant == 4 ? epd->drv->refresh_lut(epd, partial_lut)
                                               : epd->drv->refresh_bw(epd, partial_waveform_temp(), &sensor_temp);
        if (partial_busy_ms >= PARTIAL_MIN_MS && partial_busy_ms <= PARTIAL_MAX_MS) {
            partial_state = PARTIAL_WORKING;
            partial_count++;
            full = false;
        } else {
            // No usable mode 2 waveform: stop partial refresh and restore the face now.
            partial_state = PARTIAL_DISABLED;
            epd->drv->init(epd);
        }
    }
    if (full) {
        DrawGUI(&data, (buffer_callback)epd->drv->write_image, epd);
        epd->drv->refresh(epd);
        full_count++;
    }
    shown_minute = is_clock ? event->timestamp - event->timestamp % 60 : 0;
    epd->drv->sleep(epd);
    nrf_delay_ms(200);  // for sleep
    EPD_GPIO_Uninit();
    completed_refreshes++;

    app_feed_wdt();
}

/**@brief Function for handling the @ref BLE_GAP_EVT_CONNECTED event from the S110 SoftDevice.
 *
 * @param[in] p_epd     EPD Service structure.
 * @param[in] p_ble_evt Pointer to the event received from BLE stack.
 */
static void on_connect(ble_epd_t* p_epd, ble_evt_t* p_ble_evt) {
    p_epd->conn_handle = p_ble_evt->evt.gap_evt.conn_handle;
    EPD_GPIO_Init();
}

/**@brief Function for handling the @ref BLE_GAP_EVT_DISCONNECTED event from the S110 SoftDevice.
 *
 * @param[in] p_epd     EPD Service structure.
 * @param[in] p_ble_evt Pointer to the event received from BLE stack.
 */
static void on_disconnect(ble_epd_t* p_epd, ble_evt_t* p_ble_evt) {
    UNUSED_PARAMETER(p_ble_evt);
    p_epd->conn_handle = BLE_CONN_HANDLE_INVALID;
    epd_countdown_cancel_pending(&countdown);
    if (p_epd->epd) {
        p_epd->epd->drv->sleep(p_epd->epd);
        nrf_delay_ms(200);  // for sleep
    }
    EPD_GPIO_Uninit();
}

static void epd_update_display_mode(ble_epd_t* p_epd, display_mode_t mode) {
    if (p_epd->config.display_mode != mode) {
        p_epd->config.display_mode = mode;
        epd_config_write(&p_epd->config);
    }
}

static void epd_send_time(ble_epd_t* p_epd) {
    char buf[20] = {0};
    snprintf(buf, 20, "t=%" PRIu32, timestamp());
    ble_epd_string_send(p_epd, (uint8_t*)buf, strlen(buf));
}

static void epd_send_mtu(ble_epd_t* p_epd) {
    char buf[20] = {0};
    snprintf(buf, sizeof(buf), "mtu=%d rle=1", p_epd->max_data_len);
    ble_epd_string_send(p_epd, (uint8_t*)buf, strlen(buf));
}

static void epd_service_on_write(ble_epd_t* p_epd, uint8_t* p_data, uint16_t length) {
    NRF_LOG_DEBUG("[EPD]: on_write LEN=%d\n", length);
    NRF_LOG_HEXDUMP_DEBUG(p_data, length);
    if (p_data == NULL || length <= 0) return;
    if (p_data[0] != EPD_CMD_GET_SG_STATUS && !(p_data[0] == EPD_CMD_CLOCK_REFRESH && length == 1)) {
        needs_full = true;
        if (p_data[0] < EPD_CMD_SET_TIME || p_data[0] >= EPD_CMD_WRITE_IMAGE) shown_minute = 0;
    }

    switch (p_data[0]) {
        case EPD_CMD_SET_PINS:
            if (length < 8) return;

            p_epd->config.mosi_pin = p_data[1];
            p_epd->config.sclk_pin = p_data[2];
            p_epd->config.cs_pin = p_data[3];
            p_epd->config.dc_pin = p_data[4];
            p_epd->config.rst_pin = p_data[5];
            p_epd->config.busy_pin = p_data[6];
            p_epd->config.bs_pin = p_data[7];
            if (length > 8) p_epd->config.en_pin = p_data[8];
            epd_config_write(&p_epd->config);

            EPD_GPIO_Uninit();
            EPD_GPIO_Load(&p_epd->config);
            EPD_GPIO_Init();
            break;

        case EPD_CMD_INIT:
            p_epd->epd = epd_init((epd_model_id_t)(length > 1 ? p_data[1] : p_epd->config.model_id));
            if (p_epd->epd->id != p_epd->config.model_id) {
                p_epd->config.model_id = p_epd->epd->id;
                epd_config_write(&p_epd->config);
            }
            epd_send_mtu(p_epd);
            epd_send_time(p_epd);
            break;

        case EPD_CMD_CLEAR:
            epd_update_display_mode(p_epd, MODE_PICTURE);
            if (p_epd->epd) {
                p_epd->epd->drv->init(p_epd->epd);
                p_epd->epd->drv->clear(p_epd->epd, length > 1 ? p_data[1] : true);
            }
            break;

        case EPD_CMD_SEND_COMMAND:
            if (length < 2) return;
            EPD_WriteCmd(p_data[1]);
            break;

        case EPD_CMD_SEND_DATA:
            EPD_WriteData(&p_data[1], length - 1);
            break;

        case EPD_CMD_REFRESH:
            epd_update_display_mode(p_epd, MODE_PICTURE);
            if (p_epd->epd) p_epd->epd->drv->refresh(p_epd->epd);
            break;

        case EPD_CMD_SLEEP:
            if (p_epd->epd) p_epd->epd->drv->sleep(p_epd->epd);
            break;

        case EPD_CMD_SET_TIME: {
            if (length < 5) return;

            NRF_LOG_DEBUG("time: %02x %02x %02x %02x\n", p_data[1], p_data[2], p_data[3], p_data[4]);
            if (length > 5) NRF_LOG_DEBUG("timezone: %d\n", (int8_t)p_data[5]);

            uint32_t timestamp = (p_data[1] << 24) | (p_data[2] << 16) | (p_data[3] << 8) | p_data[4];
            timestamp += (length > 5 ? (int8_t)p_data[5] : 8) * 60 * 60;  // timezone
            set_timestamp(timestamp);
            epd_update_display_mode(p_epd, length > 6 ? (display_mode_t)p_data[6] : MODE_CALENDAR);
            ble_epd_on_timer(p_epd, timestamp, true);
        } break;

        case EPD_CMD_SET_WEEK_START:
            if (length < 2) return;
            if (p_data[1] < 7 && p_data[1] != p_epd->config.week_start) {
                p_epd->config.week_start = p_data[1];
                epd_config_write(&p_epd->config);
            }
            break;

        case EPD_CMD_SET_COUNTDOWN:
            epd_countdown_receive(&countdown, &p_data[1], length - 1);
            break;

        case EPD_CMD_SET_SG_FORECAST: {
            enum { RAIN_LENGTH = 3 + SG_FORECAST_DAYS, WEATHER_LENGTH = RAIN_LENGTH + 5 };
            if ((length != 6 && length != RAIN_LENGTH && length != WEATHER_LENGTH) ||
                !(p_data[1] || p_data[2])) return;
            uint8_t count = length == 6 ? 3 : SG_FORECAST_DAYS;
            for (uint8_t i = 0; i < count; ++i) {
                if (p_data[i + 3] > 100 && p_data[i + 3] != SG_FORECAST_MISSING) return;
            }
            if (length == WEATHER_LENGTH) {
                const uint8_t* reading = &p_data[RAIN_LENGTH];
                int8_t temperature = (int8_t)reading[0];
                if (temperature < -40 || temperature > 60) return;
                uint32_t measured = (uint32_t)reading[1] << 24 | (uint32_t)reading[2] << 16 |
                                    (uint32_t)reading[3] << 8 | reading[4];
                if (!measured || measured / 86400 != ((uint16_t)p_data[1] << 8 | p_data[2])) return;
                singapore_forecast.temperature_c = temperature;
                singapore_forecast.temperature_time = measured;
            }
            singapore_forecast.first_day = (uint16_t)p_data[1] << 8 | p_data[2];
            memset(singapore_forecast.precipitation, SG_FORECAST_MISSING, SG_FORECAST_DAYS);
            memcpy(singapore_forecast.precipitation, &p_data[3], count);
        } break;

        case EPD_CMD_GET_SG_STATUS: {
            if (length != 1) return;
            uint32_t target = countdown.active.target;
            uint16_t first_day = singapore_forecast.first_day;
            uint8_t status[] = {'S', 'G', '3', 0, target >> 24, target >> 16, target >> 8,
                                target, first_day >> 8, first_day, 0, 0, 0, 0, 0, 0, 0,
                                singapore_forecast.temperature_time ? (uint8_t)singapore_forecast.temperature_c : 127,
                                completed_refreshes >> 8, completed_refreshes};
            memcpy(&status[10], singapore_forecast.precipitation, SG_FORECAST_DAYS);
            ble_epd_string_send(p_epd, status, sizeof(status));
        } break;

        case EPD_CMD_CLOCK_REFRESH: {
            // 0x26: report. 0x26 <mode>: set mode 0 (full every minute), 1 (90 C), 2 (built-in sensor),
            // 4 (waveform table). 0x26 3 <temp>: partial refresh with the waveform for <temp> C (0..100).
            if (length > 3) return;
            if (length >= 2) {
                if (p_data[1] > 4 || (p_data[1] == 3) != (length == 3)) return;
                if (length == 3 && p_data[2] > 100) return;
                partial_variant = p_data[1];
                if (length == 3) partial_temp = p_data[2];
                partial_state = PARTIAL_UNTESTED;
                if (p_epd->config.clock_refresh != (CLOCK_REFRESH_TAG | partial_variant) ||
                    p_epd->config.clock_refresh_temp != partial_temp) {
                    p_epd->config.clock_refresh = CLOCK_REFRESH_TAG | partial_variant;
                    p_epd->config.clock_refresh_temp = partial_temp;
                    epd_config_write(&p_epd->config);
                }
            }
            uint8_t status[] = {'S', 'P', '3', partial_variant, partial_state, partial_busy_ms >> 8, partial_busy_ms,
                                partial_count >> 8, partial_count, full_count >> 8, full_count,
                                partial_temp, (uint8_t)sensor_temp, partial_lut_uploaded};
            ble_epd_string_send(p_epd, status, sizeof(status));
        } break;

        case EPD_CMD_CLOCK_LUT: {
            // 0x27 <offset> <bytes...>: write into the mode 4 table (RAM only, default after restart).
            // 0x27 0xFF: restore the built-in table. Any write resets the partial state to untested.
            if (length < 2) return;
            if (p_data[1] == 0xFF && length == 2) {
                partial_lut_default();
            } else {
                uint16_t start = p_data[1], count = length - 2;
                if (count == 0 || start + count > LUT_SIZE) return;
                memcpy(&partial_lut[start], &p_data[2], count);
                partial_lut_uploaded = true;
            }
            partial_state = PARTIAL_UNTESTED;
        } break;

        case EPD_CMD_WRITE_IMAGE: {
            if (length < 3) return;

            // BIT 0: black/red, BIT 1: begin, BIT 2: rle
            bool black = (p_data[1] & 0x01) == 0;
            bool begin = (p_data[1] & 0x02) != 0;
            bool rle = (p_data[1] & 0x04) != 0;

            uint16_t data_len = length - 2;
            uint8_t rle_out[UINT8_MAX];
            uint32_t src_pos = 0;

            if (rle) {
                while (src_pos < data_len) {
                    app_feed_wdt();
                    uint32_t out_len = rle_decompress_from(&p_data[2], data_len, &src_pos, rle_out, sizeof(rle_out));
                    if (out_len == 0) break;
                    if (p_epd->epd) p_epd->epd->drv->write_ram(p_epd->epd, begin, black, rle_out, (uint16_t)out_len);
                    begin = false;
                }
            } else {
                if (p_epd->epd) p_epd->epd->drv->write_ram(p_epd->epd, begin, black, &p_data[2], data_len);
            }
        } break;

        case EPD_CMD_SET_CONFIG:
            if (length < 2) return;
            memcpy(&p_epd->config, &p_data[1], (length - 1 > EPD_CONFIG_SIZE) ? EPD_CONFIG_SIZE : length - 1);
            epd_config_write(&p_epd->config);
            break;

        case EPD_CMD_SYS_SLEEP:
            sleep_mode_enter();
            break;

        case EPD_CMD_SYS_RESET:
#if defined(S112)
            nrf_pwr_mgmt_shutdown(NRF_PWR_MGMT_SHUTDOWN_RESET);
#else
            NVIC_SystemReset();
#endif
            break;

        case EPD_CMD_CFG_ERASE:
            epd_config_clear(&p_epd->config);
            nrf_delay_ms(100);  // required
            NVIC_SystemReset();
            break;

        default:
            break;
    }
}

/**@brief Function for handling the @ref BLE_GATTS_EVT_WRITE event from the S110 SoftDevice.
 *
 * @param[in] p_epd     EPD Service structure.
 * @param[in] p_ble_evt Pointer to the event received from BLE stack.
 */
static void on_write(ble_epd_t* p_epd, ble_evt_t* p_ble_evt) {
    ble_gatts_evt_write_t* p_evt_write = &p_ble_evt->evt.gatts_evt.params.write;

    if ((p_evt_write->handle == p_epd->char_handles.cccd_handle) && (p_evt_write->len == 2)) {
        if (ble_srv_is_notification_enabled(p_evt_write->data)) {
            NRF_LOG_DEBUG("notification enabled\n");
            p_epd->is_notification_enabled = true;
            static uint16_t length = sizeof(epd_config_t);
            NRF_LOG_DEBUG("send epd config\n");
            uint32_t err_code = ble_epd_string_send(p_epd, (uint8_t*)&p_epd->config, length);
            if (err_code != NRF_ERROR_INVALID_STATE) APP_ERROR_CHECK(err_code);
        } else {
            p_epd->is_notification_enabled = false;
        }
    } else if (p_evt_write->handle == p_epd->char_handles.value_handle) {
        epd_service_on_write(p_epd, p_evt_write->data, p_evt_write->len);
    } else {
        // Do Nothing. This event is not relevant for this service.
    }
}

#if defined(S112)
void ble_epd_evt_handler(ble_evt_t const* p_ble_evt, void* p_context) {
    if (p_context == NULL || p_ble_evt == NULL) return;

    ble_epd_t* p_epd = (ble_epd_t*)p_context;
    ble_epd_on_ble_evt(p_epd, (ble_evt_t*)p_ble_evt);
}
#endif

void ble_epd_on_ble_evt(ble_epd_t* p_epd, ble_evt_t* p_ble_evt) {
    if ((p_epd == NULL) || (p_ble_evt == NULL)) {
        return;
    }

    switch (p_ble_evt->header.evt_id) {
        case BLE_GAP_EVT_CONNECTED:
            on_connect(p_epd, p_ble_evt);
            break;

        case BLE_GAP_EVT_DISCONNECTED:
            on_disconnect(p_epd, p_ble_evt);
            break;

        case BLE_GATTS_EVT_WRITE:
            on_write(p_epd, p_ble_evt);
            break;

        default:
            // No implementation needed.
            break;
    }
}

static uint32_t epd_service_init(ble_epd_t* p_epd) {
    ble_uuid_t ble_uuid = {0};
    ble_uuid128_t base_uuid = BLE_UUID_EPD_SVC_BASE;
    ble_add_char_params_t add_char_params;
    uint8_t app_version[] = APP_VERSION;

    VERIFY_SUCCESS(sd_ble_uuid_vs_add(&base_uuid, &ble_uuid.type));

    ble_uuid.type = ble_uuid.type;
    ble_uuid.uuid = BLE_UUID_EPD_SVC;
    VERIFY_SUCCESS(sd_ble_gatts_service_add(BLE_GATTS_SRVC_TYPE_PRIMARY, &ble_uuid, &p_epd->service_handle));

    memset(&add_char_params, 0, sizeof(add_char_params));
    add_char_params.uuid = BLE_UUID_EPD_CHAR;
    add_char_params.uuid_type = ble_uuid.type;
    add_char_params.max_len = BLE_EPD_MAX_DATA_LEN;
    add_char_params.init_len = sizeof(uint8_t);
    add_char_params.is_var_len = true;
    add_char_params.char_props.notify = 1;
    add_char_params.char_props.write = 1;
    add_char_params.char_props.write_wo_resp = 1;
    add_char_params.read_access = SEC_OPEN;
    add_char_params.write_access = SEC_OPEN;
    add_char_params.cccd_write_access = SEC_OPEN;

    VERIFY_SUCCESS(characteristic_add(p_epd->service_handle, &add_char_params, &p_epd->char_handles));

    memset(&add_char_params, 0, sizeof(add_char_params));
    add_char_params.uuid = BLE_UUID_APP_VER;
    add_char_params.uuid_type = ble_uuid.type;
    add_char_params.max_len = sizeof(app_version) - 1;
    add_char_params.init_len = sizeof(app_version) - 1;
    add_char_params.p_init_value = app_version;
    add_char_params.char_props.read = 1;
    add_char_params.read_access = SEC_OPEN;

    VERIFY_SUCCESS(characteristic_add(p_epd->service_handle, &add_char_params, &p_epd->app_ver_handles));

    uint8_t capabilities[] = {'S', 'G', '3'};
    ble_gatts_char_handles_t capability_handles;
    add_char_params.uuid = BLE_UUID_SG_WEATHER_CAPABILITY;
    add_char_params.max_len = sizeof(capabilities);
    add_char_params.init_len = sizeof(capabilities);
    add_char_params.p_init_value = capabilities;
    return characteristic_add(p_epd->service_handle, &add_char_params, &capability_handles);
}

void ble_epd_sleep_prepare(ble_epd_t* p_epd) {
    // Turn off led
    EPD_LED_OFF();
    // Prepare wakeup pin
    if (p_epd->config.wakeup_pin != 0xFF) {
        nrf_gpio_cfg_sense_input(p_epd->config.wakeup_pin, NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_SENSE_HIGH);
    }
}

uint32_t ble_epd_init(ble_epd_t* p_epd) {
    if (p_epd == NULL) return NRF_ERROR_NULL;

    // Initialize the service structure.
    p_epd->max_data_len = BLE_EPD_MAX_DATA_LEN;
    p_epd->conn_handle = BLE_CONN_HANDLE_INVALID;
    p_epd->is_notification_enabled = false;

    epd_config_init(&p_epd->config);
    epd_config_read(&p_epd->config);

    // write default config
    if (epd_config_empty(&p_epd->config)) {
#if defined(S112)
        if (NRF_FICR->INFO.PART == 0x52810) {
            uint8_t cfg[] = EPD_CFG_52810;
            memcpy(&p_epd->config, cfg, sizeof(cfg));
        } else {
            uint8_t cfg[] = EPD_CFG_52811;
            memcpy(&p_epd->config, cfg, sizeof(cfg));
        }
#else
        uint8_t cfg[] = EPD_CFG_DEFAULT;
        memcpy(&p_epd->config, cfg, sizeof(cfg));
#endif
        if (p_epd->config.display_mode == 0xFF) p_epd->config.display_mode = MODE_CALENDAR;
        if (p_epd->config.week_start == 0xFF) p_epd->config.week_start = 0;
        epd_config_write(&p_epd->config);
    }

    partial_lut_default();
    partial_variant = stored_clock_refresh(&p_epd->config);
    partial_temp = p_epd->config.clock_refresh_temp <= 100 ? p_epd->config.clock_refresh_temp : 25;

    // load config
    EPD_GPIO_Load(&p_epd->config);

    // blink LED on start
    EPD_LED_BLINK();

    // Add the service.
    return epd_service_init(p_epd);
}

uint32_t ble_epd_string_send(ble_epd_t* p_epd, uint8_t* p_string, uint16_t length) {
    if ((p_epd->conn_handle == BLE_CONN_HANDLE_INVALID) || (!p_epd->is_notification_enabled))
        return NRF_ERROR_INVALID_STATE;
    if (length > p_epd->max_data_len) return NRF_ERROR_INVALID_PARAM;

    ble_gatts_hvx_params_t hvx_params;

    memset(&hvx_params, 0, sizeof(hvx_params));

    hvx_params.handle = p_epd->char_handles.value_handle;
    hvx_params.p_data = p_string;
    hvx_params.p_len = &length;
    hvx_params.type = BLE_GATT_HVX_NOTIFICATION;

    return sd_ble_gatts_hvx(p_epd->conn_handle, &hvx_params);
}

void ble_epd_on_timer(ble_epd_t* p_epd, uint32_t timestamp, bool force_update) {
    // Clock mode redraws on each minute boundary; epd_gui_update chooses full or partial.
    if (force_update || (p_epd->config.display_mode == MODE_CALENDAR && timestamp % 86400 == 0) ||
        (p_epd->config.display_mode == MODE_CLOCK && timestamp % 60 == 0)) {
        epd_gui_update_event_t event = {p_epd, timestamp, force_update};
        app_sched_event_put(&event, sizeof(epd_gui_update_event_t), epd_gui_update);
    }
}
