// Snapshot 4 - HTML version of a snapshot report (see Html.h).

#include "Html.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace Html
{
	namespace
	{
		// ---------------------------------------------------------------- text helpers
		std::string Esc(std::string_view a_text)
		{
			std::string out;
			out.reserve(a_text.size() + 16);
			for (const char c : a_text) {
				switch (c) {
				case '&':
					out += "&amp;";
					break;
				case '<':
					out += "&lt;";
					break;
				case '>':
					out += "&gt;";
					break;
				case '"':
					out += "&quot;";
					break;
				default:
					out += c;
				}
			}
			return out;
		}

		std::string Trim(std::string_view a_text)
		{
			const auto b = a_text.find_first_not_of(' ');
			if (b == std::string_view::npos) {
				return {};
			}
			const auto e = a_text.find_last_not_of(' ');
			return std::string(a_text.substr(b, e - b + 1));
		}

		int IndentOf(const std::string& a_line)
		{
			const auto p = a_line.find_first_not_of(' ');
			return p == std::string::npos ? 0 : static_cast<int>(p);
		}

		bool IsRule(const std::string& a_line, char a_c)
		{
			return a_line.size() >= 20 && a_line.find_first_not_of(a_c) == std::string::npos;
		}

		bool StartsWith(std::string_view a_text, std::string_view a_prefix) { return a_text.substr(0, a_prefix.size()) == a_prefix; }
		bool Contains(std::string_view a_text, std::string_view a_part) { return a_text.find(a_part) != std::string_view::npos; }

		// columns separated by runs of 2+ spaces
		std::vector<std::string> Columns(const std::string& a_text)
		{
			std::vector<std::string> out;
			std::size_t              i = 0;
			while (i < a_text.size()) {
				auto gap = a_text.find("  ", i);
				if (gap == std::string::npos) {
					out.push_back(Trim(std::string_view(a_text).substr(i)));
					break;
				}
				out.push_back(Trim(std::string_view(a_text).substr(i, gap - i)));
				i = a_text.find_first_not_of(' ', gap);
				if (i == std::string::npos) {
					break;
				}
			}
			std::erase_if(out, [](const std::string& s) { return s.empty(); });
			return out;
		}

		// "key      value" -> key, value (key short, made of words)
		bool SplitKey(const std::string& a_text, std::string& a_key, std::string& a_value)
		{
			const auto gap = a_text.find("  ");
			if (gap == std::string::npos || gap == 0 || gap > 24) {
				return false;
			}
			a_key = a_text.substr(0, gap);
			a_value = Trim(std::string_view(a_text).substr(gap));
			return !a_value.empty() && a_key.find('"') == std::string::npos;
		}

		bool IsWarning(std::string_view a_text)
		{
			return Contains(a_text, "<--") || Contains(a_text, "OFF THE GROUND") || Contains(a_text, "NOT THE ACTOR") || Contains(a_text, "NOTHING REGISTERED");
		}

		// "a true | b false | c 3" -> chips; "true" chips are highlighted
		std::string Chips(const std::string& a_value)
		{
			if (!Contains(a_value, " | ")) {
				return IsWarning(a_value) ? "<span class=\"warn\">" + Esc(a_value) + "</span>" : Esc(a_value);
			}
			std::string out;
			std::size_t i = 0;
			while (i <= a_value.size()) {
				auto       bar = a_value.find(" | ", i);
				const auto part = Trim(std::string_view(a_value).substr(i, bar == std::string::npos ? std::string::npos : bar - i));
				if (!part.empty()) {
					std::string cls = "chip";
					if (part.size() > 5 && part.ends_with(" true")) {
						cls += " on";
					}
					if (IsWarning(part)) {
						cls += " bad";
					}
					out += "<span class=\"" + cls + "\">" + Esc(part) + "</span>";
				}
				if (bar == std::string::npos) {
					break;
				}
				i = bar + 3;
			}
			return out;
		}

		// percent-encode a relative path for an href
		std::string Href(const fs::path& a_rel)
		{
			const auto  u8 = a_rel.generic_u8string();
			std::string out;
			for (const auto ch : u8) {
				const auto c = static_cast<unsigned char>(ch);
				if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
					out += static_cast<char>(c);
				} else {
					out += std::format("%{:02X}", c);
				}
			}
			return out;
		}

		std::string U8(const fs::path& a_path)
		{
			const auto u8 = a_path.u8string();
			return std::string(u8.begin(), u8.end());
		}

		std::string Size(std::uintmax_t a_bytes)
		{
			if (a_bytes >= 1024ull * 1024) {
				return std::format("{:.1f} MB", a_bytes / (1024.0 * 1024.0));
			}
			if (a_bytes >= 1024) {
				return std::format("{:.0f} KB", a_bytes / 1024.0);
			}
			return std::format("{} bytes", a_bytes);
		}

		// ---------------------------------------------------------------- parsed report
		struct Entry
		{
			std::string              title;
			std::vector<std::string> body;
			int                      id = 0;
		};

		struct Section
		{
			std::string              title;  // as in the report
			std::string              name;   // short name for the sidebar
			std::string              group;  // sidebar group
			std::string              id;
			std::vector<Entry>       entries;
			std::vector<std::string> flat;   // indented lines that belong to no entry (tables such as the load order)
			std::vector<std::string> notes;  // entries without body (e.g. "12 NPCs listed")
		};

		void Classify(Section& a_s)
		{
			const auto& t = a_s.title;
			struct Map
			{
				const char* prefix;
				const char* name;
				const char* group;
			};
			static const Map maps[] = {
				{ "PLAYER", "Player", "Characters" },
				{ "FOLLOWERS", "Followers", "Characters" },
				{ "NPCs IN THE SAME", "Nearby NPCs", "Characters" },
				{ "NPCs WITHIN", "Nearby NPCs", "Characters" },
				{ "EVERY NPC", "All NPCs in memory", "Characters" },
				{ "SCENES NEAR YOU", "Scenes near you", "Quests" },
				{ "RUNNING QUESTS", "Running quests", "Quests" },
				{ "COMPLETED QUESTS", "Completed quests", "Quests" },
				{ "GLOBAL VARIABLES", "Global variables", "Game data" },
				{ "LOAD ORDER", "Load order", "Setup" },
				{ "SKSE PLUGINS", "SKSE plugins", "Setup" },
				{ "UNDONE MOD CHANGES", "Undone mod changes", "Setup" },
				{ "LAST SESSION", "Last session", "Setup" },
			};
			for (auto& m : maps) {
				if (StartsWith(t, m.prefix)) {
					a_s.name = m.name;
					a_s.group = m.group;
					return;
				}
			}
			a_s.name = t;
			a_s.group = "Other";
		}

		struct Report
		{
			std::vector<std::string> preamble;
			std::vector<Section>     sections;
		};

		bool Parse(const fs::path& a_file, Report& a_out)
		{
			std::ifstream in(a_file, std::ios::binary);
			if (!in) {
				return false;
			}
			std::vector<std::string> lines;
			std::string              line;
			while (std::getline(in, line)) {
				if (!line.empty() && line.back() == '\r') {
					line.pop_back();
				}
				lines.push_back(std::move(line));
			}
			Section* cur = nullptr;
			Entry*   entry = nullptr;
			int      nextId = 1;
			for (std::size_t i = 0; i < lines.size(); ++i) {
				const auto& l = lines[i];
				if (IsRule(l, '=') && i + 2 < lines.size() && IsRule(lines[i + 2], '=')) {
					a_out.sections.emplace_back();
					cur = &a_out.sections.back();
					cur->title = lines[i + 1];
					cur->id = std::format("s{}", a_out.sections.size());
					Classify(*cur);
					entry = nullptr;
					i += 2;
					continue;
				}
				if (Trim(l).empty() || l == "(end of report)") {
					continue;
				}
				if (!cur) {
					a_out.preamble.push_back(l);
					continue;
				}
				if (IsRule(l, '-')) {
					entry = nullptr;
					continue;
				}
				if (IndentOf(l) == 0) {
					cur->entries.push_back({ l, {}, nextId++ });
					entry = &cur->entries.back();
					continue;
				}
				if (entry) {
					entry->body.push_back(l);
				} else {
					cur->flat.push_back(l);
				}
			}
			// entries with no body are notes ("12 NPCs listed")
			for (auto& s : a_out.sections) {
				for (auto it = s.entries.begin(); it != s.entries.end();) {
					if (it->body.empty()) {
						s.notes.push_back(it->title);
						it = s.entries.erase(it);
					} else {
						++it;
					}
				}
			}
			return true;
		}

		// ---------------------------------------------------------------- rendering
		// entry title: "Name" ref 00012345 <Plugin.esp>  base ...  ->  <b>Name</b> <muted>rest</muted>
		std::string TitleHtml(const std::string& a_title)
		{
			std::string_view t = a_title;
			std::string      prefix;
			if (StartsWith(t, "QUEST ")) {
				t.remove_prefix(6);
			}
			if (!t.empty() && t[0] == '"') {
				const auto close = t.find('"', 1);
				if (close != std::string_view::npos) {
					auto name = std::string(t.substr(1, close - 1));
					if (name.empty()) {
						name = "(no name)";
					}
					return "<b>" + Esc(name) + "</b> <span class=\"m\">" + Esc(Trim(t.substr(close + 1))) + "</span>";
				}
			}
			return "<b>" + Esc(a_title) + "</b>";
		}

		void StatsTable(std::string& o, const std::vector<std::string>& a_items)
		{
			o += "<table class=\"stats\"><tr><th>Actor value</th><th>Current</th><th>Base</th><th>Permanent</th></tr>";
			for (auto& it : a_items) {
				// name (may contain spaces) followed by three numbers
				std::vector<std::string> words;
				std::string              t = Trim(it);
				std::size_t              end = t.size();
				std::string              nums[3];
				int                      got = 0;
				while (got < 3 && end > 0) {
					const auto sp = t.find_last_of(' ', end - 1);
					const auto start = sp == std::string::npos ? 0 : sp + 1;
					nums[2 - got] = t.substr(start, end - start);
					++got;
					end = sp == std::string::npos ? 0 : t.find_last_not_of(' ', sp) + 1;
				}
				const auto name = Trim(std::string_view(t).substr(0, end));
				const bool changed = nums[0] != nums[1] || nums[1] != nums[2];
				o += std::format("<tr{}><td>{}</td><td>{}</td><td>{}</td><td>{}</td></tr>", changed ? " class=\"diff\"" : "", Esc(name), Esc(nums[0]), Esc(nums[1]), Esc(nums[2]));
			}
			o += "</table>";
		}

		void ItemsTable(std::string& o, const std::vector<std::string>& a_items)
		{
			o += "<table class=\"items\">";
			for (auto& it : a_items) {
				const auto cols = Columns(Trim(it));
				const bool warn = IsWarning(it);
				o += warn ? "<tr class=\"warnrow\">" : "<tr>";
				for (auto& c : cols) {
					o += "<td>" + Chips(c) + "</td>";
				}
				o += "</tr>";
			}
			o += "</table>";
		}

		void EntryBody(std::string& o, const Entry& a_e)
		{
			bool inKv = false;
			auto openKv = [&]() {
				if (!inKv) {
					o += "<table class=\"kv\">";
					inKv = true;
				}
			};
			auto closeKv = [&]() {
				if (inKv) {
					o += "</table>";
					inKv = false;
				}
			};
			const auto& b = a_e.body;
			for (std::size_t i = 0; i < b.size(); ++i) {
				const int  ind = IndentOf(b[i]);
				const auto t = Trim(b[i]);
				if (ind <= 3 && t.ends_with(':')) {
					// block: "  stats (current / base / permanent):" followed by deeper lines
					std::vector<std::string> items;
					while (i + 1 < b.size() && IndentOf(b[i + 1]) >= 4) {
						items.push_back(b[++i]);
					}
					closeKv();
					const auto head = t.substr(0, t.size() - 1);
					const bool stats = StartsWith(head, "stats");
					const bool open = !stats && !items.empty() && items.size() <= 40;
					o += std::format("<details class=\"blk\"{}><summary>{} <span class=\"n\">{}</span></summary>", open ? " open" : "", Esc(head), items.size());
					if (items.empty()) {
						o += "<div class=\"m pad\">(none)</div>";
					} else if (stats) {
						StatsTable(o, items);
					} else {
						ItemsTable(o, items);
					}
					o += "</details>";
					continue;
				}
				openKv();
				const bool  sub = ind >= 4;
				const bool  hl = StartsWith(t, "CURRENT PACKAGE");
				std::string cls = sub ? "sub" : "";
				if (hl) {
					cls += " hl";
				}
				if (IsWarning(t)) {
					cls += " warnrow";
				}
				o += cls.empty() ? "<tr>" : "<tr class=\"" + Trim(cls) + "\">";
				std::string key, value;
				if (hl) {
					o += "<th>current package</th><td>" + Esc(Trim(std::string_view(t).substr(15))) + "</td>";
				} else if (SplitKey(t, key, value)) {
					o += "<th>" + Esc(key) + "</th><td>" + Chips(value) + "</td>";
				} else if (const auto colon = t.find(": "); colon != std::string::npos && colon < 24 && t.find('"') > colon) {
					o += "<th>" + Esc(t.substr(0, colon)) + "</th><td>" + Chips(Trim(std::string_view(t).substr(colon + 2))) + "</td>";
				} else {
					o += "<td colspan=\"2\">" + Chips(t) + "</td>";
				}
				o += "</tr>";
			}
			closeKv();
		}

		void FlatTable(std::string& o, const std::vector<std::string>& a_lines)
		{
			o += "<table class=\"flat\">";
			for (auto& l : a_lines) {
				const auto t = Trim(l);
				if (StartsWith(t, "---") && t.ends_with("---")) {
					o += "<tr class=\"grp f\"><td colspan=\"6\">" + Esc(Trim(std::string_view(t).substr(3, t.size() - 6))) + "</td></tr>";
					continue;
				}
				o += "<tr class=\"f\">";
				for (auto& c : Columns(t)) {
					o += "<td>" + Esc(c) + "</td>";
				}
				o += "</tr>";
			}
			o += "</table>";
		}

		std::deque<std::string> Tail(const fs::path& a_file, std::size_t a_max, std::size_t& a_total)
		{
			std::deque<std::string> out;
			a_total = 0;
			std::ifstream in(a_file, std::ios::binary);
			std::string   line;
			while (std::getline(in, line)) {
				if (!line.empty() && line.back() == '\r') {
					line.pop_back();
				}
				out.push_back(std::move(line));
				++a_total;
				if (out.size() > a_max) {
					out.pop_front();
				}
			}
			return out;
		}

		const char* kCss = R"CSS(
:root{--bg:#f5f6f8;--panel:#fff;--text:#1d2129;--muted:#6b7280;--line:#e3e6eb;--accent:#2f6fde;--chip:#eef1f5;--on:#dcfce7;--onT:#166534;--bad:#fee2e2;--badT:#991b1b;--hl:#fff7d6}
@media (prefers-color-scheme:dark){:root{--bg:#15171b;--panel:#1d2026;--text:#e6e8eb;--muted:#9aa1ab;--line:#2d313a;--accent:#6ea0ff;--chip:#2a2e36;--on:#15381f;--onT:#86efac;--bad:#3f1d1d;--badT:#fca5a5;--hl:#3a3415}}
*{box-sizing:border-box}body{margin:0;font:14px/1.45 system-ui,Segoe UI,sans-serif;background:var(--bg);color:var(--text)}
header{position:sticky;top:0;z-index:5;display:flex;gap:12px;align-items:center;padding:10px 16px;background:var(--panel);border-bottom:1px solid var(--line)}
header h1{font-size:17px;margin:0;white-space:nowrap}header .m{white-space:nowrap}
#q{flex:1;max-width:520px;padding:7px 10px;border:1px solid var(--line);border-radius:6px;background:var(--bg);color:var(--text);font-size:14px}
.wrap{display:flex;min-height:calc(100vh - 52px)}
nav{width:230px;flex:none;padding:12px 8px;border-right:1px solid var(--line);background:var(--panel);position:sticky;top:52px;height:calc(100vh - 52px);overflow:auto}
nav .g{font-size:11px;text-transform:uppercase;letter-spacing:.06em;color:var(--muted);margin:14px 8px 4px}
nav a{display:flex;justify-content:space-between;padding:5px 8px;border-radius:5px;color:var(--text);text-decoration:none;cursor:pointer}
nav a:hover{background:var(--chip)}nav a.act{background:var(--accent);color:#fff}nav a .c{color:inherit;opacity:.7;font-size:12px}
main{flex:1;min-width:0;padding:16px 20px 60px}
section h2{margin:0 0 4px;font-size:18px}section .sub2{color:var(--muted);margin-bottom:10px}
.tools{margin:8px 0 12px;display:flex;gap:8px}.tools button{padding:4px 10px;border:1px solid var(--line);border-radius:5px;background:var(--panel);color:var(--text);cursor:pointer}
details.e{background:var(--panel);border:1px solid var(--line);border-radius:7px;margin:6px 0}
details.e>summary{padding:7px 10px;cursor:pointer}details.e[open]>summary{border-bottom:1px solid var(--line)}
details.e .in{padding:8px 10px}
.m{color:var(--muted)}.pad{padding:4px 8px}.n{color:var(--muted);font-size:12px}
details.blk{margin:6px 0}details.blk>summary{cursor:pointer;font-weight:600;padding:3px 0}
table{border-collapse:collapse;width:100%}td,th{padding:3px 8px;vertical-align:top;text-align:left;border-bottom:1px solid var(--line)}
table.kv th{width:150px;color:var(--muted);font-weight:500;white-space:nowrap}
table.kv tr.sub td,table.kv tr.sub th{padding-left:24px;font-size:13px}
table.stats{max-width:720px}table.stats td:not(:first-child),table.stats th:not(:first-child){text-align:right;font-family:Consolas,monospace}
table.stats tr.diff td{background:var(--hl)}
table.items td,table.flat td{font-family:Consolas,monospace;font-size:13px}
tr.grp td{font-weight:600;background:var(--chip);font-family:system-ui}
tr.hl td,tr.hl th{background:var(--hl);font-weight:600}tr.warnrow td,tr.warnrow th{background:var(--bad);color:var(--badT)}
.chip{display:inline-block;margin:1px 3px 1px 0;padding:0 6px;border-radius:9px;background:var(--chip);font-size:12.5px}
.chip.on{background:var(--on);color:var(--onT)}.chip.bad,.warn{background:var(--bad);color:var(--badT)}
.cards{display:grid;grid-template-columns:repeat(auto-fill,minmax(170px,1fr));gap:10px;margin:10px 0 16px}
.card{background:var(--panel);border:1px solid var(--line);border-radius:8px;padding:10px 12px;cursor:pointer}
.card .v{font-size:22px;font-weight:600}.card .l{color:var(--muted);font-size:12.5px}
.box{background:var(--panel);border:1px solid var(--line);border-radius:8px;padding:10px 12px;margin:10px 0}
.box h3{margin:0 0 6px;font-size:15px}
.alert{padding:3px 0;border-bottom:1px solid var(--line)}.alert a{color:var(--accent);cursor:pointer}
pre{margin:0;padding:8px;font:12.5px/1.4 Consolas,monospace;white-space:pre-wrap;word-break:break-all;max-height:600px;overflow:auto;background:var(--bg);border-radius:5px}
a{color:var(--accent)}[hidden]{display:none!important}
)CSS";

		const char* kJs = R"JS(
const secs=[...document.querySelectorAll('main>section')],links=[...document.querySelectorAll('nav a[data-s]')];
function show(id){secs.forEach(s=>s.hidden=s.id!==id);links.forEach(a=>a.classList.toggle('act',a.dataset.s===id));window.scrollTo(0,0);}
links.forEach(a=>a.onclick=()=>show(a.dataset.s));
document.querySelectorAll('[data-go]').forEach(c=>c.onclick=()=>show(c.dataset.go));
document.querySelectorAll('[data-entry]').forEach(a=>a.onclick=()=>{const e=document.getElementById(a.dataset.entry);if(!e)return;show(e.closest('section').id);e.open=true;e.scrollIntoView({block:'start'});});
function all(sec,open){sec.querySelectorAll('details.e').forEach(d=>{if(!d.hidden)d.open=open;});}
document.querySelectorAll('[data-open]').forEach(b=>b.onclick=()=>all(b.closest('section'),b.dataset.open==='1'));
let items=null,timer=0;
function index(){items=[];secs.forEach(s=>{s.querySelectorAll('details.e,tr.f,.logline').forEach(el=>items.push({el,s:s.id,t:el.textContent.toLowerCase()}));});}
function search(){const q=document.getElementById('q').value.trim().toLowerCase();if(!items)index();const cnt={};
items.forEach(i=>{const hit=!q||i.t.includes(q);i.el.hidden=!hit;if(hit)cnt[i.s]=(cnt[i.s]||0)+1;});
links.forEach(a=>{const b=a.querySelector('.c');if(!b)return;if(!b.dataset.base)b.dataset.base=b.textContent;b.textContent=q?(cnt[a.dataset.s]||0):b.dataset.base;});
if(q){const cur=secs.find(s=>!s.hidden);if(!cur||!cnt[cur.id]){const first=links.find(a=>cnt[a.dataset.s]);if(first)show(first.dataset.s);}}}
document.getElementById('q').addEventListener('input',()=>{clearTimeout(timer);timer=setTimeout(search,200);});
show('overview');
)JS";

		std::string FindLine(const Section* a_s, std::string_view a_key)
		{
			if (!a_s || a_s->entries.empty()) {
				return {};
			}
			for (auto& l : a_s->entries.front().body) {
				std::string k, v;
				if (IndentOf(l) <= 3 && SplitKey(Trim(l), k, v) && k == a_key) {
					return v;
				}
			}
			return {};
		}
	}

	fs::path Build(const fs::path& a_dir)
	{
		Report r;
		if (!Parse(a_dir / "Snapshot report.txt", r)) {
			return {};
		}
		auto find = [&](std::string_view a_name) -> const Section* {
			for (auto& s : r.sections) {
				if (s.name == a_name) {
					return &s;
				}
			}
			return nullptr;
		};
		auto count = [](const Section& s) { return s.entries.empty() ? s.flat.size() : s.entries.size(); };

		std::string o;
		o.reserve(4u << 20);
		const std::string title = r.preamble.empty() ? "Snapshot report" : r.preamble.front();
		std::string       taken;
		for (auto& p : r.preamble) {
			if (StartsWith(p, "Taken ")) {
				taken = p.substr(6);
			}
		}
		o += "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>" + Esc(title) +
		     "</title><style>" + kCss + "</style></head><body>";
		o += "<header><h1>" + Esc(title) + "</h1><input id=\"q\" type=\"search\" placeholder=\"Search everything (name, form id, plugin, quest...)\" autocomplete=\"off\"><span class=\"m\">" +
		     Esc(taken) + "</span></header><div class=\"wrap\"><nav>";

		// ---- sidebar
		o += "<a data-s=\"overview\">Overview</a>";
		const char* const groups[] = { "Characters", "Quests", "Game data", "Setup", "Other" };
		for (auto g : groups) {
			bool header = false;
			for (auto& s : r.sections) {
				if (s.group != g) {
					continue;
				}
				if (!header) {
					o += std::format("<div class=\"g\">{}</div>", g);
					header = true;
				}
				o += std::format("<a data-s=\"{}\">{}<span class=\"c\">{}</span></a>", s.id, Esc(s.name), count(s));
			}
		}
		o += "<div class=\"g\">Logs and files</div><a data-s=\"watch\">Watch logs</a><a data-s=\"files\">Files collected</a></nav><main>";

		// ---- overview
		o += "<section id=\"overview\"><h2>Overview</h2><div class=\"sub2\">What was going on in the game when this snapshot was taken. Pick a page on the left, or search above.</div>";
		o += "<div class=\"box\"><table class=\"kv\">";
		for (std::size_t i = 1; i < r.preamble.size(); ++i) {
			const auto& p = r.preamble[i];
			const auto  colon = p.find(": ");
			if (colon != std::string::npos && colon < 24) {
				o += "<tr><th>" + Esc(p.substr(0, colon)) + "</th><td>" + Esc(p.substr(colon + 2)) + "</td></tr>";
			} else {
				o += "<tr><td colspan=\"2\">" + Esc(p) + "</td></tr>";
			}
		}
		if (const auto player = find("Player"); player && !player->entries.empty()) {
			o += "<tr><th>Player</th><td>" + TitleHtml(player->entries.front().title) + "</td></tr>";
			for (auto k : { "race", "position", "where" }) {
				if (const auto v = FindLine(player, k); !v.empty()) {
					o += "<tr><th>" + std::string(k) + "</th><td>" + Esc(v) + "</td></tr>";
				}
			}
		}
		o += "</table></div><div class=\"cards\">";
		for (auto& s : r.sections) {
			if (s.name == "Player") {
				continue;
			}
			o += std::format("<div class=\"card\" data-go=\"{}\"><div class=\"v\">{}</div><div class=\"l\">{}</div></div>", s.id, count(s), Esc(s.name));
		}
		o += "</div>";
		// warnings found anywhere
		std::vector<std::pair<const Entry*, std::string>> alerts;
		for (auto& s : r.sections) {
			for (auto& e : s.entries) {
				for (auto& l : e.body) {
					if (IsWarning(l)) {
						alerts.emplace_back(&e, Trim(l));
					}
				}
				if (s.name == "Player" || s.name == "Followers") {
					for (auto& l : e.body) {
						if (Contains(l, "| ghost true")) {
							alerts.emplace_back(&e, "ghost (invulnerable) flag is set");
						}
					}
				}
			}
		}
		o += std::format("<div class=\"box\"><h3>Things worth a look ({})</h3>", alerts.size());
		if (alerts.empty()) {
			o += "<div class=\"m\">Nothing flagged: no floating NPCs, no face data mismatch, no ghost flag on you or your followers.</div>";
		}
		for (std::size_t i = 0; i < alerts.size() && i < 100; ++i) {
			o += std::format("<div class=\"alert\"><a data-entry=\"e{}\">{}</a> &mdash; {}</div>", alerts[i].first->id, TitleHtml(alerts[i].first->title), Esc(alerts[i].second));
		}
		if (alerts.size() > 100) {
			o += std::format("<div class=\"m\">... and {} more (search for &quot;&lt;--&quot;)</div>", alerts.size() - 100);
		}
		o += "</div></section>";

		// ---- report sections
		for (auto& s : r.sections) {
			o += std::format("<section id=\"{}\" hidden><h2>{}</h2><div class=\"sub2\">{}</div>", s.id, Esc(s.name), Esc(s.title));
			for (auto& n : s.notes) {
				o += "<div class=\"m\">" + Esc(n) + "</div>";
			}
			if (!s.entries.empty()) {
				o += "<div class=\"tools\"><button data-open=\"1\">Open all</button><button data-open=\"0\">Close all</button></div>";
				const bool openFirst = s.name == "Player";
				for (auto& e : s.entries) {
					o += std::format("<details class=\"e\" id=\"e{}\"{}><summary>{}</summary><div class=\"in\">", e.id, openFirst ? " open" : "", TitleHtml(e.title));
					EntryBody(o, e);
					o += "</div></details>";
				}
			}
			if (!s.flat.empty()) {
				FlatTable(o, s.flat);
			}
			if (s.entries.empty() && s.flat.empty()) {
				o += "<div class=\"m\">(none)</div>";
			}
			o += "</section>";
		}

		// ---- watch logs (tail of each)
		o += "<section id=\"watch\" hidden><h2>Watch logs</h2><div class=\"sub2\">The newest lines of Snapshot's own logs. The whole files are in Files collected.</div>";
		struct WatchLog
		{
			const char* file;
			const char* what;
		};
		static const WatchLog logs[] = {
			{ "GhostWatch.log", "GhostWatch: the moment any actor became a ghost (invulnerable), with its active magic effects" },
			{ "CombatWatch.log", "CombatWatch: combat start / end, hits landed and taken, global variable changes (only written while CombatWatch is on)" },
			{ "ProgressJournal.txt", "Progress Journal: every change of progress, with save and load checkpoints" },
		};
		bool anyLog = false;
		for (auto& l : logs) {
			const auto  path = a_dir / "Logs" / "Snapshot" / l.file;
			std::size_t total = 0;
			auto        tail = Tail(path, 1500, total);
			if (total == 0) {
				continue;
			}
			anyLog = true;
			o += std::format("<details class=\"e\"><summary><b>{}</b> <span class=\"m\">{} lines{} &mdash; {}</span></summary><div class=\"in\"><pre>", l.file, total,
				total > tail.size() ? std::format(", newest {} shown", tail.size()) : "", l.what);
			for (auto& line : tail) {
				o += "<span class=\"logline\">" + Esc(line) + "\n</span>";
			}
			o += "</pre></div></details>";
		}
		if (!anyLog) {
			o += "<div class=\"m\">No GhostWatch, CombatWatch or Progress Journal log was found.</div>";
		}
		o += "</section>";

		// ---- files collected
		o += "<section id=\"files\" hidden><h2>Files collected</h2><div class=\"sub2\">Everything copied into this snapshot folder. Click a file to open it.</div>";
		o += "<div class=\"box\">Folder: <code>" + Esc(U8(a_dir)) + "</code></div>";
		for (auto top : { "Saves", "Logs" }) {
			std::vector<std::pair<fs::path, std::uintmax_t>> files;
			std::error_code                                  ec;
			for (auto it = fs::recursive_directory_iterator(a_dir / top, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
				if (it->is_regular_file(ec)) {
					files.emplace_back(fs::relative(it->path(), a_dir, ec), it->file_size(ec));
				}
			}
			std::sort(files.begin(), files.end());
			o += std::format("<details class=\"e\"{}><summary><b>{}</b> <span class=\"n\">{} files</span></summary><div class=\"in\"><table class=\"flat\">", std::string_view(top) == "Saves" ? " open" : "", top,
				files.size());
			for (auto& [rel, size] : files) {
				o += "<tr class=\"f\"><td><a href=\"" + Href(rel) + "\">" + Esc(U8(rel)) + "</a></td><td>" + Size(size) + "</td></tr>";
			}
			o += "</table></div></details>";
		}
		o += "</section>";

		o += "</main></div><script>";
		o += kJs;
		o += "</script></body></html>";

		const auto    out = a_dir / "Snapshot report.html";
		std::ofstream f(out, std::ios::binary | std::ios::trunc);
		if (!f) {
			return {};
		}
		f.write(o.data(), static_cast<std::streamsize>(o.size()));
		return f ? out : fs::path{};
	}
}
