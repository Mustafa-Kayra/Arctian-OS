/*
 * Arctian OS Ring-3 Terminal Metin Duzenleyici (nano / kilo tabanli)
 * Sifir ncurses bagimliligi, saf VT100/ANSI + POSIX termios (tty yoksa zarif geri dusus).
 */

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define NANO_VERSION "1.0.0"
#define NANO_TAB_STOP 4

#define CTRL_KEY(k) ((k) & 0x1f)

enum editorKey {
    BACKSPACE = 127,
    ARROW_LEFT = 1000,
    ARROW_RIGHT,
    ARROW_UP,
    ARROW_DOWN,
    DEL_KEY,
    HOME_KEY,
    END_KEY,
    PAGE_UP,
    PAGE_DOWN
};

typedef struct erow {
    int size;
    int rsize;
    char *chars;
    char *render;
} erow;

struct editorConfig {
    int cx;
    int cy;
    int rx;
    int rowoff;
    int coloff;
    int screenrows;
    int screencols;
    int numrows;
    erow *row;
    int dirty;
    int raw_mode;
    char *filename;
    char statusmsg[128];
    time_t statusmsg_time;
    struct termios orig_termios;
};

static struct editorConfig E;

static void editorSetStatusMessage(const char *fmt, ...);
static void editorRefreshScreen(void);
static char *editorPrompt(const char *prompt, void (*callback)(char *, int));

static void die(const char *s) {
    if (E.raw_mode) {
        (void)write(STDOUT_FILENO, "\x1b[2J\x1b[H", 7);
    }
    perror(s);
    exit(1);
}

static void disableRawMode(void) {
    if (E.raw_mode) {
        (void)tcsetattr(STDIN_FILENO, TCSAFLUSH, &E.orig_termios);
        E.raw_mode = 0;
    }
}

static void enableRawMode(void) {
    if (!isatty(STDIN_FILENO)) {
        E.raw_mode = 0;
        return;
    }
    if (tcgetattr(STDIN_FILENO, &E.orig_termios) == -1) {
        /* Arctian konsolu termios desteklemiyorsa tty hatasi vermeden devam et */
        E.raw_mode = 0;
        return;
    }
    E.raw_mode = 1;
    atexit(disableRawMode);

    struct termios raw = E.orig_termios;
    raw.c_iflag &= (tcflag_t)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= (tcflag_t)~(OPOST);
    raw.c_cflag |= (tcflag_t)(CS8);
    raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 1;

    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) == -1) {
        E.raw_mode = 0;
    }
}

static int editorReadKey(void) {
    ssize_t nread;
    char c = 0;
    while ((nread = read(STDIN_FILENO, &c, 1)) != 1) {
        if (nread == -1) {
            if (errno == EAGAIN || errno == EINTR) {
                continue;
            }
            return CTRL_KEY('q');
        }
        /* Non-tty (ornek: boru veya /dev/null) EOF durumunda sonsuz donguye girme */
        if (nread == 0 && !E.raw_mode) {
            return CTRL_KEY('q');
        }
    }

    if (c == '\x1b') {
        char seq[4];
        if (read(STDIN_FILENO, &seq[0], 1) != 1) return '\x1b';
        if (read(STDIN_FILENO, &seq[1], 1) != 1) return '\x1b';

        if (seq[0] == '[') {
            if (seq[1] >= '0' && seq[1] <= '9') {
                if (read(STDIN_FILENO, &seq[2], 1) != 1) return '\x1b';
                if (seq[2] == '~') {
                    switch (seq[1]) {
                        case '1': return HOME_KEY;
                        case '3': return DEL_KEY;
                        case '4': return END_KEY;
                        case '5': return PAGE_UP;
                        case '6': return PAGE_DOWN;
                        case '7': return HOME_KEY;
                        case '8': return END_KEY;
                    }
                }
            } else {
                switch (seq[1]) {
                    case 'A': return ARROW_UP;
                    case 'B': return ARROW_DOWN;
                    case 'C': return ARROW_RIGHT;
                    case 'D': return ARROW_LEFT;
                    case 'H': return HOME_KEY;
                    case 'F': return END_KEY;
                }
            }
        } else if (seq[0] == 'O') {
            switch (seq[1]) {
                case 'H': return HOME_KEY;
                case 'F': return END_KEY;
            }
        }
        return '\x1b';
    }

    return (unsigned char)c;
}

