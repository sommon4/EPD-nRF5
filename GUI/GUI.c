#include "GUI.h"

#include <stdio.h>
#include <time.h>

#include "Lunar.h"
#include "fonts.h"

#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))
#define GFX_printf_styled(gfx, fg, bg, font, ...) \
    GFX_setTextColor(gfx, fg, bg);                \
    GFX_setFont(gfx, font);                       \
    GFX_printf(gfx, __VA_ARGS__);

// height to use larger layout
#define large_layout(data) ((data)->height >= 400)

static const char* const weekdays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char* const weekdays_full[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char* const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static const char* const zodiac[] = {"Monkey", "Rooster", "Dog", "Pig", "Rat", "Ox",
                                    "Tiger", "Rabbit", "Dragon", "Snake", "Horse", "Goat"};
// Short labels for the small cells in the monthly calendar.
static const char* const calendar_terms[] = {
    "MinCold", "MajCold", "Spring", "Rain", "Insects", "Spr Eqx",
    "Qingm.", "Gr Rain", "Summer", "Gr Full", "Gr Ear", "Sum Sol",
    "MinHeat", "MajHeat", "Autumn", "EndHeat", "Wht Dew", "Aut Eqx",
    "Cld Dew", "Frost", "Winter", "Min Snw", "Maj Snw", "Win Sol",
};

typedef struct {
    uint8_t month;
    uint8_t day;
    char name[10];
} Festival;

static const Festival festivals[] = {
    {1, 1, "NewYear"},  {2, 14, "Val Day"}, {3, 8, "Women"},  {3, 12, "TreeDay"},  {4, 1, "AprFool"},
    {5, 1, "Labour"},  {5, 4, "Youth"},  {6, 1, "Childrn"},  {7, 1, "CPC Day"},   {8, 1, "ArmyDay"},
    {9, 10, "Teacher"}, {10, 1, "China"}, {10, 31, "Hallow"}, {12, 24, "XmasEve"}, {12, 25, "Xmas"},
};

static const Festival festivals_lunar[] = {
    {1, 1, "Lunar NY"},    {1, 15, "Lantern"}, {2, 2, "Dragon"},  {5, 5, "DragonB"},  {7, 7, "Qixi"}, {7, 15, "Ghost"},
    {8, 15, "MidAut"}, {9, 9, "Double9"},  {10, 1, "Hanyi"}, {12, 8, "Laba"}, {12, 30, "LNY Eve"},
};

// 放假和调休数据，每年更新
#define HOLIDAY_YEAR 2026
static const uint16_t holidays[] = {
    0x0101, 0x0102, 0x0103, 0x1104, 0x120E, 0x020F, 0x0210, 0x0211, 0x0212, 0x0213, 0x0214, 0x0215, 0x0216,
    0x0217, 0x121C, 0x0404, 0x0405, 0x0406, 0x0501, 0x0502, 0x0503, 0x0504, 0x0505, 0x1509, 0x0613, 0x0614,
    0x0615, 0x0919, 0x091A, 0x091B, 0x1914, 0x0A01, 0x0A02, 0x0A03, 0x0A04, 0x0A05, 0x0A06, 0x0A07, 0x1A0A,
};

static bool GetHoliday(uint8_t mon, uint8_t day, bool* work) {
    for (uint8_t i = 0; i < ARRAY_SIZE(holidays); i++) {
        if (((holidays[i] >> 8) & 0xF) == mon && (holidays[i] & 0xFF) == day) {
            *work = ((holidays[i] >> 12) & 0xF) > 0;
            return true;
        }
    }
    return false;
}

static bool GetFestival(uint16_t year, uint8_t mon, uint8_t day, uint8_t week, struct Lunar_Date* Lunar,
                        char* festival) {
    // 农历节日
    for (uint8_t i = 0; i < ARRAY_SIZE(festivals_lunar); i++) {
        if (Lunar->Month == festivals_lunar[i].month && Lunar->Date == festivals_lunar[i].day) {
            strcpy(festival, festivals_lunar[i].name);
            return true;
        }
    }

    // 除夕：春节前一天（12/29 或 12/30），12/30 已在上面判断
    if (Lunar->Month == 12 && Lunar->Date == 29) {
        struct Lunar_Date nextLunar;
        struct devtm tm = {year, mon, day, 0, 0, 0, week};
        transformTime(transformTimeStruct(&tm) + 86400, &tm);
        LUNAR_SolarToLunar(&nextLunar, tm.tm_year + YEAR0, tm.tm_mon + 1, tm.tm_mday);
        if (nextLunar.Month == 1 && nextLunar.Date == 1) {
            strcpy(festival, "LNY Eve");
            return true;
        }
    }
    // 母亲节: 五月第二个星期日
    if (mon == 5 && week == 0 && day >= 8 && day <= 14) {
        strcpy(festival, "Mothers");
        return true;
    }
    // 父亲节: 六月第三个星期日
    if (mon == 6 && week == 0 && day >= 15 && day <= 21) {
        strcpy(festival, "Fathers");
        return true;
    }
    // 感恩节：十一月第四个星期四
    if (mon == 11 && week == 4 && day >= 22 && day <= 28) {
        strcpy(festival, "Thanks");
        return true;
    }

    // 公历节日
    for (uint8_t i = 0; i < ARRAY_SIZE(festivals); i++) {
        if (mon == festivals[i].month && day == festivals[i].day) {
            strcpy(festival, festivals[i].name);
            return true;
        }
    }

    // 二十四节气
    uint8_t JQdate;
    if (GetJieQi(year, mon, day, &JQdate) && JQdate == day) {
        uint8_t JQ = (mon - 1) * 2;
        if (day >= 15) JQ++;
        strcpy(festival, calendar_terms[JQ]);

        return true;
    }

    return false;
}

static void DrawTimeSyncTip(Adafruit_GFX* gfx, gui_data_t* data) {
    const char* title = "SYNC TIME!";
    const char* url = "https://tsl0922.github.io/EPD-nRF5";

    GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);

    int16_t fh = GFX_getFontHeight(gfx);
    int16_t box_w = GFX_getUTF8Width(gfx, url) + 20;
    int16_t box_h = fh * 2 + 20;
    int16_t box_x = (data->width - box_w) / 2;
    int16_t box_y = data->height / 2 - box_h / 2;

    GFX_fillRect(gfx, box_x, box_y, box_w, box_h, GFX_WHITE);
    GFX_drawRoundRect(gfx, box_x, box_y, box_w, box_h, 5, GFX_BLACK);
    GFX_setTextColor(gfx, GFX_RED, GFX_WHITE);
    GFX_setCursor(gfx, box_x + (box_w - GFX_getUTF8Width(gfx, title)) / 2, box_y + 5 + fh);
    GFX_printf(gfx, title);
    GFX_setTextColor(gfx, GFX_BLACK, GFX_WHITE);
    GFX_setCursor(gfx, box_x + 10, box_y + box_h - GFX_getFontAscent(gfx));
    GFX_printf(gfx, url);
}

