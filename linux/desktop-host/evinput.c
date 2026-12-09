/*
 * evinput.c — /dev/input üzerinden doğrudan girdi (evdev).
 *
 * SDL dummy video sürücüsünde SDL kendi girdi okuyucusu yoktur; bu modül
 * klavye ve fare/tablet aygıtlarını keşfedip olayları SDL olay kuyruğuna
 * (SDL_PushEvent) aktarır. Böylece main.c'deki SDL olay işleme kodu
 * değişmeden kalır.
 *
 * Klavye düzeni: ABD (US). Türkçe düzen desteği A5+ kapsamındadır.
 */
#define _GNU_SOURCE
#include <SDL2/SDL.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define MAXDEV 16

struct dev {
	int fd;
	int is_kbd;
	int is_ptr;
	int abs_max_x, abs_max_y;
};

static struct dev s_devs[MAXDEV];
static int        s_ndevs;
static int        s_mods;             /* KMOD_* birikimi */
static int        s_mx, s_my;
static int        s_scr_w = 1280, s_scr_h = 720;
static int        s_motion_pending;
static volatile int s_run = 1;
static uint8_t    s_sc_state[SDL_NUM_SCANCODES];
static int        s_lalt_down;

/* Linux tuş kodu → SDL tarama kodu */
static const Uint8 KEY2SC[] = {
	[KEY_ESC] = SDL_SCANCODE_ESCAPE,
	[KEY_1] = SDL_SCANCODE_1, [KEY_2] = SDL_SCANCODE_2, [KEY_3] = SDL_SCANCODE_3,
	[KEY_4] = SDL_SCANCODE_4, [KEY_5] = SDL_SCANCODE_5, [KEY_6] = SDL_SCANCODE_6,
	[KEY_7] = SDL_SCANCODE_7, [KEY_8] = SDL_SCANCODE_8, [KEY_9] = SDL_SCANCODE_9,
	[KEY_0] = SDL_SCANCODE_0,
	[KEY_MINUS] = SDL_SCANCODE_MINUS, [KEY_EQUAL] = SDL_SCANCODE_EQUALS,
	[KEY_BACKSPACE] = SDL_SCANCODE_BACKSPACE, [KEY_TAB] = SDL_SCANCODE_TAB,
	[KEY_Q] = SDL_SCANCODE_Q, [KEY_W] = SDL_SCANCODE_W, [KEY_E] = SDL_SCANCODE_E,
	[KEY_R] = SDL_SCANCODE_R, [KEY_T] = SDL_SCANCODE_T, [KEY_Y] = SDL_SCANCODE_Y,
	[KEY_U] = SDL_SCANCODE_U, [KEY_I] = SDL_SCANCODE_I, [KEY_O] = SDL_SCANCODE_O,
	[KEY_P] = SDL_SCANCODE_P,
	[KEY_LEFTBRACE] = SDL_SCANCODE_LEFTBRACKET, [KEY_RIGHTBRACE] = SDL_SCANCODE_RIGHTBRACKET,
	[KEY_ENTER] = SDL_SCANCODE_RETURN, [KEY_LEFTCTRL] = SDL_SCANCODE_LCTRL,
	[KEY_A] = SDL_SCANCODE_A, [KEY_S] = SDL_SCANCODE_S, [KEY_D] = SDL_SCANCODE_D,
	[KEY_F] = SDL_SCANCODE_F, [KEY_G] = SDL_SCANCODE_G, [KEY_H] = SDL_SCANCODE_H,
	[KEY_J] = SDL_SCANCODE_J, [KEY_K] = SDL_SCANCODE_K, [KEY_L] = SDL_SCANCODE_L,
	[KEY_SEMICOLON] = SDL_SCANCODE_SEMICOLON, [KEY_APOSTROPHE] = SDL_SCANCODE_APOSTROPHE,
	[KEY_GRAVE] = SDL_SCANCODE_GRAVE, [KEY_LEFTSHIFT] = SDL_SCANCODE_LSHIFT,
	[KEY_BACKSLASH] = SDL_SCANCODE_BACKSLASH,
	[KEY_Z] = SDL_SCANCODE_Z, [KEY_X] = SDL_SCANCODE_X, [KEY_C] = SDL_SCANCODE_C,
	[KEY_V] = SDL_SCANCODE_V, [KEY_B] = SDL_SCANCODE_B, [KEY_N] = SDL_SCANCODE_N,
	[KEY_M] = SDL_SCANCODE_M,
	[KEY_COMMA] = SDL_SCANCODE_COMMA, [KEY_DOT] = SDL_SCANCODE_PERIOD,
	[KEY_SLASH] = SDL_SCANCODE_SLASH, [KEY_RIGHTSHIFT] = SDL_SCANCODE_RSHIFT,
	[KEY_LEFTALT] = SDL_SCANCODE_LALT, [KEY_SPACE] = SDL_SCANCODE_SPACE,
	[KEY_CAPSLOCK] = SDL_SCANCODE_CAPSLOCK,
	[KEY_F1] = SDL_SCANCODE_F1, [KEY_F2] = SDL_SCANCODE_F2, [KEY_F3] = SDL_SCANCODE_F3,
	[KEY_F4] = SDL_SCANCODE_F4, [KEY_F5] = SDL_SCANCODE_F5, [KEY_F6] = SDL_SCANCODE_F6,
	[KEY_F7] = SDL_SCANCODE_F7, [KEY_F8] = SDL_SCANCODE_F8, [KEY_F9] = SDL_SCANCODE_F9,
	[KEY_F10] = SDL_SCANCODE_F10, [KEY_F11] = SDL_SCANCODE_F11, [KEY_F12] = SDL_SCANCODE_F12,
	[KEY_NUMLOCK] = SDL_SCANCODE_NUMLOCKCLEAR,
	[KEY_KP7] = SDL_SCANCODE_KP_7, [KEY_KP8] = SDL_SCANCODE_KP_8, [KEY_KP9] = SDL_SCANCODE_KP_9,
	[KEY_KPMINUS] = SDL_SCANCODE_KP_MINUS,
	[KEY_KP4] = SDL_SCANCODE_KP_4, [KEY_KP5] = SDL_SCANCODE_KP_5, [KEY_KP6] = SDL_SCANCODE_KP_6,
	[KEY_KPPLUS] = SDL_SCANCODE_KP_PLUS,
	[KEY_KP1] = SDL_SCANCODE_KP_1, [KEY_KP2] = SDL_SCANCODE_KP_2, [KEY_KP3] = SDL_SCANCODE_KP_3,
	[KEY_KP0] = SDL_SCANCODE_KP_0, [KEY_KPDOT] = SDL_SCANCODE_KP_PERIOD,
	[KEY_RIGHTCTRL] = SDL_SCANCODE_RCTRL, [KEY_KPSLASH] = SDL_SCANCODE_KP_DIVIDE,
	[KEY_RIGHTALT] = SDL_SCANCODE_RALT,
	[KEY_HOME] = SDL_SCANCODE_HOME, [KEY_UP] = SDL_SCANCODE_UP,
	[KEY_PAGEUP] = SDL_SCANCODE_PAGEUP, [KEY_LEFT] = SDL_SCANCODE_LEFT,
	[KEY_RIGHT] = SDL_SCANCODE_RIGHT, [KEY_END] = SDL_SCANCODE_END,
	[KEY_DOWN] = SDL_SCANCODE_DOWN, [KEY_PAGEDOWN] = SDL_SCANCODE_PAGEDOWN,
	[KEY_INSERT] = SDL_SCANCODE_INSERT, [KEY_DELETE] = SDL_SCANCODE_DELETE,
	[KEY_LEFTMETA] = SDL_SCANCODE_LGUI, [KEY_RIGHTMETA] = SDL_SCANCODE_RGUI,
};