static int getCursorPosition(int *rows, int *cols) {
    char buf[32];
    unsigned int i = 0;

    if (write(STDOUT_FILENO, "\x1b[6n", 4) != 4) return -1;

    while (i < sizeof(buf) - 1) {
        if (read(STDIN_FILENO, &buf[i], 1) != 1) break;
        if (buf[i] == 'R') break;
        i++;
    }
    buf[i] = '\0';

    if (buf[0] != '\x1b' || buf[1] != '[') return -1;
    if (sscanf(&buf[2], "%d;%d", rows, cols) != 2) return -1;
    return 0;
}

static int getWindowSize(int *rows, int *cols) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *cols = ws.ws_col;
        *rows = ws.ws_row;
        return 0;
    }
    if (E.raw_mode) {
        if (write(STDOUT_FILENO, "\x1b[999C\x1b[999B", 12) == 12 &&
            getCursorPosition(rows, cols) == 0 && *rows > 0 && *cols > 0) {
            return 0;
        }
    }
    *rows = 24;
    *cols = 80;
    return 0;
}

/* --- Satir islemleri --- */

static int editorRowCxToRx(erow *row, int cx) {
    int rx = 0;
    for (int j = 0; j < cx; j++) {
        if (row->chars[j] == '\t') {
            rx += (NANO_TAB_STOP - 1) - (rx % NANO_TAB_STOP);
        }
        rx++;
    }
    return rx;
}

static int editorRowRxToCx(erow *row, int rx) {
    int cur_rx = 0;
    int cx;
    for (cx = 0; cx < row->size; cx++) {
        if (row->chars[cx] == '\t') {
            cur_rx += (NANO_TAB_STOP - 1) - (cur_rx % NANO_TAB_STOP);
        }
        cur_rx++;
        if (cur_rx > rx) return cx;
    }
    return cx;
}

static void editorUpdateRow(erow *row) {
    int tabs = 0;
    for (int j = 0; j < row->size; j++) {
        if (row->chars[j] == '\t') tabs++;
    }

    free(row->render);
    row->render = malloc((size_t)row->size + (size_t)tabs * (NANO_TAB_STOP - 1) + 1);
    if (!row->render) die("malloc");

    int idx = 0;
    for (int j = 0; j < row->size; j++) {
        if (row->chars[j] == '\t') {
            row->render[idx++] = ' ';
            while (idx % NANO_TAB_STOP != 0) row->render[idx++] = ' ';
        } else {
            row->render[idx++] = row->chars[j];
        }
    }
    row->render[idx] = '\0';
    row->rsize = idx;
}

static void editorInsertRow(int at, const char *s, size_t len) {
    if (at < 0 || at > E.numrows) return;

    erow *new_rows = realloc(E.row, sizeof(erow) * (size_t)(E.numrows + 1));
    if (!new_rows) die("realloc");
    E.row = new_rows;

    memmove(&E.row[at + 1], &E.row[at], sizeof(erow) * (size_t)(E.numrows - at));

    E.row[at].size = (int)len;
    E.row[at].chars = malloc(len + 1);
    if (!E.row[at].chars) die("malloc");
    memcpy(E.row[at].chars, s, len);
    E.row[at].chars[len] = '\0';

    E.row[at].rsize = 0;
    E.row[at].render = NULL;
    editorUpdateRow(&E.row[at]);

    E.numrows++;
    E.dirty++;
}

static void editorFreeRow(erow *row) {
    free(row->render);
    free(row->chars);
}

static void editorDelRow(int at) {
    if (at < 0 || at >= E.numrows) return;
    editorFreeRow(&E.row[at]);
    memmove(&E.row[at], &E.row[at + 1], sizeof(erow) * (size_t)(E.numrows - at - 1));
    E.numrows--;
    E.dirty++;
}

static void editorRowInsertChar(erow *row, int at, int c) {
    if (at < 0 || at > row->size) at = row->size;
    char *new_chars = realloc(row->chars, (size_t)row->size + 2);
    if (!new_chars) die("realloc");
    row->chars = new_chars;
    memmove(&row->chars[at + 1], &row->chars[at], (size_t)(row->size - at + 1));
    row->size++;
    row->chars[at] = (char)c;
    editorUpdateRow(row);
    E.dirty++;
}

