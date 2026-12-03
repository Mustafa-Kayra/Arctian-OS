/* Sistem İzleyici (Ring-3 Standalone Desktop App)
 * Completely isolated in its own CR3 address space, using Arctian OS
 * native posix_gfx syscalls via arctian_ui.h and POSIX sysinfo/uname/procfs.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "arctian_ui.h"

#include <ctype.h>
#include <dirent.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <unistd.h>

#define HDR_H        44
#define CARDS_H      86
#define GRAPHS_H     170
#define TABS_H       32
#define STATUS_H     24
#define HIST_CAP     60
#define MAX_PROCS    64
#define ROW_H        20

typedef struct {
    int      pid;
    int      ppid;
    char     state;
    char     name[48];
    uint64_t rss_kb;
    double   cpu_pct;
} proc_entry_t;

typedef struct {
    /* OS & hardware metadata */
    struct utsname uts;
    int            cpu_cores;
    int            has_proc_stat;
    int            has_proc_meminfo;
    int            has_proc_uptime;
    int            has_proc_cpu;
    char           cpu_model[96];

    /* Live metrics */
    uint64_t       mem_total_kb;
    uint64_t       mem_free_kb;
    uint64_t       mem_used_kb;
    double         mem_pct;
    double         cpu_pct;
    double         uptime_sec;
    int            total_procs;
    uint64_t       nofile_cur;
    uint64_t       nofile_max;
    uint64_t       rlimit_as_mb;

    /* /proc/stat delta tracking */
    uint64_t       prev_cpu_total;
    uint64_t       prev_cpu_idle;
    uint64_t       active_work_us;
    uint64_t       last_sample_ms;

    /* 60-sample history ring (0..1000 permille) */
    uint16_t       cpu_hist[HIST_CAP];
    uint16_t       mem_hist[HIST_CAP];
    int            hist_count;

    /* Process table */
    proc_entry_t   procs[MAX_PROCS];
    int            proc_count;
    int            selected_row;
    int            scroll_row;

    /* UI state */
    int            tab;         /* 0 = Processes, 1 = System Info */
    int            interval_ms; /* 500, 1000, 2000 */
    int            paused;
    uint64_t       last_tick_ms;
} sysmon_t;

/* ---- Formatting Helpers ---- */
static void fmt_bytes_kb(uint64_t kb, char *out, size_t cap) {
    if (kb >= 1024ull * 1024ull) {
        double gib = (double)kb / (1024.0 * 1024.0);
        snprintf(out, cap, "%.2f GiB", gib);
    } else if (kb >= 1024ull) {
        double mib = (double)kb / 1024.0;
        snprintf(out, cap, "%.1f MiB", mib);
    } else {
        snprintf(out, cap, "%llu KiB", (unsigned long long)kb);
    }
}

static void fmt_uptime(double sec, char *out, size_t cap) {
    uint64_t s = (sec > 0.0) ? (uint64_t)sec : 0ull;
    uint64_t days = s / 86400ull;
    s %= 86400ull;
    uint64_t hrs = s / 3600ull;
    s %= 3600ull;
    uint64_t mins = s / 60ull;
    uint64_t secs = s % 60ull;
    if (days > 0) {
        snprintf(out, cap, "%llug %02llu:%02llu:%02llu",
                 (unsigned long long)days, (unsigned long long)hrs,
                 (unsigned long long)mins, (unsigned long long)secs);
    } else {
        snprintf(out, cap, "%02llu:%02llu:%02llu",
                 (unsigned long long)hrs, (unsigned long long)mins,
                 (unsigned long long)secs);
    }
}

/* ---- System & /proc Probes ---- */
static int detect_cpu_cores(void) {
    FILE *fp = fopen("/proc/cpuinfo", "r");
    if (fp) {
        char line[256];
        int count = 0;
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "processor", 9) == 0) count++;
        }
        fclose(fp);
        if (count > 0) return count;
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) {
        int c = CPU_COUNT(&set);
        if (c > 0) return c;
    }
    return 1;
}

static void probe_cpu_model(sysmon_t *sm) {
    snprintf(sm->cpu_model, sizeof(sm->cpu_model), "x86_64 (%s)", sm->uts.machine[0] ? sm->uts.machine : "x86_64");
    FILE *fp = fopen("/proc/cpuinfo", "r");
    if (!fp) {
        sm->has_proc_cpu = 0;
        return;
    }
    sm->has_proc_cpu = 1;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "model name", 10) == 0) {
            char *colon = strchr(line, ':');
            if (colon) {
                colon++;
                while (*colon == ' ' || *colon == '\t') colon++;
                size_t len = strlen(colon);
                while (len > 0 && (colon[len - 1] == '\n' || colon[len - 1] == '\r')) {
                    colon[--len] = '\0';
                }
                if (len > 0) {
                    snprintf(sm->cpu_model, sizeof(sm->cpu_model), "%s", colon);
                    break;
                }
            }
        }
    }
    fclose(fp);
}

