#include "PCH.h"
#include "SessionLog.h"

#include <Windows.h>
#include <filesystem>
#include <map>

// Snapshot 8. A small record file (Snapshot\session.dat) says "running" while the game runs and "quit" or "clean"
// when it ends in order; finding "running" at the next start means the last session crashed or was killed.
// Errors the game survives (handled exceptions) are counted by an exception handler that only counts
// (interlocked, no allocation) and written, grouped by module, by a background thread every 30 seconds.
namespace SessionLog
{
	namespace
	{
		namespace fs = std::filesystem;

		struct Slot
		{
			volatile LONG64 address;
			volatile LONG   code;
			volatile LONG   count;
		};
		Slot          g_slots[128]{};
		volatile LONG g_dropped = 0;
		fs::path      g_dir;
		std::vector<std::string> g_previous;  // filled at start: the LAST SESSION lines
		std::string   g_started;
		std::atomic<bool> g_ended{ false };

		std::string Now()
		{
			SYSTEMTIME t{};
			GetLocalTime(&t);
			return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
		}

		LONG CALLBACK Count(EXCEPTION_POINTERS* a_info)
		{
			if (!a_info || !a_info->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
			const auto code = static_cast<LONG>(a_info->ExceptionRecord->ExceptionCode);
			switch (static_cast<DWORD>(code)) {
			case 0x406D1388: case 0x40010006: case 0x4001000A: case 0x40010005: case 0x40010008:
				return EXCEPTION_CONTINUE_SEARCH;  // thread names, debug output: not errors
			default: break;
			}
			const auto address = static_cast<LONG64>(reinterpret_cast<std::uintptr_t>(a_info->ExceptionRecord->ExceptionAddress));
			const std::size_t n = std::size(g_slots);
			std::size_t slot = static_cast<std::size_t>((static_cast<std::uint64_t>(address) >> 4) ^ static_cast<std::uint32_t>(code)) % n;
			for (std::size_t i = 0; i < n; ++i, slot = (slot + 1) % n) {
				auto& e = g_slots[slot];
				const auto have = InterlockedCompareExchange64(&e.address, address, 0);
				if (have == 0) InterlockedExchange(&e.code, code);
				if (have == 0 || (have == address && e.code == code)) { InterlockedIncrement(&e.count); return EXCEPTION_CONTINUE_SEARCH; }
			}
			InterlockedIncrement(&g_dropped);
			return EXCEPTION_CONTINUE_SEARCH;
		}

		std::string CodeName(DWORD c)
		{
			switch (c) {
			case 0xC0000005: return "access violation";
			case 0xC00000FD: return "stack overflow";
			case 0xC0000409: return "fail-fast";
			case 0xC0000374: return "heap corruption";
			case 0xE06D7363: return "C++ exception";
			case 0x80000003: return "breakpoint";
			case 0xC0000094: return "division by zero";
			default: return "";
			}
		}

		std::string ModuleOf(std::uintptr_t a)
		{
			HMODULE m = nullptr;
			if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(a), &m) || !m)
				return "run-time code (no module)";
			wchar_t path[MAX_PATH]{};
			GetModuleFileNameW(m, path, MAX_PATH);
			return fs::path(path).filename().string();
		}

		void WriteErrors()
		{
			std::map<std::string, std::map<DWORD, long>> by;
			for (const auto& e : g_slots) {
				if (!e.address || !e.count) continue;
				by[ModuleOf(static_cast<std::uintptr_t>(e.address))][static_cast<DWORD>(e.code)] += e.count;
			}
			std::ofstream o(g_dir / "session_errors.txt", std::ios::trunc);
			o << "Errors the game kept running through this session (session started " << g_started << ", written " << Now() << ")\n";
			if (by.empty()) o << "  none\n";
			for (const auto& [mod, codes] : by) {
				o << "  " << mod << "\n";
				for (const auto& [code, count] : codes) {
					const auto name = CodeName(code);
					o << std::format("    {} x {:08X}{}\n", count, code, name.empty() ? "" : " " + name);
				}
			}
			if (g_dropped) o << "  (" << g_dropped << " more not recorded)\n";
		}

		void WriteState(const char* a_state)
		{
			// plain Win32 calls: this also runs from DllMain at process exit
			const auto file = (g_dir / "session.dat").wstring();
			HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (h == INVALID_HANDLE_VALUE) return;
			const std::string text = std::string("state=") + a_state + "\nstart=" + g_started + "\nend=" + Now() + "\n";
			DWORD written = 0;
			WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
			CloseHandle(h);
		}

