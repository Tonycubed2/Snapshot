// Snapshot 19: the picture of the screen and the picture test (see Pictures.h).
//
// ENB's interface: ENBSeries SDK 1.0 (ENBGetParameter / ENBSetParameter / ENBSetCallbackFunction, found by its exports in
// the ENB d3d11.dll). Parameters can only be set inside ENB's own callback; ENBSetCallbackFunction adds to a list of up to
// 1023 callbacks and never replaces another plugin's (both checked in ENB 0.505's d3d11.dll).

#include "Pictures.h"
#include "PictureMath.h"

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <psapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <condition_variable>
#include <deque>
#include <fstream>
#include <map>

using Microsoft::WRL::ComPtr;
using namespace PictureMath;

namespace
{
	bool g_picture = true;
	bool g_test = false;

	// ---------------------------------------------------------------- ENB
	struct EnbParameter  // ENBSeries SDK
	{
		unsigned char data[16]{};
		unsigned long size = 0;
		long          type = 0;  // 4 = BOOL
	};
	static_assert(sizeof(EnbParameter) == 24);
	using EnbGetVersion = long (*)();
	using EnbCallback = void(WINAPI*)(long);
	using EnbSetCallback = void (*)(EnbCallback);
	using EnbParam = BOOL (*)(const char*, const char*, const char*, EnbParameter*);
	enum : long
	{
		kEndFrame = 1,
		kBeginFrame = 2,
		kPreSave = 3
	};

	EnbGetVersion g_enbSdk = nullptr;
	EnbGetVersion g_enbVersion = nullptr;
	EnbParam      g_enbGet = nullptr;
	EnbParam      g_enbSet = nullptr;
	bool          g_enbReady = false;

	struct Switch
	{
		const char* category;
		const char* key;
		const char* what;
		bool        known = false;    // ENB has it and it is a yes/no value
		bool        wasOn = false;
		bool        wantOff = false;
		bool        touched = false;  // changed by us and not yet put back
		bool        failed = false;   // ENB did not take the change
		EnbParameter original;
	};

	std::mutex  g_enbLock;
	Switch      g_switches[] = {
        { "EFFECT", "EnableWetSurfaces", "wet surfaces" },
        { "EFFECT", "EnableRainWetSurfaces", "rain on surfaces" },
        { "EFFECT", "EnableReflection", "reflections" },
        { "EFFECT", "EnableDynamicCubemap", "surroundings mirrored in surfaces" },
        { "EFFECT", "EnableDetailedShadow", "detailed shadows" },
        { "EFFECT", "EnableDistantShadow", "distant shadows" },
        { "EFFECT", "EnableCloudShadows", "cloud shadows" },
        { "EFFECT", "EnableNormalMappingShadows", "shadows of surface detail" },
        { "EFFECT", "EnableSkylighting", "sky lighting" },
        { "EFFECT", "EnableDirectionalSkyLighting", "directional sky lighting" },
        { "EFFECT", "EnableAmbientOcclusion", "ambient occlusion" },
        { "EFFECT", "EnableImageBasedLighting", "image based lighting" },
        { "EFFECT", "EnableWater", "water" },
        { "EFFECT", "EnableSubSurfaceScattering", "light through skin and leaves" },
        { "EFFECT", "EnableComplexGrass", "complex grass" },
        { "EFFECT", "EnableComplexParticleLights", "particle lights" },
        { "EFFECT", "EnableVolumetricRays", "volumetric rays" },
        { "GLOBAL", "UseEffect", "all of ENB" }  // last, so everything else is done should ENB stop answering
	};
	constexpr const char* kFile = "enbseries.ini";
	bool                       g_enbRead = false;     // originals are to be read (inside the callback)
	bool                       g_enbReadDone = false;
	std::uint64_t              g_applied = 0;         // frames begun since the last change was accepted
	std::atomic<std::uint64_t> g_enbFrames{ 0 };

	bool BoolOf(const EnbParameter& a_p)
	{
		BOOL v = 0;
		std::memcpy(&v, a_p.data, 4);
		return v != 0;
	}

