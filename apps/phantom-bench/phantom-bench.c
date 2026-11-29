#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    char host[128];
    char port[16];
    char path[256];
    char method[16];
    char body[1024];
    int total_reqs;
    int concurrency;
} BenchCfg;

typedef struct {
    const BenchCfg *cfg;
    int reqs;
    long ok_2xx;
    long other_http;
    long errors;
    double *lats_ms;
    int lat_count;
} WorkerState;

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static int parse_url(const char *url, char *host, size_t host_sz,
                     char *port, size_t port_sz, char *path, size_t path_sz) {
    const char *p = url;
    if (strncmp(p, "http://", 7) == 0) p += 7;
    else if (strncmp(p, "https://", 8) == 0) return -1;

    const char *slash = strchr(p, '/');
    size_t hp_len = slash ? (size_t)(slash - p) : strlen(p);
    if (hp_len == 0 || hp_len >= host_sz + port_sz) return -1;

    char hp[128];
    if (hp_len >= sizeof(hp)) return -1;
    memcpy(hp, p, hp_len);
    hp[hp_len] = '\0';

    char *colon = strchr(hp, ':');
    if (colon) {
        *colon = '\0';
        if (strlen(hp) >= host_sz || strlen(colon + 1) >= port_sz) return -1;
        memcpy(host, hp, strlen(hp) + 1);
        memcpy(port, colon + 1, strlen(colon + 1) + 1);
    } else {
        if (strlen(hp) >= host_sz || strlen("80") >= port_sz) return -1;
        memcpy(host, hp, strlen(hp) + 1);
        memcpy(port, "80", 3);
    }
    snprintf(path, path_sz, "%s", slash ? slash : "/");
    return 0;
}