static uint8_t batt_cal(uint16_t voltage) {
    uint16_t adc_sample = (voltage * 2047) / 3600;
    if (adc_sample > 1705)
        return 100;
    else if (adc_sample <= 1705 && adc_sample > 1584)
        return 28 + (uint8_t)(((((adc_sample - 1584) << 16) / (1705 - 1584)) * 72) >> 16);
    else if (adc_sample <= 1584 && adc_sample > 1360)
        return 4 + (uint8_t)(((((adc_sample - 1360) << 16) / (1584 - 1360)) * 24) >> 16);
    else if (adc_sample <= 1360 && adc_sample > 1136)
        return (uint8_t)(((((adc_sample - 1136) << 16) / (1360 - 1136)) * 4) >> 16);
    else
        return 0;
}

static void DrawBattery(Adafruit_GFX* gfx, int16_t x, int16_t y, uint8_t iw, uint16_t voltage) {
    x -= iw;
    uint8_t level = batt_cal(voltage);
    GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
    GFX_setCursor(gfx, x - GFX_getUTF8Width(gfx, "3.2V") - 2, y + 9);
    GFX_printf(gfx, "%d.%dV", voltage / 1000, (voltage % 1000) / 100);
    GFX_fillRect(gfx, x, y, iw, 10, GFX_WHITE);
    GFX_drawRect(gfx, x, y, iw, 10, GFX_BLACK);
    GFX_fillRect(gfx, x + iw, y + 4, 2, 2, GFX_BLACK);
    GFX_fillRect(gfx, x + 2, y + 2, 16 * level / 100, 6, GFX_BLACK);
}

