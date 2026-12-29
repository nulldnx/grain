#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

typedef struct { uint8_t r, g, b; } Color;
typedef struct { char ch; uint8_t r, g, b; bool bold; } Cell;

static const Color BG     = { 0x28, 0x28, 0x28 };
static const Color DARK   = { 0x50, 0x49, 0x45 };
static const Color GRAY   = { 0x92, 0x83, 0x74 };
static const Color CREAM  = { 0xEB, 0xDB, 0xB2 };
static const Color AQUA   = { 0x89, 0xB4, 0x82 };
static const Color BLUE   = { 0x7D, 0xAE, 0xA3 };
static const Color YELLOW = { 0xD8, 0xA6, 0x57 };

typedef struct { float x, y, speed; int len; bool active; Color col; } Drop;
typedef struct { int x, y; float age, life; bool active; } Splash;

#define MAX_DROPS 180
#define MAX_SPLASH 45

static volatile sig_atomic_t g_running = 1;
static volatile sig_atomic_t g_resized = 1;
static struct termios g_old_tty;
static bool g_tty_saved = false;

static void handle_sigint(int s) { (void)s; g_running = 0; }
static void handle_sigwinch(int s) { (void)s; g_resized = 1; }
static void restore_tty(void) {
    if (g_tty_saved) { tcsetattr(STDIN_FILENO, TCSADRAIN, &g_old_tty); g_tty_saved = false; }
    const char *seq = "\033[0m\033[?25h\033[?1049l";
    (void)!write(STDOUT_FILENO, seq, strlen(seq));
}
static double rand_d(void) { return (double)rand() / (double)RAND_MAX; }
static int rand_ri(int lo, int hi) { return hi <= lo ? lo : lo + (rand() % (hi - lo + 1)); }
static void get_term_size(int *cols, int *rows) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *cols = ws.ws_col; *rows = ws.ws_row;
    } else { *cols = 80; *rows = 24; }
}
static double now_sec(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}
static void put_cell(Cell *fb, int cols, int rows, int x, int y, char ch, Color c, bool bold) {
    if (x < 0 || x >= cols || y < 0 || y >= rows || ch == ' ') return;
    fb[y * cols + x] = (Cell){ ch, c.r, c.g, c.b, bold };
}
typedef struct { char *data; size_t len, cap; } Buf;
static void buf_append(Buf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 32768;
        while (ncap < b->len + n + 1) ncap *= 2;
        char *p = realloc(b->data, ncap); if (!p) return;
        b->data = p; b->cap = ncap;
    }
    memcpy(b->data + b->len, s, n); b->len += n; b->data[b->len] = '\0';
}

static void spawn_splash(Splash *sp, int x, int y) {
    for (int i = 0; i < MAX_SPLASH; i++) {
        if (sp[i].active) continue;
        sp[i] = (Splash){ x, y, 0.0f, 0.35f + (float)rand_d() * 0.25f, true };
        return;
    }
}

