// 工具箱纯逻辑 host 测试(无 LVGL):秒表开始/暂停/继续/清零/格式化/封顶,
// 日历公历换算、闰年、星期、翻月与月视图网格边界。
#include "services/tools.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_stopwatch(void) {
    stopwatch_t w;
    stopwatch_init(&w);
    assert(!w.running && !w.started);
    char text[9];
    stopwatch_format(stopwatch_elapsed_ms(&w, 0), text);
    assert(strcmp(text, "00:00.00") == 0);
    // 开始后按提供的时间基准累计;暂停后保持。
    stopwatch_toggle(&w, 1000);
    assert(w.running && w.started);
    assert(stopwatch_elapsed_ms(&w, 1000) == 0);
    assert(stopwatch_elapsed_ms(&w, 3500) == 2500);
    assert(stopwatch_elapsed_ms(&w, 3500) == 2500);
    stopwatch_toggle(&w, 3500);
    assert(!w.running);
    assert(stopwatch_elapsed_ms(&w, 9000) == 2500);
    stopwatch_format(stopwatch_elapsed_ms(&w, 9000), text);
    assert(strcmp(text, "00:02.50") == 0);
    // 继续,时间基准从继续时刻重新计算。
    stopwatch_toggle(&w, 6000);
    assert(stopwatch_elapsed_ms(&w, 6800) == 3300);
    stopwatch_format(3300, text);
    assert(strcmp(text, "00:03.30") == 0);
    // 清零同时停止。
    stopwatch_reset(&w);
    assert(!w.running && !w.started && stopwatch_elapsed_ms(&w, 9999) == 0);
    stopwatch_format(0, text);
    assert(strcmp(text, "00:00.00") == 0);
    // 同刻开始/暂停不产生时间。
    stopwatch_toggle(&w, 100);
    stopwatch_toggle(&w, 100);
    assert(stopwatch_elapsed_ms(&w, 50000) == 0);
    // 格式化边界:10ms=1cs、整分、两位数分钟、封顶 99:59.99(100 分钟不溢出)。
    stopwatch_format(10, text); assert(strcmp(text, "00:00.01") == 0);
    stopwatch_format(59999, text); assert(strcmp(text, "00:59.99") == 0);
    stopwatch_format(60000, text); assert(strcmp(text, "01:00.00") == 0);
    stopwatch_format(99u * 60000u, text); assert(strcmp(text, "99:00.00") == 0);
    stopwatch_format(99u * 60000u + 59999u, text); assert(strcmp(text, "99:59.99") == 0);
    stopwatch_format(100u * 60000u, text); assert(strcmp(text, "99:59.99") == 0);
    stopwatch_format(UINT64_MAX, text); assert(strcmp(text, "99:59.99") == 0);
    // 大时间基准(约 46 天)不溢出。
    stopwatch_init(&w);
    stopwatch_toggle(&w, 4000000000ull);
    assert(stopwatch_elapsed_ms(&w, 4000123456ull) == 123456);
}

static void expect_date(int64_t epoch, int year, int month, int day) {
    calendar_date_t date;
    calendar_date_from_epoch(epoch, &date);
    assert(date.year == year && date.month == month && date.day == day);
}
static void test_calendar_math(void) {
    expect_date(0, 1970, 1, 1);
    assert(calendar_weekday(1970, 1, 1) == 4);           // 周四
    expect_date(86399, 1970, 1, 1);                       // 当天 23:59:59
    expect_date(86400, 1970, 1, 2);
    expect_date(-1, 1969, 12, 31);                        // 负时间向下取整
    expect_date(-86400, 1969, 12, 31);
    expect_date(946684800, 2000, 1, 1);                   // Y2K
    expect_date(1709164800, 2024, 2, 29);                 // 闰日
    expect_date(1709251200, 2024, 3, 1);
    expect_date(2147483647, 2038, 1, 19);                 // 2038 不溢出
    expect_date(4102444800, 2100, 1, 1);
    // 闰年规则:2000 闰、2100 不闰、2024 闰、2023 不闰。
    assert(calendar_days_in_month(2000, 2) == 29);
    assert(calendar_days_in_month(2100, 2) == 28);
    assert(calendar_days_in_month(2024, 2) == 29);
    assert(calendar_days_in_month(2023, 2) == 28);
    assert(calendar_days_in_month(2026, 12) == 31 && calendar_days_in_month(2026, 4) == 30);
    assert(calendar_days_in_month(2026, 13) == 0 && calendar_days_in_month(2026, 0) == 0);
    // 星期:2026-09-01 周二、2026-09-14 周一、2026-08-01 周六。
    assert(calendar_weekday(2026, 9, 1) == 2);
    assert(calendar_weekday(2026, 9, 14) == 1);
    assert(calendar_weekday(2026, 8, 1) == 6);
    // 翻月跨年与越界规范化。
    calendar_month_t m;
    calendar_month_init(&m, 2026, 12);
    calendar_month_step(&m, 1);
    assert(m.year == 2027 && m.month == 1);
    calendar_month_step(&m, -1);
    assert(m.year == 2026 && m.month == 12);
    calendar_month_step(&m, 1);
    calendar_month_step(&m, 1);
    assert(m.year == 2027 && m.month == 2);
    calendar_month_init(&m, 2026, 0);
    assert(m.year == 2025 && m.month == 12);
    calendar_month_init(&m, 2026, 13);
    assert(m.year == 2027 && m.month == 1);
    calendar_month_init(&m, 2026, 25);
    assert(m.year == 2028 && m.month == 1);
    // 任何月份的 42 格月视图都能容纳(首格偏移 + 天数 <= 42)。
    for (int year = 1900; year <= 2100; ++year)
        for (int month = 1; month <= 12; ++month) {
            int first = calendar_weekday(year, month, 1);
            int days = calendar_days_in_month(year, month);
            assert(first >= 0 && first <= 6);
            assert(days >= 28 && days <= 31);
            assert(first + days <= 42);
        }
}

int main(void) {
    test_stopwatch();
    test_calendar_math();
    puts("tools: stopwatch and calendar logic passed");
    return 0;
}
