/* Keys are named as Chimera names them: by their place on the keyboard, as
 * the key at that place on a US keyboard, whatever the layout makes it (a
 * French keyboard's A key, where a US keyboard has Q, is "Q"), or with
 * alternate keyboard layouts, on Windows, by what the layout makes it; the
 * modifier keys merged ("Shift") or each side its own ("LeftShift"); and a
 * combination written in Chimera's order with the sides held. Key events
 * are made here with the codes each system's keyboard gives. */
#include "../key_names.hpp"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QKeyEvent>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {
int checks = 0, failed = 0;

void check(bool ok, const char *what, int line)
{
	checks++;
	if (ok) return;
	failed++;
	std::printf("FAIL %s:%d: %s\n", __FILE__, line, what);
}
#define CHECK(x) check((x), #x, __LINE__)

using chimera::qt::keyCombination;
using chimera::qt::keyName;
using chimera::qt::setKeyNaming;

/* a key going down or up on a keyboard, as the system's event gives it */
void send(QObject &to, QEvent::Type type, int key, Qt::KeyboardModifiers mods, quint32 scanCode, quint32 virtualKey)
{
	QKeyEvent e(type, key, mods, scanCode, virtualKey, 0);
	QCoreApplication::sendEvent(&to, &e);
}

/* The tables themselves, held against each other. They are plain data, so
 * these checks run on every system, a Mac and Windows included: a key's
 * stored name must mean the same key on every system (the owner's rule of
 * 2026-11-07, restored on 2026-12-15). */
struct KeyCode
{
	uint32_t code;
	const char *name;
};
#include "../key_codes.inc"

template <size_t N>
const char *nameIn(const KeyCode (&table)[N], uint32_t code)
{
	for (const KeyCode &k : table)
		if (k.code == code) return k.name;
	return nullptr;
}

bool same(const char *a, const char *b)
{
	return a != nullptr && b != nullptr && std::strcmp(a, b) == 0;
}

/* one key's place, by its code on two systems */
struct Place
{
	uint32_t pc, other;
};

/* the PC keys whose Linux key code is not the scan code plus 8: the
 * extended keys (0x80 added on Windows for an E0 scan code) and F13 to F24 */
const Place linuxExtended[] = {
	{0x9C, 0x68}, {0x9D, 0x69}, {0xB5, 0x6A}, {0xB7, 0x6B}, {0xB8, 0x6C}, {0xC5, 0x7F}, {0xC7, 0x6E},
	{0xC8, 0x6F}, {0xC9, 0x70}, {0xCB, 0x71}, {0xCD, 0x72}, {0xCF, 0x73}, {0xD0, 0x74}, {0xD1, 0x75},
	{0xD2, 0x76}, {0xD3, 0x77}, {0xDB, 0x85}, {0xDC, 0x86}, {0xDD, 0x87}, {0x59, 0x7D}, {0x64, 0xBF},
	{0x65, 0xC0}, {0x66, 0xC1}, {0x67, 0xC2}, {0x68, 0xC3}, {0x69, 0xC4}, {0x6A, 0xC5}, {0x6B, 0xC6},
	{0x6C, 0xC7}, {0x6D, 0xC8}, {0x6E, 0xC9}, {0x76, 0xCA},
};

/* every key a Mac's table names, by its Windows scan code and its macOS
 * virtual key code (the kVK_ constants of Apple's Events.h) */
