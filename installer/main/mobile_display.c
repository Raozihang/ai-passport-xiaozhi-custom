// Display adapter for the protocol 4 installer. It uses the same BSP, UI API
// and status names as the upstream Recovery. The flash writer owns no LCD RAM.
#include "ui_min.h"
#include "bsp_display.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "qrcodegen.h"
#include <stdio.h>
#include <string.h>

enum {
    WIDTH = 240, HEIGHT = 320, ROW = 24,
    INK = 0xf7ebdd, ACCENT = 0xf3b584,
    QR_VERSION_MAX = 5,
    QR_CARD_W = 168, QR_CARD_H = 168,
    QR_CARD_X = (WIDTH - QR_CARD_W) / 2,
    QR_CARD_Y = 36,
    QR_BAND_TOP = QR_CARD_Y - 4,
    QR_BAND_HEIGHT = QR_CARD_H + 8,
    PROGRESS_X = 24, PROGRESS_W = 192,
};
typedef struct { const uint8_t *bits; unsigned width; } guide_row_t;
#include "mobile_guide.h"

static uint16_t pixels[WIDTH * ROW];
static uint8_t qr_modules[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_VERSION_MAX)];
static bool qr_ready;
static char device_serial[13];
static SemaphoreHandle_t transferred;
static portMUX_TYPE status_lock = portMUX_INITIALIZER_UNLOCKED;
static const guide_row_t *current = &row_waiting;
static unsigned progress;
static bool self_update;
static bool factory_handoff;
void ota_display_mode(void) { self_update = true; current = &row_ota_wifi; }
void factory_display_mode(void) { factory_handoff = true; }

static bool on_transfer(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *event, void *arg)
{
    (void)io; (void)event; (void)arg;
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(transferred, &wake);
    return wake == pdTRUE;
}

static esp_err_t send_rows(int y, int height)
{
    esp_err_t err = esp_lcd_panel_draw_bitmap(bsp_display_panel(), 0, y, WIDTH, y + height, pixels);
    if (err == ESP_OK) xSemaphoreTake(transferred, portMAX_DELAY);
    return err;
}

static uint16_t lcd_color(unsigned rgb, unsigned coverage)
{
    unsigned r = ((rgb >> 16) & 255) * coverage / 3;
    unsigned g = ((rgb >> 8) & 255) * coverage / 3;
    unsigned b = (rgb & 255) * coverage / 3;
    uint16_t rgb565 = (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3);
    return (uint16_t)(rgb565 << 8 | rgb565 >> 8); // ST7789 expects high byte first
}

