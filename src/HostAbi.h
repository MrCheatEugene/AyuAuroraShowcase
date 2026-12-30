#pragma once

#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <functional>

class QEvent;

namespace Ui {

class RpWidget;

enum EventState {
	Default,
	False,
	True,
	StopAndReturnTrue,
	StopAndReturnFalse,
	StopAndReturnDefault,
};

using PluginEventHandlerNotptr = EventState(RpWidget*, QEvent*);
using PluginEventHandler = PluginEventHandlerNotptr*;
using EventHook = std::function<PluginEventHandlerNotptr>;

} // namespace Ui

using ExAddToQueue = void (*)(const std::function<void()> &);

struct MemData {
	uintptr_t applicationAddr;
	uintptr_t activeUserPtr;
	uintptr_t activeSessionPtr;
	ExAddToQueue addToQueue;
};

struct AyuPlugin {
	wchar_t name[128];
	wchar_t description[255];
	wchar_t moduleName[128];
	MemData memData;
};

static_assert(sizeof(void*) == 8);
static_assert(offsetof(AyuPlugin, memData) == 1024);
static_assert(sizeof(AyuPlugin) == 1056);

struct ShowcaseOptions {
	uint32_t size = sizeof(ShowcaseOptions);
	uint32_t enabled = 1;
	uint32_t palette = 0;
	uint32_t glass = 1;
	uint32_t animations = 1;
	uint32_t hud = 1;
};

static_assert(sizeof(ShowcaseOptions) == 24);

struct ShowcaseStats {
	uint32_t size = sizeof(ShowcaseStats);
	uint32_t windows = 0;
	uint32_t widgets = 0;
	uint32_t focused = 0;
	uint32_t introPlayed = 0;
	uint32_t pulses = 0;
	uint32_t hoverFrames = 0;
	uint32_t glassFrames = 0;
	uint32_t glassBackdrop = 0;
	uint64_t events = 0;
	uint64_t frames = 0;
	uint64_t skipped = 0;
};

static_assert(sizeof(ShowcaseStats) == 64);
