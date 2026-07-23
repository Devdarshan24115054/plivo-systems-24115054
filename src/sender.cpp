/*
 * sender.cpp - Plivo Systems Assignment
 * Roll No: 24115054
 * 
 * Strategy: Forward Error Correction (FEC)
 * Each packet carries the current frame + the previous frame.
 * If packet N is lost, packet N+1's FEC contains frame N, so we recover
 * without any retransmission (saves bandwidth, reduces delay).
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

static uint64_t g_t0_ms = 0;
static uint32_t g_duration_s = 30;
static uint32_t g_delay_ms = 40;
static int g_sock_source = -1;
static int g_sock_relay = -1;
static volatile sig_atomic_t g_running = 1;
static uint8_t g_prev_frame[FRAME_SIZE];
static int g_have_prev = 0;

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

static void send_packet(uint32_t seq, const uint8_t* frame_data) {
    uint8_t packet[WIRE_PACKET_SIZE];
    WireHeader* hdr = (WireHeader*)packet;
    hdr->seq_num = htonl(seq);
    hdr->payload_len = htons(FRAME_SIZE);
    memcpy(packet + WIRE_HEADER_SIZE, frame_data, FRAME_SIZE);
    if (g_have_prev) {
        memcpy(packet + WIRE_HEADER_SIZE + FRAME_SIZE, g_prev_frame, FRAME_SIZE);
    } else {
        memset(packet + WIRE_HEADER_SIZE + FRAME_SIZE, 0, FRAME_SIZE);
    }
    hdr->checksum = htons(fletcher16(packet + WIRE_HEADER_SIZE, FRAME_SIZE + FRAME_SIZE));
    
    struct sockaddr_in relay_addr;
    memset(&relay_addr, 0, sizeof(relay_addr));
    relay_addr.sin_family = AF_INET;
    relay_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    relay_addr.sin_port = htons(47001);
    sendto(g_sock_relay, packet, WIRE_PACKET_SIZE, 0,
           (struct sockaddr*)&relay_addr, sizeof(relay_addr));
    
    memcpy(g_prev_frame, frame_data, FRAME_SIZE);
    g_have_prev = 1;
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
    
    uint64_t end_time_ms = g_t0_ms + g_duration_s * 1000;
    
    g_sock_source = create_socket();
    bind_socket(g_sock_source, 47010);
    g_sock_relay = create_socket();
    
    int flags = fcntl(g_sock_source, F_GETFL, 0);
    fcntl(g_sock_source, F_SETFL, flags | O_NONBLOCK);
    
    while (get_time_ms() < g_t0_ms && g_running) usleep(1000);
    
    uint8_t harness_buf[HARNESS_PACKET_SIZE];
    while (g_running && get_time_ms() < end_time_ms + 500) {
        struct pollfd pfd = { g_sock_source, POLLIN, 0 };
        int ready = poll(&pfd, 1, 10);
        if (ready > 0 && (pfd.revents & POLLIN)) {
            ssize_t n = recvfrom(g_sock_source, harness_buf, sizeof(harness_buf), 0, nullptr, nullptr);
            if (n == (ssize_t)HARNESS_PACKET_SIZE) {
                uint32_t seq = ((uint32_t)harness_buf[0] << 24) |
                               ((uint32_t)harness_buf[1] << 16) |
                               ((uint32_t)harness_buf[2] << 8) | harness_buf[3];
                send_packet(seq, harness_buf + HARNESS_HEADER_SIZE);
            }
        }
    }
    close(g_sock_source);
    close(g_sock_relay);
    return 0;
}
