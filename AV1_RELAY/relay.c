#define _GNU_SOURCE

#include "proto.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct relay_config {
    const char *bind_ip;
    uint16_t bind_port;
    const char *dst_ip;
    uint16_t dst_port;
    int drop_spatial_above;
    int drop_temporal_above;
    bool drop_expired;
    bool rewrite_priority;
    uint64_t drop_spatial_start_ms;
    uint64_t drop_spatial_end_ms;
    uint64_t drop_every;
    uint64_t drop_start_ms;
    uint64_t drop_end_ms;
};

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int signo)
{
    (void)signo;
    g_stop = 1;
}

static inline uint16_t from_be16(uint16_t x)
{
    return (uint16_t)(((x & 0x00ffu) << 8) | ((x & 0xff00u) >> 8));
}

static inline uint32_t from_be32(uint32_t x)
{
    return ((x & 0x000000ffu) << 24) |
           ((x & 0x0000ff00u) << 8) |
           ((x & 0x00ff0000u) >> 8) |
           ((x & 0xff000000u) >> 24);
}

static inline uint64_t from_be64(uint64_t x)
{
    return ((uint64_t)from_be32((uint32_t)(x & 0xffffffffull)) << 32) |
           (uint64_t)from_be32((uint32_t)(x >> 32));
}

static uint64_t timespec_to_ns(const struct timespec *ts)
{
    return (uint64_t)ts->tv_sec * NS_PER_SEC + (uint64_t)ts->tv_nsec;
}

static uint64_t ns_to_us(uint64_t ns)
{
    return ns / 1000ull;
}

static uint64_t monotonic_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ns_to_us(timespec_to_ns(&ts));
}

static bool option_match(const char *arg, const char *name)
{
    if (!arg || !name) {
        return false;
    }
    if (strcmp(arg, name) == 0) {
        return true;
    }
    if (arg[0] == '-' && arg[1] != '-' && strcmp(arg + 1, name + 2) == 0) {
        return true;
    }
    return false;
}

static int parse_u64(const char *s, uint64_t *out)
{
    char *end = NULL;
    unsigned long long v = strtoull(s, &end, 10);
    if (!s || !s[0] || (end && *end != '\0')) {
        return -1;
    }
    *out = (uint64_t)v;
    return 0;
}

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --bind-ip IP              default: 0.0.0.0\n"
            "  --bind-port PORT          default: 5200\n"
            "  --dst-ip IP               required\n"
            "  --dst-port PORT           required\n"
            "  --drop-spatial-above SID  drop packets above SID, default: disabled\n"
            "  --drop-spatial-start-ms MS spatial drop window start, default: 0\n"
            "  --drop-spatial-end-ms MS   spatial drop window end, default: forever\n"
            "  --drop-temporal-above TID drop packets above TID, default: disabled\n"
            "  --drop-expired on|off     drop packets whose header deadline passed, default: off\n"
            "  --drop-every N            in active window, drop every Nth packet, default: disabled\n"
            "  --drop-start-ms MS        drop-every active window start, default: 0\n"
            "  --drop-end-ms MS          drop-every active window end, default: forever\n"
            "  --rewrite-priority on|off rewrite priority from layer ids, default: off\n",
            prog);
}

