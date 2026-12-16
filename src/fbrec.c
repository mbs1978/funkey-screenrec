#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#include "frec_format.h"

#define DEFAULT_FPS 20
#define DEFAULT_OUT_DIR "/mnt/FunKey/recordings"
#define PID_FILE "/tmp/fbrec.pid"
#define LAST_FILE "/tmp/fbrec.last"
#define KEYFRAME_INTERVAL 60

static volatile sig_atomic_t g_running = 1;

static void handle_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static int read_pid(pid_t *out_pid) {
    FILE *f = fopen(PID_FILE, "r");
    if (!f) {
        return -1;
    }
    long p = 0;
    int ok = (fscanf(f, "%ld", &p) == 1 && p > 1);
    fclose(f);
    if (!ok) {
        return -1;
    }
    *out_pid = (pid_t)p;
    return 0;
}

static int is_daemon_running(pid_t *out_pid) {
    pid_t pid = 0;
    if (read_pid(&pid) != 0) {
        return 0;
    }
    if (kill(pid, 0) == 0 || errno == EPERM) {
        if (out_pid) {
            *out_pid = pid;
        }
        return 1;
    }
    unlink(PID_FILE);
    return 0;
}

static int ensure_dir(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0) {
        return S_ISDIR(st.st_mode) ? 0 : -1;
    }
    char tmp[512];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) {
        return -1;
    }
    memcpy(tmp, path, len + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        return -1;
    }
    return 0;
}

static int find_next_filename(const char *out_dir, char *out_path, size_t out_sz) {
    for (int i = 1; i <= 9999; i++) {
        snprintf(out_path, out_sz, "%s/REC_%04d.frec", out_dir, i);
        if (access(out_path, F_OK) != 0) {
            return 0;
        }
    }
    return -1;
}

static void write_last_summary(const char *path, uint64_t frames, uint64_t duration_ms, uint64_t bytes) {
    FILE *f = fopen(LAST_FILE, "w");
    if (!f) {
        return;
    }
    fprintf(f, "path=%s\nframes=%llu\nduration_ms=%llu\nbytes=%llu\n",
            path,
            (unsigned long long)frames,
            (unsigned long long)duration_ms,
            (unsigned long long)bytes);
    fclose(f);
}

static void xor_buffers(const uint8_t *curr, const uint8_t *prev, uint8_t *dst, size_t nbytes) {
    size_t words = nbytes / sizeof(uint32_t);
    const uint32_t *c32 = (const uint32_t *)curr;
    const uint32_t *p32 = (const uint32_t *)prev;
    uint32_t *d32 = (uint32_t *)dst;
    for (size_t i = 0; i < words; i++) {
        d32[i] = c32[i] ^ p32[i];
    }
    for (size_t i = words * sizeof(uint32_t); i < nbytes; i++) {
        dst[i] = curr[i] ^ prev[i];
    }
}

static int copy_fb_frame(const uint8_t *fbp, size_t map_len,
                         const struct fb_var_screeninfo *vinfo,
                         const struct fb_fix_screeninfo *finfo,
                         uint8_t *dst, size_t dst_cap, size_t *out_bytes) {
    if (vinfo->bits_per_pixel != 16 && vinfo->bits_per_pixel != 32) {
        return -1;
    }
    size_t bpp_bytes = vinfo->bits_per_pixel / 8;
    size_t row_bytes = (size_t)vinfo->xres * bpp_bytes;
    size_t total_bytes = row_bytes * (size_t)vinfo->yres;
    if (total_bytes == 0 || total_bytes > dst_cap) {
        return -1;
    }

    size_t start_off = (size_t)vinfo->yoffset * finfo->line_length +
                       (size_t)vinfo->xoffset * bpp_bytes;
    size_t needed_end = start_off + (size_t)(vinfo->yres - 1) * finfo->line_length + row_bytes;
    if (needed_end > map_len) {
        /* Fallback to yoffset=0 if virtual info exceeds mapped length */
        start_off = 0;
        if (total_bytes > map_len) {
            return -1;
        }
    }

    if (finfo->line_length == row_bytes) {
        memcpy(dst, fbp + start_off, total_bytes);
    } else {
        for (uint32_t y = 0; y < vinfo->yres; y++) {
            memcpy(dst + (size_t)y * row_bytes,
                   fbp + start_off + (size_t)y * finfo->line_length,
                   row_bytes);
        }
    }
    *out_bytes = total_bytes;
    return 0;
}

