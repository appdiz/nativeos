// Connac2 patch and WM tables: Linux v6.12 mt76/mt76_connac_mcu.{c,h}.
// The patch uses big endian section descriptors. WM descriptors follow the payload.
#ifndef NATIVE_MT7921_FW
#define NATIVE_MT7921_FW
#include <stdint.h>
enum { MT_PATCH_SIZE=92192, MT_WM_SIZE=792228, MT_MAX_REGIONS=16 };
typedef struct {
    uint32_t offset,address,size,flags;
} MtRegion;
typedef struct {
    unsigned count;
    uint32_t start;
    MtRegion regions[MT_MAX_REGIONS];
} MtImage;
static uint32_t mt_word(const uint8_t *p,int be){
    unsigned i=be?3:0;
    return p[i]|(unsigned)p[i^1]<<8|(unsigned)p[i^2]<<16|(unsigned)p[i^3]<<24;
}
static int mt_image(const uint8_t *p,unsigned n,int patch,MtImage *out){
    MtImage fw={0};
    if(!p||n<(patch?96u:36u))return 0;
    unsigned count=patch?mt_word(p+44,1):p[n-34];
    if(!count||count>MT_MAX_REGIONS)return 0;
    unsigned table=count*(patch?64:40);
    if(table>n-(patch?96:36))return 0;
    unsigned end=patch?n:n-36-table,off=patch?96+table:0;
    if(!patch&&(p[n-36]!=0x0d||p[n-33]!=2))return 0;
    for(unsigned i=0;i<count;i++){
        const uint8_t *r=p+(patch?96+64*i:end+40*i);
        if(patch&&((mt_word(r,1)&65535)!=2||mt_word(r+4,1)!=off))return 0;
        uint32_t addr=mt_word(r+(patch?12:16),patch);
        unsigned size=mt_word(r+(patch?16:20),patch);
        unsigned flags=patch?mt_word(r+20,1):r[24];
        if(!size||size>end-off)return 0;
        if(patch&&mt_word(r+8,1)!=size)return 0;
        if(patch||!(flags&64)){
            if(!addr||size-1>UINT32_MAX-addr)return 0;
            if(!patch&&(flags&32))fw.start=addr;
            fw.regions[fw.count++]=(MtRegion){off,addr,size,flags};
        }
        off+=size;
    }
    // WM release information sits between the last region and the table.
    if(!patch&&off<end){
        if(end-off<36||mt_word(p+off+16,0)!=end-off-36)return 0;
        for(unsigned i=0;i<16;i++)if(p[off+i]!='#'||p[end-16+i]!='#')return 0;
    }else if(off!=end)return 0;
    if(!fw.count)return 0;
    *out=fw;
    return 1;
}
#endif
