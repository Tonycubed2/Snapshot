// SnapshotLive.exe (Snapshot 5) - the live window for a second monitor, by tonycubed2. GPL-3.0-or-later.
//
// What it does:
//   1. Serves its page (ui.html, built in) on http://127.0.0.1:8766/ (or on every network card, for an iPad,
//      when bAllowNetwork=1 in SnapshotLive.ini).
//   2. Passes every /api/... request on to Snapshot.dll inside the running game (127.0.0.1:8765). When the game is
//      not running the page shows "Waiting for Skyrim" and connects by itself once it is.
//   3. Opens the page as an app window (Microsoft Edge in app mode, its own profile, so it remembers where you put
//      it). The first time, it opens on your second monitor if you have one. Closing the window stops SnapshotLive.
//
// SnapshotLive.ini (next to the exe, optional):
//   [Live]
//   iPort=8766          this app's port
//   iGamePort=8765      Snapshot.dll's port ([Live] iPort in Snapshot.ini)
//   bAllowNetwork=0     1 = other devices on your network (iPad) may open http://<this PC>:8766/

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <Windows.h>
#include <shellapi.h>

#include <atomic>
#include <filesystem>
#include <format>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace
{
	int  g_port = 8766;
	int  g_gamePort = 8765;
	bool g_allowNetwork = false;

	std::string g_page;  // ui.html

	fs::path ExeDir()
	{
		wchar_t buf[MAX_PATH]{};
		GetModuleFileNameW(nullptr, buf, MAX_PATH);
		return fs::path(buf).parent_path();
	}

	void LoadSettings()
	{
		const auto ini = (ExeDir() / L"SnapshotLive.ini").wstring();
		g_port = GetPrivateProfileIntW(L"Live", L"iPort", 8766, ini.c_str());
		g_gamePort = GetPrivateProfileIntW(L"Live", L"iGamePort", 8765, ini.c_str());
		g_allowNetwork = GetPrivateProfileIntW(L"Live", L"bAllowNetwork", 0, ini.c_str()) != 0;
	}

	void LoadPage()
	{
		if (const auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(10))) {  // 10 = RT_RCDATA
			if (const auto h = LoadResource(nullptr, res)) {
				g_page.assign(static_cast<const char*>(LockResource(h)), SizeofResource(nullptr, res));
			}
		}
		if (g_page.empty()) {
			g_page = "<h1>SnapshotLive: the page is missing from the exe.</h1>";
		}
	}

	std::vector<std::string> LanAddresses()
	{
		std::vector<std::string> out;
		ULONG                    size = 16 * 1024;
		std::vector<char>        buf(size);
		auto*                    list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
		if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size) == ERROR_BUFFER_OVERFLOW) {
			buf.resize(size);
			list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
			if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size) != NO_ERROR) {
				return out;
			}
		}
		for (auto a = list; a; a = a->Next) {
			if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
				continue;
			}
			for (auto u = a->FirstUnicastAddress; u; u = u->Next) {
				char ip[64]{};
				inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr, ip, sizeof(ip));
				if (std::string(ip).starts_with("169.254.")) {
					continue;
				}
				out.push_back(std::format("http://{}:{}/", ip, g_port));
			}
		}
		return out;
	}

	// ---------------------------------------------------------------- HTTP
	void SendAll(SOCKET a_s, const std::string& a_data)
	{
		std::size_t sent = 0;
		while (sent < a_data.size()) {
			const int n = send(a_s, a_data.data() + sent, static_cast<int>(std::min<std::size_t>(a_data.size() - sent, 1 << 20)), 0);
			if (n <= 0) {
				return;
			}
			sent += static_cast<std::size_t>(n);
		}
	}

	void Reply(SOCKET a_s, int a_code, const std::string& a_body, const char* a_type)
	{
		const char* text = a_code == 200 ? "OK" : a_code == 404 ? "Not Found" : "Service Unavailable";
		SendAll(a_s, std::format("HTTP/1.1 {} {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", a_code, text, a_type,
						 a_body.size()) +
						 a_body);
	}

	// passes one request on to Snapshot.dll and returns its whole answer; empty = the game is not running
	std::string AskGame(const std::string& a_method, const std::string& a_target)
	{
		SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (s == INVALID_SOCKET) {
			return {};
		}
		DWORD timeout = 3000;
		setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
		setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_port = htons(static_cast<u_short>(g_gamePort));
		inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
		std::string answer;
		if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
			SendAll(s, std::format("{} {} HTTP/1.0\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", a_method, a_target));
			char buf[65536];
			while (true) {
				const int n = recv(s, buf, sizeof(buf), 0);
				if (n <= 0) {
					break;
				}
				answer.append(buf, n);
			}
		}
		closesocket(s);
		return answer;
	}

	void Handle(SOCKET a_s)
	{
		DWORD timeout = 3000;
		setsockopt(a_s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
		std::string req;
		char        buf[4096];
		while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
			const int n = recv(a_s, buf, sizeof(buf), 0);
			if (n <= 0) {
				break;
			}
			req.append(buf, n);
		}
		const auto sp1 = req.find(' ');
		const auto sp2 = sp1 == std::string::npos ? std::string::npos : req.find(' ', sp1 + 1);
		if (sp2 != std::string::npos) {
			const auto method = req.substr(0, sp1);
			const auto target = req.substr(sp1 + 1, sp2 - sp1 - 1);
			const auto path = target.substr(0, target.find('?'));
			if (path == "/" || path == "/index.html") {
				Reply(a_s, 200, g_page, "text/html; charset=utf-8");
			} else if (path == "/app/info") {
				std::string lan;
				if (g_allowNetwork) {
					for (auto& a : LanAddresses()) {
						lan += std::format("{}\"{}\"", lan.empty() ? "" : ",", a);
					}
				}
				Reply(a_s, 200, std::format(R"({{"app":"SnapshotLive","port":{},"gamePort":{},"allowNetwork":{},"lan":[{}]}})", g_port, g_gamePort, g_allowNetwork ? "true" : "false", lan),
					"application/json; charset=utf-8");
			} else if (path.starts_with("/api/") && (method == "GET" || method == "POST")) {
				const auto answer = AskGame(method, target);
				if (answer.empty()) {
					Reply(a_s, path == "/api/live" ? 200 : 503, R"({"connected":false})", "application/json; charset=utf-8");
				} else {
					SendAll(a_s, answer);
				}
			} else {
				Reply(a_s, 404, "not found", "text/plain");
			}
		}
		shutdown(a_s, SD_SEND);
		closesocket(a_s);
	}

	std::atomic<bool> g_listening{ false };
	std::string       g_listenError;

	void ServerThread()
	{
		SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		BOOL   excl = TRUE;
		setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&excl), sizeof(excl));
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_port = htons(static_cast<u_short>(g_port));
		addr.sin_addr.s_addr = htonl(g_allowNetwork ? INADDR_ANY : INADDR_LOOPBACK);
		if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR || listen(listener, 32) == SOCKET_ERROR) {
			g_listenError = std::format("SnapshotLive cannot use port {} (error {}). Another program may be using it: change iPort in SnapshotLive.ini.", g_port, WSAGetLastError());
			closesocket(listener);
			g_listening = true;  // stop waiting; the error is shown
			return;
		}
		g_listening = true;
		while (true) {
			SOCKET s = accept(listener, nullptr, nullptr);
			if (s == INVALID_SOCKET) {
				Sleep(100);
				continue;
			}
			std::thread(Handle, s).detach();
		}
	}

	// ---------------------------------------------------------------- the window
	std::wstring FindEdge()
	{
		wchar_t buf[MAX_PATH]{};
		DWORD   size = sizeof(buf);
		for (auto root : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }) {
			size = sizeof(buf);
			if (RegGetValueW(root, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\msedge.exe", nullptr, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS &&
				fs::exists(buf)) {
				return buf;
			}
		}
		for (auto p : { L"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe", L"C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe" }) {
			if (fs::exists(p)) {
				return p;
			}
		}
		return {};
	}

	struct MonitorPick
	{
		bool found = false;
		RECT work{};
	};

	BOOL CALLBACK EnumMonitor(HMONITOR a_mon, HDC, LPRECT, LPARAM a_data)
	{
		auto*          pick = reinterpret_cast<MonitorPick*>(a_data);
		MONITORINFO    mi{ sizeof(mi) };
		if (GetMonitorInfoW(a_mon, &mi) && !(mi.dwFlags & MONITORINFOF_PRIMARY) && !pick->found) {
			pick->found = true;
			pick->work = mi.rcWork;
		}
		return TRUE;
	}

	fs::path ProfileDir()
	{
		wchar_t buf[MAX_PATH]{};
		if (GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH) == 0) {
			return {};
		}
		return fs::path(buf) / L"SnapshotLive" / L"EdgeProfile";
	}

	// opens the app window; returns the Edge process (wait on it), or nullptr when the default browser was used
	HANDLE OpenWindow()
	{
		const auto url = std::format(L"http://127.0.0.1:{}/", g_port);
		const auto edge = FindEdge();
		const auto profile = ProfileDir();
		if (edge.empty() || profile.empty()) {
			ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			return nullptr;
		}
		std::error_code ec;
		const bool      firstRun = !fs::exists(profile, ec);
		fs::create_directories(profile, ec);
		std::wstring cmd = std::format(L"\"{}\" --app={} --user-data-dir=\"{}\" --no-first-run --no-default-browser-check", edge, url, profile.wstring());
		if (firstRun) {
			MonitorPick pick;
			EnumDisplayMonitors(nullptr, nullptr, EnumMonitor, reinterpret_cast<LPARAM>(&pick));
			if (pick.found) {
				const auto& r = pick.work;
				cmd += std::format(L" --window-position={},{} --window-size={},{}", r.left + 20, r.top + 20, (r.right - r.left) - 40, (r.bottom - r.top) - 40);
			} else {
				cmd += L" --window-size=1100,900";
			}
		}
		STARTUPINFOW        si{ sizeof(si) };
		PROCESS_INFORMATION pi{};
		if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
			ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			return nullptr;
		}
		CloseHandle(pi.hThread);
		return pi.hProcess;
	}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
	LoadSettings();
	LoadPage();

	// a second start only opens another window; the first one keeps serving
	HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\SnapshotLiveServer");
	if (GetLastError() == ERROR_ALREADY_EXISTS) {
		if (const auto p = OpenWindow()) {
			CloseHandle(p);
		}
		return 0;
	}

	WSADATA wsa{};
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
		MessageBoxW(nullptr, L"SnapshotLive: Windows networking (Winsock) could not start.", L"Snapshot Live", MB_ICONERROR);
		return 1;
	}
	std::thread(ServerThread).detach();
	while (!g_listening) {
		Sleep(20);
	}
	if (!g_listenError.empty()) {
		MessageBoxA(nullptr, g_listenError.c_str(), "Snapshot Live", MB_ICONERROR);
		return 1;
	}

	const HANDLE edge = OpenWindow();
	if (edge) {
		WaitForSingleObject(edge, INFINITE);  // the window was closed
		CloseHandle(edge);
	}
	if (!edge || g_allowNetwork) {
		std::string text = "Snapshot Live is running.\n\n";
		if (g_allowNetwork) {
			text += "Other devices (iPad) can open:\n";
			for (auto& a : LanAddresses()) {
				text += "    " + a + "\n";
			}
			text += "\n";
		}
		text += "Press OK to stop it.";
		MessageBoxA(nullptr, text.c_str(), "Snapshot Live", MB_ICONINFORMATION | MB_TOPMOST);
	}
	ReleaseMutex(mutex);
	return 0;
}
