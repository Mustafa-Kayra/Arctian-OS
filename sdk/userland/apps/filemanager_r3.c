/* Dosya Yöneticisi (Ring-3 Standalone Desktop App)
 * Completely isolated in its own CR3 address space, using Arctian OS
 * native posix_gfx syscalls via arctian_ui.h and standard POSIX filesystem
 * & process syscalls (opendir, readdir, stat, mkdir, unlink, rmdir, chdir,
 * getcwd, fork, execve).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "arctian_ui.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define WIN_W        840
#define WIN_H        520
#define TOOLBAR_H    42
#define STATUSBAR_H  26
#define SIDEBAR_W    168
#define HEADER_H     26
#define ROW_H        24
#define SCROLLBAR_W  10
#define MAX_PATH_LEN 512
#define MAX_HIST     64

typedef enum {
    MODAL_NONE = 0,
    MODAL_NEW_FOLDER,
    MODAL_CONFIRM_DELETE
} modal_kind_t;

typedef struct {
    char     name[256];
    int      is_dir;
    uint64_t size;
    int      is_elf;
    int      is_text;
} fs_entry_t;

typedef struct {
    char     cwd[MAX_PATH_LEN];
    char     history[MAX_HIST][MAX_PATH_LEN];
    int      hist_len;

    fs_entry_t *entries;
    int         count;
    int         cap;
    int         dir_count;
    int         file_count;

    int         selected;
    int         scroll;
    int         active_sidebar;

    /* Path bar inline edit */
    int         path_edit;
    char        path_buf[MAX_PATH_LEN];
    size_t      path_len;

    /* Modal dialog */
    modal_kind_t modal;
    char         modal_input[128];
    size_t       modal_len;

    /* Double-click tracking */
    uint64_t    last_click_ms;
    int         last_click_idx;
    int32_t     last_click_x;
    int32_t     last_click_y;

    /* Toast feedback */
    char        toast[160];
    uint32_t    toast_col;
    uint64_t    toast_until_ms;
} fm_state_t;

typedef struct {
    aui_rect_t btn_back;
    aui_rect_t btn_up;
    aui_rect_t btn_refresh;
    aui_rect_t btn_newdir;
    aui_rect_t btn_delete;
    aui_rect_t path_pill;

    aui_rect_t sidebar;
    aui_rect_t side_items[4];

    aui_rect_t list_hdr;
    aui_rect_t list_body;
    aui_rect_t scrollbar;
    int        vis_rows;

    /* Modal rects */
    aui_rect_t modal_box;
    aui_rect_t modal_input_rect;
    aui_rect_t modal_ok;
    aui_rect_t modal_cancel;
} fm_layout_t;

static const char *s_sidebar_labels[4] = {
    "K\xc3\xb6k (/)",
    "Belgeler",
    "\xc4\xb0ndirilenler",
    "Uygulamalar"
};

/* ---- Helpers ---- */
static void set_toast(fm_state_t *fm, const char *msg, uint32_t col, uint64_t ms) {
    snprintf(fm->toast, sizeof(fm->toast), "%s", msg ? msg : "");
    fm->toast_col = col;
    fm->toast_until_ms = aui_now_ms() + ms;
}

static int ends_with_ci(const char *s, const char *suffix) {
    if (!s || !suffix) return 0;
    size_t sl = strlen(s);
    size_t xl = strlen(suffix);
    if (sl < xl) return 0;
    return strcasecmp(s + sl - xl, suffix) == 0;
}

static int is_text_filename(const char *name) {
    static const char * const exts[] = {
        ".txt", ".md", ".c", ".h", ".cpp", ".hpp", ".cc",
        ".sh", ".conf", ".cfg", ".ini", ".json", ".log",
        ".csv", ".asm", ".s", ".py", ".rs", ".toml", ".yaml",
        ".yml", ".xml", ".html", ".css", ".js", ".mk"
    };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        if (ends_with_ci(name, exts[i])) return 1;
    }
    return strcasecmp(name, "Makefile") == 0 || strcasecmp(name, "README") == 0;
}

static int is_image_filename(const char *name) {
    return ends_with_ci(name, ".bmp") || ends_with_ci(name, ".ppm");
}

static void fmt_size(uint64_t bytes, char *out, size_t cap) {
    if (bytes < 1024ull) {
        snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024ull * 1024ull) {
        double kb = (double)bytes / 1024.0;
        if (kb >= 100.0) {
            snprintf(out, cap, "%.0f KB", kb);
        } else {
            snprintf(out, cap, "%.1f KB", kb);
        }
    } else {
        double mb = (double)bytes / (1024.0 * 1024.0);
        if (mb >= 100.0) {
            snprintf(out, cap, "%.0f MB", mb);
        } else {
            snprintf(out, cap, "%.1f MB", mb);
        }
    }
}

static void join_path(const char *base, const char *name, char *out, size_t cap) {
    if (!base || !base[0] || strcmp(base, "/") == 0) {
        snprintf(out, cap, "/%s", name);
    } else {
        size_t bl = strlen(base);
        if (base[bl - 1] == '/') {
            snprintf(out, cap, "%s%s", base, name);
        } else {
            snprintf(out, cap, "%s/%s", base, name);
        }
    }
}

static void normalize_path(const char *in, char *out, size_t cap) {
    char tmp[MAX_PATH_LEN];
    if (!in || !in[0]) {
        snprintf(out, cap, "/");
        return;
    }
    snprintf(tmp, sizeof(tmp), "%s", in);

    const char *segs[64];
    int nseg = 0;
    char *p = tmp;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        char *start = p;
        while (*p && *p != '/') p++;
        if (*p) *p++ = '\0';

        if (strcmp(start, ".") == 0) {
            continue;
        }
        if (strcmp(start, "..") == 0) {
            if (nseg > 0) nseg--;
            continue;
        }
        if (nseg < 64) segs[nseg++] = start;
    }

    if (nseg == 0) {
        snprintf(out, cap, "/");
        return;
    }

    size_t pos = 0;
    for (int i = 0; i < nseg && pos + 2 < cap; i++) {
        out[pos++] = '/';
        size_t sl = strlen(segs[i]);
        if (pos + sl >= cap) sl = cap - pos - 1;
        memcpy(out + pos, segs[i], sl);
        pos += sl;
    }
    out[pos] = '\0';
}