static int run_capture(int fps, const char *out_dir) {
    if (ensure_dir(out_dir) != 0) {
        fprintf(stderr, "Cannot create output directory: %s\n", out_dir);
        return 1;
    }

    int fbfd = open("/dev/fb0", O_RDONLY);
    if (fbfd < 0) {
        perror("open /dev/fb0");
        return 1;
    }

    struct fb_fix_screeninfo finfo;
    struct fb_var_screeninfo vinfo;
    if (ioctl(fbfd, FBIOGET_FSCREENINFO, &finfo) < 0 ||
        ioctl(fbfd, FBIOGET_VSCREENINFO, &vinfo) < 0) {
        perror("fb ioctl");
        close(fbfd);
        return 1;
    }

    size_t map_len = finfo.smem_len;
    if (map_len == 0) {
        map_len = (size_t)vinfo.yres_virtual * finfo.line_length;
        if (map_len == 0) {
            map_len = (size_t)vinfo.xres * vinfo.yres * (vinfo.bits_per_pixel / 8);
        }
    }

    uint8_t *fbp = mmap(NULL, map_len, PROT_READ, MAP_SHARED, fbfd, 0);
    if (fbp == MAP_FAILED) {
        perror("mmap /dev/fb0");
        close(fbfd);
        return 1;
    }

    char out_path[512];
    if (find_next_filename(out_dir, out_path, sizeof(out_path)) != 0) {
        fprintf(stderr, "No free recording filename in %s\n", out_dir);
        munmap(fbp, map_len);
        close(fbfd);
        return 1;
    }

    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        perror("fopen output");
        munmap(fbp, map_len);
        close(fbfd);
        return 1;
    }

    frec_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, FREC_MAGIC, 4);
    hdr.version = FREC_VERSION;
    hdr.width = (uint16_t)vinfo.xres;
    hdr.height = (uint16_t)vinfo.yres;
    hdr.bpp = (uint8_t)vinfo.bits_per_pixel;
    hdr.pixfmt = (vinfo.bits_per_pixel == 32) ? FREC_PIXFMT_XRGB8888 : FREC_PIXFMT_RGB565;
    hdr.target_fps = (uint16_t)fps;
    if (fwrite(&hdr, sizeof(hdr), 1, fp) != 1) {
        perror("fwrite header");
        fclose(fp);
        munmap(fbp, map_len);
        close(fbfd);
        return 1;
    }
    fflush(fp);

    /* Close initial handles before daemonizing, then reopen cleanly in daemon */
    fclose(fp);
    munmap(fbp, map_len);
    close(fbfd);

    /* Parent returns immediately after spawning detached daemon */
    pid_t outer = fork();
    if (outer < 0) {
        return 1;
    }
    if (outer > 0) {
        /* Wait briefly until PID file exists so immediate status checks see it */
        for (int i = 0; i < 20; i++) {
            if (access(PID_FILE, F_OK) == 0) {
                break;
            }
            usleep(10000);
        }
        return 0;
    }

    if (setsid() < 0) {
        _exit(1);
    }
    pid_t inner = fork();
    if (inner < 0) {
        _exit(1);
    }
    if (inner > 0) {
        _exit(0);
    }

    umask(022);
    if (chdir("/") != 0) {
        /* ignore */
    }
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        dup2(devnull, STDOUT_FILENO);
        dup2(devnull, STDERR_FILENO);
        if (devnull > STDERR_FILENO) {
            close(devnull);
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    FILE *pf = fopen(PID_FILE, "w");
    if (pf) {
        fprintf(pf, "%ld\n", (long)getpid());
        fclose(pf);
    }

    fbfd = open("/dev/fb0", O_RDONLY);
    if (fbfd < 0) {
        unlink(PID_FILE);
        _exit(1);
    }
    if (ioctl(fbfd, FBIOGET_FSCREENINFO, &finfo) < 0 ||
        ioctl(fbfd, FBIOGET_VSCREENINFO, &vinfo) < 0) {
        close(fbfd);
        unlink(PID_FILE);
        _exit(1);
    }
    map_len = finfo.smem_len;
    if (map_len == 0) {
        map_len = (size_t)vinfo.yres_virtual * finfo.line_length;
    }
    fbp = mmap(NULL, map_len, PROT_READ, MAP_SHARED, fbfd, 0);
    if (fbp == MAP_FAILED) {
        close(fbfd);
        unlink(PID_FILE);
        _exit(1);
    }

    fp = fopen(out_path, "ab");
    if (!fp) {
        munmap(fbp, map_len);
        close(fbfd);
        unlink(PID_FILE);
        _exit(1);
    }

    /* Max supported frame buffer: up to 480x480x4 bytes (~921 KB), typical 240x240x2 (115 KB) */
    const size_t buf_cap = 1024 * 1024;
    const uLongf z_cap = compressBound((uLong)buf_cap);
    uint8_t *curr = malloc(buf_cap);
    uint8_t *prev = malloc(buf_cap);
    uint8_t *xbuf = malloc(buf_cap);
    uint8_t *zbuf = malloc(z_cap);

    if (!curr || !prev || !xbuf || !zbuf) {
        free(curr);
        free(prev);
        free(xbuf);
        free(zbuf);
        fclose(fp);
        munmap(fbp, map_len);
        close(fbfd);
        unlink(PID_FILE);
        _exit(1);
    }

    uint16_t prev_w = 0, prev_h = 0;
    uint8_t prev_bpp = 0;
    int has_prev = 0;
    uint64_t frame_count = 0;
    uint64_t total_bytes = sizeof(frec_header_t);
    uint64_t t_start = now_ms();

    struct timespec next_tick;
    clock_gettime(CLOCK_MONOTONIC, &next_tick);
    const long period_ns = 1000000000L / fps;

    while (g_running) {
        if (ioctl(fbfd, FBIOGET_VSCREENINFO, &vinfo) == 0) {
            size_t frame_bytes = 0;
            if (copy_fb_frame(fbp, map_len, &vinfo, &finfo, curr, buf_cap, &frame_bytes) == 0) {
                uint32_t ts_ms = (uint32_t)(now_ms() - t_start);
                uint16_t w = (uint16_t)vinfo.xres;
                uint16_t h = (uint16_t)vinfo.yres;
                uint8_t bpp = (uint8_t)vinfo.bits_per_pixel;

                int geom_changed = (!has_prev || w != prev_w || h != prev_h || bpp != prev_bpp);
                int force_keyframe = (geom_changed || (frame_count % KEYFRAME_INTERVAL) == 0);

                frec_frame_t fh;
                memset(&fh, 0, sizeof(fh));
                fh.timestamp_ms = ts_ms;
                fh.width = w;
                fh.height = h;
                fh.bpp = bpp;

                const uint8_t *write_ptr = NULL;
                uint32_t write_len = 0;

                if (!geom_changed && memcmp(curr, prev, frame_bytes) == 0) {
                    fh.flags = FREC_FLAG_REPEAT;
                    fh.payload_size = 0;
                } else {
                    const uint8_t *src_for_zlib = curr;
                    uint8_t base_flag = 0;
                    if (!force_keyframe) {
                        xor_buffers(curr, prev, xbuf, frame_bytes);
                        src_for_zlib = xbuf;
                        base_flag = FREC_FLAG_XOR;
                    }

                    uLongf out_len = z_cap;
                    if (compress2(zbuf, &out_len, src_for_zlib, (uLong)frame_bytes, Z_BEST_SPEED) == Z_OK &&
                        out_len < frame_bytes) {
                        fh.flags = base_flag | FREC_FLAG_ZLIB;
                        fh.payload_size = (uint32_t)out_len;
                        write_ptr = zbuf;
                        write_len = (uint32_t)out_len;
                    } else {
                        fh.flags = base_flag;
                        fh.payload_size = (uint32_t)frame_bytes;
                        write_ptr = src_for_zlib;
                        write_len = (uint32_t)frame_bytes;
                    }
                }

                if (fwrite(&fh, sizeof(fh), 1, fp) != 1) {
                    break;
                }
                if (write_len > 0 && fwrite(write_ptr, 1, write_len, fp) != write_len) {
                    break;
                }

                total_bytes += sizeof(fh) + write_len;
                frame_count++;
                memcpy(prev, curr, frame_bytes);
                prev_w = w;
                prev_h = h;
                prev_bpp = bpp;
                has_prev = 1;

                if ((frame_count % (uint64_t)fps) == 0) {
                    fflush(fp);
                }
            }
        }

        next_tick.tv_nsec += period_ns;
        while (next_tick.tv_nsec >= 1000000000L) {
            next_tick.tv_nsec -= 1000000000L;
            next_tick.tv_sec += 1;
        }
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next_tick, NULL) == EINTR && g_running) {
        }
    }

    uint64_t duration_ms = now_ms() - t_start;
    fflush(fp);
    fclose(fp);
    write_last_summary(out_path, frame_count, duration_ms, total_bytes);

    free(curr);
    free(prev);
    free(xbuf);
    free(zbuf);
    munmap(fbp, map_len);
    close(fbfd);
    unlink(PID_FILE);
    return 0;
}

