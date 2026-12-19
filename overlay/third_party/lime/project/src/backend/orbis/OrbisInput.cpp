#include "OrbisInput.h"
#include "OrbisGpu.h"
#include "OrbisLog.h"

#include <events/KeyEvent.h>
#include <events/MouseEvent.h>
#include <events/TextEvent.h>
#include <ui/Gamepad.h>
#include <ui/Joystick.h>

#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// USB keyboard and mouse
extern "C" int OrbisInputDlsym(int handle, const char *symbol, void **address) __asm__("sceKernelDlsym");

namespace lime
{
	namespace orbis
	{
		namespace
		{
			enum
			{
				BUTTON_A = 0,
				BUTTON_B = 1,
				BUTTON_X = 2,
				BUTTON_Y = 3,
				BUTTON_BACK = 4,
				BUTTON_START = 6,
				BUTTON_LEFT_STICK = 7,
				BUTTON_RIGHT_STICK = 8,
				BUTTON_LEFT_SHOULDER = 9,
				BUTTON_RIGHT_SHOULDER = 10,
				BUTTON_DPAD_UP = 11,
				BUTTON_DPAD_DOWN = 12,
				BUTTON_DPAD_LEFT = 13,
				BUTTON_DPAD_RIGHT = 14,
				AXIS_COUNT = 6
			};

			struct ButtonMap
			{
				unsigned int mask;
				int button;
			};

			const ButtonMap kButtons[] = {
				{ORBIS_PAD_BUTTON_CROSS, BUTTON_A},
				{ORBIS_PAD_BUTTON_CIRCLE, BUTTON_B},
				{ORBIS_PAD_BUTTON_SQUARE, BUTTON_X},
				{ORBIS_PAD_BUTTON_TRIANGLE, BUTTON_Y},
				{ORBIS_PAD_BUTTON_TOUCH_PAD, BUTTON_BACK},
				{ORBIS_PAD_BUTTON_OPTIONS, BUTTON_START},
				{ORBIS_PAD_BUTTON_L3, BUTTON_LEFT_STICK},
				{ORBIS_PAD_BUTTON_R3, BUTTON_RIGHT_STICK},
				{ORBIS_PAD_BUTTON_L1, BUTTON_LEFT_SHOULDER},
				{ORBIS_PAD_BUTTON_R1, BUTTON_RIGHT_SHOULDER},
				{ORBIS_PAD_BUTTON_UP, BUTTON_DPAD_UP},
				{ORBIS_PAD_BUTTON_DOWN, BUTTON_DPAD_DOWN},
				{ORBIS_PAD_BUTTON_LEFT, BUTTON_DPAD_LEFT},
				{ORBIS_PAD_BUTTON_RIGHT, BUTTON_DPAD_RIGHT},
			};

			int g_user = -1;
			int g_pad = -1;
			bool g_connected = false;
			unsigned int g_buttons = 0;
			double g_axes[AXIS_COUNT] = {0, 0, 0, 0, 0, 0};

			double StickValue(int raw)
			{
				double value = ((double)raw - 128.0) / 127.0;
				if (value < -1.0)
					value = -1.0;
				if (value > 1.0)
					value = 1.0;
				return value;
			}

			double Timestamp()
			{
				return (double)sceKernelGetProcessTime() * 1000.0;
			}

			void Dispatch(GamepadEvent *event, GamepadEventType type)
			{
				event->type = type;
				event->id = 0;
				event->timestamp = Timestamp();
				GamepadEvent::Dispatch(event);
			}

			const int WINDOW_ID = 1;

			enum
			{
				IME_KEYBOARD_EVENT_OPEN = 0x0100,
				IME_KEYBOARD_EVENT_KEYCODE_DOWN = 0x0101,
				IME_KEYBOARD_EVENT_KEYCODE_UP = 0x0102,
				IME_KEYBOARD_EVENT_KEYCODE_REPEAT = 0x0103,
				IME_KEYBOARD_EVENT_CONNECTION = 0x0104,
				IME_KEYBOARD_EVENT_DISCONNECTION = 0x0105,
				IME_KEYBOARD_EVENT_ABORT = 0x0106,
				IME_KEYCODE_STATE_CHARACTER_VALID = 0x00000002,
				MOUSE_BUTTON_PRIMARY = 0x00000001,
				MOUSE_BUTTON_SECONDARY = 0x00000002,
				MOUSE_BUTTON_OPTIONAL = 0x00000004,
				MOUSE_OPEN_PARAM_MERGED = 0x01,
				USER_ID_EVERYONE = 254
			};

			struct ImeKeycode
			{
				uint16_t keycode;
				uint16_t character;
				uint32_t status;
				uint32_t type;
				int32_t userId;
				uint32_t resourceId;
				uint32_t reserved;
				uint64_t timestamp;
			};