static uint8_t GetWeekOfYear(uint8_t year, uint8_t mon, uint8_t mday, uint8_t wday) {
    struct tm tm = {0};
    tm.tm_year = year;
    tm.tm_mon = mon;
    tm.tm_mday = mday;
    tm.tm_wday = wday;
    tm.tm_isdst = -1;
    mktime(&tm);
    char buffer[3] = {0};
    strftime(buffer, 3, "%V", &tm);
    return atoi(buffer);
}

static void DrawDateHeader(Adafruit_GFX* gfx, int16_t x, int16_t y, tm_t* tm, struct Lunar_Date* Lunar,
                           gui_data_t* data) {
    GFX_setCursor(gfx, x, y - 2);
    GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
    GFX_setTextColor(gfx, GFX_BLACK, GFX_WHITE);
    GFX_printf(gfx, "%s ", months[tm->tm_mon]);
    GFX_setFont(gfx, u8g2_font_helvB14_tn);
    GFX_printf(gfx, "%d", tm->tm_year + YEAR0);

    int16_t tx = gfx->tx + 6;
    GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
    GFX_setCursor(gfx, tx, y - 14);
    GFX_printf(gfx, "Year of the %s", zodiac[LUNAR_GetZodiac(Lunar)]);
    GFX_setCursor(gfx, tx, y);
    GFX_printf(gfx, "%s %u/%u | Wk %u", Lunar->IsLeap ? "Leap lunar" : "Lunar",
               Lunar->Month, Lunar->Date, GetWeekOfYear(tm->tm_year, tm->tm_mon, tm->tm_mday, tm->tm_wday));

    DrawBattery(gfx, data->width - 10 - 2, large_layout(data) ? 16 : 6, 20, data->voltage);
    GFX_setCursor(gfx, data->width - GFX_getUTF8Width(gfx, data->ssid) - 10, y);
    GFX_printf(gfx, "%s", data->ssid);
}

static void DrawWeekHeader(Adafruit_GFX* gfx, int16_t x, int16_t y, gui_data_t* data) {
    GFX_setFont(gfx, large_layout(data) ? u8g2_font_wqy12_t_lunar : u8g2_font_wqy9_t_lunar);
    uint8_t w = (data->width - 2 * x) / 7;
    uint8_t h = large_layout(data) ? 32 : 24;
    uint8_t r = (data->width - 2 * x) % 7;
    uint8_t fh = (h - GFX_getFontHeight(gfx)) / 2 + GFX_getFontAscent(gfx) + 1;
    for (int i = 0; i < 7; i++) {
        uint8_t day = (data->week_start + i) % 7;
        uint16_t bg = (day == 0 || day == 6) ? GFX_RED : GFX_BLACK;
        GFX_fillRect(gfx, x + i * w, y, i == 6 ? (w + r) : w, h, bg);
        GFX_setTextColor(gfx, GFX_WHITE, bg);
        int16_t cw = GFX_getUTF8Width(gfx, weekdays[day]);
        GFX_setCursor(gfx, x + (w - cw) / 2 + i * w, y + fh);
        GFX_printf(gfx, "%s", weekdays[day]);
    }
}