static void sample_memory_and_uptime(sysmon_t *sm) {
    struct sysinfo si;
    memset(&si, 0, sizeof(si));
    int si_ok = (sysinfo(&si) == 0);
    uint64_t unit = (si_ok && si.mem_unit > 0) ? (uint64_t)si.mem_unit : 1ull;

    FILE *fm = fopen("/proc/meminfo", "r");
    if (fm) {
        sm->has_proc_meminfo = 1;
        char line[128];
        uint64_t total = 0, avail = 0, free_kb = 0;
        while (fgets(line, sizeof(line), fm)) {
            unsigned long long v = 0;
            if (sscanf(line, "MemTotal: %llu kB", &v) == 1) total = v;
            else if (sscanf(line, "MemAvailable: %llu kB", &v) == 1) avail = v;
            else if (sscanf(line, "MemFree: %llu kB", &v) == 1) free_kb = v;
        }
        fclose(fm);
        sm->mem_total_kb = total;
        sm->mem_free_kb = (avail > 0) ? avail : free_kb;
        sm->mem_used_kb = (total > sm->mem_free_kb) ? (total - sm->mem_free_kb) : 0;
    } else if (si_ok) {
        sm->has_proc_meminfo = 0;
        sm->mem_total_kb = (si.totalram * unit) / 1024ull;
        sm->mem_free_kb  = (si.freeram * unit) / 1024ull;
        sm->mem_used_kb  = (sm->mem_total_kb > sm->mem_free_kb)
                         ? (sm->mem_total_kb - sm->mem_free_kb) : 0;
    }

    sm->mem_pct = (sm->mem_total_kb > 0)
                ? ((double)sm->mem_used_kb * 100.0 / (double)sm->mem_total_kb)
                : 0.0;

    FILE *fu = fopen("/proc/uptime", "r");
    if (fu) {
        sm->has_proc_uptime = 1;
        double up = 0.0;
        if (fscanf(fu, "%lf", &up) == 1) sm->uptime_sec = up;
        fclose(fu);
    } else if (si_ok) {
        sm->has_proc_uptime = 0;
        sm->uptime_sec = (double)si.uptime;
    }

    if (si_ok && si.procs > 0) {
        sm->total_procs = (int)si.procs;
    } else if (sm->total_procs <= 0) {
        sm->total_procs = 1;
    }
}

static void sample_cpu(sysmon_t *sm, uint64_t now_ms) {
    FILE *fs = fopen("/proc/stat", "r");
    if (fs) {
        sm->has_proc_stat = 1;
        char line[256];
        if (fgets(line, sizeof(line), fs)) {
            unsigned long long u = 0, n = 0, s = 0, id = 0, io = 0, irq = 0, sirq = 0, st = 0;
            int got = sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                             &u, &n, &s, &id, &io, &irq, &sirq, &st);
            if (got >= 4) {
                uint64_t idle_all = id + io;
                uint64_t total_all = u + n + s + id + io + irq + sirq + st;
                if (sm->prev_cpu_total > 0 && total_all > sm->prev_cpu_total) {
                    uint64_t dt = total_all - sm->prev_cpu_total;
                    uint64_t di = (idle_all >= sm->prev_cpu_idle) ? (idle_all - sm->prev_cpu_idle) : 0;
                    double pct = (double)(dt - di) * 100.0 / (double)dt;
                    if (pct < 0.0) pct = 0.0;
                    if (pct > 100.0) pct = 100.0;
                    sm->cpu_pct = pct;
                }
                sm->prev_cpu_total = total_all;
                sm->prev_cpu_idle = idle_all;
            }
        }
        fclose(fs);
    } else {
        sm->has_proc_stat = 0;
        uint64_t dt_ms = (now_ms > sm->last_sample_ms) ? (now_ms - sm->last_sample_ms) : 1000ull;
        if (dt_ms == 0) dt_ms = 1;
        double busy_pct = (double)sm->active_work_us / ((double)dt_ms * 10.0);
        if (busy_pct < 0.0) busy_pct = 0.0;
        if (busy_pct > 100.0) busy_pct = 100.0;
        sm->cpu_pct = busy_pct;
    }
    sm->active_work_us = 0;
    sm->last_sample_ms = now_ms;
}

static int is_numeric_name(const char *s) {
    if (!s || !*s) return 0;
    for (const char *p = s; *p; p++) {
        if (!isdigit((unsigned char)*p)) return 0;
    }
    return 1;
}