			struct ImeEvent
			{
				uint32_t id;
				uint32_t reserved;
				union
				{
					ImeKeycode keycode;
					uint8_t raw[128];
				} param;
			};

			typedef void (*ImeEventHandler)(void *arg, const ImeEvent *event);

			struct ImeKeyboardParam
			{
				uint32_t option;
				int8_t reserved1[4];
				void *arg;
				ImeEventHandler handler;
				int8_t reserved2[8];
			};

			struct MouseOpenParam
			{
				uint8_t behaviorFlag;
				uint8_t reserved[7];
			};

			struct MouseData
			{
				uint64_t timestamp;
				bool connected;
				uint32_t buttons;
				int32_t xAxis;
				int32_t yAxis;
				int32_t wheel;
				int32_t tilt;
				uint8_t reserved[8];
			};

			typedef int (*ImeKeyboardOpenFn)(int userId, const ImeKeyboardParam *param);
			typedef int (*ImeUpdateFn)(ImeEventHandler handler);
			typedef int (*ImeKeyboardCloseFn)(int userId);
			typedef int (*MouseInitFn)();
			typedef int (*MouseOpenFn)(int userId, int type, int index, const MouseOpenParam *param);
			typedef int (*MouseReadFn)(int handle, MouseData *data, int count);
			typedef int (*MouseCloseFn)(int handle);

			ImeUpdateFn g_imeUpdate = nullptr;
			MouseReadFn g_mouseRead = nullptr;
			bool g_keyboardOpen = false;
			int g_mouse = -1;
			bool g_mouseConnected = false;
			uint32_t g_mouseButtons = 0;
			double g_mouseX = 960.0;
			double g_mouseY = 540.0;
			bool g_keysDown[256];
			int g_keyboardEvents = 0;
			int g_unknownImeEvents = 0;
			int g_mouseSamples = 0;
			int g_mouseMoves = 0;
			ImeKeyboardOpenFn g_imeOpen = nullptr;
			ImeKeyboardCloseFn g_imeClose = nullptr;
			MouseOpenFn g_mouseOpen = nullptr;
			MouseCloseFn g_mouseClose = nullptr;
			MouseReadFn g_mouseReadFn = nullptr;
			bool g_keyboardEnabled = false;
			bool g_mouseEnabled = false;

			// controller buttons that press a key
			enum
			{
				VIRTUAL_L2 = 0,
				VIRTUAL_R2 = 1,
				VIRTUAL_SPACE = 2,
				VIRTUAL_COUNT = 3
			};

			struct VirtualKey
			{
				unsigned int mask;
				int usage;
				bool down;
			};

			// L2/R2 bits
			const unsigned int kPadL2 = 0x0100;
			const unsigned int kPadR2 = 0x0200;

			VirtualKey g_virtual[VIRTUAL_COUNT] = {};
			unsigned int g_noteMask[2] = {0, 0};
			unsigned int g_noteButton[2] = {0, 0};
			unsigned int g_spaceMask = 0;
			char g_configText[512] = {0};
			uint64_t g_configCheckUs = 0;
			bool g_devicesSuspended = false;
			int g_keyboardUser = 0;
			uint64_t g_keyboardRetryUs = 0;

			KeyEvent g_keyEvent;
			MouseEvent g_mouseEvent;
			TextEvent g_textEvent;

			int LoadSystemModule(const char *name)
			{
				char path[256];
				int startResult = 0;
				snprintf(path, sizeof(path), "/system/common/lib/%s", name);
				int handle = sceKernelLoadStartModule(path, 0, NULL, 0, NULL, &startResult);

				if (handle < 0)
				{
					const char *sandbox = sceKernelGetFsSandboxRandomWord();

					if (sandbox && sandbox[0])
					{
						snprintf(path, sizeof(path), "/%s/common/lib/%s", sandbox, name);
						handle = sceKernelLoadStartModule(path, 0, NULL, 0, NULL, &startResult);
					}
				}

				if (handle >= 0)
				{
					ORBIS_INFO("module %s: handle %d", name, handle);
				}
				else
				{
					ORBIS_WARN("module %s: not loaded (0x%08X)", name, handle);
				}

				return handle;
			}

			void *Symbol(int module, const char *name)
			{
				void *address = nullptr;

				if (module < 0 || OrbisInputDlsym(module, name, &address) != 0 || !address)
				{
					ORBIS_WARN("input: %s not found", name);
					return nullptr;
				}

				return address;
			}

