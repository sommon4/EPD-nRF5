#include "EPD_driver.h"

bool SSD16xx_ReadBusy(epd_model_t* epd) { return EPD_ReadBusy(); }

static void SSD16xx_WaitBusy(uint16_t timeout) { EPD_WaitBusy(true, timeout); }

static void SSD16xx_Update(uint8_t seq) {
    EPD_Write(SSD16xx_DISP_CTRL2, seq);
    EPD_WriteCmd(SSD16xx_MASTER_ACTIVATE);
}

int8_t SSD16xx_ReadTemp(epd_model_t* epd) {
    SSD16xx_Update(0xB1);
    SSD16xx_WaitBusy(500);
    EPD_WriteCmd(SSD16xx_TSENSOR_READ);
    return (int8_t)EPD_ReadByte();
}

static void SSD16xx_SetWindow(epd_model_t* epd, uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
    EPD_Write(SSD16xx_ENTRY_MODE, 0x03);  // set ram entry mode: x increase, y increase
    switch (epd->ic) {
        case DRV_IC_SSD1677:
            EPD_Write(SSD16xx_RAM_XPOS, x % 256, x / 256, (x + w - 1) % 256, (x + w - 1) / 256);
            EPD_Write(SSD16xx_RAM_XCOUNT, x % 256, x / 256);
            break;
        default:
            EPD_Write(SSD16xx_RAM_XPOS, x / 8, (x + w - 1) / 8);
            EPD_Write(SSD16xx_RAM_YPOS, y % 256, y / 256, (y + h - 1) % 256, (y + h - 1) / 256);
            EPD_Write(SSD16xx_RAM_XCOUNT, x / 8);
            break;
    }
    EPD_Write(SSD16xx_RAM_YPOS, y % 256, y / 256, (y + h - 1) % 256, (y + h - 1) / 256);
    EPD_Write(SSD16xx_RAM_YCOUNT, y % 256, y / 256);
}

void SSD16xx_Init(epd_model_t* epd) {
    EPD_Reset(true, 10);

    EPD_WriteCmd(SSD16xx_SW_RESET);
    SSD16xx_WaitBusy(200);

    uint8_t border_waveform = 0x01;
    if (epd->ic == DRV_IC_SSD1683) {
        // SSD1683 400 x 300 BWR full-refresh configuration.
        // Reference: Good Display GDEY042Z98 and its GxEPD2 driver.
        uint16_t gate_end = epd->height - 1;
        EPD_Write(SSD16xx_GDO_CTR, (uint8_t)gate_end, (uint8_t)(gate_end >> 8), 0x00);
        border_waveform = 0x05;
    }
    EPD_Write(SSD16xx_BORDER_CTRL, border_waveform);
    EPD_Write(SSD16xx_TSENSOR_CTRL, 0x80);

    SSD16xx_SetWindow(epd, 0, 0, epd->width, epd->height);
}

static void SSD16xx_Refresh(epd_model_t* epd) {
    uint8_t control = epd->color == COLOR_BWR ? 0x80 : 0x40;
    if (epd->ic == DRV_IC_SSD1683) control = 0x00;
    EPD_Write(SSD16xx_DISP_CTRL1, control, 0x00);

    EPD_DEBUG("refresh begin");
    if (epd->ic != DRV_IC_SSD1683) EPD_DEBUG("temperature: %d", SSD16xx_ReadTemp(epd));
    SSD16xx_Update(0xF7);
    if (epd->ic == DRV_IC_SSD1683) delay(2);
    SSD16xx_WaitBusy(UINT16_MAX);
    EPD_DEBUG("refresh end");
    SSD16xx_SetWindow(epd, 0, 0, epd->width, epd->height);  // DO NOT REMOVE!
}

void SSD16xx_Clear(epd_model_t* epd, bool refresh) {
    uint32_t ram_bytes = ((epd->width + 7) / 8) * epd->height;

    SSD16xx_SetWindow(epd, 0, 0, epd->width, epd->height);

    EPD_FillRAM(SSD16xx_WRITE_RAM1, 0xFF, ram_bytes);
    if (epd->ic == DRV_IC_SSD1683) SSD16xx_SetWindow(epd, 0, 0, epd->width, epd->height);
    EPD_FillRAM(SSD16xx_WRITE_RAM2, epd->ic == DRV_IC_SSD1683 ? 0x00 : 0xFF, ram_bytes);

    if (refresh) SSD16xx_Refresh(epd);
}