	bool PutBack(Switch& a_s)  // lock held, inside ENB's callback
	{
		EnbParameter p = a_s.original, now;
		g_enbSet(kFile, a_s.category, a_s.key, &p);
		if (!g_enbGet(kFile, a_s.category, a_s.key, &now) || BoolOf(now) != a_s.wasOn) return false;
		a_s.touched = false;
		return true;
	}

	void WINAPI OnEnb(long a_type)
	{
		if (a_type == kPreSave) {
			// someone saves in ENB's window during the test: the file must get the real values
			const std::scoped_lock l(g_enbLock);
			for (auto& s : g_switches) {
				s.wantOff = false;
				if (s.touched) PutBack(s);
			}
			return;
		}
		if (a_type != kEndFrame) return;
		const std::scoped_lock l(g_enbLock);
		++g_enbFrames;
		if (g_enbRead) {
			for (auto& s : g_switches) {
				if (s.touched) continue;  // its original is already known
				EnbParameter p;
				s.known = g_enbGet(kFile, s.category, s.key, &p) && p.type == 4;
				s.wasOn = s.known && BoolOf(p);
				s.original = p;
				s.failed = false;
			}
			g_enbRead = false;
			g_enbReadDone = true;
		}
		bool changed = false;
		for (auto& s : g_switches) {
			if (!s.known) continue;
			if (s.wantOff) {
				EnbParameter now;
				if (g_enbGet(kFile, s.category, s.key, &now) && !BoolOf(now)) continue;
				EnbParameter p = s.original;
				const BOOL   off = FALSE;
				std::memcpy(p.data, &off, 4);
				s.touched = true;
				s.failed = !g_enbSet(kFile, s.category, s.key, &p);
				changed = true;
			} else if (s.touched) {
				PutBack(s);
				changed = true;
			}
		}
		g_applied = changed ? 0 : g_applied + 1;
	}

	void FindEnb()
	{
		if (g_enbReady) return;
		std::vector<HMODULE> mods(4096);
		DWORD                need = 0;
		if (!::K32EnumProcessModules(::GetCurrentProcess(), mods.data(), static_cast<DWORD>(mods.size() * sizeof(HMODULE)), &need)) return;
		mods.resize((std::min)(mods.size(), static_cast<std::size_t>(need / sizeof(HMODULE))));
		for (const auto m : mods) {
			const auto sdk = reinterpret_cast<EnbGetVersion>(::GetProcAddress(m, "ENBGetSDKVersion"));
			if (!sdk) continue;
			g_enbSdk = sdk;
			g_enbVersion = reinterpret_cast<EnbGetVersion>(::GetProcAddress(m, "ENBGetVersion"));
			g_enbGet = reinterpret_cast<EnbParam>(::GetProcAddress(m, "ENBGetParameter"));
			g_enbSet = reinterpret_cast<EnbParam>(::GetProcAddress(m, "ENBSetParameter"));
			const auto cb = reinterpret_cast<EnbSetCallback>(::GetProcAddress(m, "ENBSetCallbackFunction"));
			if (!g_enbGet || !g_enbSet || !cb || sdk() / 1000 != 1) {
				logger::warn("ENB found, but its interface (SDK {}) is not one this version knows: no ENB pictures", sdk());
				return;
			}
			cb(OnEnb);
			g_enbReady = true;
			logger::info("ENB {} found (SDK {}): ready for the picture test", g_enbVersion ? g_enbVersion() : 0, sdk());
			return;
		}
		logger::info("no ENB found: the picture test runs without the ENB part");
	}

	// ---------------------------------------------------------------- the screen (from Super Screen Capture)
	HWND GameWindow()
	{
		if (auto* main = RE::Main::GetSingleton()) {
			const auto wnd = reinterpret_cast<HWND>(main->wnd);
			if (wnd && ::IsWindow(wnd) && ::IsWindowVisible(wnd)) return wnd;
		}
		return nullptr;
	}

	std::string Hr(HRESULT a_hr) { return std::format("0x{:08X}", static_cast<std::uint32_t>(a_hr)); }

