// Included by ui.c. Mutations are serialized by the LVGL lock. Read only PMU.
#include "life.h"
#include "esp_timer.h"
#include "esp_rom_crc.h"
#include "driver/i2c_master.h"
#include "freertos/queue.h"
#include <stdatomic.h>
extern bool xixi_audio_busy(void);
extern void companion_chirp(void);
static life_t buddy;
static bool wearing;
static uint32_t revision, saved, changed;
static bool storage_ok;
typedef struct {
    uint32_t version,seq;
    life_t life;
    uint32_t crc;
} life_save_t;
static QueueHandle_t life_saves;
static atomic_uint saved_seq;
static atomic_bool save_failed;
static lv_obj_t *life_caption,*life_footer,*egg,*bowl,*spark[12],*moon;
static int64_t next_minute,last_touch=-10000000LL,last_key=-300000000LL,fx_until,restart_until;
static int last_stage=-1;
static unsigned fireworks;
static char feedback[48],voice_hint[30];
static int battery_level=-1;
static bool charging;
static int64_t now_ms(void){return esp_timer_get_time()/1000;}
static uint32_t sum_life(const life_save_t *s){
    return esp_rom_crc32_le(0,(const uint8_t *)s,offsetof(life_save_t,crc));
}
static bool valid_life(const life_save_t *s){
    return s->version==1 && s->crc==sum_life(s) && s->life.stage<=7 &&
           s->life.food<=100 && s->life.today<=150 && s->life.minute<1440 &&
           s->life.sleep_start<24 && s->life.sleep_end<24;
}
static void life_writer(void *arg){
    life_save_t s;
    for(;;){
        if(xQueueReceive(life_saves,&s,portMAX_DELAY)!=pdTRUE) continue;
        nvs_handle_t h;
        bool ok=false;
        if(nvs_open("xixi_life",NVS_READWRITE,&h)==ESP_OK){
            ok=nvs_set_blob(h,s.seq&1?"a":"b",&s,sizeof s)==ESP_OK && nvs_commit(h)==ESP_OK;
            nvs_close(h);
        }
        if(ok) atomic_store(&saved_seq,s.seq);
        atomic_store(&save_failed,!ok);
    }
}
static uint32_t life_flush(void){
    if(!life_saves) return 0;
    life_save_t s={.version=1,.seq=++revision,.life=buddy};
    s.crc=sum_life(&s);
    if(xQueueOverwrite(life_saves,&s)!=pdPASS) return 0;
    saved=changed;
    return s.seq;
}
static bool life_wait(uint32_t seq){
    if(!seq) return false;
    for(int i=0;i<60;i++){
        if((int32_t)(atomic_load(&saved_seq)-seq)>=0) return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}
#include "wall_clock.h"
static void life_load(void){
    life_init(&buddy);
    nvs_handle_t h;
    if(nvs_open("xixi_life",NVS_READONLY,&h)==ESP_OK){
        for(int i=0;i<2;i++){
            life_save_t s; size_t n=sizeof s;
            if(nvs_get_blob(h,i?"a":"b",&s,&n)==ESP_OK && n==sizeof s &&
               valid_life(&s) && s.seq>revision){buddy=s.life;revision=s.seq;}
        }
        nvs_close(h);
    }
    atomic_store(&saved_seq,revision);
    life_saves=xQueueCreate(1,sizeof(life_save_t));
    storage_ok=life_saves && xTaskCreate(life_writer,"life_save",4096,NULL,2,NULL)==pdPASS;
    if(!storage_ok) life_saves=NULL;
    next_minute=now_ms()+60000;
}
static void life_feedback(const char *s){
    snprintf(feedback,sizeof feedback,"%s",s);
    fx_until=now_ms()+2400;
}
static void buddy_action(int action){
    if(buddy.dead) return;
    int64_t t=now_ms();
    if(action<=1){
        if(t-last_touch<10000){life_feedback("Cuddle!");return;}
        last_touch=t;
    }
    if(action==2){
        if(t-last_key<300000){life_feedback("Button task cooling down");return;}
        last_key=t;
    }
    unsigned before=buddy.today, prev=buddy.stage, gifts=buddy.gifts;
    life_act(&buddy,action);
    changed++;
    if(prev!=buddy.stage || gifts!=buddy.gifts || (before<150 && buddy.today==150) || action==3)life_flush();
    if((before<100 && buddy.today>=100)||(before<150 && buddy.today>=150)){
        fireworks=buddy.today==150?2:1;
        life_feedback(fireworks==2?"Daily goal! 150 XP":"100 XP!");
    }else if(prev!=buddy.stage)life_feedback(prev?"Growing up!":"Hello, baby!");
    else{
        snprintf(feedback,sizeof feedback,"+%u XP   %s", (unsigned)buddy.today-before, buddy.stage?"Yum!":"Tap to hatch");
        fx_until=t+1900;
    }
    if(pet_view_img && !pet_view_st)pet_view_play(extra_active()?(action==0?14:11):(action==3?4:3),false);
}
void companion_key(void){
    if(!ui_lock())return;
    if(!lv_obj_is_hidden(s_home) && !xixi_audio_busy() && !screen_off && !buddy.dead)
        buddy_action(2);
    ui_unlock();
}
static void touch_buddy(lv_event_t *e){
    if(xixi_audio_busy())return;
    if(buddy.dead){
        if(now_ms()<restart_until){life_restart(&buddy);wearing=false;changed++;life_flush();restart_until=0;life_feedback("New egg!");}
        else {restart_until=now_ms()+4000;life_feedback("Tap again for a new egg");}
        return;
    }
    lv_point_t p={0};
    lv_indev_t *in=lv_event_get_indev(e);
    if(in)lv_indev_get_point(in,&p);
    buddy_action(p.y>262?1:0);
}
static void read_power(void){
    static i2c_master_dev_handle_t dev;
    battery_level=-1;charging=false;
    if(!dev){
        i2c_master_bus_handle_t bus=bsp_i2c_get_handle();
        if(!bus || i2c_master_probe(bus,0x34,15)!=ESP_OK)return;
        i2c_device_config_t cfg={.device_address=0x34,.scl_speed_hz=100000,.dev_addr_length=I2C_ADDR_BIT_LEN_7};
        if(i2c_master_bus_add_device(bus,&cfg,&dev)!=ESP_OK)return;
    }
    uint8_t r=0,v[2],pct;
    if(i2c_master_transmit_receive(dev,&r,1,v,2,15)!=ESP_OK || !(v[0]&8))return;
    charging=(v[0]&32) && ((v[1]>>5)&3)==1;
    r=0xa4;
    if(i2c_master_transmit_receive(dev,&r,1,&pct,1,15)==ESP_OK && pct<=100)battery_level=pct;
}
static lv_image_dsc_t sky_img;
static lv_obj_t *backdrop,*toy,*coat,*quilt;
static int64_t nap_until;
static void play_item(lv_event_t *e){
    if(xixi_audio_busy() || buddy.dead || !buddy.stage)return;
    lv_obj_t *obj=lv_event_get_target(e);
    if(obj==toy){if(pet_view_img)pet_view_play(4,false);life_feedback("Play time!");}
    else if(obj==coat){wearing=!wearing;life_feedback(wearing?"Outfit on":"Outfit off");}
    else {nap_until=now_ms()+30000;life_feedback("Nap time");}
}
static lv_obj_t *item(int w,int h,int x,int y,uint32_t ink){
    lv_obj_t *o=lv_obj_create(s_home);style_panel(o,ink,10);
    lv_obj_set_scrollable(o,false);lv_obj_set_size(o,w,h);lv_obj_set_pos(o,x,y);
    lv_obj_add_event_cb(o,play_item,LV_EVENT_SHORT_CLICKED,NULL);
    lv_obj_set_hidden(o,true);return o;
}
#include "egg.h"
static void life_build(void){
    sky=heap_caps_aligned_alloc(64,LAND*LAND*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(sky){
        sky_img.header.magic=LV_IMAGE_HEADER_MAGIC;
        sky_img.header.cf=LV_COLOR_FORMAT_RGB565;
        sky_img.header.w=sky_img.header.h=LAND;sky_img.header.stride=LAND*2;
        sky_img.data_size=LAND*LAND*2;sky_img.data=(const uint8_t*)sky;
        backdrop=lv_image_create(s_home);lv_image_set_src(backdrop,&sky_img);
        lv_obj_set_clickable(backdrop,false);lv_obj_move_to_index(backdrop,0);
    }
    toy=item(34,34,84,297,0xff8d5a);lv_obj_set_style_radius(toy,17,0);
    coat=item(45,19,331,265,0xe3625d);
    quilt=item(64,24,122,310,0x8ab6e4);

    life_load();wall_init();
    egg=lv_image_create(s_home);
    lv_obj_set_clickable(egg,true);
    lv_obj_set_scrollable(egg,false);
    lv_obj_add_event_cb(egg,touch_buddy,LV_EVENT_SHORT_CLICKED,NULL);
    life_caption=make_label(s_home,"",0xFFD98B,&lv_font_montserrat_14);
    lv_obj_align(life_caption,LV_ALIGN_TOP_MID,0,60);
    life_footer=make_label(s_home,"",0xFFFFFF,&lv_font_montserrat_14);
    lv_obj_align(life_footer,LV_ALIGN_BOTTOM_MID,0,-54);
    bowl=lv_obj_create(s_home);style_panel(bowl,0xED894F,10);
    lv_obj_set_size(bowl,50,19);lv_obj_set_pos(bowl,320,310);
    lv_obj_add_event_cb(bowl,touch_buddy,LV_EVENT_SHORT_CLICKED,NULL);
    moon=make_label(s_home,"Z z z",0xA2D1FF,&lv_font_montserrat_14);
    lv_obj_set_pos(moon,304,126);
    for(unsigned i=0;i<12;i++){
        spark[i]=lv_obj_create(s_home);style_panel(spark[i],i%2?0xFFD174:0x5DF8D8,3);
        lv_obj_set_size(spark[i],6,6);lv_obj_set_hidden(spark[i],true);
        lv_obj_set_clickable(spark[i],false);
    }
}
static atomic_bool successful_turn;
void companion_answered(void){atomic_store(&successful_turn,true);}
static void life_draw(lv_timer_t *timer){
    if(atomic_exchange(&successful_turn,false))buddy_action(3);
    (void)timer;
    static const int8_t dx[]={0,5,9,10,9,5,0,-5,-9,-10,-9,-5};
    static int64_t power_at, next_save, activity_at;

    int64_t now=now_ms();
    if(now>=next_minute){
        unsigned n=(unsigned)((now-next_minute)/60000)+1;
        unsigned prev=buddy.stage;
        bool dead=buddy.dead;
        life_tick(&buddy,n);
        next_minute+=60000LL*n; changed++;
        if(prev!=buddy.stage || dead!=buddy.dead)life_flush();
    }
    bool busy=xixi_audio_busy();
    if(!busy && now>=next_save){
        if(changed!=saved || atomic_load(&save_failed))life_flush();
        next_save=now+60000;
    }
    if(!busy && now>=power_at){read_power();power_at=now+30000;}
    bool chirp_now=buddy.snd_cry || buddy.snd_idle;
    buddy.snd_cry=buddy.snd_idle=0;
    if(lv_obj_is_hidden(s_home) || screen_off)return;
    if(busy)nap_until=0;
    bool sleeping=(charging||life_sleeping(&buddy)||now<nap_until) && !busy && !buddy.dead;
    static int painted=-1;
    int light=buddy.date_ok?daylight(buddy.minute):2;
    int scene=buddy.gifts+16*light+64*sleeping;
    if(sky && painted!=scene){
        landscape(sky,light,buddy.gifts,sleeping);
        lv_image_cache_drop(&sky_img);
        lv_obj_invalidate(backdrop);
        painted=scene;last_stage=-1;
    }
    bool show_egg=(!buddy.stage || buddy.dead) && !busy;
    bool hide=show_egg || busy || notice_visible;
    lv_obj_set_hidden(toy,hide || sleeping || buddy.gifts<4);
    lv_obj_set_hidden(coat,hide || sleeping || buddy.gifts<6);
    lv_obj_set_hidden(quilt,hide || buddy.gifts<3);
    if(buddy.gifts>=6 && !hide)lv_obj_set_pos(coat,wearing?210:331,wearing?245:265);
    if(!hide && buddy.gifts>=3){
        lv_obj_set_size(quilt,sleeping?236:64,sleeping?45:24);
        lv_obj_set_pos(quilt,sleeping?115:122,sleeping?285:310);
    }
    if(pet_view_img){
        lv_obj_set_hidden(pet_view_img,show_egg);
        if(last_stage!=buddy.stage){
            last_stage=buddy.stage;
            if(life_scale!=(unsigned)buddy.stage && (flight_size || gallery.slots[pet_view_sel].size)){
                unsigned previous=life_scale;
                life_scale=buddy.stage;
                if(pet_view_map(pet_view_sel)!=ESP_OK){life_scale=previous;last_stage=-1;}
            }else life_scale=buddy.stage;
            pet_view_shown=UINT32_MAX;pet_view_show_frame();
        }
    }
    lv_obj_set_hidden(egg,!show_egg);
    if(show_egg)shell_draw(buddy.dead?0:buddy.xp>=15?3:buddy.xp>=10?2:buddy.xp>=5?1:0,scene);
    bool fx=now<fx_until;
    if(!fx)fireworks=0;
    for(int i=0;i<12;i++){
        bool on=fireworks && !busy && !notice_visible;
        lv_obj_set_hidden(spark[i],!on);
        if(on){int r=1+(now/90)%(fireworks+4);
          lv_obj_set_pos(spark[i],(i%2?340:120)+dx[i]*r,155+dx[(i+3)%12]*r);}
    }
    lv_obj_set_hidden(moon,!sleeping || show_egg);
    lv_obj_set_hidden(bowl,show_egg || busy || sleeping || buddy.food>70);
    ui_set_text(life_caption,"");
    ui_set_text(life_footer,(!storage_ok || atomic_load(&save_failed))?"Save failed":"");
    static int displayed=-1;
    int energy=charging?5:battery_level<0?-1:battery_level<=10?4:battery_level<=25?3:battery_level<=50?2:battery_level<=75?1:0;
    if(extra_active() && energy>=0 && !hide && !fx && !pet_view_st && displayed!=energy){
        power_frame=(unsigned)energy;
        pet_view_play(17,false);displayed=energy;activity_at=now+45000;
    }
    if(!busy && !notice_visible && !fx && (buddy.ev_giftbox || buddy.ev_bday || buddy.ev_fest || buddy.ev_unlock)){
        static const char *gift[]={"","Food bowl","Pillow","Bed","Toy ball","House","Outfit","Garden","New house"};
        if(buddy.ev_bday){life_feedback("Happy birthday!");buddy.ev_bday=0;}
        else if(buddy.ev_fest){life_feedback("Happy holidays!");buddy.ev_fest=0;}
        else if(buddy.ev_giftbox){life_feedback("7 days! Gift box");buddy.ev_giftbox=0;}
        else {life_feedback(gift[buddy.ev_unlock]);buddy.ev_unlock=0;}
        fireworks=1;if(extra_active())pet_view_play(15,false);
    }
    if(extra_active() && !busy && !show_egg && !pet_view_st){
        if(sleeping && pet_view_anim_row!=13 && pet_view_anim_row!=17)pet_view_play(13,true);
        if(!sleeping && pet_view_anim_row==13)pet_view_play(0,true);
        if(fireworks && pet_view_anim_row!=15 && fx && !sleeping)pet_view_play(15,false);
    }
    if(!busy && !sleeping && !show_egg && !notice_visible && !fx){
        if(now>=activity_at && pet_view_img && !pet_view_st && pet_view_anim_row==0){
            static unsigned turn;
            const uint8_t moves[]={1,7,2,3,1,extra_active()?16:4,2,4};
            pet_view_play(buddy.food<40?(extra_active()?12:6):moves[turn++%8],false);
            activity_at=now+45000;
        }
        if(!buddy.muted && chirp_now &&
           (battery_level<0 || battery_level>15)){
            companion_chirp();
        }
    }
}
cJSON *companion_command(cJSON *root,bool write){
    const cJSON *start=cJSON_GetObjectItemCaseSensitive(root,"sleep_start");
    const cJSON *end=cJSON_GetObjectItemCaseSensitive(root,"sleep_end");
    const cJSON *mute=cJSON_GetObjectItemCaseSensitive(root,"muted");
    const cJSON *minute=cJSON_GetObjectItemCaseSensitive(root,"minute");
    if(write && (!cJSON_IsNumber(start)|| !cJSON_IsNumber(end)|| !cJSON_IsBool(mute)||
       start->valuedouble!=start->valueint || end->valuedouble!=end->valueint ||
       start->valueint<0 || end->valueint<0 || start->valueint>23 || end->valueint>23 ||
       start->valueint==end->valueint))return NULL;
    if(!ui_lock())return NULL;
    const cJSON *date=cJSON_GetObjectItemCaseSensitive(root,"date");
    if(cJSON_IsNumber(date)){
        int v=date->valueint,y=v/10000,m=v/100%100,d=v%100;
        int old=buddy.year*10000+buddy.month*100+buddy.dom;
        if(y>=2025 && y<=2199 && d>=1 && d<=life_month_days(y,m) && v>=old){
            if(old && v>old){
                life_rollover(&buddy);
                if(v!=buddy.year*10000+buddy.month*100+buddy.dom)buddy.streak=0;
            }
            buddy.year=y;buddy.month=m;buddy.dom=d;buddy.date_ok=1;
            if(v!=old)changed++;
        }else minute=NULL;
    }
    if(write){
        buddy.sleep_start=start->valueint;buddy.sleep_end=end->valueint;
        buddy.muted=cJSON_IsTrue(mute);changed++;
    }
    if(cJSON_IsNumber(minute) && minute->valueint>=0 && minute->valueint<1440 && minute->valuedouble==minute->valueint){
        buddy.minute=minute->valueint;next_minute=now_ms()+60000;changed++;
        if(cJSON_IsNumber(date) && date->valueint==buddy.year*10000+buddy.month*100+buddy.dom)wall_sync();
    }
    life_t copy=buddy;
    uint32_t seq=write?life_flush():0;
    ui_unlock();
    if(write && !life_wait(seq))return NULL;
    cJSON *obj=cJSON_CreateObject();
    if(!obj)return NULL;
#define LIFE_FIELD(x) cJSON_AddNumberToObject(obj,#x,copy.x)
    LIFE_FIELD(day); LIFE_FIELD(stage); LIFE_FIELD(xp); LIFE_FIELD(today);
    cJSON_AddNumberToObject(obj,"food",(copy.food_x+59)/60); LIFE_FIELD(zero_min); LIFE_FIELD(generation); LIFE_FIELD(branch);
    LIFE_FIELD(pat); LIFE_FIELD(feed); LIFE_FIELD(talk); LIFE_FIELD(sent); LIFE_FIELD(key);
    LIFE_FIELD(done); LIFE_FIELD(streak); LIFE_FIELD(gifts); LIFE_FIELD(sleep_start);
    LIFE_FIELD(sleep_end); LIFE_FIELD(muted); LIFE_FIELD(dead);
#undef LIFE_FIELD
    return obj;
}
