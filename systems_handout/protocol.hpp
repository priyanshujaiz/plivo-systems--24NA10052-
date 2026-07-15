#pragma once

#include <cstdint>
#include <cstring>
#include <arpa/inet.h>

static constexpr uint16_t PORT_SRC_IN   = 47010;
static constexpr uint16_t PORT_UP_OUT   = 47001;
static constexpr uint16_t PORT_DN_IN    = 47002;
static constexpr uint16_t PORT_FB_OUT   = 47003;
static constexpr uint16_t PORT_FB_IN    = 47004;
static constexpr uint16_t PORT_PLAY_OUT = 47020;

static constexpr int PAYLOAD  = 160;
static constexpr int FRAME_US = 20000;

enum PktType : uint8_t {
    T_DATA   = 0x01,
    T_PARITY = 0x02,
    T_NACK   = 0x03,
};

#pragma pack(push, 1)
struct Hdr {
    uint8_t  type;
    uint32_t seq;
    uint16_t gid;
    uint8_t  gpos;
};
#pragma pack(pop)

static constexpr int HDR    = static_cast<int>(sizeof(Hdr));
static constexpr int PKTLEN = HDR + PAYLOAD;

static constexpr int FEC_N  = 2;
