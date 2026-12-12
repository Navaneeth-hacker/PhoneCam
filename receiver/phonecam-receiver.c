#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t g_quit = 0;

static void on_sig(int sig) {
    (void)sig;
    g_quit = 1;
}

static int read_exact(int fd, void *buf, size_t n) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < n && !g_quit) {
        ssize_t r = read(fd, p + got, n - got);
        if (r == 0) return -1;
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        got += (size_t)r;
    }
    return got == n ? 0 : -1;
}

static int write_exact(int fd, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < n && !g_quit) {
        ssize_t w = write(fd, p + sent, n - sent);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        sent += (size_t)w;
    }
    return sent == n ? 0 : -1;
}

static int find_v4l2_device(char *out_path, size_t cap) {
    char fallback[300] = "";
    int saw_obs = 0;
    DIR *d = opendir("/sys/devices/virtual/video4linux");
    if (!d) return -1;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "video", 5) != 0) continue;
        char name_path[300];
        snprintf(name_path, sizeof(name_path), "/sys/devices/virtual/video4linux/%s/name", ent->d_name);
        FILE *f = fopen(name_path, "r");
        char card[128] = "";
        if (f) {
            if (fgets(card, sizeof(card), f)) {
                card[strcspn(card, "\r\n")] = 0;
            }
            fclose(f);
        }
        char dev[300];
        snprintf(dev, sizeof(dev), "/dev/%s", ent->d_name);
        if (strstr(card, "PhoneCam") != NULL) {
            snprintf(out_path, cap, "%s", dev);
            closedir(d);
            return 0;
        }
        if (strstr(card, "OBS") != NULL) {
            saw_obs = 1;
            continue;
        }
        if (fallback[0] == '\0') {
            snprintf(fallback, sizeof(fallback), "%s", dev);
        }
    }
    closedir(d);
    if (fallback[0] != '\0') {
        snprintf(out_path, cap, "%s", fallback);
        return 0;
    }
    if (saw_obs) {
        fprintf(stderr,
                "Only 'OBS Virtual Camera' was found; refusing to overwrite OBS's device.\n"
                "Create a dedicated PhoneCam device side-by-side with:\n"
                "  sudo v4l2loopback-ctl add -n \"PhoneCam\" -x 1\n"
                "or run ./setup.sh (or pass --device /dev/videoX explicitly).\n");
    }
    return -1;
}

static int open_v4l2(const char *dev_path, int *width, int *height) {
    int fd = open(dev_path, O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "Failed to open %s: %s\n", dev_path, strerror(errno));
        return -1;
    }
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    fmt.fmt.pix.width = (uint32_t)(*width);
    fmt.fmt.pix.height = (uint32_t)(*height);
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUV420;
    fmt.fmt.pix.field = V4L2_FIELD_NONE;
    fmt.fmt.pix.bytesperline = (uint32_t)(*width);
    fmt.fmt.pix.sizeimage = (uint32_t)((*width) * (*height) * 3 / 2);
    if (ioctl(fd, VIDIOC_S_FMT, &fmt) < 0) {
        fprintf(stderr, "VIDIOC_S_FMT failed on %s: %s\n", dev_path, strerror(errno));
        close(fd);
        return -1;
    }
    if (fmt.fmt.pix.width > 0 && fmt.fmt.pix.height > 0 &&
        ((int)fmt.fmt.pix.width != *width || (int)fmt.fmt.pix.height != *height)) {
        fprintf(stderr,
                "Note: %s kept active capture format %ux%u (close/reopen reader to switch to %dx%d)\n",
                dev_path, fmt.fmt.pix.width, fmt.fmt.pix.height, *width, *height);
        *width = (int)fmt.fmt.pix.width;
        *height = (int)fmt.fmt.pix.height;
    }
    return fd;
}

typedef struct {
    int out_fd;
    int v4l2_fd;
    size_t frame_bytes;
} reader_ctx_t;