void SSD16xx_WriteImage(epd_model_t* epd, uint8_t* black, uint8_t* color, uint16_t x, uint16_t y, uint16_t w,
                        uint16_t h) {
    uint16_t wb = (w + 7) / 8;  // width bytes, bitmaps are padded
    x -= x % 8;                 // byte boundary
    w = wb * 8;                 // byte boundary
    if (x + w > epd->width || y + h > epd->height) return;

    SSD16xx_SetWindow(epd, x, y, w, h);
    EPD_WriteCmd(SSD16xx_WRITE_RAM1);
    for (uint16_t i = 0; i < h; i++) {
        for (uint16_t j = 0; j < w / 8; j++) EPD_WriteByte(black ? black[j + i * wb] : 0xFF);
    }
    const bool invert_red = epd->ic == DRV_IC_SSD1683;
    if (invert_red) SSD16xx_SetWindow(epd, x, y, w, h);
    EPD_WriteCmd(SSD16xx_WRITE_RAM2);
    for (uint16_t i = 0; i < h; i++) {
        for (uint16_t j = 0; j < w / 8; j++) {
            if (epd->color == COLOR_BWR) {
                uint8_t pixel = color ? color[j + i * wb] : 0xFF;
                EPD_WriteByte(invert_red ? (uint8_t)~pixel : pixel);
            } else {
                EPD_WriteByte(black ? black[j + i * wb] : 0xFF);
            }
        }
    }
}

void SSD16xx_WriteRam(epd_model_t* epd, bool begin, bool black, uint8_t* data, uint8_t len) {
    bool invert_red = epd->ic == DRV_IC_SSD1683 && !black;
    if (begin && (black || invert_red)) SSD16xx_SetWindow(epd, 0, 0, epd->width, epd->height);
    if (begin) {
        if (epd->color == COLOR_BWR)
            EPD_WriteCmd(black ? SSD16xx_WRITE_RAM1 : SSD16xx_WRITE_RAM2);
        else
            EPD_WriteCmd(SSD16xx_WRITE_RAM1);
    }
    if (invert_red) {
        uint8_t native_red[UINT8_MAX];
        for (uint8_t i = 0; i < len; i++) native_red[i] = (uint8_t)~data[i];
        EPD_WriteData(native_red, len);
    } else {
        EPD_WriteData(data, len);
    }
}

// Raw black/white plane for differential (display mode 2) refresh on SSD1683 BWR.
// In mode 2 the controller uses RAM1 as the new image and RAM2 as the image now on
// the panel. Both use 1 = white. Pixels that are equal in both planes are not driven.
// Reference: GxEPD2 GxEPD2_420c_GDEY042Z98 (writeImageToCurrent / writeImageToPrevious).
static void SSD16xx_WritePlane(epd_model_t* epd, bool previous, uint8_t* black, uint16_t x, uint16_t y, uint16_t w,
                               uint16_t h) {
    if (epd->ic != DRV_IC_SSD1683) return;
    uint16_t wb = (w + 7) / 8;
    x -= x % 8;
    w = wb * 8;
    if (x + w > epd->width || y + h > epd->height) return;

    SSD16xx_SetWindow(epd, x, y, w, h);
    EPD_WriteCmd(previous ? SSD16xx_WRITE_RAM2 : SSD16xx_WRITE_RAM1);
    for (uint16_t i = 0; i < h; i++) {
        for (uint16_t j = 0; j < wb; j++) EPD_WriteByte(black ? black[j + i * wb] : 0xFF);
    }
}

// Black/white differential refresh with the factory mode 2 waveform (0x22 = 0xDC:
// clock on, analog on, load LUT, display mode 2, display). Red is not available.
// The controller picks the mode 2 waveform by the value in the temperature register:
// either the built-in sensor (temp == EPD_TEMP_SENSOR, via 0xB1) or a fixed value.
// GxEPD2 uses 90 C (0x5A) on GDEY042Z98 and measured about 1.46 s.
// Returns the BUSY time in ms.
static uint16_t SSD16xx_RefreshBW(epd_model_t* epd, int16_t temp, int8_t* sensor) {
    if (epd->ic != DRV_IC_SSD1683) return 0;
    SSD16xx_SetWindow(epd, 0, 0, epd->width, epd->height);
    EPD_Write(SSD16xx_DISP_CTRL1, 0x00, 0x00);
    if (temp == EPD_TEMP_SENSOR) {
        SSD16xx_Update(0xB1);  // load temperature from the built-in sensor
        SSD16xx_WaitBusy(500);
        // Do not read the value back (0x1B): on this panel the read made the next
        // 0xDC refresh end after 96 ms with no change (SG3Q test, 2 Dec 2026).
        (void)sensor;
    } else {
        // First byte = whole degrees C (two's complement), second byte = fraction (GxEPD2: 0x5A, 0x00 = 90 C).
        EPD_Write(SSD16xx_TSENSOR_WRITE, (uint8_t)(int8_t)temp, 0x00);
    }
    SSD16xx_Update(0xDC);
    delay(2);
    uint16_t busy_ms = 2 + EPD_TimeBusy(30000);
    SSD16xx_SetWindow(epd, 0, 0, epd->width, epd->height);
    return busy_ms;
}