			// USB HID usage to Lime key code
			int KeyCodeFromUsage(int usage)
			{
				if (usage >= 0x04 && usage <= 0x1D)
					return 'a' + (usage - 0x04);
				if (usage >= 0x1E && usage <= 0x26)
					return '1' + (usage - 0x1E);

				switch (usage)
				{
					case 0x27: return '0';
					case 0x28: return 0x0D;
					case 0x29: return 0x1B;
					case 0x2A: return 0x08;
					case 0x2B: return 0x09;
					case 0x2C: return ' ';
					case 0x2D: return '-';
					case 0x2E: return '=';
					case 0x2F: return '[';
					case 0x30: return ']';
					case 0x31: return '\\';
					case 0x33: return ';';
					case 0x34: return '\'';
					case 0x35: return '`';
					case 0x36: return ',';
					case 0x37: return '.';
					case 0x38: return '/';
					case 0x4C: return 0x7F;
					default: return 0x40000000 | usage;
				}
			}

			int Modifiers()
			{
				int modifier = 0;
				if (g_keysDown[0xE1]) modifier |= 0x0001;
				if (g_keysDown[0xE5]) modifier |= 0x0002;
				if (g_keysDown[0xE0]) modifier |= 0x0040;
				if (g_keysDown[0xE4]) modifier |= 0x0080;
				if (g_keysDown[0xE2]) modifier |= 0x0100;
				if (g_keysDown[0xE6]) modifier |= 0x0200;
				if (g_keysDown[0xE3]) modifier |= 0x0400;
				if (g_keysDown[0xE7]) modifier |= 0x0800;
				return modifier;
			}

			void SendKey(int usage, bool down)
			{
				if (usage <= 0 || usage > 0xFF)
				{
					return;
				}

				g_keysDown[usage] = down;

				if (!KeyEvent::callback)
				{
					return;
				}

				g_keyEvent.type = down ? KEY_DOWN : KEY_UP;
				g_keyEvent.keyCode = (double)KeyCodeFromUsage(usage);
				g_keyEvent.modifier = Modifiers();
				g_keyEvent.windowID = WINDOW_ID;
				g_keyEvent.timestamp = (double)sceKernelGetProcessTime() / 1000.0;
				KeyEvent::Dispatch(&g_keyEvent);
			}

			void SendText(uint16_t character)
			{
				if (!TextEvent::callback || character < 0x20 || character == 0x7F || (character >= 0xD800 && character <= 0xDFFF))
				{
					return;
				}

				char utf8[4] = {0, 0, 0, 0};

				if (character < 0x80)
				{
					utf8[0] = (char)character;
				}
				else if (character < 0x800)
				{
					utf8[0] = (char)(0xC0 | (character >> 6));
					utf8[1] = (char)(0x80 | (character & 0x3F));
				}
				else
				{
					utf8[0] = (char)(0xE0 | (character >> 12));
					utf8[1] = (char)(0x80 | ((character >> 6) & 0x3F));
					utf8[2] = (char)(0x80 | (character & 0x3F));
				}

				if (g_textEvent.text)
				{
					free((void *)g_textEvent.text);
				}

				char *text = (char *)malloc(4);
				memcpy(text, utf8, 4);
				g_textEvent.text = text;
				g_textEvent.type = TEXT_INPUT;
				g_textEvent.windowID = WINDOW_ID;
				TextEvent::Dispatch(&g_textEvent);
			}

			void ReleaseAllKeys()
			{
				for (int usage = 1; usage < 256; ++usage)
				{
					if (g_keysDown[usage])
					{
						SendKey(usage, false);
					}
				}
			}

