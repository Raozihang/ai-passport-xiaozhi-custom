#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

typedef int esp_err_t, esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t;
typedef int BaseType_t, SemaphoreHandle_t, portMUX_TYPE;
typedef enum { ESP_MAC_WIFI_STA = 0 } esp_mac_type_t;
typedef struct { bool (*on_color_trans_done)(int, int *, void *); } esp_lcd_panel_io_callbacks_t;
enum { portMUX_INITIALIZER_UNLOCKED, ESP_OK = 0, ESP_FAIL = 1, ESP_ERR_NO_MEM = 2,
       pdFALSE = 0, pdTRUE = 1, pdPASS = 1, portMAX_DELAY = 100 };
#define pdMS_TO_TICKS(x) (x)
#define taskENTER_CRITICAL(lock) ((void)(lock))
#define taskEXIT_CRITICAL(lock) ((void)(lock))
static uint16_t screen[320][240], waiting[320][240];
static bool outstanding;
static void (*task)(void *);
static const char *preview;
static jmp_buf done;
static esp_lcd_panel_io_callbacks_t callbacks;
static esp_err_t esp_read_mac(uint8_t *mac, esp_mac_type_t type)
{
    static const uint8_t sample[6] = {0x98, 0xc3, 0x77, 0xf5, 0xdf, 0x90};
    assert(type == ESP_MAC_WIFI_STA && mac != NULL);
    memcpy(mac, sample, sizeof sample);
    return ESP_OK;
}
static int bsp_display_init(void) { return ESP_OK; }
static int bsp_display_panel(void) { return 1; }
static int bsp_display_io(void) { return 2; }
static void bsp_display_backlight(unsigned percent) { assert(percent > 0); }
static int esp_lcd_panel_io_register_event_callbacks(int io, esp_lcd_panel_io_callbacks_t *cb, void *p)
{ assert(io==2 && !p); callbacks=*cb; return ESP_OK; }
static int esp_lcd_panel_draw_bitmap(int panel,int x0,int y0,int x1,int y1,const void *data)
{
    assert(panel==1 && x0==0 && x1==240 && y0>=0 && y1<=320 && y1>y0 && y1-y0<=24 && !outstanding);
    memcpy(screen[y0],data,(size_t)(y1-y0)*sizeof(screen[0]));
    callbacks.on_color_trans_done(2,NULL,NULL); return ESP_OK;
}
static int xSemaphoreCreateBinary(void) { return 1; }
static void xSemaphoreGiveFromISR(int sem,int *woke) { assert(sem==1);outstanding=true; *woke=pdFALSE; }
static void xSemaphoreTake(int sem,int timeout) { assert(sem==1 && timeout && outstanding);outstanding=false; }
static int xTaskCreate(void(*fn)(void*),const char *name,int stack,void *arg,int priority,void *handle)
{ (void)name;(void)priority;assert(stack>=2048 && !handle && !arg);task=fn;return pdPASS; }
static void vTaskDelay(int ticks);
#include "mobile_display.c"

static void expect_row(unsigned y, const guide_row_t *row, unsigned color)
{
    int x0 = row->width < WIDTH ? (WIDTH - (int)row->width) / 2 : 0;
    for (unsigned line=0; line<ROW; ++line) {
        for (unsigned x=0; x<WIDTH; ++x) {
            unsigned coverage = 0;
            if ((int)x >= x0 && (int)x < x0 + (int)row->width) {
                unsigned col = (unsigned)((int)x - x0);
                uint8_t value = row->bits[line * (row->width / 4) + col / 4];
                coverage = (value >> (6 - 2 * (col % 4))) & 3;
            }
            assert(screen[y+line][x] == lcd_color(color,coverage));
        }
    }
}