static int stop_daemon(void) {
    pid_t pid = 0;
    if (!is_daemon_running(&pid)) {
        printf("stopped\n");
        return 0;
    }
    if (kill(pid, SIGTERM) != 0) {
        perror("kill");
        return 1;
    }
    for (int i = 0; i < 60; i++) {
        if (kill(pid, 0) != 0 && errno == ESRCH) {
            unlink(PID_FILE);
            printf("stopped\n");
            return 0;
        }
        usleep(50000);
    }
    kill(pid, SIGKILL);
    unlink(PID_FILE);
    printf("stopped\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <start|stop|status> [--fps N] [--out DIR]\n", argv[0]);
        return 1;
    }

    if (strcmp(argv[1], "status") == 0) {
        pid_t pid = 0;
        if (is_daemon_running(&pid)) {
            printf("running %ld\n", (long)pid);
            return 0;
        }
        printf("stopped\n");
        return 1;
    }

    if (strcmp(argv[1], "stop") == 0) {
        return stop_daemon();
    }

    if (strcmp(argv[1], "start") == 0) {
        pid_t pid = 0;
        if (is_daemon_running(&pid)) {
            fprintf(stderr, "Already running (pid %ld)\n", (long)pid);
            return 0;
        }
        int fps = DEFAULT_FPS;
        const char *out_dir = DEFAULT_OUT_DIR;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
                fps = atoi(argv[++i]);
                if (fps < 1) fps = 1;
                if (fps > 60) fps = 60;
            } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
                out_dir = argv[++i];
            }
        }
        return run_capture(fps, out_dir);
    }

    fprintf(stderr, "Unknown command: %s\n", argv[1]);
    return 1;
}