			void OnImeEvent(void *arg, const ImeEvent *event)
			{
				if (!event)
				{
					return;
				}

				switch (event->id)
				{
					case IME_KEYBOARD_EVENT_KEYCODE_DOWN:
					case IME_KEYBOARD_EVENT_KEYCODE_REPEAT:
					{
						const ImeKeycode &key = event->param.keycode;

						if (g_keyboardEvents < 60)
						{
							++g_keyboardEvents;
							ORBIS_INFO("keyboard: key 0x%02X char 0x%04X status 0x%08X type %u user %d%s", key.keycode, key.character, key.status, key.type, key.userId,
								event->id == IME_KEYBOARD_EVENT_KEYCODE_REPEAT ? " (repeat)" : "");
						}

						if (event->id == IME_KEYBOARD_EVENT_KEYCODE_DOWN || !g_keysDown[key.keycode & 0xFF])
						{
							SendKey(key.keycode, true);
						}

						if (key.status & IME_KEYCODE_STATE_CHARACTER_VALID)
						{
							SendText(key.character);
						}
						break;
					}

					case IME_KEYBOARD_EVENT_KEYCODE_UP:
						SendKey(event->param.keycode.keycode, false);
						break;

					case IME_KEYBOARD_EVENT_CONNECTION:
					{
						const uint32_t *words = (const uint32_t *)event->param.raw;
						ORBIS_INFO("keyboard connected, data %08X %08X %08X %08X %08X %08X", words[0], words[1], words[2], words[3], words[4],
							words[5]);
						break;
					}

					case IME_KEYBOARD_EVENT_DISCONNECTION:
						ORBIS_INFO("keyboard disconnected");
						ReleaseAllKeys();
						break;

					case IME_KEYBOARD_EVENT_OPEN:
						ORBIS_INFO("keyboard: input opened");
						break;

					case IME_KEYBOARD_EVENT_ABORT:
					{
						static int aborts = 0;

						if (++aborts <= 5)
						{
							ORBIS_WARN("keyboard: input aborted by the system, reopening in 1 s");
						}

						ReleaseAllKeys();
						g_keyboardOpen = false;
						g_keyboardRetryUs = sceKernelGetProcessTime() + 1000000;
						break;
					}

					default:
						if (g_unknownImeEvents < 16)
						{
							++g_unknownImeEvents;
							const uint32_t *words = (const uint32_t *)event->param.raw;
							ORBIS_INFO("keyboard: event 0x%04X, data %08X %08X %08X %08X %08X %08X", event->id, words[0], words[1], words[2],
								words[3], words[4], words[5]);
						}
						break;
				}
			}

			// input_config.txt, written by Options > Preferences
			const char *kConfigPath = "/data/FridayNative/input_config.txt";

			// notes go through the d-pad, so they use the same timing path as the controller
			unsigned int NoteButton(const char *value)
			{
				if (strncmp(value, "left", 4) == 0) return ORBIS_PAD_BUTTON_LEFT;
				if (strncmp(value, "down", 4) == 0) return ORBIS_PAD_BUTTON_DOWN;
				if (strncmp(value, "up", 2) == 0) return ORBIS_PAD_BUTTON_UP;
				if (strncmp(value, "right", 5) == 0) return ORBIS_PAD_BUTTON_RIGHT;
				return 0;
			}

			unsigned int ButtonMask(const char *value)
			{
				if (strncmp(value, "l1", 2) == 0) return ORBIS_PAD_BUTTON_L1;
				if (strncmp(value, "r1", 2) == 0) return ORBIS_PAD_BUTTON_R1;
				if (strncmp(value, "l2", 2) == 0) return kPadL2;
				if (strncmp(value, "r2", 2) == 0) return kPadR2;
				if (strncmp(value, "l3", 2) == 0) return ORBIS_PAD_BUTTON_L3;
				if (strncmp(value, "r3", 2) == 0) return ORBIS_PAD_BUTTON_R3;
				if (strncmp(value, "touchpad", 8) == 0) return ORBIS_PAD_BUTTON_TOUCH_PAD;
				return 0;
			}

			void SendVirtualKey(int usage, bool down)
			{
				if (!KeyEvent::callback)
				{
					return;
				}

				g_keyEvent.type = down ? KEY_DOWN : KEY_UP;
				g_keyEvent.keyCode = (double)KeyCodeFromUsage(usage);
				g_keyEvent.modifier = Modifiers();
				g_keyEvent.windowID = WINDOW_ID;
				g_keyEvent.timestamp = (double)sceKernelGetProcessTime() / 1000.0;
				KeyEvent::Dispatch(&g_keyEvent);
			}

			void ReleaseVirtualKeys()
			{
				for (VirtualKey &key : g_virtual)
				{
					if (key.down)
					{
						SendVirtualKey(key.usage, false);
						key.down = false;
					}
				}
			}

			// whole file in one string, used to see when Preferences changed it
			void ConfigText(char *out, size_t size)
			{
				out[0] = 0;
				FILE *file = fopen(kConfigPath, "r");
				if (!file)
					return;
				const size_t count = fread(out, 1, size - 1, file);
				out[count] = 0;
				fclose(file);
			}

