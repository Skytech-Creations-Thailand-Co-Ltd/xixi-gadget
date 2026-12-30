"""Compile the firmware operation with isolated storage and radio doubles."""
import pathlib
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parents[1]
store = (root / 'main/wifi_store.c').read_text()
operation = store[store.index('static bool wifi_forget_owned('):store.index('cJSON *wifi_list_json(')]
test = """
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#define WIFI_SSID_MAX_LEN 32
typedef struct { char ssid[33],pass[65]; bool secure; } wifi_profile_t;
typedef struct { int x; } wifi_config_t;
static wifi_profile_t s_profiles[8]={{"A","a",true},{"B","b",true},{"C","c",true}};
static int s_profile_count=3,disconnects,fail,held;
static bool s_initialized=true,s_online=true,s_connecting,s_connected=true;
static char s_stored_current[33]="B",s_target_ssid[33]="B";
#define pdTRUE 1
static int radio;
#define xSemaphoreTake(m,t) (++radio==1)
#define xSemaphoreGive(m) assert(--radio==0)
#define wifi_retry_reset(r) ((void)0)
#define lock() assert(++held==1)
#define unlock() assert(--held==0)
#define str_copy(a,n,b) snprintf(a,n,"%s",b)
#define xEventGroupClearBits(a,b) ((void)0)
#define esp_wifi_disconnect() assert(!held && ++disconnects)
#define esp_wifi_set_config(a,b) assert((b)->x==0)
static int profile_find(const char *name) {
  for(int i=0;i<s_profile_count;i++) if(!strcmp(name,s_profiles[i].ssid))return i;
  return -1;
}
static bool profiles_store(void){assert(held);return !fail;}
""" + operation + """
int main(void) {
 assert(!wifi_forget("missing") && s_profile_count==3);
 fail=1;
 assert(!wifi_forget("B") && s_profile_count==3 && profile_find("B")==1);
 assert(!strcmp(s_stored_current,"B") && !disconnects && s_online);
 fail=0;
 assert(wifi_forget("A") && s_profile_count==2 && profile_find("A")==-1);
 assert(!strcmp(s_profiles[profile_find("C")].pass,"c") && !s_profiles[2].pass[0]);
 assert(!disconnects && s_online);
 assert(wifi_forget("B") && disconnects==1 && !s_online && !s_target_ssid[0]);
 assert(!s_stored_current[0] && !wifi_forget("B"));
 assert(wifi_forget("C") && !s_profile_count && !held);
}
"""
with tempfile.TemporaryDirectory() as directory:
    binary = pathlib.Path(directory) / 'check'
    subprocess.run(['cc','-std=c11','-Wall','-Werror','-x','c','-','-o',binary],input=test,text=True,check=True)
    subprocess.run([binary],check=True)
print('Wi-Fi forget tests passed')