static void DrawMonthDays(Adafruit_GFX* gfx, int16_t x, int16_t y, tm_t* tm, struct Lunar_Date* Lunar,
                          gui_data_t* data) {
    uint8_t firstDayWeek = get_first_day_week(tm->tm_year + YEAR0, tm->tm_mon + 1);
    int8_t adjustedFirstDay = (firstDayWeek - data->week_start + 7) % 7;
    uint8_t monthMaxDays = thisMonthMaxDays(tm->tm_year + YEAR0, tm->tm_mon + 1);
    uint8_t monthDayRows = 1 + (monthMaxDays - (7 - adjustedFirstDay) + 6) / 7;

    int16_t bw = (data->width - x - 10) / 7;
    int16_t bh = (data->height - y - 10) / monthDayRows;
    bool large = large_layout(data);

    if (large) {
        for (uint8_t i = 1; i < monthDayRows; i++)
            GFX_drawDottedLine(gfx, x, y + i * bh, x + 7 * bw - 1, y + i * bh, GFX_BLACK, 1, 5);
        for (uint8_t i = 1; i < 7; i++)
            GFX_drawDottedLine(gfx, x + i * bw, y, x + i * bw, y + monthDayRows * bh - 1, GFX_BLACK, 1, 5);
    }

    for (uint8_t i = 0; i < monthMaxDays; i++) {
        uint16_t year = tm->tm_year + YEAR0;
        uint8_t month = tm->tm_mon + 1;
        uint8_t day = i + 1;

        int16_t actualWeek = (firstDayWeek + i) % 7;
        int16_t displayWeek = (adjustedFirstDay + i) % 7;
        bool weekend = (actualWeek == 0) || (actualWeek == 6);

        LUNAR_SolarToLunar(Lunar, year, month, day);

        int16_t cr = large ? 15 : 11;
        if (monthDayRows > 5) cr -= 1;  // reduce circle height for 6 week rows
        int16_t bx = x + (bw - 2 * cr) / 2 + displayWeek * bw;
        int16_t by = y + (bh - 2 * cr) / 2 + (i + adjustedFirstDay) / 7 * bh + 3;

        if (day == tm->tm_mday) {
            GFX_fillCircle(gfx, bx + cr, by + cr - 3, 2 * cr, GFX_RED);
            GFX_setTextColor(gfx, GFX_WHITE, GFX_RED);
        } else {
            GFX_setTextColor(gfx, weekend ? GFX_RED : GFX_BLACK, GFX_WHITE);
        }

        char buf[10] = {0};
        snprintf(buf, sizeof(buf), "%d", day);
        GFX_setFont(gfx, large ? u8g2_font_helvB18_tn : u8g2_font_helvB14_tn);
        GFX_setCursor(gfx, bx + (2 * cr - GFX_getUTF8Width(gfx, buf)) / 2, by - (cr - GFX_getFontHeight(gfx)) - 1);
        GFX_printf(gfx, "%s", buf);

        GFX_setFont(gfx, large ? u8g2_font_wqy12_t_lunar : u8g2_font_wqy9_t_lunar);
        GFX_setFontMode(gfx, 1);  // transparent
        if (GetFestival(year, month, day, actualWeek, Lunar, buf)) {
            if (day != tm->tm_mday) GFX_setTextColor(gfx, GFX_RED, GFX_WHITE);
        } else {
            if (Lunar->Date == 1)
                snprintf(buf, sizeof(buf), "%sM%u", Lunar->IsLeap ? "Leap " : "", Lunar->Month);
            else
                snprintf(buf, sizeof(buf), "%u", Lunar->Date);
        }
        GFX_setCursor(gfx, bx + (2 * cr - GFX_getUTF8Width(gfx, buf)) / 2 + 1,
                      gfx->ty + GFX_getFontHeight(gfx) + (large ? 5 : 3));
        if (GFX_getUTF8Width(gfx, buf) >= bw - 2) {
            GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
            while (GFX_getUTF8Width(gfx, buf) >= bw - 2)
                buf[strlen(buf) - 1] = '\0';
            GFX_setCursor(gfx, bx + (2 * cr - GFX_getUTF8Width(gfx, buf)) / 2, gfx->ty);
        }
        GFX_printf(gfx, "%s", buf);

        bool work = false;
        if (year == HOLIDAY_YEAR && GetHoliday(month, day, &work)) {
            if (day == tm->tm_mday) {
                uint16_t rx = bx + (large ? 36 : 27);
                uint16_t ry = by - 2;
                uint8_t cr = large ? 10 : 8;
                GFX_fillCircle(gfx, rx, ry, cr, GFX_WHITE);
                GFX_drawCircle(gfx, rx, ry, cr, GFX_RED);
            }
            GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
            GFX_setTextColor(gfx, work ? GFX_BLACK : GFX_RED, GFX_WHITE);
            GFX_setCursor(gfx, bx + (large ? 31 : 22), by + 3);
            GFX_printf(gfx, "%s", work ? "W" : "H");
        }
    }
}