static void *ffmpeg_reader_thread(void *arg) {
    reader_ctx_t *ctx = (reader_ctx_t *)arg;
    int out_fd = ctx->out_fd;
    int v4l2_fd = ctx->v4l2_fd;
    size_t frame_bytes = ctx->frame_bytes;
    free(ctx);
    uint8_t *frame = malloc(frame_bytes);
    if (!frame) return NULL;
    while (!g_quit) {
        if (read_exact(out_fd, frame, frame_bytes) < 0) break;
        ssize_t w = write(v4l2_fd, frame, frame_bytes);
        if (w < 0 && errno != EAGAIN) break;
    }
    free(frame);
    return NULL;
}

typedef struct {
    pid_t pid;
    int in_fd;
    int out_fd;
    pthread_t thread;
    int active;
    int in_w;
    int in_h;
    int rot;
    int mirror;
    int is_h264;
    int need_idr;
    int sent_sps;
} decoder_t;

static void h264_inspect(const uint8_t *buf, size_t len, int *has_sps_pps, int *has_idr) {
    *has_sps_pps = 0;
    *has_idr = 0;
    for (size_t i = 0; i + 3 < len; i++) {
        if (buf[i] == 0 && buf[i + 1] == 0) {
            size_t hdr_idx = 0;
            if (buf[i + 2] == 1) {
                hdr_idx = i + 3;
            } else if (i + 4 < len && buf[i + 2] == 0 && buf[i + 3] == 1) {
                hdr_idx = i + 4;
            }
            if (hdr_idx > 0 && hdr_idx < len) {
                uint8_t nal = buf[hdr_idx] & 0x1F;
                if (nal == 7 || nal == 8) *has_sps_pps = 1;
                else if (nal == 5) *has_idr = 1;
                i = hdr_idx;
            }
        }
    }
}

static void stop_decoder(decoder_t *dec) {
    if (!dec->active) return;
    close(dec->in_fd);
    pthread_join(dec->thread, NULL);
    close(dec->out_fd);
    int status = 0;
    waitpid(dec->pid, &status, 0);
    dec->active = 0;
}

