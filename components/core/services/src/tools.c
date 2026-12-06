#include "services/tools.h"

void stopwatch_init(stopwatch_t *watch) {
    watch->accumulated_ms = watch->started_ms = 0;
    watch->running = watch->started = false;
}
void stopwatch_toggle(stopwatch_t *watch, uint64_t now_ms) {
    if (watch->running) {
        watch->accumulated_ms += now_ms - watch->started_ms;
        watch->running = false;
    } else {
        watch->started_ms = now_ms;
        watch->running = true;
    }
    watch->started = true;
}
void stopwatch_reset(stopwatch_t *watch) {
    watch->accumulated_ms = watch->started_ms = 0;
    watch->running = false;
    watch->started = false;
}
uint64_t stopwatch_elapsed_ms(const stopwatch_t *watch, uint64_t now_ms) {
    uint64_t elapsed = watch->accumulated_ms;
    if (watch->running) elapsed += now_ms - watch->started_ms;
    return elapsed;
}
void stopwatch_format(uint64_t elapsed_ms, char out[9]) {
    // 显示上限 99:59.99;再往上保持封顶,避免 mm 溢出两位。
    uint64_t centi = elapsed_ms / 10;
    if (centi > 99u * 6000u + 59u * 100u + 99u) centi = 99u * 6000u + 59u * 100u + 99u;
    unsigned minutes = (unsigned)(centi / 6000u);
    unsigned seconds = (unsigned)(centi / 100u % 60u);
    unsigned hundredths = (unsigned)(centi % 100u);
    out[0] = (char)('0' + minutes / 10);
    out[1] = (char)('0' + minutes % 10);
    out[2] = ':';
    out[3] = (char)('0' + seconds / 10);
    out[4] = (char)('0' + seconds % 10);
    out[5] = '.';
    out[6] = (char)('0' + hundredths / 10);
    out[7] = (char)('0' + hundredths % 10);
    out[8] = 0;
}

// Howard Hinnant 的公历纪元换算:只用整数,避免 2038 与本地时区问题。
static int64_t days_from_civil(int year, unsigned month, unsigned day) {
    year -= month <= 2;
    const int64_t era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yoe = (unsigned)(year - era * 400);
    const unsigned doy = (153u * (month > 2 ? month - 3 : month + 9) + 2u) / 5u + day - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
static void civil_from_days(int64_t days, calendar_date_t *out) {
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const unsigned doe = (unsigned)(days - era * 146097);
    const unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    const int year = (int)(yoe + (unsigned)(era * 400));
    const unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    const unsigned mp = (5u * doy + 2u) / 153u;
    const unsigned day = doy - (153u * mp + 2u) / 5u + 1u;
    const int month = (int)mp + (mp < 10u ? 3 : -9);
    out->year = year + (month <= 2);
    out->month = month;
    out->day = (int)day;
}
void calendar_date_from_epoch(int64_t seconds, calendar_date_t *out) {
    int64_t days = seconds / 86400;
    if (seconds < 0 && seconds % 86400) --days;  // 向下取整
    civil_from_days(days, out);
}
int calendar_weekday(int year, int month, int day) {
    int64_t days = days_from_civil(year, (unsigned)month, (unsigned)day);
    return (int)((days % 7 + 4 + 7) % 7);  // 1970-01-01 是周四
}
int calendar_days_in_month(int year, int month) {
    static const unsigned char lengths[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    if (month == 2 && (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0))) return 29;
    return lengths[month - 1];
}
void calendar_month_init(calendar_month_t *month, int year, int value) {
    int v = value - 1;
    year += v / 12;
    v %= 12;
    if (v < 0) { v += 12; --year; }
    month->year = year;
    month->month = v + 1;
}
void calendar_month_step(calendar_month_t *month, int delta) {
    calendar_month_init(month, month->year, month->month + delta);
}

// 城市名用 UTF-8 字节常量:services 不参与冻结字库子集扫描,也不新增字库资源。
const world_clock_city_t world_clock_cities[WORLD_CLOCK_CITY_COUNT] = {
    {"\xE5\x8C\x97\xE4\xBA\xAC", 8 * 60},      // 北京 UTC+8
    {"\xE4\xB8\x9C\xE4\xBA\xAC", 9 * 60},      // 东京 UTC+9
    {"\xE4\xBC\xA6\xE6\x95\xA6", 0},           // 伦敦 UTC+0
    {"\xE7\xBA\xBD\xE7\xBA\xA6", -5 * 60},     // 纽约 UTC-5
    {"\xE6\xB4\x9B\xE6\x9D\x89\xE7\x9F\xB6", -8 * 60},  // 洛杉矶 UTC-8
};
static int64_t floor_days(int64_t seconds) {
    int64_t days = seconds / 86400;
    if (seconds < 0 && seconds % 86400) --days;
    return days;
}
void world_clock_local(int64_t utc_seconds, int offset_minutes,
                       int *hour, int *minute, int *day_delta) {
    int64_t local = utc_seconds + (int64_t)offset_minutes * 60;
    int64_t seconds_of_day = local - floor_days(local) * 86400;
    *hour = (int)(seconds_of_day / 3600);
    *minute = (int)(seconds_of_day / 60 % 60);
    *day_delta = (int)(floor_days(local) - floor_days(utc_seconds));
}
