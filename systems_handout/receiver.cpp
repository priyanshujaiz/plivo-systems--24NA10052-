#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_set>

#include "protocol.hpp"

using Clock = std::chrono::system_clock;
using TP    = Clock::time_point;

static constexpr int BUF_SIZE   = 256;
static constexpr int GRP_SLOTS  = BUF_SIZE / FEC_N;
static constexpr int HPKT       = 4 + PAYLOAD;

struct Slot {
    bool    filled;
    uint8_t payload[PAYLOAD];
};

struct Group {
    uint8_t data[FEC_N][PAYLOAD];
    uint8_t parity[PAYLOAD];
    bool    data_ok[FEC_N];
    bool    parity_ok;
    int     data_cnt;
};

static Slot              g_buf[BUF_SIZE];
static Group             g_grp[GRP_SLOTS];
static std::mutex        g_mu;
static std::atomic<uint32_t> g_next{0};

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

static TP to_tp(double t) {
    return TP{std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(t))};
}

static void wait_until(TP target) {
    auto early = target - std::chrono::milliseconds(15);
    if (Clock::now() < early)
        std::this_thread::sleep_until(early);
    while (Clock::now() < target) {}
}

static void try_recover(uint16_t gid) {
    Group &g = g_grp[gid % GRP_SLOTS];
    if (g.data_cnt != FEC_N - 1 || !g.parity_ok) return;

    int miss = -1;
    for (int k = 0; k < FEC_N; k++) {
        if (!g.data_ok[k]) { miss = k; break; }
    }
    if (miss < 0) return;

    uint8_t rec[PAYLOAD];
    memcpy(rec, g.parity, PAYLOAD);
    for (int k = 0; k < FEC_N; k++) {
        if (k == miss) continue;
        for (int b = 0; b < PAYLOAD; b++)
            rec[b] ^= g.data[k][b];
    }

    uint32_t seq = static_cast<uint32_t>(gid) * FEC_N + miss;
    uint32_t nxt = g_next.load(std::memory_order_relaxed);
    if (seq < nxt || seq >= nxt + BUF_SIZE) return;

    int slot = static_cast<int>(seq % BUF_SIZE);
    if (!g_buf[slot].filled) {
        memcpy(g_buf[slot].payload, rec, PAYLOAD);
        g_buf[slot].filled = true;
    }
    g.data_ok[miss] = true;
    g.data_cnt++;
}

static void recv_thread(int fd) {
    std::unordered_set<uint32_t> seen_d;
    std::unordered_set<uint16_t> seen_p;
    uint8_t raw[1500];
    pollfd pfd{fd, POLLIN, 0};

    for (;;) {
        if (poll(&pfd, 1, 5) <= 0) continue;
        if (!(pfd.revents & POLLIN)) continue;

        ssize_t n = recvfrom(fd, raw, sizeof raw, 0, nullptr, nullptr);
        if (n < HDR) continue;

        Hdr hdr{};
        memcpy(&hdr, raw, HDR);
        uint32_t seq = ntohl(hdr.seq);
        uint16_t gid = ntohs(hdr.gid);

        std::lock_guard<std::mutex> lk(g_mu);

        if (hdr.type == T_DATA) {
            if (seen_d.count(seq)) continue;
            seen_d.insert(seq);

            uint32_t nxt = g_next.load(std::memory_order_relaxed);
            if (seq < nxt || seq >= nxt + BUF_SIZE) continue;

            int slot = static_cast<int>(seq % BUF_SIZE);
            if (!g_buf[slot].filled) {
                memcpy(g_buf[slot].payload, raw + HDR, PAYLOAD);
                g_buf[slot].filled = true;
            }

            Group &g = g_grp[gid % GRP_SLOTS];
            int gp = static_cast<int>(hdr.gpos);
            if (gp < FEC_N && !g.data_ok[gp]) {
                memcpy(g.data[gp], raw + HDR, PAYLOAD);
                g.data_ok[gp] = true;
                g.data_cnt++;
            }
            try_recover(gid);

        } else if (hdr.type == T_PARITY) {
            if (seen_p.count(gid)) continue;
            seen_p.insert(gid);

            Group &g = g_grp[gid % GRP_SLOTS];
            if (!g.parity_ok) {
                memcpy(g.parity, raw + HDR, PAYLOAD);
                g.parity_ok = true;
            }
            try_recover(gid);
        }
    }
}

static void play_thread(double t0, double delay_s) {
    int out_fd = make_udp();
    sockaddr_in player = addr4("127.0.0.1", PORT_PLAY_OUT);
    uint8_t opkt[HPKT];
    uint32_t i = 0;

    static constexpr double SEND_AHEAD = 0.002;
    for (;;) {
        wait_until(to_tp(t0 + delay_s + i * 0.020 - SEND_AHEAD));

        int slot = static_cast<int>(i % BUF_SIZE);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_buf[slot].filled) {
                uint32_t sbe = htonl(i);
                memcpy(opkt,     &sbe,               4);
                memcpy(opkt + 4, g_buf[slot].payload, PAYLOAD);
                sendto(out_fd, opkt, HPKT, 0,
                       (sockaddr *)&player, sizeof player);
            }
            g_buf[slot].filled = false;

            if ((i % FEC_N) == static_cast<uint32_t>(FEC_N - 1))
                memset(&g_grp[(i / FEC_N) % GRP_SLOTS], 0, sizeof(Group));
        }
        g_next.store(i + 1, std::memory_order_relaxed);
        ++i;
    }
}

int main() {
    double t0      = getenv("T0")       ? atof(getenv("T0"))       : 0.0;
    double delay_s = getenv("DELAY_MS") ? atof(getenv("DELAY_MS")) / 1000.0 : 0.150;

    int dn_fd = make_udp();
    sockaddr_in dn_addr = addr4("127.0.0.1", PORT_DN_IN);
    if (bind(dn_fd, (sockaddr *)&dn_addr, sizeof dn_addr) < 0) {
        perror("bind 47002");
        return 1;
    }

    memset(g_buf, 0, sizeof g_buf);
    memset(g_grp, 0, sizeof g_grp);

    std::thread rt(recv_thread, dn_fd);
    std::thread pt(play_thread, t0, delay_s);

    rt.join();
    pt.join();
    return 0;
}
