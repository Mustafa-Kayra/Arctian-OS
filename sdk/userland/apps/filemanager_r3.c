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

#define WIN_W        920
#define WIN_H        560
#define TOOLBAR_H    46
#define STATUSBAR_H  28
#define SIDEBAR_W    186
#define HEADER_H     28
#define ROW_H        28
#define SCROLLBAR_W  10
#define MAX_PATH_LEN 512
#define MAX_HIST     64
#define MAX_CRUMBS   16
#define SIDE_ITEMS   6

/* Modern Dark Slate / Sky / Indigo Palette (XRGB8888) */
#define FM_COL_BG          0xFF0B0F17u
#define FM_COL_SURFACE     0xFF111622u
#define FM_COL_SURFACE2    0xFF171E2Eu
#define FM_COL_SURFACE3    0xFF1F293Du
#define FM_COL_BORDER      0xFF232D42u
#define FM_COL_BORDER_HI   0xFF334155u
#define FM_COL_SIDE_ACT    0xFF1E293Bu
#define FM_COL_ROW_HOV     0xFF1A2130u
#define FM_COL_ROW_SEL     0xFF1E2D45u
#define FM_COL_ROW_ALT     0xFF0E131Du

#define FM_COL_TEXT        0xFFF1F5F9u
#define FM_COL_TEXT_DIM    0xFF94A3B8u
#define FM_COL_TEXT_MUTED  0xFF64748Bu

#define FM_COL_SKY         0xFF38BDF8u
#define FM_COL_TEAL        0xFF2DD4BFu
#define FM_COL_INDIGO      0xFF818CF8u
#define FM_COL_EMERALD     0xFF34D399u
#define FM_COL_ROSE        0xFFFB7185u
#define FM_COL_AMBER       0xFFFBBF24u
#define FM_COL_SLATE       0xFF94A3B8u
#define FM_COL_RED         0xFFEF4444u

typedef enum {
    MODAL_NONE = 0,
    MODAL_NEW_FOLDER,
    MODAL_CONFIRM_DELETE
} modal_kind_t;

typedef enum {
    FK_DIR = 0,
    FK_APP,
    FK_IMAGE,
    FK_AUDIO,
    FK_CODE_TEXT,
    FK_OTHER
} file_kind_t;

typedef struct {
    char        name[256];
    file_kind_t kind;
    int         is_dir;
    int         is_protected;
    uint64_t    size;
} fs_entry_t;

typedef struct {
    char       label[64];
    char       path[MAX_PATH_LEN];
    aui_rect_t rect;
} fm_crumb_t;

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
    int         sort_col;   /* 0=name, 1=type, 2=size */
    int         sort_desc;

    /* Resolved sidebar locations */
    char        side_paths[SIDE_ITEMS][MAX_PATH_LEN];
    int         side_present[SIDE_ITEMS];

    /* Path bar inline edit */
    int         path_edit;
    char        path_buf[MAX_PATH_LEN];
    size_t      path_len;

    /* Modal dialog */
    modal_kind_t modal;
    char         modal_input[128];
    size_t       modal_len;

    /* Scrollbar drag */
    int         sb_dragging;
    int32_t     sb_drag_offset;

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
    aui_rect_t path_pill;
    aui_rect_t btn_newdir;
    aui_rect_t btn_refresh;
    aui_rect_t btn_delete;

    aui_rect_t sidebar;
    aui_rect_t side_items[SIDE_ITEMS];

    aui_rect_t list_hdr;
    aui_rect_t hdr_name;
    aui_rect_t hdr_type;
    aui_rect_t hdr_size;
    aui_rect_t list_body;
    aui_rect_t scrollbar;
    int        vis_rows;

    /* Breadcrumbs inside path_pill */
    fm_crumb_t crumbs[MAX_CRUMBS];
    int        crumb_count;

    /* Modal rects */
    aui_rect_t modal_box;
    aui_rect_t modal_input_rect;
    aui_rect_t modal_ok;
    aui_rect_t modal_cancel;
} fm_layout_t;

static const char * const s_sidebar_labels[SIDE_ITEMS] = {
    "Ana Dizin /",
    "Masa\xc3\xbcst\xc3\xbc",
    "Belgeler",
    "\xc4\xb0ndirilenler",
    "Uygulamalar",
    "\xc3\x87\xc3\xb6p Kutusu"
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

static int is_image_filename(const char *name) {
    static const char * const exts[] = {
        ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".tga", ".ppm"
    };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        if (ends_with_ci(name, exts[i])) return 1;
    }
    return 0;
}

static int is_audio_filename(const char *name) {
    return ends_with_ci(name, ".mp3") || ends_with_ci(name, ".wav");
}

static int is_app_filename(const char *name) {
    return ends_with_ci(name, ".wlf") || ends_with_ci(name, ".elf");
}

static int is_text_filename(const char *name) {
    static const char * const exts[] = {
        ".c", ".h", ".cpp", ".hpp", ".cc", ".py", ".lua",
        ".txt", ".md", ".sh", ".conf", ".cfg", ".ini",
        ".json", ".log", ".csv", ".asm", ".s", ".rs",
        ".toml", ".yaml", ".yml", ".xml", ".html", ".css",
        ".js", ".mk", ".sql"
    };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        if (ends_with_ci(name, exts[i])) return 1;
    }
    return strcasecmp(name, "Makefile") == 0 ||
           strcasecmp(name, "README") == 0 ||
           strcasecmp(name, "LICENSE") == 0;
}

static file_kind_t classify_entry(const char *name, int is_dir) {
    if (is_dir) return FK_DIR;
    if (is_app_filename(name)) return FK_APP;
    if (is_image_filename(name)) return FK_IMAGE;
    if (is_audio_filename(name)) return FK_AUDIO;
    if (is_text_filename(name)) return FK_CODE_TEXT;
    return FK_OTHER;
}

static const char *kind_label(file_kind_t kind) {
    switch (kind) {
        case FK_DIR:       return "Klas\xc3\xb6r";
        case FK_APP:       return "Uygulama";
        case FK_IMAGE:     return "G\xc3\xb6rsel";
        case FK_AUDIO:     return "Ses";
        case FK_CODE_TEXT: return "Metin / Kod";
        default:           return "Dosya";
    }
}

