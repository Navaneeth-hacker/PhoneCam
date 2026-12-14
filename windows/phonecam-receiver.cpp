#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "phonecam_shm.h"

static volatile LONG g_quit = 0;

static BOOL WINAPI on_console_ctrl(DWORD ctrl_type) {
    switch (ctrl_type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
        case CTRL_LOGOFF_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            InterlockedExchange(&g_quit, 1);
            return TRUE;
        default:
            return FALSE;
    }
}

static int sock_read_exact(SOCKET sock, void *buf, size_t n) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < n && !InterlockedCompareExchange(&g_quit, 0, 0)) {
        int chunk = (int)((n - got) > 65536u ? 65536u : (n - got));
        int r = recv(sock, (char *)(p + got), chunk, 0);
        if (r == 0) return -1;
        if (r < 0) {
            int err = WSAGetLastError();
            if (err == WSAEINTR || err == WSAETIMEDOUT) continue;
            return -1;
        }
        got += (size_t)r;
    }
    return got == n ? 0 : -1;
}

static int sock_write_exact(SOCKET sock, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < n && !InterlockedCompareExchange(&g_quit, 0, 0)) {
        int chunk = (int)((n - sent) > 65536u ? 65536u : (n - sent));
        int w = send(sock, (const char *)(p + sent), chunk, 0);
        if (w <= 0) {
            int err = WSAGetLastError();
            if (err == WSAEINTR) continue;
            return -1;
        }
        sent += (size_t)w;
    }
    return sent == n ? 0 : -1;
}

static int pipe_read_exact(HANDLE h, void *buf, size_t n) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < n && !InterlockedCompareExchange(&g_quit, 0, 0)) {
        DWORD to_read = (DWORD)((n - got) > 1048576u ? 1048576u : (n - got));
        DWORD r = 0;
        if (!ReadFile(h, p + got, to_read, &r, NULL) || r == 0) {
            return -1;
        }
        got += (size_t)r;
    }
    return got == n ? 0 : -1;
}

static int pipe_write_exact(HANDLE h, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < n && !InterlockedCompareExchange(&g_quit, 0, 0)) {
        DWORD to_write = (DWORD)((n - sent) > 1048576u ? 1048576u : (n - sent));
        DWORD w = 0;
        if (!WriteFile(h, p + sent, to_write, &w, NULL) || w == 0) {
            return -1;
        }
        sent += (size_t)w;
    }
    return sent == n ? 0 : -1;
}

typedef struct {
    HANDLE pipe_out_r;
    PhoneCamShmHeader *shm;
    HANDLE shm_event;
    int out_w;
    int out_h;
    size_t frame_bytes;
} reader_ctx_t;

static DWORD WINAPI ffmpeg_reader_thread(LPVOID arg) {
    reader_ctx_t *ctx = (reader_ctx_t *)arg;
    HANDLE pipe_out_r = ctx->pipe_out_r;
    PhoneCamShmHeader *shm = ctx->shm;
    HANDLE shm_event = ctx->shm_event;
    int out_w = ctx->out_w;
    int out_h = ctx->out_h;
    size_t frame_bytes = ctx->frame_bytes;
    free(ctx);

    uint8_t *frame = (uint8_t *)malloc(frame_bytes);
    if (!frame) return 0;

    while (!InterlockedCompareExchange(&g_quit, 0, 0)) {
        if (pipe_read_exact(pipe_out_r, frame, frame_bytes) < 0) break;

        if (shm && frame_bytes <= shm->slot_bytes) {
            uint32_t next_slot = (shm->active_slot == 0) ? 1u : 0u;
            uint8_t *dst = phonecam_shm_slot(shm, next_slot);

            InterlockedIncrement(&shm->slot_gen[next_slot]);
            phonecam_memory_barrier();

            memcpy(dst, frame, frame_bytes);
            shm->width = (uint32_t)out_w;
            shm->height = (uint32_t)out_h;
            shm->frame_id++;
            LARGE_INTEGER qpc;
            QueryPerformanceCounter(&qpc);
            shm->timestamp_qpc = (uint64_t)qpc.QuadPart;

            phonecam_memory_barrier();
            InterlockedExchange(&shm->active_slot, (LONG)next_slot);
            phonecam_memory_barrier();
            InterlockedIncrement(&shm->slot_gen[next_slot]);

            if (shm_event) SetEvent(shm_event);
        }
    }

    free(frame);
    return 0;
}

