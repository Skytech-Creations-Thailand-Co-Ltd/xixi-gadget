#include "life.h"
#include <assert.h>
#include <stdio.h>
int main(void){
 life_t x;life_init(&x);
 x.minute=420;x.year=2026;x.month=12;x.dom=31;x.date_ok=1;
 life_act(&x,0);life_act(&x,2);life_act(&x,3);life_act(&x,3);
 assert(x.stage==1&&x.xp==20);
 life_t y=x;
 for(int i=0;i<30*1440;i++){
    if(y.minute==480||y.minute==780||y.minute==1140){
       for(int j=0;j<3;j++)life_act(&y,3);
    }
    life_tick(&y,1);assert(y.food_x>=67*60);
 }
 assert(y.stage==5&&y.year==2027&&y.month==1&&y.dom==30);
 life_tick(&x,1584);assert(x.zero_min==0&&x.food_x==0);
 life_tick(&x,4319);assert(!x.dead);
 life_t save=x;
 life_tick(&x,1);assert(x.dead&&x.hist_count==1);
 life_restart(&x);assert(x.generation==2&&x.streak==0);
 life_act(&save,0);assert(save.zero_min==0&&!save.dead);
 printf("30 days, year change, starvation boundaries and rescue OK. State %zu bytes\n",sizeof(life_t));
}