// Black/white differential refresh with a waveform table from the host.
// 0xB1 first loads the panel's own temperature, waveform and voltages from OTP;
// 0x32 then replaces only the 227-byte table (WS 0-226), so the factory VCOM and
// source voltages stay. 0x22 = 0xCF: clock, analog, display in black/white mode
// with the table in the register (no OTP load), then analog and oscillator off.
// In black/white mode RAM 0x26 (old image) and RAM 0x24 (new image) select the
// LUT per pixel: 00 LUTBB, 01 LUTWB, 10 LUTBW, 11 LUTWW (SSD1683 Table 6-5).
static uint16_t SSD16xx_RefreshLUT(epd_model_t* epd, const uint8_t* lut) {
    if (epd->ic != DRV_IC_SSD1683 || !lut) return 0;
    SSD16xx_SetWindow(epd, 0, 0, epd->width, epd->height);
    EPD_Write(SSD16xx_DISP_CTRL1, 0x00, 0x00);
    SSD16xx_Update(0xB1);
    SSD16xx_WaitBusy(500);
    EPD_WriteCmd(SSD16xx_WRITE_LUT);
    for (uint16_t i = 0; i < 227; i++) EPD_WriteByte(lut[i]);
    SSD16xx_Update(0xCF);
    delay(2);
    uint16_t busy_ms = 2 + EPD_TimeBusy(30000);
    SSD16xx_SetWindow(epd, 0, 0, epd->width, epd->height);
    return busy_ms;
}

void SSD16xx_Sleep(epd_model_t* epd) {
    EPD_Write(SSD16xx_SLEEP_MODE, epd->ic == DRV_IC_SSD1683 ? 0x11 : 0x01);
    delay(100);
}

static const epd_driver_t epd_drv_ssd16xx = {
    .init = SSD16xx_Init,
    .clear = SSD16xx_Clear,
    .write_image = SSD16xx_WriteImage,
    .write_ram = SSD16xx_WriteRam,
    .refresh = SSD16xx_Refresh,
    .sleep = SSD16xx_Sleep,
    .read_temp = SSD16xx_ReadTemp,
    .read_busy = SSD16xx_ReadBusy,
    .write_plane = SSD16xx_WritePlane,
    .refresh_bw = SSD16xx_RefreshBW,
    .refresh_lut = SSD16xx_RefreshLUT,
};

// SSD1619 400x300 Black/White/Red
const epd_model_t epd_ssd1619_420_bwr = {SSD1619_420_BWR, COLOR_BWR, &epd_drv_ssd16xx, DRV_IC_SSD1619, 400, 300};
// SSD1619 400x300 Black/White
const epd_model_t epd_ssd1619_420_bw = {SSD1619_420_BW, COLOR_BW, &epd_drv_ssd16xx, DRV_IC_SSD1619, 400, 300};
// SSD1677 880x528 Black/White/Red
const epd_model_t epd_ssd1677_750_bwr = {SSD1677_750_HD_BWR, COLOR_BWR, &epd_drv_ssd16xx, DRV_IC_SSD1677, 880, 528};
// SSD1677 880x528 Black/White
const epd_model_t epd_ssd1677_750_bw = {SSD1677_750_HD_BW, COLOR_BW, &epd_drv_ssd16xx, DRV_IC_SSD1677, 880, 528};

// SSD1683 400 x 300 black/white/red, model ID reported by epdiy firmware.
const epd_model_t epd_ssd1683_420_bwr = {SSD1683_420_BWR, COLOR_BWR, &epd_drv_ssd16xx, DRV_IC_SSD1683, 400, 300};