			void ReadInputConfig(bool startup)
			{
				struct stat info;
				if (stat(kConfigPath, &info) != 0)
				{
					if (startup)
						ORBIS_INFO("input config: none, keyboard off, mouse off, no extra buttons");
					return;
				}

				ConfigText(g_configText, sizeof(g_configText));
				FILE *file = fopen(kConfigPath, "r");
				if (!file)
					return;

				ReleaseVirtualKeys();
				unsigned int l2 = 0, r2 = 0;
				unsigned int space = 0;
				char line[128];

				while (fgets(line, sizeof(line), file))
				{
					if (startup && strncmp(line, "keyboard=", 9) == 0)
						g_keyboardEnabled = line[9] == '1';
					else if (startup && strncmp(line, "mouse=", 6) == 0)
						g_mouseEnabled = line[6] == '1';
					else if (strncmp(line, "l2=", 3) == 0)
						l2 = NoteButton(line + 3);
					else if (strncmp(line, "r2=", 3) == 0)
						r2 = NoteButton(line + 3);
					else if (strncmp(line, "space=", 6) == 0)
						space = ButtonMask(line + 6);
				}

				fclose(file);

				// Space wins over a note on the same trigger
				g_noteMask[0] = (l2 && space != kPadL2) ? kPadL2 : 0u;
				g_noteButton[0] = l2;
				g_noteMask[1] = (r2 && space != kPadR2) ? kPadR2 : 0u;
				g_noteButton[1] = r2;
				g_spaceMask = space;
				g_virtual[VIRTUAL_L2] = {0u, 0, false};
				g_virtual[VIRTUAL_R2] = {0u, 0, false};
				g_virtual[VIRTUAL_SPACE] = {space, space ? 0x2C : 0, false};

				if (startup)
					ORBIS_INFO("input config: keyboard %s, mouse %s", g_keyboardEnabled ? "on" : "off", g_mouseEnabled ? "on" : "off");
				ORBIS_INFO("input config: L2 note 0x%X, R2 note 0x%X, Space button 0x%X", g_noteMask[0] ? l2 : 0, g_noteMask[1] ? r2 : 0, space);
			}

			void CheckInputConfig()
			{
				const uint64_t now = sceKernelGetProcessTime();
				if (now < g_configCheckUs)
					return;
				g_configCheckUs = now + 500000ull;

				// compares the text, not the file time, so every change in Preferences is picked up
				char text[512];
				ConfigText(text, sizeof(text));
				if (strcmp(text, g_configText) != 0)
					ReadInputConfig(false);
			}

			void UpdateVirtualKeys(unsigned int buttons)
			{
				for (VirtualKey &key : g_virtual)
				{
					if (!key.mask || !key.usage)
						continue;
					const bool down = (buttons & key.mask) != 0;
					if (down != key.down)
					{
						key.down = down;
						SendVirtualKey(key.usage, down);
					}
				}
			}

			void KeyboardInit()
			{
				if (!g_keyboardEnabled)
				{
					ORBIS_INFO("keyboard: turned off in input_config.txt");
					return;
				}

				memset(g_keysDown, 0, sizeof(g_keysDown));
				const int module = LoadSystemModule("libSceIme.sprx");
				ImeKeyboardOpenFn open = (ImeKeyboardOpenFn)Symbol(module, "sceImeKeyboardOpen");
				g_imeOpen = open;
				g_imeClose = (ImeKeyboardCloseFn)Symbol(module, "sceImeKeyboardClose");
				g_imeUpdate = (ImeUpdateFn)Symbol(module, "sceImeUpdate");

				if (!open || !g_imeUpdate)
				{
					ORBIS_WARN("keyboard: not available");
					return;
				}

				ImeKeyboardParam param;
				memset(&param, 0, sizeof(param));
				param.option = 0;
				param.handler = OnImeEvent;

				g_keyboardUser = g_user;
				int rc = open(g_user, &param);
				ORBIS_INFO("sceImeKeyboardOpen(user %d): 0x%08X", g_user, rc);

				if (rc < 0)
				{
					rc = open(USER_ID_EVERYONE, &param);
					ORBIS_INFO("sceImeKeyboardOpen(everyone): 0x%08X", rc);

					if (rc >= 0)
					{
						g_keyboardUser = USER_ID_EVERYONE;
					}
				}

				g_keyboardOpen = rc >= 0;

				// IME not ready yet: retry from the main loop
				if (!g_keyboardOpen)
				{
					g_keyboardRetryUs = sceKernelGetProcessTime() + 1000000;
				}
			}

			void MouseInit()
			{
				if (!g_mouseEnabled)
				{
					ORBIS_INFO("mouse: turned off in input_config.txt");
					return;
				}

				const int module = LoadSystemModule("libSceMouse.sprx");
				MouseInitFn init = (MouseInitFn)Symbol(module, "sceMouseInit");
				MouseOpenFn open = (MouseOpenFn)Symbol(module, "sceMouseOpen");
				g_mouseRead = (MouseReadFn)Symbol(module, "sceMouseRead");
				g_mouseReadFn = g_mouseRead;
				g_mouseOpen = open;
				g_mouseClose = (MouseCloseFn)Symbol(module, "sceMouseClose");

				if (!init || !open || !g_mouseRead)
				{
					ORBIS_WARN("mouse: not available");
					g_mouseRead = nullptr;
					return;
				}

				int rc = init();
				ORBIS_INFO("sceMouseInit: 0x%08X", rc);

				MouseOpenParam param;
				memset(&param, 0, sizeof(param));
				param.behaviorFlag = MOUSE_OPEN_PARAM_MERGED;
				g_mouse = open(g_user, 0, 0, &param);
				ORBIS_INFO("sceMouseOpen: 0x%08X", g_mouse);

				if (g_mouse < 0)
				{
					g_mouseRead = nullptr;
				}
			}

