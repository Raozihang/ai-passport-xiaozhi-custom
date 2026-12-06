#include "presentation/ui_boot.h"
#include "presentation/ui_xiaozhi.h"
#include "lvgl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint16_t buffer[240*20],screen[240*320];
static unsigned home_draws;
static void count_home_draw(lv_event_t*e){(void)e;home_draws++;}
static void flush(lv_display_t*d,const lv_area_t*a,uint8_t*p){
 const uint16_t*src=(const uint16_t*)p;
 for(int y=a->y1;y<=a->y2;y++)for(int x=a->x1;x<=a->x2;x++)screen[y*240+x]=*src++;
 lv_display_flush_ready(d);
}
static void step(unsigned ms){lv_tick_inc(ms);lv_timer_handler();lv_refr_now(NULL);}
static void ppm(const char*dir,unsigned n,unsigned age){
 char name[1024];snprintf(name,sizeof name,"%s/frame-%02u-%04u.ppm",dir,n,age);FILE*f=fopen(name,"wb");assert(f);fprintf(f,"P6\n240 320\n255\n");
 for(unsigned i=0;i<240*320;i++){uint16_t p=screen[i];unsigned char c[3]={(p>>11)*255/31,((p>>5)&63)*255/63,(p&31)*255/31};assert(fwrite(c,1,3,f)==3);}fclose(f);
}
static void dark_corners(void){
 unsigned corners[]={0,239,240*319,240*320-1};
 for(unsigned i=0;i<4;i++){uint16_t p=screen[corners[i]];assert((p>>11)<=1&&((p>>5)&63)<=2&&(p&31)<=2);}
}
static bool hidden(lv_obj_t*o){return lv_obj_has_flag(o,LV_OBJ_FLAG_HIDDEN);}
static unsigned r5(uint16_t p){return p>>11;}
static unsigned b5(uint16_t p){return p&31;}

