#include "Effects.h"

#include <objidl.h>
#include <dwmapi.h>
#include <gdiplus.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <cstdio>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Aurora {
namespace {

using namespace Gdiplus;

constexpr auto FrameInterval = DWORD(16);
constexpr auto NodeLifetime = DWORD(9000);
constexpr auto IntroDuration = ULONGLONG(580);
constexpr auto PulseDuration = ULONGLONG(640);
constexpr auto SweepDuration = ULONGLONG(1050);
constexpr auto HoverInMs = 150.0f;
constexpr auto HoverOutMs = 170.0f;
constexpr auto HoverLerpMs = 80.0f;
constexpr auto GlassFadeMs = 190.0f;
constexpr auto TrailLifetime = ULONGLONG(280);
constexpr size_t MaxFreshIntros = 32;
constexpr size_t MaxForcedIntros = 48;
constexpr size_t MaxIntroQueue = 110;
constexpr size_t MaxNodes = 24000;
constexpr int MaxGlassArea = 320000;

struct Palette {
	const wchar_t *name;
	uint32_t first;
	uint32_t second;
	uint32_t accent;
};

const std::array<Palette, 7> Palettes = { {
	{ L"Dark", 0x8B6CFF, 0x22D3EE, 0xF472B6 },
	{ L"Cute", 0xFF8FC7, 0xB79CFF, 0xFFE4F2 },
	{ L"Furry", 0xFF9F43, 0x2EC4B6, 0xFFE8C7 },
	{ L"Aurora", 0x6D56FA, 0x20D8BA, 0xFF5FD8 },
	{ L"Glacier", 0x38BDF8, 0x818CF8, 0xE0F2FE },
	{ L"Sunset", 0xFF5F6D, 0xFFB347, 0xFF3D9E },
	{ L"Gold", 0xFBBF24, 0xF97316, 0xFFE8A3 },
} };

inline float Channel(uint32_t color, int shift) {
	return float((color >> shift) & 0xFF);
}

inline Color Tint(uint32_t rgb, float alpha) {
	return Color(
		BYTE(std::clamp(alpha, 0.0f, 255.0f)),
		BYTE((rgb >> 16) & 0xFF),
		BYTE((rgb >> 8) & 0xFF),
		BYTE(rgb & 0xFF));
}

inline uint32_t MixRgb(uint32_t a, uint32_t b, float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	const auto r = BYTE(Channel(a, 16) + (Channel(b, 16) - Channel(a, 16)) * t);
	const auto g = BYTE(Channel(a, 8) + (Channel(b, 8) - Channel(a, 8)) * t);
	const auto bl = BYTE(Channel(a, 0) + (Channel(b, 0) - Channel(a, 0)) * t);
	return (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(bl);
}

inline float EaseOutCubic(float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	const auto inv = 1.0f - t;
	return 1.0f - inv * inv * inv;
}

inline float EaseOutQuad(float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	return 1.0f - (1.0f - t) * (1.0f - t);
}

void DrawPaw(Graphics &graphics, float cx, float cy, float size, const Color &color) {
	auto brush = SolidBrush(color);
	const auto padW = size * 1.30f;
	const auto padH = size * 0.95f;
	graphics.FillEllipse(&brush, cx - padW * 0.5f, cy - padH * 0.15f, padW, padH);
	const auto toe = size * 0.44f;
	graphics.FillEllipse(&brush, cx - size * 0.62f, cy - size * 0.52f, toe, toe);
	graphics.FillEllipse(&brush, cx - size * 0.16f, cy - size * 0.86f, toe, toe);
	graphics.FillEllipse(&brush, cx + size * 0.28f, cy - size * 0.52f, toe, toe);
}

inline RectF ToRectF(const RECT &r) {
	return RectF(float(r.left), float(r.top),
		float(r.right - r.left), float(r.bottom - r.top));
}

inline RectF LerpRect(const RectF &a, const RectF &b, float t) {
	return RectF(
		a.X + (b.X - a.X) * t,
		a.Y + (b.Y - a.Y) * t,
		a.Width + (b.Width - a.Width) * t,
		a.Height + (b.Height - a.Height) * t);
}

inline float RadiusFor(const RectF &r, float scale) {
	const auto r2 = std::min(r.Width, r.Height) * 0.5f;
	const auto preferred = std::min(r.Width, r.Height) * 0.32f;
	return std::clamp(preferred, 0.0f, std::max(std::min(18.0f * scale, r2), 0.0f));
}

void Rounded(GraphicsPath &path, const RectF &rect, float radius) {
	const auto r = std::clamp(radius, 0.0f, std::min(rect.Width, rect.Height) * 0.5f);
	const auto d = r * 2.0f;
	if (d <= 0.01f) {
		path.AddRectangle(rect);
		return;
	}
	path.AddArc(rect.X, rect.Y, d, d, 180, 90);
	path.AddArc(rect.GetRight() - d, rect.Y, d, d, 270, 90);
	path.AddArc(rect.GetRight() - d, rect.GetBottom() - d, d, d, 0, 90);
	path.AddArc(rect.X, rect.GetBottom() - d, d, d, 90, 90);
	path.CloseFigure();
}

struct RoundGeometry {
	RectF rect;
	float radius = 0;
	float edgeW = 0;
	float edgeH = 0;
	float arc = 0;
	float perimeter = 0;
};

RoundGeometry MakeGeometry(const RectF &rect, float radius) {
	const auto r = std::clamp(radius, 0.0f, std::min(rect.Width, rect.Height) * 0.5f);
	const auto ew = std::max(0.0f, rect.Width - 2 * r);
	const auto eh = std::max(0.0f, rect.Height - 2 * r);
	const auto arc = 1.5707963f * r;
	return { rect, r, ew, eh, arc, 2 * ew + 2 * eh + 4 * arc };
}

PointF PointAt(const RoundGeometry &g, float s) {
	const auto p = g.perimeter;
	if (p <= 1.0f) {
		return PointF(g.rect.X, g.rect.Y);
	}
	s = std::fmod(s, p);
	if (s < 0) {
		s += p;
	}
	const auto left = g.rect.X + g.radius;
	const auto top = g.rect.Y + g.radius;
	const auto right = g.rect.GetRight() - g.radius;
	const auto bottom = g.rect.GetBottom() - g.radius;
	if (s <= g.edgeW) {
		return PointF(left + s, g.rect.Y);
	}
	s -= g.edgeW;
	if (s <= g.arc) {
		const auto a = -1.5707963f + (g.radius > 0.001f ? s / g.radius : 0.0f);
		return PointF(right + std::cos(a) * g.radius, top + std::sin(a) * g.radius);
	}
	s -= g.arc;
	if (s <= g.edgeH) {
		return PointF(g.rect.GetRight(), top + s);
	}
	s -= g.edgeH;
	if (s <= g.arc) {
		const auto a = g.radius > 0.001f ? s / g.radius : 0.0f;
		return PointF(right + std::cos(a) * g.radius, bottom + std::sin(a) * g.radius);
	}
	s -= g.arc;
	if (s <= g.edgeW) {
		return PointF(right - s, g.rect.GetBottom());
	}
	s -= g.edgeW;
	if (s <= g.arc) {
		const auto a = 1.5707963f + (g.radius > 0.001f ? s / g.radius : 0.0f);
		return PointF(left + std::cos(a) * g.radius, bottom + std::sin(a) * g.radius);
	}
	s -= g.arc;
	if (s <= g.edgeH) {
		return PointF(g.rect.X, bottom - s);
	}
	s -= g.edgeH;
	const auto a = 3.14159265f + (g.radius > 0.001f ? s / g.radius : 0.0f);
	return PointF(left + std::cos(a) * g.radius, top + std::sin(a) * g.radius);
}

void TraceArc(GraphicsPath &path, const RectF &rect, float radius,
		float startFraction, float lengthFraction) {
	const auto g = MakeGeometry(rect, radius);
	if (g.perimeter <= 1.0f || lengthFraction <= 0) {
		return;
	}
	if (lengthFraction >= 0.999f) {
		Rounded(path, rect, radius);
		return;
	}
	const auto start = startFraction * g.perimeter;
	const auto len = lengthFraction * g.perimeter;
	const auto step = std::clamp(g.perimeter / 640.0f, 1.0f, 4.0f);
	auto points = std::vector<PointF>();
	points.reserve(size_t(len / step) + 4);
	for (auto s = 0.0f; s < len; s += step) {
		points.push_back(PointAt(g, start + s));
	}
	points.push_back(PointAt(g, start + len));
	if (points.size() >= 2) {
		path.AddLines(points.data(), int(points.size()));
	}
}

struct Blend {
	std::array<Color, 6> colors;
	std::array<REAL, 6> positions;
	INT count = 0;
};

Blend MakeBlend(std::initializer_list<Color> colors) {
	auto blend = Blend();
	blend.count = INT(colors.size());
	auto index = 0;
	for (const auto &color : colors) {
		blend.colors[index] = color;
		blend.positions[index] = blend.count > 1 ? REAL(index) / REAL(blend.count - 1) : 0;
		++index;
	}
	return blend;
}

struct Rgb {
	float r = 0;
	float g = 0;
	float b = 0;
};

Rgb SampleBilinear(const std::vector<uint32_t> &image, int width, int height,
		float x, float y) {
	if (width <= 0 || height <= 0 || image.empty()) {
		return {};
	}
	x = std::clamp(x, 0.0f, float(width - 1));
	y = std::clamp(y, 0.0f, float(height - 1));
	const auto x0 = int(x);
	const auto y0 = int(y);
	const auto x1 = std::min(x0 + 1, width - 1);
	const auto y1 = std::min(y0 + 1, height - 1);
	const auto fx = x - float(x0);
	const auto fy = y - float(y0);
	const auto p00 = image[size_t(y0) * width + x0];
	const auto p10 = image[size_t(y0) * width + x1];
	const auto p01 = image[size_t(y1) * width + x0];
	const auto p11 = image[size_t(y1) * width + x1];
	auto channel = [&](int shift) {
		const auto a = Channel(p00, shift) * (1 - fx) + Channel(p10, shift) * fx;
		const auto b = Channel(p01, shift) * (1 - fx) + Channel(p11, shift) * fx;
		return a * (1 - fy) + b * fy;
	};
	return { channel(16), channel(8), channel(0) };
}

void BoxBlur(const std::vector<uint32_t> &src, std::vector<uint32_t> &dst,
		int width, int height, int radius) {
	if (width <= 0 || height <= 0) {
		return;
	}
	auto tmp = std::vector<uint32_t>(size_t(width) * height);
	const auto lineCount = std::max(width, height);
	auto pr = std::vector<int>(size_t(lineCount) + 1);
	auto pg = std::vector<int>(size_t(lineCount) + 1);
	auto pb = std::vector<int>(size_t(lineCount) + 1);
	auto pass = [&](const std::vector<uint32_t> &in, std::vector<uint32_t> &out,
			bool horizontal) {
		const auto lines = horizontal ? height : width;
		const auto len = horizontal ? width : height;
		for (auto line = 0; line != lines; ++line) {
			pr[0] = pg[0] = pb[0] = 0;
			for (auto i = 0; i != len; ++i) {
				const auto p = horizontal
					? in[size_t(line) * width + i]
					: in[size_t(i) * width + line];
				pr[i + 1] = pr[i] + int((p >> 16) & 0xFF);
				pg[i + 1] = pg[i] + int((p >> 8) & 0xFF);
				pb[i + 1] = pb[i] + int(p & 0xFF);
			}
			for (auto i = 0; i != len; ++i) {
				const auto a = std::max(0, i - radius);
				const auto b = std::min(len - 1, i + radius);
				const auto count = b - a + 1;
				const auto r = uint32_t((pr[b + 1] - pr[a]) / count);
				const auto g = uint32_t((pg[b + 1] - pg[a]) / count);
				const auto bl = uint32_t((pb[b + 1] - pb[a]) / count);
				const auto value = (r << 16) | (g << 8) | bl;
				if (horizontal) {
					out[size_t(line) * width + i] = value;
				} else {
					out[size_t(i) * width + line] = value;
				}
			}
		}
	};
	pass(src, tmp, true);
	pass(tmp, dst, false);
}

bool FileExistsColorData(const std::vector<uint32_t> &pixels) {
	if (pixels.size() < 16) {
		return false;
	}
	uint32_t first = pixels.front();
	auto different = false;
	for (auto i = size_t(0); i < pixels.size(); i += std::max<size_t>(1, pixels.size() / 128)) {
		if (pixels[i] != first) {
			different = true;
			break;
		}
	}
	return different;
}

struct Node {
	Observation observation;
	ULONGLONG updated = 0;
};

struct Intro {
	uintptr_t key = 0;
	RectF rect;
	ULONGLONG start = 0;
	ULONGLONG duration = IntroDuration;
};

struct Pulse {
	HWND window = nullptr;
	POINT position = {};
	ULONGLONG started = 0;
};

struct TrailPoint {
	POINT position = {};
	ULONGLONG time = 0;
};

struct Layer {
	HWND window = nullptr;
	HWND owner = nullptr;
	HDC dc = nullptr;
	HBITMAP dib = nullptr;
	HGDIOBJ previous = nullptr;
	void *pixels = nullptr;
	int width = 0;
	int height = 0;
	bool shown = false;
	bool baseline = false;
	bool forceFresh = false;
	ULONGLONG created = 0;
	ULONGLONG rendered = 0;
	POINT lastOrigin = { INT_MIN, INT_MIN };
	ShowcaseOptions appliedOptions;

	std::unordered_set<uintptr_t> seen;
	std::vector<Intro> intros;

	uintptr_t hoverKey = 0;
	float hover = 0;
	RectF hoverRect;
	RectF hoverTarget;
	RectF hoverFrom;
	bool hoverHasRect = false;

	float glassAmount = 0;
	uintptr_t glassKey = 0;
	RectF glassRect;
	bool glassHasRect = false;
	RECT glassRegion = {};
	bool glassHasRegion = false;
	bool glassSnapshotReady = false;
	bool glassClearPending = false;
	RECT glassClearRegion = {};
	bool glassBackdropValid = false;

	std::vector<uint32_t> blurA;
	std::vector<uint32_t> blurB;
	HDC captureDc = nullptr;
	HBITMAP captureBmp = nullptr;
	HGDIOBJ capturePrevious = nullptr;
	void *capturePixels = nullptr;
	int captureWidth = 0;
	int captureHeight = 0;

	std::deque<TrailPoint> trail;

	Layer() = default;
	Layer(const Layer &) = delete;
	Layer &operator=(const Layer &) = delete;
	~Layer();

	bool Resize(int w, int h);
	void Clear();
	bool EnsureCapture(int w, int h);
	void ClearCapture();
};

Layer::~Layer() {
	ClearCapture();
	Clear();
	if (window) {
		DestroyWindow(window);
	}
}

void Layer::Clear() {
	if (dc && previous) {
		SelectObject(dc, previous);
	}
	if (dib) {
		DeleteObject(dib);
	}
	if (dc) {
		DeleteDC(dc);
	}
	dc = nullptr;
	dib = nullptr;
	previous = nullptr;
	pixels = nullptr;
	width = height = 0;
}

bool Layer::Resize(int w, int h) {
	if (width == w && height == h && pixels) {
		return true;
	}
	Clear();
	if (w <= 0 || h <= 0 || w > 8192 || h > 8192) {
		return false;
	}
	auto info = BITMAPINFO();
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = w;
	info.bmiHeader.biHeight = -h;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	dc = CreateCompatibleDC(nullptr);
	dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
	if (!dc || !dib || !pixels) {
		Clear();
		return false;
	}
	previous = SelectObject(dc, dib);
	width = w;
	height = h;
	return true;
}

void Layer::ClearCapture() {
	if (captureDc && capturePrevious) {
		SelectObject(captureDc, capturePrevious);
	}
	if (captureBmp) {
		DeleteObject(captureBmp);
	}
	if (captureDc) {
		DeleteDC(captureDc);
	}
	captureDc = nullptr;
	captureBmp = nullptr;
	capturePrevious = nullptr;
	capturePixels = nullptr;
	captureWidth = captureHeight = 0;
}

bool Layer::EnsureCapture(int w, int h) {
	if (captureWidth == w && captureHeight == h && capturePixels) {
		return true;
	}
	ClearCapture();
	if (w <= 0 || h <= 0 || w > 4096 || h > 4096) {
		return false;
	}
	auto info = BITMAPINFO();
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = w;
	info.bmiHeader.biHeight = -h;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	captureDc = CreateCompatibleDC(nullptr);
	captureBmp = CreateDIBSection(captureDc, &info, DIB_RGB_COLORS, &capturePixels, nullptr, 0);
	if (!captureDc || !captureBmp || !capturePixels) {
		ClearCapture();
		return false;
	}
	capturePrevious = SelectObject(captureDc, captureBmp);
	captureWidth = w;
	captureHeight = h;
	return true;
}

const Observation *PickHover(const std::vector<Node> &nodes, POINT point, double maxArea) {
	const Observation *picked = nullptr;
	auto best = maxArea;
	for (const auto &node : nodes) {
		const auto &r = node.observation.rect;
		const auto area = double(r.right - r.left) * double(r.bottom - r.top);
		if (area <= 0 || area > best) {
			continue;
		}
		if (point.x < r.left || point.x >= r.right
			|| point.y < r.top || point.y >= r.bottom) {
			continue;
		}
		if (picked && area == best && node.observation.key >= picked->key) {
			continue;
		}
		picked = &node.observation;
		best = area;
	}
	return picked;
}

const Observation *PickGlass(const std::vector<Node> &nodes, POINT point,
		double maxArea, float minWidth, float minHeight) {
	const Observation *picked = nullptr;
	auto best = maxArea;
	for (const auto &node : nodes) {
		const auto &r = node.observation.rect;
		const auto w = double(r.right - r.left);
		const auto h = double(r.bottom - r.top);
		const auto area = w * h;
		if (area <= 0 || area > best || w < minWidth || h < minHeight) {
			continue;
		}
		if (point.x < r.left || point.x >= r.right
			|| point.y < r.top || point.y >= r.bottom) {
			continue;
		}
		if (picked && area == best && node.observation.key >= picked->key) {
			continue;
		}
		picked = &node.observation;
		best = area;
	}
	return picked;
}

class Engine {
public:
	void Start();
	void Stop();
	void ShutdownLayer();
	void Observe(const Observation &observation);
	void Forget(uintptr_t key);
	void SetFocus(uintptr_t key, bool focused);
	void Configure(const ShowcaseOptions &options);
	void Statistics(ShowcaseStats &stats);
	void Demo(HWND window, int x, int y, bool click);
	void ReplayIntro();
	void NativeAction(int action);
	uint32_t CopyFrame(HWND window, void *data, uint32_t capacity, int &width, int &height);
	bool DumpFrame(HWND window, const wchar_t *path);
	bool DumpNodes(const wchar_t *path);

private:
	void Run();
	void Tick();
	bool CaptureGlass(Layer &layer, HWND owner, const RECT &region, ULONGLONG now, float scale);
	void ComposeGlass(Layer &layer, HWND owner, const RECT &region, float radius,
		float scale, const Palette &palette, ULONGLONG now, float amount);
	void Render(Layer &layer, const std::vector<Node> &nodes, POINT cursor,
		ULONGLONG now, const ShowcaseOptions &options, const std::vector<uintptr_t> &focusKeys,
		float scale, bool demo, bool foreground);

	std::mutex _mutex;
	std::mutex _lifecycle;
	std::mutex _renderMutex;
	std::unordered_map<uintptr_t, Node> _nodes;
	std::unordered_set<uintptr_t> _focused;
	std::unordered_set<uintptr_t> _pinned;
	std::vector<uintptr_t> _forgotten;
	std::unordered_map<HWND, std::unique_ptr<Layer>> _layers;
	std::deque<Pulse> _pulses;
	std::vector<Pulse> _pendingPulses;
	ShowcaseOptions _options;
	ShowcaseOptions _renderOptions;
	std::atomic<bool> _running = false;
	std::atomic<bool> _replayIntro = false;
	std::atomic<uint64_t> _events = 0;
	std::atomic<uint64_t> _frames = 0;
	std::atomic<uint64_t> _skipped = 0;
	std::atomic<uint32_t> _pulsesCount = 0;
	std::atomic<uint32_t> _introCount = 0;
	std::atomic<uint64_t> _hoverFrames = 0;
	std::atomic<uint64_t> _glassFrames = 0;
	std::atomic<uint64_t> _backdropFrames = 0;
	std::atomic<uint32_t> _windows = 0;
	std::thread _thread;
	HWND _demoWindow = nullptr;
	POINT _demoPosition = {};
	bool _demoClick = false;
	bool _lastClick = false;
	bool _lastF6 = false;
	bool _lastF7 = false;
	bool _lastF8 = false;
	bool _lastF9 = false;
	bool _lastF10 = false;
};

Engine &Instance() {
	static auto engine = new Engine();
	return *engine;
}

void Engine::Start() {
	const auto lock = std::lock_guard(_lifecycle);
	if (!_running.exchange(true)) {
		_thread = std::thread([this] { Run(); });
	}
}

void Engine::Stop() {
	const auto lock = std::lock_guard(_lifecycle);
	_running = false;
	if (_thread.joinable()) {
		const auto handle = HANDLE(_thread.native_handle());
		while (MsgWaitForMultipleObjectsEx(1, &handle, 20, QS_ALLINPUT, MWMO_INPUTAVAILABLE)
			!= WAIT_OBJECT_0) {
			auto message = MSG();
			while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
				TranslateMessage(&message);
				DispatchMessageW(&message);
			}
		}
		_thread.join();
	}
	const auto lockState = std::lock_guard(_mutex);
	_nodes.clear();
	_focused.clear();
	_pinned.clear();
	_pendingPulses.clear();
	_forgotten.clear();
	_demoWindow = nullptr;
	_windows = 0;
	_skipped = 0;
}

void Engine::ShutdownLayer() {
	Stop();
}

void Engine::Observe(const Observation &observation) {
	++_events;
	const auto now = GetTickCount64();
	const auto lock = std::lock_guard(_mutex);
	if (_nodes.size() < MaxNodes || _nodes.contains(observation.key)) {
		_nodes[observation.key] = { observation, now };
	} else {
		++_skipped;
	}
}

void Engine::Forget(uintptr_t key) {
	const auto lock = std::lock_guard(_mutex);
	_nodes.erase(key);
	_focused.erase(key);
	_forgotten.push_back(key);
}

void Engine::SetFocus(uintptr_t key, bool focused) {
	const auto lock = std::lock_guard(_mutex);
	if (focused) {
		_focused.insert(key);
	} else {
		_focused.erase(key);
	}
}

void Engine::Configure(const ShowcaseOptions &options) {
	const auto lock = std::lock_guard(_mutex);
	_options = options;
	_options.palette %= uint32_t(Palettes.size());
	_options.enabled = _options.enabled ? 1 : 0;
	_options.glass = _options.glass ? 1 : 0;
	_options.animations = _options.animations ? 1 : 0;
	_options.hud = _options.hud ? 1 : 0;
	_renderOptions = _options;
}

void Engine::Statistics(ShowcaseStats &stats) {
	const auto lock = std::lock_guard(_mutex);
	stats.widgets = uint32_t(_nodes.size());
	stats.focused = uint32_t(_focused.size());
	stats.windows = _windows.load();
	stats.introPlayed = _introCount.load();
	stats.pulses = _pulsesCount.load();
	stats.hoverFrames = uint32_t(std::min<uint64_t>(_hoverFrames.load(), 0xFFFFFFFFull));
	stats.glassFrames = uint32_t(std::min<uint64_t>(_glassFrames.load(), 0xFFFFFFFFull));
	stats.glassBackdrop = uint32_t(std::min<uint64_t>(_backdropFrames.load(), 0xFFFFFFFFull));
	stats.events = _events.load();
	stats.frames = _frames.load();
	stats.skipped = _skipped.load();
}

void Engine::Demo(HWND window, int x, int y, bool click) {
	const auto now = GetTickCount64();
	const auto lock = std::lock_guard(_mutex);
	_demoWindow = window;
	_demoPosition = { x, y };
	_demoClick = click;
	if (click) {
		_pendingPulses.push_back({ window, { x, y }, now });
	}
}

void Engine::ReplayIntro() {
	_replayIntro = true;
}

void Engine::NativeAction(int action) {
	const auto lock = std::lock_guard(_mutex);
	switch (action) {
	case 1: _options.palette = (_options.palette + 1) % uint32_t(Palettes.size()); break;
	case 2: _options.glass = _options.glass ? 0 : 1; break;
	case 3: _options.animations = _options.animations ? 0 : 1; break;
	case 4: _options.hud = _options.hud ? 0 : 1; break;
	case 5: _options.enabled = _options.enabled ? 0 : 1; break;
	case 6: _replayIntro = true; break;
	default: {
		if (action >= 10 && action < 10 + int(Palettes.size())) {
			_options.palette = uint32_t(action - 10);
		}
	} break;
	}
	_options.palette %= uint32_t(Palettes.size());
	_options.enabled = _options.enabled ? 1 : 0;
	_options.glass = _options.glass ? 1 : 0;
	_options.animations = _options.animations ? 1 : 0;
	_options.hud = _options.hud ? 1 : 0;
	_renderOptions = _options;
}

uint32_t Engine::CopyFrame(HWND window, void *data, uint32_t capacity,
		int &width, int &height) {
	const auto lock = std::unique_lock(_renderMutex, std::try_to_lock);
	if (!lock.owns_lock()) {
		return 0;
	}
	auto it = _layers.find(window);
	if (it == _layers.end() && window) {
		const auto root = GetAncestor(window, GA_ROOT);
		for (auto i = _layers.begin(); i != _layers.end(); ++i) {
			if (GetAncestor(i->first, GA_ROOT) == root) {
				it = i;
				break;
			}
		}
	}
	if (it == _layers.end() || !it->second->pixels) {
		return 0;
	}
	const auto &layer = *it->second;
	width = layer.width;
	height = layer.height;
	const auto required = uint32_t(width) * uint32_t(height) * 4;
	if (data && capacity >= required) {
		std::memcpy(data, layer.pixels, required);
	}
	return required;
}

bool Engine::DumpFrame(HWND window, const wchar_t *path) {
	if (!path) {
		return false;
	}
	const auto lock = std::unique_lock(_renderMutex, std::try_to_lock);
	if (!lock.owns_lock()) {
		return false;
	}
	auto it = _layers.find(window);
	if (it == _layers.end() && window) {
		const auto root = GetAncestor(window, GA_ROOT);
		for (auto i = _layers.begin(); i != _layers.end(); ++i) {
			if (GetAncestor(i->first, GA_ROOT) == root) {
				it = i;
				break;
			}
		}
	}
	if (it == _layers.end() || !it->second->pixels
		|| it->second->width <= 0 || it->second->height <= 0) {
		return false;
	}
	const auto &layer = *it->second;
	const auto width = layer.width;
	const auto height = layer.height;
	const auto bytes = DWORD(size_t(width) * height * 4);
	const auto file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ,
		nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		return false;
	}
	DWORD written = 0;
	WriteFile(file, &width, sizeof(width), &written, nullptr);
	WriteFile(file, &height, sizeof(height), &written, nullptr);
	WriteFile(file, layer.pixels, bytes, &written, nullptr);
	CloseHandle(file);
	return true;
}