static void DrawCalendar(Adafruit_GFX* gfx, tm_t* tm, struct Lunar_Date* Lunar, gui_data_t* data) {
    bool large = large_layout(data);
    DrawDateHeader(gfx, 10, large ? 38 : 28, tm, Lunar, data);
    DrawWeekHeader(gfx, 10, large ? 44 : 32, data);
    DrawMonthDays(gfx, 10, large ? 84 : 64, tm, Lunar, data);
}

// clang-format off
/* Routine to Draw Large 7-Segment formated number
   Contributed by William Zaggle.

   int n - The number to be displayed
   int xLoc = The x location of the upper left corner of the number
   int yLoc = The y location of the upper left corner of the number
   int cS = The size of the number. 
   fC is the foreground color of the number
   bC is the background color of the number (prevents having to clear previous space)
   nD is the number of digit spaces to occupy (must include space for minus sign for numbers < 0).

   width: nD*(11*cS+2)-2*cS
   height: 20*cS+4

   https://forum.arduino.cc/t/fast-7-segment-number-display-for-tft/296619/4
*/
static void Draw7Number(Adafruit_GFX *gfx, int16_t n, uint16_t xLoc, uint16_t yLoc, int16_t cS, uint16_t fC, uint16_t bC, int16_t nD) {
    uint16_t num=abs(n),i,t,w,col,h,a,b,j=1,d=0,S2=5*cS,S3=2*cS,S4=7*cS,x1=cS+1,x2=S3+S2+1,y1=yLoc+x1,y3=yLoc+S3+S4+1;
    uint16_t seg[7][3]={{x1,yLoc,1},{x2,y1,0},{x2,y3+x1,0},{x1,(2*y3)-yLoc,1},{0,y3+x1,0},{0,y1,0},{x1,y3,1}};
    uint8_t nums[12]={0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F,0x00,0x40},c=(c=abs(cS))>10?10:(c<1)?1:c,cnt=(cnt=abs(nD))>10?10:(cnt<1)?1:cnt;
    for (xLoc+=cnt*(d=S2+(3*S3)+2);cnt>0;cnt--){
      for (i=(num>9)?num%10:((!cnt)&&(n<0))?11:((nD<0)&&(!num))?10:num,xLoc-=d,num/=10,j=0;j<7;++j){
        col=(nums[i]&(1<<j))?fC:bC;
        if (seg[j][2])for(w=S2,t=seg[j][1]+S3,h=seg[j][1]+cS,a=xLoc+seg[j][0]+cS,b=seg[j][1];b<h;b++,a--,w+=2)GFX_drawFastHLine(gfx,a,b,w,col);
        else for(w=S4,t=xLoc+seg[j][0]+S3,h=xLoc+seg[j][0]+cS,b=xLoc+seg[j][0],a=seg[j][1]+cS;b<h;b++,a--,w+=2)GFX_drawFastVLine(gfx,b,a,w,col);
        for (;b<t;b++,a++,w-=2)seg[j][2]?GFX_drawFastHLine(gfx,a,b,w,col):GFX_drawFastVLine(gfx,b,a,w,col);
        }
    }
}
// clang-format on

static const char* const months_full[] = {"January", "February", "March", "April", "May", "June",
                                          "July", "August", "September", "October", "November", "December"};
static const char* const sg_holiday_names[] = {"New Year's Day", "Chinese New Year", "CNY Day 2",
                                               "Hari Raya Puasa", "Good Friday", "Labour Day", "Hari Raya Haji",
                                               "Vesak Day", "National Day", "Deepavali", "Christmas Day"};
// Singapore public holidays as {days since 1970-01-01, name index | 0x80 for an observed Monday}.
// Source: MOM press releases "Public Holidays for 2026" (16 Jun 2025) and "for 2027" (18 Jun 2026).
// Add the next year here when MOM publishes it (usually in June).
static const struct {
    uint16_t day;
    uint8_t name;
} sg_holidays[] = {
    {20454, 0},   {20501, 1},   {20502, 2},  {20533, 3},   {20546, 4},  {20574, 5},  {20600, 6},
    {20604, 7},   {20605, 135}, {20674, 8},  {20675, 136}, {20765, 9},  {20766, 137}, {20812, 10},  // 2026
    {20819, 0},   {20855, 1},   {20856, 2},  {20857, 130}, {20887, 3},  {20903, 4},  {20939, 5},
    {20955, 6},   {20958, 7},   {21039, 8},  {21119, 9},   {21177, 10},                             // 2027
};
#define SG_HOLIDAY_COUNT (sizeof(sg_holidays) / sizeof(sg_holidays[0]))