static void editorRowAppendString(erow *row, const char *s, size_t len) {
    char *new_chars = realloc(row->chars, (size_t)row->size + len + 1);
    if (!new_chars) die("realloc");
    row->chars = new_chars;
    memcpy(&row->chars[row->size], s, len);
    row->size += (int)len;
    row->chars[row->size] = '\0';
    editorUpdateRow(row);
    E.dirty++;
}

static void editorRowDelChar(erow *row, int at) {
    if (at < 0 || at >= row->size) return;
    memmove(&row->chars[at], &row->chars[at + 1], (size_t)(row->size - at));
    row->size--;
    editorUpdateRow(row);
    E.dirty++;
}

/* --- Duzenleyici islemleri --- */

static void editorInsertChar(int c) {
    if (E.cy == E.numrows) {
        editorInsertRow(E.numrows, "", 0);
    }
    editorRowInsertChar(&E.row[E.cy], E.cx, c);
    E.cx++;
}

static void editorInsertNewline(void) {
    if (E.cx == 0) {
        editorInsertRow(E.cy, "", 0);
    } else {
        erow *row = &E.row[E.cy];
        editorInsertRow(E.cy + 1, &row->chars[E.cx], (size_t)(row->size - E.cx));
        row = &E.row[E.cy];
        row->size = E.cx;
        row->chars[row->size] = '\0';
        editorUpdateRow(row);
    }
    E.cy++;
    E.cx = 0;
}

static void editorDelChar(void) {
    if (E.cy == E.numrows) return;
    if (E.cx == 0 && E.cy == 0) return;

    erow *row = &E.row[E.cy];
    if (E.cx > 0) {
        editorRowDelChar(row, E.cx - 1);
        E.cx--;
    } else {
        E.cx = E.row[E.cy - 1].size;
        editorRowAppendString(&E.row[E.cy - 1], row->chars, (size_t)row->size);
        editorDelRow(E.cy);
        E.cy--;
    }
}

/* --- Dosya G/C --- */

static char *editorRowsToString(int *buflen) {
    int totlen = 0;
    for (int j = 0; j < E.numrows; j++) {
        totlen += E.row[j].size + 1;
    }
    *buflen = totlen;

    char *buf = malloc((size_t)(totlen > 0 ? totlen : 1));
    if (!buf) die("malloc");
    char *p = buf;
    for (int j = 0; j < E.numrows; j++) {
        if (E.row[j].size > 0) {
            memcpy(p, E.row[j].chars, (size_t)E.row[j].size);
            p += E.row[j].size;
        }
        *p++ = '\n';
    }
    return buf;
}

static void editorOpen(const char *filename) {
    free(E.filename);
    E.filename = strdup(filename);
    if (!E.filename) die("strdup");

    FILE *fp = fopen(filename, "r");
    if (!fp) {
        if (errno == ENOENT) {
            editorSetStatusMessage("Yeni dosya: %s", filename);
            return;
        }
        die("fopen");
    }

    char *line = NULL;
    size_t linecap = 0;
    ssize_t linelen;
    while ((linelen = getline(&line, &linecap, fp)) != -1) {
        while (linelen > 0 && (line[linelen - 1] == '\n' || line[linelen - 1] == '\r')) {
            linelen--;
        }
        editorInsertRow(E.numrows, line, (size_t)linelen);
    }
    free(line);
    fclose(fp);
    E.dirty = 0;
}

static void editorSave(void) {
    if (E.filename == NULL) {
        E.filename = editorPrompt("Kaydet (Dosya adi): %s (ESC iptal)", NULL);
        if (E.filename == NULL) {
            editorSetStatusMessage("Kaydetme iptal edildi.");
            return;
        }
    }

    int len = 0;
    char *buf = editorRowsToString(&len);

    int fd = open(E.filename, O_RDWR | O_CREAT, 0644);
    if (fd != -1) {
        if (ftruncate(fd, (off_t)len) != -1) {
            ssize_t written = 0;
            while (written < len) {
                ssize_t n = write(fd, buf + written, (size_t)(len - written));
                if (n <= 0) {
                    if (n < 0 && errno == EINTR) continue;
                    break;
                }
                written += n;
            }
            if (written == len) {
                close(fd);
                free(buf);
                E.dirty = 0;
                editorSetStatusMessage("%d bayt diske yazildi (%s)", len, E.filename);
                return;
            }
        }
        close(fd);
    }

    free(buf);
    editorSetStatusMessage("Kaydetme hatasi: %s", strerror(errno));
}