static void draw_text(int y, const guide_row_t *row, unsigned color)
{
    uint16_t palette[4];
    for (unsigned i = 0; i < 4; ++i) palette[i] = lcd_color(color, i);
    memset(pixels, 0, sizeof pixels);
    int x0 = row->width < WIDTH ? (WIDTH - (int)row->width) / 2 : 0;
    for (unsigned line = 0; line < ROW; ++line) {
        const uint8_t *src = row->bits + line * (row->width / 4);
        for (unsigned x = 0; x < row->width && x0 + (int)x < WIDTH; ++x)
            pixels[line * WIDTH + x0 + (int)x] = palette[(src[x / 4] >> (6 - 2 * (x % 4))) & 3];
    }
    (void)send_rows(y, ROW);
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void draw_tail_row(int y, const char *tail4, unsigned color)
{
    uint16_t palette[4];
    for (unsigned i = 0; i < 4; ++i) palette[i] = lcd_color(color, i);
    memset(pixels, 0, sizeof pixels);
    unsigned total = row_tail_prefix.width;
    int digits[4] = {-1, -1, -1, -1};
    unsigned count = 0;
    if (tail4) {
        for (unsigned i = 0; i < 4 && tail4[i]; ++i) {
            int d = hex_value(tail4[i]);
            if (d >= 0) {
                digits[count++] = d;
                total += hex_glyphs[d].advance;
            }
        }
    }
    int x0 = total < WIDTH ? (WIDTH - (int)total) / 2 : 0;
    for (unsigned line = 0; line < ROW; ++line) {
        const uint8_t *src = row_tail_prefix.bits + line * (row_tail_prefix.width / 4);
        for (unsigned x = 0; x < row_tail_prefix.width && x0 + (int)x < WIDTH; ++x)
            pixels[line * WIDTH + x0 + (int)x] = palette[(src[x / 4] >> (6 - 2 * (x % 4))) & 3];
    }
    int cursor = x0 + (int)row_tail_prefix.width;
    for (unsigned i = 0; i < count; ++i) {
        const hex_glyph_t *g = &hex_glyphs[digits[i]];
        for (unsigned line = 0; line < ROW; ++line) {
            const uint8_t *src = g->bits + line * (g->width / 4);
            for (unsigned x = 0; x < g->width && cursor + (int)x < WIDTH; ++x) {
                unsigned cov = (src[x / 4] >> (6 - 2 * (x % 4))) & 3;
                if (cov) pixels[line * WIDTH + cursor + (int)x] = palette[cov];
            }
        }
        cursor += (int)g->advance;
    }
    (void)send_rows(y, ROW);
}

static void band_rect(int band_y, int band_h, int x, int y, int w, int h, uint16_t color)
{
    int y0 = y > band_y ? y : band_y;
    int y1 = y + h < band_y + band_h ? y + h : band_y + band_h;
    int x0 = x < 0 ? 0 : x;
    int x1 = x + w > WIDTH ? WIDTH : x + w;
    for (int row = y0; row < y1; ++row)
        for (int col = x0; col < x1; ++col)
            pixels[(row - band_y) * WIDTH + col] = color;
}

static bool in_round_rect(int px, int py, int x, int y, int w, int h, int r)
{
    if (px < x || px >= x + w || py < y || py >= y + h) return false;
    int dx = 0, dy = 0;
    if (px < x + r) dx = (x + r) - px;
    else if (px >= x + w - r) dx = px - (x + w - r - 1);
    if (py < y + r) dy = (y + r) - py;
    else if (py >= y + h - r) dy = py - (y + h - r - 1);
    return dx * dx + dy * dy <= r * r;
}

static void band_round_rect(int band_y, int band_h, int x, int y, int w, int h, int r, uint16_t color)
{
    int y0 = y > band_y ? y : band_y;
    int y1 = y + h < band_y + band_h ? y + h : band_y + band_h;
    int x0 = x < 0 ? 0 : x;
    int x1 = x + w > WIDTH ? WIDTH : x + w;
    for (int row = y0; row < y1; ++row)
        for (int col = x0; col < x1; ++col)
            if (in_round_rect(col, row, x, y, w, h, r))
                pixels[(row - band_y) * WIDTH + col] = color;
}

static bool is_finder_cell(int col, int row, int size)
{
    return (col < 7 && row < 7) || (col >= size - 7 && row < 7) || (col < 7 && row >= size - 7);
}

static void draw_finder(int band_y, int band_h, int x, int y, int s, uint16_t dark, uint16_t light)
{
    band_round_rect(band_y, band_h, x, y, 7 * s, 7 * s, s + 2, dark);
    band_round_rect(band_y, band_h, x + s, y + s, 5 * s, 5 * s, s, light);
    band_round_rect(band_y, band_h, x + 2 * s, y + 2 * s, 3 * s, 3 * s, s / 2 + 1, dark);
}

static void prepare_install_qr(void)
{
    static const char hex[] = "0123456789abcdef";
    uint8_t mac[6] = {0};
    qr_ready = false;
    device_serial[0] = '\0';
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) return;
    for (unsigned i = 0; i < 6; ++i) {
        device_serial[i * 2] = hex[(mac[i] >> 4) & 0x0f];
        device_serial[i * 2 + 1] = hex[mac[i] & 0x0f];
    }
    device_serial[12] = '\0';
#if PASSPORT_XIAOZHI_EN
    static const char prefix[] = "https://ai-passport.folotoy.com/install/";
#else
    static const char prefix[] = "https://ai-passport.folotoy.cn/install/";
#endif
    char url[sizeof prefix + 12];
    snprintf(url, sizeof url, "%s%s", prefix, device_serial);
    uint8_t scratch[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_VERSION_MAX)];
    qr_ready = qrcodegen_encodeText(url, scratch, qr_modules, qrcodegen_Ecc_QUARTILE,
                                    1, QR_VERSION_MAX, qrcodegen_Mask_AUTO, true);
}

