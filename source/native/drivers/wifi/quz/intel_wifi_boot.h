// Adapted from ProjectOS/ProjectOS/intel_wifi_boot.h for the Native QuZ driver.
#pragma once
#include "intel_wifi.h"
#include "wifi_wpa.h"
#include "wifi_dhcp.h"
static inline void quz_mfence(){asm volatile("mfence":::"memory");}
static inline void quz_lfence(){asm volatile("lfence":::"memory");}
#include <string.h>

namespace intel_wifi
{
// QuZ Gen2 only. iwlwifi v6.12 iwl-context-info.h, iwl-fh.h and pcie/ctxt-info.c.
struct Context
{
    uint16_t mac, version, dwords, reserved;
    uint32_t flags, padding[3];
    uint64_t freeRing, usedRing, status, commands;
    uint8_t commandSize, unused[135];
    uint64_t umac[64], lmac[64], paging[64], tail[8];
};
static_assert(sizeof(Context) == 1792 && offsetof(Context, freeRing) == 24 &&
              offsetof(Context, commands) == 48 && offsetof(Context, umac) == 192);

// All device-visible addresses are offsets from one EFI common-buffer mapping.
constexpr size_t page = 4096, slots = 512, posted = slots - 8;
constexpr size_t freeAt = page, usedAt = 2 * page, statusAt = 3 * page, commandsAt = 4 * page;
constexpr size_t rxAt = commandsAt + 256 * 256, imageAt = rxAt + slots * page;
constexpr size_t commandData = imageAt + 46 * 32768;
constexpr size_t mgmtRing = commandData + 18 * page, mgmtCounts = mgmtRing + 256 * 256;
constexpr size_t mgmtData = mgmtCounts + page, dataRing = mgmtData + 2 * page;
constexpr size_t dataCounts = dataRing + 256 * 256, keyData = dataCounts + page;
constexpr size_t ipData = keyData + 2 * page, dmaBytes = ipData + 4 * page;
inline bool prepare(uint8_t *mem, uint64_t bus, const uint8_t *image, const Firmware &fw)
{
    if (!mem || !image || !bus || (bus & 4095) || bus > (1ull << 32) - dmaBytes ||
        fw.count[0] != 12 || fw.count[1] != 14 || fw.count[2] != 20)
        return false;
    memset(mem, 0, dmaBytes);
    auto &ctx = *reinterpret_cast<Context *>(mem);
    ctx.mac = 0x351;
    ctx.dwords = sizeof(Context) / 4;
    ctx.flags = 0x100 | (9 << 4) | (4 << 9); // Long TFD, 512 RBDs, 4 KiB buffers.
    ctx.freeRing = bus + freeAt;
    ctx.usedRing = bus + usedAt;
    ctx.status = bus + statusAt;
    ctx.commands = bus + commandsAt;
    ctx.commandSize = 5; // log2(256) - 3
    auto descriptors = reinterpret_cast<uint64_t *>(mem + freeAt);
    for (unsigned i = 0; i < posted; ++i)
        descriptors[i] = (bus + rxAt + i * page) | (i + 1);
    uint64_t *groups[] = {ctx.lmac, ctx.umac, ctx.paging};
    size_t next = imageAt;
    for (unsigned group = 0; group < 3; ++group)
        for (unsigned i = 0; i < fw.count[group]; ++i)
        {
            auto section = fw.sections[group][i];
            if (!section.size || section.size > 32768 || section.offset > firmwareBytes - section.size)
                return false;
            memcpy(mem + next, image + section.offset, section.size);
            groups[group][i] = bus + next;
            next += 32768;
        }
    return true;
}

// QuZ RX_MPDU descriptor v1 (iwlwifi fw/api/rx.h) followed by an IEEE 802.11
// beacon or probe response. SSIDs are length-delimited and can contain NULs.
struct Network
{
    uint8_t bssid[6], ssid[32], length, channel;
    uint8_t energy, dtim, dtimCount;
    uint16_t interval;
    uint32_t gp2;
    uint64_t tsf;
    bool privacy, psk, sae, ccmp, pmfRequired, groupCcmp;
    bool personal() const
    {
        return length && privacy && psk && ccmp && groupCcmp && !pmfRequired;
    }
};

struct Catalog
{
    Network entries[64]{};
    unsigned count{};
    void add(const Network &ap)
    {
        if (!ap.length || ap.length > 32 || !ap.interval)
            return;
        unsigned i = 0;
        for (; i < count; ++i)
        {
            auto &old = entries[i];
            if (old.length == ap.length && wifi_wpa::equal(old.ssid, ap.ssid, ap.length) &&
                (old.channel > 14) == (ap.channel > 14) && old.personal() == ap.personal())
            {
                if (old.energy && (!ap.energy || ap.energy >= old.energy))
                    return;
                break;
            }
        }
        if (i == 64)
            return;
        if (i == count)
            ++count;
        entries[i] = ap;
        while (i)
        {
            auto &prev = entries[i - 1];
            if (prev.personal() != ap.personal() ? prev.personal() :
                !ap.energy || (prev.energy && prev.energy <= ap.energy))
                break;
            entries[i--] = prev;
            entries[i] = ap;
        }
    }
};

// IEEE 802.11 RSN IE (48). Accept only the IEEE OUI for CCMP-128, PSK and SAE.
inline bool parse_rsn(const uint8_t *p, size_t n, Network &net)
{
    if (n < 6 || p[0] != 1 || p[1])
        return false;
    net.groupCcmp = !p[2] && p[3] == 0x0f && p[4] == 0xac && p[5] == 4;
    size_t pos = 6;
    for (unsigned list = 0; list < 2; ++list)
    {
        if (n - pos < 2)
            return false;
        unsigned count = p[pos] | (unsigned(p[pos + 1]) << 8);
        pos += 2;
        if (!count || count > (n - pos) / 4)
            return false;
        for (unsigned i = 0; i < count; ++i, pos += 4)
        {
            auto suite = p + pos;
            if (suite[0] || suite[1] != 0x0f || suite[2] != 0xac)
                continue;
            if (!list && suite[3] == 4)
                net.ccmp = true;
            if (list && suite[3] == 2)
                net.psk = true;
            if (list && suite[3] == 8)
                net.sae = true;
        }
    }
    if (pos == n)
        return true;
    if (n - pos < 2)
        return false;
    net.pmfRequired = (p[pos] & 0x40) != 0;
    pos += 2;
    if (pos == n)
        return true;
    if (n - pos < 2)
        return false;
    unsigned ids = p[pos] | (unsigned(p[pos + 1]) << 8);
    pos += 2;
    if (ids > (n - pos) / 16)
        return false;
    pos += ids * 16;
    return pos == n || n - pos == 4;
}
inline bool parse_network(const uint8_t *desc, size_t bytes, Network &out, const uint8_t **rsnIe = nullptr)
{
    constexpr size_t descriptor = 48;
    if (bytes < descriptor || (desc[12] & 3) != 3 || !desc[34])
        return false;
    size_t size = little32(desc) & 0xffff;
    size_t padding = (desc[3] & 0x20) ? 2 : 0;
    size_t trailer = (desc[2] >> 4) * 2;
    if (size > bytes - descriptor || size < 36 + padding + trailer)
        return false;
    auto frame = desc + descriptor;
    if ((frame[0] != 0x80 && frame[0] != 0x50) || (frame[1] & 0x47) || (frame[16] & 1))
        return false;
    size -= trailer;
    Network candidate{};
    memcpy(candidate.bssid, frame + 16, 6);
    candidate.channel = desc[34];
    candidate.gp2 = little32(desc + 36);
    memcpy(&candidate.tsf, frame + 24 + padding, 8);
    candidate.energy = !desc[32] || (desc[33] && desc[33] < desc[32]) ? desc[33] : desc[32];
    candidate.interval = uint16_t(frame[32 + padding] | (frame[33 + padding] << 8));
    candidate.privacy = (frame[34 + padding] & 0x10) != 0;
    bool found = false, rsn = false;
    for (size_t offset = 36 + padding; offset < size;)
    {
        if (size - offset < 2)
            return false;
        auto tag = frame[offset], count = frame[offset + 1];
        offset += 2;
        if (count > size - offset)
            return false;
        if (!tag)
        {
            if (found || count > sizeof(candidate.ssid))
                return false;
            found = true;
            candidate.length = count;
            memcpy(candidate.ssid, frame + offset, count);
        }
        if (tag == 5 && count >= 4)
        {
            candidate.dtimCount = frame[offset];
            candidate.dtim = frame[offset + 1];
        }
        if (tag == 48)
        {
            if (rsn || !parse_rsn(frame + offset, count, candidate))
                return false;
            rsn = true;
            if (rsnIe)
                *rsnIe = frame + offset - 2;
        }
        offset += count;
    }
    if (found)
        out = candidate;
    return found;
}

struct BootResult
{
    const char *stage = "NOT_STARTED";
    uint32_t interrupts{}, closed{}, received{}, status{}, major{}, minor{};
    bool retained{};
    unsigned packets{}, announcements{};
    unsigned submitted{}, replies{}, nvm{}, tx{}, rx{}, channels{}, found{}, scanStatus{};
    uint8_t allowed[47]{};
    uint64_t probeMask{}, heard{};
    unsigned rx24{}, rx5{}, probeResponses{}, rejected{}, firstPass{};
    bool retry{}, directed{};
    bool initialized{}, scanning{};
    const uint8_t *target{};
    size_t targetSize{};
    uint8_t local[6]{};
    bool seen{}, selected{}, truncated{};
    Network peer{};
    unsigned stationStatus{}, bindingStatus{};
    unsigned queue{}, next{}, sent{}, aid{};
    unsigned txStatus[2]{}, apStatus[2]{};
    bool session{}, txDone{}, answered{}, accepted{};
    Catalog *catalog{};
    const Network *choice{};
    wifi_wpa::Client *client{};
    unsigned dataQueue{}, dataNext{}, keyStep{}, keyTx[2]{}, keysSet{};
    bool keyPending{};
    wifi_dhcp::Client dhcp{};