/* --- Arama (Ctrl+F) --- */

static void editorFindCallback(char *query, int key) {
    static int last_match = -1;
    static int direction = 1;

    if (key == '\r' || key == '\n' || key == '\x1b') {
        last_match = -1;
        direction = 1;
        return;
    } else if (key == ARROW_RIGHT || key == ARROW_DOWN) {
        direction = 1;
    } else if (key == ARROW_LEFT || key == ARROW_UP) {
        direction = -1;
    } else {
        last_match = -1;
        direction = 1;
    }

    if (last_match == -1) direction = 1;
    int current = last_match;
    for (int i = 0; i < E.numrows; i++) {
        current += direction;
        if (current == -1) current = E.numrows - 1;
        else if (current == E.numrows) current = 0;

        erow *row = &E.row[current];
        char *match = strstr(row->render, query);
        if (match) {
            last_match = current;
            E.cy = current;
            E.cx = editorRowRxToCx(row, (int)(match - row->render));
            E.rowoff = E.numrows;
            break;
        }
    }
}

static void editorFind(void) {
    int saved_cx = E.cx;
    int saved_cy = E.cy;
    int saved_coloff = E.coloff;
    int saved_rowoff = E.rowoff;

    char *query = editorPrompt("Ara: %s (ESC iptal | Oklar sonraki/onceki | Enter git)",
                               editorFindCallback);
    if (query) {
        free(query);
    } else {
        E.cx = saved_cx;
        E.cy = saved_cy;
        E.coloff = saved_coloff;
        E.rowoff = saved_rowoff;
    }
}

/* --- Ekran tamponu ve cizim --- */

struct abuf {
    char *b;
    int len;
};

#define ABUF_INIT {NULL, 0}

static void abAppend(struct abuf *ab, const char *s, int len) {
    char *new_b = realloc(ab->b, (size_t)(ab->len + len));
    if (new_b == NULL) return;
    memcpy(&new_b[ab->len], s, (size_t)len);
    ab->b = new_b;
    ab->len += len;
}

static void abFree(struct abuf *ab) {
    free(ab->b);
}

static void editorScroll(void) {
    E.rx = 0;
    if (E.cy < E.numrows) {
        E.rx = editorRowCxToRx(&E.row[E.cy], E.cx);
    }

    if (E.cy < E.rowoff) {
        E.rowoff = E.cy;
    }
    if (E.cy >= E.rowoff + E.screenrows) {
        E.rowoff = E.cy - E.screenrows + 1;
    }
    if (E.rx < E.coloff) {
        E.coloff = E.rx;
    }
    if (E.rx >= E.coloff + E.screencols) {
        E.coloff = E.rx - E.screencols + 1;
    }
}

static void editorDrawRows(struct abuf *ab) {
    for (int y = 0; y < E.screenrows; y++) {
        int filerow = y + E.rowoff;
        if (filerow >= E.numrows) {
            if (E.numrows == 0 && y == E.screenrows / 3) {
                char welcome[96];
                int welcomelen = snprintf(welcome, sizeof(welcome),
                    "Arctian Nano (kilo) -- surum %s", NANO_VERSION);
                if (welcomelen > E.screencols) welcomelen = E.screencols;
                int padding = (E.screencols - welcomelen) / 2;
                if (padding) {
                    abAppend(ab, "~", 1);
                    padding--;
                }
                while (padding--) abAppend(ab, " ", 1);
                abAppend(ab, welcome, welcomelen);
            } else {
                abAppend(ab, "~", 1);
            }
        } else {
            int len = E.row[filerow].rsize - E.coloff;
            if (len < 0) len = 0;
            if (len > E.screencols) len = E.screencols;
            if (len > 0) {
                abAppend(ab, &E.row[filerow].render[E.coloff], len);
            }
        }

        abAppend(ab, "\x1b[K", 3);
        abAppend(ab, "\r\n", 2);
    }
}

