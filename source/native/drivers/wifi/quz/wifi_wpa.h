// Adapted from ProjectOS/ProjectOS/wifi_wpa.h for the Native QuZ driver.
#pragma once
#include <string.h>
extern "C" {
void wifi_ptk(const uint8_t *,const uint8_t *,const uint8_t *,const uint8_t *,const uint8_t *,uint8_t *);
int wifi_mic(const uint8_t *,uint8_t *,size_t,int);
int wifi_unwrap(const uint8_t *,const uint8_t *,size_t,uint8_t *);
int quz_seed(uint8_t *);
}
namespace wifi_wpa
{
inline void erase(void *memory, size_t n)
{
    auto p = static_cast<volatile uint8_t *>(memory);
    while (n--)
        *p++ = 0;
}
inline bool equal(const uint8_t *a, const uint8_t *b, unsigned n)
{
    unsigned difference = 0;
    for (unsigned i = 0; i < n; ++i)
        difference |= a[i] ^ b[i];
    return difference == 0;
}

inline unsigned be16(const uint8_t *p) { return (unsigned(p[0]) << 8) | p[1]; }
inline bool before(const uint8_t *a, const uint8_t *b, unsigned size)
{
    for (unsigned i = 0; i < size; ++i)
        if (a[i] != b[i])
            return a[i] < b[i];
    return false;
}

constexpr uint8_t requestRsn[] = {48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};
constexpr uint8_t llc[] = {0xaa,0xaa,3,0,0,0,0x88,0x8e};

// Single-use supplicant for RSN PSK/CCMP, descriptor version 2. No secrets in BootResult.
struct Client
{
    uint8_t pmk[32], snonce[32], anonce[32], ptk[60], gtk[16], rsc[8], replay[8];
    uint8_t beaconRsn[257], packet[363];
    unsigned rsnBytes, packetBytes, gtkIndex, phase;
    void derive(const uint8_t *sta, const uint8_t *ap)
    {
        wifi_ptk(pmk,sta,ap,snonce,anonce,ptk);
        erase(pmk,sizeof pmk);
    }
    void receive(const uint8_t *p, unsigned n)
    {
        if (packetBytes || n < 99 || p[0] < 1 || p[0] > 2 || p[1] != 3 || p[4] != 2 ||
            be16(p + 5) != (phase == 0 ? 0x008au : 0x13cau) || be16(p + 7) != 16)
            return;
        unsigned size = be16(p + 2) + 4;
        if (size > n || size > sizeof packet || size != 99 + be16(p + 97))
            return;
        memcpy(packet, p, size);
        packetBytes = size;
    }
    bool group_key(uint8_t *data, unsigned n)
    {
        bool rsn = false, key = false;
        for (unsigned i = 0; i < n;)
        {
            if (data[i] == 221 && (i + 1 == n || !data[i + 1]))
                break;
            if (n - i < 2 || data[i + 1] > n - i - 2)
                return false;
            auto tag = data + i;
            unsigned bytes = tag[1] + 2;
            if (tag[0] == 48)
            {
                if (rsn || bytes != rsnBytes || !equal(tag, beaconRsn, bytes))
                    return false;
                rsn = true;
            }
            if (tag[0] == 221 && bytes >= 6 && !tag[2] && tag[3] == 15 && tag[4] == 172 && tag[5] == 1)
            {
                if (key || bytes != 24)
                    return false;
                gtkIndex = tag[6] & 3;
                memcpy(gtk, tag + 8, 16);
                key = true;
            }
            i += bytes;
        }
        return rsn && key;
    }
    const char *process(const uint8_t *sta, const uint8_t *ap)
    {
        if (!packetBytes || phase > 1)
            return "WPA_STATE";
        if (!phase)
        {
            uint8_t zero[32]{};
            if (equal(packet + 17, zero, 32) || equal(packet + 17, snonce, 32))
                return "WPA_NONCE";
            memcpy(anonce, packet + 17, 32);
            derive(sta, ap);
        }
        else
        {
            if (!before(replay, packet + 9, 8) || !equal(anonce, packet + 17, 32))
                return "WPA_REPLAY";
            if (!wifi_mic(ptk,packet,packetBytes,1))
                return "WPA_MIC_INVALID";
            uint8_t plain[264]{};
            bool ok = packetBytes >= 115 && wifi_unwrap(ptk+16,packet+99,packetBytes-99,plain)
                      && group_key(plain,packetBytes-107);
            erase(plain,sizeof plain);
            if (!ok)
                return "WPA_KEY_DATA";
            memcpy(rsc, packet + 65, 8);
        }
        memcpy(replay, packet + 9, 8);
        erase(packet, sizeof packet);
        packetBytes = 0;
        ++phase;
        return nullptr;
    }
    unsigned response(uint8_t *out) const
    {
        if (phase != 1 && phase != 2)
            return 0;
        unsigned n = phase == 1 ? 99 + sizeof requestRsn : 99;
        memset(out, 0, n);
        out[0] = 2;
        out[1] = 3;
        out[3] = uint8_t(n - 4);
        out[4] = 2;
        out[5] = phase == 1 ? 1 : 3;
        out[6] = 10;
        memcpy(out + 9, replay, 8);
        if (phase == 1)
        {
            memcpy(out + 17, snonce, 32);
            out[98] = sizeof requestRsn;
            memcpy(out + 99, requestRsn, sizeof requestRsn);
        }
        return wifi_mic(ptk,out,n,0) ? n : 0;
    }
};
}