			void SendMouse(MouseEventType type, int button, double movementX, double movementY)
			{
				if (!MouseEvent::callback)
				{
					return;
				}

				if (g_mouseMoves < 6)
				{
					++g_mouseMoves;
					ORBIS_INFO("mouse: event %d at %.0f,%.0f button %d", (int)type, g_mouseX, g_mouseY, button);
				}

				g_mouseEvent.type = type;
				g_mouseEvent.x = g_mouseX;
				g_mouseEvent.y = g_mouseY;
				g_mouseEvent.button = button;
				g_mouseEvent.movementX = movementX;
				g_mouseEvent.movementY = movementY;
				g_mouseEvent.clickCount = (type == MOUSE_DOWN || type == MOUSE_UP) ? 1 : 0;
				g_mouseEvent.windowID = WINDOW_ID;
				MouseEvent::Dispatch(&g_mouseEvent);
			}

			void MousePoll()
			{
				if (!g_mouseRead)
				{
					return;
				}

				MouseData samples[16];
				memset(samples, 0, sizeof(samples));
				const int count = g_mouseRead(g_mouse, samples, 16);
				static int readErrors = 0;

				if (count < 0 && readErrors++ < 5)
				{
					ORBIS_WARN("sceMouseRead: 0x%08X", count);
				}

				for (int i = 0; i < count && i < 16; ++i)
				{
					const MouseData &sample = samples[i];

					if ((sample.buttons || sample.xAxis || sample.yAxis || sample.wheel) && g_mouseSamples < 12)
					{
						++g_mouseSamples;
						const uint32_t *words = (const uint32_t *)&sample;
						ORBIS_INFO("mouse: sample %08X %08X %08X %08X %08X %08X %08X %08X (buttons 0x%X, move %d,%d, wheel %d)", words[0], words[1],
							words[2], words[3], words[4], words[5], words[6], words[7], sample.buttons, sample.xAxis, sample.yAxis, sample.wheel);
					}

					if (sample.connected != g_mouseConnected)
					{
						g_mouseConnected = sample.connected;
						ORBIS_INFO("mouse %s", g_mouseConnected ? "connected" : "disconnected");
					}

					if (!sample.connected)
					{
						continue;
					}

					if (sample.xAxis != 0 || sample.yAxis != 0)
					{
						g_mouseX += sample.xAxis;
						g_mouseY += sample.yAxis;
						const double width = GpuWidth() > 0 ? (double)GpuWidth() : 1920.0;
						const double height = GpuHeight() > 0 ? (double)GpuHeight() : 1080.0;
						if (g_mouseX < 0) g_mouseX = 0;
						if (g_mouseY < 0) g_mouseY = 0;
						if (g_mouseX > width - 1) g_mouseX = width - 1;
						if (g_mouseY > height - 1) g_mouseY = height - 1;
						SendMouse(MOUSE_MOVE, 0, sample.xAxis, sample.yAxis);
					}

					const uint32_t changed = sample.buttons ^ g_mouseButtons;
					const uint32_t masks[3] = {MOUSE_BUTTON_PRIMARY, MOUSE_BUTTON_OPTIONAL, MOUSE_BUTTON_SECONDARY};

					for (int button = 0; button < 3; ++button)
					{
						if (changed & masks[button])
						{
							static int buttonLogs = 0;

							if (buttonLogs++ < 20)
							{
								ORBIS_INFO("mouse: button %d %s at %.0f,%.0f", button, (sample.buttons & masks[button]) ? "down" : "up", g_mouseX, g_mouseY);
							}

							SendMouse((sample.buttons & masks[button]) ? MOUSE_DOWN : MOUSE_UP, button, 0, 0);
						}
					}

					g_mouseButtons = sample.buttons;

					if (sample.wheel != 0 && MouseEvent::callback)
					{
						g_mouseEvent.type = MOUSE_WHEEL;
						g_mouseEvent.x = 0;
						g_mouseEvent.y = sample.wheel;
						g_mouseEvent.windowID = WINDOW_ID;
						MouseEvent::Dispatch(&g_mouseEvent);
					}
				}
			}
		} // namespace