static int start_decoder(decoder_t *dec, int v4l2_fd, int out_w, int out_h,
                         int in_w, int in_h, int rot, int mirror, int is_h264) {
    stop_decoder(dec);

    char vf[512] = "";
    if (rot == 90) strcat(vf, "transpose=1,");
    else if (rot == 180) strcat(vf, "hflip,vflip,");
    else if (rot == 270) strcat(vf, "transpose=2,");
    if (mirror) strcat(vf, "hflip,");

    int eff_w = (rot == 90 || rot == 270) ? in_h : in_w;
    int eff_h = (rot == 90 || rot == 270) ? in_w : in_h;
    int need_vf = (rot != 0 || mirror != 0 || eff_w != out_w || eff_h != out_h);
    if (eff_w != out_w || eff_h != out_h) {
        char tail[256];
        snprintf(tail, sizeof(tail),
                 "scale=w=%d:h=%d:force_original_aspect_ratio=decrease:flags=fast_bilinear,"
                 "pad=%d:%d:(ow-iw)/2:(oh-ih)/2:black,format=yuv420p",
                 out_w, out_h, out_w, out_h);
        strcat(vf, tail);
    } else if (need_vf) {
        strcat(vf, "format=yuv420p");
    }

    int pipe_in[2];
    int pipe_out[2];
    if (pipe(pipe_in) < 0 || pipe(pipe_out) < 0) return -1;
#ifdef F_SETPIPE_SZ
    fcntl(pipe_out[1], F_SETPIPE_SZ, 1024 * 1024);
#endif

    pid_t pid = fork();
    if (pid < 0) {
        close(pipe_in[0]); close(pipe_in[1]);
        close(pipe_out[0]); close(pipe_out[1]);
        return -1;
    }
    if (pid == 0) {
        dup2(pipe_in[0], STDIN_FILENO);
        dup2(pipe_out[1], STDOUT_FILENO);
        close(pipe_in[0]); close(pipe_in[1]);
        close(pipe_out[0]); close(pipe_out[1]);
        if (is_h264) {
            if (need_vf) {
                execlp("ffmpeg", "ffmpeg",
                       "-hide_banner", "-loglevel", "error",
                       "-flags", "low_delay",
                       "-threads", "4",
                       "-probesize", "65536", "-analyzeduration", "0",
                       "-f", "h264", "-i", "pipe:0",
                       "-vf", vf,
                       "-f", "rawvideo", "-pix_fmt", "yuv420p", "pipe:1",
                       (char *)NULL);
            } else {
                execlp("ffmpeg", "ffmpeg",
                       "-hide_banner", "-loglevel", "error",
                       "-flags", "low_delay",
                       "-threads", "4",
                       "-probesize", "65536", "-analyzeduration", "0",
                       "-f", "h264", "-i", "pipe:0",
                       "-f", "rawvideo", "-pix_fmt", "yuv420p", "pipe:1",
                       (char *)NULL);
            }
        } else {
            execlp("ffmpeg", "ffmpeg",
                   "-hide_banner", "-loglevel", "error",
                   "-fflags", "nobuffer", "-flags", "low_delay",
                   "-f", "image2pipe", "-vcodec", "mjpeg", "-i", "pipe:0",
                   "-vf", need_vf ? vf : "format=yuv420p",
                   "-f", "rawvideo", "-pix_fmt", "yuv420p", "pipe:1",
                   (char *)NULL);
        }
        _exit(127);
    }

    close(pipe_in[0]);
    close(pipe_out[1]);

    reader_ctx_t *rctx = malloc(sizeof(reader_ctx_t));
    rctx->out_fd = pipe_out[0];
    rctx->v4l2_fd = v4l2_fd;
    rctx->frame_bytes = (size_t)out_w * (size_t)out_h * 3 / 2;

    dec->pid = pid;
    dec->in_fd = pipe_in[1];
    dec->out_fd = pipe_out[0];
    dec->in_w = in_w;
    dec->in_h = in_h;
    dec->rot = rot;
    dec->mirror = mirror;
    dec->is_h264 = is_h264;
    dec->need_idr = is_h264 ? 1 : 0;
    dec->sent_sps = 0;
    dec->active = 1;

    if (pthread_create(&dec->thread, NULL, ffmpeg_reader_thread, rctx) != 0) {
        free(rctx);
        stop_decoder(dec);
        return -1;
    }
    return 0;
}

static int connect_tcp(const char *host, int port) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) return -1;

    int sock = -1;
    for (struct addrinfo *it = res; it != NULL; it = it->ai_next) {
        sock = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (sock < 0) continue;
        if (connect(sock, it->ai_addr, it->ai_addrlen) == 0) break;
        close(sock);
        sock = -1;
    }
    freeaddrinfo(res);
    if (sock >= 0) {
        int one = 1;
        setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
    return sock;
}

static void request_sync_frame(const char *host, int port) {
    int s = connect_tcp(host, port);
    if (s < 0) return;
    const char *req = "GET /cmd?sync=1 HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    (void)write_exact(s, req, strlen(req));
    close(s);
}

static int skip_http_headers(int sock) {
    char buf[4096];
    size_t len = 0;
    while (len + 1 < sizeof(buf) && !g_quit) {
        ssize_t r = read(sock, buf + len, 1);
        if (r <= 0) return -1;
        len++;
        if (len >= 4 && memcmp(buf + len - 4, "\r\n\r\n", 4) == 0) {
            buf[len] = '\0';
            if (strncmp(buf, "HTTP/1.1 200", 12) != 0 && strncmp(buf, "HTTP/1.0 200", 12) != 0) {
                return -1;
            }
            return 0;
        }
    }
    return -1;
}

