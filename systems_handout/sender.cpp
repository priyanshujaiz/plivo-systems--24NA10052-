#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "protocol.hpp"

static int make_udp() {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { perror("socket"); exit(1); }
    return fd;
}

static sockaddr_in addr4(const char *ip, uint16_t port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port   = htons(port);
    inet_pton(AF_INET, ip, &a.sin_addr);
    return a;
}

int main() {
    int src_fd = make_udp();
    sockaddr_in src_addr = addr4("127.0.0.1", PORT_SRC_IN);
    if (bind(src_fd, (sockaddr *)&src_addr, sizeof src_addr) < 0) {
        perror("bind 47010");
        return 1;
    }

    int out_fd = make_udp();
    sockaddr_in relay = addr4("127.0.0.1", PORT_UP_OUT);

    uint8_t in_buf[512];
    uint8_t pkt[PKTLEN];

    uint8_t grp[FEC_N][PAYLOAD];
    int     grp_pos = 0;

    for (;;) {
        ssize_t n = recvfrom(src_fd, in_buf, sizeof in_buf, 0, nullptr, nullptr);
        if (n < 4) continue;

        uint32_t seq;
        memcpy(&seq, in_buf, 4);
        seq = ntohl(seq);

        uint16_t gid  = static_cast<uint16_t>(seq / FEC_N);
        uint8_t  gpos = static_cast<uint8_t>(seq % FEC_N);

        Hdr hdr{};
        hdr.type = T_DATA;
        hdr.seq  = htonl(seq);
        hdr.gid  = htons(gid);
        hdr.gpos = gpos;

        memcpy(pkt,       &hdr,       HDR);
        memcpy(pkt + HDR, in_buf + 4, PAYLOAD);
        sendto(out_fd, pkt, PKTLEN, 0, (sockaddr *)&relay, sizeof relay);

        memcpy(grp[gpos], in_buf + 4, PAYLOAD);
        grp_pos++;

        if (grp_pos == FEC_N) {
            uint8_t xb[PAYLOAD] = {};
            for (int k = 0; k < FEC_N; k++)
                for (int b = 0; b < PAYLOAD; b++)
                    xb[b] ^= grp[k][b];

            Hdr ph{};
            ph.type = T_PARITY;
            ph.seq  = htonl(seq);
            ph.gid  = htons(gid);
            ph.gpos = FEC_N;

            memcpy(pkt,       &ph, HDR);
            memcpy(pkt + HDR, xb,  PAYLOAD);
            sendto(out_fd, pkt, PKTLEN, 0, (sockaddr *)&relay, sizeof relay);

            grp_pos = 0;
        }
    }

    return 0;
}