typedef struct {
    HANDLE proc;
    HANDLE in_w;
    HANDLE out_r;
    HANDLE thread;
    int active;
    int in_w_px;
    int in_h_px;
    int out_w_px;
    int out_h_px;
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
    if (dec->in_w != INVALID_HANDLE_VALUE && dec->in_w != NULL) {
        CloseHandle(dec->in_w);
        dec->in_w = NULL;
    }
    if (dec->thread) {
        if (WaitForSingleObject(dec->thread, 3000) == WAIT_TIMEOUT && dec->proc) {
            TerminateProcess(dec->proc, 1);
            WaitForSingleObject(dec->thread, 2000);
        }
        CloseHandle(dec->thread);
        dec->thread = NULL;
    }
    if (dec->out_r != INVALID_HANDLE_VALUE && dec->out_r != NULL) {
        CloseHandle(dec->out_r);
        dec->out_r = NULL;
    }
    if (dec->proc) {
        if (WaitForSingleObject(dec->proc, 2000) == WAIT_TIMEOUT) {
            TerminateProcess(dec->proc, 1);
            WaitForSingleObject(dec->proc, 1000);
        }
        CloseHandle(dec->proc);
        dec->proc = NULL;
    }
    dec->active = 0;
}

static int start_decoder(decoder_t *dec, PhoneCamShmHeader *shm, HANDLE shm_event,
                         int out_w, int out_h,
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

    const wchar_t *ffmpeg_env = _wgetenv(L"PHONECAM_FFMPEG");
    const wchar_t *ffmpeg_arg = (ffmpeg_env && ffmpeg_env[0]) ? ffmpeg_env : L"ffmpeg";
    wchar_t ffmpeg_exe[MAX_PATH];
    if (!SearchPathW(NULL, ffmpeg_arg, L".exe", MAX_PATH, ffmpeg_exe, NULL)) {
        wcsncpy(ffmpeg_exe, ffmpeg_arg, MAX_PATH - 1);
        ffmpeg_exe[MAX_PATH - 1] = L'\0';
    }

    wchar_t vf_w[512];
    vf_w[0] = L'\0';
    MultiByteToWideChar(CP_UTF8, 0, vf, -1, vf_w, 512);

    wchar_t cmd[2048];
    if (is_h264) {
        if (need_vf) {
            _snwprintf(cmd, 2048,
                       L"\"%ls\" -hide_banner -loglevel error -flags low_delay -threads 4 "
                       L"-probesize 65536 -analyzeduration 0 -f h264 -i pipe:0 "
                       L"-vf \"%ls\" -f rawvideo -pix_fmt yuv420p pipe:1",
                       ffmpeg_exe, vf_w);
        } else {
            _snwprintf(cmd, 2048,
                       L"\"%ls\" -hide_banner -loglevel error -flags low_delay -threads 4 "
                       L"-probesize 65536 -analyzeduration 0 -f h264 -i pipe:0 "
                       L"-f rawvideo -pix_fmt yuv420p pipe:1",
                       ffmpeg_exe);
        }
    } else {
        _snwprintf(cmd, 2048,
                   L"\"%ls\" -hide_banner -loglevel error -fflags nobuffer -flags low_delay "
                   L"-f image2pipe -vcodec mjpeg -i pipe:0 "
                   L"-vf \"%ls\" -f rawvideo -pix_fmt yuv420p pipe:1",
                   ffmpeg_exe, need_vf ? vf_w : L"format=yuv420p");
    }
    cmd[2047] = L'\0';

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE pipe_in_r = NULL, pipe_in_w = NULL;
    HANDLE pipe_out_r = NULL, pipe_out_w = NULL;
    if (!CreatePipe(&pipe_in_r, &pipe_in_w, &sa, 512 * 1024)) return -1;
    if (!CreatePipe(&pipe_out_r, &pipe_out_w, &sa, 4 * 1024 * 1024)) {
        CloseHandle(pipe_in_r);
        CloseHandle(pipe_in_w);
        return -1;
    }
    SetHandleInformation(pipe_in_w, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(pipe_out_r, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = pipe_in_r;
    si.hStdOutput = pipe_out_w;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    BOOL ok = CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(pipe_in_r);
    CloseHandle(pipe_out_w);

    if (!ok) {
        DWORD err = GetLastError();
        CloseHandle(pipe_in_w);
        CloseHandle(pipe_out_r);
        fprintf(stderr, "Failed to launch ffmpeg (Win32 error %lu). Ensure ffmpeg is on PATH.\n",
                (unsigned long)err);
        return -1;
    }
    CloseHandle(pi.hThread);

    reader_ctx_t *rctx = (reader_ctx_t *)malloc(sizeof(reader_ctx_t));
    if (!rctx) {
        CloseHandle(pipe_in_w);
        CloseHandle(pipe_out_r);
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess);
        return -1;
    }
    rctx->pipe_out_r = pipe_out_r;
    rctx->shm = shm;
    rctx->shm_event = shm_event;
    rctx->out_w = out_w;
    rctx->out_h = out_h;
    rctx->frame_bytes = (size_t)out_w * (size_t)out_h * 3u / 2u;

    dec->proc = pi.hProcess;
    dec->in_w = pipe_in_w;
    dec->out_r = pipe_out_r;
    dec->in_w_px = in_w;
    dec->in_h_px = in_h;
    dec->out_w_px = out_w;
    dec->out_h_px = out_h;
    dec->rot = rot;
    dec->mirror = mirror;
    dec->is_h264 = is_h264;
    dec->need_idr = is_h264 ? 1 : 0;
    dec->sent_sps = 0;
    dec->active = 1;

    dec->thread = CreateThread(NULL, 0, ffmpeg_reader_thread, rctx, 0, NULL);
    if (!dec->thread) {
        free(rctx);
        stop_decoder(dec);
        return -1;
    }
    return 0;
}

static SOCKET connect_tcp(const char *host, int port) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) return INVALID_SOCKET;

    SOCKET sock = INVALID_SOCKET;
    for (struct addrinfo *it = res; it != NULL; it = it->ai_next) {
        sock = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (sock == INVALID_SOCKET) continue;

        u_long nonblock = 1;
        ioctlsocket(sock, FIONBIO, &nonblock);
        int rc = connect(sock, it->ai_addr, (int)it->ai_addrlen);
        if (rc == 0) {
            nonblock = 0;
            ioctlsocket(sock, FIONBIO, &nonblock);
            break;
        }
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS) {
            int connected = 0;
            for (int step = 0; step < 8 && !InterlockedCompareExchange(&g_quit, 0, 0); step++) {
                fd_set wfds, efds;
                FD_ZERO(&wfds);
                FD_ZERO(&efds);
                FD_SET(sock, &wfds);
                FD_SET(sock, &efds);
                TIMEVAL tv = {0, 250000};
                int sel = select(0, NULL, &wfds, &efds, &tv);
                if (sel > 0) {
                    int so_err = 0;
                    int len = sizeof(so_err);
                    getsockopt(sock, SOL_SOCKET, SO_ERROR, (char *)&so_err, &len);
                    if (FD_ISSET(sock, &wfds) && so_err == 0) {
                        connected = 1;
                    }
                    break;
                }
            }
            if (connected) {
                nonblock = 0;
                ioctlsocket(sock, FIONBIO, &nonblock);
                break;
            }
        }
        closesocket(sock);
        sock = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    if (sock != INVALID_SOCKET) {
        int one = 1;
        setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
        DWORD rcv_to = 500;
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&rcv_to, sizeof(rcv_to));
    }
    return sock;
}