const Place macPlaces[] = {
	{0x1E, 0x00}, {0x1F, 0x01}, {0x20, 0x02}, {0x21, 0x03}, {0x23, 0x04}, {0x22, 0x05}, {0x2C, 0x06},
	{0x2D, 0x07}, {0x2E, 0x08}, {0x2F, 0x09}, {0x56, 0x0A}, {0x30, 0x0B}, {0x10, 0x0C}, {0x11, 0x0D},
	{0x12, 0x0E}, {0x13, 0x0F}, {0x15, 0x10}, {0x14, 0x11}, {0x02, 0x12}, {0x03, 0x13}, {0x04, 0x14},
	{0x05, 0x15}, {0x07, 0x16}, {0x06, 0x17}, {0x0D, 0x18}, {0x0A, 0x19}, {0x08, 0x1A}, {0x0C, 0x1B},
	{0x09, 0x1C}, {0x0B, 0x1D}, {0x1B, 0x1E}, {0x18, 0x1F}, {0x16, 0x20}, {0x1A, 0x21}, {0x17, 0x22},
	{0x19, 0x23}, {0x1C, 0x24}, {0x26, 0x25}, {0x24, 0x26}, {0x28, 0x27}, {0x25, 0x28}, {0x27, 0x29},
	{0x2B, 0x2A}, {0x33, 0x2B}, {0x35, 0x2C}, {0x31, 0x2D}, {0x32, 0x2E}, {0x34, 0x2F}, {0x0F, 0x30},
	{0x39, 0x31}, {0x29, 0x32}, {0x0E, 0x33}, {0x01, 0x35}, {0xDC, 0x36}, {0xDB, 0x37}, {0x2A, 0x38},
	{0x3A, 0x39}, {0x38, 0x3A}, {0x1D, 0x3B}, {0x36, 0x3C}, {0xB8, 0x3D}, {0x9D, 0x3E}, {0x68, 0x40},
	{0x53, 0x41}, {0x37, 0x43}, {0x4E, 0x45}, {0xB0, 0x48}, {0xAE, 0x49}, {0xA0, 0x4A}, {0xB5, 0x4B},
	{0x9C, 0x4C}, {0x4A, 0x4E}, {0x69, 0x4F}, {0x6A, 0x50}, {0x59, 0x51}, {0x52, 0x52}, {0x4F, 0x53},
	{0x50, 0x54}, {0x51, 0x55}, {0x4B, 0x56}, {0x4C, 0x57}, {0x4D, 0x58}, {0x47, 0x59}, {0x6B, 0x5A},
	{0x48, 0x5B}, {0x49, 0x5C}, {0x3F, 0x60}, {0x40, 0x61}, {0x41, 0x62}, {0x3D, 0x63}, {0x42, 0x64},
	{0x43, 0x65}, {0x57, 0x67}, {0x64, 0x69}, {0x67, 0x6A}, {0x65, 0x6B}, {0x44, 0x6D}, {0xDD, 0x6E},
	{0x58, 0x6F}, {0x66, 0x71}, {0xC7, 0x73}, {0xC9, 0x74}, {0xD3, 0x75}, {0x3E, 0x76}, {0xCF, 0x77},
	{0x3C, 0x78}, {0xD1, 0x79}, {0x3B, 0x7A}, {0xCB, 0x7B}, {0xCD, 0x7C}, {0xD0, 0x7D}, {0xC8, 0x7E},
};

/* the names a Mac keeps of its own: the keypad's Clear key, where a PC has
 * NumLock, and Help, where a PC has Insert */
const uint32_t macOwnNames[] = {0x47, 0x72};

/* two places that one table names alike on purpose: the keypad's = is
 * Equals on every system; Windows' two KeypadComma and two Sleep codes;
 * Linux's three codes for the right Alt key */
bool knownPair(const char *table, const char *name)
{
	const std::string n = name;
	if (n == "Equals") return true;
	if (std::strcmp(table, "windowsKeys") == 0) return n == "KeypadComma" || n == "Sleep";
	if (std::strcmp(table, "linuxKeys") == 0) return n == "RightAlt";
	return false;
}

template <size_t N>
void eachNameOnce(const char *table, const KeyCode (&keys)[N])
{
	for (size_t i = 0; i < N; i++)
		for (size_t j = i + 1; j < N; j++)
			if (std::strcmp(keys[i].name, keys[j].name) == 0 && !knownPair(table, keys[i].name))
			{
				failed++;
				std::printf("FAIL %s names 0x%X and 0x%X both \"%s\"\n", table, keys[i].code, keys[j].code, keys[i].name);
			}
	checks++;
}