    unsigned recycled{};
    uint64_t completed[8]{};
    Network networks[16]{};
    void record(const Network &network, const uint8_t *rsnIe = nullptr)
    {
        ++announcements;
        if (network.channel <= 14)
            ++rx24;
        else
            ++rx5;
        bool valid = false;
        for (unsigned j = 0; j < channels; ++j)
            if (allowed[j] == network.channel)
            {
                valid = true;
                heard |= 1ull << j;
                break;
            }
        if (catalog && valid)
            catalog->add(network);
        if (target && targetSize && targetSize == network.length && targetSize <= sizeof(network.ssid) &&
            (!choice || !choice->channel ||
             (choice->channel == network.channel && wifi_wpa::equal(choice->bssid, network.bssid, 6))))
        {
            size_t n = 0;
            while (n < targetSize && target[n] == network.ssid[n])
                ++n;
            if (n == targetSize)
            {
                seen = true;
                if (valid && network.interval && network.privacy && network.ccmp && (network.psk || network.sae) &&
                    (!client || (choice && rsnIe && network.personal() && (!choice->channel || network.sae == choice->sae))) &&
                    (!selected || (network.energy && (!peer.energy || network.energy < peer.energy))))
                {
                    selected = true;
                    peer = network;
                    if (client)
                    {
                        client->rsnBytes = 2u + rsnIe[1];
                        memcpy(client->beaconRsn, rsnIe, client->rsnBytes);
                    }
                }
            }
        }
        unsigned i = 0;
        for (; i < found; ++i)
        {
            unsigned j = 0;
            while (j < 6 && networks[i].bssid[j] == network.bssid[j])
                ++j;
            if (j == 6)
                break;
        }
        if (i == 16)
        {
            truncated = true;
            // Do not let the first band scanned occupy the whole console.
            unsigned same = 0, other = 0;
            for (unsigned j = 0; j < found; ++j)
                if ((networks[j].channel <= 14) == (network.channel <= 14))
                    ++same;
                else
                    other = j;
            if (same < 8)
                networks[other] = network;
            return;
        }
        if (i == found)
            ++found;
        if (network.length || !networks[i].length)
            networks[i] = network;
    }
};

// API 77: fw/api/nvm-reg.h NVM_GET_INFO response v4 and iwl-nvm-parse.c.
inline bool read_channels(const uint8_t *p, unsigned len, BootResult &r)
{
    if (len != 468 || (little32(p) & 1))
        return false;
    auto count = little32(p + 24), bands = little32(p + 8);
    if (!count || count > 110)
        return false;
    r.nvm = little32(p + 4) & 0xffff;
    r.tx = little32(p + 12);
    r.rx = little32(p + 16);
    if (!r.tx || !r.rx || ((r.tx | r.rx) & ~7u))
        return false;
    // QuZ extended NVM order, iwl-nvm-parse.c. Keep the old survey without a target.
    constexpr uint8_t profile[] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,36,40,44,48,52,56,60,64,
                                   68,72,76,80,84,88,92,96,100,104,108,112,116,120,124,128,
                                   132,136,140,144,149,153,157,161,165};
    static_assert(sizeof(profile) == sizeof(r.allowed));
    r.channels = 0;
    r.probeMask = 0;
    for (unsigned i = 0; i < count && i < sizeof(profile); ++i)
    {
        auto flags = little32(p + 28 + 4 * i);
        if ((!r.targetSize && !r.catalog && ((i >= 11 && i < 14) || i >= 18)) ||
            !(bands & (i < 14 ? 1 : 2)) || !(flags & 1))
            continue;
        // iwl-nvm-parse.c: NVM_CHANNEL_ACTIVE, never radar or indoor-only.
        auto ch = profile[i];
        if ((flags & 0x38) == 8 && (ch <= 11 || (ch >= 36 && ch <= 48) || ch >= 149))
            r.probeMask |= 1ull << r.channels;
        r.allowed[r.channels++] = profile[i];
    }
    return true;
}