int main(int argc,char**argv){
 assert(argc==1||argc==2);
 lv_init();lv_display_t*d=lv_display_create(240,320);lv_display_set_color_format(d,LV_COLOR_FORMAT_RGB565);
 lv_display_set_buffers(d,buffer,NULL,sizeof buffer,LV_DISPLAY_RENDER_MODE_PARTIAL);lv_display_set_flush_cb(d,flush);
 lv_obj_t*home=lv_screen_active();unsigned before=lv_obj_get_child_count(lv_layer_top());
 lv_obj_add_event_cb(home,count_home_draw,LV_EVENT_DRAW_POST,NULL);step(33);unsigned home_before=home_draws;
 assert(ui_boot_open()&&ui_boot_open());assert(!ui_boot_drawn());
 assert(lv_obj_get_style_opa_layered(home,0)==LV_OPA_TRANSP);
 lv_obj_t*overlay=lv_obj_get_child(lv_layer_top(),-1);
 assert(lv_obj_get_child_count(overlay)==5);
 lv_obj_t*arm_l=lv_obj_get_child(overlay,0),*arm_r=lv_obj_get_child(overlay,1);
 lv_obj_t*grip=lv_obj_get_child(overlay,2),*logo=lv_obj_get_child(overlay,3),*tag=lv_obj_get_child(overlay,4);
 lv_obj_check_type(arm_l,&lv_image_class);lv_obj_check_type(logo,&lv_image_class);
 // The first frame is drawn after a slow flush; the storyboard starts there.
 step(33);assert(ui_boot_drawn());
 unsigned age=0,shot=0;
 /* Twelve storyboard frames captured for review: arms in, clasp, fade, brand. */
#define SHOT_AT(target) do{assert((target)>=age);if((target)>age){step((target)-age);age=(target);} \
  dark_corners();assert(home_draws==home_before);unsigned frame=shot++;if(argc==2)ppm(argv[1],frame,age);}while(0)
 SHOT_AT(0);
 assert(lv_obj_get_x(arm_l)==-96&&lv_obj_get_x(arm_r)==240);
 assert(lv_obj_get_y(arm_l)==183&&hidden(grip)&&hidden(logo)&&hidden(tag));
 SHOT_AT(300);
 assert(lv_obj_get_x(arm_l)>-96&&lv_obj_get_x(arm_l)<24);
 assert(lv_obj_get_x(arm_r)>120&&lv_obj_get_x(arm_r)<240);
 SHOT_AT(600);
 SHOT_AT(1050);
 assert(lv_obj_get_x(arm_l)==24&&lv_obj_get_x(arm_r)==120);
 assert(!hidden(grip)&&hidden(logo)&&hidden(tag));
 assert(lv_obj_get_style_opa(arm_l,0)==LV_OPA_COVER);
 SHOT_AT(1200);
 SHOT_AT(1350);
 SHOT_AT(1550);
 assert(lv_obj_get_style_opa(arm_l,0)>0&&lv_obj_get_style_opa(arm_l,0)<LV_OPA_COVER);
 assert(lv_obj_get_style_opa(grip,0)==lv_obj_get_style_opa(arm_l,0));
 SHOT_AT(1700);
 assert(hidden(arm_l)&&hidden(arm_r)&&hidden(grip));
 assert(hidden(logo)&&hidden(tag));      // wordmark fade starts exactly here
 SHOT_AT(1900);
 assert(!hidden(logo)&&lv_obj_get_style_opa(logo,0)>0&&lv_obj_get_style_opa(logo,0)<LV_OPA_COVER);
 SHOT_AT(2100);
 assert(lv_obj_get_style_opa(logo,0)==LV_OPA_COVER);
 SHOT_AT(2250);
 assert(!hidden(tag)&&lv_obj_get_style_opa(tag,0)==LV_OPA_COVER);
 SHOT_AT(2400);
 assert(shot==12);
 // Settled view: only the centred wordmark and tagline remain.
 assert(!hidden(logo)&&!hidden(tag)&&hidden(arm_l)&&hidden(arm_r)&&hidden(grip));
 assert(lv_obj_get_x(logo)==39&&lv_obj_get_y(logo)==125);
 assert(lv_obj_get_x(tag)==27&&lv_obj_get_y(tag)==181);
 for(unsigned y=0;y<320;y++)for(unsigned x=0;x<240;x++){
  bool in_logo=x>=39&&x<39+162&&y>=125&&y<125+42;
  bool in_tag=x>=27&&x<27+186&&y>=181&&y<181+14;
  if(!in_logo&&!in_tag)assert(screen[y*240+x]==0);
 }
 unsigned blue=0;for(unsigned y=125;y<125+42;y++)for(unsigned x=39;x<39+162;x++){
  uint16_t p=screen[y*240+x];if(b5(p)>r5(p)+10&&b5(p)>20)blue++;}
 assert(blue>2500);
 unsigned tag_pixels=0;for(unsigned y=181;y<181+14;y++)for(unsigned x=27;x<27+186;x++)
  if(screen[y*240+x]!=0)tag_pixels++;
 assert(tag_pixels>700);
 // Reopening after the XiaoZhi page exists keeps the overlay as a clean top layer.
 xz_view_t view={.phase=XZ_BOOT};ui_xiaozhi_open(&view,NULL);step(33);dark_corners();
 ui_boot_close();ui_boot_close();ui_xiaozhi_close();step(40);
 assert(lv_screen_active()==home&&lv_obj_get_child_count(lv_layer_top())==before);
 assert(lv_obj_get_style_opa_layered(home,0)==LV_OPA_COVER&&home_draws>home_before);
 // 100 complete/interrupted overlay lifetimes: no LVGL heap growth or leak.
 lv_mem_monitor_t initial,last;lv_mem_monitor(&initial);
 for(unsigned cycle=0;cycle<100;cycle++){
  assert(ui_boot_open());step(33);assert(ui_boot_drawn());
  step(cycle%2?90:3000);dark_corners();ui_boot_close();step(40);assert(lv_mem_test()==LV_RESULT_OK);
 }
 lv_mem_monitor(&last);
 /* No live block may grow; only an 8-byte allocator split is tolerated. */
 assert(initial.used_cnt==last.used_cnt&&last.free_size+64>=initial.free_size);
 printf("Nokia boot overlay: 12-frame storyboard, Flash A4 masks, 100 interrupted/completed lifetimes; LVGL peak %u bytes.\n",(unsigned)last.max_used);
 return 0;
}