void tablesAgree()
{
	/* Linux's XKB key codes are the evdev codes plus 8, and evdev numbers the
	 * main keys by their PC scan codes */
	for (const KeyCode &k : windowsKeys)
		if (k.code >= 0x01 && k.code <= 0x58)
		{
			checks++;
			const char *lin = nameIn(linuxKeys, k.code + 8);
			if (same(k.name, lin)) continue;
			failed++;
			std::printf("FAIL scan code 0x%X is \"%s\" on Windows, key code 0x%X is \"%s\" on Linux\n", k.code, k.name,
				k.code + 8, lin ? lin : "(none)");
		}
	for (const Place &p : linuxExtended)
	{
		checks++;
		const char *pc = nameIn(windowsKeys, p.pc), *lin = nameIn(linuxKeys, p.other);
		if (same(pc, lin)) continue;
		failed++;
		std::printf("FAIL scan code 0x%X is \"%s\" on Windows, key code 0x%X is \"%s\" on Linux\n", p.pc, pc ? pc : "(none)",
			p.other, lin ? lin : "(none)");
	}
	for (const Place &p : macPlaces)
	{
		checks++;
		const char *pc = nameIn(windowsKeys, p.pc), *mac = nameIn(macKeys, p.other);
		if (same(pc, mac)) continue;
		failed++;
		std::printf("FAIL scan code 0x%X is \"%s\" on Windows, virtual key 0x%X is \"%s\" on a Mac\n", p.pc,
			pc ? pc : "(none)", p.other, mac ? mac : "(none)");
	}
	/* the list above covers the whole Mac table, but for its own two names */
	for (const KeyCode &k : macKeys)
	{
		bool listed = std::find(std::begin(macOwnNames), std::end(macOwnNames), k.code) != std::end(macOwnNames);
		for (const Place &p : macPlaces) listed = listed || p.other == k.code;
		checks++;
		if (listed) continue;
		failed++;
		std::printf("FAIL the Mac's virtual key 0x%X (\"%s\") has no place in this test\n", k.code, k.name);
	}
	eachNameOnce("windowsKeys", windowsKeys);
	eachNameOnce("linuxKeys", linuxKeys);
	eachNameOnce("macKeys", macKeys);
	/* the keys the owner's decision of 2026-12-15 named, each spelled out */
	CHECK(same(nameIn(windowsKeys, 0x0E), "Backspace") && same(nameIn(linuxKeys, 0x16), "Backspace") &&
		same(nameIn(macKeys, 0x33), "Backspace"));
	CHECK(same(nameIn(windowsKeys, 0xD3), "Delete") && same(nameIn(linuxKeys, 0x77), "Delete") &&
		same(nameIn(macKeys, 0x75), "Delete"));
	CHECK(same(nameIn(windowsKeys, 0x2B), "Backslash") && same(nameIn(linuxKeys, 0x33), "Backslash") &&
		same(nameIn(macKeys, 0x2A), "Backslash"));
	CHECK(same(nameIn(windowsKeys, 0x56), "OEM102") && same(nameIn(linuxKeys, 0x5E), "OEM102") &&
		same(nameIn(macKeys, 0x0A), "OEM102"));
}
} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	tablesAgree();
	chimera::qt::KeyNamer namer;
	app.installEventFilter(&namer);
	QObject target;
	const auto none = Qt::NoModifier;

	/* a key event no keyboard sent: by Qt's key */
	setKeyNaming(false, true);
	CHECK(keyName(Qt::Key_A, none, 0, 0) == "A");
	CHECK(keyName(Qt::Key_1, none, 0, 0) == "Number1");
	CHECK(keyName(Qt::Key_1, Qt::KeypadModifier, 0, 0) == "Keypad1");
	CHECK(keyName(Qt::Key_Shift, none, 0, 0) == "Shift");
	setKeyNaming(false, false);
	CHECK(keyName(Qt::Key_Shift, none, 0, 0) == "LeftShift");
	setKeyNaming(false, true);