inline void set_buffer(uint8_t *tfd, unsigned n, uint64_t address, uint16_t bytes)
{
    memcpy(tfd + 2 + 10 * n, &bytes, 2);
    memcpy(tfd + 4 + 10 * n, &address, 8);
}

constexpr uint8_t rates24[] = {1,8,2,4,11,22,12,18,24,36,50,4,48,72,96,108};
constexpr uint8_t rates5[] = {1,8,12,18,24,36,48,72,96,108};

// iwlwifi pcie/tx-gen2.c: queue zero, one outstanding command, first TB <= 20 bytes.
inline bool build_command(uint8_t *mem, uint64_t bus, const BootResult &r)
{
    // API 77: fw/api/{commands,phy-ctxt,datapath,mac,binding,sta}.h.
    constexpr uint8_t commands[] = {3, 0, 2, 0x0c, 0x0d, 0x98, 8, 8, 0x28, 0x2b, 0x18, 0x17, 5, 0x28, 0x17, 0x18, 0x18};
    constexpr uint8_t groups[] = {2, 12, 12, 1, 1, 1, 1, 5, 1, 1, 1, 5, 3, 1, 5, 5, 5};
    constexpr uint16_t sizes[] = {4, 4, 4, 12, 1940, 4, 32, 32, 148, 28, 48, 36, 24, 148, 36, 80, 80};
    static_assert(commandData + (sizeof(commands) + 1) * page == mgmtRing);
    unsigned slot = r.submitted, idx = slot - unsigned(r.retry);
    if (idx >= sizeof(commands) || slot != r.replies || (idx >= 2 && !r.initialized) ||
        (idx >= 5 && (!r.selected || r.scanStatus != 1)) ||
        (idx >= 13 && (!r.accepted || !r.client)) ||
        (idx >= 15 && (r.keyStep != 4 || r.keysSet != idx - 15)) ||
        (idx >= 3 && (!r.channels || r.channels > sizeof(r.allowed))))
        return false;
    auto tfd = mem + commandsAt + 256 * slot;
    size_t offset = commandData + page * slot;
    auto cmd = mem + offset;
    auto payload = cmd + 8;
    unsigned size = sizes[idx];
    memset(cmd, 0, page);
    cmd[0] = commands[idx];
    cmd[1] = groups[idx];
    cmd[2] = uint8_t(slot);
    cmd[4] = uint8_t(size);
    cmd[5] = uint8_t(size >> 8);
    if (idx == 0)
        payload[0] = 2; // INIT_EXTENDED_CFG, BIT(IWL_INIT_NVM).
    if (idx == 3)
    {
        payload[4] = uint8_t(r.tx);
        payload[8] = uint8_t(r.rx);
    }
    if (idx == 4)
    {
        // fw/api/scan.h v15: one schedule per UID, separate DMA slots for both attempts.
        payload[0] = uint8_t(r.retry);
        auto general = payload + 8;
        general[0] = r.directed ? 0x42 : 2; // PASS_ALL, USE_ALL_RX_CHAINS for directed scan
        general[1] = r.directed ? 0 : 8; // FORCE_PASSIVE
        general[4] = general[5] = 30;
        general[32] = general[33] = 215; // Allow two typical 100 TU beacon periods.
        auto channels = general + 36;
        for (unsigned i = 0; i < r.channels; ++i)
        {
            if (r.directed && !(r.probeMask & (1ull << i)))
                continue;
            auto entry = channels + 4 + channels[1]++ * 8;
            entry[0] = uint8_t(r.directed); // direct_scan[0]
            entry[4] = r.allowed[i];
            entry[5] = r.allowed[i] <= 14 ? 1 : 0;
            entry[6] = 1;
        }
        channels[540 + 2] = 1;
        if (r.directed)
        {
            if (!r.retry || !channels[1] || !r.target || !r.targetSize || r.targetSize > 32)
                return false;
            // scan_probe_params_v4: five segment descriptors, 512-byte template,
            // four bytes of counts/reserved, then direct_scan. Firmware inserts the SSID.
            auto probe = channels + 540 + 12;
            auto frame = probe + 20;
            auto ssid = frame + 512 + 4;
            probe[2] = 26;
            frame[0] = 0x40;
            memset(frame + 4, 0xff, 6);
            memcpy(frame + 10, r.local, 6);
            memset(frame + 16, 0xff, 6);
            // IEEE 802.11 Supported Rates and Extended Supported Rates, units of 500 kb/s.
            probe[4] = 26;
            probe[6] = sizeof(rates24);
            probe[8] = 26 + sizeof(rates24);
            probe[10] = sizeof(rates5);
            memcpy(frame + probe[4], rates24, sizeof(rates24));
            memcpy(frame + probe[8], rates5, sizeof(rates5));
            ssid[1] = uint8_t(r.targetSize);
            memcpy(ssid + 2, r.target, r.targetSize);
        }
    }
    auto word = [&](unsigned pos, uint32_t value) { memcpy(payload + pos, &value, 4); };
    const auto &ap = r.peer;
    switch (idx)
    {
    case 5:
        word(0, r.tx);
        break;
    case 6: // PHY_CONTEXT v4, PHY 0, single LMAC, primary 20 MHz.
        word(4, 1);
        word(8, ap.channel);
        payload[12] = ap.channel <= 14 ? 1 : 0;
        break;
    case 7: // RLC_CONFIG v2, one idle and one active chain.
        cmd[7] = 2;
        word(4, (r.rx << 1) | (1 << 10) | (1 << 12));
        break;
    case 8:
    case 13: // MAC_CONTEXT: only set is_assoc after the AP provided a valid AID.
        word(4, idx == 8 ? 1 : 2);
        word(8, 5);
        memcpy(payload + 16, r.local, 6);
        memcpy(payload + 24, ap.bssid, 6);
        word(32, ap.channel <= 14 ? 0xf : 0);
        word(36, 0x15);
        word(48, ap.channel > 14 ? 16 : 0);
        word(52, (1 << 6) | (1 << 2));
        word(116, ap.interval);
        word(124, unsigned(ap.interval) * ap.dtim);
        word(132, 1);
        if (idx == 13)
        {
            // mvm/mac-ctxt.c iwl_mvm_set_fw_dtim_tbtt.
            if (!ap.dtim || ap.dtimCount >= ap.dtim)
                return false;
            unsigned delta = unsigned(ap.dtimCount) * ap.interval * 1024;
            uint64_t tsf = ap.tsf + delta;
            word(100, 1);
            word(104, ap.gp2 + delta);
            memcpy(payload + 108, &tsf, 8);
            word(132, 10);
            word(136, r.aid);
            word(140, ap.gp2);
        }
        break;
    case 9: // BINDING_CONTEXT v2: MAC 0 to PHY 0. Two unused MAC slots.
        word(4, 1);
        word(12, ~0u);
        word(16, ~0u);
        break;
    case 10: // ADD_STA: AP peer, no aggregation, 20 MHz SISO.
        payload[2] = payload[3] = 0xff;
        memcpy(payload + 8, ap.bssid, 6);
        word(24, (3u << 26) | (3u << 28) | (1u << 17));
        break;
    case 11: // fw/api/datapath.h SCD_QUEUE_CONFIG v3 ADD, station 0, management TID.
    case 14: // Separate TID 0 queue for EAPOL.
    {
        word(4, 1);
        payload[8] = idx == 11 ? 15 : 0;
        word(16, 5); // iwl-fh.h TFD_QUEUE_CB_SIZE(256)
        uint64_t counts = bus + (idx == 11 ? mgmtCounts : dataCounts);
        uint64_t ring = bus + (idx == 11 ? mgmtRing : dataRing);
        memcpy(payload + 20, &counts, 8);
        memcpy(payload + 28, &ring, 8);
        break;
    }
    case 12: // fw/api/time-event.h SESSION_PROTECTION v1: keep MAC 0 on channel.
        word(4, 1);
        word(12, r.client ? 8000 : 2000);
        break;
    case 15:
    case 16: // fw/api/datapath.h SEC_KEY_CMD v1, CCMP-128 pairwise then group.
        word(0, 1);
        word(4, 1);
        word(8, idx == 15 ? 0 : r.client->gtkIndex);
        word(12, idx == 15 ? 2 : 0x42);
        memcpy(payload + 16, idx == 15 ? r.client->ptk + 32 : r.client->gtk, 16);
        if (idx == 16)
            memcpy(payload + 64, r.client->rsc, 8);
        break;
    }
    tfd[0] = size > 12 ? 2 : 1;
    set_buffer(tfd, 0, bus + offset, uint16_t(size > 12 ? 20 : size + 8));
    if (size > 12)
        set_buffer(tfd, 1, bus + offset + 20, uint16_t(size - 12));
    return true;
}

