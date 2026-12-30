#include <stdbool.h>
#include <stdint.h>
#include <assert.h>
#include <string.h>
typedef struct { uint8_t val[6]; } ble_addr_t;
struct ble_store_key_sec { ble_addr_t peer_addr; };
struct ble_store_value_sec { int sc, authenticated, key_size, ltk_present; };
typedef int nvs_handle_t;
typedef int esp_err_t;
enum { BLE_STORE_OBJ_TYPE_OUR_SEC=1,NVS_READWRITE,ESP_ERR_NVS_NOT_FOUND,ESP_OK=0 };
static int count, erased, commits, deleted, failure;
static ble_addr_t peer={{42}};
static struct ble_store_value_sec sec={1,1,16,1};
static int ble_addr_cmp(const ble_addr_t *a,const ble_addr_t *b){return memcmp(a,b,sizeof *a);}
static int ble_store_util_count(int type,int *n){ assert(type==1); *n=count; return 0; }
static int ble_store_util_bonded_peers(ble_addr_t *p,int *n,int max){ assert(max==2); *n=count; p[0]=peer; return 0; }
static int ble_store_read_our_sec(struct ble_store_key_sec *k,struct ble_store_value_sec *v){ assert(!ble_addr_cmp(&peer,&k->peer_addr)); *v=sec; return 0; }
static int ble_store_util_delete_peer(ble_addr_t *p){ assert(!ble_addr_cmp(p,&peer)); deleted++; count--; return 0; }
static int nvs_open(const char *ns,int mode,int *h){ assert(!strcmp(ns,"xixi_ble") && mode==NVS_READWRITE); *h=7; return 0; }
static int nvs_erase_key(int h,const char *key){ assert(h==7 && !strcmp(key,"phone_paired")); erased++; return 0; }
static int nvs_commit(int h){assert(h==7); commits++; return failure;}
static void nvs_close(int h){assert(h==7);}
#include "phone_reset.h"
int main(void){
    ble_addr_t other={{17}};
    assert(!phone_reset(NULL));
    count=2; assert(!phone_reset(NULL));
    count=1; assert(!phone_reset(&other));
    sec.authenticated=0; assert(!phone_reset(NULL)); sec.authenticated=1;
    sec.sc=0; assert(!phone_reset(NULL)); sec.sc=1;
    sec.key_size=12; assert(!phone_reset(NULL)); sec.key_size=16;
    sec.ltk_present=0; assert(!phone_reset(NULL)); sec.ltk_present=1;
    assert(!deleted && !erased && !commits);
    assert(phone_reset(&peer) && !count && deleted==1 && erased==1 && commits==1);
    count=1; assert(phone_reset(NULL) && !count);
    count=1; failure=1; assert(!phone_reset(&peer));
}