static void draw_install_qr(void)
{
    const uint16_t accent = lcd_color(ACCENT, 3);
    const uint16_t border = lcd_color(0x46525c, 3);
    const uint16_t paper = lcd_color(0xf7f7f0, 3);
    const uint16_t dark = lcd_color(0x101010, 3);
    const uint16_t emblem_bg = lcd_color(0x101418, 3);
    const int size = qr_ready ? qrcodegen_getSize(qr_modules) : 0;
    const int scale = size > 0 ? (size <= 37 ? 4 : (148 / size)) : 0;
    const int qr_px = size * scale;
    const int qr_x = QR_CARD_X + (QR_CARD_W - qr_px) / 2;
    const int qr_y = QR_CARD_Y + (QR_CARD_H - qr_px) / 2;
    const int fx = QR_CARD_X - 4, fy = QR_CARD_Y - 4, fw = QR_CARD_W + 8, fh = QR_CARD_H + 8;
    const int arm = 14, th = 2;
    const int cx = QR_CARD_X + QR_CARD_W / 2, cy = QR_CARD_Y + QR_CARD_H / 2;

    for (int band_y = QR_BAND_TOP; band_y < QR_BAND_TOP + QR_BAND_HEIGHT; band_y += ROW) {
        int band_h = QR_BAND_TOP + QR_BAND_HEIGHT - band_y;
        if (band_h > ROW) band_h = ROW;
        memset(pixels, 0, (size_t)band_h * WIDTH * sizeof *pixels);

        /* Subtle viewfinder corner brackets in warm accent outside the QR card. */
        band_rect(band_y, band_h, fx, fy, arm, th, accent);
        band_rect(band_y, band_h, fx, fy, th, arm, accent);
        band_rect(band_y, band_h, fx + fw - arm, fy, arm, th, accent);
        band_rect(band_y, band_h, fx + fw - th, fy, th, arm, accent);
        band_rect(band_y, band_h, fx, fy + fh - th, arm, th, accent);
        band_rect(band_y, band_h, fx, fy + fh - arm, th, arm, accent);
        band_rect(band_y, band_h, fx + fw - arm, fy + fh - th, arm, th, accent);
        band_rect(band_y, band_h, fx + fw - th, fy + fh - arm, th, arm, accent);

        /* Crisp off-white rounded card with 1px subtle border. */
        band_round_rect(band_y, band_h, QR_CARD_X - 1, QR_CARD_Y - 1, QR_CARD_W + 2, QR_CARD_H + 2, 15, border);
        band_round_rect(band_y, band_h, QR_CARD_X, QR_CARD_Y, QR_CARD_W, QR_CARD_H, 14, paper);

        if (qr_ready && scale > 0) {
            for (int r = 0; r < size; ++r) {
                int top = qr_y + r * scale;
                if (top >= band_y + band_h || top + scale <= band_y) continue;
                for (int c = 0; c < size; ++c) {
                    if (is_finder_cell(c, r, size)) continue;
                    if (qrcodegen_getModule(qr_modules, c, r))
                        band_rect(band_y, band_h, qr_x + c * scale, top, scale, scale, dark);
                }
            }
            draw_finder(band_y, band_h, qr_x, qr_y, scale, dark, paper);
            draw_finder(band_y, band_h, qr_x + (size - 7) * scale, qr_y, scale, dark, paper);
            draw_finder(band_y, band_h, qr_x, qr_y + (size - 7) * scale, scale, dark, paper);

            /* Minimalist centered Passport emblem (~2% of QR area, well inside 25% ECC_Q). */
            band_round_rect(band_y, band_h, cx - 14, cy - 14, 28, 28, 7, paper);
            band_round_rect(band_y, band_h, cx - 11, cy - 11, 22, 22, 5, emblem_bg);
            band_round_rect(band_y, band_h, cx - 7, cy - 7, 14, 14, 4, accent);
            band_round_rect(band_y, band_h, cx - 5, cy - 5, 10, 10, 3, emblem_bg);
            band_round_rect(band_y, band_h, cx - 2, cy - 2, 4, 4, 1, accent);
        }
        (void)send_rows(band_y, band_h);
    }
}