/* Linux tuş kodu → {normal, shift} karakteri (0 = metin yok) */
static const char KEY2CH[128][2] = {
	[KEY_1] = {'1', '!'}, [KEY_2] = {'2', '@'}, [KEY_3] = {'3', '#'},
	[KEY_4] = {'4', '$'}, [KEY_5] = {'5', '%'}, [KEY_6] = {'6', '^'},
	[KEY_7] = {'7', '&'}, [KEY_8] = {'8', '*'}, [KEY_9] = {'9', '('},
	[KEY_0] = {'0', ')'},
	[KEY_MINUS] = {'-', '_'}, [KEY_EQUAL] = {'=', '+'},
	[KEY_Q] = {'q', 'Q'}, [KEY_W] = {'w', 'W'}, [KEY_E] = {'e', 'E'},
	[KEY_R] = {'r', 'R'}, [KEY_T] = {'t', 'T'}, [KEY_Y] = {'y', 'Y'},
	[KEY_U] = {'u', 'U'}, [KEY_I] = {'i', 'I'}, [KEY_O] = {'o', 'O'},
	[KEY_P] = {'p', 'P'},
	[KEY_LEFTBRACE] = {'[', '{'}, [KEY_RIGHTBRACE] = {']', '}'},
	[KEY_A] = {'a', 'A'}, [KEY_S] = {'s', 'S'}, [KEY_D] = {'d', 'D'},
	[KEY_F] = {'f', 'F'}, [KEY_G] = {'g', 'G'}, [KEY_H] = {'h', 'H'},
	[KEY_J] = {'j', 'J'}, [KEY_K] = {'k', 'K'}, [KEY_L] = {'l', 'L'},
	[KEY_SEMICOLON] = {';', ':'}, [KEY_APOSTROPHE] = {'\'', '"'},
	[KEY_GRAVE] = {'`', '~'}, [KEY_BACKSLASH] = {'\\', '|'},
	[KEY_Z] = {'z', 'Z'}, [KEY_X] = {'x', 'X'}, [KEY_C] = {'c', 'C'},
	[KEY_V] = {'v', 'V'}, [KEY_B] = {'b', 'B'}, [KEY_N] = {'n', 'N'},
	[KEY_M] = {'m', 'M'},
	[KEY_COMMA] = {',', '<'}, [KEY_DOT] = {'.', '>'}, [KEY_SLASH] = {'/', '?'},
	[KEY_SPACE] = {' ', ' '},
};

