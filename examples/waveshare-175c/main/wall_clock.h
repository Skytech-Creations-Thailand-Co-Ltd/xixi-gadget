#pragma once
// 1.75C PCF85063A. Keep the board RTC in local civil time, set only from
// an authenticated phone clock. Never age the pet for time spent powered off.
static i2c_master_dev_handle_t wall_rtc;
static int bcd_num(unsigned v){
    if((v&15)>9 || (v>>4)>9)return -1;
    return (int)(v>>4)*10+(int)(v&15);
}
static uint8_t rtc_bin(int v){return (uint8_t)((v/10)*16+v%10);}
static void wall_init(void){
    i2c_master_bus_handle_t bus=bsp_i2c_get_handle();
    if(!bus || i2c_master_probe(bus,0x51,15)!=ESP_OK)return;
    i2c_device_config_t cfg={.device_address=0x51,.scl_speed_hz=100000,.dev_addr_length=I2C_ADDR_BIT_LEN_7};
    if(i2c_master_bus_add_device(bus,&cfg,&wall_rtc)!=ESP_OK)return;
    uint8_t r=0,v[11];
    if(i2c_master_transmit_receive(wall_rtc,&r,1,v,sizeof v,20)!=ESP_OK || (v[0]&0x22)){
        i2c_master_bus_rm_device(wall_rtc);wall_rtc=NULL;return;
    }
    nvs_handle_t h;uint8_t synced=0;
    if(nvs_open("xixi_life",NVS_READONLY,&h)==ESP_OK){
        nvs_get_u8(h,"rtc_local",&synced);nvs_close(h);
    }
    if(!synced || v[4]&128)return;
    int m=bcd_num(v[5]),hr=bcd_num(v[6]),day=bcd_num(v[7]),mo=bcd_num(v[9]),yr=2000+bcd_num(v[10]);
    if(m<0||m>59||hr<0||hr>23||yr<2025||mo<1||mo>12||day<1||day>life_month_days(yr,mo))return;
    int date=yr*10000+mo*100+day,old=buddy.year*10000+buddy.month*100+buddy.dom;
    if(date<old)return;
    if(old && date>old){
        life_rollover(&buddy);
        if(date!=buddy.year*10000+buddy.month*100+buddy.dom)buddy.streak=0;
    }
    buddy.year=yr;buddy.month=mo;buddy.dom=day;buddy.minute=hr*60+m;buddy.date_ok=1;
    next_minute=now_ms()+1000*(60-bcd_num(v[4]));
}
static void wall_sync(void){
    if(!wall_rtc || !buddy.date_ok || buddy.year<2025 || buddy.year>2099)return;
    static const int t[]={0,3,2,5,0,3,5,1,4,6,2,4};
    int y=buddy.year-(buddy.month<3);
    int wd=(y+y/4-y/100+y/400+t[buddy.month-1]+buddy.dom)%7;
    uint8_t w[]={4,0,rtc_bin(buddy.minute%60),rtc_bin(buddy.minute/60),rtc_bin(buddy.dom),wd,rtc_bin(buddy.month),rtc_bin(buddy.year-2000)};
    if(i2c_master_transmit(wall_rtc,w,sizeof w,20)!=ESP_OK)return;
    nvs_handle_t h;
    if(nvs_open("xixi_life",NVS_READWRITE,&h)==ESP_OK){
        if(nvs_set_u8(h,"rtc_local",1)==ESP_OK)nvs_commit(h);
        nvs_close(h);
    }
}
