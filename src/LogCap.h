#pragma once
// Snapshot 9: the watch logs (CombatWatch.log, GhostWatch.log) are kept under a size cap. When a log grows past
// kMax, its oldest lines are dropped and the newest kKeep bytes kept (cut at a line start), with a note at the top,
// so a long-running setup keeps the recent history instead of growing without end.

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <Windows.h>

namespace LogCap
{
	inline constexpr std::uintmax_t kMax = 8ull * 1024 * 1024;   // a log is trimmed when it grows past this
	inline constexpr std::uintmax_t kKeep = 4ull * 1024 * 1024;  // ... to its newest this much

	// One capped log: call Opened() after opening a_out for append, Wrote() after each write (with the bytes written).
	// The caller holds the log's lock.
	struct Log
	{
		std::filesystem::path path;
		std::uintmax_t        size = 0;

		void Opened()
		{
			std::error_code ec;
			size = std::filesystem::file_size(path, ec);
			if (ec) {
				size = 0;
			}
		}

		void Wrote(std::ofstream& a_out, std::size_t a_bytes)
		{
			size += a_bytes;
			if (size > kMax) {
				Trim(a_out);
			}
		}

		void Trim(std::ofstream& a_out)
		{
			a_out.flush();
			a_out.close();
			std::error_code ec;
			const auto      total = std::filesystem::file_size(path, ec);
			std::string     tail;
			if (!ec && total > kKeep) {
				std::ifstream in(path, std::ios::binary);
				in.seekg(static_cast<std::streamoff>(total - kKeep));
				tail.resize(static_cast<std::size_t>(kKeep));
				in.read(tail.data(), static_cast<std::streamsize>(kKeep));
				tail.resize(static_cast<std::size_t>(in.gcount()));
				if (const auto nl = tail.find('\n'); nl != std::string::npos) {
					tail.erase(0, nl + 1);
				}
				SYSTEMTIME t{};
				GetLocalTime(&t);
				std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
				out << std::format("[{:04}-{:02}-{:02} {:02}:{:02}:{:02}] older lines were dropped here: this log is kept under {} MB, newest lines kept\n\n",
					t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, kMax / (1024 * 1024));
				out << tail;
			}
			a_out.open(path, std::ios::out | std::ios::app | std::ios::binary);
			Opened();
		}
	};
}