static void editorDrawStatusBar(struct abuf *ab) {
    abAppend(ab, "\x1b[7m", 4);
    char status[128], rstatus[64];
    int len = snprintf(status, sizeof(status), " %.32s - %d satir %s",
        E.filename ? E.filename : "[Yeni Dosya]", E.numrows,
        E.dirty ? "(degistirildi)" : "");
    int rlen = snprintf(rstatus, sizeof(rstatus), "Satir %d/%d  Sutun %d ",
        E.cy + 1, E.numrows > 0 ? E.numrows : 1, E.cx + 1);
    if (len > E.screencols) len = E.screencols;
    abAppend(ab, status, len);
    while (len < E.screencols) {
        if (E.screencols - len == rlen) {
            abAppend(ab, rstatus, rlen);
            break;
        } else {
            abAppend(ab, " ", 1);
            len++;
        }
    }
    abAppend(ab, "\x1b[m", 3);
    abAppend(ab, "\r\n", 2);
}

static void editorDrawMessageBar(struct abuf *ab) {
    abAppend(ab, "\x1b[K", 3);
    const char *help = "^S Kaydet | ^Q Cik | ^F Ara | Ok/Home/End/PgUp/PgDn";
    int show_msg = (E.statusmsg[0] != '\0' && (time(NULL) - E.statusmsg_time < 5));
    const char *text = show_msg ? E.statusmsg : help;
    int msglen = (int)strlen(text);
    if (msglen > E.screencols) msglen = E.screencols;
    abAppend(ab, text, msglen);
}

static void editorRefreshScreen(void) {
    editorScroll();

    struct abuf ab = ABUF_INIT;
    abAppend(&ab, "\x1b[?25l", 6);
    abAppend(&ab, "\x1b[H", 3);

    editorDrawRows(&ab);
    editorDrawStatusBar(&ab);
    editorDrawMessageBar(&ab);

    char buf[32];
    snprintf(buf, sizeof(buf), "\x1b[%d;%dH",
             (E.cy - E.rowoff) + 1,
             (E.rx - E.coloff) + 1);
    abAppend(&ab, buf, (int)strlen(buf));
    abAppend(&ab, "\x1b[?25h", 6);

    (void)write(STDOUT_FILENO, ab.b, (size_t)ab.len);
    abFree(&ab);
}

static void editorSetStatusMessage(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(E.statusmsg, sizeof(E.statusmsg), fmt, ap);
    va_end(ap);
    E.statusmsg_time = time(NULL);
}

/* --- Girdi islemleri --- */

static char *editorPrompt(const char *prompt, void (*callback)(char *, int)) {
    size_t bufsize = 128;
    char *buf = malloc(bufsize);
    if (!buf) die("malloc");

    size_t buflen = 0;
    buf[0] = '\0';

    while (1) {
        editorSetStatusMessage(prompt, buf);
        editorRefreshScreen();

        int c = editorReadKey();
        if (c == DEL_KEY || c == CTRL_KEY('h') || c == BACKSPACE) {
            if (buflen != 0) buf[--buflen] = '\0';
        } else if (c == '\x1b' || c == CTRL_KEY('q')) {
            editorSetStatusMessage("");
            if (callback) callback(buf, '\x1b');
            free(buf);
            return NULL;
        } else if (c == '\r' || c == '\n') {
            if (buflen != 0) {
                editorSetStatusMessage("");
                if (callback) callback(buf, c);
                return buf;
            }
        } else if (!iscntrl(c) && c < 128) {
            if (buflen == bufsize - 1) {
                bufsize *= 2;
                char *new_buf = realloc(buf, bufsize);
                if (!new_buf) die("realloc");
                buf = new_buf;
            }
            buf[buflen++] = (char)c;
            buf[buflen] = '\0';
        }

        if (callback) callback(buf, c);
    }
}