		fs::path NewestCrashLog(const fs::path& a_skse, const fs::file_time_type& a_after)
		{
			std::error_code ec;
			fs::path        best;
			fs::file_time_type bt{};
			for (fs::directory_iterator it(a_skse, ec), end; !ec && it != end; it.increment(ec)) {
				if (!it->is_regular_file(ec)) continue;
				auto n = it->path().filename().string();
				std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (n.find("crash") == std::string::npos) continue;
				const auto t = it->last_write_time(ec);
				if (ec || t < a_after) continue;
				if (best.empty() || t > bt) { best = it->path(); bt = t; }
			}
			return best;
		}
	}

	void Start()
	{
		const auto skse = SKSE::log::log_directory();
		if (!skse) return;
		g_dir = *skse / "Snapshot";
		std::error_code ec;
		fs::create_directories(g_dir, ec);
		g_started = Now();

		// the previous session, from our own record
		std::string state, start, end;
		{
			std::ifstream in(g_dir / "session.dat");
			std::string   line;
			while (std::getline(in, line)) {
				if (line.rfind("state=", 0) == 0) state = line.substr(6);
				else if (line.rfind("start=", 0) == 0) start = line.substr(6);
				else if (line.rfind("end=", 0) == 0) end = line.substr(4);
			}
		}
		const auto datTime = fs::last_write_time(g_dir / "session.dat", ec);
		if (state.empty()) {
			g_previous.push_back("  no record of a previous session yet (Snapshot 8 starts recording with this session)");
		} else {
			g_previous.push_back("  previous session started " + start);
			if (state == "quit" || state == "clean")
				g_previous.push_back("  how it ended: cleanly (" + std::string(state == "quit" ? "the game's Quit was chosen" : "orderly shutdown") + "), " + end);
			else
				g_previous.push_back("  how it ended: WITHOUT the game's Quit: it crashed, froze and was closed, or was ended from outside (last sign of life " + end + ")   <--");
			const auto crash = NewestCrashLog(*skse, datTime - std::chrono::hours(24 * 365));
			(void)crash;
		}
		if (fs::exists(g_dir / "session_errors.txt", ec)) {
			fs::copy_file(g_dir / "session_errors.txt", g_dir / "session_errors_previous.txt", fs::copy_options::overwrite_existing, ec);
		}
		{
			std::ifstream in(g_dir / "session_errors_previous.txt");
			std::string   line;
			bool          first = true;
			while (std::getline(in, line)) {
				if (first) { first = false; g_previous.push_back("  errors the previous session kept running through, by mod:"); continue; }
				g_previous.push_back("  " + line);
			}
		}
		WriteState("running");

		AddVectoredExceptionHandler(1, Count);
		std::thread([] {
			for (int s = 1; !g_ended.load(); ++s) {
				std::this_thread::sleep_for(std::chrono::seconds(1));
				if (const auto main = RE::Main::GetSingleton(); main && main->GetRuntimeData().quitGame && !g_ended.exchange(true)) {
					WriteErrors();
					WriteState("quit");
					return;
				}
				if (s % 30 == 0) {
					WriteErrors();
					WriteState("running");  // refreshes the "last sign of life" time
				}
			}
		}).detach();
	}

	void OnDetach(bool a_processExit)
	{
		if (a_processExit && !g_dir.empty() && !g_ended.exchange(true)) WriteState("clean");
	}

	std::vector<std::string> ReportLines()
	{
		std::vector<std::string> out;
		// The Watcher's summary, when it is installed and wrote one for the previous session
		if (const auto skse = SKSE::log::log_directory()) {
			const auto watcher = *skse / "TheWatcher" / "LastSession.txt";
			std::ifstream in(watcher);
			if (in) {
				out.push_back("  from The Watcher (" + watcher.string() + "):");
				std::string line;
				while (std::getline(in, line)) out.push_back("    " + line);
				out.push_back("");
				out.push_back("  Snapshot's own record:");
			}
		}
		for (const auto& l : g_previous) out.push_back(l);
		if (const auto skse = SKSE::log::log_directory()) {
			std::error_code ec;
			const auto      crash = NewestCrashLog(*skse, fs::file_time_type::clock::now() - std::chrono::hours(24 * 7));
			if (!crash.empty()) out.push_back("  newest crash log (last 7 days): " + crash.filename().string());
		}
		return out;
	}
}
