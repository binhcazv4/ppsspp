// Galaxy J2 Prime (libhybris): no window system, so touches and the keys
// under the screen are read straight from evdev and handed to PPSSPP.
#ifdef USING_HYBRIS
#include <dirent.h>
#include <stdlib.h>
#include <signal.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <thread>
#include <vector>

#include "SDL3/SDL.h"
#include "Common/Input/InputState.h"
#include "Common/System/Display.h"
#include "Common/System/NativeApp.h"
#include "Common/TimeUtil.h"

static bool HasBit(const unsigned long *bits, int bit) {
	return (bits[bit / (8 * sizeof(long))] >> (bit % (8 * sizeof(long)))) & 1;
}

static void Run() {
	std::vector<pollfd> fds;
	std::vector<bool> isTouch;
	DIR *d = opendir("/dev/input");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (strncmp(e->d_name, "event", 5)) continue;
		std::string p = std::string("/dev/input/") + e->d_name;
		int fd = open(p.c_str(), O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		unsigned long abs[ABS_MAX / (8 * sizeof(long)) + 1] = {};
		unsigned long key[KEY_MAX / (8 * sizeof(long)) + 1] = {};
		ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
		ioctl(fd, EVIOCGBIT(EV_KEY, sizeof key), key);
		bool touch = HasBit(abs, ABS_MT_POSITION_X);
		bool keys = HasBit(key, KEY_BACK) || HasBit(key, KEY_HOMEPAGE) || HasBit(key, KEY_VOLUMEUP);
		if (!touch && !keys) { close(fd); continue; }
		fds.push_back({ fd, POLLIN, 0 });
		isTouch.push_back(touch);
	}
	if (d) closedir(d);

	// J2_HWC_ROTATE (libj2hwc): the picture is turned onto the portrait panel,
	// so touches are turned back into the landscape window's coordinates
	const char *rs = getenv("J2_GL_ROTATE");
	if (!rs) rs = getenv("J2_HWC_ROTATE");
	int rot = rs ? atoi(rs) : 0;
	int panelW = 540, panelH = 960;
	for (size_t i = 0; i < fds.size(); i++) {
		if (!isTouch[i]) continue;
		input_absinfo ax{}, ay{};
		if (ioctl(fds[i].fd, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 && ax.maximum > 0) panelW = ax.maximum + 1;
		if (ioctl(fds[i].fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay) == 0 && ay.maximum > 0) panelH = ay.maximum + 1;
	}

	const int MAXS = 10;
	struct Slot { int id = -1, x = 0, y = 0; bool dirty = false, wasDown = false; } s[MAXS];
	int slot = 0;
	for (;;) {
		if (poll(fds.data(), fds.size(), -1) <= 0) continue;
		for (size_t i = 0; i < fds.size(); i++) {
			if (!(fds[i].revents & POLLIN)) continue;
			input_event ev[64];
			int n = read(fds[i].fd, ev, sizeof ev);
			for (int k = 0; k < n / (int)sizeof(input_event); k++) {
				const input_event &v = ev[k];
				if (isTouch[i]) {
					if (v.type == EV_ABS) {
						if (v.code == ABS_MT_SLOT) slot = v.value < MAXS ? v.value : MAXS - 1;
						else if (v.code == ABS_MT_TRACKING_ID) { s[slot].id = v.value; s[slot].dirty = true; }
						else if (v.code == ABS_MT_POSITION_X) { s[slot].x = v.value; s[slot].dirty = true; }
						else if (v.code == ABS_MT_POSITION_Y) { s[slot].y = v.value; s[slot].dirty = true; }
					} else if (v.type == EV_SYN && v.code == SYN_REPORT) {
						for (int j = 0; j < MAXS; j++) {
							if (!s[j].dirty) continue;
							s[j].dirty = false;
							TouchInput t{};
							t.id = j;
							int px = s[j].x, py = s[j].y, wx = px, wy = py;
							if (rot == 90) { wx = py; wy = panelW - 1 - px; }
							else if (rot == 270) { wx = panelH - 1 - py; wy = px; }
							t.x = wx * g_display.dpi_scale_x;
							t.y = wy * g_display.dpi_scale_y;
							t.timestamp = time_now_d();
							bool down = s[j].id >= 0;
							t.flags = down ? (s[j].wasDown ? TouchInputFlags::MOVE : TouchInputFlags::DOWN) : TouchInputFlags::UP;
							if (!down && !s[j].wasDown) continue;
							s[j].wasDown = down;
							NativeTouch(t);
						}
					}
				} else if (v.type == EV_KEY && v.value != 2) {
					InputKeyCode code = NKCODE_UNKNOWN;
					switch (v.code) {
					case KEY_BACK: code = NKCODE_BACK; break;          // pause menu / back
					case KEY_HOMEPAGE: case KEY_HOME:
						// Home: PPSSPP goes to the background, frozen where it is;
						// j2-psp sees it stopped and brings the shell back. Opening
						// it again continues it; closing it from the recent apps quits.
						if (v.value == 1)
							kill(getpid(), SIGSTOP);
						continue;
					case KEY_VOLUMEUP: code = NKCODE_VOLUME_UP; break;
					case KEY_VOLUMEDOWN: code = NKCODE_VOLUME_DOWN; break;
					default: break;
					}
					if (code == NKCODE_UNKNOWN) continue;
					KeyInput key{};
					key.deviceId = DEVICE_ID_KEYBOARD;
					key.keyCode = code;
					key.flags = v.value ? KeyInputFlags::DOWN : KeyInputFlags::UP;
					NativeKey(key);
				}
			}
		}
	}
}

void HybrisInput_Start() {
	std::thread(Run).detach();
}
#endif