static int bit_set(const unsigned char *bits, int bit) {
	return bits[bit / 8] & (1u << (bit % 8));
}

const uint8_t *evinput_keystate(void) { return s_sc_state; }

static void push_key(SDL_Scancode sc, int down, Uint16 repeat) {
	if (sc == SDL_SCANCODE_UNKNOWN) return;
	s_sc_state[sc] = down ? 1 : 0;
	SDL_Event ev = {0};
	ev.key.type = down ? SDL_KEYDOWN : SDL_KEYUP;
	ev.key.keysym.scancode = sc;
	ev.key.keysym.sym = SDL_GetKeyFromScancode(sc);
	ev.key.keysym.mod = (Uint16)s_mods;
	ev.key.repeat = repeat;
	SDL_PushEvent(&ev);
}

static void push_text(char c) {
	SDL_Event ev = {0};
	ev.type = SDL_TEXTINPUT;
	ev.text.text[0] = c;
	SDL_PushEvent(&ev);
}

static void push_motion(int x, int y) {
	SDL_Event ev = {0};
	ev.type = SDL_MOUSEMOTION;
	ev.motion.x = x;
	ev.motion.y = y;
	SDL_PushEvent(&ev);
}

static void push_button(int btn, int down) {
	SDL_Event ev = {0};
	ev.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
	ev.button.button = (Uint8)btn;
	ev.button.state = down ? SDL_PRESSED : SDL_RELEASED;
	SDL_PushEvent(&ev);
}

static void push_wheel(int dir) {
	SDL_Event ev = {0};
	ev.type = SDL_MOUSEWHEEL;
	ev.wheel.y = dir;
	SDL_PushEvent(&ev);
}

static void (*s_key_raw_hook)(int code, int down);

void evinput_set_key_hook(void (*fn)(int code, int down)) { s_key_raw_hook = fn; }

static void handle_key(__u16 code, __s32 value) {
	int down = value != 0;
	int kmod = 0;
	switch (code) {
	case KEY_LEFTCTRL: case KEY_RIGHTCTRL: kmod = KMOD_CTRL; break;
	case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: kmod = KMOD_SHIFT; break;
	case KEY_LEFTALT: case KEY_RIGHTALT: kmod = KMOD_ALT; break;
	case KEY_LEFTMETA: case KEY_RIGHTMETA: kmod = KMOD_GUI; break;
	}
	if (kmod) {
		if (down) s_mods |= kmod;
		else s_mods &= ~kmod;
	}
	if (code == KEY_LEFTALT) s_lalt_down = down;
	Uint8 sc = code < (int)(sizeof KEY2SC / sizeof KEY2SC[0]) ? KEY2SC[code] : 0;
	push_key((SDL_Scancode)sc, down, 0);
	if (s_key_raw_hook) s_key_raw_hook((int)code, down);
	/* Kısayol birleşimlerinde metin üretilmez (Ctrl+C 'c' eklememeli);
	 * sağ Alt (AltGr) metin üretmeye devam eder. */
	if (down && !kmod && code < 128 &&
	    !(s_mods & (KMOD_CTRL | KMOD_GUI)) && !s_lalt_down) {
		char c = (s_mods & KMOD_SHIFT) ? KEY2CH[code][1] : KEY2CH[code][0];
		if (c) push_text(c);
	}
}