static bool sg_is_holiday(uint32_t day) {
    for (uint8_t i = 0; i < SG_HOLIDAY_COUNT; i++)
        if (sg_holidays[i].day == day) return true;
    return false;
}

static int8_t sg_next_holiday(uint32_t today) {
    for (uint8_t i = 0; i < SG_HOLIDAY_COUNT; i++)
        if (sg_holidays[i].day >= today) return i;
    return -1;
}

static uint8_t days_in_month(uint16_t year, uint8_t mon) {
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return days[mon] + (mon == 1 && leap);
}

// Clock face layout (400 x 300). The time block stays black and white only, because the
// minute refresh is a black/white differential refresh; red is used elsewhere and changes
// only with the hourly full refresh.
enum { TIME_SCALE = 4, TIME_X = 10, TIME_Y = 48, CAL_X = 236, CAL_Y = 40, CAL_CW = 23, CAL_CH = 16 };

static int16_t clock_time_width(uint16_t scale) { return 4 * (11 * scale + 2) + 4 * scale; }

static void DrawTime(Adafruit_GFX* gfx, tm_t* tm, int16_t x, int16_t y, uint16_t cS) {
    Draw7Number(gfx, tm->tm_hour, x, y, cS, GFX_BLACK, GFX_WHITE, 2);
    x += 2 * (11 * cS + 2) + cS;
    GFX_fillRect(gfx, x, y + 4.5 * cS + 1, 2 * cS, 2 * cS, GFX_BLACK);
    GFX_fillRect(gfx, x, y + 13.5 * cS + 3, 2 * cS, 2 * cS, GFX_BLACK);
    x += 3 * cS;
    Draw7Number(gfx, tm->tm_min, x, y, cS, GFX_BLACK, GFX_WHITE, 2);
}

static void print_centered(Adafruit_GFX* gfx, int16_t cx, int16_t y, const char* text) {
    GFX_setCursor(gfx, cx - GFX_getUTF8Width(gfx, text) / 2, y);
    GFX_printf(gfx, "%s", text);
}

static void DrawMonthGrid(Adafruit_GFX* gfx, tm_t* tm, uint32_t today, uint8_t week_start) {
    static const char* const initials[] = {"S", "M", "T", "W", "T", "F", "S"};
    GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
    GFX_setTextColor(gfx, GFX_BLACK, GFX_WHITE);
    char title[16];
    snprintf(title, sizeof(title), "%s", months_full[tm->tm_mon]);
    print_centered(gfx, CAL_X + 7 * CAL_CW / 2, CAL_Y + 10, title);
    for (uint8_t i = 0; i < 7; i++) {
        uint8_t wday = (week_start + i) % 7;
        GFX_setTextColor(gfx, wday == 0 ? GFX_RED : GFX_BLACK, GFX_WHITE);
        print_centered(gfx, CAL_X + i * CAL_CW + CAL_CW / 2, CAL_Y + 26, initials[wday]);
    }
    GFX_drawFastHLine(gfx, CAL_X, CAL_Y + 30, 7 * CAL_CW, GFX_BLACK);

    uint8_t first_wday = (tm->tm_wday + 35 - (tm->tm_mday - 1)) % 7;
    uint8_t offset = (first_wday + 7 - week_start) % 7;
    uint8_t count = days_in_month(tm->tm_year + YEAR0, tm->tm_mon);
    for (uint8_t d = 1; d <= count; d++) {
        uint8_t cell = offset + d - 1;
        int16_t x = CAL_X + (cell % 7) * CAL_CW, y = CAL_Y + 33 + (cell / 7) * CAL_CH;
        uint32_t day = today - tm->tm_mday + d;
        bool red = (first_wday + d - 1) % 7 == 0 || sg_is_holiday(day);
        char num[3];
        snprintf(num, sizeof(num), "%u", d);
        if (d == tm->tm_mday) {
            GFX_fillRect(gfx, x + 1, y, CAL_CW - 2, CAL_CH - 1, red ? GFX_RED : GFX_BLACK);
            GFX_setTextColor(gfx, GFX_WHITE, red ? GFX_RED : GFX_BLACK);
        } else {
            GFX_setTextColor(gfx, red ? GFX_RED : GFX_BLACK, GFX_WHITE);
        }
        print_centered(gfx, x + CAL_CW / 2, y + 12, num);
    }
    GFX_setTextColor(gfx, GFX_BLACK, GFX_WHITE);
}