static int path_parent(const char *path, char *out, size_t cap) {
    char norm[MAX_PATH_LEN];
    normalize_path(path, norm, sizeof(norm));
    if (strcmp(norm, "/") == 0) {
        snprintf(out, cap, "/");
        return 0;
    }
    char *slash = strrchr(norm, '/');
    if (!slash || slash == norm) {
        snprintf(out, cap, "/");
    } else {
        *slash = '\0';
        snprintf(out, cap, "%s", norm);
    }
    return 1;
}

static int is_valid_dir(const char *path) {
    if (!path || !path[0]) return 0;
    if (strcmp(path, "/") == 0) {
        DIR *d = opendir("/");
        if (d) { closedir(d); return 1; }
        return 0;
    }
    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) { closedir(d); return 1; }
    }
    DIR *d = opendir(path);
    if (d) {
        closedir(d);
        return 1;
    }
    return 0;
}

static int entry_cmp(const void *pa, const void *pb) {
    const fs_entry_t *a = (const fs_entry_t *)pa;
    const fs_entry_t *b = (const fs_entry_t *)pb;
    if (a->is_dir != b->is_dir) {
        return b->is_dir - a->is_dir; /* Folders first */
    }
    int c = strcasecmp(a->name, b->name);
    if (c != 0) return c;
    return strcmp(a->name, b->name);
}

static void update_sidebar_selection(fm_state_t *fm) {
    if (strcmp(fm->cwd, "/") == 0) {
        fm->active_sidebar = 0;
    } else if (ends_with_ci(fm->cwd, "/Belgeler") || strcasecmp(fm->cwd, "/belgeler") == 0) {
        fm->active_sidebar = 1;
    } else if (strcasecmp(fm->cwd, "/Indirilenler") == 0 ||
               strcmp(fm->cwd, "/\xc4\xb0ndirilenler") == 0 ||
               strcasecmp(fm->cwd, "/Downloads") == 0) {
        fm->active_sidebar = 2;
    } else if (strcasecmp(fm->cwd, "/Uygulamalar") == 0 ||
               strcasecmp(fm->cwd, "/uygulamalar") == 0 ||
               strcasecmp(fm->cwd, "/apps") == 0) {
        fm->active_sidebar = 3;
    } else {
        fm->active_sidebar = -1;
    }
}

static void free_entries(fm_state_t *fm) {
    free(fm->entries);
    fm->entries = NULL;
    fm->count = 0;
    fm->cap = 0;
    fm->dir_count = 0;
    fm->file_count = 0;
}

static int load_directory(fm_state_t *fm, const char *dir_path) {
    DIR *d = opendir(dir_path);
    if (!d) {
        return -1;
    }

    if (chdir(dir_path) == 0) {
        char got[MAX_PATH_LEN];
        if (getcwd(got, sizeof(got)) != NULL && got[0] == '/') {
            normalize_path(got, fm->cwd, sizeof(fm->cwd));
        } else {
            normalize_path(dir_path, fm->cwd, sizeof(fm->cwd));
        }
    } else {
        normalize_path(dir_path, fm->cwd, sizeof(fm->cwd));
    }

    fm->count = 0;
    fm->dir_count = 0;
    fm->file_count = 0;

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            continue;
        }
        if (fm->count >= fm->cap) {
            int ncap = fm->cap ? fm->cap * 2 : 32;
            fs_entry_t *ne = (fs_entry_t *)realloc(fm->entries, (size_t)ncap * sizeof(fs_entry_t));
            if (!ne) break;
            fm->entries = ne;
            fm->cap = ncap;
        }

        fs_entry_t *e = &fm->entries[fm->count];
        memset(e, 0, sizeof(*e));
        snprintf(e->name, sizeof(e->name), "%s", de->d_name);

        char full[MAX_PATH_LEN];
        join_path(fm->cwd, e->name, full, sizeof(full));

        struct stat st;
        memset(&st, 0, sizeof(st));
        if (stat(full, &st) == 0) {
            e->is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
            e->size = (st.st_size > 0) ? (uint64_t)st.st_size : 0ull;
        } else {
#ifdef DT_DIR
            e->is_dir = (de->d_type == DT_DIR) ? 1 : 0;
#else
            e->is_dir = 0;
#endif
            e->size = 0;
        }

        if (!e->is_dir) {
            e->is_elf = ends_with_ci(e->name, ".elf") || ends_with_ci(e->name, ".wlf");
            e->is_text = is_text_filename(e->name);
            fm->file_count++;
        } else {
            fm->dir_count++;
        }
        fm->count++;
    }
    closedir(d);

    if (fm->count > 1) {
        qsort(fm->entries, (size_t)fm->count, sizeof(fs_entry_t), entry_cmp);
    }

    if (fm->count == 0) {
        fm->selected = -1;
    } else if (fm->selected >= fm->count) {
        fm->selected = fm->count - 1;
    } else if (fm->selected < 0) {
        fm->selected = 0;
    }
    fm->scroll = 0;
    update_sidebar_selection(fm);
    return 0;
}

static void push_history(fm_state_t *fm, const char *path) {
    if (!path || !path[0]) return;
    if (fm->hist_len > 0 && strcmp(fm->history[fm->hist_len - 1], path) == 0) {
        return;
    }
    if (fm->hist_len >= MAX_HIST) {
        memmove(fm->history[0], fm->history[1], (size_t)(MAX_HIST - 1) * MAX_PATH_LEN);
        fm->hist_len = MAX_HIST - 1;
    }
    snprintf(fm->history[fm->hist_len], MAX_PATH_LEN, "%s", path);
    fm->hist_len++;
}

static void navigate_to(fm_state_t *fm, const char *target, int record_hist) {
    char norm[MAX_PATH_LEN];
    normalize_path(target, norm, sizeof(norm));
    if (strcmp(norm, fm->cwd) == 0) {
        load_directory(fm, norm);
        return;
    }

    char prev[MAX_PATH_LEN];
    snprintf(prev, sizeof(prev), "%s", fm->cwd);

    if (load_directory(fm, norm) == 0) {
        if (record_hist && prev[0]) {
            push_history(fm, prev);
        }
        fm->selected = (fm->count > 0) ? 0 : -1;
        fm->scroll = 0;
        fm->path_edit = 0;
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "Dizin a\xc3\xa7\xc4\xb1lamad\xc4\xb1: %.120s", norm);
        set_toast(fm, msg, AUI_COL_RED, 2500);
    }
}