// QuZ TX_CMD v9. Firmware supplies the CCMP IV and MIC on protected data.
inline void prepare_tx(uint8_t *mem, uint64_t bus, const BootResult &r, size_t offset, unsigned length, bool data)
{
    unsigned slot = data ? r.dataNext : r.next;
    auto tfd = mem + (data ? dataRing : mgmtRing) + slot * 256;
    auto cmd = mem + offset;
    cmd[0] = 0x1c;
    cmd[2] = uint8_t(slot);
    cmd[3] = uint8_t((data ? r.dataQueue : r.queue) & 31);
    uint16_t bytes = uint16_t(length);
    memcpy(cmd + 4, &bytes, 2);
    cmd[7] = 12;
    cmd[8] = data && r.keysSet == 2 ? 1 : 3; // CMD_RATE, ENCRYPT_DIS only before keys
    uint32_t rate = ((r.tx & (0u - r.tx)) << 14) | (r.peer.channel > 14 ? 1u << 8 : 0);
    memcpy(cmd + 20, &rate, 4);
    tfd[0] = 3;
    set_buffer(tfd, 0, bus + offset, 20);
    set_buffer(tfd, 1, bus + offset + 20, 28);
    set_buffer(tfd, 2, bus + offset + 48, uint16_t(length - 24));
    uint16_t words = uint16_t((length + 3) / 4);
    memcpy(mem + (data ? dataCounts : mgmtCounts) + slot * 2, &words, 2);
}

inline bool build_management(uint8_t *mem, uint64_t bus, BootResult &r)
{
    const auto &ap = r.peer;
    if (!r.session || (r.stationStatus & 255) != 1 || !r.queue || r.queue >= 512 || r.next >= 256 || r.sent >= 2 ||
        !r.selected || !ap.length || ap.length > 32 || !ap.psk || (ap.sae && !r.client) || ap.pmfRequired ||
        !ap.groupCcmp || !ap.ccmp || !r.tx || (r.sent && (!r.txDone || !r.answered || r.apStatus[0])))
        return false;
    auto slot = r.next;
    size_t offset = mgmtData + r.sent * page;
    auto cmd = mem + offset;
    auto frame = cmd + 24;
    memcpy(frame + 4, ap.bssid, 6);
    memcpy(frame + 10, r.local, 6);
    memcpy(frame + 16, ap.bssid, 6);
    unsigned length = 30;
    if (!r.sent)
    {
        frame[0] = 0xb0; // IEEE 802.11 Open System, transaction 1 before RSN association.
        frame[26] = 1;
    }
    else
    {
        frame[24] = 0x11; // ESS and privacy.
        frame[25] = 4; // Short slot time.
        frame[26] = 10;
        frame[29] = ap.length;
        memcpy(frame + 30, ap.ssid, ap.length);
        length += ap.length;
        auto count = ap.channel > 14 ? sizeof(rates5) : sizeof(rates24);
        memcpy(frame + length, ap.channel > 14 ? rates5 : rates24, count);
        length += unsigned(count);
        // One CCMP-128 pairwise/group cipher and PSK AKM. No open fallback.
        const auto &rsn = wifi_wpa::requestRsn;
        memcpy(frame + length, rsn, sizeof(rsn));
        length += sizeof(rsn);
    }
    prepare_tx(mem, bus, r, offset, length, false);
    r.next = (slot + 1) & 255;
    ++r.sent;
    r.answered = r.txDone = false;
    return true;
}

inline const char *management_reply(const uint8_t *desc, size_t bytes, BootResult &r)
{
    if (!r.sent || r.sent > 2 || r.answered || bytes < 48 || (desc[12] & 3) != 3 ||
        desc[34] != r.peer.channel)
        return nullptr;
    auto frame = desc + 48;
    auto size = little32(desc) & 0xffff;
    unsigned pad = desc[3] & 0x20 ? 2 : 0;
    if (size > bytes - 48 || size < 30 + pad + (desc[2] >> 4) * 2 ||
        frame[0] != (r.sent == 1 ? 0xb0 : 0x10) || (frame[1] & 0x47) || (frame[22] & 15))
        return nullptr;
    for (unsigned j = 0; j < 6; ++j)
        if (frame[4 + j] != r.local[j] || frame[10 + j] != r.peer.bssid[j] || frame[16 + j] != r.peer.bssid[j])
            return nullptr;
    auto body = frame + 24 + pad;
    if (r.sent == 1 && little32(body) != 0x00020000)
        return nullptr;
    auto status = body + (r.sent == 1 ? 4 : 2);
    r.answered = true;
    r.apStatus[r.sent - 1] = status[0] | (unsigned(status[1]) << 8);
    if (r.apStatus[r.sent - 1])
        return r.sent == 1 ? "AUTH_REJECTED" : "ASSOC_REJECTED";
    if (r.sent == 2)
    {
        unsigned aid = (body[4] | (unsigned(body[5]) << 8)) & 0x3fff;
        if (!aid || aid > 2007)
            return "BAD_AID";
        r.aid = aid;
    }
    return nullptr;
}