static void vTaskDelay(int ticks)
{
    static unsigned iteration;
    assert(ticks>0 && !outstanding);
    if (factory_handoff) {
        expect_row(120, &row_factory_title, ACCENT);
        expect_row(160, &row_factory_release, INK);
        longjmp(done, 1);
    }
    if (self_update) {
        static unsigned phase;
        const char *next[]={"OTA WRITE","OTA RETRY","OTA UNCHANGED","DONE"};
        const guide_row_t *labels[]={&row_ota_wifi,&row_ota_write,&row_ota_retry,&row_ota_unchanged,&row_done};
        expect_row(20,&row_ota_title,INK); expect_row(65,&row_ota_project,INK);
        expect_row(141,labels[phase],ACCENT);
        if (phase==1) assert(screen[187][PROGRESS_X + PROGRESS_W/2 - 1]==lcd_color(ACCENT,3)&&screen[187][PROGRESS_X + PROGRESS_W/2]!=lcd_color(ACCENT,3));
        if (phase==2) expect_row(225,&row_ota_rescue,INK);
        if (phase==4) longjmp(done,1);
        ui_min_show(next[phase++],50);
        return;
    }
    const char *const sequence[]={"WIFI","WIFI READY","DOWNLOAD","VERIFY","DONE","ERROR","WAIT"};
    const guide_row_t *states[]={&row_waiting,&row_wifi,&row_choose,&row_download,&row_verify,&row_done,&row_error,&row_waiting};
    const guide_row_t *hints[]={&row_network,&row_connecting,&row_install,&row_power,&row_power,&row_restart,&row_retry,&row_network};
    if (!iteration) {
        memcpy(waiting,screen,sizeof screen);
        assert(qr_ready);
        assert(!strcmp(device_serial, "98c377f5df90"));
        expect_row(6, &row_title, INK);
        expect_row(212, &row_scan_tip, INK);
        /* Verify rounded off-white QR card & accent viewfinder corners were drawn. */
        assert(screen[QR_CARD_Y - 4][QR_CARD_X - 4] == lcd_color(ACCENT, 3));
        assert(screen[QR_CARD_Y + 4][QR_CARD_X + 16] == lcd_color(0xf7f7f0, 3));
        /* Verify tail row has visible accent pixels for "或选设备尾号 DF90". */
        unsigned tail_lit = 0;
        for (unsigned y = 236; y < 260; ++y)
            for (unsigned x = 0; x < WIDTH; ++x)
                if (screen[y][x] != 0) ++tail_lit;
        assert(tail_lit > 100);
    } else assert(!memcmp(waiting,screen,263*sizeof screen[0]));
    expect_row(263,states[iteration],ACCENT);
    expect_row(291,hints[iteration],INK);
    if (iteration==3) assert(screen[287][PROGRESS_X]==lcd_color(ACCENT,3) && screen[287][PROGRESS_X + PROGRESS_W/2 - 1]==lcd_color(ACCENT,3) && screen[287][PROGRESS_X + PROGRESS_W/2]!=lcd_color(ACCENT,3));
    else if (iteration==5) assert(screen[287][PROGRESS_X + PROGRESS_W - 1]==lcd_color(ACCENT,3));
    else assert(screen[287][PROGRESS_X]==0 && screen[287][PROGRESS_X + PROGRESS_W - 1]==0);
    if (preview && (iteration==0 || iteration==2)) {
        char path[1024];
        int n=snprintf(path,sizeof path,"%s%s",preview,iteration==2?".ready":"");
        assert(n>0 && (size_t)n<sizeof path);
        FILE *file=fopen(path,"wb");
        assert(file && fwrite(screen,1,sizeof screen,file)==sizeof screen);fclose(file);
    }
    if (iteration==7) longjmp(done,1);
    ui_min_show(sequence[iteration++],50);
}

int main(int argc,char **argv)
{
    preview=argc==2?argv[1]:NULL;
    assert(ui_min_init()==ESP_OK && task);
    if (!setjmp(done)) task(NULL);
    ota_display_mode();
    assert(ui_min_init()==ESP_OK);
    if (!setjmp(done)) task(NULL);
    self_update = false;
    factory_display_mode();
    assert(ui_min_init()==ESP_OK);
    if (!setjmp(done)) task(NULL);
    return 0;
}