static int parse_args(int argc, char **argv, struct relay_config *cfg)
{
    cfg->bind_ip = DEFAULT_BIND_IP;
    cfg->bind_port = 5200u;
    cfg->dst_ip = NULL;
    cfg->dst_port = 0u;
    cfg->drop_spatial_above = -1;
    cfg->drop_temporal_above = -1;
    cfg->drop_expired = false;
    cfg->rewrite_priority = false;
    cfg->drop_spatial_start_ms = 0;
    cfg->drop_spatial_end_ms = 0;
    cfg->drop_every = 0;
    cfg->drop_start_ms = 0;
    cfg->drop_end_ms = 0;

    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        const char *val = (i + 1 < argc) ? argv[i + 1] : NULL;
        if (option_match(arg, "--help")) {
            print_usage(argv[0]);
            exit(0);
        } else if (option_match(arg, "--bind-ip")) {
            if (!val) return -1;
            cfg->bind_ip = val;
            i++;
        } else if (option_match(arg, "--bind-port")) {
            uint64_t p = 0;
            if (!val || parse_u64(val, &p) != 0 || p > 65535u) return -1;
            cfg->bind_port = (uint16_t)p;
            i++;
        } else if (option_match(arg, "--dst-ip")) {
            if (!val) return -1;
            cfg->dst_ip = val;
            i++;
        } else if (option_match(arg, "--dst-port")) {
            uint64_t p = 0;
            if (!val || parse_u64(val, &p) != 0 || p > 65535u) return -1;
            cfg->dst_port = (uint16_t)p;
            i++;
        } else if (option_match(arg, "--drop-spatial-above")) {
            uint64_t v = 0;
            if (!val || parse_u64(val, &v) != 0 || v > 255u) return -1;
            cfg->drop_spatial_above = (int)v;
            i++;
        } else if (option_match(arg, "--drop-spatial-start-ms")) {
            uint64_t v = 0;
            if (!val || parse_u64(val, &v) != 0) return -1;
            cfg->drop_spatial_start_ms = v;
            i++;
        } else if (option_match(arg, "--drop-spatial-end-ms")) {
            uint64_t v = 0;
            if (!val || parse_u64(val, &v) != 0) return -1;
            cfg->drop_spatial_end_ms = v;
            i++;
        } else if (option_match(arg, "--drop-temporal-above")) {
            uint64_t v = 0;
            if (!val || parse_u64(val, &v) != 0 || v > 255u) return -1;
            cfg->drop_temporal_above = (int)v;
            i++;
        } else if (option_match(arg, "--drop-expired")) {
            if (!val) return -1;
            if (strcmp(val, "on") == 0) {
                cfg->drop_expired = true;
            } else if (strcmp(val, "off") == 0) {
                cfg->drop_expired = false;
            } else {
                return -1;
            }
            i++;
        } else if (option_match(arg, "--drop-every")) {
            uint64_t v = 0;
            if (!val || parse_u64(val, &v) != 0 || v == 0) return -1;
            cfg->drop_every = v;
            i++;
        } else if (option_match(arg, "--drop-start-ms")) {
            uint64_t v = 0;
            if (!val || parse_u64(val, &v) != 0) return -1;
            cfg->drop_start_ms = v;
            i++;
        } else if (option_match(arg, "--drop-end-ms")) {
            uint64_t v = 0;
            if (!val || parse_u64(val, &v) != 0) return -1;
            cfg->drop_end_ms = v;
            i++;
        } else if (option_match(arg, "--rewrite-priority")) {
            if (!val) return -1;
            if (strcmp(val, "on") == 0) {
                cfg->rewrite_priority = true;
            } else if (strcmp(val, "off") == 0) {
                cfg->rewrite_priority = false;
            } else {
                return -1;
            }
            i++;
        } else {
            return -1;
        }
    }
    return cfg->dst_ip && cfg->dst_port ? 0 : -1;
}

static bool relay_should_drop(const struct relay_config *cfg,
                              const struct stream_payload_header *hdr,
                              uint64_t elapsed_ms,
                              uint64_t packet_index)
{
    if (cfg->drop_spatial_above >= 0 &&
        elapsed_ms >= cfg->drop_spatial_start_ms &&
        (cfg->drop_spatial_end_ms == 0u || elapsed_ms < cfg->drop_spatial_end_ms) &&
        hdr->spatial_id > (uint8_t)cfg->drop_spatial_above) {
        return true;
    }
    if (cfg->drop_temporal_above >= 0 && hdr->temporal_id > (uint8_t)cfg->drop_temporal_above) {
        return true;
    }
    if (cfg->drop_expired) {
        uint64_t deadline_us = from_be64(hdr->frame_deadline_us);
        if (deadline_us > 0u && deadline_us < monotonic_now_us()) {
            return true;
        }
    }
    if (cfg->drop_every > 0u &&
        elapsed_ms >= cfg->drop_start_ms &&
        (cfg->drop_end_ms == 0u || elapsed_ms < cfg->drop_end_ms) &&
        packet_index > 0u &&
        (packet_index % cfg->drop_every) == 0u) {
        return true;
    }
    return false;
}

