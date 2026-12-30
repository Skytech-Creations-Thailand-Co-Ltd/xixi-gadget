"""Run the firmware retry, Wi-Fi events and manual join with a fake radio/clock."""
from pathlib import Path
import subprocess
import tempfile

main = Path(__file__).resolve().parents[1] / "main"
store = (main / "wifi_store.c").read_text()
def section(start, end):
    a = store.index(start)
    return store[a:store.index(end, a)]

src = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "wifi_retry.h"
#define ESP_LOGW(...)
#define ESP_LOGI(...)
#define ESP_LOGE(...)
#define pdTRUE 1
#define pdFALSE 0
#define WIFI_EVENT 1
#define IP_EVENT 2
enum { WIFI_EVENT_STA_DISCONNECTED, WIFI_EVENT_STA_CONNECTED, IP_EVENT_STA_GOT_IP, IP_EVENT_STA_LOST_IP };
typedef int esp_event_base_t, EventBits_t;
typedef struct { unsigned char ssid[32]; unsigned ssid_len; int reason; } wifi_event_sta_connected_t;
typedef wifi_event_sta_connected_t wifi_event_sta_disconnected_t;
static int radio, held, pairing, attempts, drops, fail, bits;
static int64_t clock_ms;
static bool s_initialized=true,s_online,s_connected,s_connecting,s_scanning;
static wifi_retry_t s_retry;
static int64_t s_deadline_ms;
static int64_t now_ms(void){return clock_ms;}
static bool setup_ble_waiting_for_phone(void){return pairing;}
static bool setup_wifi_online(void){return s_online;}
static void *s_events=&bits;
#define xSemaphoreTake(m,t) (radio ? 0 : ++radio)
#define xSemaphoreGive(m) assert(--radio==0)
#define lock() assert(++held==1)
#define unlock() assert(--held==0)
#define xEventGroupClearBits(g,b) (bits &= ~(b))
#define xEventGroupSetBits(g,b) (bits |= (b))
#define profiles_store() assert(held)
#define esp_wifi_disconnect() assert(!held && radio && ++drops)
#define xEventGroupWaitBits(...) manual_wait()
static int manual_wait(void);
""" + section("#define WIFI_MAX_PROFILES", "static char s_ap_ssid") + r"""
static char s_ap_ssid[33];
static void str_copy(char *dst,size_t n,const char *src){snprintf(dst,n,"%s",src);}
static bool apply_config_and_connect(const char *ssid,const char *pass){
    assert(!held && radio && !s_online && !s_scanning);
    assert(!strcmp(ssid,s_target_ssid));
    assert(!strcmp(pass,!strcmp(ssid,"Office")?"a":"b"));
    attempts++;
    return !fail;
}
""" + section("static int profile_find", "static void profiles_load") + section(
    "static void wifi_event_handler", "static void wifi_monitor_task") + section(
    "static bool wifi_join_owned", "static bool wifi_forget_owned") + r"""
static void event(int type,const char *name){
    wifi_event_sta_connected_t e={.ssid_len=strlen(name)};
    memcpy(e.ssid,name,e.ssid_len);
    wifi_event_handler(NULL,WIFI_EVENT,type,&e);
}
static void up(const char *name){
    event(WIFI_EVENT_STA_CONNECTED,name);
    assert(!setup_wifi_online());
    wifi_event_handler(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    assert(setup_wifi_online() && (bits&WIFI_BIT_GOT_IP));
}
static void step(int ms){
    clock_ms+=ms;
    wifi_retry_step();
    assert(!held);
}
static int manual_wait(void){
    int n=attempts;
    step(31000);
    assert(attempts==n && radio);
    up("Office");
    return bits;
}
static void boot(void){
    s_connected=s_connecting=s_online=false;
    wifi_retry_reset(&s_retry);
    strcpy(s_target_ssid,s_stored_current);
    step(0);
    assert(s_connecting && !strcmp(s_target_ssid,"Office"));
}
int main(void){
    s_has_store=true;
    s_profiles[0]=(wifi_profile_t){"Office","a",true};
    s_profiles[1]=(wifi_profile_t){"Phone","b",true};
    s_profile_count=2;
    strcpy(s_stored_current,"Office");
    boot(); up("Office");
    event(WIFI_EVENT_STA_DISCONNECTED,"Office");
    assert(!setup_wifi_online());
    step(500);
    event(WIFI_EVENT_STA_DISCONNECTED,"Office");
    step(1000);
    assert(!strcmp(s_target_ssid,"Phone"));
    event(WIFI_EVENT_STA_DISCONNECTED,"Office"); /* stale */
    assert(s_connecting);
    up("Phone");
    int n=attempts;
    step(60000); assert(attempts==n && s_online);
    event(WIFI_EVENT_STA_DISCONNECTED,"Phone");
    step(500); event(WIFI_EVENT_STA_DISCONNECTED,"Phone");
    step(1000); up("Office");
    /* No AP for two minutes, followed by a delayed hotspot. */
    boot(); n=attempts;
    for(int i=0;i<240;i++){
        if(s_connecting) event(WIFI_EVENT_STA_DISCONNECTED,s_target_ssid);
        step(500);
    }
    assert(!s_online && attempts-n>=8 && attempts-n<20);
    for(int i=0;i<70 && !s_online;i++){
        if(s_connecting && !strcmp(s_target_ssid,"Phone")) up("Phone");
        else if(s_connecting) event(WIFI_EVENT_STA_DISCONNECTED,"Office");
        step(500);
    }
    assert(s_online && !strcmp(s_stored_current,"Office"));
    /* Failure before association and DHCP timeout both yield to the next AP. */
    boot(); step(15000); assert(drops==1); step(500); up("Phone");
    boot(); event(WIFI_EVENT_STA_CONNECTED,"Office");
    step(15000); assert(drops==2); step(500); up("Phone");
    boot(); event(WIFI_EVENT_STA_DISCONNECTED,"Office"); /* invalid credentials */
    step(1000); up("Phone");
    assert(wifi_join("Office") && !radio);
    event(WIFI_EVENT_STA_DISCONNECTED,"Office");
    n=attempts;
    pairing=1;step(30000);pairing=0;
    s_scanning=true;step(30000);s_scanning=false;
    radio=1;step(30000);radio=0;
    assert(n==attempts);
    fail=1;step(500);fail=0;assert(!s_connecting);
    step(1000);up("Phone");
    wifi_event_handler(NULL,IP_EVENT,IP_EVENT_STA_LOST_IP,NULL);
    assert(!setup_wifi_online());
    step(16000);step(500);up("Phone");
    assert(s_profile_count==2 && !strcmp(s_stored_current,"Office"));
    puts("Saved AP failover simulations passed");
}
"""
with tempfile.TemporaryDirectory() as d:
    binary = Path(d) / "roam"
    subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-I", main,
                    "-x", "c", "-", "-o", binary], input=src, text=True, check=True)
    subprocess.run([binary], check=True)