static void display_task(void *arg)
{
    (void)arg;
    if (factory_handoff) {
        draw_text(120, &row_factory_title, ACCENT);
        draw_text(160, &row_factory_release, INK);
        for (;;) vTaskDelay(pdMS_TO_TICKS(500));
    } else if (self_update) {
        draw_text(20, &row_ota_title, INK);
        draw_text(65, &row_ota_project, INK);
    } else {
        draw_text(6, &row_title, INK);
        draw_install_qr();
        draw_text(212, &row_scan_tip, INK);
        draw_tail_row(236, device_serial[0] ? device_serial + 8 : NULL, ACCENT);
    }
    const guide_row_t *previous = NULL;
    unsigned previous_percent = 101;
    for (;;) {
        taskENTER_CRITICAL(&status_lock);
        const guide_row_t *status = current;
        unsigned percent = progress;
        taskEXIT_CRITICAL(&status_lock);
        if (status != previous || percent != previous_percent) {
            if (status != previous) {
                const guide_row_t *hint = &row_power;
                if (status == &row_waiting) hint = &row_network;
                else if (status == &row_wifi) hint = &row_connecting;
                else if (status == &row_choose) hint = &row_install;
                else if (status == &row_done) hint = &row_restart;
                else if (status == &row_error) hint = &row_retry;
                if (status == &row_ota_unchanged) hint = &row_restart;
                else if (status == &row_ota_retry) hint = &row_ota_rescue;
                draw_text(self_update ? 141 : 263, status, ACCENT);
                draw_text(self_update ? 225 : 291, hint, INK);
            }
            memset(pixels, 0, WIDTH * 3 * sizeof *pixels);
            if (status == &row_download || status == &row_ota_write || status == &row_done) {
                unsigned filled = status == &row_done ? PROGRESS_W : PROGRESS_W * percent / 100;
                for (unsigned y = 0; y < 3; ++y)
                    for (unsigned x = 0; x < PROGRESS_W; ++x)
                        pixels[y * WIDTH + PROGRESS_X + x] = x < filled ? lcd_color(ACCENT, 3) : lcd_color(0x30414c, 3);
            }
            (void)send_rows(self_update ? 187 : 287, 3);
            previous = status;
            previous_percent = percent;
        }
        vTaskDelay(pdMS_TO_TICKS(300));
    }
}

esp_err_t ui_min_init(void)
{
    prepare_install_qr();
    esp_err_t err = bsp_display_init();
    if (err != ESP_OK) return err;
    transferred = xSemaphoreCreateBinary();
    if (!transferred) return ESP_ERR_NO_MEM;
    esp_lcd_panel_io_callbacks_t callbacks = {.on_color_trans_done = on_transfer};
    err = esp_lcd_panel_io_register_event_callbacks(bsp_display_io(), &callbacks, NULL);
    if (err != ESP_OK) return err;
    for (int y = 0; y < HEIGHT; y += ROW) {
        err = send_rows(y, y + ROW > HEIGHT ? HEIGHT - y : ROW);
        if (err != ESP_OK) return err;
    }
    bsp_display_backlight(75);
    return xTaskCreate(display_task, "install_ui", 4096, NULL, 2, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void ui_min_show(const char *status, unsigned percent)
{
    static const struct { const char *name; const guide_row_t *row; } states[] = {
        {"OTA WIFI", &row_ota_wifi}, {"OTA WRITE", &row_ota_write},
        {"OTA UNCHANGED", &row_ota_unchanged}, {"OTA RETRY", &row_ota_retry},
        {"WAIT", &row_waiting}, {"WIFI", &row_wifi}, {"WIFI READY", &row_choose},
        {"DOWNLOAD", &row_download}, {"VERIFY", &row_verify}, {"DONE", &row_done}, {"ERROR", &row_error},
    };
    const guide_row_t *row = &row_error;
    for (unsigned i = 0; i < sizeof states / sizeof states[0]; ++i)
        if (!strcmp(status, states[i].name)) { row = states[i].row; break; }
    taskENTER_CRITICAL(&status_lock);
    current = row;
    progress = percent > 100 ? 100 : percent;
    taskEXIT_CRITICAL(&status_lock);
}
