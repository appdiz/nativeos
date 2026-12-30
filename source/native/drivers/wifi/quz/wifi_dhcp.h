// Adapted from ProjectOS/ProjectOS/wifi_dhcp.h for the Native QuZ driver.
#pragma once
#include <stdint.h>
#include <string.h>

namespace wifi_dhcp
{
// IPv4 addresses are numeric, with the first octet in the high byte.
inline unsigned read16(const uint8_t *p) { return (unsigned(p[0]) << 8) | p[1]; }
inline uint32_t read32(const uint8_t *p) { return (read16(p) << 16) | read16(p + 2); }
inline void write16(uint8_t *p, unsigned value)
{
    p[0] = uint8_t(value >> 8);
    p[1] = uint8_t(value);
}
inline void write32(uint8_t *p, uint32_t value)
{
    write16(p, value >> 16);
    write16(p + 2, value);
}
template<class Char> inline void format(uint32_t ip, Char (&out)[16])
{
    unsigned j = 0;
    for (unsigned i = 0; i < 4; ++i, ip <<= 8)
    {
        if (i)
            out[j++] = '.';
        unsigned n = ip >> 24;
        if (n >= 100)
            out[j++] = Char('0' + n / 100);
        if (n >= 10)
            out[j++] = Char('0' + n / 10 % 10);
        out[j++] = Char('0' + n % 10);
    }
    out[j] = 0;
}

// RFC 1071 and RFC 768. Incoming datagrams are bounded by the 4 KiB RX page.
inline uint16_t checksum(const uint8_t *p, unsigned bytes, unsigned sum = 0)
{
    for (; bytes >= 2; bytes -= 2, p += 2)
        sum += read16(p);
    if (bytes)
        sum += unsigned(*p) << 8;
    while (sum >> 16)
        sum = (sum & 65535) + (sum >> 16);
    return uint16_t(~sum);
}
inline uint16_t udp_checksum(const uint8_t *ip, const uint8_t *udp, unsigned bytes)
{
    unsigned sum = 17 + bytes;
    for (unsigned i = 12; i < 20; i += 2)
        sum += read16(ip + i);
    return checksum(udp, bytes, sum);
}

struct Lease
{
    uint32_t ip{}, server{}, seconds{}, mask{}, router{}, dns{};
};

inline bool unicast(uint32_t address)
{
    unsigned first = address >> 24;
    return first && first != 127 && first < 224;
}

constexpr unsigned packetSize = 20 + 8 + 300;
constexpr unsigned maxTransactions = 3;
constexpr uint8_t snap[] = {0xaa, 0xaa, 3, 0, 0, 0, 8, 0};

struct Client
{
    Lease offer{}, lease{};
    uint32_t xid{};
    unsigned attempts[2]{}, tx[2]{}, secureRx{}, ipv4Rx{}, replies{}, badProtection{}, naks{};
    bool requesting{}, pending{}, nak{}, bound{};
    // CCMP replay counters are independent per key and traffic identifier.
    uint64_t pn[2][16]{};

    // RFC 2131 section 3.1, 4.4.1. Request only the first valid offer, with the same xid.
    void build(uint8_t *ip, const uint8_t *mac, unsigned seconds) const
    {
        memset(ip, 0, packetSize);
        ip[0] = 0x45;
        write16(ip + 2, packetSize);
        ip[6] = 0x40;
        ip[8] = 64;
        ip[9] = 17;
        write32(ip + 16, 0xffffffff);
        write16(ip + 10, checksum(ip, 20));
        auto udp = ip + 20;
        write16(udp, 68);
        write16(udp + 2, 67);
        write16(udp + 4, packetSize - 20);
        auto msg = udp + 8;
        msg[0] = msg[1] = 1;
        msg[2] = 6;
        write32(msg + 4, xid);
        write16(msg + 8, seconds);
        msg[10] = 128;
        memcpy(msg + 28, mac, 6);
        write32(msg + 236, 0x63825363);
        auto opt = msg + 240;
        *opt++ = 53;
        *opt++ = 1;
        *opt++ = requesting ? 3 : 1;
        if (requesting)
        {
            *opt++ = 50;
            *opt++ = 4;
            write32(opt, offer.ip);
            opt += 4;
            *opt++ = 54;
            *opt++ = 4;
            write32(opt, offer.server);
            opt += 4;
        }
        *opt++ = 61;
        *opt++ = 7;
        *opt++ = 1;
        memcpy(opt, mac, 6);
        opt += 6;
        constexpr uint8_t parameters[] = {55, 4, 1, 3, 6, 51, 255};
        memcpy(opt, parameters, sizeof parameters);
        auto check = udp_checksum(ip, udp, packetSize - 20);
        write16(udp + 6, check ? check : 0xffff);
    }

    // RFC 2132. Commit state only after the entire option list is valid.
    void receive(const uint8_t *ip, unsigned bytes, const uint8_t *mac)
    {
        if (!xid || nak || lease.ip || (!requesting && offer.ip) || bytes < 20 || ip[0] >> 4 != 4 ||
            ip[9] != 17 || (read16(ip + 6) & 0xbfff))
            return;
        unsigned header = (ip[0] & 15) * 4, total = read16(ip + 2);
        if (header < 20 || total > bytes || total < header + 8 + 240 || checksum(ip, header))
            return;
        auto udp = ip + header;
        unsigned length = read16(udp + 4);
        if (read16(udp) != 67 || read16(udp + 2) != 68 || length != total - header ||
            (read16(udp + 6) && udp_checksum(ip, udp, length)))
            return;
        ++replies;
        auto msg = udp + 8;
        if (msg[0] != 2 || msg[1] != 1 || msg[2] != 6 || read32(msg + 4) != xid ||
            read32(msg + 236) != 0x63825363)
            return;
        for (unsigned i = 0; i < 6; ++i)
            if (msg[28 + i] != mac[i])
                return;
        Lease candidate{};
        candidate.ip = read32(msg + 16);
        unsigned type = 0;
        bool end = false;
        for (unsigned i = 240, limit = length - 8; i < limit;)
        {
            unsigned code = msg[i++];
            if (!code)
                continue;
            if (code == 255)
            {
                end = true;
                break;
            }
            if (i == limit)
                return;
            unsigned n = msg[i++];
            if (n > limit - i)
                return;
            auto p = msg + i;
            i += n;
            if (code == 53)
            {
                if (n != 1 || type || !*p)
                    return;
                type = *p;
            }
            else if (code == 54 || code == 51 || code == 1)
            {
                auto &value = code == 54 ? candidate.server : code == 51 ? candidate.seconds : candidate.mask;
                if (n != 4 || value || !read32(p))
                    return;
                value = read32(p);
            }
            else if (code == 3 || code == 6)
            {
                if (!n || n % 4)
                    return;
                auto &value = code == 3 ? candidate.router : candidate.dns;
                if (!value && unicast(read32(p)))
                    value = read32(p);
            }
        }
        if (!end || !unicast(candidate.server) || (requesting && candidate.server != offer.server))
            return;
        if (requesting && type == 6)
        {
            ++naks;
            offer = {};
            nak = true;
            return;
        }
        unsigned dest = read32(ip + 16);
        if (!unicast(candidate.ip) || (dest != 0xffffffff && dest != candidate.ip) ||
            (~candidate.mask & (~candidate.mask + 1)))
            return;
        if (!requesting && type == 2)
            offer = candidate;
        if (requesting && type == 5 && candidate.ip == offer.ip && candidate.seconds)
            lease = candidate;
    }
};
}