	class Camera
	{
	public:
		bool Open(std::string& a_error)
		{
			_dup.Reset();
			_wnd = GameWindow();
			if (!_wnd) {
				a_error = "the game's window was not found";
				return false;
			}
			const HMONITOR        monitor = ::MonitorFromWindow(_wnd, MONITOR_DEFAULTTONEAREST);
			ComPtr<IDXGIFactory1> factory;
			HRESULT               hr = ::CreateDXGIFactory1(IID_PPV_ARGS(&factory));
			if (FAILED(hr)) {
				a_error = "CreateDXGIFactory1 " + Hr(hr);
				return false;
			}
			ComPtr<IDXGIAdapter1> adapter;
			ComPtr<IDXGIOutput>   output;
			for (UINT a = 0; !output && factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++a) {
				ComPtr<IDXGIOutput> o;
				for (UINT i = 0; adapter && adapter->EnumOutputs(i, o.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++i) {
					DXGI_OUTPUT_DESC d{};
					if (o && SUCCEEDED(o->GetDesc(&d)) && d.Monitor == monitor) {
						output = o;
						_desc = d;
						break;
					}
				}
				if (output) break;
			}
			if (!output) {
				a_error = "the game's monitor was not found";
				return false;
			}
			hr = ::D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, _device.ReleaseAndGetAddressOf(), nullptr, _context.ReleaseAndGetAddressOf());
			if (FAILED(hr)) {
				a_error = "D3D11CreateDevice " + Hr(hr);
				return false;
			}
			ComPtr<IDXGIOutput1> output1;
			if (FAILED(output.As(&output1))) {
				a_error = "IDXGIOutput1 is not available";
				return false;
			}
			hr = output1->DuplicateOutput(_device.Get(), _dup.ReleaseAndGetAddressOf());
			if (FAILED(hr)) {
				a_error = "Windows does not give a picture of this screen (" + Hr(hr) + "); it needs borderless or windowed mode";
				return false;
			}
			_staging.Reset();
			return true;
		}

		// A picture shown on the monitor after this call.
		bool Shoot(Picture& a_out, std::string& a_error)
		{
			if (!_dup && !Open(a_error)) return false;
			LARGE_INTEGER asked{};
			::QueryPerformanceCounter(&asked);
			const auto start = std::chrono::steady_clock::now();
			bool       have = false;
			int        reopened = 0;
			while (std::chrono::steady_clock::now() - start < 2s) {
				DXGI_OUTDUPL_FRAME_INFO info{};
				ComPtr<IDXGIResource>   res;
				const HRESULT           hr = _dup->AcquireNextFrame(100, &info, &res);
				if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
					if (have) break;  // nothing newer is coming
					continue;
				}
				if (hr == DXGI_ERROR_ACCESS_LOST && reopened++ < 2) {
					if (!Open(a_error)) return false;
					continue;
				}
				if (FAILED(hr)) {
					a_error = "AcquireNextFrame " + Hr(hr);
					_dup.Reset();
					return false;
				}
				ComPtr<ID3D11Texture2D> tex;
				Picture                 p;
				const bool              ok = res && SUCCEEDED(res.As(&tex)) && tex && Copy(tex.Get(), p, a_error);
				_dup->ReleaseFrame();
				if (!ok) {
					if (a_error.empty()) a_error = "the screen's picture could not be read";
					return false;
				}
				const bool black = Brightness(p, { 0, 0, p.width, p.height }) < 1.0f;
				a_out = std::move(p);
				have = true;
				if (info.LastPresentTime.QuadPart > asked.QuadPart && !black) break;
			}
			if (!have) a_error = "Windows gave no picture within 2 seconds";
			return have;
		}