static void sample_procs(sysmon_t *sm) {
    sm->proc_count = 0;
    DIR *d = opendir("/proc");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && sm->proc_count < MAX_PROCS) {
            if (!is_numeric_name(ent->d_name)) continue;
            int pid = atoi(ent->d_name);
            char spath[128];
            snprintf(spath, sizeof(spath), "/proc/%d/stat", pid);
            FILE *fp = fopen(spath, "r");
            if (!fp) continue;

            char buf[512];
            size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);
            fclose(fp);
            buf[rd] = '\0';

            char *lp = strchr(buf, '(');
            char *rp = strrchr(buf, ')');
            if (!lp || !rp || rp <= lp) continue;

            proc_entry_t *pe = &sm->procs[sm->proc_count];
            memset(pe, 0, sizeof(*pe));
            pe->pid = pid;
            size_t nlen = (size_t)(rp - lp - 1);
            if (nlen >= sizeof(pe->name)) nlen = sizeof(pe->name) - 1;
            memcpy(pe->name, lp + 1, nlen);
            pe->name[nlen] = '\0';

            char st = 'R';
            int ppid = 0;
            unsigned long rss_pages = 0;
            /* Fields after ')': state ppid ... field24=rss */
            char *p = rp + 2;
            sscanf(p, "%c %d", &st, &ppid);
            pe->state = st;
            pe->ppid = ppid;

            /* Walk to 22nd field after ')' for rss (stat field 24) */
            int fld = 3;
            char *tok = p;
            while (*tok && fld < 24) {
                while (*tok && *tok != ' ') tok++;
                while (*tok == ' ') tok++;
                fld++;
            }
            if (fld == 24 && *tok) {
                rss_pages = strtoul(tok, NULL, 10);
            }
            pe->rss_kb = (uint64_t)rss_pages * 4ull;
            pe->cpu_pct = (pid == getpid()) ? sm->cpu_pct : 0.0;
            sm->proc_count++;
        }
        closedir(d);
        if (sm->proc_count > 0) {
            sm->total_procs = sm->proc_count;
            return;
        }
    }

    /* Arctian Ring-3 fallback: report this isolated CR3 process accurately */
    proc_entry_t *self = &sm->procs[0];
    memset(self, 0, sizeof(*self));
    self->pid = (int)getpid();
    self->ppid = (int)getppid();
    self->state = 'R';
    snprintf(self->name, sizeof(self->name), "taskmgr_r3.elf");
    self->cpu_pct = sm->cpu_pct;

    char self_exe[64];
    ssize_t rl = readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1);
    if (rl > 0) {
        self_exe[rl] = '\0';
        const char *slash = strrchr(self_exe, '/');
        snprintf(self->name, sizeof(self->name), "%.47s", slash ? (slash + 1) : self_exe);
    }

    void *brk_cur = sbrk(0);
    uintptr_t brk_u = (brk_cur != (void *)-1) ? (uintptr_t)brk_cur : 0u;
    /* Framebuffer 860x560x4 ~= 1926 KiB + ELF + stack */
    self->rss_kb = (brk_u > 0x400000u && brk_u < 0x10000000u)
                 ? ((uint64_t)(brk_u - 0x400000u) / 1024ull + 1920ull)
                 : 2048ull;
    sm->proc_count = 1;
}

static void push_history(sysmon_t *sm) {
    uint16_t cpu_pm = (uint16_t)(sm->cpu_pct * 10.0 + 0.5);
    uint16_t mem_pm = (uint16_t)(sm->mem_pct * 10.0 + 0.5);
    if (cpu_pm > 1000u) cpu_pm = 1000u;
    if (mem_pm > 1000u) mem_pm = 1000u;

    if (sm->hist_count < HIST_CAP) {
        sm->cpu_hist[sm->hist_count] = cpu_pm;
        sm->mem_hist[sm->hist_count] = mem_pm;
        sm->hist_count++;
    } else {
        memmove(&sm->cpu_hist[0], &sm->cpu_hist[1], (HIST_CAP - 1) * sizeof(uint16_t));
        memmove(&sm->mem_hist[0], &sm->mem_hist[1], (HIST_CAP - 1) * sizeof(uint16_t));
        sm->cpu_hist[HIST_CAP - 1] = cpu_pm;
        sm->mem_hist[HIST_CAP - 1] = mem_pm;
    }
}

static void refresh_all(sysmon_t *sm) {
    uint64_t now = aui_now_ms();
    sample_memory_and_uptime(sm);
    sample_cpu(sm, now);
    sample_procs(sm);
    push_history(sm);
    sm->last_tick_ms = now;
}

/* ---- Layout & Drawing ---- */
typedef struct {
    aui_rect_t btn_500;
    aui_rect_t btn_1000;
    aui_rect_t btn_2000;
    aui_rect_t btn_pause;
    aui_rect_t btn_refresh;
    aui_rect_t tab_procs;
    aui_rect_t tab_sysinfo;
    aui_rect_t table_area;
} ui_layout_t;