bool Engine::DumpNodes(const wchar_t *path) {
	if (!path) {
		return false;
	}
	auto text = std::string();
	{
		const auto lock = std::lock_guard(_mutex);
		for (const auto &[key, node] : _nodes) {
			const auto &r = node.observation.rect;
			char line[160];
			std::snprintf(line, sizeof(line), "0x%llX %p %ld %ld %ld %ld\n",
				unsigned long long(key), node.observation.window,
				r.left, r.top, r.right, r.bottom);
			text += line;
		}
	}
	const auto file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ,
		nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		return false;
	}
	DWORD written = 0;
	WriteFile(file, text.data(), DWORD(text.size()), &written, nullptr);
	CloseHandle(file);
	return true;
}

LRESULT CALLBACK LayerProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
	if (message == WM_NCHITTEST) {
		return HTTRANSPARENT;
	} else if (message == WM_MOUSEACTIVATE) {
		return MA_NOACTIVATE;
	} else if (message == WM_ERASEBKGND) {
		return 1;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

void Engine::Run() {
	auto token = ULONG_PTR();
	auto startup = GdiplusStartupInput();
	if (GdiplusStartup(&token, &startup, nullptr) != Ok) {
		_running = false;
		return;
	}
	HMODULE module = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
		| GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&LayerProc), &module);
	auto windowClass = WNDCLASSEXW();
	windowClass.cbSize = sizeof(windowClass);
	windowClass.hInstance = module;
	windowClass.lpfnWndProc = LayerProc;
	windowClass.lpszClassName = L"AyuAuroraShowcase.Layer.v1";
	RegisterClassExW(&windowClass);
	while (_running) {
		auto message = MSG();
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		{
			const auto renderLock = std::lock_guard(_renderMutex);
			Tick();
		}
		MsgWaitForMultipleObjectsEx(0, nullptr, FrameInterval, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
	}
	{
		const auto renderLock = std::lock_guard(_renderMutex);
		_layers.clear();
	}
	UnregisterClassW(windowClass.lpszClassName, module);
	GdiplusShutdown(token);
}