int main(int argc, char **argv)
{
    struct relay_config cfg;
    if (parse_args(argc, argv, &cfg) != 0) {
        print_usage(argv[0]);
        return 1;
    }

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(cfg.bind_port);
    if (inet_pton(AF_INET, cfg.bind_ip, &bind_addr.sin_addr) != 1 ||
        bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) != 0) {
        perror("bind");
        close(fd);
        return 1;
    }

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(cfg.dst_port);
    if (inet_pton(AF_INET, cfg.dst_ip, &dst.sin_addr) != 1) {
        fprintf(stderr, "invalid dst ip: %s\n", cfg.dst_ip);
        close(fd);
        return 1;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    uint8_t buf[65536];
    uint64_t forwarded = 0;
    uint64_t dropped = 0;
    uint64_t packet_index = 0;
    struct sockaddr_in last_sender;
    socklen_t last_sender_len = sizeof(last_sender);
    bool have_last_sender = false;
    const uint64_t start_us = monotonic_now_us();
    fprintf(stderr,
            "relay listening on %s:%u -> %s:%u drop_sid>%d spatial_window=%" PRIu64 "-%" PRIu64 "ms drop_tid>%d drop_expired=%s drop_every=%" PRIu64 " window=%" PRIu64 "-%" PRIu64 "ms rewrite_priority=%s\n",
            cfg.bind_ip,
            cfg.bind_port,
            cfg.dst_ip,
            cfg.dst_port,
            cfg.drop_spatial_above,
            cfg.drop_spatial_start_ms,
            cfg.drop_spatial_end_ms,
            cfg.drop_temporal_above,
            cfg.drop_expired ? "on" : "off",
            cfg.drop_every,
            cfg.drop_start_ms,
            cfg.drop_end_ms,
            cfg.rewrite_priority ? "on" : "off");

    while (!g_stop) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN, .revents = 0};
        int prc = poll(&pfd, 1, 100);
        if (prc < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("poll");
            break;
        }
        if (prc == 0) {
            continue;
        }

        struct sockaddr_in src;
        socklen_t src_len = sizeof(src);
        memset(&src, 0, sizeof(src));
        ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&src, &src_len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("recvfrom");
            break;
        }

        if (src.sin_addr.s_addr == dst.sin_addr.s_addr && src.sin_port == dst.sin_port) {
            if (have_last_sender) {
                (void)sendto(fd,
                             buf,
                             (size_t)n,
                             0,
                             (const struct sockaddr *)&last_sender,
                             last_sender_len);
            }
            continue;
        }
        last_sender = src;
        last_sender_len = src_len;
        have_last_sender = true;

        struct rtp_prefix_info prefix;
        struct stream_payload_header hdr;
        size_t header_len = 0u;
        bool parsed = rtp_parse_prefix_info(buf, (size_t)n, &prefix) &&
                      stream_payload_header_read(buf, (size_t)n, prefix.prefix_len, &hdr, &header_len) &&
                      from_be32(hdr.magic) == STREAM_MAGIC;
        packet_index++;
        uint64_t now_us = monotonic_now_us();
        uint64_t elapsed_ms = now_us >= start_us ? (now_us - start_us) / 1000ull : 0ull;
        if (parsed && relay_should_drop(&cfg, &hdr, elapsed_ms, packet_index)) {
            dropped++;
            continue;
        }
        if (parsed && cfg.rewrite_priority && header_len >= sizeof(struct stream_payload_header)) {
            uint8_t priority = (uint8_t)(255u - hdr.spatial_id * 64u - hdr.temporal_id * 32u);
            buf[prefix.prefix_len + offsetof(struct stream_payload_header, priority)] = priority;
        }

        ssize_t sent = sendto(fd, buf, (size_t)n, 0, (const struct sockaddr *)&dst, sizeof(dst));
        if (sent == n) {
            forwarded++;
        }
        if (((forwarded + dropped) % 1000u) == 0u) {
            fprintf(stderr, "relay stats: forwarded=%" PRIu64 " dropped=%" PRIu64 "\n", forwarded, dropped);
        }
    }

    fprintf(stderr, "relay summary: forwarded=%" PRIu64 " dropped=%" PRIu64 "\n", forwarded, dropped);
    close(fd);
    return 0;
}