static ui_layout_t compute_ui_layout(const aui_win_t *win) {
    ui_layout_t L;
    memset(&L, 0, sizeof(L));
    int32_t rx = (int32_t)win->w - 10;
    int32_t by = 9;
    int32_t bh = 26;

    rx -= 76; L.btn_refresh = (aui_rect_t){ rx, by, 76, bh };
    rx -= 80; L.btn_pause   = (aui_rect_t){ rx, by, 74, bh };
    rx -= 48; L.btn_2000    = (aui_rect_t){ rx, by, 42, bh };
    rx -= 46; L.btn_1000    = (aui_rect_t){ rx, by, 42, bh };
    rx -= 52; L.btn_500     = (aui_rect_t){ rx, by, 48, bh };

    int32_t ty = HDR_H + CARDS_H + GRAPHS_H + 6;
    L.tab_procs   = (aui_rect_t){ 12,  ty, 130, 26 };
    L.tab_sysinfo = (aui_rect_t){ 148, ty, 150, 26 };

    int32_t tbl_y = HDR_H + CARDS_H + GRAPHS_H + TABS_H + 4;
    int32_t tbl_h = (int32_t)win->h - tbl_y - STATUS_H - 6;
    if (tbl_h < 40) tbl_h = 40;
    L.table_area = (aui_rect_t){ 12, tbl_y, (int32_t)win->w - 24, tbl_h };
    return L;
}

static void draw_card(aui_win_t *win, aui_rect_t r, const char *title,
                      const char *val, const char *sub, uint32_t accent, double bar_pct) {
    aui_fill_round_rect(win, r.x, r.y, r.w, r.h, 6, AUI_COL_SURFACE);
    aui_draw_round_rect(win, r.x, r.y, r.w, r.h, 6, AUI_COL_BORDER);
    aui_fill_rect(win, r.x + 1, r.y + 8, 3, r.h - 16, accent);

    aui_draw_text_clipped(win, r.x + 12, r.y + 8, r.w - 20, title, AUI_COL_TEXT_DIM);
    aui_draw_text_clipped(win, r.x + 12, r.y + 28, r.w - 20, val, AUI_COL_TEXT);

    if (bar_pct >= 0.0) {
        int32_t bx = r.x + 12;
        int32_t bw = r.w - 24;
        int32_t by = r.y + 50;
        aui_fill_round_rect(win, bx, by, bw, 6, 3, AUI_COL_SURFACE2);
        int32_t fw = (int32_t)(bw * (bar_pct / 100.0));
        if (fw > bw) fw = bw;
        if (fw > 0) aui_fill_round_rect(win, bx, by, fw, 6, 3, accent);
    }

    aui_draw_text_clipped(win, r.x + 12, r.y + r.h - 20, r.w - 20, sub, AUI_COL_TEXT_MUTED);
}

static void draw_graph(aui_win_t *win, aui_rect_t r, const char *title,
                       const char *right_val, const uint16_t *hist, int count, uint32_t col) {
    aui_fill_round_rect(win, r.x, r.y, r.w, r.h, 6, AUI_COL_SURFACE);
    aui_draw_round_rect(win, r.x, r.y, r.w, r.h, 6, AUI_COL_BORDER);

    aui_draw_text_clipped(win, r.x + 12, r.y + 8, r.w - 110, title, AUI_COL_TEXT);
    int32_t rvw = (int32_t)aui_utf8_cols(right_val) * AUI_FONT_W;
    aui_draw_text_clipped(win, r.x + r.w - rvw - 12, r.y + 8, rvw + 4, right_val, col);

    aui_rect_t g = { r.x + 36, r.y + 30, r.w - 48, r.h - 44 };
    if (g.w < 20 || g.h < 20) return;

    aui_fill_rect(win, g.x, g.y, g.w, g.h, AUI_COL_BG);
    aui_draw_rect(win, g.x, g.y, g.w, g.h, AUI_COL_BORDER);

    /* Horizontal percentage grid lines */
    for (int pct = 25; pct <= 75; pct += 25) {
        int32_t gy = g.y + g.h - (g.h * pct) / 100;
        aui_draw_hline(win, g.x + 1, gy, g.w - 2, AUI_COL_SURFACE2);
        char lbl[8];
        snprintf(lbl, sizeof(lbl), "%d%%", pct);
        aui_draw_text(win, r.x + 6, gy - 8, lbl, AUI_COL_TEXT_MUTED);
    }
    aui_draw_text(win, r.x + 2, g.y - 4, "100", AUI_COL_TEXT_MUTED);
    aui_draw_text(win, r.x + 14, g.y + g.h - 10, "0", AUI_COL_TEXT_MUTED);

    if (count < 1) return;

    int32_t prev_x = -1, prev_y = -1;
    int offset = HIST_CAP - count;
    for (int i = 0; i < count; i++) {
        int slot = offset + i;
        int32_t px = g.x + 2 + (int32_t)((int64_t)(g.w - 4) * slot / (HIST_CAP - 1));
        int32_t vh = (int32_t)((int64_t)(g.h - 4) * hist[i] / 1000);
        if (vh < 0) vh = 0;
        if (vh > g.h - 4) vh = g.h - 4;
        int32_t py = g.y + g.h - 2 - vh;

        /* Subtle shaded fill under sample */
        if (prev_x >= 0 && px > prev_x) {
            for (int32_t sx = prev_x; sx <= px; sx++) {
                int32_t sy = prev_y + (int32_t)((int64_t)(py - prev_y) * (sx - prev_x) / (px - prev_x));
                int32_t fh = (g.y + g.h - 2) - sy;
                if (fh > 0) aui_fill_rect_alpha(win, sx, sy, 1, fh, col, 48);
            }
            aui_draw_line(win, prev_x, prev_y, px, py, col);
            aui_draw_line(win, prev_x, prev_y + 1, px, py + 1, col);
        } else {
            int32_t fh = (g.y + g.h - 2) - py;
            if (fh > 0) aui_fill_rect_alpha(win, px, py, 2, fh, col, 48);
            aui_fill_rect(win, px - 1, py - 1, 3, 3, col);
        }
        prev_x = px;
        prev_y = py;
    }
}