inline void receive_key(const uint8_t *desc, unsigned bytes, BootResult &r)
{
    if (!r.client || r.sent != 2 || bytes < 48 || (desc[12] & 3) != 3 || desc[34] != r.peer.channel)
        return;
    unsigned size = little32(desc) & 65535;
    if (size > bytes - 48 || size < 32)
        return;
    auto frame = desc + 48;
    if ((frame[0] != 8 && frame[0] != 0x88) || (frame[1] & 0xc7) != 2 || (frame[22] & 15) ||
        !wifi_wpa::equal(frame + 4, r.local, 6) || !wifi_wpa::equal(frame + 10, r.peer.bssid, 6) ||
        !wifi_wpa::equal(frame + 16, r.peer.bssid, 6))
        return;
    unsigned header = (frame[0] == 8 ? 24 : 26) + ((desc[3] & 32) ? 2 : 0);
    unsigned tail = (desc[2] >> 4) * 2;
    if (size < header + 8 + tail || !wifi_wpa::equal(frame + header, wifi_wpa::llc, 8))
        return;
    r.client->receive(frame + header + 8, size - header - 8 - tail);
}

// QuZ RX_MPDU v1: CCMP header remains, padding follows the IV (mvm/rxmq.c).
inline void receive_ip(const uint8_t *desc, unsigned bytes, BootResult &r)
{
    auto &dhcp = r.dhcp;
    if (!r.client || r.keysSet != 2 || !dhcp.xid || bytes < 48 || desc[34] != r.peer.channel)
        return;
    unsigned size = little32(desc) & 65535;
    if (size > bytes - 48 || size < 40 || (desc[3] & 0x40))
        return;
    auto frame = desc + 48;
    if ((frame[0] != 8 && frame[0] != 0x88) || (frame[1] & 0xc7) != 0x42 || (frame[22] & 15) ||
        !wifi_wpa::equal(frame + 10, r.peer.bssid, 6))
        return;
    constexpr uint8_t broadcast[] = {255,255,255,255,255,255};
    bool group = wifi_wpa::equal(frame + 4, broadcast, 6);
    if (!group && !wifi_wpa::equal(frame + 4, r.local, 6))
        return;
    bool qos = frame[0] == 0x88;
    if (qos && (frame[24] & 128))
        return;
    unsigned header = qos ? 26 : 24;
    unsigned tail = (desc[2] >> 4) * 2;
    unsigned skip = header + 8 + ((desc[3] & 32) ? 2 : 0);
    if (size < skip + 8 + tail)
        return;
    auto iv = frame + header;
    // Require CRC, overrun and MIC checks, CCM cipher and the negotiated key ID.
    if ((little32(desc + 12) & 0x7c3) != 0x243 || iv[2] ||
        iv[3] != (0x20u | (group ? r.client->gtkIndex << 6 : 0u)))
    {
        ++dhcp.badProtection;
        return;
    }
    uint64_t pn = (little32(iv) & 65535) | (uint64_t(little32(iv + 4)) << 16);
    auto &previous = dhcp.pn[group][qos ? frame[24] & 15 : 0];
    if (pn <= previous)
    {
        ++dhcp.badProtection;
        return;
    }
    previous = pn;
    ++dhcp.secureRx;
    if (dhcp.bound) {
        quz_packet(frame,frame+skip,size-skip-tail,r.local,dhcp.lease.ip);
        return;
    }
    if (!wifi_wpa::equal(frame + skip, wifi_dhcp::snap, 8))
        return;
    ++dhcp.ipv4Rx;
    dhcp.receive(frame + skip + 8, size - skip - 8 - tail, r.local);
}