static void *evinput_thread(void *arg) {
	(void)arg;
	struct pollfd fds[MAXDEV];
	while (s_run) {
		for (int i = 0; i < s_ndevs; i++) { fds[i].fd = s_devs[i].fd; fds[i].events = POLLIN; }
		int n = poll(fds, s_ndevs, 100);
		if (n <= 0) continue;
		for (int i = 0; i < s_ndevs; i++) {
			if (!(fds[i].revents & POLLIN)) continue;
			struct input_event ev;
			while (read(s_devs[i].fd, &ev, sizeof ev) == (ssize_t)sizeof ev) {
				struct dev *d = &s_devs[i];
				switch (ev.type) {
				case EV_KEY:
					if (d->is_kbd) handle_key(ev.code, ev.value);
					else if (ev.code == BTN_LEFT) push_button(SDL_BUTTON_LEFT, ev.value);
					else if (ev.code == BTN_RIGHT) push_button(SDL_BUTTON_RIGHT, ev.value);
					else if (ev.code == BTN_MIDDLE) push_button(SDL_BUTTON_MIDDLE, ev.value);
					break;
				case EV_ABS:
					if (!d->is_ptr) break;
					if (ev.code == ABS_X) {
						s_mx = d->abs_max_x > 0 ? (int)((int64_t)ev.value * s_scr_w / (d->abs_max_x + 1)) : 0;
						s_motion_pending = 1;
					} else if (ev.code == ABS_Y) {
						s_my = d->abs_max_y > 0 ? (int)((int64_t)ev.value * s_scr_h / (d->abs_max_y + 1)) : 0;
						s_motion_pending = 1;
					}
					break;
				case EV_REL:
					if (!d->is_ptr) break;
					if (ev.code == REL_X) { s_mx += ev.value; s_motion_pending = 1; }
					else if (ev.code == REL_Y) { s_my += ev.value; s_motion_pending = 1; }
					else if (ev.code == REL_WHEEL) push_wheel(ev.value);
					break;
				case EV_SYN:
					if (s_motion_pending) {
						if (s_mx < 0) s_mx = 0;
						if (s_my < 0) s_my = 0;
						if (s_mx >= s_scr_w) s_mx = s_scr_w - 1;
						if (s_my >= s_scr_h) s_my = s_scr_h - 1;
						push_motion(s_mx, s_my);
						s_motion_pending = 0;
					}
					break;
				}
			}
		}
	}
	return NULL;
}

static void probe(const char *path) {
	if (s_ndevs >= MAXDEV) return;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) return;
	unsigned char bits[(EV_MAX + 7) / 8] = {0};
	unsigned char keybits[(KEY_MAX + 7) / 8] = {0};
	unsigned char absbits[(ABS_MAX + 7) / 8] = {0};
	if (ioctl(fd, EVIOCGBIT(0, sizeof bits), bits) < 0) { close(fd); return; }
	int has_key = bit_set(bits, EV_KEY);
	int has_abs = bit_set(bits, EV_ABS);
	int has_rel = bit_set(bits, EV_REL);
	int is_kbd = 0, is_ptr = 0;
	if (has_key && ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keybits), keybits) >= 0)
		is_kbd = bit_set(keybits, KEY_Q) && bit_set(keybits, KEY_SPACE);
	if (has_key && !is_kbd && ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keybits), keybits) >= 0)
		is_ptr = bit_set(keybits, BTN_LEFT) || bit_set(keybits, BTN_TOUCH);
	if (!is_ptr && (has_abs || has_rel)) is_ptr = 1;
	if (!is_kbd && !is_ptr) { close(fd); return; }

	struct dev *d = &s_devs[s_ndevs];
	memset(d, 0, sizeof *d);
	d->fd = fd;
	d->is_kbd = is_kbd;
	d->is_ptr = is_ptr;
	if (is_ptr && has_abs && ioctl(fd, EVIOCGBIT(EV_ABS, sizeof absbits), absbits) >= 0) {
		struct input_absinfo ai;
		if (!ioctl(fd, EVIOCGABS(ABS_X), &ai)) d->abs_max_x = ai.maximum;
		if (!ioctl(fd, EVIOCGABS(ABS_Y), &ai)) d->abs_max_y = ai.maximum;
	}
	if (is_kbd) fprintf(stderr, "[evinput] klavye: %s\n", path);
	if (is_ptr) fprintf(stderr, "[evinput] işaretçi: %s\n", path);
	s_ndevs++;
}

int evinput_start(int scr_w, int scr_h) {
	s_scr_w = scr_w;
	s_scr_h = scr_h;
	s_mx = scr_w / 2;
	s_my = scr_h / 2;
	DIR *dir = opendir("/dev/input");
	if (!dir) return -1;
	struct dirent *de;
	while ((de = readdir(dir))) {
		if (strncmp(de->d_name, "event", 5)) continue;
		char path[64];
		snprintf(path, sizeof path, "/dev/input/%s", de->d_name);
		probe(path);
	}
	closedir(dir);
	if (!s_ndevs) return -1;
	SDL_Thread *th = SDL_CreateThread(evinput_thread, "evinput", NULL);
	if (!th) return -1;
	SDL_DetachThread(th);
	return 0;
}

void evinput_stop(void) {
	s_run = 0;
	for (int i = 0; i < s_ndevs; i++) close(s_devs[i].fd);
	s_ndevs = 0;
}