void Engine::Tick() {
	const auto now = GetTickCount64();
	auto groups = std::unordered_map<HWND, std::vector<Node>>();
	auto focusKeys = std::vector<uintptr_t>();
	auto forgotten = std::vector<uintptr_t>();
	auto replay = _replayIntro.exchange(false);
	auto demoWindow = HWND();
	auto demoPosition = POINT();
	{
		const auto lock = std::lock_guard(_mutex);
		for (auto it = _nodes.begin(); it != _nodes.end();) {
			const auto key = it->first;
			const auto &node = it->second;
			const auto alive = IsWindow(node.observation.window);
			const auto fresh = now - node.updated < NodeLifetime;
			const auto pinned = _pinned.contains(key);
			if (!alive || (!fresh && !pinned)) {
				_forgotten.push_back(key);
				it = _nodes.erase(it);
			} else {
				groups[node.observation.window].push_back(node);
				++it;
			}
		}
		for (auto key : _focused) {
			if (!_nodes.contains(key)) {
				_focused.erase(key);
			} else {
				focusKeys.push_back(key);
			}
		}
		for (const auto &pulse : _pendingPulses) {
			_pulses.push_back(pulse);
			++_pulsesCount;
		}
		_pendingPulses.clear();
		forgotten.swap(_forgotten);
		demoWindow = _demoWindow;
		demoPosition = _demoPosition;

		auto process = DWORD();
		GetWindowThreadProcessId(GetForegroundWindow(), &process);
		if (process == GetCurrentProcessId()) {
			auto edge = [&](int key, bool &last) {
				const auto down = (GetAsyncKeyState(key) & 0x8000) != 0;
				const auto pressed = down && !last;
				last = down;
				return pressed;
			};
			if (edge(VK_F6, _lastF6)) {
				_options.animations = _options.animations ? 0 : 1;
			}
			if (edge(VK_F7, _lastF7)) {
				_options.glass = _options.glass ? 0 : 1;
			}
			if (edge(VK_F8, _lastF8)) {
				_options.enabled = _options.enabled ? 0 : 1;
			}
			if (edge(VK_F9, _lastF9)) {
				_options.palette = (_options.palette + 1) % uint32_t(Palettes.size());
			}
			if (edge(VK_F10, _lastF10)) {
				_options.hud = _options.hud ? 0 : 1;
			}
		}
		_renderOptions = _options;
	}
	for (const auto key : forgotten) {
		for (auto &[hwnd, layer] : _layers) {
			layer->seen.erase(key);
		}
	}
	while (!_pulses.empty() && now - _pulses.front().started > PulseDuration) {
		_pulses.pop_front();
	}
	const auto options = _renderOptions;
	const auto foregroundHwnd = GetForegroundWindow();
	const auto foregroundRoot = foregroundHwnd ? GetAncestor(foregroundHwnd, GA_ROOT) : nullptr;
	auto cursor = POINT();
	GetCursorPos(&cursor);
	const auto clicked = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;

	auto pinned = std::unordered_set<uintptr_t>();
	for (auto &[owner, nodes] : groups) {
		auto &slot = _layers[owner];
		if (!slot) {
			slot = std::make_unique<Layer>();
			slot->owner = owner;
			HMODULE module = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
				| GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCWSTR>(&LayerProc), &module);
			slot->window = CreateWindowExW(
				WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
				L"AyuAuroraShowcase.Layer.v1", L"Ayu Aurora", WS_POPUP,
				0, 0, 0, 0, owner, nullptr, module, nullptr);
			if (slot->window) {
				slot->created = now;
			}
		}
		if (!slot->window) {
			continue;
		}
		const auto ownerRoot = GetAncestor(owner, GA_ROOT);
		const auto demo = demoWindow && (owner == demoWindow
			|| ownerRoot == GetAncestor(demoWindow, GA_ROOT));
		const auto foreground = demo || (ownerRoot == foregroundRoot);
		const auto active = options.enabled
			&& IsWindowVisible(owner) && !IsIconic(owner) && foreground;
		if (!active) {
			if (slot->shown) {
				ShowWindow(slot->window, SW_HIDE);
				slot->shown = false;
			}
			slot->hover = 0;
			slot->hoverKey = 0;
			slot->glassAmount = 0;
			slot->glassKey = 0;
			slot->glassHasRect = false;
			slot->glassSnapshotReady = false;
			slot->glassHasRegion = false;
			slot->glassClearPending = false;
			slot->hoverHasRect = false;
			slot->intros.clear();
			slot->trail.clear();
			continue;
		}

		auto local = POINT();
		RECT client = {};
		GetClientRect(owner, &client);
		if (demo) {
			local = demoPosition;
		} else {
			auto origin = POINT();
			ClientToScreen(owner, &origin);
			local = { cursor.x - origin.x, cursor.y - origin.y };
			if (clicked && !_lastClick && PtInRect(&client, local)) {
				_pulses.push_back({ owner, local, now });
				++_pulsesCount;
			}
		}
		if (demo && _demoClick) {
			_demoClick = false;
		}

		if (replay || slot->forceFresh) {
			slot->seen.clear();
			slot->forceFresh = true;
		}
		const auto forced = slot->forceFresh;
		slot->forceFresh = false;

		if (!slot->baseline) {
			for (const auto &node : nodes) {
				slot->seen.insert(node.observation.key);
			}
			slot->baseline = true;
		} else {
			auto freshNodes = std::vector<const Node *>();
			for (const auto &node : nodes) {
				if (slot->seen.insert(node.observation.key).second) {
					freshNodes.push_back(&node);
				}
			}
			if (!freshNodes.empty()) {
				std::sort(freshNodes.begin(), freshNodes.end(),
					[](const Node *a, const Node *b) {
						if (a->observation.rect.top != b->observation.rect.top) {
							return a->observation.rect.top < b->observation.rect.top;
						}
						if (a->observation.rect.left != b->observation.rect.left) {
							return a->observation.rect.left < b->observation.rect.left;
						}
						return a->observation.key < b->observation.key;
					});
				const auto scale = float(GetDpiForWindow(owner) ? GetDpiForWindow(owner) : 96) / 96.0f;
				const auto windowArea = double(client.right) * client.bottom;
				auto eligible = std::vector<const Node *>();
				for (const auto *node : freshNodes) {
					const auto &r = node->observation.rect;
					const auto w = r.right - r.left;
					const auto h = r.bottom - r.top;
					const auto area = double(w) * h;
					if (w < int(20 * scale) || h < int(12 * scale)) {
						continue;
					}
					if (area > windowArea * 0.34) {
						continue;
					}
					eligible.push_back(node);
				}
				const auto limit = forced ? MaxForcedIntros : MaxFreshIntros;
				if (forced || eligible.size() <= MaxFreshIntros) {
					const auto count = std::min(eligible.size(), limit);
					for (auto i = size_t(0); i != count; ++i) {
						if (slot->intros.size() >= MaxIntroQueue) {
							break;
						}
						slot->intros.push_back({
							eligible[i]->observation.key,
							ToRectF(eligible[i]->observation.rect),
							now + ULONGLONG(i * (forced ? 16 : 18)),
							IntroDuration
						});
						++_introCount;
					}
				}
			}
		}

		if (slot->intros.size() > MaxIntroQueue) {
			slot->intros.erase(slot->intros.begin(), slot->intros.begin()
				+ (slot->intros.size() - MaxIntroQueue));
		}

		const auto scale = float(GetDpiForWindow(owner) ? GetDpiForWindow(owner) : 96) / 96.0f;
		Render(*slot, nodes, local, now, options, focusKeys, scale, demo, foreground);

		if (slot->hoverKey) {
			pinned.insert(slot->hoverKey);
		}
		if (slot->glassKey) {
			pinned.insert(slot->glassKey);
		}
		if (slot->shown && slot->hover > 0.05f) {
			++_hoverFrames;
		}
		if (slot->shown && slot->glassAmount > 0.05f) {
			++_glassFrames;
			if (slot->glassBackdropValid) {
				++_backdropFrames;
			}
		}
	}
	_lastClick = clicked;
	{
		const auto lock = std::lock_guard(_mutex);
		_pinned = std::move(pinned);
	}
	for (auto it = _layers.begin(); it != _layers.end();) {
		if (!groups.contains(it->first)) {
			it = _layers.erase(it);
		} else {
			++it;
		}
	}
	_windows = uint32_t(_layers.size());
}

