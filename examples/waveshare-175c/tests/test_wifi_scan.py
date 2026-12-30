"""Host test with real cJSON, deterministic AP records, no radio."""
from pathlib import Path
import subprocess
import sys
import tempfile
cjson = Path(sys.argv[1])
store = (Path(__file__).resolve().parents[1] / 'main/wifi_store.c').read_text()
source = """
#include "cJSON.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>
#include <stdlib.h>
#define WIFI_SSID_MAX_LEN 32
#define WIFI_SCAN_PAGE_SIZE 6
#define WIFI_AUTH_OPEN 0
#define ESP_OK 0
#define ESP_ERR_WIFI_STATE 1
#define ESP_LOGE(...)
#define ESP_LOGI(...)
#define WIFI_SCAN_TYPE_PASSIVE 1
static bool s_scanning;
#define vTaskDelay(...)
#define esp_wifi_disconnect()
#define esp_wifi_clear_ap_list()
static int held, scans, n=79, epoch=1;
static bool s_initialized=true,s_online=true;
#define pdTRUE 1
static int radio;
#define xSemaphoreTake(m,t) (++radio==1)
#define xSemaphoreGive(m) assert(--radio==0)
#define wifi_retry_reset(r) ((void)0)
#define lock() assert(++held==1)
#define unlock() assert(--held==0)
typedef int esp_err_t;
typedef struct { bool show_hidden; int scan_type; struct {int passive;} scan_time; } wifi_scan_config_t;
typedef struct { uint8_t ssid[33],primary,authmode;int8_t rssi; } wifi_ap_record_t;
unsigned setup_session_number(void){return epoch;}
int esp_wifi_scan_start(wifi_scan_config_t *cfg,bool block){++scans;return 0;}
int esp_wifi_scan_get_ap_num(uint16_t *total){*total=n;return 0;}
int esp_wifi_scan_get_ap_records(uint16_t *count,wifi_ap_record_t *ap){
 for(int i=0;i<*count;i++){
  if(i==5) continue;
  snprintf((char*)ap[i].ssid,33,"AP-%d",i);
  ap[i].rssi=-42;
 }
 return 0;
}
""" + store[store.index('/* One visible access point'):] + """
int main(void){
 int offset=0,seen=0;
 do{
   cJSON *page=wifi_scan_json(offset);assert(page);
   cJSON *rows=cJSON_GetObjectItem(page,"networks");
   assert(cJSON_GetArraySize(rows)<=6);
   cJSON *item;
   cJSON_ArrayForEach(item,rows){
     char ssid[33];snprintf(ssid,sizeof(ssid),"AP-%d",seen+(seen>=5));
     assert(!strcmp(cJSON_GetObjectItem(item,"ssid")->valuestring,ssid));
     seen++;
   }
   char *text=cJSON_PrintUnformatted(page);
   assert(strlen(text)<1800);free(text);
   cJSON *next=cJSON_GetObjectItem(page,"next");
   offset=next?next->valueint:0;
   cJSON_Delete(page);
 }while(offset);
 assert(seen==78 && scans==1 && !held && !s_scan_entries);
 assert(!wifi_scan_json(6) && scans==1);
 cJSON_Delete(wifi_scan_json(0));epoch++;
 assert(!wifi_scan_json(6));
 n=0;
 cJSON *empty=wifi_scan_json(0);
 assert(empty && !cJSON_GetArraySize(cJSON_GetObjectItem(empty,"networks")));
 cJSON_Delete(empty);
 assert(!s_scan_entries && scans==4);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    binary=Path(tmp)/'scan'
    subprocess.run(['cc','-std=c11','-Wall','-Werror','-I',cjson,'-x','c','-',cjson/'cJSON.c','-o',binary],input=source,text=True,check=True)
    subprocess.run([binary],check=True)
print('Scan pagination passed')
