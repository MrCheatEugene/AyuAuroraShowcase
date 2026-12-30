#include "HostAbi.h"
#include "Effects.h"

#include <QEvent>
#include <QWidget>

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <deque>
#include <string>

namespace {

auto Plugin = AyuPlugin{
	L"Aurora Showcase",
	L"Aurora: animated outlines, self-drawing borders, focus rings, click ripples and liquid-glass lens on hover. F8 effects, F7 glass, F6 animations, F9 palette, F10 HUD.",
	L"AyuAuroraShowcase.dll",
	{},
};

bool Inspect(QWidget *widget, Aurora::Observation &result) {
	if (!widget) {
		return false;
	}
	const auto width = widget->width();
	const auto height = widget->height();
	if (width < 16 || height < 12 || width > 8192 || height > 8192) {
		return false;
	}
	auto x = LONG(0);
	auto y = LONG(0);
	auto clipped = RECT{ 0, 0, width, height };
	auto ancestor = widget;
	for (auto depth = 0; ancestor && depth < 64; ++depth) {
		if (const auto native = HWND(ancestor->internalWinId())) {
			auto process = DWORD();
			GetWindowThreadProcessId(native, &process);
			if (process != GetCurrentProcessId() || !IsWindowVisible(native) || IsIconic(native)) {
				return false;
			}
			auto bounds = RECT();
			if (!GetClientRect(native, &bounds)) {
				return false;
			}
			const auto ancestorWidth = std::max(ancestor->width(), 1);
			const auto ancestorHeight = std::max(ancestor->height(), 1);
			if (bounds.right <= 0 || bounds.bottom <= 0) {
				return false;
			}
			const auto scaleX = double(bounds.right) / double(ancestorWidth);
			const auto scaleY = double(bounds.bottom) / double(ancestorHeight);
			const auto rect = RECT{
				LONG(std::lround((x + clipped.left) * scaleX)),
				LONG(std::lround((y + clipped.top) * scaleY)),
				LONG(std::lround((x + clipped.right) * scaleX)),
				LONG(std::lround((y + clipped.bottom) * scaleY)),
			};
			if (rect.right <= rect.left || rect.bottom <= rect.top) {
				return false;
			}
			result.key = uintptr_t(widget);
			result.window = native;
			result.rect = rect;
			return true;
		}
		const auto &geometry = ancestor->geometry();
		x += geometry.x();
		y += geometry.y();
		if (const auto parent = ancestor->parentWidget()) {
			clipped.left = std::max(clipped.left, -x);
			clipped.top = std::max(clipped.top, -y);
			clipped.right = std::min(clipped.right, parent->width() - x);
			clipped.bottom = std::min(clipped.bottom, parent->height() - y);
			if (clipped.right <= clipped.left || clipped.bottom <= clipped.top) {
				return false;
			}
		}
		ancestor = ancestor->parentWidget();
	}
	return false;
}

std::wstring EnvValue(const wchar_t *name) {
	auto buffer = std::array<wchar_t, 2048>();
	const auto length = GetEnvironmentVariableW(name, buffer.data(), DWORD(buffer.size()));
	if (length == 0 || length >= buffer.size()) {
		return {};
	}
	return std::wstring(buffer.data(), length);
}

void WriteTextFile(const std::wstring &path, const std::string &text, bool append = false) {
	if (path.empty()) {
		return;
	}
	const auto file = CreateFileW(path.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE,
		FILE_SHARE_READ, nullptr, append ? OPEN_ALWAYS : CREATE_ALWAYS,
		FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		return;
	}
	DWORD written = 0;
	WriteFile(file, text.data(), DWORD(text.size()), &written, nullptr);
	CloseHandle(file);
}

void WriteLog(const std::string &text) {
	WriteTextFile(EnvValue(L"AYU_AURORA_SMOKE_LOG"), text + "\n", true);
}

} // namespace

extern "C" __declspec(dllexport) AyuPlugin *pluginInfo() {
	return &Plugin;
}

extern "C" __declspec(dllexport) void internalSetup() {
	Aurora::Start();
}

extern "C" __declspec(dllexport) void showcaseShutdown() {
	Aurora::Shutdown();
}

extern "C" __declspec(dllexport) Ui::EventState handleRpEvent(
		Ui::RpWidget *rp, QEvent *event) {
	if (!rp || !event) {
		return Ui::Default;
	}
	try {
		const auto widget = reinterpret_cast<QWidget *>(rp);
		const auto type = event->type();
		const auto key = uintptr_t(rp);
		switch (type) {
		case QEvent::Hide:
		case QEvent::Destroy:
			Aurora::Forget(key);
			break;
		case QEvent::FocusIn: {
			auto observation = Aurora::Observation();
			if (Inspect(widget, observation)) {
				Aurora::Observe(observation);
				Aurora::SetFocus(key, true);
			} else {
				Aurora::Forget(key);
			}
		} break;
		case QEvent::FocusOut: {
			Aurora::SetFocus(key, false);
			auto observation = Aurora::Observation();
			if (Inspect(widget, observation)) {
				Aurora::Observe(observation);
			} else {
				Aurora::Forget(key);
			}
		} break;
		case QEvent::Paint:
		case QEvent::Show:
		case QEvent::Move:
		case QEvent::Resize:
		case QEvent::Enter:
		case QEvent::Leave:
		case QEvent::WindowActivate: {
			auto observation = Aurora::Observation();
			if (Inspect(widget, observation)) {
				Aurora::Observe(observation);
			} else {
				Aurora::Forget(key);
			}
		} break;
		default:
			break;
		}
	} catch (...) {
	}
	return Ui::Default;
}