static void navigate_back(fm_state_t *fm) {
    if (fm->hist_len <= 0) {
        set_toast(fm, "Geri ge\xc3\xa7mi\xc5\x9fi bo\xc5\x9f", AUI_COL_TEXT_DIM, 1500);
        return;
    }
    fm->hist_len--;
    char prev[MAX_PATH_LEN];
    snprintf(prev, sizeof(prev), "%s", fm->history[fm->hist_len]);
    if (load_directory(fm, prev) == 0) {
        fm->selected = (fm->count > 0) ? 0 : -1;
        fm->scroll = 0;
        fm->path_edit = 0;
    } else {
        set_toast(fm, "Onceki dizine donulemedi", AUI_COL_RED, 2000);
    }
}

static void navigate_up(fm_state_t *fm) {
    char parent[MAX_PATH_LEN];
    if (!path_parent(fm->cwd, parent, sizeof(parent))) {
        return;
    }
    navigate_to(fm, parent, 1);
}

static void open_sidebar_idx(fm_state_t *fm, int idx) {
    if (idx == 0) {
        navigate_to(fm, "/", 1);
        return;
    }
    if (idx == 1) {
        static const char * const cands[] = {
            "/Belgeler", "/belgeler", "/Documents", "/Users/kullanici/Belgeler", "/Users/admin/Belgeler"
        };
        for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
            if (is_valid_dir(cands[i])) {
                navigate_to(fm, cands[i], 1);
                return;
            }
        }
        /* Scan /Users/<user>/Belgeler if /Users exists */
        DIR *ud = opendir("/Users");
        if (ud) {
            struct dirent *de;
            while ((de = readdir(ud)) != NULL) {
                if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
                char p[MAX_PATH_LEN];
                snprintf(p, sizeof(p), "/Users/%s/Belgeler", de->d_name);
                if (is_valid_dir(p)) {
                    closedir(ud);
                    navigate_to(fm, p, 1);
                    return;
                }
            }
            closedir(ud);
        }
        set_toast(fm, "Belgeler klas\xc3\xb6r\xc3\xbc bulunamad\xc4\xb1", AUI_COL_YELLOW, 2200);
        return;
    }
    if (idx == 2) {
        static const char * const cands[] = {
            "/\xc4\xb0ndirilenler", "/Indirilenler", "/indirilenler", "/Downloads"
        };
        for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
            if (is_valid_dir(cands[i])) {
                navigate_to(fm, cands[i], 1);
                return;
            }
        }
        set_toast(fm, "\xc4\xb0ndirilenler klas\xc3\xb6r\xc3\xbc bulunamad\xc4\xb1", AUI_COL_YELLOW, 2200);
        return;
    }
    if (idx == 3) {
        static const char * const cands[] = {
            "/Uygulamalar", "/uygulamalar", "/apps", "/bin"
        };
        for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
            if (is_valid_dir(cands[i])) {
                navigate_to(fm, cands[i], 1);
                return;
            }
        }
        set_toast(fm, "Uygulamalar klas\xc3\xb6r\xc3\xbc bulunamad\xc4\xb1", AUI_COL_YELLOW, 2200);
    }
}

/* ---- Process Launching ---- */
static void launch_elf_with_arg(fm_state_t *fm, const char *exe_path, const char *arg1) {
    pid_t pid = fork();
    if (pid < 0) {
        set_toast(fm, "S\xc3\xbcre\xc3\xa7 ba\xc5\x9flat\xc4\xb1lamad\xc4\xb1 (fork)", AUI_COL_RED, 2500);
        return;
    }
    if (pid == 0) {
        char *argv_exec[3];
        argv_exec[0] = (char *)(uintptr_t)exe_path;
        argv_exec[1] = (char *)(uintptr_t)arg1;
        argv_exec[2] = NULL;
        char *envp_exec[1] = { NULL };
        execve(exe_path, argv_exec, envp_exec);
        _exit(127);
    }
    char msg[160];
    snprintf(msg, sizeof(msg), "Ba\xc5\x9flat\xc4\xb1ld\xc4\xb1 (PID %d)", (int)pid);
    set_toast(fm, msg, AUI_COL_GREEN, 2000);
}

static void open_selected_entry(fm_state_t *fm) {
    if (fm->selected < 0 || fm->selected >= fm->count) return;
    const fs_entry_t *e = &fm->entries[fm->selected];
    char full[MAX_PATH_LEN];
    join_path(fm->cwd, e->name, full, sizeof(full));

    if (e->is_dir) {
        navigate_to(fm, full, 1);
        return;
    }

    if (e->is_elf) {
        launch_elf_with_arg(fm, full, NULL);
        return;
    }

    if (is_image_filename(e->name)) {
        struct stat st;
        if (stat("/apps/foto.wlf", &st) == 0 && !S_ISDIR(st.st_mode)) {
            launch_elf_with_arg(fm, "/apps/foto.wlf", full);
        } else {
            set_toast(fm, "/apps/foto.wlf bulunamad\xc4\xb1", AUI_COL_YELLOW, 2500);
        }
        return;
    }

    if (e->is_text) {
        struct stat st;
        if (stat("/apps/metin.wlf", &st) == 0 && !S_ISDIR(st.st_mode)) {
            launch_elf_with_arg(fm, "/apps/metin.wlf", full);
        } else {
            set_toast(fm, "/apps/metin.wlf bulunamad\xc4\xb1", AUI_COL_YELLOW, 2500);
        }
        return;
    }

    /* Fallback: if small non-binary file, offer opening with /apps/metin.wlf if present */
    struct stat st;
    if (e->size <= 262144ull && stat("/apps/metin.wlf", &st) == 0 && !S_ISDIR(st.st_mode)) {
        launch_elf_with_arg(fm, "/apps/metin.wlf", full);
    } else {
        set_toast(fm, "Bu dosya t\xc3\xbcr\xc3\xbc i\xc3\xa7in a\xc3\xa7\xc4\xb1" "c\xc4\xb1 yok", AUI_COL_TEXT_DIM, 2000);
    }
}

/* ---- File Mutations ---- */
static void perform_mkdir(fm_state_t *fm, const char *name) {
    if (!name || !name[0]) {
        set_toast(fm, "Klas\xc3\xb6r ad\xc4\xb1 bo\xc5\x9f olamaz", AUI_COL_YELLOW, 2000);
        return;
    }
    if (strchr(name, '/') != NULL || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        set_toast(fm, "Ge\xc3\xa7" "ersiz klas\xc3\xb6r ad\xc4\xb1", AUI_COL_RED, 2200);
        return;
    }
    char full[MAX_PATH_LEN];
    join_path(fm->cwd, name, full, sizeof(full));
    if (mkdir(full, 0755) == 0) {
        load_directory(fm, fm->cwd);
        for (int i = 0; i < fm->count; i++) {
            if (strcmp(fm->entries[i].name, name) == 0) {
                fm->selected = i;
                break;
            }
        }
        set_toast(fm, "Klas\xc3\xb6r olu\xc5\x9fturuldu", AUI_COL_GREEN, 2000);
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "Klas\xc3\xb6r olu\xc5\x9fturulamad\xc4\xb1 (%s)", strerror(errno));
        set_toast(fm, msg, AUI_COL_RED, 2500);
    }
}

