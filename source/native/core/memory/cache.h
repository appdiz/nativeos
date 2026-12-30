// Take a read-only snapshot before building the allocator. Other platforms
// retain their firmware memory types until their rules can be verified.
#ifndef LAB_CACHE_H
#define LAB_CACHE_H
#include "memory_type.h"
#include "lines.h"
static MemoryTypes policy;
static unsigned frame_type=MT_UNKNOWN;
static uint64_t cache_excluded;
static uint64_t frame_bytes(void){return (uint64_t)screen.pitch*screen.height*4;}
static void cache_snapshot(MemoryTypes *m,CpuId cpu){
    if((cpu.d&0x11020)!=0x11020||
       cpu_leaf(0x80000000,0).a<0x80000008)return;
    unsigned bits=cpu_leaf(0x80000008,0).a&255;
    uint64_t cr0,cr3,cr4;
    __asm__ volatile("mov %%cr0,%0;mov %%cr3,%1;mov %%cr4,%2":"=r"(cr0),"=r"(cr3),"=r"(cr4));
    if(bits<32||bits>52||(cr0&(3ULL<<29))||(cr4&(1u<<12)))return;
    uint64_t def=cpu_counter(0x2ff);
    unsigned count=cpu_counter(0xfe)&255;
    if(!(def&0x800)||!type_valid(def&255)||count>CACHE_REGIONS)return;
    m->mask=((1ULL<<bits)-1)&~4095ULL;
    m->pat=cpu_counter(0x277);
    m->def=def&255;
    for(unsigned i=0;i<count;i++)
        if(!region_add(m,cpu_counter(0x200+2*i),cpu_counter(0x201+2*i)))return;
    if((cr3&m->mask)>=(1ULL<<47))return;
    m->root=cr3&m->mask;
}
// The allocator and PAT writer keep their existing platform restrictions.
// Other Intel CPUs can still inspect the inherited mappings for display and radio I/O.
static MemoryTypes firmware_types;
static const MemoryTypes *inherited_types=&policy;
static void cache_init(void){
    CpuId cpu=cpu_leaf(1,0);
#ifndef NATIVE_VM_TEST
    CpuId vendor=cpu_leaf(0,0);
    if(!dell_skylake(vendor,cpu)){
        int intel=vendor.b==0x756e6547&&vendor.d==0x49656e69&&vendor.c==0x6c65746e;
        if(intel||(cpu.c&(1u<<31))){
            cache_snapshot(&firmware_types,cpu);
            inherited_types=&firmware_types;
        }
        return;
    }
#else
    (void)firmware_types;
#endif
    cache_snapshot(&policy,cpu);
    if(policy.root)frame_type=span_type(&policy,(uintptr_t)screen.pixels,frame_bytes());
}
static int display_mapping(uint64_t address,uint64_t bytes,int registers){
    unsigned type=span_type(inherited_types,address,bytes);
    return type==MT_UC||(!registers&&type==MT_WC);
}
// EFI_MEMORY_WB advertises capability. Only admit verified WB subranges
// on supported hardware. Coalesce adjacent leaves into one allocator extent.
static void cache_add_ram(uint64_t a,uint64_t count){
    if(!policy.root){pages_add(a,count);return;}
    if((a&4095)||a>=(1ULL<<47)||count>((1ULL<<47)-a)/4096)return;
    uint64_t end=a+count*4096,first=0;
    if(a<0x100000)a=0x100000;
    while(a<end){
        uint64_t next=end;
        if(mapping_type(&policy,a,&next)==MT_WB){
            if(!first)first=a;
        }else{
            if(first)pages_add(first,(a-first)/4096);
            first=0;
            cache_excluded+=(next-a)/4096;
        }
        a=next;
    }
    if(first)pages_add(first,(end-first)/4096);
}
static int cache_mmio(uint64_t address,uint64_t length){
    return !policy.root||span_type(&policy,address,length)==MT_UC;
}
static int cache_dma(const void *p,uint64_t length){
    return !policy.root||span_type(&policy,(uintptr_t)p,length)==MT_WB;
}
static const char *type_name(unsigned type){
    switch(type){
        case MT_WB:return "WB";
        case MT_WC:return "WC";
        case MT_UC:return "UC";
        case MT_WT:return "WT";
        case MT_WP:return "WP";
        case MT_MIXED:return "mixed";
        default:return "unverified";
    }
}
#endif