extern "C" __declspec(dllexport) void showcaseSetOptions(const ShowcaseOptions *options) {
	if (options && options->size == sizeof(ShowcaseOptions)) {
		Aurora::Configure(*options);
	}
}

extern "C" __declspec(dllexport) void showcaseGetStats(ShowcaseStats *stats) {
	if (stats && stats->size == sizeof(ShowcaseStats)) {
		Aurora::Statistics(*stats);
	}
}

extern "C" __declspec(dllexport) void showcaseDemoPointer(HWND window, int x, int y, bool click) {
	Aurora::SetDemoPointer(window, x, y, click);
}

extern "C" __declspec(dllexport) uint32_t showcaseCopyFrame(
		HWND window, void *data, uint32_t capacity, int *width, int *height) {
	if (!width || !height) {
		return 0;
	}
	return Aurora::CopyFrame(window, data, capacity, *width, *height);
}

extern "C" __declspec(dllexport) void showcaseNativeAction(int action) {
	Aurora::NativeAction(action);
}

extern "C" __declspec(dllexport) void showcaseReplayIntro() {
	Aurora::ReplayIntro();
}

extern "C" __declspec(dllexport) bool showcaseDumpNodes(const wchar_t *path) {
	return Aurora::DumpNodes(path);
}

extern "C" __declspec(dllexport) LRESULT CALLBACK showcaseNativeSmokeHook(
		int code, WPARAM wparam, LPARAM lparam) {
	if (code >= 0 && GetEnvironmentVariableW(L"AYU_AURORA_SMOKE", nullptr, 0)) {
		const auto message = reinterpret_cast<const CWPSTRUCT *>(lparam);
		const auto id = message->message;
		if (id == WM_APP + 0x67) {
			internalSetup();
			using RegisterFn = void (*)(Ui::EventHook);
			const auto registerHook = reinterpret_cast<RegisterFn>(GetProcAddress(
				GetModuleHandleW(nullptr),
				"?RegisterEventHook@Ui@@YAXV?$function@$$A6A?AW4EventState@Ui@@PEAVRpWidget@2@PEAVQEvent@@@Z@std@@@Z"));
			if (registerHook) {
				Ui::EventHook hook = &handleRpEvent;
				registerHook(hook);
				WriteLog("REGISTERED");
			} else {
				WriteLog("REGISTER FAILED");
			}
		} else if (id == WM_APP + 0x68) {
			using HookPtr = Ui::EventHook;
			using DequePtr = std::deque<HookPtr> *;
			const auto hooks = reinterpret_cast<DequePtr>(GetProcAddress(
				GetModuleHandleW(nullptr),
				"?PLEEventHooks@Ui@@3V?$deque@V?$function@$$A6A?AW4EventState@Ui@@PEAVRpWidget@2@PEAVQEvent@@@Z@std@@V?$allocator@V?$function@$$A6A?AW4EventState@Ui@@PEAVRpWidget@2@PEAVQEvent@@@Z@std@@@2@@std@@A"));
			auto before = hooks ? hooks->size() : size_t(0);
			if (hooks) {
				hooks->erase(std::remove_if(hooks->begin(), hooks->end(),
					[](const HookPtr &hook) {
						const auto target = hook.target<Ui::PluginEventHandler>();
						return target && *target == &handleRpEvent;
					}), hooks->end());
			}
			auto after = hooks ? hooks->size() : size_t(0);
			Aurora::Shutdown();
			WriteLog("SHUTDOWN " + std::to_string(before) + "->" + std::to_string(after));
		} else if (id == WM_APP + 0x6B) {
			const auto click = message->wParam != 0;
			const auto x = int(LOWORD(message->lParam));
			const auto y = int(HIWORD(message->lParam));
			Aurora::SetDemoPointer(message->hwnd, x, y, click);
		} else if (id == WM_APP + 0x6C) {
			auto stats = ShowcaseStats();
			stats.size = sizeof(stats);
			Aurora::Statistics(stats);
			char buffer[512];
			std::snprintf(buffer, sizeof(buffer),
				"registered=1\nwindows=%u\nwidgets=%u\nfocused=%u\nintroPlayed=%u\n"
				"pulses=%u\nhoverFrames=%u\nglassFrames=%u\nglassBackdrop=%u\n"
				"events=%llu\nframes=%llu\nskipped=%llu\n",
				stats.windows, stats.widgets, stats.focused, stats.introPlayed,
				stats.pulses, stats.hoverFrames, stats.glassFrames, stats.glassBackdrop,
				unsigned long long(stats.events), unsigned long long(stats.frames),
				unsigned long long(stats.skipped));
			WriteTextFile(EnvValue(L"AYU_AURORA_SMOKE_OUT"), buffer);
		} else if (id == WM_APP + 0x6D) {
			const auto path = EnvValue(L"AYU_AURORA_SMOKE_DUMP");
			const auto ok = Aurora::DumpFrame(message->hwnd, path.c_str());
			WriteLog(std::string("DUMP ") + (ok ? "OK" : "FAILED"));
		} else if (id == WM_APP + 0x6E) {
			Aurora::NativeAction(int(message->wParam));
		} else if (id == WM_APP + 0x6F) {
			Aurora::ReplayIntro();
		} else if (id == WM_APP + 0x70) {
			const auto path = EnvValue(L"AYU_AURORA_SMOKE_NODES");
			Aurora::DumpNodes(path.c_str());
		} else if (id == WM_APP + 0x71) {
			Aurora::SetFocus(uintptr_t(message->lParam), true);
		} else if (id == WM_APP + 0x72) {
			Aurora::SetFocus(uintptr_t(message->lParam), false);
		}
	}
	return CallNextHookEx(nullptr, code, wparam, lparam);
}