static void parse_target(const char *arg, char *host_out, size_t host_cap, int *port_out) {
    const char *p = arg;
    if (strncmp(p, "http://", 7) == 0) p += 7;
    else if (strncmp(p, "https://", 8) == 0) p += 8;

    const char *slash = strchr(p, '/');
    size_t len = slash ? (size_t)(slash - p) : strlen(p);
    if (len == 0 || len >= host_cap) return;

    char tmp[256];
    if (len >= sizeof(tmp)) len = sizeof(tmp) - 1;
    memcpy(tmp, p, len);
    tmp[len] = '\0';

    if (tmp[0] == '[') {
        char *rb = strchr(tmp, ']');
        if (rb) {
            *rb = '\0';
            snprintf(host_out, host_cap, "%s", tmp + 1);
            if (rb[1] == ':' && rb[2] != '\0') *port_out = atoi(rb + 2);
            return;
        }
    }

    char *colon = strrchr(tmp, ':');
    if (colon && strchr(tmp, ':') == colon && colon[1] != '\0') {
        *colon = '\0';
        *port_out = atoi(colon + 1);
    }
    snprintf(host_out, host_cap, "%s", tmp);
}

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [<host[:port]> | <http://host:port/>] [--ip <host[:port]>] [--port <port>] [--device </dev/videoX>] [--width W] [--height H]\n"
            "  Default: --ip 127.0.0.1 --port 47470 (auto-detects PhoneCam v4l2loopback device & stream resolution)\n",
            prog);
}