static void print_days(Adafruit_GFX* gfx, int16_t x, int16_t y, uint32_t days) {
    GFX_setCursor(gfx, x, y);
    if (days == 0) {
        GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
        GFX_printf(gfx, "Today");
        return;
    }
    GFX_setFont(gfx, u8g2_font_helvB18_tn);
    GFX_printf(gfx, "%lu", (unsigned long)days);
    GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
    GFX_printf(gfx, days == 1 ? " day" : " days");
}

static void DrawClock(Adafruit_GFX* gfx, tm_t* tm, gui_data_t* data) {
    uint32_t today = data->timestamp / SEC_PER_DY;
    GFX_setTextColor(gfx, GFX_BLACK, GFX_WHITE);

    // Header: date, weekday, week number, battery.
    GFX_setFont(gfx, u8g2_font_helvB18_tn);
    GFX_setCursor(gfx, 12, 30);
    GFX_printf(gfx, "%u", tm->tm_mday);
    int16_t tx = gfx->tx + 7;
    GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
    GFX_setCursor(gfx, tx, 17);
    GFX_printf(gfx, "%s %u", months_full[tm->tm_mon], tm->tm_year + YEAR0);
    GFX_setCursor(gfx, tx, 30);
    GFX_printf(gfx, "%s", weekdays_full[tm->tm_wday]);
    char week[12];
    snprintf(week, sizeof(week), "Week %u", GetWeekOfYear(tm->tm_year, tm->tm_mon, tm->tm_mday, tm->tm_wday));
    GFX_setCursor(gfx, 388 - GFX_getUTF8Width(gfx, week), 30);
    GFX_printf(gfx, "%s", week);
    DrawBattery(gfx, 386, 6, 20, data->voltage);
    GFX_drawFastHLine(gfx, 6, 37, 388, GFX_BLACK);

    // Time (black/white only) and month calendar.
    DrawTime(gfx, tm, 6 + (222 - clock_time_width(TIME_SCALE)) / 2, TIME_Y, TIME_SCALE);
    DrawMonthGrid(gfx, tm, today, data->week_start);
    GFX_drawFastVLine(gfx, 230, 43, 165, GFX_BLACK);

    // Weather: Singapore temperature and today's rain chance.
    GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
    GFX_setCursor(gfx, 16, 162);
    GFX_printf(gfx, "Temperature");
    GFX_setCursor(gfx, 124, 162);
    GFX_printf(gfx, "Rain today");
    bool temp_ok = data->rain && data->rain->temperature_time &&
                   data->timestamp + 900 >= data->rain->temperature_time &&
                   data->timestamp <= data->rain->temperature_time + 3 * 3600;
    GFX_setCursor(gfx, 16, 194);
    if (temp_ok) {
        GFX_setFont(gfx, u8g2_font_helvB18_tn);
        GFX_printf(gfx, "%d", data->rain->temperature_c);
        GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
        GFX_printf(gfx, " ℃");
    } else {
        GFX_printf(gfx, "-- (sync)");
    }
    GFX_setCursor(gfx, 124, 194);
    if (data->rain && data->rain->first_day && today >= data->rain->first_day &&
        today - data->rain->first_day < SG_FORECAST_DAYS &&
        data->rain->precipitation[today - data->rain->first_day] <= 100) {
        GFX_setFont(gfx, u8g2_font_helvB18_tn);
        GFX_printf(gfx, "%u", data->rain->precipitation[today - data->rain->first_day]);
        GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
        GFX_printf(gfx, " %%");
    } else {
        GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
        GFX_printf(gfx, "-- (sync)");
    }
    GFX_drawFastHLine(gfx, 6, 214, 388, GFX_BLACK);

    // Countdowns: the portal event (left, title drawn at 2x) and the next Singapore public holiday (right).
    const gui_countdown_t* event = data->countdown;
    GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
    GFX_setCursor(gfx, 16, 232);
    if (event && event->target && event->target / SEC_PER_DY >= today) {
        GFX_printf(gfx, "Countdown");
        // The portal sends a 1-bit title picture (bold 12 px, up to 104 x 15). Draw each pixel
        // as a 2 x 2 block when it fits, so the title is twice as large and heavier.
        uint8_t scale = event->width * 2 <= 214 && event->height * 2 <= 32 ? 2 : 1;
        int16_t visible = event->width * scale <= 214 ? event->width : 214 / scale;
        int16_t rows = event->height * scale <= 32 ? event->height : 32 / scale;
        unsigned int stride = (event->width + 7u) / 8u;
        for (int16_t row = 0; row < rows; ++row)
            for (int16_t col = 0; col < visible; ++col)
                if (event->bitmap[row * stride + col / 8] & (0x80u >> (col % 8)))
                    GFX_fillRect(gfx, 14 + col * scale, 238 + row * scale, scale, scale, GFX_BLACK);
        print_days(gfx, 16, 294, event->target / SEC_PER_DY - today);
    } else {
        GFX_printf(gfx, "Countdown: none set");
    }
    GFX_drawFastVLine(gfx, 234, 220, 76, GFX_BLACK);

    GFX_setFont(gfx, u8g2_font_wqy9_t_lunar);
    GFX_setCursor(gfx, 244, 232);
    GFX_printf(gfx, "Next public holiday");
    int8_t h = sg_next_holiday(today);
    if (h >= 0) {
        uint8_t name = sg_holidays[h].name;
        uint32_t day = sg_holidays[h].day;
        tm_t when = {0};
        transformTime(day * SEC_PER_DY, &when);
        GFX_setTextColor(gfx, GFX_RED, GFX_WHITE);
        GFX_setCursor(gfx, 244, 250);
        GFX_printf(gfx, "%s", sg_holiday_names[name & 0x7F]);
        GFX_setTextColor(gfx, GFX_BLACK, GFX_WHITE);
        GFX_setCursor(gfx, 244, 266);
        GFX_printf(gfx, "%s %u %s%s", weekdays[when.tm_wday], when.tm_mday, months[when.tm_mon],
                   name & 0x80 ? " (observed)" : "");
        print_days(gfx, 244, 294, day - today);
    } else {
        GFX_setCursor(gfx, 244, 250);
        GFX_printf(gfx, "Add the next MOM list");
    }
}