		void InputSuspendDevices()
		{
			if (g_devicesSuspended)
				return;

			g_devicesSuspended = true;
			ReleaseAllKeys();

			if (g_keyboardOpen && g_imeClose)
			{
				const int rc = g_imeClose(g_keyboardUser);
				ORBIS_INFO("keyboard: closed for video playback (0x%08X)", rc);
			}

			g_keyboardOpen = false;
			g_keyboardRetryUs = 0;

			if (g_mouse >= 0 && g_mouseClose)
			{
				const int rc = g_mouseClose(g_mouse);
				ORBIS_INFO("mouse: closed for video playback (0x%08X)", rc);
				g_mouse = -1;
			}

			g_mouseRead = nullptr;
		}

		void InputResumeDevices()
		{
			if (!g_devicesSuspended)
				return;

			g_devicesSuspended = false;

			if (g_keyboardEnabled && g_imeOpen)
			{
				// reopen from the main loop
				g_keyboardRetryUs = sceKernelGetProcessTime() + 1000000;
			}

			if (g_mouseEnabled && g_mouseOpen && g_mouseReadFn)
			{
				MouseOpenParam param;
				memset(&param, 0, sizeof(param));
				param.behaviorFlag = MOUSE_OPEN_PARAM_MERGED;
				g_mouse = g_mouseOpen(g_user, 0, 0, &param);
				ORBIS_INFO("mouse: reopened after video playback (0x%08X)", g_mouse);
				g_mouseRead = g_mouse >= 0 ? g_mouseReadFn : nullptr;
			}
		}

		bool InputInit()
		{
			int rc = sceUserServiceInitialize(NULL);
			ORBIS_INFO("sceUserServiceInitialize: 0x%08X", rc);

			rc = sceUserServiceGetInitialUser(&g_user);
			ORBIS_INFO("sceUserServiceGetInitialUser: 0x%08X, user %d", rc, g_user);

			rc = scePadInit();
			ORBIS_INFO("scePadInit: 0x%08X", rc);

			g_pad = scePadOpen(g_user, 0, 0, NULL);

			ReadInputConfig(true);
			KeyboardInit();
			MouseInit();

			if (g_pad < 0)
			{
				ORBIS_ERROR("scePadOpen failed: 0x%08X", g_pad);
				return false;
			}

			ORBIS_INFO("scePadOpen: handle %d", g_pad);
			return true;
		}