// iwlwifi fw/api/alive.h and iwl-trans.h. Interrupt bit 0 alone is not an ALIVE response.
inline const char *receive(const uint8_t *mem, BootResult &r)
{
    unsigned index = *reinterpret_cast<const volatile uint16_t *>(mem + statusAt) & 0xfff;
    r.closed = r.received + ((index - r.received) & unsigned(slots - 1));
    if (index >= slots || r.closed > posted + r.recycled)
        return "BAD_RX_INDEX";
    quz_lfence();
    while (r.received < r.closed)
    {
        auto id = little32(mem + usedAt + (r.received++ % slots) * 4) & 0xfff;
        if (!id || id > posted)
            return "BAD_RX_ID";
        auto bit = 1ull << (id % 64);
        if (r.completed[id / 64] & bit)
            return "DUPLICATE_RX_ID";
        r.completed[id / 64] |= bit;
        auto buffer = mem + rxAt + (id - 1) * page;
        // iwl-trans.h FH_RSCSR_FRAME_ALIGN and FH_RSCSR_FRAME_INVALID.
        for (size_t offset = 0; offset < page;)
        {
            auto p = buffer + offset;
            auto header = little32(p);
            if (header == 0x55550000 || (offset && !header))
                break;
            unsigned len = header & 0x3fff;
            if (len < 4 || len > page - offset - 4)
                return "BAD_RX_LENGTH";
            offset += (len + 4 + 63) & ~63u;
            ++r.packets;
            unsigned sequence = p[6] | (unsigned(p[7]) << 8);
            if (r.replies < r.submitted && sequence == r.replies)
            {
                auto sent = mem + commandData + page * r.replies;
                if (p[4] != sent[0] || (p[5] != sent[1] && !(sent[1] == 1 && !p[5])))
                    return "REPLY_MISMATCH";
                if (r.replies == 2 && !read_channels(p + 8, len - 4, r))
                    return "NVM_INVALID";
                if (sent[0] == 0x17 && sent[1] == 5)
                {
                    if (len != 12)
                        return "QUEUE_SHORT";
                    unsigned queue = little32(p + 8) & 0xffff;
                    if (!queue || queue >= 512 || queue == r.queue)
                        return "QUEUE_INVALID";
                    (r.accepted ? r.dataQueue : r.queue) = queue;
                    (r.accepted ? r.dataNext : r.next) = little32(p + 12) & 255;
                }
                if (sent[0] == 0x18 && sent[1] == 5)
                {
                    if (len != 4 && (len != 8 || little32(p + 8)))
                        return "KEY_REJECTED";
                    ++r.keysSet;
                }
                if (sent[1] == 1 && (sent[0] == 0x2b || sent[0] == 0x18))
                {
                    if (len < 8)
                        return "SHORT_STATUS";
                    if (sent[0] == 0x2b)
                    {
                        r.bindingStatus = little32(p + 8);
                        if (r.bindingStatus)
                            return "BIND_REJECTED";
                    }
                    else
                    {
                        r.stationStatus = little32(p + 8);
                        if ((r.stationStatus & 0xff) != 1)
                            return "STA_REJECTED";
                    }
                }
                ++r.replies;
                continue;
            }
            if (p[5] == 3 && p[4] == 0xfb && (sequence & 0x8000) && r.queue)
            {
                if (len != 20 || little32(p + 8) || little32(p + 20) || little32(p + 12) != 1)
                    return "SESSION_FAILED";
                r.session = little32(p + 16) == 1;
                if (!r.session && r.keysSet != 2)
                    return "SESSION_ENDED";
            }
            if (p[5] > 1)
                continue;
            if (p[4] == 0x1c && r.dhcp.pending)
            {
                if (len < 52 || p[8] != 1 || (little32(p + 44) & 0xffff) != r.dataQueue || p[52] != r.dataNext)
                    return "DHCP_TX_INVALID";
                r.dhcp.tx[r.dhcp.requesting] = p[48];
                if (p[48] != 1 && p[48] != 2)
                    return "DHCP_TX_FAILED";
                r.dhcp.pending = false;
            }
            if (p[4] == 0x1c && r.keyPending)
            {
                if (len < 52 || p[8] != 1 || (little32(p + 44) & 0xffff) != r.dataQueue ||
                    p[52] != r.dataNext || (r.keyStep != 1 && r.keyStep != 3))
                    return "KEY_TX_INVALID";
                r.keyTx[r.keyStep / 2] = p[48];
                if (p[48] != 1 && p[48] != 2)
                    return "KEY_TX_FAILED";
                r.keyPending = false;
                ++r.keyStep;
            }
            if (p[4] == 0x1c && r.sent && !r.txDone)
            {
                // TX_RSP v7: one status followed by scheduler SSN (mvm/tx.c).
                if (len < 52 || p[8] != 1 || (little32(p + 44) & 0xffff) != r.queue || p[52] != r.next)
                    return "MGMT_TX_INVALID";
                r.txStatus[r.sent - 1] = p[48];
                if (p[48] != 1 && p[48] != 2)
                    return "MGMT_TX_FAILED";
                r.txDone = true;
            }
            if (p[4] == 0xc1 && (sequence & 0x8000) && r.sent)
            {
                if (r.keysSet == 2)
                    receive_ip(p + 8, len - 4, r);
                else
                {
                    receive_key(p + 8, len - 4, r);
                    if (auto failure = management_reply(p + 8, len - 4, r))
                        return failure;
                }
            }
            if (p[4] == 4 && r.submitted >= 2 && (sequence & 0x8000))
                r.initialized = true;
            if (p[4] == 0x0f && r.scanning && (sequence & 0x8000))
            {
                if (len != 20 || little32(p + 8) != unsigned(r.retry) || r.scanStatus)
                    return "SCAN_INVALID";
                r.scanStatus = p[14];
                if (r.scanStatus != 1)
                    return "SCAN_ABORTED";
            }
            Network network{};
            if (p[4] == 0xc1 && r.scanning && !r.scanStatus)
            {
                const uint8_t *rsn = nullptr;
                if (parse_network(p + 8, len - 4, network, &rsn))
                {
                    r.record(network, rsn);
                    r.probeResponses += p[8 + 48] == 0x50;
                }
                else
                    ++r.rejected;
            }
            if (p[4] != 1)
                continue;
            if (r.status || len < 72)
                return "SHORT_ALIVE";
            r.status = little32(p + 8) & 0xffff;
            r.major = little32(p + 12);
            r.minor = little32(p + 16);
            return r.status == 0xcafe ? "ALIVE" : "ALIVE_REJECTED";
        }
    }
    return nullptr;
}