static void render_ui(aui_win_t *win, const sysmon_t *sm) {
    const ui_layout_t L = compute_ui_layout(win);
    aui_clear(win, AUI_COL_BG);

    /* Header Bar */
    aui_fill_rect(win, 0, 0, (int32_t)win->w, HDR_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, HDR_H - 1, (int32_t)win->w, AUI_COL_BORDER);

    char title_str[256];
    snprintf(title_str, sizeof(title_str), "Sistem \xc4\xb0zleyici  |  %s %s (%s)",
             sm->uts.sysname[0] ? sm->uts.sysname : "Arctian",
             sm->uts.release[0] ? sm->uts.release : "1.0",
             sm->uts.machine[0] ? sm->uts.machine : "x86_64");
    aui_draw_text_clipped(win, 12, 14, L.btn_500.x - 20, title_str, AUI_COL_TEXT);

    aui_draw_button(win, L.btn_500,     "0.5s",    sm->interval_ms == 500 && !sm->paused,
                    aui_rect_contains(L.btn_500, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_1000,    "1s",      sm->interval_ms == 1000 && !sm->paused,
                    aui_rect_contains(L.btn_1000, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_2000,    "2s",      sm->interval_ms == 2000 && !sm->paused,
                    aui_rect_contains(L.btn_2000, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_pause,   sm->paused ? "Devam" : "Duraklat", sm->paused,
                    aui_rect_contains(L.btn_pause, win->mouse_x, win->mouse_y), AUI_COL_YELLOW);
    aui_draw_button(win, L.btn_refresh, "Yenile",  0,
                    aui_rect_contains(L.btn_refresh, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);

    /* 4 Summary Cards */
    int32_t gap = 10;
    int32_t cw = ((int32_t)win->w - 24 - gap * 3) / 4;
    if (cw < 80) cw = 80;
    int32_t cy = HDR_H + 8;
    int32_t ch = CARDS_H - 14;

    char c1_val[48], c1_sub[64];
    snprintf(c1_val, sizeof(c1_val), "%.1f%%", sm->cpu_pct);
    snprintf(c1_sub, sizeof(c1_sub), "%d \xc3\xa7" "ekirdek  |  %s",
             sm->cpu_cores, sm->has_proc_stat ? "/proc/stat" : "Ring-3 y\xc3\xbck");
    draw_card(win, (aui_rect_t){ 12, cy, cw, ch },
              sm->has_proc_stat ? "CPU Kullan\xc4\xb1m\xc4\xb1" : "Ring-3 Etkinlik",
              c1_val, c1_sub, AUI_COL_CYAN, sm->cpu_pct);

    char used_s[32], tot_s[32], c2_val[64], c2_sub[96];
    fmt_bytes_kb(sm->mem_used_kb, used_s, sizeof(used_s));
    fmt_bytes_kb(sm->mem_total_kb, tot_s, sizeof(tot_s));
    snprintf(c2_val, sizeof(c2_val), "%.1f%%", sm->mem_pct);
    snprintf(c2_sub, sizeof(c2_sub), "%s / %s", used_s, tot_s);
    uint32_t mem_col = (sm->mem_pct > 85.0) ? AUI_COL_RED
                     : ((sm->mem_pct > 65.0) ? AUI_COL_YELLOW : AUI_COL_GREEN);
    draw_card(win, (aui_rect_t){ 12 + (cw + gap), cy, cw, ch },
              "Bellek (RAM)", c2_val, c2_sub, mem_col, sm->mem_pct);

    char up_s[48], c3_sub[64];
    fmt_uptime(sm->uptime_sec, up_s, sizeof(up_s));
    snprintf(c3_sub, sizeof(c3_sub), "%s",
             sm->has_proc_uptime ? "Kaynak: /proc/uptime" : "Kaynak: sysinfo()");
    draw_card(win, (aui_rect_t){ 12 + (cw + gap) * 2, cy, cw, ch },
              "\xc3\x87" "al\xc4\xb1\xc5\x9fma S\xc3\xbc" "resi", up_s, c3_sub, AUI_COL_ACCENT, -1.0);

    char c4_val[48], c4_sub[64];
    snprintf(c4_val, sizeof(c4_val), "%d aktif", sm->total_procs);
    snprintf(c4_sub, sizeof(c4_sub), "PID %d  |  PPID %d", (int)getpid(), (int)getppid());
    draw_card(win, (aui_rect_t){ 12 + (cw + gap) * 3, cy, cw, ch },
              "S\xc3\xbc" "re\xc3\xa7ler", c4_val, c4_sub, AUI_COL_ACCENT_HI, -1.0);

    /* Live History Graphs */
    int32_t gw = ((int32_t)win->w - 24 - gap) / 2;
    int32_t gy = HDR_H + CARDS_H;
    int32_t gh = GRAPHS_H - 6;

    char g1_r[32], g2_r[80];
    snprintf(g1_r, sizeof(g1_r), "%.1f%%", sm->cpu_pct);
    snprintf(g2_r, sizeof(g2_r), "%s / %s", used_s, tot_s);

    draw_graph(win, (aui_rect_t){ 12, gy, gw, gh },
               sm->has_proc_stat ? "CPU Ge\xc3\xa7mi\xc5\x9fi (60 \xc3\xb6rnek)" : "Ring-3 Etkinlik Ge\xc3\xa7mi\xc5\x9fi",
               g1_r, sm->cpu_hist, sm->hist_count, AUI_COL_CYAN);
    draw_graph(win, (aui_rect_t){ 12 + gw + gap, gy, gw, gh },
               "RAM Kullan\xc4\xb1m Ge\xc3\xa7mi\xc5\x9fi (60 \xc3\xb6rnek)",
               g2_r, sm->mem_hist, sm->hist_count, mem_col);

    /* Tabs */
    aui_draw_button(win, L.tab_procs, "S\xc3\xbcre\xc3\xa7ler", sm->tab == 0,
                    aui_rect_contains(L.tab_procs, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.tab_sysinfo, "Sistem Bilgisi", sm->tab == 1,
                    aui_rect_contains(L.tab_sysinfo, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);

    /* Bottom Panel */
    aui_fill_round_rect(win, L.table_area.x, L.table_area.y, L.table_area.w, L.table_area.h, 6, AUI_COL_SURFACE);
    aui_draw_round_rect(win, L.table_area.x, L.table_area.y, L.table_area.w, L.table_area.h, 6, AUI_COL_BORDER);

    if (sm->tab == 0) {
        int32_t hx = L.table_area.x + 10;
        int32_t hy = L.table_area.y + 6;
        aui_fill_rect(win, L.table_area.x + 1, L.table_area.y + 1, L.table_area.w - 2, 24, AUI_COL_SURFACE2);
        aui_draw_hline(win, L.table_area.x, L.table_area.y + 25, L.table_area.w, AUI_COL_BORDER);

        aui_draw_text(win, hx,       hy, "PID",   AUI_COL_TEXT_DIM);
        aui_draw_text(win, hx + 68,  hy, "PPID",  AUI_COL_TEXT_DIM);
        aui_draw_text(win, hx + 136, hy, "Durum", AUI_COL_TEXT_DIM);
        aui_draw_text(win, hx + 204, hy, "CPU%",  AUI_COL_TEXT_DIM);
        aui_draw_text(win, hx + 276, hy, "Bellek", AUI_COL_TEXT_DIM);
        aui_draw_text(win, hx + 388, hy, "S\xc3\xbcre\xc3\xa7 Ad\xc4\xb1", AUI_COL_TEXT_DIM);

        int vis_rows = (L.table_area.h - 32) / ROW_H;
        if (vis_rows < 1) vis_rows = 1;
        for (int r = 0; r < vis_rows; r++) {
            int idx = sm->scroll_row + r;
            if (idx >= sm->proc_count) break;
            const proc_entry_t *pe = &sm->procs[idx];
            int32_t ry = L.table_area.y + 28 + r * ROW_H;

            if (idx == sm->selected_row) {
                aui_fill_rect(win, L.table_area.x + 2, ry, L.table_area.w - 4, ROW_H, AUI_COL_ACCENT_BG);
            }

            char col_pid[16], col_ppid[16], col_st[16], col_cpu[16], col_mem[32];
            snprintf(col_pid, sizeof(col_pid), "%d", pe->pid);
            snprintf(col_ppid, sizeof(col_ppid), "%d", pe->ppid);
            snprintf(col_st, sizeof(col_st), "%c", pe->state);
            snprintf(col_cpu, sizeof(col_cpu), "%.1f%%", pe->cpu_pct);
            fmt_bytes_kb(pe->rss_kb, col_mem, sizeof(col_mem));

            uint32_t tc = (idx == sm->selected_row) ? AUI_COL_WHITE : AUI_COL_TEXT;
            aui_draw_text(win, hx,       ry + 2, col_pid,  tc);
            aui_draw_text(win, hx + 68,  ry + 2, col_ppid, AUI_COL_TEXT_DIM);
            aui_draw_text(win, hx + 136, ry + 2, col_st,   AUI_COL_GREEN);
            aui_draw_text(win, hx + 204, ry + 2, col_cpu,  AUI_COL_CYAN);
            aui_draw_text(win, hx + 276, ry + 2, col_mem,  tc);
            aui_draw_text_clipped(win, hx + 388, ry + 2, L.table_area.w - 410, pe->name, tc);
        }

        if (!sm->has_proc_stat && L.table_area.h >= 74) {
            aui_draw_text_clipped(win, hx, L.table_area.y + L.table_area.h - 24,
                                  L.table_area.w - 20,
                                  "Not: Ring-3 CR3 izolasyonu nedeniyle yaln\xc4\xb1z POSIX sysinfo() ve bu s\xc3\xbcre\xc3\xa7 g\xc3\xb6r\xc3\xbcn\xc3\xbcr.",
                                  AUI_COL_TEXT_MUTED);
        }
    } else {
        int32_t ix = L.table_area.x + 14;
        int32_t iy = L.table_area.y + 10;
        char free_s[32];
        fmt_bytes_kb(sm->mem_free_kb, free_s, sizeof(free_s));

        char lines[7][256];
        snprintf(lines[0], sizeof(lines[0]), "\xc4\xb0\xc5\x9fletim Sistemi : %s (%s)  |  S\xc3\xbcr\xc3\xbcm: %s",
                 sm->uts.sysname, sm->uts.nodename, sm->uts.version);
        snprintf(lines[1], sizeof(lines[1]), "\xc4\xb0\xc5\x9flemci         : %s  (%d \xc3\xa7" "ekirdek)",
                 sm->cpu_model, sm->cpu_cores);
        snprintf(lines[2], sizeof(lines[2]), "Fiziksel Bellek  : Toplam %s | Kullan\xc4\xb1lan %s | Bo\xc5\x9f %s",
                 tot_s, used_s, free_s);
        snprintf(lines[3], sizeof(lines[3]), "S\xc3\xbcre\xc3\xa7 Kimli\xc4\x9fi   : PID=%d  PPID=%d  UID=%u  Aktif Toplam=%d",
                 (int)getpid(), (int)getppid(), (unsigned)getuid(), sm->total_procs);
        snprintf(lines[4], sizeof(lines[4]), "Kaynak Limitleri : NOFILE=%llu/%llu  RLIMIT_AS=%llu MiB",
                 (unsigned long long)sm->nofile_cur, (unsigned long long)sm->nofile_max,
                 (unsigned long long)sm->rlimit_as_mb);
        snprintf(lines[5], sizeof(lines[5]), "/proc Durumu     : meminfo=%s  uptime=%s  stat=%s  cpuinfo=%s",
                 sm->has_proc_meminfo ? "var" : "yok",
                 sm->has_proc_uptime ? "var" : "yok",
                 sm->has_proc_stat ? "var" : "yok",
                 sm->has_proc_cpu ? "var" : "yok");
        snprintf(lines[6], sizeof(lines[6]), "Yedek Veri Yolu  : POSIX sysinfo() + uname() + sched_getaffinity() + clock_gettime()");

        for (int i = 0; i < 7; i++) {
            if (iy + i * 22 + 16 > L.table_area.y + L.table_area.h) break;
            aui_draw_text_clipped(win, ix, iy + i * 22, L.table_area.w - 28, lines[i],
                                  (i == 6) ? AUI_COL_ACCENT_HI : AUI_COL_TEXT);
        }
    }

    /* Status Bar */
    int32_t sy = (int32_t)win->h - STATUS_H;
    aui_fill_rect(win, 0, sy, (int32_t)win->w, STATUS_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, sy, (int32_t)win->w, AUI_COL_BORDER);

    char st_left[160];
    snprintf(st_left, sizeof(st_left),
             "Yenileme: %dms%s  |  [R] Yenile  [Space] Duraklat  [1/2] Sekme  [Q] \xc3\x87\xc4\xb1k",
             sm->interval_ms, sm->paused ? " (Duraklat\xc4\xb1ld\xc4\xb1)" : "");
    aui_draw_text_clipped(win, 10, sy + 4, (int32_t)win->w - 150, st_left, AUI_COL_TEXT_DIM);

    const char *st_right = "Ring-3 CR3";
    int32_t rw = (int32_t)aui_utf8_cols(st_right) * AUI_FONT_W;
    aui_draw_text(win, (int32_t)win->w - rw - 10, sy + 4, st_right, AUI_COL_ACCENT_HI);
}

int main(void) {
    aui_win_t win;
    if (aui_open(&win, "Sistem \xc4\xb0zleyici (Ring-3)", 860, 560) < 0) {
        fprintf(stderr, "[taskmgr_r3] aui_open failed\n");
        return 1;
    }

    sysmon_t sm;
    memset(&sm, 0, sizeof(sm));
    if (uname(&sm.uts) != 0) {
        snprintf(sm.uts.sysname, sizeof(sm.uts.sysname), "Arctian");
        snprintf(sm.uts.release, sizeof(sm.uts.release), "1.0.0");
        snprintf(sm.uts.version, sizeof(sm.uts.version), "Arctian OS 1.0");
        snprintf(sm.uts.machine, sizeof(sm.uts.machine), "x86_64");
    }
    sm.cpu_cores = detect_cpu_cores();
    probe_cpu_model(&sm);

    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0) {
        sm.nofile_cur = (uint64_t)rl.rlim_cur;
        sm.nofile_max = (uint64_t)rl.rlim_max;
    }
    if (getrlimit(RLIMIT_AS, &rl) == 0) {
        sm.rlimit_as_mb = (rl.rlim_cur == RLIM_INFINITY) ? 0ull : ((uint64_t)rl.rlim_cur / (1024ull * 1024ull));
    }

    sm.interval_ms = 1000;
    sm.last_sample_ms = aui_now_ms();
    refresh_all(&sm);
    render_ui(&win, &sm);
    aui_present(&win);

    while (win.open) {
        arctian_gfx_event_t ev;
        int rc = aui_poll(&win, &ev, 32);
        int need_redraw = 0;

        uint64_t work_t0 = aui_now_ms();
        if (rc > 0) {
            for (int n = 0; n < 32; n++) {
                switch (ev.type) {
                    case ARCTIAN_EV_RESIZE:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_MOVE:
                        if (ev.y < HDR_H ||
                            (ev.y >= HDR_H + CARDS_H + GRAPHS_H &&
                             ev.y < HDR_H + CARDS_H + GRAPHS_H + TABS_H + 6)) {
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_DOWN:
                        if (ev.delta == 1) {
                            ui_layout_t L = compute_ui_layout(&win);
                            if (aui_rect_contains(L.btn_500, ev.x, ev.y)) {
                                sm.interval_ms = 500;
                                sm.paused = 0;
                            } else if (aui_rect_contains(L.btn_1000, ev.x, ev.y)) {
                                sm.interval_ms = 1000;
                                sm.paused = 0;
                            } else if (aui_rect_contains(L.btn_2000, ev.x, ev.y)) {
                                sm.interval_ms = 2000;
                                sm.paused = 0;
                            } else if (aui_rect_contains(L.btn_pause, ev.x, ev.y)) {
                                sm.paused = !sm.paused;
                            } else if (aui_rect_contains(L.btn_refresh, ev.x, ev.y)) {
                                refresh_all(&sm);
                            } else if (aui_rect_contains(L.tab_procs, ev.x, ev.y)) {
                                sm.tab = 0;
                            } else if (aui_rect_contains(L.tab_sysinfo, ev.x, ev.y)) {
                                sm.tab = 1;
                            } else if (sm.tab == 0 && aui_rect_contains(L.table_area, ev.x, ev.y)) {
                                int rel = ev.y - (L.table_area.y + 28);
                                if (rel >= 0) {
                                    int row = sm.scroll_row + rel / ROW_H;
                                    if (row >= 0 && row < sm.proc_count) {
                                        sm.selected_row = row;
                                    }
                                }
                            }
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_WHEEL:
                        if (sm.tab == 0) {
                            if (ev.delta > 0 && sm.scroll_row > 0) {
                                sm.scroll_row--;
                            } else if (ev.delta < 0 && sm.scroll_row + 1 < sm.proc_count) {
                                sm.scroll_row++;
                            }
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_KEY_DOWN: {
                        uint32_t low = (ev.key >= 'A' && ev.key <= 'Z') ? (ev.key + 32u) : ev.key;
                        if (low == 'q' || ev.key == AUI_KEY_ESC) {
                            win.open = 0;
                        } else if (low == 'r') {
                            refresh_all(&sm);
                            need_redraw = 1;
                        } else if (ev.key == ' ') {
                            sm.paused = !sm.paused;
                            need_redraw = 1;
                        } else if (ev.key == '1') {
                            sm.tab = 0;
                            need_redraw = 1;
                        } else if (ev.key == '2') {
                            sm.tab = 1;
                            need_redraw = 1;
                        } else if (ev.key == AUI_KEY_UP && sm.tab == 0 && sm.selected_row > 0) {
                            sm.selected_row--;
                            if (sm.selected_row < sm.scroll_row) sm.scroll_row = sm.selected_row;
                            need_redraw = 1;
                        } else if (ev.key == AUI_KEY_DOWN && sm.tab == 0 && sm.selected_row + 1 < sm.proc_count) {
                            sm.selected_row++;
                            need_redraw = 1;
                        }
                        break;
                    }

                    default:
                        break;
                }
                if (!win.open) break;
                if (aui_poll(&win, &ev, 0) <= 0) break;
            }
        }

        uint64_t now = aui_now_ms();
        if (!sm.paused && (now - sm.last_tick_ms >= (uint64_t)sm.interval_ms)) {
            refresh_all(&sm);
            need_redraw = 1;
        }

        if (win.open && need_redraw) {
            render_ui(&win, &sm);
            aui_present(&win);
        }

        uint64_t work_t1 = aui_now_ms();
        if (work_t1 >= work_t0) {
            sm.active_work_us += (work_t1 - work_t0) * 1000ull + (need_redraw ? 500ull : 0ull);
        }
    }

    aui_close(&win);
    return 0;
}