static uint32_t kind_color(file_kind_t kind) {
    switch (kind) {
        case FK_DIR:       return FM_COL_SKY;
        case FK_APP:       return FM_COL_INDIGO;
        case FK_IMAGE:     return FM_COL_EMERALD;
        case FK_AUDIO:     return FM_COL_ROSE;
        case FK_CODE_TEXT: return FM_COL_SLATE;
        default:           return FM_COL_TEXT_MUTED;
    }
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

static int find_first_dir(const char * const *cands, size_t count, const char *user_sub,
                          char *out, size_t cap) {
    for (size_t i = 0; i < count; i++) {
        if (is_valid_dir(cands[i])) {
            snprintf(out, cap, "%s", cands[i]);
            return 1;
        }
    }
    if (user_sub && user_sub[0]) {
        DIR *ud = opendir("/Users");
        if (ud) {
            struct dirent *de;
            while ((de = readdir(ud)) != NULL) {
                if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
                char p[MAX_PATH_LEN];
                snprintf(p, sizeof(p), "/Users/%s/%s", de->d_name, user_sub);
                if (is_valid_dir(p)) {
                    closedir(ud);
                    snprintf(out, cap, "%s", p);
                    return 1;
                }
            }
            closedir(ud);
        }
    }
    return 0;
}

static void resolve_sidebar_paths(fm_state_t *fm) {
    static const char * const desktop_cands[] = {
        "/masaustu", "/Masa\xc3\xbcst\xc3\xbc", "/Masaustu", "/Desktop"
    };
    static const char * const docs_cands[] = {
        "/belgeler", "/Belgeler", "/Documents"
    };
    static const char * const dl_cands[] = {
        "/indirilenler", "/\xc4\xb0ndirilenler", "/Indirilenler", "/Downloads"
    };
    static const char * const apps_cands[] = {
        "/apps", "/Uygulamalar", "/uygulamalar", "/bin"
    };
    static const char * const trash_cands[] = {
        "/Cop", "/cop", "/\xc3\x87\xc3\xb6p", "/Trash", "/.Trash"
    };

    memset(fm->side_present, 0, sizeof(fm->side_present));
    for (int i = 0; i < SIDE_ITEMS; i++) {
        fm->side_paths[i][0] = '\0';
    }

    snprintf(fm->side_paths[0], MAX_PATH_LEN, "/");
    fm->side_present[0] = 1;

    fm->side_present[1] = find_first_dir(
        desktop_cands, sizeof(desktop_cands) / sizeof(desktop_cands[0]),
        "Masa\xc3\xbcst\xc3\xbc", fm->side_paths[1], MAX_PATH_LEN);

    fm->side_present[2] = find_first_dir(
        docs_cands, sizeof(docs_cands) / sizeof(docs_cands[0]),
        "Belgeler", fm->side_paths[2], MAX_PATH_LEN);

    fm->side_present[3] = find_first_dir(
        dl_cands, sizeof(dl_cands) / sizeof(dl_cands[0]),
        "Downloads", fm->side_paths[3], MAX_PATH_LEN);

    fm->side_present[4] = find_first_dir(
        apps_cands, sizeof(apps_cands) / sizeof(apps_cands[0]),
        NULL, fm->side_paths[4], MAX_PATH_LEN);

    fm->side_present[5] = find_first_dir(
        trash_cands, sizeof(trash_cands) / sizeof(trash_cands[0]),
        NULL, fm->side_paths[5], MAX_PATH_LEN);
}

static void update_sidebar_selection(fm_state_t *fm) {
    fm->active_sidebar = -1;
    if (strcmp(fm->cwd, "/") == 0) {
        fm->active_sidebar = 0;
        return;
    }
    for (int i = 1; i < SIDE_ITEMS; i++) {
        if (fm->side_paths[i][0] && strcasecmp(fm->cwd, fm->side_paths[i]) == 0) {
            fm->active_sidebar = i;
            return;
        }
    }
    if (ends_with_ci(fm->cwd, "/masaustu") || ends_with_ci(fm->cwd, "/Masa\xc3\xbcst\xc3\xbc") ||
        strcasecmp(fm->cwd, "/Desktop") == 0) {
        fm->active_sidebar = 1;
    } else if (ends_with_ci(fm->cwd, "/Belgeler") || strcasecmp(fm->cwd, "/belgeler") == 0 ||
               strcasecmp(fm->cwd, "/Documents") == 0) {
        fm->active_sidebar = 2;
    } else if (strcasecmp(fm->cwd, "/indirilenler") == 0 || strcasecmp(fm->cwd, "/Indirilenler") == 0 ||
               strcmp(fm->cwd, "/\xc4\xb0ndirilenler") == 0 || strcasecmp(fm->cwd, "/Downloads") == 0) {
        fm->active_sidebar = 3;
    } else if (strcasecmp(fm->cwd, "/apps") == 0 || strcasecmp(fm->cwd, "/Uygulamalar") == 0 ||
               strcasecmp(fm->cwd, "/uygulamalar") == 0) {
        fm->active_sidebar = 4;
    } else if (fm->side_present[5] &&
               (strcasecmp(fm->cwd, "/Cop") == 0 || strcasecmp(fm->cwd, "/Trash") == 0 ||
                strcmp(fm->cwd, "/\xc3\x87\xc3\xb6p") == 0)) {
        fm->active_sidebar = 5;
    }
}

static fm_state_t *g_sort_fm = NULL;

static int entry_cmp(const void *pa, const void *pb) {
    const fs_entry_t *a = (const fs_entry_t *)pa;
    const fs_entry_t *b = (const fs_entry_t *)pb;
    if (a->is_dir != b->is_dir) {
        return b->is_dir - a->is_dir; /* Folders first */
    }
    int col = g_sort_fm ? g_sort_fm->sort_col : 0;
    int desc = g_sort_fm ? g_sort_fm->sort_desc : 0;
    int res = 0;
    if (col == 1) {
        if (a->kind != b->kind) {
            res = (int)a->kind - (int)b->kind;
        }
    } else if (col == 2) {
        if (a->size < b->size) res = -1;
        else if (a->size > b->size) res = 1;
    }
    if (res == 0) {
        res = strcasecmp(a->name, b->name);
        if (res == 0) res = strcmp(a->name, b->name);
    }
    return desc ? -res : res;
}

static void sort_entries(fm_state_t *fm) {
    if (fm->count > 1) {
        g_sort_fm = fm;
        qsort(fm->entries, (size_t)fm->count, sizeof(fs_entry_t), entry_cmp);
        g_sort_fm = NULL;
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

    resolve_sidebar_paths(fm);

    int in_apps = (strcasecmp(fm->cwd, "/apps") == 0 ||
                   strcasecmp(fm->cwd, "/Uygulamalar") == 0 ||
                   strcasecmp(fm->cwd, "/uygulamalar") == 0);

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
        int stat_ok = (stat(full, &st) == 0);
        if (stat_ok) {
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

        e->kind = classify_entry(e->name, e->is_dir);
        if (!e->is_dir) {
            if ((in_apps && ends_with_ci(e->name, ".wlf")) ||
                (stat_ok && !(st.st_mode & S_IWUSR))) {
                e->is_protected = 1;
            }
            fm->file_count++;
        } else {
            fm->dir_count++;
        }
        fm->count++;
    }
    closedir(d);

    sort_entries(fm);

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
        set_toast(fm, msg, FM_COL_RED, 2500);
    }
}

static void navigate_back(fm_state_t *fm) {
    if (fm->hist_len <= 0) {
        set_toast(fm, "Geri ge\xc3\xa7mi\xc5\x9fi bo\xc5\x9f", FM_COL_TEXT_DIM, 1500);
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
        set_toast(fm, "\xc3\x96nceki dizine d\xc3\xb6n\xc3\xbclemedi", FM_COL_RED, 2000);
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
    if (idx < 0 || idx >= SIDE_ITEMS) return;
    if (idx == 5 && !fm->side_present[5]) return;
    resolve_sidebar_paths(fm);
    if (fm->side_present[idx] && fm->side_paths[idx][0]) {
        navigate_to(fm, fm->side_paths[idx], 1);
        return;
    }
    char msg[128];
    snprintf(msg, sizeof(msg), "%s klas\xc3\xb6r\xc3\xbc bulunamad\xc4\xb1", s_sidebar_labels[idx]);
    set_toast(fm, msg, FM_COL_AMBER, 2200);
}

/* ---- Process Launching ---- */
static void launch_elf_with_arg(fm_state_t *fm, const char *exe_path, const char *arg1) {
    pid_t pid = fork();
    if (pid < 0) {
        set_toast(fm, "S\xc3\xbcre\xc3\xa7 ba\xc5\x9flat\xc4\xb1lamad\xc4\xb1 (fork)", FM_COL_RED, 2500);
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
    const char *base = strrchr(exe_path, '/');
    base = base ? (base + 1) : exe_path;
    snprintf(msg, sizeof(msg), "Ba\xc5\x9flat\xc4\xb1ld\xc4\xb1: %.64s (PID %d)", base, (int)pid);
    set_toast(fm, msg, FM_COL_EMERALD, 2200);
}

static void launch_app_with_check(fm_state_t *fm, const char *app_path, const char *arg_path) {
    struct stat st;
    if (stat(app_path, &st) == 0 && !S_ISDIR(st.st_mode)) {
        launch_elf_with_arg(fm, app_path, arg_path);
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "%s bulunamad\xc4\xb1", app_path);
        set_toast(fm, msg, FM_COL_AMBER, 2500);
    }
}

static void open_selected_entry(fm_state_t *fm) {
    if (fm->selected < 0 || fm->selected >= fm->count) return;
    const fs_entry_t *e = &fm->entries[fm->selected];
    char full[MAX_PATH_LEN];
    join_path(fm->cwd, e->name, full, sizeof(full));

    switch (e->kind) {
        case FK_DIR:
            navigate_to(fm, full, 1);
            return;
        case FK_APP:
            launch_elf_with_arg(fm, full, NULL);
            return;
        case FK_IMAGE:
            launch_app_with_check(fm, "/apps/foto.wlf", full);
            return;
        case FK_AUDIO:
            launch_app_with_check(fm, "/apps/medya.wlf", full);
            return;
        case FK_CODE_TEXT:
            launch_app_with_check(fm, "/apps/metin.wlf", full);
            return;
        default: {
            struct stat st;
            if (e->size <= 262144ull && stat("/apps/metin.wlf", &st) == 0 && !S_ISDIR(st.st_mode)) {
                launch_elf_with_arg(fm, "/apps/metin.wlf", full);
            } else {
                set_toast(fm, "Bu dosya t\xc3\xbcr\xc3\xbc i\xc3\xa7in a\xc3\xa7\xc4\xb1" "c\xc4\xb1 yok",
                          FM_COL_TEXT_DIM, 2000);
            }
            return;
        }
    }
}

/* ---- File Mutations ---- */
static void perform_mkdir(fm_state_t *fm, const char *name) {
    if (!name || !name[0]) {
        set_toast(fm, "Klas\xc3\xb6r ad\xc4\xb1 bo\xc5\x9f olamaz", FM_COL_AMBER, 2000);
        return;
    }
    if (strchr(name, '/') != NULL || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        set_toast(fm, "Ge\xc3\xa7" "ersiz klas\xc3\xb6r ad\xc4\xb1", FM_COL_RED, 2200);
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
        set_toast(fm, "Klas\xc3\xb6r olu\xc5\x9fturuldu", FM_COL_EMERALD, 2000);
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "Klas\xc3\xb6r olu\xc5\x9fturulamad\xc4\xb1 (%s)", strerror(errno));
        set_toast(fm, msg, FM_COL_RED, 2500);
    }
}

static void perform_delete_selected(fm_state_t *fm) {
    if (fm->selected < 0 || fm->selected >= fm->count) return;
    fs_entry_t *e = &fm->entries[fm->selected];
    char full[MAX_PATH_LEN];
    join_path(fm->cwd, e->name, full, sizeof(full));

    int rc = e->is_dir ? rmdir(full) : unlink(full);

    if (rc == 0) {
        int prev_sel = fm->selected;
        load_directory(fm, fm->cwd);
        if (fm->count > 0) {
            fm->selected = (prev_sel < fm->count) ? prev_sel : (fm->count - 1);
        }
        set_toast(fm, "\xc3\x96\xc4\x9f" "e silindi", FM_COL_EMERALD, 1800);
    } else if (errno == EPERM || errno == EACCES || errno == EROFS) {
        e->is_protected = 1;
        set_toast(fm, "Sistem dosyas\xc4\xb1 korumal\xc4\xb1", FM_COL_ROSE, 2800);
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "Silinemedi (%s)", strerror(errno));
        set_toast(fm, msg, FM_COL_RED, 2500);
    }
}

