#pragma once
#include <stdbool.h>
#include <stdint.h>

// 工具箱(秒表/日历)纯逻辑:不依赖 LVGL、FreeRTOS 或系统时钟,host 可直接测。
// 日历使用公历(y/m/d)整数换算,1970-01-01 为纪元,不调用 time()/localtime()。

typedef struct {
    uint64_t accumulated_ms;  // 已累计的暂停部分
    uint64_t started_ms;      // 本次开始时的 now_ms
    bool running;
    bool started;             // 至少开始过一次(用于首帧状态文案)
} stopwatch_t;

void stopwatch_init(stopwatch_t *watch);
// 开始/暂停切换。now_ms 为单调毫秒(固件传 lv_tick_get())。
void stopwatch_toggle(stopwatch_t *watch, uint64_t now_ms);
// 清零并停止,回到 00:00.00。
void stopwatch_reset(stopwatch_t *watch);
uint64_t stopwatch_elapsed_ms(const stopwatch_t *watch, uint64_t now_ms);
// 格式化为 mm:ss.cc(8 字符 + NUL,分上限 99)。
void stopwatch_format(uint64_t elapsed_ms, char out[9]);

typedef struct {
    int year, month, day;
} calendar_date_t;
typedef struct {
    int year, month;
} calendar_month_t;

// 秒(UTC)转公历日期;负值按向下取整。
void calendar_date_from_epoch(int64_t seconds, calendar_date_t *out);
// 0=周日 .. 6=周六。
int calendar_weekday(int year, int month, int day);
int calendar_days_in_month(int year, int month);
// 越界月份会被规范化(year 不限,month 可为 0/13 等)。
void calendar_month_init(calendar_month_t *month, int year, int value);
// 上/下翻月。
void calendar_month_step(calendar_month_t *month, int delta);

// 世界时钟:固定 UTC 偏移(不处理夏令时);UI 与 host 共用同一张城市表。
typedef struct {
    const char *name;    // UTF-8 城市名
    int offset_minutes;  // 相对 UTC 的固定偏移
} world_clock_city_t;
#define WORLD_CLOCK_CITY_COUNT 5
extern const world_clock_city_t world_clock_cities[WORLD_CLOCK_CITY_COUNT];

// UTC 秒 + 分钟偏移 → 当地 24 小时制时分;
// day_delta = 当地日期 - UTC 日期(-1/0/+1),供跨日标记。
void world_clock_local(int64_t utc_seconds, int offset_minutes,
                       int *hour, int *minute, int *day_delta);