bool Engine::CaptureGlass(Layer &layer, HWND owner, const RECT &region,
		ULONGLONG now, float scale) {
	const auto rw = region.right - region.left;
	const auto rh = region.bottom - region.top;
	layer.glassRegion = region;
	layer.glassHasRegion = true;
	layer.glassSnapshotReady = true;
	layer.glassBackdropValid = false;
	if (rw <= 0 || rh <= 0 || rw * rh > MaxGlassArea * std::max(1, int(scale * scale))) {
		return false;
	}
	if (!layer.EnsureCapture(rw, rh)) {
		return false;
	}
	auto clientOrigin = POINT();
	if (!ClientToScreen(owner, &clientOrigin)) {
		return false;
	}
	DwmFlush();
	const auto screenX = clientOrigin.x + region.left;
	const auto screenY = clientOrigin.y + region.top;
	const auto screen = GetDC(nullptr);
	const auto ok = screen && BitBlt(layer.captureDc, 0, 0, rw, rh, screen,
		screenX, screenY, SRCCOPY | CAPTUREBLT);
	if (screen) {
		ReleaseDC(nullptr, screen);
	}
	if (!ok || !layer.capturePixels) {
		return false;
	}
	const auto pixels = static_cast<const uint32_t *>(layer.capturePixels);
	layer.blurA.resize(size_t(rw) * rh);
	layer.blurB.resize(size_t(rw) * rh);
	for (auto i = size_t(0); i < size_t(rw) * rh; ++i) {
		layer.blurA[i] = pixels[i];
	}
	if (!FileExistsColorData(layer.blurA)) {
		return false;
	}
	const auto radiusBlur = std::max(2, int(std::lround(5.0f * scale)));
	BoxBlur(layer.blurA, layer.blurB, rw, rh, radiusBlur);
	BoxBlur(layer.blurB, layer.blurA, rw, rh, radiusBlur);
	BoxBlur(layer.blurA, layer.blurB, rw, rh, radiusBlur);
	layer.glassBackdropValid = true;
	return true;
}