/* ---- Layout & Breadcrumbs ---- */
static void build_breadcrumbs(const fm_state_t *fm, fm_layout_t *L) {
    L->crumb_count = 0;
    if (fm->path_edit) return;

    char segs[32][128];
    char paths[32][MAX_PATH_LEN];
    int total = 0;

    snprintf(segs[0], sizeof(segs[0]), "C:");
    snprintf(paths[0], sizeof(paths[0]), "/");
    total = 1;

    char tmp[MAX_PATH_LEN];
    snprintf(tmp, sizeof(tmp), "%s", fm->cwd);
    char cur_path[MAX_PATH_LEN] = "";
    char *p = tmp;
    while (*p && total < 32) {
        while (*p == '/') p++;
        if (!*p) break;
        char *start = p;
        while (*p && *p != '/') p++;
        if (*p) *p++ = '\0';
        if (start[0]) {
            snprintf(segs[total], sizeof(segs[total]), "%.127s", start);
            size_t cl = strlen(cur_path);
            size_t sl = strlen(start);
            if (cl + 1 + sl < sizeof(cur_path)) {
                cur_path[cl] = '/';
                memcpy(cur_path + cl + 1, start, sl + 1);
            }
            memcpy(paths[total], cur_path, sizeof(paths[total]));
            total++;
        }
    }

    int32_t avail_w = L->path_pill.w - 16;
    int start_idx = 0;

    /* Compute widths from the tail if path is deep */
    while (start_idx < total - 1) {
        int32_t need = 0;
        if (start_idx > 0) {
            need += aui_text_w("C:") + 14 + 14;
            need += aui_text_w("..") + 12 + 14;
        }
        for (int i = start_idx; i < total; i++) {
            int32_t sw = aui_text_w(segs[i]) + 12;
            need += sw;
            if (i + 1 < total) need += 14;
        }
        if (need <= avail_w) break;
        start_idx++;
    }

    int32_t cx = L->path_pill.x + 8;
    int32_t cy = L->path_pill.y + 3;
    int32_t ch = L->path_pill.h - 6;

    if (start_idx > 0 && L->crumb_count < MAX_CRUMBS) {
        int32_t cw = aui_text_w("C:") + 12;
        fm_crumb_t *c0 = &L->crumbs[L->crumb_count++];
        snprintf(c0->label, sizeof(c0->label), "C:");
        snprintf(c0->path, sizeof(c0->path), "/");
        c0->rect = (aui_rect_t){ cx, cy, cw, ch };
        cx += cw + 14;

        if (L->crumb_count < MAX_CRUMBS) {
            int32_t ew = aui_text_w("..") + 12;
            fm_crumb_t *ce = &L->crumbs[L->crumb_count++];
            snprintf(ce->label, sizeof(ce->label), "..");
            snprintf(ce->path, sizeof(ce->path), "%s", paths[start_idx - 1]);
            ce->rect = (aui_rect_t){ cx, cy, ew, ch };
            cx += ew + 14;
        }
    }

    for (int i = start_idx; i < total && L->crumb_count < MAX_CRUMBS; i++) {
        int32_t max_rem = (L->path_pill.x + L->path_pill.w - 8) - cx;
        if (max_rem < 24) break;
        int32_t cw = aui_text_w(segs[i]) + 12;
        if (cw > max_rem) cw = max_rem;
        fm_crumb_t *c = &L->crumbs[L->crumb_count++];
        snprintf(c->label, sizeof(c->label), "%.63s", segs[i]);
        memcpy(c->path, paths[i], sizeof(c->path));
        c->rect = (aui_rect_t){ cx, cy, cw, ch };
        cx += cw + 14;
    }
}

