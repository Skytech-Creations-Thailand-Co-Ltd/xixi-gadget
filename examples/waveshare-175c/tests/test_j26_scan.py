"""Host test of real discovery table and JSON response, synthetic ears only."""
import pathlib,sys,subprocess,tempfile
p=pathlib.Path
cjson=p(sys.argv[1])
s=(p(__file__).resolve().parents[1]/'main/j26_tws.c').read_text()
src=r"""
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <assert.h>
#include "cJSON.h"
#define ESP_LOGI(...)
#define ESP_LOGW(...)
#define pdMS_TO_TICKS(t) (t)
#define ble_gap_disc_cancel() ((void)0)
#define pdTRUE 1
#define xSemaphoreTake(a,b) 1
#define xSemaphoreCreateBinary() ((void*)1)
#define esp_timer_get_time() 5000000
typedef void *SemaphoreHandle_t;
typedef struct {int addr;} ble_addr_t;
#define ble_addr_cmp(a,b) memcmp(a,b,sizeof(ble_addr_t))
struct ble_hs_adv_fields{uint8_t *mfg_data,*name;size_t mfg_data_len,name_len;};
""" + s[s.index('#define J26_MFG_LEN'):s.index('static int j26_disc_cb')] + s[s.index('static void j26_hex('):s.index('int j26_scan_start(')] + """
static int j26_scan_start(void){assert(false);return 1;}
bool j26_pair(const ble_addr_t ears[2]){return true;}
""" + s[s.index('cJSON *j26_scan(void)\n{'):] + """
static void check(const char *expected,int count){
 s_scanning=true;s_disc_done=true;s_scan_end_ms=4000;
 cJSON *r=j26_scan();assert(r);
 assert(!strcmp(cJSON_GetObjectItem(r,"scan_state")->valuestring,expected));
 assert(cJSON_GetArraySize(cJSON_GetObjectItem(r,"devices"))==count);
 cJSON_Delete(r);
}
int main(void){
 check("none",0);
 uint8_t payload[]={0x57,0x7e,1,1,1,2,3,4,5,6};
 struct ble_hs_adv_fields f={payload,(uint8_t*)"SKYCHERS_MuseLEA1",10,17};
 ble_addr_t a={1},b={2};
 j26_ent_t *one=j26_alloc(&a),*two=j26_alloc(&b);
 one->have_mfg=j26_mfg_match(&f,&one->side,one->pair_id);
 check("left_only",0);
 payload[3]=2;payload[9]=7;
 two->have_mfg=j26_mfg_match(&f,&two->side,two->pair_id);
 check("mismatch",0);
 payload[9]=6;
 two->have_mfg=j26_mfg_match(&f,&two->side,two->pair_id);
 check("incomplete",0);
 one->have_name=j26_name_match(&f);
 check("found",1);
 assert(j26_select("010203040506"));
 one->used=false;
 check("right_only",0);
 assert(!j26_select("010203040506"));
}
"""
with tempfile.TemporaryDirectory() as d:
 exe=p(d)/'test'
 subprocess.run(['cc','-std=c11','-I',cjson,'-x','c','-',cjson/'cJSON.c','-o',exe],input=src,text=True,check=True)
 subprocess.run([exe],check=True)
print('SC-J26 scan tests passed')