#if defined(_WIN32)
	/* Windows: the scan code, 0xE000 added for an extended one, and the layout's virtual key */
	CHECK(keyName(Qt::Key_Q, none, 0x10, 'Q') == "Q");
	/* French: the key at Q's place is A */
	CHECK(keyName(Qt::Key_A, none, 0x10, 'A') == "Q");
	CHECK(keyName(Qt::Key_Exclam, Qt::ShiftModifier, 0x02, '1') == "Number1");
	CHECK(keyName(Qt::Key_Control, none, 0xE01D, VK_CONTROL) == "Ctrl");
	CHECK(keyName(Qt::Key_Enter, Qt::KeypadModifier, 0xE01C, VK_RETURN) == "KeypadEnter");
	CHECK(keyName(Qt::Key_Return, none, 0x1C, VK_RETURN) == "Enter");
	CHECK(keyName(Qt::Key_End, Qt::KeypadModifier, 0x4F, VK_END) == "Keypad1");
	/* NumLock and Pause, one scan code in a window's messages */
	CHECK(keyName(Qt::Key_Pause, none, 0x45, VK_PAUSE) == "Pause");
	CHECK(keyName(Qt::Key_NumLock, none, 0xE045, VK_NUMLOCK) == "NumLock");
	setKeyNaming(false, false);
	CHECK(keyName(Qt::Key_Control, none, 0xE01D, VK_CONTROL) == "RightCtrl");
	CHECK(keyName(Qt::Key_Shift, none, 0x36, VK_SHIFT) == "RightShift");
	CHECK(keyName(Qt::Key_Alt, none, 0x38, VK_MENU) == "LeftAlt");
	/* alternate layouts: the layout's key; the keypad's and the modifiers by place */
	setKeyNaming(true, false);
	CHECK(keyName(Qt::Key_A, none, 0x10, 'A') == "A");
	CHECK(keyName(Qt::Key_End, Qt::KeypadModifier, 0x4F, VK_END) == "Keypad1");
	CHECK(keyName(Qt::Key_Alt, none, 0x38, VK_MENU) == "LeftAlt");
	CHECK(keyName(Qt::Key_AltGr, none, 0xE038, VK_MENU) == "RightAlt");
	setKeyNaming(false, true);
	const quint32 rightCtrl = 0xE01D, leftShift = 0x2A, rightShift = 0x36, keyS = 0x1F, keyQ = 0x10, keyA = 'A';
	const quint32 ctrlKey = VK_CONTROL, shiftKey = VK_SHIFT, sKey = 'S';
#elif defined(__APPLE__)
	std::printf("SKIP: the places of a Mac's keys are its own events'\n");
	/* (named so that what follows compiles; the test ends here) */
	const quint32 rightCtrl = 0, leftShift = 0, rightShift = 0, keyS = 0, keyQ = 0, keyA = 0;
	const quint32 ctrlKey = 0, shiftKey = 0, sKey = 0;
	(void)rightCtrl; (void)leftShift; (void)rightShift; (void)keyS; (void)keyQ; (void)keyA;
	(void)ctrlKey; (void)shiftKey; (void)sKey;
	std::printf("%s: %d checks, %d failed\n", failed == 0 ? "PASS" : "FAIL", checks, failed);
	return failed == 0 ? 0 : 1;
#else
	/* Linux: the XKB key code, as X11 and Wayland give it */
	CHECK(keyName(Qt::Key_Q, none, 24, 0) == "Q");
	/* French: the key at Q's place is A */
	CHECK(keyName(Qt::Key_A, none, 24, 0) == "Q");
	CHECK(keyName(Qt::Key_Exclam, Qt::ShiftModifier, 10, 0) == "Number1");
	CHECK(keyName(Qt::Key_Control, none, 105, 0) == "Ctrl");
	CHECK(keyName(Qt::Key_Enter, Qt::KeypadModifier, 104, 0) == "KeypadEnter");
	CHECK(keyName(Qt::Key_Escape, none, 9, 0) == "Escape");
	CHECK(keyName(Qt::Key_End, Qt::KeypadModifier, 87, 0) == "Keypad1");
	CHECK(keyName(Qt::Key_1, Qt::KeypadModifier, 87, 0) == "Keypad1");
	CHECK(keyName(Qt::Key_Super_L, none, 133, 0) == "LeftWin");
	setKeyNaming(false, false);
	CHECK(keyName(Qt::Key_Control, none, 105, 0) == "RightCtrl");
	CHECK(keyName(Qt::Key_Shift, none, 62, 0) == "RightShift");
	CHECK(keyName(Qt::Key_Alt, none, 64, 0) == "LeftAlt");
	/* alternate layouts are Windows' only, as Chimera's */
	setKeyNaming(true, false);
	CHECK(keyName(Qt::Key_A, none, 24, 0) == "Q");
	setKeyNaming(false, true);
	const quint32 rightCtrl = 105, leftShift = 50, rightShift = 62, keyS = 39, keyQ = 24, keyA = 0;
	const quint32 ctrlKey = 0, shiftKey = 0, sKey = 0;