	private:
		bool Copy(ID3D11Texture2D* a_tex, Picture& a_out, std::string& a_error)
		{
			D3D11_TEXTURE2D_DESC d{};
			a_tex->GetDesc(&d);
			if (d.Format != DXGI_FORMAT_B8G8R8A8_UNORM && d.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
				a_error = std::format("the screen uses a format this cannot read ({}, HDR?)", static_cast<int>(d.Format));
				return false;
			}
			if (!_staging || _w != d.Width || _h != d.Height || _f != d.Format) {
				D3D11_TEXTURE2D_DESC s = d;
				s.Usage = D3D11_USAGE_STAGING;
				s.BindFlags = 0;
				s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				s.MiscFlags = 0;
				s.MipLevels = 1;
				s.ArraySize = 1;
				s.SampleDesc = { 1, 0 };
				const HRESULT hr = _device->CreateTexture2D(&s, nullptr, _staging.ReleaseAndGetAddressOf());
				if (FAILED(hr)) {
					a_error = "CreateTexture2D " + Hr(hr);
					return false;
				}
				_w = d.Width;
				_h = d.Height;
				_f = d.Format;
			}
			_context->CopyResource(_staging.Get(), a_tex);
			D3D11_MAPPED_SUBRESOURCE m{};
			const HRESULT            hr = _context->Map(_staging.Get(), 0, D3D11_MAP_READ, 0, &m);
			if (FAILED(hr)) {
				a_error = "Map " + Hr(hr);
				return false;
			}
			RECT  client{};
			POINT origin{};
			::GetClientRect(_wnd, &client);
			::ClientToScreen(_wnd, &origin);
			const auto& mon = _desc.DesktopCoordinates;
			const LONG  w = static_cast<LONG>(d.Width), h = static_cast<LONG>(d.Height);
			LONG        x0 = std::clamp<LONG>(origin.x - mon.left, 0, w), y0 = std::clamp<LONG>(origin.y - mon.top, 0, h);
			LONG        x1 = std::clamp<LONG>(origin.x + client.right - mon.left, 0, w), y1 = std::clamp<LONG>(origin.y + client.bottom - mon.top, 0, h);
			const bool  turned = _desc.Rotation != DXGI_MODE_ROTATION_IDENTITY && _desc.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED;
			if (turned || x1 <= x0 || y1 <= y0) {
				x0 = 0;
				y0 = 0;
				x1 = w;
				y1 = h;
			}
			a_out.width = static_cast<std::uint32_t>(x1 - x0);
			a_out.height = static_cast<std::uint32_t>(y1 - y0);
			const std::size_t row = static_cast<std::size_t>(a_out.width) * 4;
			a_out.bgra.resize(row * a_out.height);
			for (std::uint32_t y = 0; y < a_out.height; ++y) {
				std::memcpy(a_out.bgra.data() + y * row, static_cast<const std::uint8_t*>(m.pData) + static_cast<std::size_t>(y0 + static_cast<LONG>(y)) * m.RowPitch + static_cast<std::size_t>(x0) * 4, row);
			}
			_context->Unmap(_staging.Get(), 0);
			for (std::size_t i = 3; i < a_out.bgra.size(); i += 4) a_out.bgra[i] = 0xFF;
			return true;
		}