static int connect_target(const char *host, const char *port) {
    struct addrinfo hints, *res = NULL, *rp;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return -1;

    int fd = -1;
    for (rp = res; rp; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv = { 5, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

static int read_http_response(int fd) {
    char buf[4096];
    int used = 0;
    int hdr_end = -1;
    long content_len = -1;
    int status = 0;

    while (used < (int)sizeof(buf) - 1) {
        ssize_t n = recv(fd, buf + used, sizeof(buf) - 1 - (size_t)used, 0);
        if (n <= 0) return -1;
        used += (int)n;
        buf[used] = '\0';
        char *sep = strstr(buf, "\r\n\r\n");
        if (sep) {
            hdr_end = (int)(sep - buf) + 4;
            break;
        }
    }
    if (hdr_end < 0) return -1;

    char *sp = strchr(buf, ' ');
    if (sp) status = atoi(sp + 1);

    char *cl = strcasestr(buf, "Content-Length:");
    if (cl && (cl - buf) < hdr_end) {
        content_len = atol(cl + 15);
    }

    int body_have = used - hdr_end;
    if (content_len > 0) {
        while (body_have < content_len) {
            char drain[4096];
            long rem = content_len - body_have;
            size_t want = rem > (long)sizeof(drain) ? sizeof(drain) : (size_t)rem;
            ssize_t n = recv(fd, drain, want, 0);
            if (n <= 0) return -1;
            body_have += (int)n;
        }
    } else if (content_len < 0) {
        if (strcasestr(buf, "Transfer-Encoding: chunked")) {
            while (!strstr(buf + hdr_end, "0\r\n\r\n")) {
                ssize_t n = recv(fd, buf + hdr_end, sizeof(buf) - 1 - (size_t)hdr_end, 0);
                if (n <= 0) break;
                buf[hdr_end + n] = '\0';
            }
        }
    }
    return status;
}

static void *worker_fn(void *arg) {
    WorkerState *ws = (WorkerState *)arg;
    const BenchCfg *c = ws->cfg;
    char req[2048];
    int req_len;
    if (c->body[0]) {
        req_len = snprintf(req, sizeof(req),
                           "%s %s HTTP/1.1\r\nHost: %s:%s\r\nConnection: keep-alive\r\n"
                           "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s",
                           c->method, c->path, c->host, c->port, strlen(c->body), c->body);
    } else {
        req_len = snprintf(req, sizeof(req),
                           "%s %s HTTP/1.1\r\nHost: %s:%s\r\nConnection: keep-alive\r\n\r\n",
                           c->method, c->path, c->host, c->port);
    }

    int fd = connect_target(c->host, c->port);
    for (int i = 0; i < ws->reqs; i++) {
        if (fd < 0) fd = connect_target(c->host, c->port);
        if (fd < 0) {
            ws->errors++;
            continue;
        }
        double t0 = now_sec();
        ssize_t sent = send(fd, req, (size_t)req_len, MSG_NOSIGNAL);
        int st = (sent == req_len) ? read_http_response(fd) : -1;
        if (st < 0) {
            close(fd);
            fd = connect_target(c->host, c->port);
            if (fd >= 0) {
                t0 = now_sec();
                sent = send(fd, req, (size_t)req_len, MSG_NOSIGNAL);
                st = (sent == req_len) ? read_http_response(fd) : -1;
            }
        }
        double dt_ms = (now_sec() - t0) * 1000.0;
        if (st < 0) {
            ws->errors++;
            if (fd >= 0) { close(fd); fd = -1; }
        } else {
            if (st >= 200 && st < 300) ws->ok_2xx++;
            else ws->other_http++;
            ws->lats_ms[ws->lat_count++] = dt_ms;
        }
    }
    if (fd >= 0) close(fd);
    return NULL;
}

static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

static void print_usage(const char *prog) {
    printf("Usage: %s [-c concurrency] [-n requests] [-m METHOD] [-d json_body] <http://host:port/path>\n", prog);
}

int main(int argc, char *argv[]) {
    BenchCfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.method, sizeof(cfg.method), "%s", "GET");
    cfg.total_reqs = 2000;
    cfg.concurrency = 20;

    int opt;
    while ((opt = getopt(argc, argv, "c:n:m:d:h")) != -1) {
        switch (opt) {
            case 'c': cfg.concurrency = atoi(optarg); break;
            case 'n': cfg.total_reqs = atoi(optarg); break;
            case 'm': snprintf(cfg.method, sizeof(cfg.method), "%s", optarg); break;
            case 'd': snprintf(cfg.body, sizeof(cfg.body), "%s", optarg); break;
            default: print_usage(argv[0]); return (opt == 'h') ? 0 : 1;
        }
    }
    if (optind >= argc) {
        print_usage(argv[0]);
        return 1;
    }
    if (cfg.concurrency < 1) cfg.concurrency = 1;
    if (cfg.concurrency > 512) cfg.concurrency = 512;
    if (cfg.total_reqs < cfg.concurrency) cfg.total_reqs = cfg.concurrency;

    if (parse_url(argv[optind], cfg.host, sizeof(cfg.host),
                  cfg.port, sizeof(cfg.port), cfg.path, sizeof(cfg.path)) != 0) {
        fprintf(stderr, "Invalid HTTP URL: %s\n", argv[optind]);
        return 1;
    }

    WorkerState *ws = calloc((size_t)cfg.concurrency, sizeof(WorkerState));
    pthread_t *tids = calloc((size_t)cfg.concurrency, sizeof(pthread_t));
    if (!ws || !tids) {
        free(ws);
        free(tids);
        return 1;
    }

    int base = cfg.total_reqs / cfg.concurrency;
    int rem = cfg.total_reqs % cfg.concurrency;
    for (int i = 0; i < cfg.concurrency; i++) {
        ws[i].cfg = &cfg;
        ws[i].reqs = base + (i < rem ? 1 : 0);
        ws[i].lats_ms = calloc((size_t)ws[i].reqs + 1, sizeof(double));
    }

    double t_start = now_sec();
    for (int i = 0; i < cfg.concurrency; i++) {
        pthread_create(&tids[i], NULL, worker_fn, &ws[i]);
    }
    for (int i = 0; i < cfg.concurrency; i++) {
        pthread_join(tids[i], NULL);
    }
    double elapsed = now_sec() - t_start;
    if (elapsed < 1e-6) elapsed = 1e-6;

    long total_ok = 0, total_other = 0, total_err = 0;
    int total_lats = 0;
    for (int i = 0; i < cfg.concurrency; i++) {
        total_ok += ws[i].ok_2xx;
        total_other += ws[i].other_http;
        total_err += ws[i].errors;
        total_lats += ws[i].lat_count;
    }

    double *all_lats = calloc((size_t)total_lats + 1, sizeof(double));
    int pos = 0;
    double sum_lat = 0.0;
    for (int i = 0; i < cfg.concurrency; i++) {
        for (int j = 0; j < ws[i].lat_count; j++) {
            all_lats[pos++] = ws[i].lats_ms[j];
            sum_lat += ws[i].lats_ms[j];
        }
        free(ws[i].lats_ms);
    }

    qsort(all_lats, (size_t)total_lats, sizeof(double), cmp_double);
    double avg_lat = total_lats > 0 ? sum_lat / total_lats : 0.0;
    double p50 = total_lats > 0 ? all_lats[(int)(0.50 * (total_lats - 1))] : 0.0;
    double p95 = total_lats > 0 ? all_lats[(int)(0.95 * (total_lats - 1))] : 0.0;
    double p99 = total_lats > 0 ? all_lats[(int)(0.99 * (total_lats - 1))] : 0.0;
    double max_lat = total_lats > 0 ? all_lats[total_lats - 1] : 0.0;
    double rps = (double)(total_ok + total_other) / elapsed;

    printf("=== PhantomOS HTTP Benchmark ===\n");
    printf("Target      : %s http://%s:%s%s\n", cfg.method, cfg.host, cfg.port, cfg.path);
    printf("Concurrency : %d threads | Requests: %d\n", cfg.concurrency, cfg.total_reqs);
    printf("Elapsed     : %.3f s\n", elapsed);
    printf("2xx OK      : %ld | Other: %ld | Errors: %ld\n", total_ok, total_other, total_err);
    printf("Throughput  : %.1f req/s\n", rps);
    printf("Latency (ms): avg=%.2f  p50=%.2f  p95=%.2f  p99=%.2f  max=%.2f\n",
           avg_lat, p50, p95, p99, max_lat);

    free(all_lats);
    free(ws);
    free(tids);
    return total_err > 0 && total_ok == 0 ? 1 : 0;
}
