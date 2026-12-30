// Exercise the real readiness and protection code against a scripted disk.
#include <assert.h>
#include <stdint.h>
#include "core/timers/units.h"
#include <stdio.h>
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef struct {
    UINT64 capacity,probe_due;
    unsigned sector_size,probe_tries,retiring,sense,cache,mode,protection,writable;
} XSlot;
static const UINT64 hz=1000000;
static UINT64 now;
static UINT64 ticks(void){return now;}
static unsigned inquiry,attempt,ready_at,sense;
static UINT32 get32(const UINT8 *p){
    return (UINT32)p[0]<<24|(UINT32)p[1]<<16|(UINT32)p[2]<<8|p[3];
}
static int bot_sense(XSlot *s){s->sense=sense;return 1;}
static int sync16;
static int bot_request(XSlot *s,UINT8 op,UINT32 sector,unsigned n,UINT8 *data){
    (void)sector;
    switch(op){
    case 0x12:inquiry++;return 1;
    case 0:if(++attempt==ready_at)return 1;
        if(sense==0xffff)s->retiring=1;
        return 0;
    case 0x25:assert(n==8);data[3]=7;data[6]=2;return 1;
    case 0x35:return 0;
    case 0x91:return sync16;
    case 0x1a:if(sync16){data[0]=3;return 1;}assert(n==4);data[0]=3;data[2]=128;return 1;
    default:assert(0);return -1;
    }
}
#include "drivers/usb/storage_probe.h"
int main(void){
    XSlot test={0};
    sync16=1;sense=0x052000;
    assert(xprotection(&test)&&test.writable&&test.cache==3);
    sync16=0;
    UINT8 pages[]={9,0,0,0,1,1,0,8,1,0};
    assert(xcache_off(pages,sizeof pages)&&!xcache_off(pages,9));
    pages[9]=4;assert(!xcache_off(pages,sizeof pages));
    for(unsigned mode=0;mode<4;mode++){
        XSlot s={0};
        inquiry=attempt=0;
        now=1000;ready_at=mode?99:4;
        sense=mode==2?0x023a00:mode==3?0xffff:0x020401;
        int ok;
        do{
            s.probe_due=0;
            unsigned before=attempt;
            ok=xcapacity(&s);
            assert(inquiry==1&&attempt==before+1);
            if(s.probe_due){
                assert(!ok&&!s.capacity&&s.probe_due==now+100000);
                now=s.probe_due;
            }
        }while(s.probe_due&&attempt<10);
        assert(!s.probe_due);
        if(!mode)assert(ok&&attempt==4&&s.capacity==4096&&s.protection==2&&!s.writable);
        else assert(!ok&&!s.capacity&&attempt==(mode==1?8u:1u));
    }
    puts("PASS USB slow drive, seven retry deadlines, absent medium and unplug");
}