void Engine::ComposeGlass(Layer &layer, HWND owner, const RECT &region, float radius,
		float scale, const Palette &palette, ULONGLONG now, float amount) {
	const auto rw = region.right - region.left;
	const auto rh = region.bottom - region.top;
	if (rw <= 0 || rh <= 0 || !layer.pixels) {
		return;
	}
	const auto validBackdrop = layer.glassBackdropValid
		&& layer.glassRegion.left == region.left && layer.glassRegion.top == region.top
		&& layer.glassRegion.right == region.right && layer.glassRegion.bottom == region.bottom
		&& layer.blurB.size() == size_t(rw) * rh;
	const auto rad = std::clamp(radius, 0.0f, std::min(rw, rh) * 0.5f);
	const auto cx = rw * 0.5f;
	const auto cy = rh * 0.5f;
	const auto hx = rw * 0.5f - rad;
	const auto hy = rh * 0.5f - rad;
	const auto time = float(now % 1000000) * 0.001f;
	const auto target = static_cast<uint32_t *>(layer.pixels) + size_t(region.top) * layer.width + region.left;
	const auto stride = layer.width;
	for (auto py = 0; py != rh; ++py) {
		const auto fy = py + 0.5f;
		for (auto px = 0; px != rw; ++px) {
			const auto fx = px + 0.5f;
			const auto qx = fx - cx;
			const auto qy = fy - cy;
			const auto ex = std::fabs(qx) - hx;
			const auto ey = std::fabs(qy) - hy;
			const auto dx = std::max(ex, 0.0f);
			const auto dy = std::max(ey, 0.0f);
			const auto dist = std::sqrt(dx * dx + dy * dy) + std::min(std::max(ex, ey), 0.0f) - rad;
			const auto mask = std::clamp(0.5f - dist, 0.0f, 1.0f) * amount;
			if (mask <= 0.004f) {
				continue;
			}
			const auto depth = std::clamp(-dist, 0.0f, 400.0f);
			const auto edge = 1.0f - std::clamp(depth / (rad * 1.15f + 1.0f), 0.0f, 1.0f);
			const auto edge2 = edge * edge;
			auto inwardX = 0.0f;
			auto inwardY = 0.0f;
			if (ex > 0.0f || ey > 0.0f) {
				if (ex > 0.0f && ey > 0.0f) {
					const auto len = std::sqrt(ex * ex + ey * ey);
					inwardX = -(ex / len) * (qx >= 0 ? 1.0f : -1.0f);
					inwardY = -(ey / len) * (qy >= 0 ? 1.0f : -1.0f);
				} else if (ex > 0.0f) {
					inwardX = -(qx >= 0 ? 1.0f : -1.0f);
				} else {
					inwardY = -(qy >= 0 ? 1.0f : -1.0f);
				}
			} else if (ex > ey) {
				inwardX = -(qx >= 0 ? 1.0f : -1.0f);
			} else {
				inwardY = -(qy >= 0 ? 1.0f : -1.0f);
			}
			const auto bend = edge2 * 16.0f * scale;
			const auto waveX = std::sin(fy / scale * 0.055f + time * 1.9f + fx / scale * 0.011f)
				* (0.8f + 2.6f * edge2) * scale;
			const auto waveY = std::cos(fx / scale * 0.047f - time * 1.45f + fy / scale * 0.021f)
				* (0.5f + 1.6f * edge2) * scale;
			const auto ox = inwardX * bend + waveX;
			const auto oy = inwardY * bend + waveY;
			auto color = Rgb();
			if (validBackdrop) {
				const auto dispersion = 0.035f + 0.055f * edge2;
				const auto red = SampleBilinear(layer.blurB, rw, rh,
					fx + ox * (1.0f + dispersion), fy + oy * (1.0f + dispersion));
				const auto green = SampleBilinear(layer.blurB, rw, rh, fx + ox, fy + oy);
				const auto blue = SampleBilinear(layer.blurB, rw, rh,
					fx + ox * (1.0f - dispersion), fy + oy * (1.0f - dispersion));
				color = { red.r, green.g, blue.b };
			} else {
				const auto u = (fx / rw) * 0.55f + (fy / rh) * 0.45f;
				const auto wave = 0.5f + 0.5f * std::sin(time * 0.9f + u * 5.0f + fx / scale * 0.005f);
				const auto base = MixRgb(palette.first, palette.second, u);
				const auto highlight = MixRgb(base, palette.accent, 0.25f * wave);
				color = { Channel(highlight, 16) * 0.30f + 18.0f,
					Channel(highlight, 8) * 0.30f + 20.0f,
					Channel(highlight, 0) * 0.30f + 28.0f };
			}
			const auto luma = color.r * 0.299f + color.g * 0.587f + color.b * 0.114f;
			auto r = std::clamp(luma + (color.r - luma) * 1.10f, 0.0f, 255.0f) * 1.04f;
			auto g = std::clamp(luma + (color.g - luma) * 1.10f, 0.0f, 255.0f) * 1.04f;
			auto b = std::clamp(luma + (color.b - luma) * 1.10f, 0.0f, 255.0f) * 1.04f;
			const auto gradU = std::clamp((fx / rw + fy / rh) * 0.5f, 0.0f, 1.0f);
			const auto tintColor = MixRgb(palette.first, palette.second, gradU);
			const auto tintStrength = 0.15f;
			r = r * (1 - tintStrength) + Channel(tintColor, 16) * tintStrength + 8.0f;
			g = g * (1 - tintStrength) + Channel(tintColor, 8) * tintStrength + 9.0f;
			b = b * (1 - tintStrength) + Channel(tintColor, 0) * tintStrength + 12.0f;
			const auto sheenPos = std::fmod(time * 0.34f, 1.7f) - 0.35f;
			const auto diag = (fx + fy * 0.75f) / (rw + rh * 0.75f);
			const auto sheenDelta = (diag - sheenPos) / 0.052f;
			const auto sheen = std::exp(-sheenDelta * sheenDelta) * 46.0f;
			const auto gloss = std::clamp(1.0f - fy / (rh * 0.42f), 0.0f, 1.0f) * 7.0f;
			const auto rim = edge2 * 34.0f;
			const auto add = sheen + gloss + rim;
			r = std::clamp(r + add, 0.0f, 255.0f);
			g = std::clamp(g + add, 0.0f, 255.0f);
			b = std::clamp(b + add, 0.0f, 255.0f);
			const auto alpha = std::clamp(mask * 0.90f, 0.0f, 1.0f);
			const auto byteA = BYTE(std::lround(alpha * 255.0f));
			const auto byteR = BYTE(std::lround(std::clamp(r * alpha, 0.0f, 255.0f)));
			const auto byteG = BYTE(std::lround(std::clamp(g * alpha, 0.0f, 255.0f)));
			const auto byteB = BYTE(std::lround(std::clamp(b * alpha, 0.0f, 255.0f)));
			target[size_t(py) * stride + px] = (uint32_t(byteA) << 24)
				| (uint32_t(byteR) << 16) | (uint32_t(byteG) << 8) | uint32_t(byteB);
		}
	}
}