static void perform_delete_selected(fm_state_t *fm) {
    if (fm->selected < 0 || fm->selected >= fm->count) return;
    const fs_entry_t *e = &fm->entries[fm->selected];
    char full[MAX_PATH_LEN];
    join_path(fm->cwd, e->name, full, sizeof(full));

    int rc;
    if (e->is_dir) {
        rc = rmdir(full);
    } else {
        rc = unlink(full);
    }

    if (rc == 0) {
        int prev_sel = fm->selected;
        load_directory(fm, fm->cwd);
        if (fm->count > 0) {
            fm->selected = (prev_sel < fm->count) ? prev_sel : (fm->count - 1);
        }
        set_toast(fm, "\xc3\x96\xc4\x9f" "e silindi", AUI_COL_GREEN, 1800);
    } else if (errno == EPERM) {
        set_toast(fm, "Sistem uygulamasi silinemez (korumali)", AUI_COL_RED, 2500);
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "Silinemedi (%s)", strerror(errno));
        set_toast(fm, msg, AUI_COL_RED, 2500);
    }
}

/* ---- Layout ---- */
static fm_layout_t compute_layout(const aui_win_t *win) {
    fm_layout_t L;
    memset(&L, 0, sizeof(L));

    int32_t x = 8;
    int32_t y = 8;
    int32_t bh = 26;

    L.btn_back    = (aui_rect_t){ x, y, 32, bh }; x += 38;
    L.btn_up      = (aui_rect_t){ x, y, 32, bh }; x += 38;
    L.btn_refresh = (aui_rect_t){ x, y, 68, bh }; x += 74;
    L.btn_newdir  = (aui_rect_t){ x, y, 86, bh }; x += 92;
    L.btn_delete  = (aui_rect_t){ x, y, 48, bh }; x += 56;

    int32_t pw = (int32_t)win->w - x - 10;
    if (pw < 80) pw = 80;
    L.path_pill = (aui_rect_t){ x, y, pw, bh };

    int32_t body_h = (int32_t)win->h - TOOLBAR_H - STATUSBAR_H;
    if (body_h < 60) body_h = 60;

    L.sidebar = (aui_rect_t){ 0, TOOLBAR_H, SIDEBAR_W, body_h };
    for (int i = 0; i < 4; i++) {
        L.side_items[i] = (aui_rect_t){ 10, TOOLBAR_H + 34 + i * 36, SIDEBAR_W - 20, 30 };
    }

    int32_t list_x = SIDEBAR_W;
    int32_t list_w = (int32_t)win->w - SIDEBAR_W;
    if (list_w < 120) list_w = 120;

    L.list_hdr  = (aui_rect_t){ list_x, TOOLBAR_H, list_w, HEADER_H };
    int32_t lb_h = body_h - HEADER_H;
    if (lb_h < ROW_H) lb_h = ROW_H;
    L.list_body = (aui_rect_t){ list_x, TOOLBAR_H + HEADER_H, list_w - SCROLLBAR_W, lb_h };
    L.scrollbar = (aui_rect_t){ (int32_t)win->w - SCROLLBAR_W, TOOLBAR_H + HEADER_H, SCROLLBAR_W, lb_h };

    L.vis_rows = lb_h / ROW_H;
    if (L.vis_rows < 1) L.vis_rows = 1;

    int32_t mw = 380;
    int32_t mh = 136;
    int32_t mx = ((int32_t)win->w - mw) / 2;
    int32_t my = ((int32_t)win->h - mh) / 2;
    L.modal_box = (aui_rect_t){ mx, my, mw, mh };
    L.modal_input_rect = (aui_rect_t){ mx + 18, my + 48, mw - 36, 30 };
    L.modal_ok     = (aui_rect_t){ mx + mw - 186, my + mh - 40, 82, 26 };
    L.modal_cancel = (aui_rect_t){ mx + mw - 96,  my + mh - 40, 78, 26 };
    return L;
}

static void ensure_selected_visible(fm_state_t *fm, const fm_layout_t *L) {
    if (fm->selected < 0 || fm->count <= 0) {
        fm->scroll = 0;
        return;
    }
    if (fm->selected < fm->scroll) {
        fm->scroll = fm->selected;
    } else if (fm->selected >= fm->scroll + L->vis_rows) {
        fm->scroll = fm->selected - L->vis_rows + 1;
    }
    int max_scroll = fm->count - L->vis_rows;
    if (max_scroll < 0) max_scroll = 0;
    if (fm->scroll > max_scroll) fm->scroll = max_scroll;
    if (fm->scroll < 0) fm->scroll = 0;
}

/* ---- Rendering ---- */
static void draw_entry_icon(aui_win_t *win, int32_t x, int32_t y, const fs_entry_t *e) {
    if (e->is_dir) {
        /* Mini folder icon */
        aui_fill_rect(win, x, y + 2, 6, 3, AUI_COL_YELLOW);
        aui_fill_round_rect(win, x, y + 4, 14, 10, 2, AUI_COL_YELLOW);
        aui_fill_rect(win, x + 1, y + 6, 12, 2, 0xFFFACC15u);
    } else if (e->is_elf) {
        /* Executable badge */
        aui_fill_round_rect(win, x + 1, y + 1, 12, 13, 2, AUI_COL_SURFACE3);
        aui_draw_round_rect(win, x + 1, y + 1, 12, 13, 2, AUI_COL_GREEN);
        aui_fill_rect(win, x + 5, y + 5, 4, 5, AUI_COL_GREEN);
    } else if (e->is_text) {
        /* Document icon */
        aui_fill_round_rect(win, x + 1, y + 1, 12, 13, 2, AUI_COL_SURFACE3);
        aui_draw_round_rect(win, x + 1, y + 1, 12, 13, 2, AUI_COL_CYAN);
        aui_draw_hline(win, x + 4, y + 5, 6, AUI_COL_CYAN);
        aui_draw_hline(win, x + 4, y + 8, 6, AUI_COL_CYAN);
        aui_draw_hline(win, x + 4, y + 11, 4, AUI_COL_CYAN);
    } else {
        /* Generic file icon */
        aui_fill_round_rect(win, x + 1, y + 1, 12, 13, 2, AUI_COL_SURFACE2);
        aui_draw_round_rect(win, x + 1, y + 1, 12, 13, 2, AUI_COL_TEXT_DIM);
    }
}