		void InputPoll(GamepadEvent *event)
		{
			if (!g_devicesSuspended && !g_keyboardOpen && g_imeOpen && g_keyboardRetryUs && sceKernelGetProcessTime() >= g_keyboardRetryUs)
			{
				g_keyboardRetryUs = 0;
				ImeKeyboardParam param;
				memset(&param, 0, sizeof(param));
				param.handler = OnImeEvent;
				static int attempts = 0;

				// close the old session before reopening
				if (g_imeClose)
				{
					const int closed = g_imeClose(g_keyboardUser);

					if (attempts < 3)
					{
						ORBIS_INFO("sceImeKeyboardClose(user %d): 0x%08X", g_keyboardUser, closed);
					}
				}

				g_keyboardUser = g_user;
				const int rc = g_imeOpen(g_user, &param);
				++attempts;

				if (rc >= 0 || attempts <= 5 || attempts % 30 == 0)
				{
					ORBIS_INFO("sceImeKeyboardOpen (attempt %d): 0x%08X", attempts + 1, rc);
				}

				g_keyboardOpen = rc >= 0;

				// back off on failure
				static int failures = 0;

				if (g_keyboardOpen)
				{
					failures = 0;
				}
				else
				{
					const int shift = failures < 5 ? failures : 5;
					uint64_t delayUs = 1000000ull << shift;

					if (delayUs > 30000000ull)
					{
						delayUs = 30000000ull;
					}

					if (failures == 5)
					{
						ORBIS_INFO("keyboard: still not available, retrying every 30 s");
					}

					++failures;
					g_keyboardRetryUs = sceKernelGetProcessTime() + delayUs;
				}
			}

			if (g_keyboardOpen && g_imeUpdate)
			{
				static int updateErrors = 0;
				const int rc = g_imeUpdate(OnImeEvent);

				if (rc < 0 && updateErrors++ < 5)
				{
					ORBIS_WARN("sceImeUpdate: 0x%08X", rc);
				}
			}

			MousePoll();

			if (g_pad < 0)
			{
				return;
			}

			OrbisPadData data;
			memset(&data, 0, sizeof(data));

			if (scePadReadState(g_pad, &data) != 0)
			{
				return;
			}

			const bool connected = data.connected != 0;

			if (connected != g_connected)
			{
				g_connected = connected;

				if (GamepadEvent::callback)
				{
					Dispatch(event, connected ? GAMEPAD_CONNECT : GAMEPAD_DISCONNECT);
				}

				ORBIS_INFO("controller %s", connected ? "connected" : "disconnected");

				if (!connected)
				{
					ReleaseVirtualKeys();
					g_buttons = 0;
					memset(g_axes, 0, sizeof(g_axes));
					return;
				}
			}

			if (!connected || !GamepadEvent::callback)
			{
				return;
			}

			CheckInputConfig();

			// L2/R2 from the analog values, which name each trigger, with a little hysteresis
			static unsigned int triggers = 0;
			const unsigned int l2Value = data.analogButtons.l2;
			const unsigned int r2Value = data.analogButtons.r2;
			unsigned int nextTriggers = 0;
			if (l2Value >= 100 || ((triggers & kPadL2) && l2Value >= 40))
				nextTriggers |= kPadL2;
			if (r2Value >= 100 || ((triggers & kPadR2) && r2Value >= 40))
				nextTriggers |= kPadR2;

			static int triggerLogs = 0;
			if (nextTriggers != triggers && triggerLogs < 8)
			{
				++triggerLogs;
				ORBIS_INFO("input: triggers L2 %u R2 %u, raw bits 0x%X", l2Value, r2Value, data.buttons & (kPadL2 | kPadR2));
			}
			triggers = nextTriggers;

			const unsigned int raw = (data.buttons & ~(kPadL2 | kPadR2)) | triggers;
			UpdateVirtualKeys(raw);

			// the Space button is not also a controller button, so the touch pad no longer resets the song
			unsigned int buttons = raw & ~g_spaceMask;

			for (int i = 0; i < 2; ++i)
			{
				if (g_noteMask[i] && (raw & g_noteMask[i]))
					buttons |= g_noteButton[i];
			}

			const unsigned int changed = buttons ^ g_buttons;

			if (changed)
			{
				for (const ButtonMap &map : kButtons)
				{
					if (changed & map.mask)
					{
						event->button = map.button;
						Dispatch(event, (buttons & map.mask) ? GAMEPAD_BUTTON_DOWN : GAMEPAD_BUTTON_UP);
					}
				}

				g_buttons = buttons;
			}

			const double axes[AXIS_COUNT] = {
				StickValue(data.leftStick.x),
				StickValue(data.leftStick.y),
				StickValue(data.rightStick.x),
				StickValue(data.rightStick.y),
				(double)data.analogButtons.l2 / 255.0,
				(double)data.analogButtons.r2 / 255.0,
			};

			for (int i = 0; i < AXIS_COUNT; ++i)
			{
				if (fabs(axes[i] - g_axes[i]) >= (1.0 / 255.0))
				{
					g_axes[i] = axes[i];
					event->axis = i;
					event->axisValue = axes[i];
					Dispatch(event, GAMEPAD_AXIS_MOVE);
				}
			}
		}

		bool InputConnected(int id)
		{
			return id == 0 && g_connected;
		}

	} // namespace orbis

	bool Gamepad::Connect(int deviceID)
	{
		return deviceID == 0;
	}

	bool Gamepad::Disconnect(int id)
	{
		return id == 0;
	}

	int Gamepad::GetInstanceID(int deviceID)
	{
		return deviceID;
	}

	void Gamepad::AddMapping(const char *content) {}

	char *Gamepad::GetDeviceGUID(int id)
	{
		if (id != 0)
		{
			return nullptr;
		}

		char *guid = new char[64];
		strncpy(guid, "030000004c050000cc09000000006800", 64);
		guid[63] = 0;
		return guid;
	}

	const char *Gamepad::GetDeviceName(int id)
	{
		return id == 0 ? "PS4 Controller" : nullptr;
	}

	void Gamepad::Rumble(int id, double lowFrequencyRumble, double highFrequencyRumble, int duration) {}

	void Gamepad::SetLED(int id, int red, int green, int blue) {}

	bool Joystick::Connect(int deviceID)
	{
		return false;
	}

	bool Joystick::Disconnect(int id)
	{
		return false;
	}

	int Joystick::GetInstanceID(int deviceID)
	{
		return -1;
	}

	char *Joystick::GetDeviceGUID(int id)
	{
		return nullptr;
	}

	const char *Joystick::GetDeviceName(int id)
	{
		return nullptr;
	}

	int Joystick::GetNumAxes(int id)
	{
		return 0;
	}

	int Joystick::GetNumButtons(int id)
	{
		return 0;
	}

	int Joystick::GetNumHats(int id)
	{
		return 0;
	}

	void Joystick::Rumble(int id, double lowFrequencyRumble, double highFrequencyRumble, int duration) {}

	void Joystick::SetLED(int id, int red, int green, int blue) {}

} // namespace lime