void DrawGUI(gui_data_t* data, buffer_callback callback, void* callback_data) {
    if (data->week_start > 6) data->week_start = 0;

    tm_t tm = {0};
    transformTime(data->timestamp, &tm);
    struct Lunar_Date Lunar;
    if (data->mode == MODE_CALENDAR)
        LUNAR_SolarToLunar(&Lunar, tm.tm_year + YEAR0, tm.tm_mon + 1, tm.tm_mday);

    Adafruit_GFX gfx;
    int16_t ph = (__HEAP_SIZE - 512) / (data->width / 8);

    if (data->color == 2)
        GFX_begin_3c(&gfx, data->width, data->height, ph);
    else if (data->color == 3)
        GFX_begin_4c(&gfx, data->width, data->height, ph);
    else
        GFX_begin(&gfx, data->width, data->height, ph);

    GFX_firstPage(&gfx);
    do {
        GFX_fillScreen(&gfx, GFX_WHITE);

        switch (data->mode) {
            case MODE_CALENDAR:
                DrawCalendar(&gfx, &tm, &Lunar, data);
                break;
            case MODE_CLOCK:
                DrawClock(&gfx, &tm, data);
                break;
            default:
                break;
        }
        if ((data->mode == MODE_CALENDAR || data->mode == MODE_CLOCK) &&
            (tm.tm_year + YEAR0 == 2025 && tm.tm_mon + 1 == 1)) {
            DrawTimeSyncTip(&gfx, data);
        }
    } while (GFX_nextPage(&gfx, callback, callback_data));

    GFX_end(&gfx);
}