		HWND                           _wnd = nullptr;
		DXGI_OUTPUT_DESC               _desc{};
		ComPtr<ID3D11Device>           _device;
		ComPtr<ID3D11DeviceContext>    _context;
		ComPtr<IDXGIOutputDuplication> _dup;
		ComPtr<ID3D11Texture2D>        _staging;
		UINT                           _w = 0, _h = 0;
		DXGI_FORMAT                    _f = DXGI_FORMAT_UNKNOWN;
	};

	bool SavePng(const std::filesystem::path& a_path, const Picture& a_p)
	{
		ComPtr<IWICImagingFactory>    factory;
		ComPtr<IWICStream>            stream;
		ComPtr<IWICBitmapEncoder>     encoder;
		ComPtr<IWICBitmapFrameEncode> frame;
		HRESULT                       hr = ::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
		if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
		if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(a_path.c_str(), GENERIC_WRITE);
		if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
		if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
		if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
		if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
		if (SUCCEEDED(hr)) hr = frame->SetSize(a_p.width, a_p.height);
		WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
		if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
		if (SUCCEEDED(hr) && format != GUID_WICPixelFormat32bppBGRA) hr = E_FAIL;
		if (SUCCEEDED(hr)) hr = frame->WritePixels(a_p.height, a_p.width * 4, static_cast<UINT>(a_p.bgra.size()), const_cast<BYTE*>(a_p.bgra.data()));
		if (SUCCEEDED(hr)) hr = frame->Commit();
		if (SUCCEEDED(hr)) hr = encoder->Commit();
		if (FAILED(hr)) logger::error("picture {} not saved: {}", a_path.string(), Hr(hr));
		return SUCCEEDED(hr);
	}

	// Writes the PNG files on a second thread, so the game is not kept frozen for it.
	class Writer
	{
	public:
		Writer() :
			_t([this] { Run(); })
		{}
		~Writer()
		{
			{
				const std::scoped_lock l(_m);
				_end = true;
			}
			_cv.notify_all();
			_t.join();
		}
		void Add(std::filesystem::path a_path, Picture a_p)
		{
			std::unique_lock l(_m);
			_cv.wait(l, [&] { return _q.size() < 6; });  // keeps the memory use down
			_q.emplace_back(std::move(a_path), std::move(a_p));
			_cv.notify_all();
		}

	private:
		void Run()
		{
			const bool com = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED));
			for (;;) {
				std::pair<std::filesystem::path, Picture> job;
				{
					std::unique_lock l(_m);
					_cv.wait(l, [&] { return _end || !_q.empty(); });
					if (_q.empty()) break;
					job = std::move(_q.front());
					_q.pop_front();
				}
				_cv.notify_all();
				try {
					SavePng(job.first, job.second);
				} catch (const std::exception& e) {
					logger::error("picture not saved: {}", e.what());
				}
			}
			if (com) ::CoUninitialize();
		}
		std::mutex                                            _m;
		std::condition_variable                               _cv;
		std::deque<std::pair<std::filesystem::path, Picture>> _q;
		bool                                                  _end = false;
		std::thread                                           _t;
	};

	// ---------------------------------------------------------------- waiting for the game
	// Runs something on the game's main thread and waits for it.
	bool OnMain(std::function<void()> a_fn, std::chrono::milliseconds a_max = 5s)
	{
		struct State
		{
			std::mutex              m;
			std::condition_variable cv;
			bool                    done = false;
		};
		auto        st = std::make_shared<State>();
		const auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) return false;
		tasks->AddTask([st, fn = std::move(a_fn)]() {
			fn();
			const std::scoped_lock l(st->m);
			st->done = true;
			st->cv.notify_all();
		});
		std::unique_lock l(st->m);
		return st->cv.wait_for(l, a_max, [&] { return st->done; });
	}

	// The upscaler and ENB blend several frames together: a change is only complete after a while.
	constexpr int  kFrames = 40;
	constexpr auto kSettle = 900ms;

	void WaitFrames(int a_frames, std::chrono::milliseconds a_least)
	{
		const auto start = std::chrono::steady_clock::now();
		for (int i = 0; i < a_frames && std::chrono::steady_clock::now() - start < 6s; ++i) {
			if (!OnMain([] {}, 1s)) break;
		}
		std::this_thread::sleep_until(start + a_least);
	}

	bool WaitEnb()  // until ENB has taken the change and drawn kFrames frames with it
	{
		const auto start = std::chrono::steady_clock::now();
		{
			const std::scoped_lock l(g_enbLock);
			g_applied = 0;
		}
		bool ok = false;
		while (!ok && std::chrono::steady_clock::now() - start < 8s) {
			std::this_thread::sleep_for(20ms);
			const std::scoped_lock l(g_enbLock);
			ok = g_applied >= kFrames;
		}
		std::this_thread::sleep_until(start + kSettle);
		return ok;
	}

	void WantOff(int a_index)  // -1: everything as it was
	{
		const std::scoped_lock l(g_enbLock);
		for (int i = 0; i < static_cast<int>(std::size(g_switches)); ++i) g_switches[i].wantOff = i == a_index && g_switches[i].known && g_switches[i].wasOn;
	}

	// ---------------------------------------------------------------- the test
	struct Shot
	{
		std::string        file;
		std::string        what;
		bool               compared = false;
		std::string        note;
		std::vector<float> spots;      // difference to the normal picture at each spot of the view
		float              lower = 0;  // the same for the whole lower half
	};

	std::string FileSafe(std::string a)
	{
		for (auto& c : a) {
			if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != ' ') c = '_';
		}
		return a;
	}

	struct FlagJob  // the meshes whose "casts a shadow" flag is switched on for one picture
	{
		std::vector<std::pair<RE::NiPointer<RE::BSGeometry>, std::string>> meshes;
		std::vector<RE::NiPointer<RE::BSShaderProperty>>                   changed;
	};

	void SetShadow(FlagJob& a_job, bool a_on)  // main thread
	{
		using F = RE::BSShaderProperty::EShaderPropertyFlag;
		using F8 = RE::BSShaderProperty::EShaderPropertyFlag8;
		if (a_on) {
			for (auto& [g, name] : a_job.meshes) {
				auto* p = g ? g->GetGeometryRuntimeData().shaderProperty.get() : nullptr;
				if (!p || p->flags.any(F::kCastShadows)) continue;
				p->SetFlags(F8::kCastShadows, true);
				a_job.changed.emplace_back(p);
			}
		} else {
			for (auto& p : a_job.changed) p->SetFlags(F8::kCastShadows, false);
			a_job.changed.clear();
		}
	}

	std::string Percent(float a) { return std::format("{:.0f}%", a * 100); }

	void Report(std::ostream& f, const std::vector<Shot>& a_shots, const Ground::View& a_view, const std::vector<std::string>& a_notes, double a_seconds)
	{
		const std::string line(80, '=');
		f << "\n" << line << "\nPICTURES (what the screen showed, and what each picture switched off)\n" << line << "\n";
		for (const auto& n : a_notes) f << "  " << n << "\n";
		const auto repeat = std::ranges::find_if(a_shots, [](const Shot& s) { return s.file.starts_with("90 "); });
		if (repeat == a_shots.end() || !repeat->compared) {
			f << "  pictures saved in this folder:\n";
			for (const auto& s : a_shots) f << "    " << s.file << "   " << s.what << (s.note.empty() ? "" : "  (" + s.note + ")") << "\n";
			return;
		}
		f << std::format("  the picture test took {:.0f} seconds; the game stood still for it\n", a_seconds);
		f << "  Every number is how much the picture differs from the normal one: 0 = the same, 255 = black against white.\n";
		f << std::format("  The normal view taken a second time differs by {:.1f} in the lower half. Only numbers clearly above that mean something.\n", repeat->lower);
		if (repeat->lower > 6) f << "  THAT IS A LOT: something on the screen kept moving, so be careful with the numbers below.\n";
		// what counts as moving on its own, per spot
		auto noise = [&](std::size_t i) { return i < repeat->spots.size() && repeat->spots[i] >= 0 ? repeat->spots[i] : 0.0f; };
		std::vector<const Shot*> order;
		for (const auto& s : a_shots) {
			if (s.compared && &s != &*repeat) order.push_back(&s);
		}
		std::ranges::stable_sort(order, [](const Shot* a, const Shot* b) { return a->lower > b->lower; });
		f << "\n  THE LOWER HALF OF THE SCREEN, BIGGEST CHANGE FIRST\n";
		for (const auto* s : order) f << std::format("    {:>6.1f}  {}   [{}]{}\n", s->lower, s->what, s->file, s->note.empty() ? "" : "  (" + s->note + ")");
		for (const auto& s : a_shots) {
			if (!s.compared && !s.file.starts_with("00 ")) f << std::format("       -    {}   ({})\n", s.what, s.note.empty() ? "no picture" : s.note);
		}
		// per mesh: the average over the spots where it is what you see
		std::map<std::string, std::vector<std::size_t>> by;
		std::map<std::string, int>                      casts;
		for (std::size_t i = 0; i < a_view.spots.size(); ++i) {
			if (a_view.spots[i].y < 0.5f) continue;
			by[a_view.spots[i].what].push_back(i);
			casts[a_view.spots[i].what] = a_view.spots[i].casts;
		}
		std::vector<std::pair<std::string, std::vector<std::size_t>>> meshes(by.begin(), by.end());
		std::ranges::stable_sort(meshes, [](const auto& a, const auto& b) { return a.second.size() > b.second.size(); });
		f << "\n  PER MESH YOU SEE THERE (which picture changed it most; the four biggest)\n";
		for (const auto& [name, at] : meshes) {
			const int k = casts[name];
			float     own = 0;
			for (auto i : at) own += noise(i);
			own /= static_cast<float>(at.size());
			f << std::format("    {}  ({} spots{}; changes by {:.1f} on its own)\n", name, at.size(), k == 0 ? ", casts no shadow" : k == 1 ? ", casts a shadow" : "", own);
			std::vector<std::pair<float, const Shot*>> d;
			for (const auto* s : order) {
				float sum = 0;
				int   n = 0;
				for (auto i : at) {
					if (i < s->spots.size() && s->spots[i] >= 0) {
						sum += s->spots[i];
						++n;
					}
				}
				if (n) d.emplace_back(sum / static_cast<float>(n), s);
			}
			std::ranges::stable_sort(d, [](const auto& a, const auto& b) { return a.first > b.first; });
			int shown = 0;
			for (const auto& [v, s] : d) {
				if (shown >= 4 || v < own * 2 + 1.5f) break;
				f << std::format("      {:>6.1f}  {}\n", v, s->what);
				++shown;
			}
			if (!shown) f << "      no picture changed it more than it changes on its own\n";
		}
		f << "\n  EVERY SPOT IN THE LOWER HALF (across, down: what you see there)\n";
		for (std::size_t i = 0; i < a_view.spots.size(); ++i) {
			const auto& p = a_view.spots[i];
			if (p.y < 0.5f) continue;
			std::string t;
			std::vector<std::pair<float, const Shot*>> d;
			for (const auto* s : order) {
				if (i < s->spots.size()) d.emplace_back(s->spots[i], s);
			}
			std::ranges::stable_sort(d, [](const auto& a, const auto& b) { return a.first > b.first; });
			for (std::size_t j = 0; j < d.size() && j < 3; ++j) t += std::format("{}{:.1f} {}", j ? ", " : "", d[j].first, d[j].second->what);
			f << std::format("    {:>4} {:>4}: {}   (on its own {:.1f}; {})\n", Percent(p.x), Percent(p.y), p.what, noise(i), t);
		}
		f << "\n  This only says which switch changes the picture there. Look at the pictures to see which one makes the ground look right.\n";
	}
}