#endif

	/* combinations, in Chimera's order */
	CHECK(keyCombination("X", Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier) == "Ctrl+Alt+Shift+X");
	CHECK(keyCombination("Shift", Qt::ShiftModifier | Qt::ControlModifier) == "Ctrl+Shift");
	CHECK(keyCombination("Shift", Qt::ShiftModifier) == "Shift");
	CHECK(keyCombination("LeftWin", Qt::NoModifier) == "LeftWin");
	/* the sides held, followed from the keys going down and up */
	send(target, QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier, rightCtrl, ctrlKey);
	send(target, QEvent::KeyPress, Qt::Key_S, Qt::ControlModifier, keyS, sKey);
	CHECK(namer.name(Qt::Key_S, Qt::ControlModifier, true) == "Ctrl+S");
	setKeyNaming(false, false);
	CHECK(namer.name(Qt::Key_S, Qt::ControlModifier, true) == "RightCtrl+S");
	send(target, QEvent::KeyPress, Qt::Key_Shift, Qt::ControlModifier | Qt::ShiftModifier, leftShift, shiftKey);
	CHECK(namer.name(Qt::Key_Shift, Qt::ControlModifier | Qt::ShiftModifier, true) == "RightCtrl+LeftShift");
	send(target, QEvent::KeyPress, Qt::Key_Shift, Qt::ControlModifier | Qt::ShiftModifier, rightShift, shiftKey);
	CHECK(keyCombination("S", Qt::ControlModifier | Qt::ShiftModifier) == "RightCtrl+LeftShift+RightShift+S");
	send(target, QEvent::KeyRelease, Qt::Key_Shift, Qt::ControlModifier | Qt::ShiftModifier, leftShift, shiftKey);
	send(target, QEvent::KeyRelease, Qt::Key_Shift, Qt::ControlModifier, rightShift, shiftKey);
	send(target, QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier, rightCtrl, ctrlKey);
	CHECK(keyCombination("S", Qt::NoModifier) == "S");
	/* held before the window had the keyboard: Qt says so, the side unseen */
	CHECK(keyCombination("S", Qt::AltModifier) == "LeftAlt+S");
	/* QML's key events carry no place: the event being delivered gives it */
	setKeyNaming(false, true);
	send(target, QEvent::KeyPress, Qt::Key_A, none, keyQ, keyA);
	CHECK(namer.name(Qt::Key_A, none, false) == "Q");
	CHECK(namer.name(Qt::Key_B, none, false) == "B");

	/* keys as a Mac shows them (issue 538): its own names for the modifier
	 * keys, whole names only; elsewhere, and in what is kept, Chimera's */
	CHECK(chimera::qt::shownKeys("Ctrl+Shift+S", true) == "Control+Shift+S");
	CHECK(chimera::qt::shownKeys("LeftWin+Alt+F1, RightCtrl+Z", true) == "Left Command+Option+F1, Right Control+Z");
	CHECK(chimera::qt::shownKeys("RightWin", true) == "Right Command");
	CHECK(chimera::qt::shownKeys("LeftAlt+RightAlt+AltGr", true) == "Left Option+Right Option+AltGr");
	CHECK(chimera::qt::shownKeys("LeftWin+Ctrl+S", false) == "LeftWin+Ctrl+S");
	CHECK(chimera::qt::shownKeys("", true).isEmpty());
	/* a gamepad's face buttons as the pad in use prints them, the rest as before */
	CHECK(namer.shown("X1 A, F5", "X1:Cross,Circle,Square,Triangle") == "X1 Cross, F5");
	CHECK(namer.shown("X1 A, F5") == "X1 A, F5");
	std::printf("%s: %d checks, %d failed\n", failed == 0 ? "PASS" : "FAIL", checks, failed);
	return failed == 0 ? 0 : 1;
}
