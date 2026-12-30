#pragma once

#include "HostAbi.h"

namespace Aurora {

struct Observation {
	uintptr_t key = 0;
	HWND window = nullptr;
	RECT rect = {};
};

void Start();
void Stop();
void Shutdown();

void Observe(const Observation &observation);
void Forget(uintptr_t key);
void SetFocus(uintptr_t key, bool focused);

void Configure(const ShowcaseOptions &options);
void Statistics(ShowcaseStats &stats);

void SetDemoPointer(HWND window, int x, int y, bool click);
void ReplayIntro();
void NativeAction(int action);

uint32_t CopyFrame(HWND window, void *data, uint32_t capacity, int &width, int &height);
bool DumpFrame(HWND window, const wchar_t *path);
bool DumpNodes(const wchar_t *path);

} // namespace Aurora
