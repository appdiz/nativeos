// Volatile handoff. Only a paired menu exposes a session for this boot.
typedef struct { EFI_GUID pair; UINT8 magic[3],phase,os,id[16],reserved[3]; UINT64 start; } DellBoot;
_Static_assert(sizeof(DellBoot)==48,"DellBoot ABI");
static EFI_GUID dell_guid={0x64a91922,0x580b,0x46f1,{0x8c,0x54,0x34,0x93,0x1d,0x22,0xc7,0x66}};
static DellBoot dell_session;
static int dell_read(CHAR16 *name,UINT32 flags,DellBoot *b){
    UINTN n=sizeof *b;
    UINT32 a=0;
    return RT&&RT->GetVariable&&RT->GetVariable(name,&dell_guid,&a,&n,b)==EFI_SUCCESS&&
        a==flags&&n==sizeof *b&&!__builtin_memcmp(b->magic,"DS1",3)&&(b->os=='O'||b->os=='P');
}
static int dell_write(CHAR16 *name,UINT32 flags,DellBoot *b){
    DellBoot check;
    return RT&&RT->SetVariable&&RT->SetVariable(name,&dell_guid,flags,sizeof *b,b)==EFI_SUCCESS&&
        dell_read(name,flags,&check)&&!__builtin_memcmp(b,&check,sizeof check);
}