// iwlwifi v6.12 pcie/trans-gen2.c, pcie/trans.c, pcie/rx.c, iwl-csr.h, iwl-prph.h.
template<class Io> struct Transport
{
    Io *io;
    uint64_t (*delay)(size_t);
    bool read(unsigned reg, uint32_t &v)
    {
        return !io->readMem(io, 2, 0, reg, 1, &v) && v != ~0u;
    }
    bool write(unsigned reg, uint32_t v)
    {
        return !io->writeMem(io, 2, 0, reg, 1, &v);
    }
    bool update(unsigned reg, uint32_t set, uint32_t clear = 0)
    {
        uint32_t v;
        return read(reg, v) && write(reg, (v & ~clear) | set);
    }
    bool poll(unsigned reg, uint32_t mask, uint32_t value, unsigned tries)
    {
        uint32_t v;
        while (tries--)
        {
            if (!read(reg, v))
                return false;
            if ((v & mask) == value)
                return true;
            if (delay(10))
                return false;
        }
        return false;
    }
    bool claim()
    {
        return update(0, 0x400000) && poll(0, 0x400000, 0x400000, 6) && update(0x88, 32);
    }
    // QuZ CSR STRAP then OTP, iwl-nvm-parse.c iwl_flip_hw_address.
    bool local_address(uint8_t (&addr)[6])
    {
        constexpr unsigned registers[] = {0x388u, 0x380u};
        for (unsigned reg : registers)
        {
            uint32_t hi, lo;
            if (!read(reg, hi) || !read(reg + 4, lo) || (hi & 0x01000000) || !(hi | (lo & 0xffff)))
                continue;
            for (unsigned i = 0; i < 4; ++i)
                addr[i] = uint8_t(hi >> (24 - 8 * i));
            addr[4] = uint8_t(lo >> 8);
            addr[5] = uint8_t(lo);
            return true;
        }
        return false;
    }
    const char *associate(uint8_t *mem, uint64_t bus, BootResult &r)
    {
        while (r.sent < 2)
        {
            if (!poll(control, 0x08000000, 0x08000000, 1))
                return "RF_KILL";
            if (!build_management(mem, bus, r))
                return "MGMT_INVALID";
            quz_mfence();
            if (!write(0x460, (r.queue << 16) | r.next))
            {
                --r.sent;
                return "MGMT_IO_FAILED";
            }
            for (unsigned i = 0; i < 7500; ++i)
            {
                uint32_t cause;
                if (delay(100) || !read(8, cause))
                    return "MGMT_POLL_FAILED";
                r.interrupts |= cause;
                if (cause & 0x22000000)
                    return "MGMT_DEVICE_ERROR";
                if (auto error = drain_rx(mem, bus, r))
                    return error;
                if (r.txDone && r.answered)
                    break;
            }
            if (!r.txDone)
                return "MGMT_TX_TIMEOUT";
            if (!r.answered)
                return r.sent == 1 ? "AUTH_TIMEOUT" : "ASSOC_TIMEOUT";
        }
        r.accepted = r.aid != 0;
        return r.accepted ? "ASSOC_ACCEPTED" : "BAD_AID";
    }
    const char *exchange(uint8_t *mem, uint64_t bus, BootResult &r)
    {
        if (!r.client || !r.dataQueue || !r.accepted || !r.session)
            return "WPA_STATE";
        auto &client = *r.client;
        for (unsigned round = 0; round < 2; ++round)
        {
            for (unsigned i = 0; i < 24000; ++i)
            {
                if (!r.keyPending && (round ? r.keyStep == 4 : r.keyStep == 2))
                    break;
                if (!r.keyPending && client.packetBytes)
                {
                    if (auto error = client.process(r.local, r.peer.bssid))
                        return error;
                    ++r.keyStep;
                    size_t offset = keyData + round * page;
                    auto frame = mem + offset + 24;
                    frame[0] = 8;
                    frame[1] = 1; // To DS
                    memcpy(frame + 4, r.peer.bssid, 6);
                    memcpy(frame + 10, r.local, 6);
                    memcpy(frame + 16, r.peer.bssid, 6);
                    memcpy(frame + 24, wifi_wpa::llc, 8);
                    unsigned length = client.response(frame + 32);
                    if (!length || !poll(control, 0x08000000, 0x08000000, 1))
                        return "KEY_TX_UNAVAILABLE";
                    prepare_tx(mem, bus, r, offset, length + 32, true);
                    r.dataNext = (r.dataNext + 1) & 255;
                    r.keyPending = true;
                    quz_mfence();
                    if (!write(0x460, (r.dataQueue << 16) | r.dataNext))
                        return "KEY_IO_FAILED";
                }
                uint32_t cause;
                if (delay(100) || !read(8, cause))
                    return "KEY_POLL_FAILED";
                r.interrupts |= cause;
                if (cause & 0x22000000)
                    return "KEY_DEVICE_ERROR";
                if (auto error = drain_rx(mem, bus, r))
                    return error;
            }
            if (r.keyPending)
                return "KEY_TX_TIMEOUT";
            if (r.keyStep != 2 * (round + 1))
                return round ? "WPA_M3_TIMEOUT" : "WPA_M1_TIMEOUT";
        }
        return nullptr;
    }
    // QuZ RFH, iwlwifi v6.12 pcie/rx.c. Return only fully consumed groups of eight.
    const char *drain_rx(uint8_t *mem, uint64_t bus, BootResult &r)
    {
        if (auto error = receive(mem, r))
            return error;
        return restock(mem, bus, r) ? nullptr : "RX_POST_FAILED";
    }
    bool restock(uint8_t *mem, uint64_t bus, BootResult &r)
    {
        unsigned end = r.received & ~7u;
        if (end == r.recycled)
            return true;
        auto freeRing = reinterpret_cast<uint64_t *>(mem + freeAt);
        while (r.recycled < end)
        {
            unsigned id = little32(mem + usedAt + (r.recycled % slots) * 4) & 0xfff;
            if (!id || id > posted || !(r.completed[id / 64] & (1ull << (id % 64))))
                return false;
            r.completed[id / 64] &= ~(1ull << (id % 64));
            size_t offset = rxAt + (id - 1) * page;
            memset(mem + offset, 0, page);
            freeRing[(posted + r.recycled++) % slots] = (bus + offset) | id;
        }
        quz_mfence();
        return write(0x1c80, unsigned((posted + end) % slots));
    }
    const char *poll_dhcp(uint8_t *mem, uint64_t bus, BootResult &r)
    {
        uint32_t cause;
        if (delay(100) || !read(8, cause))
            return "DHCP_POLL_FAILED";
        r.interrupts |= cause;
        if (cause & 0x22000000)
            return "DHCP_DEVICE_ERROR";
        return drain_rx(mem, bus, r);
    }
    const char *request_lease(uint8_t *mem, uint64_t bus, BootResult &r)
    {
        auto &dhcp = r.dhcp;
        unsigned elapsed = 0, discoverSeconds = 0;
        for (unsigned phase = 0; phase < 2; ++phase)
        {
            dhcp.requesting = phase == 1;
            for (unsigned attempt = 0; attempt < 2; ++attempt)
            {
                if (!poll(control, 0x08000000, 0x08000000, 1))
                    return "RF_KILL";
                // A new transaction may reuse these pages only after TX completion.
                size_t offset = ipData + (phase * 2 + attempt) * page;
                memset(mem + offset, 0, page);
                auto frame = mem + offset + 24;
                frame[0] = 8;
                frame[1] = 0x41; // Protected, To DS. AP is receiver, destination is broadcast.
                memcpy(frame + 4, r.peer.bssid, 6);
                memcpy(frame + 10, r.local, 6);
                memset(frame + 16, 255, 6);
                memcpy(frame + 24, wifi_dhcp::snap, 8);
                // RFC 2131 section 3.1: every REQUEST repeats the selected DISCOVER's secs.
                if (!phase)
                    discoverSeconds = elapsed / 10000;
                dhcp.build(frame + 32, r.local, discoverSeconds);
                prepare_tx(mem, bus, r, offset, 32 + wifi_dhcp::packetSize, true);
                r.dataNext = (r.dataNext + 1) & 255;
                dhcp.pending = true;
                ++dhcp.attempts[phase];
                quz_mfence();
                if (!write(0x460, (r.dataQueue << 16) | r.dataNext))
                    return "DHCP_IO_FAILED";
                unsigned wait = 32000 + ((dhcp.xid >> (phase * 16)) & 0x3fff);
                for (unsigned i = 0; i < wait; ++i)
                {
                    if (auto error = poll_dhcp(mem, bus, r))
                        return error;
                    ++elapsed;
                    if (!dhcp.pending && (dhcp.nak || (phase ? dhcp.lease.ip : dhcp.offer.ip)))
                        break;
                }
                if (dhcp.pending)
                    return "DHCP_TX_TIMEOUT";
                if (dhcp.nak)
                    return nullptr;
                if (phase ? dhcp.lease.ip : dhcp.offer.ip)
                    break;
            }
            if (!(phase ? dhcp.lease.ip : dhcp.offer.ip))
                return phase ? "DHCP_ACK_TIMEOUT" : "DHCP_OFFER_TIMEOUT";
        }
        dhcp.bound = true;
        return nullptr;
    }
    const char *acquire_ip(uint8_t *mem, uint64_t bus, BootResult &r)
    {
        auto &dhcp = r.dhcp;
        if (!r.client || !r.accepted || r.keyStep != 4 || r.keysSet != 2 || !r.dataQueue || r.keyPending)
            return "WPA_INCOMPLETE";
        // Replay counters belong to the installed keys, not a DHCP transaction.
        uint64_t rsc = 0;
        memcpy(&rsc, r.client->rsc, 6);
        for (auto &pn : dhcp.pn[1])
            pn = rsc;
        unsigned ids[wifi_dhcp::maxTransactions]{};
        for (unsigned round = 0; round < wifi_dhcp::maxTransactions; ++round)
        {
            // RFC 2131 section 3.1, 4.4.1: return to INIT after NAK, ignoring late replies.
            unsigned id = 0;
            for (unsigned i = 0; i < 10 && !id; ++i)
            {
                unsigned candidate;
                if (!quz_random(&candidate))
                    continue;
                id = candidate;
                for (auto used : ids)
                    if (id == used)
                        id = 0;
            }
            if (!id)
                return "DHCP_NO_XID";
            if (round)
            {
                unsigned wait = round * 10000 + (id & 8191);
                for (unsigned tick = 0; tick < wait; ++tick)
                    if (auto error = poll_dhcp(mem, bus, r))
                        return error;
            }
            ids[round] = dhcp.xid = id;
            dhcp.nak = false;
            if (auto error = request_lease(mem, bus, r))
                return error;
            if (dhcp.bound)
                return "DHCP_BOUND";
        }
        return "DHCP_NAK";
    }
    const char *scan(uint8_t *mem, uint64_t bus, BootResult &r)
    {
        if (r.major != 77 || r.minor != 0xb405f9d4)
            return "UNEXPECTED_LMAC";
        constexpr const char *timeouts[] = {"INIT_CFG_TIMEOUT", "NVM_COMPLETE_TIMEOUT",
                                           "NVM_READ_TIMEOUT", "SCAN_CFG_TIMEOUT", "SCAN_ACK_TIMEOUT",
                                           "ANT_TIMEOUT", "PHY_TIMEOUT", "RLC_TIMEOUT", "MAC_TIMEOUT",
                                           "BIND_TIMEOUT", "STA_TIMEOUT", "QUEUE_TIMEOUT", "SESSION_ACK_TIMEOUT",
                                           "MAC_UPDATE_TIMEOUT", "DATA_QUEUE_TIMEOUT", "PAIR_KEY_TIMEOUT", "GROUP_KEY_TIMEOUT"};
        for (unsigned idx = 0; idx < sizeof(timeouts) / sizeof(timeouts[0]); ++idx)
        {
            if (idx == 5)
            {
                if (!r.targetSize)
                    return "SCAN_COMPLETE";
                if (!r.selected)
                    return r.seen ? "TARGET_INCOMPATIBLE" : "TARGET_NOT_FOUND";
                if (!local_address(r.local))
                    return "NO_LOCAL_ADDRESS";
            }
            if (idx == 3 && !r.channels)
                return "NO_CHANNELS";
            if (idx == 11 && (!r.peer.personal() || (r.peer.sae && !r.client)))
                return "STA_READY";
            if (!poll(control, 0x08000000, 0x08000000, 1))
                return "RF_KILL";
            if (!build_command(mem, bus, r))
                return "CMD_INVALID";
            quz_mfence();
            ++r.submitted;
            if (!write(0x460, r.submitted))
                return "CMD_IO_FAILED";
            if (idx == 4)
                r.scanning = true;
            for (unsigned i = 0; i < (idx == 4 ? 140000u : 25000u); ++i)
            {
                uint32_t cause;
                if (delay(100) || !read(8, cause))
                    return "CMD_POLL_FAILED";
                r.interrupts |= cause;
                if (cause & 0x22000000)
                    return "CMD_DEVICE_ERROR";
                if (auto error = drain_rx(mem, bus, r))
                    return error;
                if (r.replies == r.submitted && (idx != 1 || r.initialized) && (idx != 4 || r.scanStatus) &&
                    (idx != 12 || r.session))
                    break;
            }
            if (r.replies != r.submitted)
                return timeouts[idx];
            if (idx == 1 && !r.initialized)
                return "INIT_TIMEOUT";
            if (idx == 12 && !r.session)
                return "SESSION_TIMEOUT";
            if (idx == 12)
            {
                auto status = associate(mem, bus, r);
                if (!r.accepted || !r.client)
                    return status;
                if (!r.peer.dtim || r.peer.dtimCount >= r.peer.dtim)
                    return "DTIM_MISSING";
            }
            if (idx == 14)
                if (auto error = exchange(mem, bus, r))
                    return error;
            if (idx == 4 && !r.scanStatus)
                return "SCAN_TIMEOUT";
            if (idx == 4 && !r.retry)
            {
                r.firstPass = r.announcements;
                if (r.targetSize && !r.seen)
                {
                    r.retry = true;
                    r.directed = r.probeMask && local_address(r.local);
                    r.scanStatus = 0;
                    --idx; // Retry once after both ACK and SCAN_COMPLETE.
                }
            }
        }
        return acquire_ip(mem, bus, r);
    }
    const char *start(uint8_t *mem, uint64_t bus, BootResult &r)
    {
        if (!update(0x20, 0x80) || delay(6000) || !claim())
            return "RESET_FAILED";
        if (!write(0xc, 0) || !write(8, ~0u) || !write(0x5c, 6) || !update(0x100, 0x800000) ||
            !update(0x240, 0xffff0000) || !update(0, 0x80000) || !update(control, 4) ||
            !poll(control, 0x15, 5, 2500))
            return "INIT_FAILED";
        if (!poll(control, 0x08000000, 0x08000000, 1))
            return "RF_KILL";
        if (!update(0xa8, 0x800fffff) || !update(control, 8) || !poll(control, 0x11, 1, 1500))
            return "MAC_ACCESS_FAILED";
        quz_mfence();
        // PCI command bus mastering stays disabled until the DMA context is complete.
        if (io->attributes(io, 2, 0x400, nullptr))
            return "MASTER_DENIED";
        if (!write(0x40, uint32_t(bus)) || !write(0x44, 0) ||
            !write(0x444, 0x03005c44) || !write(0x44c, 1) || !update(control, 0, 8))
            return "START_IO_FAILED";
        bool supplied = false;
        for (unsigned i = 0; i < 20000; ++i)
        {
            uint32_t cause;
            if (delay(100) || !read(8, cause))
                return "POLL_FAILED";
            r.interrupts |= cause;
            if (cause & 0x22000000)
                return "DEVICE_ERROR";
            if (!supplied && (cause & 1))
            {
                if (!write(8, 1) || !write(0x1c80, unsigned(posted)))
                    return "RX_POST_FAILED";
                supplied = true;
            }
            if (supplied)
                if (auto result = receive(mem, r))
                    return r.status == 0xcafe ? scan(mem, bus, r) : result;
        }
        return supplied ? "RX_TIMEOUT" : "ROM_TIMEOUT";
    }
    bool stop()
    {
        bool halted = update(0x20, 0x200) && poll(0x20, 0x100, 0x100, 100);
        bool disabled = !io->attributes(io, 3, 0x400, nullptr);
        uint32_t command = 0;
        disabled = disabled && !io->readConfig(io, 2, 4, 1, &command) && !(command & 4);
        bool reset = update(0x20, 0x80) && !delay(6000) && update(control, 0, 12);
        return halted && disabled && reset && !io->flush(io);
    }
};
}