static void editorMoveCursor(int key) {
    erow *row = (E.cy >= E.numrows) ? NULL : &E.row[E.cy];

    switch (key) {
        case ARROW_LEFT:
            if (E.cx != 0) {
                E.cx--;
            } else if (E.cy > 0) {
                E.cy--;
                E.cx = E.row[E.cy].size;
            }
            break;
        case ARROW_RIGHT:
            if (row && E.cx < row->size) {
                E.cx++;
            } else if (row && E.cx == row->size) {
                E.cy++;
                E.cx = 0;
            }
            break;
        case ARROW_UP:
            if (E.cy != 0) E.cy--;
            break;
        case ARROW_DOWN:
            if (E.cy < E.numrows) E.cy++;
            break;
    }

    row = (E.cy >= E.numrows) ? NULL : &E.row[E.cy];
    int rowlen = row ? row->size : 0;
    if (E.cx > rowlen) E.cx = rowlen;
}

static int confirmQuitIfDirty(void) {
    if (!E.dirty) return 1;
    editorSetStatusMessage("Kaydedilmemis degisiklikler! Cikmak icin Ctrl+Q veya 'e' basin, iptal icin diger tus.");
    editorRefreshScreen();
    int c = editorReadKey();
    if (c == CTRL_KEY('q') || c == 'e' || c == 'E' || c == 'y' || c == 'Y') {
        return 1;
    }
    editorSetStatusMessage("Cikis iptal edildi.");
    return 0;
}

static void editorProcessKeypress(void) {
    int c = editorReadKey();

    switch (c) {
        case '\r':
        case '\n':
            editorInsertNewline();
            break;

        case CTRL_KEY('q'):
            if (!confirmQuitIfDirty()) return;
            (void)write(STDOUT_FILENO, "\x1b[2J\x1b[H", 7);
            exit(0);

        case CTRL_KEY('s'):
            editorSave();
            break;

        case CTRL_KEY('f'):
            editorFind();
            break;

        case HOME_KEY:
            E.cx = 0;
            break;

        case END_KEY:
            if (E.cy < E.numrows) {
                E.cx = E.row[E.cy].size;
            }
            break;

        case BACKSPACE:
        case CTRL_KEY('h'):
            editorDelChar();
            break;

        case DEL_KEY:
            editorMoveCursor(ARROW_RIGHT);
            editorDelChar();
            break;

        case PAGE_UP:
        case PAGE_DOWN: {
            if (c == PAGE_UP) {
                E.cy = E.rowoff;
            } else {
                E.cy = E.rowoff + E.screenrows - 1;
                if (E.cy > E.numrows) E.cy = E.numrows;
            }
            int times = E.screenrows;
            while (times--) {
                editorMoveCursor(c == PAGE_UP ? ARROW_UP : ARROW_DOWN);
            }
            break;
        }

        case ARROW_UP:
        case ARROW_DOWN:
        case ARROW_LEFT:
        case ARROW_RIGHT:
            editorMoveCursor(c);
            break;

        case CTRL_KEY('l'):
        case '\x1b':
            break;

        default:
            if (!iscntrl(c) || c == '\t') {
                editorInsertChar(c);
            }
            break;
    }
}

static void initEditor(void) {
    E.cx = 0;
    E.cy = 0;
    E.rx = 0;
    E.rowoff = 0;
    E.coloff = 0;
    E.numrows = 0;
    E.row = NULL;
    E.dirty = 0;
    E.filename = NULL;
    E.statusmsg[0] = '\0';
    E.statusmsg_time = 0;

    if (getWindowSize(&E.screenrows, &E.screencols) == -1) {
        die("getWindowSize");
    }
    if (E.screenrows > 2) {
        E.screenrows -= 2;
    } else {
        E.screenrows = 1;
    }
}

int main(int argc, char *argv[]) {
    if (argc >= 2 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0)) {
        printf("Arctian nano (kilo) %s\n", NANO_VERSION);
        return 0;
    }
    if (argc >= 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        printf("Kullanim: nano [dosya]\n"
               "Kisayollar:\n"
               "  Ctrl+S : Kaydet\n"
               "  Ctrl+Q : Cik (degisiklik varsa onay ister)\n"
               "  Ctrl+F : Ara\n"
               "  Ok tuslari, Home, End, PgUp, PgDn, Backspace, Delete, Enter\n");
        return 0;
    }

    enableRawMode();
    initEditor();
    if (argc >= 2) {
        editorOpen(argv[1]);
    }

    editorSetStatusMessage("YARDIM: Ctrl+S = Kaydet | Ctrl+Q = Cik | Ctrl+F = Ara");

    while (1) {
        editorRefreshScreen();
        editorProcessKeypress();
    }

    return 0;
}
