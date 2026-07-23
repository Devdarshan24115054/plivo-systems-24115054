/*
 * receiver.cpp - Plivo Systems Assignment
 * Roll No: 24115054
 * 
 * Strategy: Jitter buffer + FEC recovery
 */

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <cstdint>

constexpr uint32_t FRAME_SIZE = 160;
constexpr uint32_t HARNESS_HEADER_SIZE = 4;
constexpr uint32_t HARNESS_PACKET_SIZE = HARNESS_HEADER_SIZE + FRAME_SIZE;

struct __attribute__((packed)) WireHeader {
    uint32_t seq_num;
    uint16_t payload_len;
    uint16_t checksum;
};

constexpr uint32_t WIRE_HEADER_SIZE = sizeof(WireHeader);
constexpr uint32_t WIRE_PACKET_SIZE = WIRE_HEADER_SIZE + FRAME_SIZE + FRAME_SIZE;

constexpr uint32_t JITTER_SLOTS = 512;
constexpr uint32_t JITTER_MASK = JITTER_SLOTS - 1;

struct JitterSlot {
    uint8_t data[FRAME_SIZE];
    uint8_t valid;
    uint8_t fec_data[FRAME_SIZE];
    uint8_t fec_valid;
};

static JitterSlot g_jitter[JITTER_SLOTS];
static uint32_t g_playout_seq = 0;
static uint32_t g_highest_seq = 0;
static int g_started = 0;

static uint64_t g_t0_ms = 0;
static uint32_t g_duration_s = 30;
static uint32_t g_delay_ms = 40;
static int g_sock_relay = -1;
static int g_sock_player = -1;
static volatile sig_atomic_t g_running = 1;

static void signal_handler(int) { g_running = 0; }

static uint64_t get_time_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static uint16_t fletcher16(const uint8_t* data, size_t len) {
    uint16_t sum1 = 0, sum2 = 0;
    for (size_t i = 0; i < len; ++i) {
        sum1 = (sum1 + data[i]) % 255;
        sum2 = (sum2 + sum1) % 255;
    }
    return (sum2 << 8) | sum1;
}

static int create_socket() {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { perror("socket"); exit(1); }
    int reuse = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    return fd;
}

static void bind_socket(int fd, uint16_t port) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind"); close(fd); exit(1);
    }
}

static void send_to_player(uint32_t seq, const uint8_t* data) {
    uint8_t packet[HARNESS_PACKET_SIZE];
    packet[0] = (seq >> 24) & 0xFF;
    packet[1] = (seq >> 16) & 0xFF;
    packet[2] = (seq >> 8) & 0xFF;
    packet[3] = seq & 0xFF;
    memcpy(packet + HARNESS_HEADER_SIZE, data, FRAME_SIZE);
    
    struct sockaddr_in player_addr;
    memset(&player_addr, 0, sizeof(player_addr));
    player_addr.sin_family = AF_INET;
    player_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    player_addr.sin_port = htons(47020);
    sendto(g_sock_player, packet, HARNESS_PACKET_SIZE, 0,
           (struct sockaddr*)&player_addr, sizeof(player_addr));
}

static void store_packet(uint32_t seq, const uint8_t* primary, const uint8_t* fec) {
    uint32_t idx = seq & JITTER_MASK;
    memcpy(g_jitter[idx].data, primary, FRAME_SIZE);
    g_jitter[idx].valid = 1;
    memcpy(g_jitter[idx].fec_data, fec, FRAME_SIZE);
    g_jitter[idx].fec_valid = 1;
    if (!g_started || seq > g_highest_seq) g_highest_seq = seq;
    g_started = 1;
}

static void playout() {
    if (!g_started) return;
    while (g_playout_seq <= g_highest_seq) {
        uint32_t idx = g_playout_seq & JITTER_MASK;
        if (g_jitter[idx].valid) {
            send_to_player(g_playout_seq, g_jitter[idx].data);
            g_jitter[idx].valid = 0;
        } else {
            uint32_t next_idx = (g_playout_seq + 1) & JITTER_MASK;
            if (g_jitter[next_idx].valid && g_jitter[next_idx].fec_valid) {
                send_to_player(g_playout_seq, g_jitter[next_idx].fec_data);
                g_jitter[next_idx].fec_valid = 0;
            }
        }
        g_playout_seq++;
    }
}

int main(int argc, char* argv[]) {
    (void)argc; (void)argv;
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    
    const char* t0_env = getenv("T0");
    if (t0_env) g_t0_ms = strtoull(t0_env, nullptr, 10);
    const char* dur_env = getenv("DURATION_S");
    if (dur_env) g_duration_s = strtoul(dur_env, nullptr, 10);
    const char* delay_env = getenv("DELAY_MS");
    if (delay_env) g_delay_ms = strtoul(delay_env, nullptr, 10);
    
    uint64_t end_time_ms = g_t0_ms + g_duration_s * 1000 + g_delay_ms + 1000;
    
    g_sock_relay = create_socket();
    bind_socket(g_sock_relay, 47002);
    g_sock_player = create_socket();
    
    int flags = fcntl(g_sock_relay, F_GETFL, 0);
    fcntl(g_sock_relay, F_SETFL, flags | O_NONBLOCK);
    
    memset(g_jitter, 0, sizeof(g_jitter));
    
    while (get_time_ms() < g_t0_ms && g_running) usleep(1000);
    
    uint8_t wire_buf[2048];
    while (g_running && get_time_ms() < end_time_ms) {
        struct pollfd pfd = { g_sock_relay, POLLIN, 0 };
        int ready = poll(&pfd, 1, 5);
        if (ready > 0 && (pfd.revents & POLLIN)) {
            ssize_t n = recvfrom(g_sock_relay, wire_buf, sizeof(wire_buf), 0, nullptr, nullptr);
            if (n >= (ssize_t)WIRE_PACKET_SIZE) {
                WireHeader* hdr = (WireHeader*)wire_buf;
                uint32_t seq = ntohl(hdr->seq_num);
                uint16_t payload_len = ntohs(hdr->payload_len);
                uint16_t stored_checksum = ntohs(hdr->checksum);
                uint16_t computed = fletcher16(wire_buf + WIRE_HEADER_SIZE, FRAME_SIZE + FRAME_SIZE);
                if (computed == stored_checksum && payload_len == FRAME_SIZE) {
                    store_packet(seq, wire_buf + WIRE_HEADER_SIZE,
                                wire_buf + WIRE_HEADER_SIZE + FRAME_SIZE);
                }
            }
        }
        playout();
    }
    playout();
    close(g_sock_relay);
    close(g_sock_player);
    return 0;
}
