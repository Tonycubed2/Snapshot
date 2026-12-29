// SleepTiming (Snapshot 16) - see SleepTiming.h.
// 16: the CPU data breakpoints of 15 (debug registers + a vectored handler for single-step exceptions) are gone.
//     They caused a crash to desktop at the end of a bed sleep: a thread could keep the breakpoint after the menu closed,
//     then Scaleform reused the freed menu's memory and its memcpy hit the breakpoint with no handler left for it.
//     Nothing in Snapshot sets debug registers or installs a single-step handler any more.

#include "SleepTiming.h"
#include "LogCap.h"

#include <Windows.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace SleepTiming
{
	namespace
	{
		using clock = std::chrono::steady_clock;

		// Address Library IDs for Skyrim AE, each checked against versionlib-1-6-1170-0.bin (RVA in 1.6.1170):
		constexpr std::uint64_t kID_FrameTimer = 68244;        // 0x0CC9520  main frame timer update (writes the frame time)
		constexpr std::uint64_t kID_SleepMenuProcMsg = 52486;  // 0x095DB60  SleepWaitMenu::ProcessMessage (the sleep loop)
		constexpr std::uint64_t kID_SleepStep = 40485;         // 0x07369A0  player sleep step (one iSecondsToSleepPerUpdate)
		constexpr std::uint64_t kID_PlayerUpdate = 40447;      // 0x0732660  PlayerCharacter::Update, vtable slot 0xAD
		constexpr std::uint64_t kID_PlayerUpdateTFC = 40450;   // 0x0733E60  player update used with the free camera (tfc)
		constexpr std::uint64_t kID_ServePrison = 40657;       // 0x0747740  PlayerCharacter::ServePrisonTime, vtable slot 0xBA
		constexpr std::uint64_t kID_MainUpdate = 36564;        // 0x0645EA0  Main::Update (once per frame)
		constexpr std::uint64_t kID_GamePaused = 403437;       // 0x318714B  byte, Main::Update sets it to (UI pause count != 0)
		constexpr std::uint64_t kID_TimeMult = 388442;         // 0x20294F8  float global time multiplier
		constexpr std::uint64_t kID_FixedFrame = 410198;       // 0x31CC280  float timer (ID 410196) +0x10, fixed frame time
		constexpr std::uint64_t kID_FrameTime = 410199;        // 0x31CC288  float frame time (timer +0x18)
		constexpr std::uint64_t kID_RealFrame = 410200;        // 0x31CC28C  float real frame time (timer +0x1C)
		constexpr std::uint64_t kID_FPSClampVal = 380852;      // 0x20127A8  int  value of the static Setting "iFPSClamp:General" (object at 380851)
		constexpr std::uint64_t kID_FPSClampObj = 380851;      // 0x20127A0
		constexpr std::uint64_t kID_SleepPerUpdVal = 371317;   // 0x1FFDB00  int  value of the GMST "iSecondsToSleepPerUpdate" (object at 371316)
		constexpr std::uint64_t kID_SleepPerUpdObj = 371316;   // 0x1FFDAF8

		// PlayerCharacter offsets read by the 1.6.1170 code itself (0x95DD88 / 0x736B4C, and 0x733396)
		constexpr std::size_t kOff_SleepSecondsLeft = 0x8EC;  // uint32 game seconds still to sleep / wait
		constexpr std::size_t kOff_SleepFlags = 0xBE1;        // byte, bit 0x04: sleep step every frame from Update
		// SleepWaitMenu offsets read by 52486 / 52488 (match CommonLibSSE-NG RUNTIME_DATA at 0x30)
		constexpr std::size_t kOff_MenuTimer = 0x30;   // float
		constexpr std::size_t kOff_MenuActive = 0x51;  // bool, set by the OK handler (52488 +0x7F) when sleep starts
		constexpr std::size_t kOff_MenuFlags = 0x1C;   // IMenu::menuFlags (uint32), bit 0x1 = pauses the game
		constexpr std::size_t kOff_UIPauses = 0x160;   // UI::numPausesGame, read by Main::Update at 36564 +0xD0

		// first 16 bytes of each function in an unmodified SkyrimSE.exe 1.6.1170
		struct Fn
		{
			const char*   name;
			std::uint64_t id;
			std::uint8_t  bytes[16];
		};
		constexpr Fn kFns[] = {
			{ "frame timer update (68244)", kID_FrameTimer, { 0x48, 0x83, 0xEC, 0x28, 0x44, 0x8B, 0xDA, 0x4C, 0x8B, 0xC1, 0x44, 0x2B, 0x59, 0x28, 0x83, 0x79 } },
			{ "SleepWaitMenu::ProcessMessage - sleep loop (52486)", kID_SleepMenuProcMsg, { 0x40, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8B, 0xEC, 0x48, 0x81, 0xEC, 0x80, 0x00 } },
			{ "player sleep step (40485)", kID_SleepStep, { 0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x50, 0x0F } },
			{ "PlayerCharacter::Update (40447)", kID_PlayerUpdate, { 0x48, 0x8B, 0xC4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D } },
			{ "PlayerCharacter::ServePrisonTime (40657)", kID_ServePrison, { 0x4C, 0x8B, 0xDC, 0x53, 0x48, 0x81, 0xEC, 0xE0, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x81, 0x20, 0x07 } },
		};

		std::mutex    g_lock;  // guards the log
		std::ofstream g_log;
		LogCap::Log   g_cap;

		std::atomic<bool>    g_open{ false };     // Sleep/Wait Menu open
		std::atomic<bool>    g_threadUp{ false };
		std::atomic<int>     g_session{ 0 };       // bumped on every open
		clock::time_point    g_openTime;
		bool                 g_ae = false;
		bool                 g_exact = false;     // 1.6.1170: player offsets verified

		std::string Clock()
		{
			SYSTEMTIME t{};
			GetLocalTime(&t);
			return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
		}

		void Write(const std::string& a_text)
		{
			std::scoped_lock l{ g_lock };
			if (!g_log.is_open()) {
				return;
			}
			g_log << a_text;
			g_log.flush();
			g_cap.Wrote(g_log, a_text.size());
		}

		template <class T>
		T Read(std::uint64_t a_id)
		{
			return *reinterpret_cast<const T*>(REL::ID(a_id).address());
		}

		std::uintptr_t Base() { return REL::Module::get().base(); }

		std::string ModuleOf(std::uintptr_t a_addr)
		{
			HMODULE mod = nullptr;
			if (!a_addr || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
							   reinterpret_cast<LPCWSTR>(a_addr), &mod) || !mod) {
				return "(no module - allocated code, e.g. a trampoline)";
			}
			wchar_t buf[MAX_PATH]{};
			GetModuleFileNameW(mod, buf, MAX_PATH);
			const auto name = fs::path(buf).filename().string();
			return std::format("{}+0x{:X}", name, a_addr - reinterpret_cast<std::uintptr_t>(mod));
		}

		std::string Where(std::uintptr_t a_addr)
		{
			const auto base = Base();
			if (a_addr >= base && a_addr < base + 0x4000000) {
				return std::format("SkyrimSE.exe+0x{:X}", a_addr - base);
			}
			return ModuleOf(a_addr);
		}

		bool Readable(std::uintptr_t a_addr, std::size_t a_len)
		{
			MEMORY_BASIC_INFORMATION mbi{};
			if (!VirtualQuery(reinterpret_cast<LPCVOID>(a_addr), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) {
				return false;
			}
			if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) {
				return false;
			}
			return a_addr + a_len <= reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
		}

		// Where a jump at the start of a function goes, if it starts with one.
		std::string JumpTarget(std::uintptr_t a)
		{
			const auto b = reinterpret_cast<const std::uint8_t*>(a);
			std::uintptr_t to = 0;
			if (b[0] == 0xE9) {
				to = a + 5 + *reinterpret_cast<const std::int32_t*>(a + 1);
			} else if (b[0] == 0xFF && b[1] == 0x25) {
				const auto slot = a + 6 + *reinterpret_cast<const std::int32_t*>(a + 2);
				if (Readable(slot, 8)) {
					to = *reinterpret_cast<const std::uintptr_t*>(slot);
				}
			} else if ((b[0] == 0x48 || b[0] == 0x49) && (b[1] == 0xB8 || b[1] == 0xBB)) {  // mov rax/r11, imm64 ; jmp reg
				to = *reinterpret_cast<const std::uintptr_t*>(a + 2);
			} else {
				return {};
			}
			std::string s = std::format("jumps to 0x{:X} = {}", to, Where(to));
			// a trampoline often jumps on once more
			if (to && Readable(to, 16)) {
				const auto c = reinterpret_cast<const std::uint8_t*>(to);
				if (c[0] == 0xFF && c[1] == 0x25) {
					const auto slot = to + 6 + *reinterpret_cast<const std::int32_t*>(to + 2);
					if (Readable(slot, 8)) {
						const auto to2 = *reinterpret_cast<const std::uintptr_t*>(slot);
						s += std::format(" -> 0x{:X} = {}", to2, Where(to2));
					}
				}
			}
			return s;
		}

		std::string HookReport()
		{
			std::string s;
			if (!g_ae) {
				return "  hook check: only for Skyrim AE (the IDs are AE Address Library IDs)\n";
			}
			for (const auto& f : kFns) {
				const auto a = REL::ID(f.id).address();
				std::string hex;
				bool        same = true;
				for (int i = 0; i < 16; ++i) {
					const auto v = reinterpret_cast<const std::uint8_t*>(a)[i];
					hex += std::format("{:02X} ", v);
					same = same && v == f.bytes[i];
				}
				std::string verdict;
				if (same) {
					verdict = "unchanged (vanilla)";
				} else if (const auto j = JumpTarget(a); !j.empty()) {
					verdict = "HOOKED: " + j;
				} else {
					verdict = g_exact ? "CHANGED from vanilla 1.6.1170 bytes (patched in place)" : "differs from 1.6.1170 bytes (other game version?)";
				}
				s += std::format("  {:<52} SkyrimSE.exe+0x{:07X}: {} {}\n", f.name, a - Base(), hex, verdict);
			}
			// vtable entries: a vtable hook swaps the pointer instead of patching the code
			const auto vtSlot = [&](const char* a_name, std::uintptr_t a_vt, int a_slot, std::uint64_t a_expect) {
				const auto p = reinterpret_cast<const std::uintptr_t*>(a_vt)[a_slot];
				const auto e = REL::ID(a_expect).address();
				s += std::format("  {:<52} = 0x{:X} = {}  {}\n", a_name, p, Where(p),
					p == e ? "vanilla" : std::format("REPLACED (vanilla is SkyrimSE.exe+0x{:X})", e - Base()));
			};
			vtSlot("SleepWaitMenu vtable[4] ProcessMessage", RE::VTABLE_SleepWaitMenu[0].address(), 4, kID_SleepMenuProcMsg);
			vtSlot("PlayerCharacter vtable[0xAD] Update", RE::VTABLE_PlayerCharacter[0].address(), 0xAD, kID_PlayerUpdate);
			vtSlot("PlayerCharacter vtable[0xBA] ServePrisonTime", RE::VTABLE_PlayerCharacter[0].address(), 0xBA, kID_ServePrison);
			return s;
		}

		std::string SettingsReport()
		{
			std::string s;
			// iFPSClamp:General through the INI collections (which one holds it is not fixed, so both are asked)
			const auto ini = RE::INISettingCollection::GetSingleton();
			const auto pref = RE::INIPrefSettingCollection::GetSingleton();
			RE::Setting* fromIni = ini ? ini->GetSetting("iFPSClamp:General") : nullptr;
			RE::Setting* fromPref = pref ? pref->GetSetting("iFPSClamp:General") : nullptr;
			const auto show = [](RE::Setting* a) { return a ? std::format("{} (Setting at 0x{:X})", a->GetInteger(), reinterpret_cast<std::uintptr_t>(a)) : std::string("not found"); };
			s += std::format("  iFPSClamp:General  INISettingCollection: {}   INIPrefSettingCollection: {}\n", show(fromIni), show(fromPref));
			if (g_ae) {
				const auto obj = REL::ID(kID_FPSClampObj).address();
				s += std::format("  iFPSClamp:General  raw value the frame code reads (ID {} = SkyrimSE.exe+0x{:X}): {}   static Setting object 0x{:X}{}\n",
					kID_FPSClampVal, REL::ID(kID_FPSClampVal).address() - Base(), Read<std::int32_t>(kID_FPSClampVal), obj,
					(fromIni && reinterpret_cast<std::uintptr_t>(fromIni) == obj) || (fromPref && reinterpret_cast<std::uintptr_t>(fromPref) == obj) ? " (same object as above)" : " (NOT the object found above)");
				s += "    (1..199 = the engine replaces the real frame time with 1/iFPSClamp; 0 or 200+ = real frame time)\n";
			}
			const auto gms = RE::GameSettingCollection::GetSingleton();
			RE::Setting* sps = gms ? gms->GetSetting("iSecondsToSleepPerUpdate") : nullptr;
			s += std::format("  iSecondsToSleepPerUpdate (GMST, game seconds per sleep step, vanilla 900): {}\n", show(sps));
			if (g_ae) {
				s += std::format("  iSecondsToSleepPerUpdate raw value the sleep step reads (ID {}): {}{}\n", kID_SleepPerUpdVal, Read<std::int32_t>(kID_SleepPerUpdVal),
					sps && reinterpret_cast<std::uintptr_t>(sps) == REL::ID(kID_SleepPerUpdObj).address() ? " (same object)" : "");
			}
			if (const auto cal = RE::Calendar::GetSingleton(); cal && cal->timeScale) {
				s += std::format("  TimeScale global: {:.3f}\n", cal->timeScale->value);
			}
			if (const auto ui = RE::UI::GetSingleton()) {
				if (const auto m = ui->GetMenu<RE::SleepWaitMenu>(); m) {
					s += std::format("  menu: {}\n", m->GetRuntimeData().isSleeping ? "Sleep (bed)" : "Wait");
				}
			}
			return s;
		}

		struct Sample
		{
			float         mult = 0, frame = 0, real = 0, fixed = 0;
			int           clamp = 0;
			float         days = 0, hour = 0;
			std::uint32_t left = 0;
			bool          everyFrame = false;
			bool          ok = false;  // player fields read
			float         menuTimer = -1;
			bool          menuActive = false;
		};

		Sample Take()
		{
			Sample x;
			if (g_ae) {
				x.mult = Read<float>(kID_TimeMult);
				x.frame = Read<float>(kID_FrameTime);
				x.real = Read<float>(kID_RealFrame);
				x.fixed = Read<float>(kID_FixedFrame);
				x.clamp = Read<std::int32_t>(kID_FPSClampVal);
			} else {
				x.frame = RE::GetSecondsSinceLastFrame();
			}
			if (const auto cal = RE::Calendar::GetSingleton()) {
				x.days = cal->gameDaysPassed ? cal->gameDaysPassed->value : 0.0f;
				x.hour = cal->gameHour ? cal->gameHour->value : 0.0f;
			}
			if (g_exact) {
				if (const auto p = RE::PlayerCharacter::GetSingleton()) {
					const auto a = reinterpret_cast<std::uintptr_t>(p);
					x.left = *reinterpret_cast<const std::uint32_t*>(a + kOff_SleepSecondsLeft);
					x.everyFrame = (*reinterpret_cast<const std::uint8_t*>(a + kOff_SleepFlags) & 0x04) != 0;
					x.ok = true;
				}
			}
			return x;
		}

		// ------------------------------------------------------------------------------------------------
		// 15: TRACE
		// ------------------------------------------------------------------------------------------------
		bool                     g_traceOn = false;   // hooks installed
		std::atomic<std::uintptr_t> g_menu{ 0 };      // the open SleepWaitMenu (raw pointer, only read while open)
		std::mutex               g_traceLock;
		std::vector<std::string> g_trace;             // lines waiting for the log thread
		int                      g_traceLines = 0;    // lines this session (capped)
		constexpr int            kTraceCap = 2500;
		std::uint64_t            g_frame = 0;         // frames (Main::Update) since the menu opened
		std::uint32_t            g_prisonSteps = 0;

		double Secs()
		{
			return std::chrono::duration<double>(clock::now() - g_openTime).count();
		}

		void Trace(std::string a_line)
		{
			std::scoped_lock l{ g_traceLock };
			if (g_traceLines >= kTraceCap) {
				if (g_traceLines == kTraceCap) {
					g_trace.push_back(std::format("  [trace] {} lines written - the rest of this session's trace is left out\n", kTraceCap));
					++g_traceLines;
				}
				return;
			}
			++g_traceLines;
			g_trace.push_back(std::move(a_line));
		}

		std::uint32_t Left()
		{
			const auto p = RE::PlayerCharacter::GetSingleton();
			return p ? *reinterpret_cast<const std::uint32_t*>(reinterpret_cast<std::uintptr_t>(p) + kOff_SleepSecondsLeft) : 0;
		}

		struct State
		{
			int           paused = -1;
			std::uint32_t pauses = 0;
			std::uint32_t mflags = 0;
			int           active = -1;
			float         timer = 0;
			int           cam = -1;
			bool operator==(const State& o) const { return paused == o.paused && pauses == o.pauses && mflags == o.mflags && active == o.active && cam == o.cam; }
		};

		State Now()
		{
			State s;
			s.paused = *reinterpret_cast<const std::uint8_t*>(REL::ID(kID_GamePaused).address());
			if (const auto ui = RE::UI::GetSingleton()) {
				s.pauses = *reinterpret_cast<const std::uint32_t*>(reinterpret_cast<std::uintptr_t>(ui) + kOff_UIPauses);
			}
			if (const auto m = g_menu.load()) {
				s.mflags = *reinterpret_cast<const std::uint32_t*>(m + kOff_MenuFlags);
				s.active = *reinterpret_cast<const std::uint8_t*>(m + kOff_MenuActive);
				s.timer = *reinterpret_cast<const float*>(m + kOff_MenuTimer);
			}
			if (const auto cam = RE::PlayerCamera::GetSingleton(); cam && cam->currentState) {
				s.cam = static_cast<int>(cam->currentState->id);
			}
			return s;
		}

		std::string Describe(const State& s)
		{
			return std::format("gamePaused={} UIpauseCount={} menuFlags=0x{:X}({}) menuActive={} menuTimer={:.3f} camera={}",
				s.paused, s.pauses, s.mflags, (s.mflags & 1) ? "pauses game" : "does NOT pause game", s.active, s.timer, s.cam);
		}

		// --- sleep step call sites (each one an E8 call to 40485) ---
		using Step_t = void (*)(RE::PlayerCharacter*);
		const char* const kSiteName[] = { "PlayerCharacter::Update (every frame; runs only while the game is NOT paused)",
			"free-camera player update (40450)", "ServePrisonTime loop", "Sleep/Wait Menu loop (vanilla pacing)" };

		template <int N>
		struct StepSite
		{
			static inline Step_t orig = nullptr;
			static void Thunk(RE::PlayerCharacter* a_player)
			{
				if (!g_open) {
					orig(a_player);
					return;
				}
				const auto before = Left();
				const auto st = Now();
				orig(a_player);
				const auto after = Left();
				if constexpr (N == 2) {
					++g_prisonSteps;
					return;
				}
				Trace(std::format("  [{:8.3f}s f{}] STEP by {}: secondsLeft {} -> {}{}  {}\n", Secs(), g_frame, kSiteName[N], before, after,
					after == before ? " (no change - stopped by another hook)" : "", Describe(st)));
			}
		};

		// --- the two Flash calls of the menu loop (GFxValue::ObjectInterface::Invoke) ---
		using Invoke_t = bool (*)(void*, void*, void*, const char*, const void*, std::uint64_t, bool);
		Invoke_t g_invokeSlider = nullptr;

		bool SliderThunk(void* a_this, void* a_data, void* a_result, const char* a_name, const void* a_args, std::uint64_t a_n, bool a_dobj)
		{
			const bool ok = g_invokeSlider(a_this, a_data, a_result, a_name, a_args, a_n, a_dobj);
			if (g_open && a_result) {
				const auto r = reinterpret_cast<std::uintptr_t>(a_result);
				const auto type = *reinterpret_cast<const std::uint32_t*>(r + 8) & 0x8F;
				const double v = *reinterpret_cast<const double*>(r + 0x10);
				const auto left = Left();
				const auto hoursLeft = (left + 3599) / 3600;
				Trace(std::format("  [{:8.3f}s f{}]   getSliderValue -> call {} type {} value {} ; hours left {} -> {}\n", Secs(), g_frame, ok ? "ok" : "FAILED", type,
					type == 3 ? std::format("{}", v) : std::string("(not a number)"), hoursLeft,
					type == 3 && static_cast<std::int64_t>(v) > static_cast<std::int64_t>(hoursLeft) ? "timer reset (vanilla: once per game hour)" :
					hoursLeft == 0 ? "menu closes" : "no reset: next step on the next update"));
			}
			return ok;
		}

		// --- once per frame: Main::Update's call of the player update (36564 +0x2A7 -> 36581) ---
		using Frame_t = void (*)(void*);
		Frame_t g_frameOrig = nullptr;
		State   g_lastState;

		void FrameThunk(void* a_main)
		{
			if (g_open) {
				++g_frame;
				const auto s = Now();
				if (!(s == g_lastState)) {
					Trace(std::format("  [{:8.3f}s f{}] state: {}  secondsLeft={}\n", Secs(), g_frame, Describe(s), Left()));
					g_lastState = s;
				}
			}
			g_frameOrig(a_main);
		}

		void FlushTrace()
		{
			std::vector<std::string> lines;
			{
				std::scoped_lock l{ g_traceLock };
				lines.swap(g_trace);
			}
			if (lines.empty()) {
				return;
			}
			std::string all;
			for (auto& l : lines) {
				all += l;
			}
			Write(all);
		}

		bool CallSite(std::uintptr_t a_site, const std::uint8_t* a_before, std::size_t a_n)
		{
			for (std::size_t i = 0; i < a_n; ++i) {
				if (reinterpret_cast<const std::uint8_t*>(a_site - a_n)[i] != a_before[i]) {
					return false;
				}
			}
			return *reinterpret_cast<const std::uint8_t*>(a_site) == 0xE8;
		}

		std::string InstallTrace()
		{
			if (!g_exact) {
				return "trace hooks need Skyrim AE 1.6.1170 - left out";
			}
			static constexpr std::uint8_t kFlagTest[] = { 0xF6, 0x86, 0xE1, 0x0B, 0x00, 0x00, 0x04, 0x74, 0x08, 0x48, 0x8B, 0xCE };  // test [rsi+BE1],4 ; je ; mov rcx,rsi
			static constexpr std::uint8_t kMovRcx[] = { 0x48, 0x8B, 0x0D };
			const auto u = REL::ID(kID_PlayerUpdate).address() + 0xD42;
			const auto t = REL::ID(kID_PlayerUpdateTFC).address() + 0xFD;
			const auto p = REL::ID(kID_ServePrison).address() + 0x20F;
			const auto m = REL::ID(kID_SleepMenuProcMsg).address() + 0x1E4;
			const auto gs = REL::ID(kID_SleepMenuProcMsg).address() + 0x21C;
			const auto fr = REL::ID(kID_MainUpdate).address() + 0x2A7;
			static constexpr std::uint8_t kMovRcxRsi38[] = { 0x48, 0x8B, 0x4E, 0x38 };
			static constexpr std::uint8_t kMovRcxR12[] = { 0x49, 0x8B, 0xCC };
			const bool okU = CallSite(u, kFlagTest, sizeof(kFlagTest));
			const bool okT = CallSite(t, kFlagTest, sizeof(kFlagTest));
			const bool okP = *reinterpret_cast<const std::uint8_t*>(p) == 0xE8;
			const bool okM = *reinterpret_cast<const std::uint8_t*>(m) == 0xE8 && std::memcmp(reinterpret_cast<const void*>(m - 7), kMovRcx, 3) == 0;
			const bool okG = CallSite(gs, kMovRcxRsi38, sizeof(kMovRcxRsi38));
			const bool okF = CallSite(fr, kMovRcxR12, sizeof(kMovRcxR12));
			if (!(okU && okT && okP && okM && okG && okF)) {
				return std::format("trace hooks left out - the game code is not as expected (Update {} TFC {} Prison {} Menu {} getSlider {} frame {})",
					okU, okT, okP, okM, okG, okF);
			}
			SKSE::AllocTrampoline(6 * 14 + 16);
			auto& tr = SKSE::GetTrampoline();
			StepSite<0>::orig = reinterpret_cast<Step_t>(tr.write_call<5>(u, reinterpret_cast<std::uintptr_t>(&StepSite<0>::Thunk)));
			StepSite<1>::orig = reinterpret_cast<Step_t>(tr.write_call<5>(t, reinterpret_cast<std::uintptr_t>(&StepSite<1>::Thunk)));
			StepSite<2>::orig = reinterpret_cast<Step_t>(tr.write_call<5>(p, reinterpret_cast<std::uintptr_t>(&StepSite<2>::Thunk)));
			StepSite<3>::orig = reinterpret_cast<Step_t>(tr.write_call<5>(m, reinterpret_cast<std::uintptr_t>(&StepSite<3>::Thunk)));
			g_invokeSlider = reinterpret_cast<Invoke_t>(tr.write_call<5>(gs, reinterpret_cast<std::uintptr_t>(&SliderThunk)));
			g_frameOrig = reinterpret_cast<Frame_t>(tr.write_call<5>(fr, reinterpret_cast<std::uintptr_t>(&FrameThunk)));
			g_traceOn = true;
			return std::format("trace hooks installed (sleep step calls at SkyrimSE.exe+0x{:X} / +0x{:X} / +0x{:X} / +0x{:X}, menu Flash calls, frame tick)",
				u - Base(), t - Base(), p - Base(), m - Base());
		}

		// polls every 5 ms while the menu is open; writes a line every real second
		void ThreadProc()
		{
			for (;;) {
				while (!g_open) {
					std::this_thread::sleep_for(20ms);
				}
				const int  session = g_session;
				const auto t0 = g_openTime;
				Sample     first = Take(), prev = first;
				auto       nextLine = t0 + 1s;
				int        steps = 0, stepsSec = 0, flagSeen = 0;
				std::uint32_t biggestDrop = 0;
				float      fMin = 1e9f, fMax = 0, fSum = 0, multMax = 0, multMin = 1e9f;
				int        fN = 0;
				double     hoursPrevLine = first.days * 24.0;  // GameDaysPassed already holds the part of the day
				while (g_open && g_session == session) {
					std::this_thread::sleep_for(5ms);
					FlushTrace();
					const auto x = Take();
					fMin = (std::min)(fMin, x.frame);
					fMax = (std::max)(fMax, x.frame);
					fSum += x.frame;
					++fN;
					multMax = (std::max)(multMax, x.mult);
					multMin = (std::min)(multMin, x.mult);
					if (x.ok) {
						if (x.left < prev.left) {
							++steps;
							++stepsSec;
							biggestDrop = (std::max)(biggestDrop, prev.left - x.left);
						}
						if (x.everyFrame) {
							++flagSeen;
						}
					}
					prev = x;
					const auto now = clock::now();
					if (now >= nextLine) {
						const double hrs = x.days * 24.0;
						Write(std::format("[{}] t={:7.3f}s  mult(388442)={:.4f}  frame(410199)={:.5f}  real(410200)={:.5f}  fixed(410198)={:.5f}  iFPSClamp={}  "
										  "GameDaysPassed={:.5f} GameHour={:.4f}  +{:.3f} game h this second  secondsLeft={}  steps this second={}  stepEveryFrameFlag={}  frame min/avg/max={:.5f}/{:.5f}/{:.5f}\n",
							Clock(), std::chrono::duration<double>(now - t0).count(), x.mult, x.frame, x.real, x.fixed, x.clamp, x.days, x.hour, hrs - hoursPrevLine,
							x.ok ? std::to_string(x.left) : "n/a", x.ok ? std::to_string(stepsSec) : "n/a", x.ok ? (x.everyFrame ? "ON" : "off") : "n/a",
							fN ? fMin : 0.0f, fN ? fSum / fN : 0.0f, fMax));
						hoursPrevLine = hrs;
						stepsSec = 0;
						fMin = 1e9f;
						fMax = fSum = 0;
						fN = 0;
						nextLine += 1s;
					}
				}
				FlushTrace();
				// totals (the CLOSE line itself is written by the menu sink)
				const auto   secs = std::chrono::duration<double>(clock::now() - t0).count();
				const double h0 = first.days * 24.0, h1 = prev.days * 24.0;
				std::string  extra;
				if (g_traceOn && g_prisonSteps) {
					extra = std::format("  ServePrisonTime steps: {}\n", g_prisonSteps);
				}
				Write(extra + std::format("[{}] TOTAL: {:.3f} real seconds, {:.3f} game hours passed = {:.3f} game hours per real second; sleep steps seen: {}{}{}; "
										  "time multiplier ranged {:.4f}..{:.4f}\n\n",
								  Clock(), secs, h1 - h0, secs > 0 ? (h1 - h0) / secs : 0.0, prev.ok ? std::to_string(steps) : "n/a",
								  biggestDrop ? std::format(" (largest single drop of secondsLeft {} s)", biggestDrop) : "",
								  flagSeen ? "; the every-frame sleep step flag (player +0xBE1 bit 4) WAS ON" : "", multMin > 1e8f ? 0.0f : multMin, multMax));
			}
		}

		class MenuSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (!a_event || a_event->menuName != RE::SleepWaitMenu::MENU_NAME) {
					return RE::BSEventNotifyControl::kContinue;
				}
				if (a_event->opening) {
					g_openTime = clock::now();
					const auto x = Take();
					std::uintptr_t menuPtr = 0;
					if (const auto ui = RE::UI::GetSingleton()) {
						if (const auto mm = ui->GetMenu<RE::SleepWaitMenu>(); mm) {
							menuPtr = reinterpret_cast<std::uintptr_t>(mm.get());
						}
					}
					{
						std::scoped_lock l{ g_traceLock };
						g_trace.clear();
						g_traceLines = 0;
					}
					g_frame = 0;
					g_prisonSteps = 0;
					g_lastState = State{};
					g_menu = menuPtr;
					std::string s = std::format("[{}] ===== Sleep/Wait Menu OPEN =====  game runtime {}\n", Clock(), REL::Module::get().version().string());
					s += SettingsReport();
					s += std::format("  at open: mult(388442)={:.4f} frame(410199)={:.5f} real(410200)={:.5f} fixed(410198)={:.5f} GameDaysPassed={:.5f} GameHour={:.4f} secondsLeft={} stepEveryFrameFlag={}\n",
						x.mult, x.frame, x.real, x.fixed, x.days, x.hour, x.ok ? std::to_string(x.left) : "n/a", x.ok ? (x.everyFrame ? "ON" : "off") : "n/a");
					if (g_traceOn) {
						s += std::format("  at open: {}\n", Describe(Now()));
					}
					s += "  first bytes of the functions that run sleep (a jump here = another DLL hooked it):\n";
					s += HookReport();
					if (g_traceOn) {
						s += "  TRACE (each sleep step with who called it; state changes per frame f<n>; vanilla = only 'Sleep/Wait Menu loop' steps, game paused):\n";
					}
					Write(s);
					++g_session;
					g_open = true;
				} else {
					const auto x = Take();
					g_open = false;
					g_menu = 0;
					Write(std::format("[{}] ===== Sleep/Wait Menu CLOSE =====  t={:.3f}s  mult={:.4f} frame={:.5f} GameDaysPassed={:.5f} GameHour={:.4f} secondsLeft={}\n",
						Clock(), std::chrono::duration<double>(clock::now() - g_openTime).count(), x.mult, x.frame, x.days, x.hour, x.ok ? std::to_string(x.left) : "n/a"));
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	void Start()
	{
		static bool started = false;
		if (started) {
			return;
		}
		started = true;
		g_ae = REL::Module::IsAE();
		g_exact = REL::Module::get().version() == REL::Version(1, 6, 1170, 0);
		const std::string trace = InstallTrace();
		if (const auto dir = SKSE::log::log_directory()) {
			std::error_code ec;
			fs::create_directories(*dir / "Snapshot", ec);
			std::scoped_lock l{ g_lock };
			g_cap.path = *dir / "Snapshot" / "SleepTiming.log";
			g_log.open(g_cap.path, std::ios::out | std::ios::app | std::ios::binary);
			g_cap.Opened();
			if (g_log.is_open()) {
				const auto t = std::format("[{}] --- Snapshot 16 SleepTiming ready (game {}{}) --- {}\n", Clock(), REL::Module::get().version().string(),
					g_exact ? "" : g_ae ? ": player sleep fields need 1.6.1170, shown as n/a" : ": SE - only frame time and clock are read", trace);
				g_log << t;
				g_log.flush();
				g_cap.Wrote(g_log, t.size());
			}
		}
		if (const auto ui = RE::UI::GetSingleton()) {
			static MenuSink sink;
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&sink);
		}
		if (!g_threadUp.exchange(true)) {
			std::thread(ThreadProc).detach();
		}
		logger::info("SleepTiming: listening for the Sleep/Wait Menu, log SKSE\\Snapshot\\SleepTiming.log; {}", trace);
	}
}