static void request_sync_frame(const char *host, int port) {
    SOCKET s = connect_tcp(host, port);
    if (s == INVALID_SOCKET) return;
    const char *req = "GET /cmd?sync=1 HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    (void)sock_write_exact(s, req, strlen(req));
    closesocket(s);
}

static int skip_http_headers(SOCKET sock) {
    char buf[4096];
    size_t len = 0;
    while (len + 1 < sizeof(buf) && !InterlockedCompareExchange(&g_quit, 0, 0)) {
        int r = recv(sock, buf + len, 1, 0);
        if (r == 0) return -1;
        if (r < 0) {
            int err = WSAGetLastError();
            if (err == WSAEINTR || err == WSAETIMEDOUT) continue;
            return -1;
        }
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

static void clamp_even_dimensions(int *w, int *h) {
    int cw = *w;
    int ch = *h;
    if (cw > (int)PHONECAM_MAX_W) {
        ch = (int)((int64_t)ch * (int64_t)PHONECAM_MAX_W / (int64_t)cw);
        cw = (int)PHONECAM_MAX_W;
    }
    if (ch > (int)PHONECAM_MAX_H) {
        cw = (int)((int64_t)cw * (int64_t)PHONECAM_MAX_H / (int64_t)ch);
        ch = (int)PHONECAM_MAX_H;
    }
    cw &= ~1;
    ch &= ~1;
    if (cw < 160) cw = 160;
    if (ch < 120) ch = 120;
    *w = cw;
    *h = ch;
}

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [<host[:port]> | <http://host:port/>] [--ip <host[:port]>] [--port <port>] [--width W] [--height H]\n"
            "  Default: --ip 127.0.0.1 --port 47470 (feeds the 'PhoneCam' Windows virtual camera)\n",
            prog);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    char host[256] = "127.0.0.1";
    int port = 47470;
    const char *env_ip = getenv("PHONECAM_IP");
    const char *env_port = getenv("PHONECAM_PORT");
    if (env_ip && env_ip[0] != '\0') parse_target(env_ip, host, sizeof(host), &port);
    if (env_port && env_port[0] != '\0') port = atoi(env_port);

    int fixed_w = 0;
    int fixed_h = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--ip") == 0 && i + 1 < argc) parse_target(argv[++i], host, sizeof(host), &port);
        else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--device") == 0 && i + 1 < argc) { (void)argv[++i]; }
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) fixed_w = atoi(argv[++i]);
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) fixed_h = atoi(argv[++i]);
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        } else if (argv[i][0] != '-') {
            parse_target(argv[i], host, sizeof(host), &port);
        }
    }

    if (fixed_w > 0 && fixed_h > 0) {
        clamp_even_dimensions(&fixed_w, &fixed_h);
    } else {
        fixed_w = 0;
        fixed_h = 0;
    }

    HANDLE hRecvMutex = CreateMutexW(NULL, TRUE, L"Local\\PhoneCamReceiverMutex");
    if (hRecvMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        fprintf(stderr, "PhoneCam receiver is already running.\n");
        CloseHandle(hRecvMutex);
        return 0;
    }

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "WSAStartup failed.\n");
        return 1;
    }

    SetConsoleCtrlHandler(on_console_ctrl, TRUE);

    SECURITY_ATTRIBUTES sa;
    SECURITY_ATTRIBUTES *psa = phonecam_create_permissive_sa(&sa) ? &sa : NULL;

    HANDLE hMap = CreateFileMappingW(
        INVALID_HANDLE_VALUE, psa, PAGE_READWRITE,
        0, PHONECAM_TOTAL_SHM_BYTES, PHONECAM_SHM_NAME);
    if (!hMap) {
        fprintf(stderr, "Failed to create shared memory (%lu).\n", (unsigned long)GetLastError());
        phonecam_free_sa(&sa);
        WSACleanup();
        return 1;
    }

    PhoneCamShmHeader *shm = (PhoneCamShmHeader *)MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (!shm) {
        fprintf(stderr, "Failed to map shared memory (%lu).\n", (unsigned long)GetLastError());
        CloseHandle(hMap);
        phonecam_free_sa(&sa);
        WSACleanup();
        return 1;
    }

    memset(shm, 0, PHONECAM_HEADER_SIZE);
    shm->magic = PHONECAM_SHM_MAGIC;
    shm->version = PHONECAM_SHM_VERSION;
    shm->slot_bytes = PHONECAM_SLOT_BYTES;
    shm->header_bytes = PHONECAM_HEADER_SIZE;
    shm->fps_num = 30;
    shm->fps_den = 1;
    if (fixed_w > 0 && fixed_h > 0) {
        shm->width = (uint32_t)fixed_w;
        shm->height = (uint32_t)fixed_h;
    }
    phonecam_memory_barrier();
    InterlockedExchange(&shm->receiver_alive, 1);

    HANDLE shm_event = CreateEventW(psa, FALSE, FALSE, PHONECAM_EVENT_NAME);
    phonecam_free_sa(&sa);

    if (fixed_w > 0 && fixed_h > 0) {
        printf("PhoneCam receiver writing %dx%d YUV420 -> Virtual Camera 'PhoneCam'\n", fixed_w, fixed_h);
    } else {
        printf("PhoneCam receiver auto-matching stream resolution -> Virtual Camera 'PhoneCam'\n");
    }
    printf("Connecting to %s:%d (Ctrl+C to stop)...\n", host, port);

    decoder_t dec;
    memset(&dec, 0, sizeof(dec));
    uint8_t *payload = NULL;
    size_t payload_cap = 0;
    uint8_t *sps_pps = NULL;
    size_t sps_pps_len = 0;
    size_t sps_pps_cap = 0;

    while (!InterlockedCompareExchange(&g_quit, 0, 0)) {
        SOCKET sock = connect_tcp(host, port);
        if (sock == INVALID_SOCKET) {
            Sleep(1000);
            continue;
        }
        const char *req = "GET /stream HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
        if (sock_write_exact(sock, req, strlen(req)) < 0 || skip_http_headers(sock) < 0) {
            closesocket(sock);
            Sleep(1000);
            continue;
        }
        printf("Connected to PhoneCam at %s:%d\n", host, port);
        sps_pps_len = 0;

        while (!InterlockedCompareExchange(&g_quit, 0, 0)) {
            uint8_t hdr[16];
            if (sock_read_exact(sock, hdr, 16) < 0) break;
            if (memcmp(hdr, "PCAM", 4) != 0) break;

            uint32_t len = ((uint32_t)hdr[4] << 24) | ((uint32_t)hdr[5] << 16) |
                           ((uint32_t)hdr[6] << 8) | (uint32_t)hdr[7];
            uint16_t in_w = (uint16_t)(((uint16_t)hdr[8] << 8) | hdr[9]);
            uint16_t in_h = (uint16_t)(((uint16_t)hdr[10] << 8) | hdr[11]);
            uint16_t rot = (uint16_t)(((uint16_t)hdr[12] << 8) | hdr[13]);
            int mirror = (hdr[14] & 1) ? 1 : 0;
            int is_h264 = (hdr[14] & 2) ? 1 : 0;

            if (len == 0 || len > 16u * 1024u * 1024u) break;
            if (len > payload_cap) {
                uint8_t *nb = (uint8_t *)realloc(payload, len);
                if (!nb) break;
                payload = nb;
                payload_cap = len;
            }
            if (sock_read_exact(sock, payload, len) < 0) break;

            int has_sps_pps = 0;
            int has_idr = 0;
            if (is_h264) {
                h264_inspect(payload, len, &has_sps_pps, &has_idr);
                if (has_sps_pps && len <= 4096) {
                    if (len > sps_pps_cap) {
                        uint8_t *nb = (uint8_t *)realloc(sps_pps, len);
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

            int out_w = fixed_w;
            int out_h = fixed_h;
            if (out_w == 0 || out_h == 0) {
                out_w = (rot == 90 || rot == 270) ? in_h : in_w;
                out_h = (rot == 90 || rot == 270) ? in_w : in_h;
                clamp_even_dimensions(&out_w, &out_h);
            }

            if (!dec.active || dec.in_w_px != in_w || dec.in_h_px != in_h ||
                dec.out_w_px != out_w || dec.out_h_px != out_h ||
                dec.rot != rot || dec.mirror != mirror || dec.is_h264 != is_h264) {
                int mid_stream_restart = dec.active;
                printf("Stream format: %s %dx%d rot=%d mirror=%d -> %dx%d\n",
                       is_h264 ? "H.264" : "MJPEG", in_w, in_h, rot, mirror, out_w, out_h);
                if (start_decoder(&dec, shm, shm_event, out_w, out_h,
                                  in_w, in_h, rot, mirror, is_h264) < 0) {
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
                    if (pipe_write_exact(dec.in_w, sps_pps, sps_pps_len) < 0) {
                        stop_decoder(&dec);
                        continue;
                    }
                    dec.sent_sps = 1;
                }
                if (has_sps_pps) dec.sent_sps = 1;
                if (has_idr) dec.need_idr = 0;
            }

            if (pipe_write_exact(dec.in_w, payload, len) < 0) {
                stop_decoder(&dec);
            }
        }
        closesocket(sock);
        if (!InterlockedCompareExchange(&g_quit, 0, 0)) {
            printf("Stream disconnected, waiting to reconnect...\n");
            Sleep(1000);
        }
    }

    stop_decoder(&dec);
    free(sps_pps);
    free(payload);

    InterlockedExchange(&shm->receiver_alive, 0);
    phonecam_memory_barrier();
    if (shm_event) {
        SetEvent(shm_event);
        CloseHandle(shm_event);
    }
    UnmapViewOfFile(shm);
    CloseHandle(hMap);
    if (hRecvMutex) {
        ReleaseMutex(hRecvMutex);
        CloseHandle(hRecvMutex);
    }
    WSACleanup();
    printf("PhoneCam receiver stopped.\n");
    return 0;
}