int main(int argc, char **argv) {
    char host[256] = "127.0.0.1";
    int port = 47470;
    const char *env_ip = getenv("PHONECAM_IP");
    const char *env_port = getenv("PHONECAM_PORT");
    if (env_ip && env_ip[0] != '\0') parse_target(env_ip, host, sizeof(host), &port);
    if (env_port && env_port[0] != '\0') port = atoi(env_port);
    char dev_path[300] = "";
    int out_w = 0;
    int out_h = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--ip") == 0 && i + 1 < argc) parse_target(argv[++i], host, sizeof(host), &port);
        else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--device") == 0 && i + 1 < argc) snprintf(dev_path, sizeof(dev_path), "%s", argv[++i]);
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) out_w = atoi(argv[++i]);
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) out_h = atoi(argv[++i]);
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        } else if (argv[i][0] != '-') {
            parse_target(argv[i], host, sizeof(host), &port);
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    if (dev_path[0] == '\0') {
        if (find_v4l2_device(dev_path, sizeof(dev_path)) < 0) {
            fprintf(stderr, "No v4l2loopback device found. Load v4l2loopback or pass --device /dev/videoX.\n");
            return 1;
        }
    }

    int v4l2_fd = -1;
    if (out_w > 0 && out_h > 0) {
        v4l2_fd = open_v4l2(dev_path, &out_w, &out_h);
        if (v4l2_fd < 0) return 1;
        printf("PhoneCam receiver writing %dx%d YUV420 -> %s\n", out_w, out_h, dev_path);
    } else {
        printf("PhoneCam receiver auto-matching stream resolution -> %s\n", dev_path);
    }
    printf("Connecting to %s:%d (Ctrl+C to stop)...\n", host, port);
    fflush(stdout);

    decoder_t dec;
    memset(&dec, 0, sizeof(dec));
    uint8_t *payload = NULL;
    size_t payload_cap = 0;
    uint8_t *sps_pps = NULL;
    size_t sps_pps_len = 0;
    size_t sps_pps_cap = 0;

    while (!g_quit) {
        int sock = connect_tcp(host, port);
        if (sock < 0) {
            sleep(1);
            continue;
        }
        const char *req = "GET /stream HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
        if (write_exact(sock, req, strlen(req)) < 0 || skip_http_headers(sock) < 0) {
            close(sock);
            sleep(1);
            continue;
        }
        printf("Connected to PhoneCam at %s:%d\n", host, port);
        fflush(stdout);
        sps_pps_len = 0;

        while (!g_quit) {
            uint8_t hdr[16];
            if (read_exact(sock, hdr, 16) < 0) break;
            if (memcmp(hdr, "PCAM", 4) != 0) break;

            uint32_t len = ((uint32_t)hdr[4] << 24) | ((uint32_t)hdr[5] << 16) |
                           ((uint32_t)hdr[6] << 8) | (uint32_t)hdr[7];
            uint16_t in_w = (uint16_t)(((uint16_t)hdr[8] << 8) | hdr[9]);
            uint16_t in_h = (uint16_t)(((uint16_t)hdr[10] << 8) | hdr[11]);
            uint16_t rot = (uint16_t)(((uint16_t)hdr[12] << 8) | hdr[13]);
            int mirror = (hdr[14] & 1) ? 1 : 0;
            int is_h264 = (hdr[14] & 2) ? 1 : 0;

            if (len == 0 || len > 16 * 1024 * 1024) break;
            if (len > payload_cap) {
                uint8_t *nb = realloc(payload, len);
                if (!nb) break;
                payload = nb;
                payload_cap = len;
            }
            if (read_exact(sock, payload, len) < 0) break;

            int has_sps_pps = 0;
            int has_idr = 0;
            if (is_h264) {
                h264_inspect(payload, len, &has_sps_pps, &has_idr);
                if (has_sps_pps && len <= 4096) {
                    if (len > sps_pps_cap) {
                        uint8_t *nb = realloc(sps_pps, len);
                        if (nb) {
                            sps_pps = nb;
                            sps_pps_cap = len;
                        }
                    }
                    if (sps_pps && len <= sps_pps_cap) {
                        memcpy(sps_pps, payload, len);
                        sps_pps_len = len;
                    }
                }
            }

            if (v4l2_fd < 0) {
                int auto_w = (rot == 90 || rot == 270) ? in_h : in_w;
                int auto_h = (rot == 90 || rot == 270) ? in_w : in_h;
                // Ensure even dimensions for YUV420.
                out_w = auto_w & ~1;
                out_h = auto_h & ~1;
                v4l2_fd = open_v4l2(dev_path, &out_w, &out_h);
                if (v4l2_fd < 0) {
                    g_quit = 1;
                    break;
                }
            }

            if (!dec.active || dec.in_w != in_w || dec.in_h != in_h ||
                dec.rot != rot || dec.mirror != mirror || dec.is_h264 != is_h264) {
                int mid_stream_restart = dec.active;
                printf("Stream format: %s %dx%d rot=%d mirror=%d -> %dx%d\n",
                       is_h264 ? "H.264" : "MJPEG", in_w, in_h, rot, mirror, out_w, out_h);
                fflush(stdout);
                if (start_decoder(&dec, v4l2_fd, out_w, out_h, in_w, in_h, rot, mirror, is_h264) < 0) {
                    fprintf(stderr, "Failed to start ffmpeg decoder\n");
                    break;
                }
                if (is_h264 && mid_stream_restart && !has_idr) {
                    request_sync_frame(host, port);
                }
            }

            if (is_h264 && dec.need_idr) {
                if (!has_sps_pps && !has_idr) {
                    continue;
                }
                if (!has_sps_pps && !dec.sent_sps && sps_pps_len > 0) {
                    if (write_exact(dec.in_fd, sps_pps, sps_pps_len) < 0) {
                        stop_decoder(&dec);
                        continue;
                    }
                    dec.sent_sps = 1;
                }
                if (has_sps_pps) dec.sent_sps = 1;
                if (has_idr) dec.need_idr = 0;
            }

            if (write_exact(dec.in_fd, payload, len) < 0) {
                stop_decoder(&dec);
            }
        }
        close(sock);
        if (!g_quit) {
            printf("Stream disconnected, waiting to reconnect...\n");
            fflush(stdout);
            sleep(1);
        }
    }

    stop_decoder(&dec);
    free(sps_pps);
    free(payload);
    if (v4l2_fd >= 0) close(v4l2_fd);
    printf("PhoneCam receiver stopped.\n");
    return 0;
}