namespace Pictures
{
	void LoadSettings(const std::string& a_ini)
	{
		g_picture = ::GetPrivateProfileIntA("Pictures", "bPicture", 1, a_ini.c_str()) != 0;
		g_test = ::GetPrivateProfileIntA("Pictures", "bPictureTest", 0, a_ini.c_str()) != 0;
		logger::info("Pictures: with every snapshot {}, picture test {}", g_picture, g_test);
	}

	bool Picture() { return g_picture; }
	bool Test() { return g_test; }
	void SetPicture(bool a_on) { g_picture = a_on; }
	void SetTest(bool a_on)
	{
		g_test = a_on;
		if (a_on) FindEnb();
	}

	void OnPostLoad()
	{
		if (g_test) FindEnb();
	}

	void Freeze(bool a_on)
	{
		static bool s_was = false, s_on = false;
		auto*       main = RE::Main::GetSingleton();
		if (!main || a_on == s_on) return;
		auto& frozen = main->GetRuntimeData().freezeTime;
		if (a_on) {
			s_was = frozen;
			frozen = true;
		} else {
			frozen = s_was;
		}
		s_on = a_on;
	}

	void Take(const std::filesystem::path& a_dir, const std::filesystem::path& a_report, Ground::View a_view, bool a_menuOpen)
	{
		const auto               start = std::chrono::steady_clock::now();
		std::vector<Shot>        shots;
		std::vector<std::string> notes;
		const auto               job = std::make_shared<FlagJob>();
		job->meshes = std::move(a_view.noShadow);
		std::vector<std::string> flagNames;
		for (const auto& m : job->meshes) flagNames.push_back(m.second);

		// whatever happens below, everything goes back and the game runs on
		struct Restore
		{
			std::shared_ptr<FlagJob> job;
			~Restore()
			{
				WantOff(-1);
				if (const auto* tasks = SKSE::GetTaskInterface()) {
					tasks->AddTask([job = job]() {
						SetShadow(*job, false);
						job->meshes.clear();  // game objects are let go on the main thread
						Freeze(false);
					});
				}
			}
		};

		{
			Writer                          writer;
			Camera                          camera;
			PictureMath::Picture            normal;
			std::string                     error;
			std::vector<PictureMath::Box>   boxes;
			PictureMath::Box                lower;
			const Restore                   restore{ job };  // last, so it runs first: the game does not wait for the files

			auto shoot = [&](std::string a_file, std::string a_what, std::string a_note = "") {
				Shot                 s;
				PictureMath::Picture p;
				s.file = a_file + ".png";
				s.what = std::move(a_what);
				s.note = std::move(a_note);
				std::string e;
				if (!camera.Shoot(p, e)) {
					s.note += (s.note.empty() ? "" : "; ") + e;
					logger::warn("picture {}: {}", s.file, e);
					shots.push_back(std::move(s));
					return false;
				}
				if (normal.Ok()) {
					s.lower = Difference(normal, p, lower);
					s.compared = s.lower >= 0;
					for (const auto& b : boxes) s.spots.push_back(Difference(normal, p, b));
				} else {
					normal = p;
					lower = { 0, p.height / 2, p.width, p.height };
					for (const auto& v : a_view.spots) boxes.push_back(Around(p, v.x, v.y, 0.03f));
				}
				writer.Add(a_dir / s.file, std::move(p));
				shots.push_back(std::move(s));
				return true;
			};

			try {
				WaitFrames(10, 400ms);
				const bool first = shoot("00 normal", "the normal view");
				if (!first) {
					notes.push_back("no picture could be taken: " + shots.front().note);
				} else if (a_menuOpen && g_test) {
					notes.push_back("the picture test did not run because a menu was open: take the snapshot with the key instead (hold it down in the game)");
				} else if (g_test) {
					if (!g_enbReady) {
						notes.push_back("ENB was not found, so there are no pictures with ENB effects switched off");
					} else {
						{
							const std::scoped_lock l(g_enbLock);
							g_enbRead = true;
							g_enbReadDone = false;
						}
						bool read = false;
						for (int i = 0; i < 150 && !read; ++i) {
							std::this_thread::sleep_for(20ms);
							const std::scoped_lock l(g_enbLock);
							read = g_enbReadDone;
						}
						if (!read) {
							const std::scoped_lock l(g_enbLock);
							g_enbRead = false;
							notes.push_back("ENB did not answer, so there are no pictures with ENB effects switched off");
						} else {
							notes.push_back(std::format("ENB {}; nothing was written to its files", g_enbVersion ? g_enbVersion() : 0));
							std::string was;
							for (int i = 0; i < static_cast<int>(std::size(g_switches)); ++i) {
								Switch s;
								{
									const std::scoped_lock l(g_enbLock);
									s = g_switches[i];
								}
								was += std::format("{}{} {}", was.empty() ? "" : ", ", s.key, !s.known ? "not there" : s.wasOn ? "on" : "off");
								if (!s.known || !s.wasOn) continue;  // off already: nothing to compare
								WantOff(i);
								const bool ok = WaitEnb();
								{
									const std::scoped_lock l(g_enbLock);
									s = g_switches[i];
								}
								const bool all = std::strcmp(s.category, "GLOBAL") == 0;
								shoot(std::format("{:02} without {}", i + 1, FileSafe(all ? "ENB" : s.key + 6)), std::format("without {}{}", s.what, all ? "" : std::string(" (") + s.key + ")"),
									s.failed ? "ENB did not take this change" : ok ? "" : "ENB was slow to answer, this picture may show the normal view");
								WantOff(-1);
							}
							notes.push_back("ENB effects before the test: " + was);
							if (!WaitEnb()) notes.push_back("ENB was slow to put its effects back; Snapshot keeps trying until it has");
						}
					}
					if (!flagNames.empty()) {
						const bool on = OnMain([job]() { SetShadow(*job, true); });
						WaitFrames(kFrames, kSettle);
						shoot("80 shadow flag on", std::format("with the \"casts a shadow\" flag switched ON for {} meshes that have it off", flagNames.size()), on ? "" : "the game was slow, this picture may show the normal view");
						const bool off = OnMain([job]() { SetShadow(*job, false); });
						if (!off) notes.push_back("the shadow flags are put back as soon as the game answers");
						for (const auto& n : flagNames) notes.push_back("casts no shadow, switched on for picture 80: " + n);
					}
					WaitFrames(kFrames, kSettle);
					shoot("90 normal again", "the normal view again");
				}
			} catch (const std::exception& e) {
				notes.push_back(std::string("the pictures stopped: ") + e.what());
				logger::error("pictures: {}", e.what());
			}
		}
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		std::ofstream f(a_report, std::ios::app);
		Report(f, shots, a_view, notes, seconds);
		logger::info("pictures: {} taken in {:.1f} s", shots.size(), seconds);
	}
}