void Engine::Render(Layer &layer, const std::vector<Node> &nodes, POINT cursor,
		ULONGLONG now, const ShowcaseOptions &options, const std::vector<uintptr_t> &focusKeys,
		float scale, bool demo, bool foreground) {
	auto client = RECT();
	GetClientRect(layer.owner, &client);
	const auto width = int(client.right);
	const auto height = int(client.bottom);
	if (width < 120 || height < 80 || width > 8192 || height > 8192) {
		if (layer.shown) {
			ShowWindow(layer.window, SW_HIDE);
			layer.shown = false;
		}
		return;
	}
	const auto needsResize = layer.width != width || layer.height != height;
	if (!layer.Resize(width, height)) {
		return;
	}
	if (needsResize) {
		layer.glassSnapshotReady = false;
		layer.glassHasRegion = false;
		layer.glassClearPending = false;
	}
	auto origin = POINT();
	ClientToScreen(layer.owner, &origin);
	const auto moved = origin.x != layer.lastOrigin.x || origin.y != layer.lastOrigin.y;
	const auto optionsChanged = std::memcmp(&layer.appliedOptions, &options, sizeof(options)) != 0;
	const auto elapsed = layer.rendered
		? float(std::clamp<ULONGLONG>(now - layer.rendered, 1, 50))
		: float(FrameInterval);

	const auto maxArea = double(width) * height * 0.38;
	const auto target = PickHover(nodes, cursor, maxArea);
	if (target) {
		const auto next = ToRectF(target->rect);
		if (layer.hoverKey != target->key) {
			if (layer.hover < 0.05f || !layer.hoverHasRect) {
				layer.hoverRect = next;
				layer.hoverHasRect = true;
			}
			layer.hoverKey = target->key;
		}
		layer.hoverTarget = next;
		const auto k = 1.0f - std::exp(-elapsed / HoverLerpMs);
		layer.hoverRect = LerpRect(layer.hoverRect, layer.hoverTarget, k);
		layer.hover = std::min(1.0f, layer.hover + elapsed / HoverInMs);
	} else {
		layer.hoverKey = 0;
		layer.hover = std::max(0.0f, layer.hover - elapsed / HoverOutMs);
	}

	const auto hoverVisible = layer.hover > 0.005f && layer.hoverHasRect;
	const auto glassNode = (options.glass && target)
		? PickGlass(nodes, cursor, double(width) * height * 0.34,
			96.0f * scale, 30.0f * scale)
		: nullptr;
	if (glassNode) {
		const auto next = ToRectF(glassNode->rect);
		const auto rectChanged = !layer.glassHasRect
			|| std::abs(next.X - layer.glassRect.X) > 0.5f
			|| std::abs(next.Y - layer.glassRect.Y) > 0.5f
			|| std::abs(next.Width - layer.glassRect.Width) > 0.5f
			|| std::abs(next.Height - layer.glassRect.Height) > 0.5f;
		if (layer.glassKey != glassNode->key || rectChanged) {
			layer.glassRect = next;
			layer.glassHasRect = true;
			layer.glassKey = glassNode->key;
			layer.glassClearPending = false;
		}
		layer.glassAmount = std::min(1.0f, layer.glassAmount + elapsed / GlassFadeMs);
	} else {
		layer.glassKey = 0;
		layer.glassAmount = std::max(0.0f, layer.glassAmount - elapsed / GlassFadeMs);
	}
	const auto glassVisible = layer.glassAmount > 0.005f && layer.glassHasRect;
	auto glassRegion = RECT{};
	if (glassVisible) {
		glassRegion.left = std::clamp(int(std::lround(layer.glassRect.X)), 0, width);
		glassRegion.top = std::clamp(int(std::lround(layer.glassRect.Y)), 0, height);
		glassRegion.right = std::clamp(int(std::lround(layer.glassRect.GetRight())), 0, width);
		glassRegion.bottom = std::clamp(int(std::lround(layer.glassRect.GetBottom())), 0, height);
	}
	const auto glassHasArea = glassVisible
		&& glassRegion.right - glassRegion.left > 8
		&& glassRegion.bottom - glassRegion.top > 8;

	auto focusRects = std::vector<RectF>();
	if (options.animations && !focusKeys.empty()) {
		for (const auto key : focusKeys) {
			for (const auto &node : nodes) {
				if (node.observation.key == key) {
					const auto r = ToRectF(node.observation.rect);
					const auto area = r.Width * r.Height;
					if (area <= double(width) * height * 0.45
						&& r.Width >= 24.0f * scale && r.Height >= 14.0f * scale) {
						focusRects.push_back(r);
					}
					break;
				}
			}
		}
	}

	if (demo) {
		layer.trail.clear();
	} else if (foreground && options.animations) {
		auto prevOrigin = POINT();
		ClientToScreen(layer.owner, &prevOrigin);
		auto localPoint = POINT{ cursor.x - prevOrigin.x, cursor.y - prevOrigin.y };
		if (layer.trail.empty()
			|| layer.trail.back().position.x != localPoint.x
			|| layer.trail.back().position.y != localPoint.y) {
			layer.trail.push_back({ localPoint, now });
		}
		while (!layer.trail.empty() && now - layer.trail.front().time > TrailLifetime) {
			layer.trail.pop_front();
		}
	} else {
		layer.trail.clear();
	}

	auto pulsesActive = false;
	for (const auto &pulse : _pulses) {
		if (pulse.window == layer.owner && now - pulse.started < PulseDuration) {
			pulsesActive = true;
		}
	}
	const auto sweepActive = options.animations && layer.created && now - layer.created < SweepDuration;
	const auto introActive = options.animations && !layer.intros.empty();
	const auto hoverActive = hoverVisible;
	const auto focusActive = !focusRects.empty();
	const auto trailActive = options.animations && !layer.trail.empty();
	const auto glassActive = glassHasArea;
	const auto active = sweepActive || introActive || hoverActive || focusActive
		|| pulsesActive || trailActive || glassActive;
	const auto idleDue = !layer.rendered || now - layer.rendered >= 300;
	const auto force = !layer.shown || needsResize || moved || optionsChanged || idleDue;
	if (!active && !force) {
		return;
	}

	std::memset(layer.pixels, 0, size_t(width) * height * 4);
	auto clearGlassRegion = false;
	auto composeGlassNow = false;
	if (glassActive) {
		const auto sameRegion = layer.glassHasRegion
			&& layer.glassRegion.left == glassRegion.left
			&& layer.glassRegion.top == glassRegion.top
			&& layer.glassRegion.right == glassRegion.right
			&& layer.glassRegion.bottom == glassRegion.bottom;
		if (layer.glassSnapshotReady && sameRegion) {
			composeGlassNow = true;
		} else if (layer.glassClearPending
			&& layer.glassClearRegion.left == glassRegion.left
			&& layer.glassClearRegion.top == glassRegion.top
			&& layer.glassClearRegion.right == glassRegion.right
			&& layer.glassClearRegion.bottom == glassRegion.bottom) {
			CaptureGlass(layer, layer.owner, glassRegion, now, scale);
			layer.glassClearPending = false;
			composeGlassNow = true;
		} else {
			layer.glassClearPending = true;
			layer.glassClearRegion = glassRegion;
			clearGlassRegion = true;
		}
	}
	if (glassActive && composeGlassNow) {
		const auto rr = RadiusFor(layer.glassRect, scale);
		ComposeGlass(layer, layer.owner, glassRegion, rr, scale,
			Palettes[options.palette % Palettes.size()], now, layer.glassAmount);
	}

	{
		auto bitmap = Bitmap(width, height, width * 4,
			PixelFormat32bppPARGB, static_cast<BYTE *>(layer.pixels));
		auto graphics = Graphics(&bitmap);
		graphics.SetSmoothingMode(SmoothingModeAntiAlias);
		graphics.SetPixelOffsetMode(PixelOffsetModeHighQuality);
		graphics.SetCompositingQuality(CompositingQualityHighQuality);
		graphics.SetCompositingMode(CompositingModeSourceOver);
		const auto &pal = Palettes[options.palette % Palettes.size()];

		if (options.animations && layer.created && now - layer.created < SweepDuration) {
			const auto p = float(now - layer.created) / float(SweepDuration);
			const auto beamW = 230.0f * scale;
			const auto x = -beamW + p * (width + 2 * beamW);
			auto brush = LinearGradientBrush(
				RectF(x, 0, beamW, float(height)),
				Tint(pal.accent, 0), Tint(pal.accent, 0),
				LinearGradientModeHorizontal);
			auto blend = MakeBlend({ Tint(pal.accent, 0), Tint(pal.accent, 42), Tint(pal.accent, 0) });
			brush.SetInterpolationColors(blend.colors.data(), blend.positions.data(), blend.count);
			graphics.FillRectangle(&brush, RectF(x, 0, beamW, float(height)));
			auto core = Pen(Tint(pal.accent, 80 * (1.0f - std::abs(p * 2 - 1))), 1.3f * scale);
			graphics.DrawLine(&core, x + beamW * 0.5f, 0.0f, x + beamW * 0.5f, float(height));
		}

		if (options.animations) {
			for (const auto &intro : layer.intros) {
				if (now < intro.start) {
					continue;
				}
				const auto p = std::clamp(float(now - intro.start) / float(intro.duration), 0.0f, 1.0f);
				if (p >= 1.0f) {
					continue;
				}
				const auto ease = EaseOutCubic(p);
				const auto fade = p < 0.72f ? 1.0f : std::clamp((1.0f - p) / 0.28f, 0.0f, 1.0f);
				const auto rad = RadiusFor(intro.rect, scale);
				auto rr = intro.rect;
				const auto grow = 2.5f * scale * (1.0f - ease);
				rr.Inflate(grow, grow);
				const auto len = std::min(1.0f, ease * 1.03f);
				auto path = GraphicsPath();
				TraceArc(path, rr, rad, 0.0f, len);
				for (auto glow = 2; glow >= 1; --glow) {
					auto glowPen = Pen(Tint(pal.first, 22.0f * fade), (glow * 3.0f + 2.0f) * scale);
					glowPen.SetStartCap(LineCapRound);
					glowPen.SetEndCap(LineCapRound);
					graphics.DrawPath(&glowPen, &path);
				}
				auto brush = LinearGradientBrush(
					PointF(rr.X, rr.Y),
					PointF(rr.GetRight(), rr.GetBottom()),
					Tint(pal.first, 0), Tint(pal.second, 0));
				auto blend = MakeBlend({ Tint(pal.first, 225 * fade), Tint(pal.accent, 235 * fade),
					Tint(pal.second, 220 * fade), Tint(pal.accent, 225 * fade) });
				brush.SetInterpolationColors(blend.colors.data(), blend.positions.data(), blend.count);
					auto pen = Pen(&brush, 2.0f * scale);
				pen.SetStartCap(LineCapRound);
				pen.SetEndCap(LineCapRound);
				graphics.DrawPath(&pen, &path);
				const auto head = PointAt(MakeGeometry(rr, rad), len * MakeGeometry(rr, rad).perimeter);
				auto dot = SolidBrush(Tint(pal.accent, 210 * fade));
				const auto dotR = 2.3f * scale;
				graphics.FillEllipse(&dot, head.X - dotR, head.Y - dotR, dotR * 2, dotR * 2);
			}
		}

		if (options.animations && trailActive) {
			for (const auto &point : layer.trail) {
				const auto age = float(now - point.time) / float(TrailLifetime);
				const auto a = std::clamp(1.0f - age, 0.0f, 1.0f);
				const auto r = (2.0f + 3.2f * a) * scale;
				auto brush = SolidBrush(Tint(pal.accent, 62 * a));
				graphics.FillEllipse(&brush,
					float(point.position.x) - r, float(point.position.y) - r,
					r * 2, r * 2);
			}
		}

		if (glassActive) {
			const auto rr = layer.glassRect;
			if (rr.Width > 4 && rr.Height > 4) {
				const auto inset = 0.8f * scale;
				auto inner = rr;
				inner.Inflate(-inset, -inset);
				const auto rad = RadiusFor(rr, scale);
				auto rim = GraphicsPath();
				Rounded(rim, inner, std::max(0.0f, rad - inset));
				auto rimBrush = LinearGradientBrush(
					PointF(inner.X, inner.Y),
					PointF(inner.GetRight(), inner.GetBottom()),
					Tint(0xFFFFFF, 0), Tint(pal.second, 0));
				auto blend = MakeBlend({
					Tint(0xFFFFFF, 175 * layer.glassAmount),
					Tint(pal.accent, 120 * layer.glassAmount),
					Tint(pal.second, 165 * layer.glassAmount) });
				rimBrush.SetInterpolationColors(blend.colors.data(), blend.positions.data(), blend.count);
					auto rimPen = Pen(&rimBrush, 1.5f * scale);
				rimPen.SetLineJoin(LineJoinRound);
				graphics.DrawPath(&rimPen, &rim);
				auto topGlint = GraphicsPath();
				TraceArc(topGlint, inner, std::max(0.0f, rad - inset), 0.01f, 0.30f);
				auto glintPen = Pen(Tint(0xFFFFFF, 195 * layer.glassAmount), 1.3f * scale);
				glintPen.SetStartCap(LineCapRound);
				glintPen.SetEndCap(LineCapRound);
				graphics.DrawPath(&glintPen, &topGlint);
				auto bottomGlint = GraphicsPath();
				TraceArc(bottomGlint, inner, std::max(0.0f, rad - inset), 0.52f, 0.28f);
				auto bottomPen = Pen(Tint(pal.accent, 110 * layer.glassAmount), 1.2f * scale);
				bottomPen.SetStartCap(LineCapRound);
				bottomPen.SetEndCap(LineCapRound);
				graphics.DrawPath(&bottomPen, &bottomGlint);
			}
		}

		if (options.animations && focusActive) {
			const auto time = float(now % 1000000) * 0.001f;
			for (const auto &fr : focusRects) {
				const auto rad = RadiusFor(fr, scale);
				auto basePath = GraphicsPath();
				Rounded(basePath, fr, rad);
				auto basePen = Pen(Tint(pal.accent, 70), 1.3f * scale);
				basePen.SetLineJoin(LineJoinRound);
				graphics.DrawPath(&basePen, &basePath);
				for (auto arc = 0; arc != 2; ++arc) {
					const auto start = std::fmod(time * 0.16f + 0.5f * arc, 1.0f);
					auto glowPen = Pen(Tint(pal.accent, 38), 7.0f * scale);
					glowPen.SetStartCap(LineCapRound);
					glowPen.SetEndCap(LineCapRound);
					auto arcPath = GraphicsPath();
					TraceArc(arcPath, fr, rad, start, 0.19f);
					graphics.DrawPath(&glowPen, &arcPath);
					auto pen = Pen(Tint(pal.accent, 225), 2.0f * scale);
					pen.SetStartCap(LineCapRound);
					pen.SetEndCap(LineCapRound);
					graphics.DrawPath(&pen, &arcPath);
				}
				auto dot = SolidBrush(Tint(0xFFFFFF, 190));
				const auto dr = 2.3f * scale;
				graphics.FillEllipse(&dot, fr.X - dr, fr.Y - dr, dr * 2, dr * 2);
				graphics.FillEllipse(&dot, fr.GetRight() - dr, fr.GetBottom() - dr, dr * 2, dr * 2);
			}
		}

		if (options.animations) {
			for (const auto &pulse : _pulses) {
				if (pulse.window != layer.owner || now - pulse.started >= PulseDuration) {
					continue;
				}
				const auto p = std::clamp(float(now - pulse.started) / float(PulseDuration), 0.0f, 1.0f);
				const auto fade = 1.0f - p;
				const auto center = PointF(float(pulse.position.x), float(pulse.position.y));
				for (auto ring = 0; ring != 2; ++ring) {
					const auto rp = std::clamp(p * 1.12f - float(ring) * 0.14f, 0.0f, 1.0f);
					if (rp <= 0.0f || rp >= 1.0f) {
						continue;
					}
					const auto ease = EaseOutCubic(rp);
					const auto radius = (7.0f + 62.0f * ease) * scale * (ring == 0 ? 1.0f : 0.72f);
					const auto alpha = (1.0f - rp) * (ring == 0 ? 1.0f : 0.8f);
					auto glowPen = Pen(Tint(pal.first, 26 * alpha), (7.0f * (1.0f - rp) + 2.0f) * scale);
					graphics.DrawEllipse(&glowPen,
						center.X - radius, center.Y - radius, radius * 2, radius * 2);
					auto pen = Pen(Tint(ring == 0 ? pal.accent : pal.second, 215 * alpha),
						(1.4f + 1.4f * (1.0f - rp)) * scale);
					graphics.DrawEllipse(&pen,
						center.X - radius, center.Y - radius, radius * 2, radius * 2);
				}
				if (p < 0.36f) {
					const auto cp = p / 0.36f;
					const auto cr = (3.0f + 20.0f * cp) * scale;
					auto flash = SolidBrush(Tint(pal.accent, 130 * (1.0f - cp)));
					graphics.FillEllipse(&flash, center.X - cr, center.Y - cr, cr * 2, cr * 2);
				}
			}
		}

		if (hoverActive) {
			const auto rr = layer.hoverRect;
			if (rr.Width > 2 && rr.Height > 2) {
				const auto alphaScale = layer.hover;
				const auto rad = RadiusFor(rr, scale);
				auto path = GraphicsPath();
				Rounded(path, rr, rad);
				for (auto glow = 3; glow >= 1; --glow) {
					auto glowPen = Pen(Tint(pal.first, 8.5f * alphaScale), (glow * 4.2f + 1.0f) * scale);
					glowPen.SetLineJoin(LineJoinRound);
					graphics.DrawPath(&glowPen, &path);
				}
				const auto angle = float(now % 1000000) * 0.00042f;
				const auto center = PointF(rr.X + rr.Width * 0.5f, rr.Y + rr.Height * 0.5f);
				const auto reach = std::hypot(rr.Width, rr.Height) * 0.55f + 1.0f;
				const auto dx = std::cos(angle) * reach;
				const auto dy = std::sin(angle) * reach;
				auto brush = LinearGradientBrush(
					PointF(center.X - dx, center.Y - dy),
					PointF(center.X + dx, center.Y + dy),
					Tint(pal.first, 0), Tint(pal.second, 0));
				auto blend = MakeBlend({
					Tint(pal.first, 205 * alphaScale),
					Tint(pal.accent, 235 * alphaScale),
					Tint(pal.second, 210 * alphaScale),
					Tint(pal.first, 205 * alphaScale) });
				brush.SetInterpolationColors(blend.colors.data(), blend.positions.data(), blend.count);
					auto wash = LinearGradientBrush(
					PointF(rr.X, rr.Y),
					PointF(rr.GetRight(), rr.GetBottom()),
					Tint(pal.first, 15 * alphaScale), Tint(pal.second, 6 * alphaScale));
				graphics.FillPath(&wash, &path);
				auto pen = Pen(&brush, 2.1f * scale);
				pen.SetLineJoin(LineJoinRound);
				graphics.DrawPath(&pen, &path);
				const auto start = std::fmod(float(now % 1000000) * 0.00022f, 1.0f);
				auto comet = GraphicsPath();
				TraceArc(comet, rr, rad, start, 0.20f);
				auto cometGlow = Pen(Tint(pal.accent, 34 * alphaScale), 10.0f * scale);
				cometGlow.SetStartCap(LineCapRound);
				cometGlow.SetEndCap(LineCapRound);
				graphics.DrawPath(&cometGlow, &comet);
				auto cometPen = Pen(Tint(pal.accent, 235 * alphaScale), 2.5f * scale);
				cometPen.SetStartCap(LineCapRound);
				cometPen.SetEndCap(LineCapRound);
				graphics.DrawPath(&cometPen, &comet);
				auto corePen = Pen(Tint(0xFFFFFF, 190 * alphaScale), 1.0f * scale);
				corePen.SetStartCap(LineCapRound);
				corePen.SetEndCap(LineCapRound);
				graphics.DrawPath(&corePen, &comet);
				const auto twinkle = 0.55f + 0.45f * std::sin(float(now % 100000) * 0.008f);
				const auto sparkleColor = Tint(pal.accent, 215 * alphaScale * twinkle);
				const auto sr = 2.0f * scale;
				if (options.palette % Palettes.size() == 2) {
					DrawPaw(graphics, rr.GetRight() - rad * 0.65f, rr.Y + rad * 0.85f, 4.6f * scale, sparkleColor);
					DrawPaw(graphics, rr.X + rad * 0.65f, rr.GetBottom() - rad * 0.85f, 4.6f * scale, sparkleColor);
				} else {
					auto sparkle = SolidBrush(sparkleColor);
					graphics.FillEllipse(&sparkle,
						rr.GetRight() - rad * 0.55f - sr, rr.Y + rad * 0.55f - sr, sr * 2, sr * 2);
					graphics.FillEllipse(&sparkle,
						rr.X + rad * 0.55f - sr, rr.GetBottom() - rad * 0.55f - sr, sr * 2, sr * 2);
				}
			}
		}

		if (options.animations && !demo) {
			for (auto i = 0; i != 4; ++i) {
				const auto r = (24.0f - i * 5.0f) * scale;
				auto halo = SolidBrush(Tint(pal.accent, 5.0f + i * 3.0f));
				graphics.FillEllipse(&halo,
					float(cursor.x) - r, float(cursor.y) - r, r * 2, r * 2);
			}
		}

		if (options.hud) {
			const auto hudW = 286.0f * scale;
			const auto hudH = 86.0f * scale;
			const auto margin = 14.0f * scale;
			const auto hud = RectF(float(width) - hudW - margin, float(height) - hudH - margin,
				hudW, hudH);
			auto path = GraphicsPath();
			Rounded(path, hud, 14.0f * scale);
			auto fill = SolidBrush(Color(228, 16, 18, 28));
			auto outlinePen = Pen(Tint(pal.first, 100), 1.0f * scale);
			graphics.FillPath(&fill, &path);
			graphics.DrawPath(&outlinePen, &path);
			auto titleFont = Font(L"Segoe UI", 11.5f * scale, FontStyleBold, UnitPixel);
			auto captionFont = Font(L"Segoe UI", 9.0f * scale, FontStyleRegular, UnitPixel);
			auto strong = SolidBrush(Color(245, 238, 240, 252));
			auto muted = SolidBrush(Color(220, 150, 160, 184));
			auto dot = SolidBrush(Tint(pal.second, 235));
			graphics.FillEllipse(&dot, hud.X + 14 * scale, hud.Y + 13 * scale, 6 * scale, 6 * scale);
			graphics.DrawString(L"AURORA LAB", -1, &titleFont,
				PointF(hud.X + 28 * scale, hud.Y + 8 * scale), &strong);
			auto paletteName = std::wstring(L"palette  ") + pal.name;
			graphics.DrawString(paletteName.c_str(), -1, &captionFont,
				PointF(hud.X + 158 * scale, hud.Y + 12 * scale), &muted);
			auto line1 = std::wstring(L"F8 effects ") + (options.enabled ? L"ON" : L"OFF")
				+ L"    F7 glass " + (options.glass ? L"ON" : L"OFF");
			auto line2 = std::wstring(L"F6 anims ") + (options.animations ? L"ON" : L"OFF")
				+ L"    F9 next palette";
			auto line3 = std::wstring(L"F10 HUD ") + (options.hud ? L"ON" : L"OFF")
				+ L"    hover anything for liquid glass";
			graphics.DrawString(line1.c_str(), -1, &captionFont,
				PointF(hud.X + 14 * scale, hud.Y + 33 * scale), &strong);
			graphics.DrawString(line2.c_str(), -1, &captionFont,
				PointF(hud.X + 14 * scale, hud.Y + 49 * scale), &muted);
			graphics.DrawString(line3.c_str(), -1, &captionFont,
				PointF(hud.X + 14 * scale, hud.Y + 65 * scale), &muted);
		}
	}

	layer.intros.erase(std::remove_if(layer.intros.begin(), layer.intros.end(),
		[now](const Intro &intro) {
			return now >= intro.start + intro.duration;
		}), layer.intros.end());

	if (clearGlassRegion) {
		const auto stride = size_t(width) * 4;
		auto base = static_cast<BYTE *>(layer.pixels);
		for (auto y = glassRegion.top; y < glassRegion.bottom; ++y) {
			std::memset(base + size_t(y) * stride + size_t(glassRegion.left) * 4,
				0, size_t(glassRegion.right - glassRegion.left) * 4);
		}
	}
	auto size = SIZE{ width, height };
	auto source = POINT();
	auto blend = BLENDFUNCTION{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
	const auto ulw = UpdateLayeredWindow(layer.window, nullptr, &origin, &size,
		layer.dc, &source, 0, &blend, ULW_ALPHA);
	if (ulw) {
		SetWindowPos(layer.window, HWND_TOP, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
		layer.shown = true;
		++_frames;
	}
	layer.rendered = now;
	layer.lastOrigin = origin;
	layer.appliedOptions = options;
}

} // namespace

void Observe(const Observation &observation) {
	Instance().Start();
	Instance().Observe(observation);
}

void Forget(uintptr_t key) {
	Instance().Forget(key);
}

void SetFocus(uintptr_t key, bool focused) {
	Instance().SetFocus(key, focused);
}

void Start() {
	Instance().Start();
}

void Stop() {
	Instance().Stop();
}

void Shutdown() {
	Instance().ShutdownLayer();
}

void Configure(const ShowcaseOptions &options) {
	Instance().Configure(options);
}

void Statistics(ShowcaseStats &stats) {
	Instance().Statistics(stats);
}

void SetDemoPointer(HWND window, int x, int y, bool click) {
	Instance().Demo(window, x, y, click);
}

void ReplayIntro() {
	Instance().ReplayIntro();
}

void NativeAction(int action) {
	Instance().NativeAction(action);
}

uint32_t CopyFrame(HWND window, void *data, uint32_t capacity, int &width, int &height) {
	return Instance().CopyFrame(window, data, capacity, width, height);
}

bool DumpFrame(HWND window, const wchar_t *path) {
	return Instance().DumpFrame(window, path);
}

bool DumpNodes(const wchar_t *path) {
	return Instance().DumpNodes(path);
}

} // namespace Aurora