static void render_ui(aui_win_t *win, const fm_state_t *fm) {
    const fm_layout_t L = compute_layout(win);
    aui_clear(win, AUI_COL_BG);

    /* Top Toolbar */
    aui_fill_rect(win, 0, 0, (int32_t)win->w, TOOLBAR_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, TOOLBAR_H - 1, (int32_t)win->w, AUI_COL_BORDER);

    int no_modal = (fm->modal == MODAL_NONE);
    aui_draw_button(win, L.btn_back,    "<",
                    0, no_modal && aui_rect_contains(L.btn_back, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_up,      "^",
                    0, no_modal && aui_rect_contains(L.btn_up, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_refresh, "Yenile",
                    0, no_modal && aui_rect_contains(L.btn_refresh, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_newdir,  "+ Klas\xc3\xb6r",
                    0, no_modal && aui_rect_contains(L.btn_newdir, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_delete,  "Sil",
                    0, no_modal && fm->selected >= 0 && aui_rect_contains(L.btn_delete, win->mouse_x, win->mouse_y),
                    AUI_COL_RED);

    /* Path Pill */
    uint32_t pill_bg = fm->path_edit ? AUI_COL_BG : AUI_COL_SURFACE2;
    uint32_t pill_bd = fm->path_edit ? AUI_COL_ACCENT : AUI_COL_BORDER;
    aui_fill_round_rect(win, L.path_pill.x, L.path_pill.y, L.path_pill.w, L.path_pill.h, 5, pill_bg);
    aui_draw_round_rect(win, L.path_pill.x, L.path_pill.y, L.path_pill.w, L.path_pill.h, 5, pill_bd);

    if (fm->path_edit) {
        char pdisp[MAX_PATH_LEN + 8];
        snprintf(pdisp, sizeof(pdisp), "%s_", fm->path_buf);
        aui_draw_text_clipped(win, L.path_pill.x + 10, L.path_pill.y + 5,
                              L.path_pill.w - 20, pdisp, AUI_COL_ACCENT_HI);
    } else {
        aui_draw_text_clipped(win, L.path_pill.x + 10, L.path_pill.y + 5,
                              L.path_pill.w - 20, fm->cwd, AUI_COL_TEXT);
    }

    /* Left Sidebar */
    aui_fill_rect(win, L.sidebar.x, L.sidebar.y, L.sidebar.w, L.sidebar.h, AUI_COL_SURFACE);
    aui_draw_vline(win, L.sidebar.x + L.sidebar.w - 1, L.sidebar.y, L.sidebar.h, AUI_COL_BORDER);
    aui_draw_text(win, 14, TOOLBAR_H + 12, "KONUMLAR", AUI_COL_TEXT_MUTED);

    for (int i = 0; i < 4; i++) {
        aui_rect_t r = L.side_items[i];
        int active = (fm->active_sidebar == i);
        int hovered = no_modal && aui_rect_contains(r, win->mouse_x, win->mouse_y);
        uint32_t bg = active ? AUI_COL_ACCENT_BG : (hovered ? AUI_COL_SURFACE2 : AUI_COL_SURFACE);
        uint32_t bd = active ? AUI_COL_ACCENT : (hovered ? AUI_COL_BORDER : AUI_COL_SURFACE);
        aui_fill_round_rect(win, r.x, r.y, r.w, r.h, 6, bg);
        if (active || hovered) {
            aui_draw_round_rect(win, r.x, r.y, r.w, r.h, 6, bd);
        }
        if (active) {
            aui_fill_rect(win, r.x + 2, r.y + 6, 3, r.h - 12, AUI_COL_ACCENT);
        }
        uint32_t dot_col = (i == 0) ? AUI_COL_ACCENT_HI :
                           (i == 1) ? AUI_COL_YELLOW :
                           (i == 2) ? AUI_COL_CYAN : AUI_COL_GREEN;
        aui_fill_round_rect(win, r.x + 10, r.y + 11, 8, 8, 2, dot_col);
        aui_draw_text_clipped(win, r.x + 25, r.y + 7, r.w - 30, s_sidebar_labels[i],
                              active ? AUI_COL_WHITE : AUI_COL_TEXT);
    }

    /* Sidebar footer hint */
    if (L.sidebar.h > 260) {
        int32_t hy = L.sidebar.y + L.sidebar.h - 50;
        aui_draw_hline(win, 12, hy - 10, SIDEBAR_W - 24, AUI_COL_BORDER);
        aui_draw_text(win, 14, hy, "POSIX VFS", AUI_COL_TEXT_MUTED);
        aui_draw_text(win, 14, hy + 18, "Enter: A\xc3\xa7", AUI_COL_TEXT_DIM);
    }

    /* File List Column Header */
    aui_fill_rect(win, L.list_hdr.x, L.list_hdr.y, L.list_hdr.w, L.list_hdr.h, AUI_COL_SURFACE);
    aui_draw_hline(win, L.list_hdr.x, L.list_hdr.y + L.list_hdr.h - 1, L.list_hdr.w, AUI_COL_BORDER);

    int32_t col_name_x = L.list_body.x + 36;
    int32_t col_size_w = 96;
    int32_t col_type_w = 104;
    int32_t col_size_x = L.list_body.x + L.list_body.w - col_size_w - 8;
    int32_t col_type_x = col_size_x - col_type_w;
    if (col_type_x < col_name_x + 80) col_type_x = col_name_x + 80;

    aui_draw_text(win, col_name_x, L.list_hdr.y + 5, "Ad", AUI_COL_TEXT_DIM);
    aui_draw_text(win, col_type_x, L.list_hdr.y + 5, "T\xc3\xbcr", AUI_COL_TEXT_DIM);
    aui_draw_text(win, col_size_x + 12, L.list_hdr.y + 5, "Boyut", AUI_COL_TEXT_DIM);

    /* File List Rows */
    if (fm->count == 0) {
        aui_draw_text(win, L.list_body.x + 24, L.list_body.y + 24,
                      "Bu klas\xc3\xb6r bo\xc5\x9f.", AUI_COL_TEXT_MUTED);
    } else {
        for (int row = 0; row < L.vis_rows; row++) {
            int idx = fm->scroll + row;
            if (idx >= fm->count) break;
            const fs_entry_t *e = &fm->entries[idx];
            int32_t ry = L.list_body.y + row * ROW_H;
            aui_rect_t rr = { L.list_body.x, ry, L.list_body.w, ROW_H };

            int is_sel = (idx == fm->selected);
            int is_hov = no_modal && aui_rect_contains(rr, win->mouse_x, win->mouse_y);

            if (is_sel) {
                aui_fill_rect(win, rr.x, rr.y, rr.w, rr.h, AUI_COL_ACCENT_BG);
                aui_fill_rect(win, rr.x, rr.y, 3, rr.h, AUI_COL_ACCENT);
            } else if (is_hov) {
                aui_fill_rect(win, rr.x, rr.y, rr.w, rr.h, AUI_COL_SURFACE2);
            } else if ((row & 1) != 0) {
                aui_fill_rect(win, rr.x, rr.y, rr.w, rr.h, 0xFF11161Eu);
            }

            draw_entry_icon(win, rr.x + 12, ry + 5, e);

            int32_t name_max_w = col_type_x - col_name_x - 10;
            if (name_max_w < 32) name_max_w = 32;
            uint32_t name_col = is_sel ? AUI_COL_WHITE :
                                (e->is_dir ? AUI_COL_TEXT :
                                (e->is_elf ? AUI_COL_GREEN : AUI_COL_TEXT));
            aui_draw_text_clipped(win, col_name_x, ry + 4, name_max_w, e->name, name_col);

            const char *type_s = e->is_dir ? "Klas\xc3\xb6r" :
                                 (e->is_elf ? "Uygulama" :
                                 (e->is_text ? "Metin" : "Dosya"));
            uint32_t type_col = e->is_dir ? AUI_COL_YELLOW :
                                (e->is_elf ? AUI_COL_GREEN : AUI_COL_TEXT_DIM);
            aui_draw_text_clipped(win, col_type_x, ry + 4, col_type_w - 8, type_s, type_col);

            char size_s[32];
            if (e->is_dir) {
                snprintf(size_s, sizeof(size_s), "<DIR>");
            } else {
                fmt_size(e->size, size_s, sizeof(size_s));
            }
            int32_t sw = (int32_t)aui_utf8_cols(size_s) * AUI_FONT_W;
            int32_t sx = L.list_body.x + L.list_body.w - sw - 12;
            if (sx < col_size_x) sx = col_size_x;
            aui_draw_text_clipped(win, sx, ry + 4, col_size_w, size_s,
                                  is_sel ? AUI_COL_ACCENT_HI : AUI_COL_TEXT_DIM);
        }
    }

    /* Scrollbar */
    aui_fill_rect(win, L.scrollbar.x, L.scrollbar.y, L.scrollbar.w, L.scrollbar.h, AUI_COL_SURFACE);
    if (fm->count > L.vis_rows) {
        int32_t track_h = L.scrollbar.h;
        int32_t thumb_h = (track_h * L.vis_rows) / fm->count;
        if (thumb_h < 20) thumb_h = 20;
        if (thumb_h > track_h) thumb_h = track_h;
        int max_scroll = fm->count - L.vis_rows;
        int32_t thumb_y = L.scrollbar.y + ((track_h - thumb_h) * fm->scroll) / max_scroll;
        aui_fill_round_rect(win, L.scrollbar.x + 2, thumb_y + 1, L.scrollbar.w - 4, thumb_h - 2, 3,
                            AUI_COL_BORDER);
    }

    /* Status Bar */
    int32_t sy = (int32_t)win->h - STATUSBAR_H;
    aui_fill_rect(win, 0, sy, (int32_t)win->w, STATUSBAR_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, sy, (int32_t)win->w, AUI_COL_BORDER);

    char st_left[384];
    uint32_t st_col = AUI_COL_TEXT_DIM;
    if (fm->toast[0] && aui_now_ms() < fm->toast_until_ms) {
        snprintf(st_left, sizeof(st_left), "%s", fm->toast);
        st_col = fm->toast_col;
    } else if (fm->selected >= 0 && fm->selected < fm->count) {
        const fs_entry_t *se = &fm->entries[fm->selected];
        if (se->is_dir) {
            snprintf(st_left, sizeof(st_left),
                     "%d \xc3\xb6\xc4\x9f" "e (%d klas\xc3\xb6r, %d dosya)  |  Se\xc3\xa7ili: %.128s (Klas\xc3\xb6r)",
                     fm->count, fm->dir_count, fm->file_count, se->name);
        } else {
            char sz[32];
            fmt_size(se->size, sz, sizeof(sz));
            snprintf(st_left, sizeof(st_left),
                     "%d \xc3\xb6\xc4\x9f" "e (%d klas\xc3\xb6r, %d dosya)  |  Se\xc3\xa7ili: %.128s (%s)",
                     fm->count, fm->dir_count, fm->file_count, se->name, sz);
        }
    } else {
        snprintf(st_left, sizeof(st_left),
                 "%d \xc3\xb6\xc4\x9f" "e (%d klas\xc3\xb6r, %d dosya)",
                 fm->count, fm->dir_count, fm->file_count);
    }
    aui_draw_text_clipped(win, 10, sy + 5, (int32_t)win->w - 110, st_left, st_col);

    const char *st_right = "Ring-3 CR3";
    int32_t rw = (int32_t)aui_utf8_cols(st_right) * AUI_FONT_W;
    aui_draw_text(win, (int32_t)win->w - rw - 10, sy + 5, st_right, AUI_COL_ACCENT_HI);

    /* Modal Dialog Overlay */
    if (fm->modal != MODAL_NONE) {
        aui_fill_rect_alpha(win, 0, 0, (int32_t)win->w, (int32_t)win->h, 0xFF000000u, 140);
        aui_fill_round_rect(win, L.modal_box.x, L.modal_box.y, L.modal_box.w, L.modal_box.h, 8, AUI_COL_SURFACE);
        aui_draw_round_rect(win, L.modal_box.x, L.modal_box.y, L.modal_box.w, L.modal_box.h, 8, AUI_COL_BORDER);

        if (fm->modal == MODAL_NEW_FOLDER) {
            aui_draw_text(win, L.modal_box.x + 18, L.modal_box.y + 16,
                          "Yeni Klas\xc3\xb6r Olu\xc5\x9ftur", AUI_COL_TEXT);

            aui_fill_round_rect(win, L.modal_input_rect.x, L.modal_input_rect.y,
                                L.modal_input_rect.w, L.modal_input_rect.h, 5, AUI_COL_BG);
            aui_draw_round_rect(win, L.modal_input_rect.x, L.modal_input_rect.y,
                                L.modal_input_rect.w, L.modal_input_rect.h, 5, AUI_COL_ACCENT);

            char mbuf[140];
            snprintf(mbuf, sizeof(mbuf), "%s_", fm->modal_input);
            aui_draw_text_clipped(win, L.modal_input_rect.x + 10, L.modal_input_rect.y + 7,
                                  L.modal_input_rect.w - 20, mbuf, AUI_COL_TEXT);

            aui_draw_button(win, L.modal_ok, "Olu\xc5\x9ftur", 1,
                            aui_rect_contains(L.modal_ok, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
            aui_draw_button(win, L.modal_cancel, "\xc4\xb0ptal", 0,
                            aui_rect_contains(L.modal_cancel, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
        } else if (fm->modal == MODAL_CONFIRM_DELETE && fm->selected >= 0 && fm->selected < fm->count) {
            const fs_entry_t *se = &fm->entries[fm->selected];
            aui_draw_text(win, L.modal_box.x + 18, L.modal_box.y + 16,
                          "Silme Onay\xc4\xb1", AUI_COL_RED);

            char q[280];
            snprintf(q, sizeof(q), "'%s' silinsin mi?", se->name);
            aui_draw_text_clipped(win, L.modal_box.x + 18, L.modal_box.y + 52,
                                  L.modal_box.w - 36, q, AUI_COL_TEXT);

            aui_draw_button(win, L.modal_ok, "Sil", 1,
                            aui_rect_contains(L.modal_ok, win->mouse_x, win->mouse_y), AUI_COL_RED);
            aui_draw_button(win, L.modal_cancel, "\xc4\xb0ptal", 0,
                            aui_rect_contains(L.modal_cancel, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
        }
    }
}

/* ---- Input Handlers ---- */
static void handle_text_input_key(char *buf, size_t *len, size_t cap, uint32_t key) {
    if (key == AUI_KEY_BACKSPACE) {
        if (*len > 0) {
            size_t i = *len - 1;
            while (i > 0 && (((unsigned char)buf[i]) & 0xC0u) == 0x80u) {
                i--;
            }
            *len = i;
            buf[*len] = '\0';
        }
        return;
    }
    if ((key >= 0x20u && key <= 0x7Eu) || (key >= 0x80u && key <= 0x10FFFFu)) {
        char u8[5];
        size_t ulen = aui_utf8_encode(key, u8);
        if (*len + ulen < cap) {
            memcpy(buf + *len, u8, ulen);
            *len += ulen;
            buf[*len] = '\0';
        }
    }
}

static void handle_key(fm_state_t *fm, aui_win_t *win, uint32_t key, uint32_t mods) {
    const fm_layout_t L = compute_layout(win);

    if (fm->modal == MODAL_NEW_FOLDER) {
        if (key == AUI_KEY_ESC) {
            fm->modal = MODAL_NONE;
            return;
        }
        if (key == AUI_KEY_ENTER || key == AUI_KEY_CR) {
            char name[128];
            snprintf(name, sizeof(name), "%s", fm->modal_input);
            fm->modal = MODAL_NONE;
            perform_mkdir(fm, name);
            return;
        }
        handle_text_input_key(fm->modal_input, &fm->modal_len, sizeof(fm->modal_input), key);
        return;
    }

    if (fm->modal == MODAL_CONFIRM_DELETE) {
        if (key == AUI_KEY_ESC) {
            fm->modal = MODAL_NONE;
            return;
        }
        if (key == AUI_KEY_ENTER || key == AUI_KEY_CR) {
            fm->modal = MODAL_NONE;
            perform_delete_selected(fm);
            return;
        }
        return;
    }

    if (fm->path_edit) {
        if (key == AUI_KEY_ESC) {
            fm->path_edit = 0;
            return;
        }
        if (key == AUI_KEY_ENTER || key == AUI_KEY_CR) {
            fm->path_edit = 0;
            if (fm->path_buf[0]) {
                navigate_to(fm, fm->path_buf, 1);
            }
            return;
        }
        handle_text_input_key(fm->path_buf, &fm->path_len, sizeof(fm->path_buf), key);
        return;
    }

    if (mods & ARCTIAN_MOD_CTRL) {
        uint32_t low = (key >= 'A' && key <= 'Z') ? (key + 32u) : key;
        if (low == 'q' || low == 17u) {
            win->open = 0;
            return;
        }
        if (low == 'r' || low == 18u) {
            load_directory(fm, fm->cwd);
            return;
        }
        if (low == 'l' || low == 12u) {
            fm->path_edit = 1;
            snprintf(fm->path_buf, sizeof(fm->path_buf), "%s", fm->cwd);
            fm->path_len = strlen(fm->path_buf);
            return;
        }
        if (low == 'n' || low == 14u) {
            fm->modal = MODAL_NEW_FOLDER;
            fm->modal_input[0] = '\0';
            fm->modal_len = 0;
            return;
        }
    }

    if ((mods & ARCTIAN_MOD_ALT) && key == AUI_KEY_LEFT) {
        navigate_back(fm);
        return;
    }

    switch (key) {
        case AUI_KEY_UP:
            if (fm->count > 0) {
                if (fm->selected > 0) fm->selected--;
                else fm->selected = 0;
                ensure_selected_visible(fm, &L);
            }
            break;

        case AUI_KEY_DOWN:
            if (fm->count > 0) {
                if (fm->selected + 1 < fm->count) fm->selected++;
                else if (fm->selected < 0) fm->selected = 0;
                ensure_selected_visible(fm, &L);
            }
            break;

        case AUI_KEY_HOME:
            if (fm->count > 0) {
                fm->selected = 0;
                ensure_selected_visible(fm, &L);
            }
            break;

        case AUI_KEY_END:
            if (fm->count > 0) {
                fm->selected = fm->count - 1;
                ensure_selected_visible(fm, &L);
            }
            break;

        case AUI_KEY_ENTER:
        case AUI_KEY_CR:
            open_selected_entry(fm);
            break;

        case AUI_KEY_BACKSPACE:
            navigate_up(fm);
            break;

        case AUI_KEY_DEL:
            if (fm->selected >= 0 && fm->selected < fm->count) {
                fm->modal = MODAL_CONFIRM_DELETE;
            }
            break;

        default:
            break;
    }
}

static void handle_mouse_down(fm_state_t *fm, aui_win_t *win, int32_t mx, int32_t my, int32_t btn) {
    if (btn != 1) return;
    const fm_layout_t L = compute_layout(win);

    if (fm->modal != MODAL_NONE) {
        if (aui_rect_contains(L.modal_ok, mx, my)) {
            if (fm->modal == MODAL_NEW_FOLDER) {
                char name[128];
                snprintf(name, sizeof(name), "%s", fm->modal_input);
                fm->modal = MODAL_NONE;
                perform_mkdir(fm, name);
            } else if (fm->modal == MODAL_CONFIRM_DELETE) {
                fm->modal = MODAL_NONE;
                perform_delete_selected(fm);
            }
        } else if (aui_rect_contains(L.modal_cancel, mx, my) ||
                   !aui_rect_contains(L.modal_box, mx, my)) {
            fm->modal = MODAL_NONE;
        }
        return;
    }

    if (aui_rect_contains(L.btn_back, mx, my)) {
        fm->path_edit = 0;
        navigate_back(fm);
        return;
    }
    if (aui_rect_contains(L.btn_up, mx, my)) {
        fm->path_edit = 0;
        navigate_up(fm);
        return;
    }
    if (aui_rect_contains(L.btn_refresh, mx, my)) {
        fm->path_edit = 0;
        load_directory(fm, fm->cwd);
        set_toast(fm, "Yenilendi", AUI_COL_ACCENT_HI, 1200);
        return;
    }
    if (aui_rect_contains(L.btn_newdir, mx, my)) {
        fm->path_edit = 0;
        fm->modal = MODAL_NEW_FOLDER;
        fm->modal_input[0] = '\0';
        fm->modal_len = 0;
        return;
    }
    if (aui_rect_contains(L.btn_delete, mx, my)) {
        fm->path_edit = 0;
        if (fm->selected >= 0 && fm->selected < fm->count) {
            fm->modal = MODAL_CONFIRM_DELETE;
        } else {
            set_toast(fm, "\xc3\x96nce silinecek \xc3\xb6\xc4\x9f" "e se\xc3\xa7in", AUI_COL_YELLOW, 1800);
        }
        return;
    }
    if (aui_rect_contains(L.path_pill, mx, my)) {
        fm->path_edit = 1;
        snprintf(fm->path_buf, sizeof(fm->path_buf), "%s", fm->cwd);
        fm->path_len = strlen(fm->path_buf);
        return;
    }

    fm->path_edit = 0;

    for (int i = 0; i < 4; i++) {
        if (aui_rect_contains(L.side_items[i], mx, my)) {
            open_sidebar_idx(fm, i);
            return;
        }
    }

    if (aui_rect_contains(L.list_body, mx, my)) {
        int rel_y = my - L.list_body.y;
        int row = fm->scroll + rel_y / ROW_H;
        if (row >= 0 && row < fm->count) {
            uint64_t now = aui_now_ms();
            int dx = mx - fm->last_click_x;
            int dy = my - fm->last_click_y;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;

            int is_dbl = (row == fm->last_click_idx &&
                          (now - fm->last_click_ms) <= 400ull &&
                          dx <= 6 && dy <= 6);

            fm->selected = row;
            fm->last_click_ms = now;
            fm->last_click_idx = row;
            fm->last_click_x = mx;
            fm->last_click_y = my;

            if (is_dbl) {
                fm->last_click_idx = -1;
                open_selected_entry(fm);
            }
        }
    }
}

int main(int argc, char **argv) {
    aui_win_t win;
    if (aui_open(&win, "Dosya Y\xc3\xb6neticisi (Ring-3)", WIN_W, WIN_H) < 0) {
        fprintf(stderr, "[filemanager_r3] aui_open failed\n");
        return 1;
    }

    fm_state_t fm;
    memset(&fm, 0, sizeof(fm));
    fm.selected = -1;
    fm.active_sidebar = -1;
    fm.last_click_idx = -1;

    const char *start_dir = "/";
    if (argc > 1 && argv[1] && argv[1][0] && is_valid_dir(argv[1])) {
        start_dir = argv[1];
    } else {
        char got[MAX_PATH_LEN];
        if (getcwd(got, sizeof(got)) != NULL && got[0] == '/' && is_valid_dir(got)) {
            start_dir = "/";
        }
    }

    if (load_directory(&fm, start_dir) != 0) {
        snprintf(fm.cwd, sizeof(fm.cwd), "/");
        set_toast(&fm, "K\xc3\xb6k dizin a\xc3\xa7\xc4\xb1lamad\xc4\xb1", AUI_COL_RED, 3000);
    } else {
        set_toast(&fm, "Haz\xc4\xb1r (Ring-3 izole CR3)", AUI_COL_ACCENT_HI, 2200);
    }

    render_ui(&win, &fm);
    aui_present(&win);

    while (win.open) {
        /* Reap any exited child processes launched via fork/execve */
        while (waitpid(-1, NULL, WNOHANG) > 0) {
        }

        arctian_gfx_event_t ev;
        int rc = aui_poll(&win, &ev, 32);
        int need_redraw = 0;

        if (rc > 0) {
            for (int n = 0; n < 32; n++) {
                switch (ev.type) {
                    case ARCTIAN_EV_RESIZE:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_MOVE:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_DOWN:
                        handle_mouse_down(&fm, &win, ev.x, ev.y, ev.delta);
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_WHEEL:
                        if (fm.modal == MODAL_NONE) {
                            fm_layout_t L = compute_layout(&win);
                            int max_s = fm.count - L.vis_rows;
                            if (max_s < 0) max_s = 0;
                            if (ev.delta > 0) {
                                fm.scroll -= 3;
                                if (fm.scroll < 0) fm.scroll = 0;
                            } else if (ev.delta < 0) {
                                fm.scroll += 3;
                                if (fm.scroll > max_s) fm.scroll = max_s;
                            }
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_KEY_DOWN:
                        handle_key(&fm, &win, ev.key, ev.mods);
                        need_redraw = 1;
                        break;

                    default:
                        break;
                }
                if (!win.open) break;
                if (aui_poll(&win, &ev, 0) <= 0) break;
            }
        }

        if (fm.toast[0] && aui_now_ms() >= fm.toast_until_ms) {
            fm.toast[0] = '\0';
            need_redraw = 1;
        }

        if (win.open && need_redraw) {
            render_ui(&win, &fm);
            aui_present(&win);
        }
    }

    aui_close(&win);
    free_entries(&fm);
    return 0;
}
