#include "scan_set_guest.h"
/* 8011DBB8: scanf character-class table, including signed-byte indexing. */
gaddr gdl_scan_set_guest(gaddr table,gaddr pattern)
{
    int32_t character=GVAR(int8_t,pattern++);
    uint8_t inverted=0;
    if(character=='^'){inverted=1;character=GVAR(int8_t,pattern++);}
    for(int32_t i=255;i>=0;--i)GVAR(uint8_t,table+(uint32_t)i)=inverted;
    if(!character)return pattern-1u;
    uint8_t selected=1u-inverted;
    for(;;){
        GVAR(uint8_t,table+(uint32_t)character)=selected;
        for(;;){
            int32_t next=GVAR(int8_t,pattern++);
            if(next=='-'){
                int32_t end=GVAR(int8_t,pattern);
                if(end==']'||end<character){character='-';break;}
                ++pattern;
                /* Equal endpoints still execute the original increment/store. */
                do{++character;GVAR(uint8_t,table+(uint32_t)character)=selected;}while(character<end);
            }else{
                if(!next)return pattern-1u;
                if(next==']')return pattern;
                character=next;break;
            }
        }
    }
}
