#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "drivers/wifi/quz/transport.cpp"
extern "C" uint64_t quz_wait(size_t){abort();}
int main(){
    uint8_t packet[1514]={0};
    assert(!quz_queue(packet,14));
    rx.link.bound=true;
    assert(!quz_queue(packet,13)&&!quz_queue(packet,1515));
    assert(quz_queue(packet,sizeof packet)&&!quz_queue(packet,14));
    bytes=0;rx.link.bound=false;
    uint32_t cfg[16]={0xa0f08086,0,0x02800020};
    cfg[11]=0x42a48086;
    assert(matches(cfg));
    cfg[11]^=1;assert(!matches(cfg));
    Network net{};
    net.privacy=true;net.length=4;net.interval=100;net.channel=6;
    memcpy(net.ssid,"home",4);
    assert(parse_rsn(wifi_wpa::requestRsn+2,sizeof wifi_wpa::requestRsn-2,net));
    assert(net.personal());
    Catalog list{};
    list.add(net);list.add(net);assert(list.count==1);
    net.pmfRequired=true;assert(!net.personal());
    Firmware fw;
    static uint8_t image[firmwareBytes],dma[dmaBytes];
    assert(!parse_firmware(image,sizeof image,fw));
    puts("PASS QuZ subsystem, WPA2 compatibility and scan deduplication");
    if(auto path=getenv("QUZ_IMAGE")){
        auto file=fopen(path,"rb");assert(file);
        assert(fread(image,1,sizeof image,file)==sizeof image&&fgetc(file)==EOF);
        fclose(file);
        assert(parse_firmware(image,sizeof image,fw));
        assert(!prepare(dma,1,image,fw));
        assert(prepare(dma,0x100000,image,fw));
        assert(reinterpret_cast<Context *>(dma)->freeRing==0x100000+freeAt);
        image[72]^=1;assert(!parse_firmware(image,sizeof image,fw));
        puts("PASS QuZ API 77 image, DMA layout and rejection of modified API version");
    }
}
