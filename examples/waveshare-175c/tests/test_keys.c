#include "power_keys.h"
#include <assert.h>
#include <stdio.h>
static int64_t t;
static power_keys_t k;
static unsigned hold(bool press,int millis){
 unsigned flags=0;
 for(int i=0;i<millis;i+=30){
    flags|=power_keys_step(&k,false,press,t);t+=30000;
 }
 return flags;
}
static unsigned tap(void){unsigned f=hold(true,120);return f|hold(false,120);}
int main(void){
 hold(false,120);
 unsigned f=tap(); f|=hold(false,550); assert(f==KEY_CARE);
 f=tap();f|=tap();f|=hold(false,600);assert(f==KEY_SETTINGS);
 f=tap();f|=tap();f|=hold(true,3200);f|=hold(false,650);assert(f==KEY_MEETING);
 f=hold(true,1000);f|=hold(false,600);assert(f==(KEY_PTT_DOWN|KEY_PTT_UP));
 puts("care, settings, meeting, PTT ok");
}