int main(void) {
    srand((unsigned int)(time(NULL) ^ getpid()));
    struct sigaction sa_i = {0}; sa_i.sa_handler = handle_sigint;
    sigaction(SIGINT, &sa_i, NULL); sigaction(SIGTERM, &sa_i, NULL);
    struct sigaction sa_w = {0}; sa_w.sa_handler = handle_sigwinch;
    sigaction(SIGWINCH, &sa_w, NULL);

    if (tcgetattr(STDIN_FILENO, &g_old_tty) == 0) {
        g_tty_saved = true;
        struct termios raw = g_old_tty;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
        raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSADRAIN, &raw);
    }
    atexit(restore_tty);

    char init_seq[128];
    int init_len = snprintf(init_seq, sizeof(init_seq), "\033[?1049h\033[?25l\033[48;2;%u;%u;%um\033[2J\033[H", BG.r, BG.g, BG.b);
    (void)!write(STDOUT_FILENO, init_seq, (size_t)init_len);

    int cols = 80, rows = 24;
    Cell *fb = NULL, *prev_fb = NULL;
    Drop drops[MAX_DROPS];
    Splash splashes[MAX_SPLASH];
    memset(drops, 0, sizeof(drops));
    memset(splashes, 0, sizeof(splashes));

    bool paused = false;
    double flash_until = 0.0;
    double next_bolt = now_sec() + 4.0;
    Buf out = {0};
    double last_time = now_sec();
    int ground_y = 21;

    while (g_running) {
        double now = now_sec();
        double dt = now - last_time; if (dt > 0.1) dt = 0.1;
        last_time = now;

        for (;;) {
            fd_set rfds; FD_ZERO(&rfds); FD_SET(STDIN_FILENO, &rfds);
            struct timeval tv = {0, 0};
            if (select(STDIN_FILENO + 1, &rfds, NULL, NULL, &tv) <= 0) break;
            unsigned char ch = 0;
            if (read(STDIN_FILENO, &ch, 1) <= 0) break;
            if (ch == 'q' || ch == 'Q' || ch == 27 || ch == 3) { g_running = 0; break; }
            else if (ch == ' ' || ch == 'p' || ch == 'P') paused = !paused;
            else if (ch == 'r' || ch == 'R') g_resized = 1;
            else if (ch == 'l' || ch == 'L') flash_until = now + 0.18;
        }
        if (!g_running) break;

        if (g_resized) {
            g_resized = 0;
            get_term_size(&cols, &rows);
            free(fb); free(prev_fb);
            size_t total = (size_t)cols * (size_t)rows;
            fb = calloc(total, sizeof(Cell));
            prev_fb = calloc(total, sizeof(Cell));
            for (size_t i = 0; i < total; i++) prev_fb[i].ch = 0;
            ground_y = rows - 2;
            for (int i = 0; i < MAX_DROPS; i++) {
                drops[i].active = true;
                drops[i].x = (float)(rand_d() * cols);
                drops[i].y = (float)(rand_d() * ground_y);
                drops[i].speed = 18.0f + (float)rand_d() * 20.0f;
                drops[i].len = rand_ri(1, 3);
                drops[i].col = (i % 7 == 0) ? AQUA : ((i % 5 == 0) ? BLUE : GRAY);
            }
            memset(splashes, 0, sizeof(splashes));
            char clr[48];
            int clen = snprintf(clr, sizeof(clr), "\033[48;2;%u;%u;%um\033[2J", BG.r, BG.g, BG.b);
            (void)!write(STDOUT_FILENO, clr, (size_t)clen);
        }

        if (!paused && fb && prev_fb) {
            if (now >= next_bolt) {
                flash_until = now + 0.15;
                next_bolt = now + 5.5 + rand_d() * 7.0;
            }
            bool flash = (now < flash_until);
            Color cur_bg = flash ? (Color){ 0x3A, 0x3A, 0x3F } : BG;

            for (int i = 0; i < MAX_DROPS; i++) {
                Drop *d = &drops[i];
                d->y += d->speed * (float)dt;
                d->x -= d->speed * 0.22f * (float)dt;
                if (d->x < 0) d->x += (float)cols;
                if (d->y >= ground_y) {
                    if (rand() % 3 == 0) spawn_splash(splashes, (int)d->x, ground_y);
                    d->y = (float)(-rand_ri(0, 6));
                    d->x = (float)(rand_d() * cols);
                }
            }
            for (int i = 0; i < MAX_SPLASH; i++) {
                if (!splashes[i].active) continue;
                splashes[i].age += (float)dt;
                if (splashes[i].age >= splashes[i].life) splashes[i].active = false;
            }

            for (int i = 0; i < cols * rows; i++) fb[i] = (Cell){ ' ', cur_bg.r, cur_bg.g, cur_bg.b, false };

            /* 0. Nubes de tormenta */
            for (int cx = 2; cx < cols; cx += 18) {
                int rx = (cx + (int)(now * 1.2)) % (cols + 10) - 5;
                for (int dx = 0; dx < 11; dx++) {
                    put_cell(fb, cols, rows, rx + dx, 0, (dx == 0 || dx == 10) ? ' ' : '_', flash ? GRAY : DARK, false);
                    put_cell(fb, cols, rows, rx + dx, 1, (dx == 0 || dx == 10) ? '(' : ((dx == 10) ? ')' : '~'), flash ? CREAM : DARK, flash);
                }
            }

            /* Rayo zigzag real durante el relámpago */
            if (flash && cols > 20) {
                int bx = ((int)next_bolt * 31) % (cols - 10) + 5;
                for (int ry = 2; ry < ground_y - 3; ry++) {
                    bx += ((ry % 2 == 0) ? 1 : -1);
                    put_cell(fb, cols, rows, bx, ry, (ry % 2 == 0) ? '\\' : '/', CREAM, true);
                    put_cell(fb, cols, rows, bx + 1, ry, '.', YELLOW, false);
                }
            }

            /* 1. Skyline con ventanas coloridas */
            static const Color wcols[4] = { {0xD8,0xA6,0x57}, {0xE7,0x8A,0x4E}, {0xD3,0x86,0x9B}, {0x7D,0xAE,0xA3} };
            int x = 0, idx = 0;
            while (x < cols) {
                int bw = 6 + ((idx * 5 + 2) % 7);
                int bh = 4 + ((idx * 7 + 3) % (rows > 16 ? 8 : 4));
                for (int h = 0; h < bh; h++) {
                    int y = ground_y - 1 - h;
                    if (y < 2) break;
                    for (int bx = 0; bx < bw && x + bx < cols; bx++) {
                        if (h == bh - 1) put_cell(fb, cols, rows, x + bx, y, '_', DARK, false);
                        else if (bx == 0 || bx == bw - 1) put_cell(fb, cols, rows, x + bx, y, '|', DARK, false);
                        else if ((bx % 2 == 1) && ((x + bx + y * 5 + idx) % 5 == 0)) {
                            Color wc = wcols[(idx + y) % 4];
                            put_cell(fb, cols, rows, x + bx, y, '.', wc, ((idx + bx) % 7 == 0));
                        }
                    }
                }
                x += bw + 1; idx++;
            }

            /* 2. Farolas cálidas */
            for (int lx = 6; lx < cols; lx += 24) {
                for (int h = 0; h < 4; h++) put_cell(fb, cols, rows, lx, ground_y - 1 - h, '|', GRAY, false);
                put_cell(fb, cols, rows, lx + 1, ground_y - 4, '_', GRAY, false);
                put_cell(fb, cols, rows, lx + 1, ground_y - 3, 'o', CREAM, true);
                put_cell(fb, cols, rows, lx,     ground_y - 2, '.', YELLOW, false);
                put_cell(fb, cols, rows, lx + 2, ground_y - 2, '.', YELLOW, false);
                /* Reflejo cálido en el asfalto mojado */
                if (ground_y + 1 < rows) {
                    put_cell(fb, cols, rows, lx + 1, ground_y,     '~', YELLOW, false);
                    put_cell(fb, cols, rows, lx + 1, ground_y + 1, '.', YELLOW, false);
                }
            }

            /* 3. Suelo y ondas en charcos */
            for (int gx = 0; gx < cols; gx++) {
                put_cell(fb, cols, rows, gx, ground_y, (gx % 4 == 0) ? '~' : '_', DARK, false);
                if (ground_y + 1 < rows) put_cell(fb, cols, rows, gx, ground_y + 1, (gx % 6 == 0) ? '-' : '.', (gx % 6 == 0) ? BLUE : DARK, false);
            }
            for (int i = 0; i < MAX_SPLASH; i++) {
                Splash *s = &splashes[i];
                if (!s->active) continue;
                double t = s->age / s->life;
                if (t < 0.4) put_cell(fb, cols, rows, s->x, s->y, 'o', CREAM, true);
                else {
                    put_cell(fb, cols, rows, s->x - 1, s->y, '(', BLUE, false);
                    put_cell(fb, cols, rows, s->x + 1, s->y, ')', BLUE, false);
                }
            }

            /* 4. Lluvia diagonal */
            for (int i = 0; i < MAX_DROPS; i++) {
                Drop *d = &drops[i];
                for (int k = 0; k < d->len; k++) {
                    int rx = (int)(d->x + k * 0.22f);
                    int ry = (int)d->y - k;
                    if (ry < 0 || ry >= ground_y) continue;
                    put_cell(fb, cols, rows, rx, ry, (k == 0) ? '/' : '|', flash ? CREAM : d->col, k == 0 && d->col.r == AQUA.r);
                }
            }

            /* Render incremental */
            out.len = 0; char tmp[64];
            int lr = -1, lg = -1, lb = -1, lbold = -1;
            int nbg = snprintf(tmp, sizeof(tmp), "\033[48;2;%u;%u;%um", cur_bg.r, cur_bg.g, cur_bg.b);
            buf_append(&out, tmp, (size_t)nbg);
            for (int y = 0; y < rows; y++) {
                for (int x = 0; x < cols; x++) {
                    int idx = y * cols + x;
                    Cell *c = &fb[idx], *p = &prev_fb[idx];
                    if (c->ch == p->ch && c->r == p->r && c->g == p->g && c->b == p->b && c->bold == p->bold) continue;
                    int n = snprintf(tmp, sizeof(tmp), "\033[%d;%dH", y + 1, x + 1);
                    buf_append(&out, tmp, (size_t)n);
                    if (c->r != lr || c->g != lg || c->b != lb || (int)c->bold != lbold) {
                        n = snprintf(tmp, sizeof(tmp), "\033[%d;38;2;%u;%u;%um", c->bold ? 1 : 0, c->r, c->g, c->b);
                        buf_append(&out, tmp, (size_t)n);
                        lr = c->r; lg = c->g; lb = c->b; lbold = (int)c->bold;
                    }
                    buf_append(&out, &c->ch, 1); *p = *c;
                }
            }
            if (out.len > (size_t)nbg) (void)!write(STDOUT_FILENO, out.data, out.len);
        }
        struct timespec ts = { 0, 33000000L };
        nanosleep(&ts, NULL);
    }
    free(fb); free(prev_fb); free(out.data);
    return 0;
}