static fm_layout_t compute_layout(const aui_win_t *win, const fm_state_t *fm) {
    fm_layout_t L;
    memset(&L, 0, sizeof(L));

    int32_t y = 8;
    int32_t bh = 30;
    int32_t lx = 10;

    L.btn_back = (aui_rect_t){ lx, y, 30, bh }; lx += 36;
    L.btn_up   = (aui_rect_t){ lx, y, 30, bh }; lx += 38;

    int32_t w_del = aui_text_w("Sil") + 26;
    int32_t w_ref = aui_text_w("Yenile") + 26;
    int32_t w_new = aui_text_w("Yeni Klas\xc3\xb6r") + 26;
    if (w_del < 48) w_del = 48;
    if (w_ref < 68) w_ref = 68;
    if (w_new < 104) w_new = 104;
    int32_t rx = (int32_t)win->w - 10;
    L.btn_delete  = (aui_rect_t){ rx - w_del, y, w_del, bh }; rx -= (w_del + 6);
    L.btn_refresh = (aui_rect_t){ rx - w_ref, y, w_ref, bh }; rx -= (w_ref + 6);
    L.btn_newdir  = (aui_rect_t){ rx - w_new, y, w_new, bh }; rx -= (w_new + 10);

    int32_t pw = rx - lx;
    if (pw < 100) pw = 100;
    L.path_pill = (aui_rect_t){ lx, y, pw, bh };
    build_breadcrumbs(fm, &L);

    int32_t body_h = (int32_t)win->h - TOOLBAR_H - STATUSBAR_H;
    if (body_h < 60) body_h = 60;

    L.sidebar = (aui_rect_t){ 0, TOOLBAR_H, SIDEBAR_W, body_h };
    int vis_side = 0;
    for (int i = 0; i < SIDE_ITEMS; i++) {
        if (i == 5 && !fm->side_present[5]) {
            L.side_items[i] = (aui_rect_t){ 0, 0, 0, 0 };
            continue;
        }
        L.side_items[i] = (aui_rect_t){ 8, TOOLBAR_H + 34 + vis_side * 36, SIDEBAR_W - 16, 31 };
        vis_side++;
    }

    int32_t list_x = SIDEBAR_W;
    int32_t list_w = (int32_t)win->w - SIDEBAR_W;
    if (list_w < 140) list_w = 140;

    L.list_hdr  = (aui_rect_t){ list_x, TOOLBAR_H, list_w, HEADER_H };
    int32_t lb_h = body_h - HEADER_H;
    if (lb_h < ROW_H) lb_h = ROW_H;
    L.list_body = (aui_rect_t){ list_x, TOOLBAR_H + HEADER_H, list_w - SCROLLBAR_W, lb_h };
    L.scrollbar = (aui_rect_t){ (int32_t)win->w - SCROLLBAR_W, TOOLBAR_H + HEADER_H, SCROLLBAR_W, lb_h };

    int32_t col_name_x = L.list_body.x + 42;
    int32_t col_size_w = 96;
    int32_t col_type_w = 114;
    int32_t col_size_x = L.list_body.x + L.list_body.w - col_size_w - 10;
    int32_t col_type_x = col_size_x - col_type_w;
    if (col_type_x < col_name_x + 80) col_type_x = col_name_x + 80;

    L.hdr_name = (aui_rect_t){ L.list_body.x, L.list_hdr.y, col_type_x - L.list_body.x, L.list_hdr.h };
    L.hdr_type = (aui_rect_t){ col_type_x, L.list_hdr.y, col_size_x - col_type_x, L.list_hdr.h };
    L.hdr_size = (aui_rect_t){ col_size_x, L.list_hdr.y, L.list_body.x + L.list_body.w - col_size_x, L.list_hdr.h };

    L.vis_rows = lb_h / ROW_H;
    if (L.vis_rows < 1) L.vis_rows = 1;

    int32_t mw = 400;
    int32_t mh = 144;
    int32_t mx = ((int32_t)win->w - mw) / 2;
    int32_t my = ((int32_t)win->h - mh) / 2;
    L.modal_box        = (aui_rect_t){ mx, my, mw, mh };
    L.modal_input_rect = (aui_rect_t){ mx + 20, my + 50, mw - 40, 32 };
    L.modal_ok         = (aui_rect_t){ mx + mw - 190, my + mh - 42, 84, 28 };
    L.modal_cancel     = (aui_rect_t){ mx + mw - 98,  my + mh - 42, 78, 28 };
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

/* ---- Crisp Vector Pixel-Art Icons ---- */
static void draw_chevron_right(aui_win_t *win, int32_t x, int32_t y, uint32_t col) {
    aui_pixel(win, x,     y,     col);
    aui_pixel(win, x + 1, y + 1, col);
    aui_pixel(win, x + 2, y + 2, col);
    aui_pixel(win, x + 3, y + 3, col);
    aui_pixel(win, x + 2, y + 4, col);
    aui_pixel(win, x + 1, y + 5, col);
    aui_pixel(win, x,     y + 6, col);
}

static void draw_chevron_left(aui_win_t *win, int32_t x, int32_t y, uint32_t col) {
    aui_pixel(win, x + 3, y,     col);
    aui_pixel(win, x + 2, y + 1, col);
    aui_pixel(win, x + 1, y + 2, col);
    aui_pixel(win, x,     y + 3, col);
    aui_pixel(win, x + 1, y + 4, col);
    aui_pixel(win, x + 2, y + 5, col);
    aui_pixel(win, x + 3, y + 6, col);
}

static void draw_arrow_up(aui_win_t *win, int32_t x, int32_t y, uint32_t col) {
    aui_pixel(win, x + 3, y,     col);
    aui_draw_hline(win, x + 2, y + 1, 3, col);
    aui_draw_hline(win, x + 1, y + 2, 5, col);
    aui_pixel(win, x,     y + 3, col);
    aui_pixel(win, x + 6, y + 3, col);
    aui_draw_vline(win, x + 3, y + 2, 6, col);
}

static void draw_lock_badge(aui_win_t *win, int32_t x, int32_t y, uint32_t col) {
    /* Crisp 10x11 tiny lock/shield glyph */
    aui_draw_hline(win, x + 3, y,     4, col);
    aui_pixel(win, x + 2, y + 1, col);
    aui_pixel(win, x + 7, y + 1, col);
    aui_pixel(win, x + 2, y + 2, col);
    aui_pixel(win, x + 7, y + 2, col);
    aui_fill_round_rect(win, x + 1, y + 3, 8, 7, 1, 0xFF3F2305u);
    aui_draw_round_rect(win, x + 1, y + 3, 8, 7, 1, col);
    aui_fill_rect(win, x + 4, y + 5, 2, 3, col);
}

static void draw_sidebar_icon(aui_win_t *win, int32_t x, int32_t y, int idx, int active) {
    uint32_t c_sky = active ? 0xFF7DD3FCu : FM_COL_SKY;
    switch (idx) {
        case 0: /* Ana Dizin /: Mini home / drive glyph */
            aui_pixel(win, x + 6, y + 1, c_sky);
            aui_draw_hline(win, x + 5, y + 2, 3, c_sky);
            aui_draw_hline(win, x + 3, y + 3, 7, c_sky);
            aui_draw_hline(win, x + 1, y + 4, 11, c_sky);
            aui_fill_rect(win, x + 3, y + 5, 7, 7, 0xFF1E3A5Fu);
            aui_draw_rect(win, x + 3, y + 5, 7, 7, c_sky);
            aui_fill_rect(win, x + 5, y + 8, 3, 4, FM_COL_TEAL);
            break;
        case 1: /* Masaustu: Monitor glyph */
            aui_fill_round_rect(win, x + 1, y + 2, 11, 8, 1, 0xFF1E293Bu);
            aui_draw_round_rect(win, x + 1, y + 2, 11, 8, 1, FM_COL_EMERALD);
            aui_draw_hline(win, x + 3, y + 4, 4, 0xFF6EE7B7u);
            aui_draw_vline(win, x + 6, y + 10, 2, FM_COL_EMERALD);
            aui_draw_hline(win, x + 4, y + 12, 5, FM_COL_EMERALD);
            break;
        case 2: /* Belgeler: Document glyph */
            aui_fill_round_rect(win, x + 2, y + 1, 9, 12, 1, 0xFF1E293Bu);
            aui_draw_round_rect(win, x + 2, y + 1, 9, 12, 1, FM_COL_AMBER);
            aui_draw_hline(win, x + 4, y + 4, 5, FM_COL_AMBER);
            aui_draw_hline(win, x + 4, y + 7, 5, FM_COL_SLATE);
            aui_draw_hline(win, x + 4, y + 10, 3, FM_COL_SLATE);
            break;
        case 3: /* Indirilenler: Down-arrow tray */
            aui_draw_vline(win, x + 6, y + 1, 7, FM_COL_TEAL);
            aui_draw_hline(win, x + 4, y + 5, 5, FM_COL_TEAL);
            aui_draw_hline(win, x + 5, y + 6, 3, FM_COL_TEAL);
            aui_draw_vline(win, x + 1, y + 9, 3, FM_COL_TEAL);
            aui_draw_vline(win, x + 11, y + 9, 3, FM_COL_TEAL);
            aui_draw_hline(win, x + 1, y + 12, 11, FM_COL_TEAL);
            break;
        case 4: /* Uygulamalar: App grid / diamond */
            aui_fill_round_rect(win, x + 1, y + 2, 5, 5, 1, FM_COL_INDIGO);
            aui_fill_round_rect(win, x + 7, y + 2, 5, 5, 1, FM_COL_SKY);
            aui_fill_round_rect(win, x + 1, y + 8, 5, 5, 1, FM_COL_SKY);
            aui_fill_round_rect(win, x + 7, y + 8, 5, 5, 1, FM_COL_INDIGO);
            break;
        default: /* Cop Kutusu: Trash bin */
            aui_draw_hline(win, x + 4, y + 1, 5, FM_COL_ROSE);
            aui_draw_hline(win, x + 2, y + 3, 9, FM_COL_ROSE);
            aui_fill_rect(win, x + 3, y + 4, 7, 8, 0xFF3B0A1Au);
            aui_draw_rect(win, x + 3, y + 4, 7, 8, FM_COL_ROSE);
            aui_draw_vline(win, x + 5, y + 6, 4, 0xFFFDA4AFu);
            aui_draw_vline(win, x + 7, y + 6, 4, 0xFFFDA4AFu);
            break;
    }
}

static void draw_entry_icon(aui_win_t *win, int32_t x, int32_t y, const fs_entry_t *e) {
    switch (e->kind) {
        case FK_DIR:
            /* Rounded teal/sky folder shape */
            aui_fill_round_rect(win, x + 1, y + 2, 7, 4, 1, FM_COL_TEAL);
            aui_fill_round_rect(win, x + 1, y + 5, 16, 11, 2, FM_COL_SKY);
            aui_draw_hline(win, x + 2, y + 6, 14, 0xFF7DD3FCu);
            aui_draw_hline(win, x + 2, y + 14, 14, 0xFF0284C7u);
            break;

        case FK_APP:
            /* Violet/indigo app-badge with mini rocket glyph */
            aui_fill_round_rect(win, x + 1, y + 1, 16, 16, 4, 0xFF1E1B4Bu);
            aui_draw_round_rect(win, x + 1, y + 1, 16, 16, 4, FM_COL_INDIGO);
            aui_pixel(win, x + 9, y + 4, 0xFFE0E7FFu);
            aui_fill_rect(win, x + 8, y + 5, 3, 2, 0xFFC7D2FEu);
            aui_fill_rect(win, x + 8, y + 7, 3, 4, 0xFFA5B4FCu);
            aui_pixel(win, x + 9, y + 7, FM_COL_SKY);
            aui_fill_rect(win, x + 6, y + 9, 2, 2, FM_COL_INDIGO);
            aui_fill_rect(win, x + 11, y + 9, 2, 2, FM_COL_INDIGO);
            aui_pixel(win, x + 9, y + 12, FM_COL_AMBER);
            aui_pixel(win, x + 9, y + 13, FM_COL_ROSE);
            break;

        case FK_IMAGE:
            /* Emerald picture frame with sun & mountain silhouette */
            aui_fill_round_rect(win, x + 1, y + 2, 16, 14, 3, 0xFF064E3Bu);
            aui_draw_round_rect(win, x + 1, y + 2, 16, 14, 3, FM_COL_EMERALD);
            aui_fill_rect(win, x + 4, y + 5, 2, 2, FM_COL_AMBER);
            aui_draw_hline(win, x + 3, y + 13, 7, 0xFF6EE7B7u);
            aui_draw_hline(win, x + 4, y + 12, 5, 0xFF6EE7B7u);
            aui_draw_hline(win, x + 5, y + 11, 3, 0xFF6EE7B7u);
            aui_pixel(win, x + 6, y + 10, 0xFF6EE7B7u);
            aui_draw_hline(win, x + 10, y + 13, 5, FM_COL_EMERALD);
            aui_draw_hline(win, x + 11, y + 12, 3, FM_COL_EMERALD);
            aui_pixel(win, x + 12, y + 11, FM_COL_EMERALD);
            break;

        case FK_AUDIO:
            /* Rose/amber music note badge */
            aui_fill_round_rect(win, x + 1, y + 1, 16, 16, 4, 0xFF350B1Eu);
            aui_draw_round_rect(win, x + 1, y + 1, 16, 16, 4, FM_COL_ROSE);
            aui_fill_rect(win, x + 6, y + 4, 7, 2, FM_COL_AMBER);
            aui_draw_vline(win, x + 6, y + 6, 6, 0xFFFDA4AFu);
            aui_draw_vline(win, x + 12, y + 5, 6, 0xFFFDA4AFu);
            aui_fill_round_rect(win, x + 4, y + 11, 3, 3, 1, FM_COL_ROSE);
            aui_fill_round_rect(win, x + 10, y + 10, 3, 3, 1, FM_COL_ROSE);
            break;

        case FK_CODE_TEXT:
            /* Sky/slate folded document icon */
            aui_fill_round_rect(win, x + 2, y + 1, 13, 16, 2, 0xFF1E293Bu);
            aui_draw_round_rect(win, x + 2, y + 1, 13, 16, 2, FM_COL_SLATE);
            aui_fill_rect(win, x + 11, y + 1, 4, 4, FM_COL_BG);
            aui_fill_rect(win, x + 11, y + 2, 3, 3, FM_COL_SKY);
            aui_draw_hline(win, x + 5, y + 6, 5, FM_COL_SKY);
            aui_draw_hline(win, x + 5, y + 9, 7, 0xFFCBD5E1u);
            aui_draw_hline(win, x + 5, y + 12, 6, FM_COL_SLATE);
            break;

        default:
            /* Generic file icon */
            aui_fill_round_rect(win, x + 2, y + 1, 13, 16, 2, 0xFF151C2Au);
            aui_draw_round_rect(win, x + 2, y + 1, 13, 16, 2, FM_COL_TEXT_MUTED);
            aui_draw_hline(win, x + 5, y + 8, 6, FM_COL_TEXT_MUTED);
            break;
    }
}

static void draw_toolbar_pill(aui_win_t *win, aui_rect_t r, const char *label,
                              int enabled, int hovered, uint32_t hover_accent) {
    uint32_t bg = (enabled && hovered) ? FM_COL_SURFACE3 : FM_COL_SURFACE2;
    uint32_t bd = (enabled && hovered) ? hover_accent : FM_COL_BORDER;
    uint32_t fg = enabled ? ((hovered) ? FM_COL_TEXT : FM_COL_TEXT_DIM) : FM_COL_TEXT_MUTED;
    if (enabled && hovered && hover_accent == FM_COL_ROSE) {
        bg = 0xFF2D1520u;
        fg = FM_COL_ROSE;
    }

    aui_fill_round_rect(win, r.x, r.y, r.w, r.h, 7, bg);
    aui_draw_round_rect(win, r.x, r.y, r.w, r.h, 7, bd);

    int32_t tw = aui_text_w(label);
    int32_t tx = r.x + (r.w - tw) / 2;
    int32_t ty = r.y + (r.h - AUI_FONT_H) / 2;
    if (tx < r.x + 4) tx = r.x + 4;
    aui_draw_text_clipped(win, tx, ty, r.w - 8, label, fg);
}

/* ---- Rendering ---- */
static void render_ui(aui_win_t *win, const fm_state_t *fm) {
    const fm_layout_t L = compute_layout(win, fm);
    aui_clear(win, FM_COL_BG);

    /* Top Toolbar */
    aui_fill_rect(win, 0, 0, (int32_t)win->w, TOOLBAR_H, FM_COL_SURFACE);
    aui_draw_hline(win, 0, TOOLBAR_H - 1, (int32_t)win->w, FM_COL_BORDER);

    int no_modal = (fm->modal == MODAL_NONE);
    int can_back = (fm->hist_len > 0);
    int can_up   = (strcmp(fm->cwd, "/") != 0);

    /* Back button */
    {
        int hov = no_modal && can_back && aui_rect_contains(L.btn_back, win->mouse_x, win->mouse_y);
        aui_fill_round_rect(win, L.btn_back.x, L.btn_back.y, L.btn_back.w, L.btn_back.h, 7,
                            hov ? FM_COL_SURFACE3 : FM_COL_SURFACE2);
        aui_draw_round_rect(win, L.btn_back.x, L.btn_back.y, L.btn_back.w, L.btn_back.h, 7,
                            hov ? FM_COL_SKY : FM_COL_BORDER);
        draw_chevron_left(win, L.btn_back.x + 13, L.btn_back.y + 11,
                          can_back ? (hov ? FM_COL_SKY : FM_COL_TEXT) : FM_COL_TEXT_MUTED);
    }

    /* Up button */
    {
        int hov = no_modal && can_up && aui_rect_contains(L.btn_up, win->mouse_x, win->mouse_y);
        aui_fill_round_rect(win, L.btn_up.x, L.btn_up.y, L.btn_up.w, L.btn_up.h, 7,
                            hov ? FM_COL_SURFACE3 : FM_COL_SURFACE2);
        aui_draw_round_rect(win, L.btn_up.x, L.btn_up.y, L.btn_up.w, L.btn_up.h, 7,
                            hov ? FM_COL_SKY : FM_COL_BORDER);
        draw_arrow_up(win, L.btn_up.x + 11, L.btn_up.y + 11,
                      can_up ? (hov ? FM_COL_SKY : FM_COL_TEXT) : FM_COL_TEXT_MUTED);
    }

    /* Breadcrumb / Path Pill */
    uint32_t pill_bg = fm->path_edit ? FM_COL_BG : FM_COL_SURFACE2;
    uint32_t pill_bd = fm->path_edit ? FM_COL_SKY : FM_COL_BORDER;
    aui_fill_round_rect(win, L.path_pill.x, L.path_pill.y, L.path_pill.w, L.path_pill.h, 7, pill_bg);
    aui_draw_round_rect(win, L.path_pill.x, L.path_pill.y, L.path_pill.w, L.path_pill.h, 7, pill_bd);

    if (fm->path_edit) {
        char pdisp[MAX_PATH_LEN + 8];
        snprintf(pdisp, sizeof(pdisp), "%s_", fm->path_buf);
        aui_draw_text_clipped(win, L.path_pill.x + 10, L.path_pill.y + 7,
                              L.path_pill.w - 20, pdisp, FM_COL_SKY);
    } else {
        for (int i = 0; i < L.crumb_count; i++) {
            const fm_crumb_t *c = &L.crumbs[i];
            int is_last = (i == L.crumb_count - 1);
            int hov = no_modal && aui_rect_contains(c->rect, win->mouse_x, win->mouse_y);
            if (hov) {
                aui_fill_round_rect(win, c->rect.x, c->rect.y, c->rect.w, c->rect.h, 5, FM_COL_SURFACE3);
            } else if (is_last) {
                aui_fill_round_rect(win, c->rect.x, c->rect.y, c->rect.w, c->rect.h, 5, FM_COL_SIDE_ACT);
            }
            uint32_t col = hov ? FM_COL_SKY : (is_last ? FM_COL_TEXT : FM_COL_TEXT_DIM);
            aui_draw_text_clipped(win, c->rect.x + 6, c->rect.y + 4, c->rect.w - 12, c->label, col);

            if (!is_last) {
                draw_chevron_right(win, c->rect.x + c->rect.w + 5,
                                   L.path_pill.y + 11, FM_COL_TEXT_MUTED);
            }
        }
    }

    /* Action Toolbar Pills */
    draw_toolbar_pill(win, L.btn_newdir, "Yeni Klas\xc3\xb6r", 1,
                      no_modal && aui_rect_contains(L.btn_newdir, win->mouse_x, win->mouse_y),
                      FM_COL_SKY);
    draw_toolbar_pill(win, L.btn_refresh, "Yenile", 1,
                      no_modal && aui_rect_contains(L.btn_refresh, win->mouse_x, win->mouse_y),
                      FM_COL_TEAL);
    draw_toolbar_pill(win, L.btn_delete, "Sil", fm->selected >= 0,
                      no_modal && fm->selected >= 0 && aui_rect_contains(L.btn_delete, win->mouse_x, win->mouse_y),
                      FM_COL_ROSE);

    /* Left Sidebar */
    aui_fill_rect(win, L.sidebar.x, L.sidebar.y, L.sidebar.w, L.sidebar.h, FM_COL_SURFACE);
    aui_draw_vline(win, L.sidebar.x + L.sidebar.w - 1, L.sidebar.y, L.sidebar.h, FM_COL_BORDER);
    aui_draw_text(win, 14, TOOLBAR_H + 12, "KONUMLAR", FM_COL_TEXT_MUTED);

    for (int i = 0; i < SIDE_ITEMS; i++) {
        if (i == 5 && !fm->side_present[5]) continue;
        aui_rect_t r = L.side_items[i];
        int active = (fm->active_sidebar == i);
        int hovered = no_modal && aui_rect_contains(r, win->mouse_x, win->mouse_y);

        if (active) {
            aui_fill_round_rect(win, r.x, r.y, r.w, r.h, 7, FM_COL_SIDE_ACT);
            aui_fill_round_rect(win, r.x + 2, r.y + 6, 3, r.h - 12, 1, FM_COL_SKY);
        } else if (hovered) {
            aui_fill_round_rect(win, r.x, r.y, r.w, r.h, 7, FM_COL_SURFACE2);
        }

        draw_sidebar_icon(win, r.x + 12, r.y + 9, i, active);
        uint32_t lbl_col = active ? FM_COL_TEXT : (hovered ? FM_COL_TEXT : FM_COL_TEXT_DIM);
        aui_draw_text_clipped(win, r.x + 31, r.y + 8, r.w - 36, s_sidebar_labels[i], lbl_col);
    }

    if (L.sidebar.h > 290) {
        int32_t hy = L.sidebar.y + L.sidebar.h - 52;
        aui_draw_hline(win, 12, hy - 10, SIDEBAR_W - 24, FM_COL_BORDER);
        aui_draw_text(win, 12, hy, "Enter: A\xc3\xa7 F5: Yenile", FM_COL_TEXT_MUTED);
        aui_draw_text(win, 12, hy + 18, "Ctrl+L: Yol Del: Sil", FM_COL_TEXT_MUTED);
    }

    /* File List Column Header */
    aui_fill_rect(win, L.list_hdr.x, L.list_hdr.y, L.list_hdr.w, L.list_hdr.h, FM_COL_SURFACE);
    aui_draw_hline(win, L.list_hdr.x, L.list_hdr.y + L.list_hdr.h - 1, L.list_hdr.w, FM_COL_BORDER);

    int32_t col_name_x = L.list_body.x + 42;
    int32_t col_type_x = L.hdr_type.x;
    int32_t col_size_x = L.hdr_size.x;
    int32_t col_type_w = L.hdr_type.w;
    int32_t col_size_w = L.hdr_size.w;

    const char *n_lbl = (fm->sort_col == 0) ? (fm->sort_desc ? "Ad v" : "Ad ^") : "Ad";
    const char *t_lbl = (fm->sort_col == 1) ? (fm->sort_desc ? "T\xc3\xbcr v" : "T\xc3\xbcr ^") : "T\xc3\xbcr";
    const char *s_lbl = (fm->sort_col == 2) ? (fm->sort_desc ? "Boyut v" : "Boyut ^") : "Boyut";

    aui_draw_text(win, col_name_x, L.list_hdr.y + 6, n_lbl,
                  (fm->sort_col == 0) ? FM_COL_SKY : FM_COL_TEXT_DIM);
    aui_draw_text(win, col_type_x, L.list_hdr.y + 6, t_lbl,
                  (fm->sort_col == 1) ? FM_COL_SKY : FM_COL_TEXT_DIM);
    aui_draw_text(win, col_size_x + 12, L.list_hdr.y + 6, s_lbl,
                  (fm->sort_col == 2) ? FM_COL_SKY : FM_COL_TEXT_DIM);

    /* File List Rows */
    if (fm->count == 0) {
        aui_draw_text(win, L.list_body.x + 28, L.list_body.y + 28,
                      "Bu klas\xc3\xb6r bo\xc5\x9f.", FM_COL_TEXT_MUTED);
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
                aui_fill_round_rect(win, rr.x + 6, rr.y + 1, rr.w - 12, rr.h - 2, 6, FM_COL_ROW_SEL);
                aui_fill_round_rect(win, rr.x + 6, rr.y + 5, 3, rr.h - 10, 1, FM_COL_SKY);
            } else if (is_hov) {
                aui_fill_round_rect(win, rr.x + 6, rr.y + 1, rr.w - 12, rr.h - 2, 6, FM_COL_ROW_HOV);
            } else if ((row & 1) != 0) {
                aui_fill_rect(win, rr.x + 6, rr.y + 1, rr.w - 12, rr.h - 2, FM_COL_ROW_ALT);
            }

            draw_entry_icon(win, rr.x + 15, ry + 5, e);

            int32_t lock_reserve = e->is_protected ? 22 : 8;
            int32_t name_max_w = col_type_x - col_name_x - lock_reserve;
            if (name_max_w < 32) name_max_w = 32;
            uint32_t name_col = is_sel ? AUI_COL_WHITE :
                                (e->kind == FK_APP ? 0xFFC7D2FEu : FM_COL_TEXT);
            aui_draw_text_clipped(win, col_name_x, ry + 6, name_max_w, e->name, name_col);

            if (e->is_protected) {
                draw_lock_badge(win, col_type_x - 20, ry + 8, FM_COL_AMBER);
            }

            const char *type_s = kind_label(e->kind);
            uint32_t type_col = is_sel ? FM_COL_TEXT : kind_color(e->kind);
            aui_draw_text_clipped(win, col_type_x, ry + 6, col_type_w - 8, type_s, type_col);

            char size_s[32];
            if (e->is_dir) {
                snprintf(size_s, sizeof(size_s), "--");
            } else {
                fmt_size(e->size, size_s, sizeof(size_s));
            }
            int32_t sw = aui_text_w(size_s);
            int32_t sx = L.list_body.x + L.list_body.w - sw - 14;
            if (sx < col_size_x) sx = col_size_x;
            aui_draw_text_clipped(win, sx, ry + 6, col_size_w, size_s,
                                  is_sel ? FM_COL_SKY : FM_COL_TEXT_DIM);
        }
    }

    /* Scrollbar */
    aui_fill_rect(win, L.scrollbar.x, L.scrollbar.y, L.scrollbar.w, L.scrollbar.h, FM_COL_SURFACE);
    if (fm->count > L.vis_rows) {
        int32_t track_h = L.scrollbar.h;
        int32_t thumb_h = (track_h * L.vis_rows) / fm->count;
        if (thumb_h < 24) thumb_h = 24;
        if (thumb_h > track_h) thumb_h = track_h;
        int max_scroll = fm->count - L.vis_rows;
        int32_t thumb_y = L.scrollbar.y + ((track_h - thumb_h) * fm->scroll) / max_scroll;
        int sb_hov = no_modal && aui_rect_contains(L.scrollbar, win->mouse_x, win->mouse_y);
        aui_fill_round_rect(win, L.scrollbar.x + 2, thumb_y + 2, L.scrollbar.w - 4, thumb_h - 4, 3,
                            (fm->sb_dragging || sb_hov) ? FM_COL_SKY : FM_COL_BORDER_HI);
    }

    /* Status Bar */
    int32_t sy = (int32_t)win->h - STATUSBAR_H;
    aui_fill_rect(win, 0, sy, (int32_t)win->w, STATUSBAR_H, FM_COL_SURFACE);
    aui_draw_hline(win, 0, sy, (int32_t)win->w, FM_COL_BORDER);

    char st_left[384];
    uint32_t st_col = FM_COL_TEXT_DIM;
    uint32_t dot_col = FM_COL_SKY;
    if (fm->toast[0] && aui_now_ms() < fm->toast_until_ms) {
        snprintf(st_left, sizeof(st_left), "%s", fm->toast);
        st_col = fm->toast_col;
        dot_col = fm->toast_col;
    } else if (fm->selected >= 0 && fm->selected < fm->count) {
        const fs_entry_t *se = &fm->entries[fm->selected];
        if (se->is_dir) {
            snprintf(st_left, sizeof(st_left),
                     "%d \xc3\xb6\xc4\x9f" "e (%d klas\xc3\xb6r, %d dosya)  |  Se\xc3\xa7ili: %.128s (Klas\xc3\xb6r)",
                     fm->count, fm->dir_count, fm->file_count, se->name);
        } else {
            char sz[32];
            fmt_size(se->size, sz, sizeof(sz));
            if (se->is_protected) {
                snprintf(st_left, sizeof(st_left),
                         "%d \xc3\xb6\xc4\x9f" "e (%d klas\xc3\xb6r, %d dosya)  |  Se\xc3\xa7ili: %.110s (%s, Korumal\xc4\xb1)",
                         fm->count, fm->dir_count, fm->file_count, se->name, sz);
                dot_col = FM_COL_AMBER;
            } else {
                snprintf(st_left, sizeof(st_left),
                         "%d \xc3\xb6\xc4\x9f" "e (%d klas\xc3\xb6r, %d dosya)  |  Se\xc3\xa7ili: %.128s (%s)",
                         fm->count, fm->dir_count, fm->file_count, se->name, sz);
            }
        }
    } else {
        snprintf(st_left, sizeof(st_left),
                 "%d \xc3\xb6\xc4\x9f" "e (%d klas\xc3\xb6r, %d dosya)",
                 fm->count, fm->dir_count, fm->file_count);
    }

    const char *st_right = "Ring-3 CR3";
    int32_t rw = aui_text_w(st_right);
    aui_fill_round_rect(win, 10, sy + 11, 6, 6, 3, dot_col);
    aui_draw_text_clipped(win, 22, sy + 6, (int32_t)win->w - rw - 42, st_left, st_col);

    aui_draw_text(win, (int32_t)win->w - rw - 12, sy + 6, st_right, FM_COL_SKY);

    /* Modal Dialog Overlay */
    if (fm->modal != MODAL_NONE) {
        aui_fill_rect_alpha(win, 0, 0, (int32_t)win->w, (int32_t)win->h, 0xFF000000u, 150);
        aui_fill_round_rect(win, L.modal_box.x, L.modal_box.y, L.modal_box.w, L.modal_box.h, 10, FM_COL_SURFACE);
        aui_draw_round_rect(win, L.modal_box.x, L.modal_box.y, L.modal_box.w, L.modal_box.h, 10, FM_COL_BORDER_HI);

        if (fm->modal == MODAL_NEW_FOLDER) {
            aui_draw_text(win, L.modal_box.x + 20, L.modal_box.y + 18,
                          "Yeni Klas\xc3\xb6r Olu\xc5\x9ftur", FM_COL_TEXT);

            aui_fill_round_rect(win, L.modal_input_rect.x, L.modal_input_rect.y,
                                L.modal_input_rect.w, L.modal_input_rect.h, 6, FM_COL_BG);
            aui_draw_round_rect(win, L.modal_input_rect.x, L.modal_input_rect.y,
                                L.modal_input_rect.w, L.modal_input_rect.h, 6, FM_COL_SKY);

            char mbuf[140];
            snprintf(mbuf, sizeof(mbuf), "%s_", fm->modal_input);
            aui_draw_text_clipped(win, L.modal_input_rect.x + 10, L.modal_input_rect.y + 8,
                                  L.modal_input_rect.w - 20, mbuf, FM_COL_TEXT);

            aui_draw_button(win, L.modal_ok, "Olu\xc5\x9ftur", 1,
                            aui_rect_contains(L.modal_ok, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
            aui_draw_button(win, L.modal_cancel, "\xc4\xb0ptal", 0,
                            aui_rect_contains(L.modal_cancel, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
        } else if (fm->modal == MODAL_CONFIRM_DELETE && fm->selected >= 0 && fm->selected < fm->count) {
            const fs_entry_t *se = &fm->entries[fm->selected];
            aui_draw_text(win, L.modal_box.x + 20, L.modal_box.y + 18,
                          "Silme Onay\xc4\xb1", FM_COL_ROSE);

            char q[280];
            snprintf(q, sizeof(q), "'%s' silinsin mi?", se->name);
            aui_draw_text_clipped(win, L.modal_box.x + 20, L.modal_box.y + 52,
                                  L.modal_box.w - 40, q, FM_COL_TEXT);

            if (se->is_protected) {
                aui_draw_text_clipped(win, L.modal_box.x + 20, L.modal_box.y + 74,
                                      L.modal_box.w - 40,
                                      "Not: Sistem dosyas\xc4\xb1 korumal\xc4\xb1 olabilir",
                                      FM_COL_AMBER);
            }

            aui_draw_button(win, L.modal_ok, "Sil", 1,
                            aui_rect_contains(L.modal_ok, win->mouse_x, win->mouse_y), FM_COL_RED);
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
    const fm_layout_t L = compute_layout(win, fm);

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

static void scroll_from_scrollbar_y(fm_state_t *fm, const fm_layout_t *L, int32_t my) {
    if (fm->count <= L->vis_rows) {
        fm->scroll = 0;
        return;
    }
    int32_t track_h = L->scrollbar.h;
    int32_t thumb_h = (track_h * L->vis_rows) / fm->count;
    if (thumb_h < 24) thumb_h = 24;
    if (thumb_h >= track_h) return;

    int max_scroll = fm->count - L->vis_rows;
    int32_t rel = my - L->scrollbar.y - fm->sb_drag_offset;
    if (rel < 0) rel = 0;
    if (rel > track_h - thumb_h) rel = track_h - thumb_h;
    fm->scroll = (rel * max_scroll) / (track_h - thumb_h);
    if (fm->scroll < 0) fm->scroll = 0;
    if (fm->scroll > max_scroll) fm->scroll = max_scroll;
}

static void handle_mouse_down(fm_state_t *fm, aui_win_t *win, int32_t mx, int32_t my, int32_t btn) {
    if (btn != 1) return;
    const fm_layout_t L = compute_layout(win, fm);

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
        set_toast(fm, "Yenilendi", FM_COL_TEAL, 1200);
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
            set_toast(fm, "\xc3\x96nce silinecek \xc3\xb6\xc4\x9f" "e se\xc3\xa7in", FM_COL_AMBER, 1800);
        }
        return;
    }
    if (aui_rect_contains(L.path_pill, mx, my)) {
        if (!fm->path_edit) {
            for (int i = 0; i < L.crumb_count; i++) {
                if (aui_rect_contains(L.crumbs[i].rect, mx, my)) {
                    navigate_to(fm, L.crumbs[i].path, 1);
                    return;
                }
            }
        }
        fm->path_edit = 1;
        snprintf(fm->path_buf, sizeof(fm->path_buf), "%s", fm->cwd);
        fm->path_len = strlen(fm->path_buf);
        return;
    }

    fm->path_edit = 0;

    for (int i = 0; i < SIDE_ITEMS; i++) {
        if (i == 5 && !fm->side_present[5]) continue;
        if (aui_rect_contains(L.side_items[i], mx, my)) {
            open_sidebar_idx(fm, i);
            return;
        }
    }

    /* Column header sorting */
    if (aui_rect_contains(L.list_hdr, mx, my)) {
        int hit_col = -1;
        if (aui_rect_contains(L.hdr_name, mx, my)) hit_col = 0;
        else if (aui_rect_contains(L.hdr_type, mx, my)) hit_col = 1;
        else if (aui_rect_contains(L.hdr_size, mx, my)) hit_col = 2;
        if (hit_col >= 0) {
            if (fm->sort_col == hit_col) {
                fm->sort_desc = !fm->sort_desc;
            } else {
                fm->sort_col = hit_col;
                fm->sort_desc = 0;
            }
            sort_entries(fm);
            fm->scroll = 0;
        }
        return;
    }

    /* Scrollbar interaction */
    if (fm->count > L.vis_rows && aui_rect_contains(L.scrollbar, mx, my)) {
        int32_t track_h = L.scrollbar.h;
        int32_t thumb_h = (track_h * L.vis_rows) / fm->count;
        if (thumb_h < 24) thumb_h = 24;
        int max_scroll = fm->count - L.vis_rows;
        int32_t thumb_y = L.scrollbar.y + ((track_h - thumb_h) * fm->scroll) / max_scroll;
        if (my >= thumb_y && my < thumb_y + thumb_h) {
            fm->sb_drag_offset = my - thumb_y;
        } else {
            fm->sb_drag_offset = thumb_h / 2;
            scroll_from_scrollbar_y(fm, &L, my);
        }
        fm->sb_dragging = 1;
        return;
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
                          (now - fm->last_click_ms) <= 420ull &&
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
    if (aui_open(&win, "Dosya Y\xc3\xb6neticisi", WIN_W, WIN_H) < 0) {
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
        set_toast(&fm, "K\xc3\xb6k dizin a\xc3\xa7\xc4\xb1lamad\xc4\xb1", FM_COL_RED, 3000);
    } else {
        set_toast(&fm, "Haz\xc4\xb1r", FM_COL_SKY, 1800);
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
                        if (fm.sb_dragging) {
                            fm_layout_t L = compute_layout(&win, &fm);
                            scroll_from_scrollbar_y(&fm, &L, ev.y);
                        }
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_DOWN:
                        handle_mouse_down(&fm, &win, ev.x, ev.y, ev.delta);
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_UP:
                        if (ev.delta == 1 && fm.sb_dragging) {
                            fm.sb_dragging = 0;
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_WHEEL:
                        if (fm.modal == MODAL_NONE) {
                            fm_layout_t L = compute_layout(&win, &fm);
                            int max_s = fm.count - L.vis_rows;
                            if (max_s < 0) max_s = 0;
                            if (ev.delta > 0) {
                                fm.scroll -= 2;
                                if (fm.scroll < 0) fm.scroll = 0;
                            } else if (ev.delta < 0) {
                                fm.scroll += 2;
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
