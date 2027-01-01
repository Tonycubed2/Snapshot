#include "Sound.h"
#include "LogCap.h"
#include <Windows.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <propsys.h>
#include <map>

namespace
{
	using Lines = std::vector<std::string>;

	// own GUIDs: no extra libraries
	constexpr GUID kEnumClsid{ 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
	constexpr GUID kEnumIid{ 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
	constexpr GUID kSessMgr2{ 0x77AA99A0, 0x1BD6, 0x484F, { 0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F } };
	constexpr GUID kSessCtl2{ 0xBFB7FF88, 0x7239, 0x4FC9, { 0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D } };
	constexpr GUID kSimpleVol{ 0x87CE5498, 0x68D6, 0x44E5, { 0x92, 0x15, 0x6D, 0xA4, 0x7E, 0xF8, 0x83, 0xD8 } };
	constexpr GUID kMeter{ 0xC02216F6, 0x8C67, 0x4B5B, { 0x9D, 0x00, 0xD0, 0x08, 0xE7, 0x3E, 0x00, 0x64 } };
	constexpr GUID kEndVol{ 0x5CDF2C82, 0x841E, 0x4546, { 0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A } };
	constexpr PROPERTYKEY kName{ { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14 };
	constexpr PROPERTYKEY kFormat{ { 0xF19F064D, 0x082C, 0x4E27, { 0xBC, 0x73, 0x68, 0x82, 0xA1, 0xBB, 0x8E, 0x4C } }, 0 };

	template <class T>
	struct Com
	{
		T* p = nullptr;
		Com() = default;
		Com(const Com&) = delete;
		Com& operator=(const Com&) = delete;
		Com(Com&& o) noexcept : p(std::exchange(o.p, nullptr)) {}
		Com& operator=(Com&& o) noexcept
		{
			std::swap(p, o.p);
			return *this;
		}
		~Com()
		{
			if (p) {
				p->Release();
			}
		}
		T*    operator->() const { return p; }
		explicit operator bool() const { return p != nullptr; }
		void** out() { return reinterpret_cast<void**>(&p); }
	};

	bool Finite(float a_v) { return (std::bit_cast<std::uint32_t>(a_v) & 0x7F800000u) != 0x7F800000u; }
	std::string Num(float a_v) { return Finite(a_v) ? std::format("{:.2f}", a_v) : std::string("NOT A NUMBER <--"); }

	std::string Utf8(const wchar_t* a_w)
	{
		if (!a_w || !*a_w) {
			return {};
		}
		const int   n = WideCharToMultiByte(CP_UTF8, 0, a_w, -1, nullptr, 0, nullptr, nullptr);
		std::string s(n > 0 ? n - 1 : 0, '\0');
		if (n > 1) {
			WideCharToMultiByte(CP_UTF8, 0, a_w, -1, s.data(), n, nullptr, nullptr);
		}
		return s;
	}

	std::string ExeOf(DWORD a_pid)
	{
		if (a_pid == 0) {
			return "Windows system sounds";
		}
		std::string r = std::format("process {}", a_pid);
		if (const HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, a_pid)) {
			wchar_t path[MAX_PATH]{};
			DWORD   n = MAX_PATH;
			if (QueryFullProcessImageNameW(h, 0, path, &n)) {
				const wchar_t* name = std::wcsrchr(path, L'\\');
				r = Utf8(name ? name + 1 : path);
			}
			CloseHandle(h);
		}
		return r;
	}

	struct Session
	{
		DWORD                       pid = 0;
		int                         state = 0;  // 0 inactive, 1 active, 2 expired
		float                       volume = -1.0f;
		BOOL                        mute = FALSE;
		Com<IAudioMeterInformation> meter;
	};
	struct Device
	{
		std::string          id;
		std::string          name;
		std::string          format;
		bool                 isDefault = false;
		bool                 isDefaultComm = false;
		float                volume = -1.0f;
		BOOL                 mute = FALSE;
		std::vector<Session> sessions;
	};

	std::string DefaultId(IMMDeviceEnumerator* a_enum, ERole a_role)
	{
		Com<IMMDevice> d;
		if (FAILED(a_enum->GetDefaultAudioEndpoint(eRender, a_role, &d.p)) || !d) {
			return {};
		}
		LPWSTR      id = nullptr;
		std::string r;
		if (SUCCEEDED(d->GetId(&id)) && id) {
			r = Utf8(id);
			CoTaskMemFree(id);
		}
		return r;
	}

	// COM must be initialised on the calling thread.
	std::vector<Device> Devices()
	{
		std::vector<Device>      out;
		Com<IMMDeviceEnumerator> en;
		if (FAILED(CoCreateInstance(kEnumClsid, nullptr, CLSCTX_ALL, kEnumIid, en.out())) || !en) {
			return out;
		}
		const auto               def = DefaultId(en.p, eConsole);
		const auto               comm = DefaultId(en.p, eCommunications);
		Com<IMMDeviceCollection> col;
		if (FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col.p)) || !col) {
			return out;
		}
		UINT count = 0;
		col->GetCount(&count);
		for (UINT i = 0; i < count; ++i) {
			Com<IMMDevice> dev;
			if (FAILED(col->Item(i, &dev.p)) || !dev) {
				continue;
			}
			Device d;
			LPWSTR id = nullptr;
			if (SUCCEEDED(dev->GetId(&id)) && id) {
				d.id = Utf8(id);
				CoTaskMemFree(id);
			}
			d.isDefault = !def.empty() && d.id == def;
			d.isDefaultComm = !comm.empty() && d.id == comm;
			Com<IPropertyStore> props;
			if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props.p)) && props) {
				PROPVARIANT v{};
				if (SUCCEEDED(props->GetValue(kName, &v)) && v.vt == VT_LPWSTR) {
					d.name = Utf8(v.pwszVal);
				}
				PropVariantClear(&v);
				PROPVARIANT f{};
				if (SUCCEEDED(props->GetValue(kFormat, &f)) && f.vt == VT_BLOB && f.blob.cbSize >= 16) {
					const auto w = reinterpret_cast<const WAVEFORMATEX*>(f.blob.pBlobData);
					d.format = std::format("{} Hz, {} channels, {} bit", static_cast<std::uint32_t>(w->nSamplesPerSec), static_cast<int>(w->nChannels), static_cast<int>(w->wBitsPerSample));
				}
				PropVariantClear(&f);
			}
			Com<IAudioEndpointVolume> vol;
			if (SUCCEEDED(dev->Activate(kEndVol, CLSCTX_ALL, nullptr, vol.out())) && vol) {
				vol->GetMasterVolumeLevelScalar(&d.volume);
				vol->GetMute(&d.mute);
			}
			Com<IAudioSessionManager2>    mgr;
			Com<IAudioSessionEnumerator> list;
			if (SUCCEEDED(dev->Activate(kSessMgr2, CLSCTX_ALL, nullptr, mgr.out())) && mgr && SUCCEEDED(mgr->GetSessionEnumerator(&list.p)) && list) {
				int n = 0;
				list->GetCount(&n);
				for (int k = 0; k < n; ++k) {
					Com<IAudioSessionControl>  c;
					Com<IAudioSessionControl2> c2;
					if (FAILED(list->GetSession(k, &c.p)) || !c || FAILED(c->QueryInterface(kSessCtl2, c2.out())) || !c2) {
						continue;
					}
					Session s;
					c2->GetProcessId(&s.pid);
					AudioSessionState st{};
					c->GetState(&st);
					s.state = static_cast<int>(st);
					Com<ISimpleAudioVolume> sv;
					if (SUCCEEDED(c->QueryInterface(kSimpleVol, sv.out())) && sv) {
						sv->GetMasterVolume(&s.volume);
						sv->GetMute(&s.mute);
					}
					c->QueryInterface(kMeter, s.meter.out());
					d.sessions.push_back(std::move(s));
				}
			}
			out.push_back(std::move(d));
		}
		return out;
	}

	struct Peaks
	{
		float lo = 2.0f;
		float hi = -1.0f;
		bool  bad = false;
		int   n = 0;
		void  Add(float a_v)
		{
			++n;
			if (!Finite(a_v)) {
				bad = true;
				return;
			}
			lo = (std::min)(lo, a_v);
			hi = (std::max)(hi, a_v);
		}
		bool Stuck() const { return n >= 4 && (bad || (hi >= 0.98f && hi - lo < 0.0005f)); }
		bool Silent() const { return n >= 4 && !bad && hi <= 0.00001f; }
	};

	// ---------------------------------------------------------------- report: Windows side
	void WindowsSide(Lines& o)
	{
		const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		{
			auto                  devs = Devices();
			const DWORD           me = GetCurrentProcessId();
			std::map<const Session*, Peaks> peaks;
			for (int i = 0; i < 20; ++i) {
				for (const auto& d : devs) {
					for (const auto& s : d.sessions) {
						float v = 0.0f;
						if (s.meter && s.state != 2 && SUCCEEDED(s.meter->GetPeakValue(&v))) {
							peaks[&s].Add(v);
						}
					}
				}
				Sleep(25);
			}
			o.push_back("WHERE THE SOUND GOES (Windows; levels measured for half a second)");
			if (devs.empty()) {
				o.push_back("  no playback device found  <--");
			}
			bool found = false;
			for (const auto& d : devs) {
				o.push_back(std::format("  {}{}{}   {}   volume {:.0f}%{}", d.name, d.isDefault ? "  [DEFAULT]" : "", d.isDefaultComm ? "  [default for calls]" : "", d.format, d.volume * 100.0f,
					d.mute ? "  MUTED  <--" : ""));
				for (const auto& s : d.sessions) {
					if (s.state == 2) {
						continue;
					}
					const bool  mine = s.pid == me;
					const auto& p = peaks[&s];
					std::string level = !p.n ? "level unknown" : p.bad ? std::string("level NOT A NUMBER") : std::format("level {:.3f} to {:.3f}", p.lo, p.hi);
					std::string note;
					if (mine) {
						found = true;
						if (p.Stuck()) {
							note = "  <-- BROKEN: the game's output stands still at full scale; a broken number is in the mix. Only a restart (or Sound Guard's repair) brings sound back";
						} else if (p.Silent()) {
							note = "  <-- the game sends silence";
						}
					}
					o.push_back(std::format("    {}{}: {}, volume {:.0f}%{}, {}{}", mine ? "THIS GAME  " : "", ExeOf(s.pid), s.state == 1 ? "playing" : "idle", s.volume * 100.0f, s.mute ? " MUTED  <--" : "",
						level, note));
				}
			}
			if (!found) {
				o.push_back("  the game has no line on any playback device  <--");
			}
		}
		if (SUCCEEDED(co)) {
			CoUninitialize();
		}
	}

	// ---------------------------------------------------------------- report: Skyrim's engine (read under __try: another thread owns it)
	struct Playing
	{
		std::uint32_t  id = 0;
		RE::BSResource::ID file{};
		std::uint32_t  flags = 0;
		float          volume = 0, distance = 0;
		float          pos[3]{};
		float          matrix[4]{};
		int            matrixN = 0;
		std::uint16_t  attStatic = 0, attDistance = 0;
		const void*    category = nullptr;
		std::uint32_t  owner = 0;
		char           node[64]{};
	};
	constexpr int kMaxPlaying = 512;

	__declspec(noinline) int CollectRaw(Playing* a_out)
	{
		const auto mgr = RE::BSAudioManager::GetSingleton();
		int        n = 0;
		for (const auto& e : mgr->activeSounds) {
			if (n >= kMaxPlaying) {
				break;
			}
			const auto s = static_cast<const RE::BSXAudio2GameSound*>(e.second);
			if (!s) {
				continue;
			}
			auto& p = a_out[n++];
			p.id = e.first;
			p.file = s->resourceID;
			p.flags = s->flags.underlying();
			p.volume = s->volume;
			p.distance = s->listenerDistance;
			p.pos[0] = s->emitter.Position.x;
			p.pos[1] = s->emitter.Position.y;
			p.pos[2] = s->emitter.Position.z;
			p.attStatic = s->staticAttenuation;
			p.attDistance = s->unk6A;
			p.category = s->category;
			const auto cells = s->dspSettings.SrcChannelCount * s->dspSettings.DstChannelCount;
			for (std::uint32_t i = 0; s->dspSettings.pMatrixCoefficients && i < cells && i < 4; ++i) {
				p.matrix[p.matrixN++] = s->dspSettings.pMatrixCoefficients[i];
			}
		}
		for (const auto& e : mgr->movingSounds) {
			for (int i = 0; i < n; ++i) {
				if (a_out[i].id != e.first || !e.second) {
					continue;
				}
				const RE::NiAVObject* o = e.second.get();
				const char*           name = o->name.c_str();
				for (int c = 0; name && name[c] && c < 63; ++c) {
					a_out[i].node[c] = name[c];
				}
				for (int up = 0; o && up < 64; ++up, o = o->parent) {
					if (const auto ref = o->GetUserData()) {
						a_out[i].owner = ref->formID;
						break;
					}
				}
			}
		}
		return n;
	}

	int Collect(Playing* a_out)
	{
		__try {
			return CollectRaw(a_out);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return -1;
		}
	}

	std::string FormName(const RE::TESForm* a_form)
	{
		if (!a_form) {
			return "none";
		}
		const auto file = a_form->GetFile(0);
		const auto edid = a_form->GetFormEditorID();
		return std::format("{} {:08X} <{}>", edid && *edid ? edid : "(no editor id)", a_form->GetFormID(), file ? std::string(file->GetFilename()) : std::string("?"));
	}

	std::string Key(const RE::BSResource::ID& a_id) { return std::string(reinterpret_cast<const char*>(&a_id), sizeof(a_id)); }

	void Engine(Lines& o)
	{
		o.push_back("");
		o.push_back("SKYRIM'S OWN AUDIO ENGINE");
		const auto mgr = RE::BSAudioManager::GetSingleton();
		if (!mgr) {
			o.push_back("  no audio manager  <--");
			return;
		}
		o.push_back(std::format("  manager: started {} | sound card opened {} | opening failed {} | switched off {} | master volume {}", mgr->flags.all(RE::BSAudioManager::Flags::ManagerInitialized),
			mgr->flags.all(RE::BSAudioManager::Flags::PlatformInitialized), mgr->flags.all(RE::BSAudioManager::Flags::PlatformInitFailed), mgr->flags.all(RE::BSAudioManager::Flags::RunDisabled), Num(mgr->masterVolume)));
		if (const auto a = RE::BSXAudio2GameSound::GetAudioImplementation()) {
			if (a->XAudio) {
				RE::XAUDIO2_PERFORMANCE_DATA pd{};
				a->XAudio->GetPerformanceData(&pd);
				o.push_back(std::format("  XAudio2: {} voices playing of {} | {} mixers | {} dropouts since start | {} KB", pd.ActiveSourceVoiceCount, pd.TotalSourceVoiceCount, pd.ActiveSubmixVoiceCount,
					pd.GlitchesSinceEngineStarted, pd.MemoryUsageInBytes / 1024));
			} else {
				o.push_back("  XAudio2: not running  <--");
			}
			if (a->masteringVoice) {
				RE::XAUDIO2_VOICE_DETAILS vd{};
				float                     v = 0.0f;
				a->masteringVoice->GetVoiceDetails(&vd);
				a->masteringVoice->GetVolume(&v);
				o.push_back(std::format("  final mix: volume {}, {} channels, {} Hz", Num(v), vd.InputChannels, vd.InputSampleRate));
			} else {
				o.push_back("  final mix: none  <--");
			}
			if (const auto l = a->audioListener) {
				const auto f = reinterpret_cast<const float*>(reinterpret_cast<const std::byte*>(l) + 0x40);
				o.push_back(std::format("  listener (the camera's ears): position {} {} {} | front {} {} {}", Num(f[6]), Num(f[7]), Num(f[8]), Num(f[0]), Num(f[1]), Num(f[2])));
			}
			if (REL::Module::IsAE()) {
				static REL::Relocation<RE::IXAudio2SubmixVoice**> rv{ REL::ID(410140) };
				if (const auto v = *rv) {
					float p[13]{};
					float vol = 0.0f;
					v->GetVolume(&vol);
					if (v->GetEffectParameters(0, p, sizeof(p)) >= 0) {
						o.push_back(std::format("  echo (reverb): volume {} | wet {} | room {} | reflections {} | reverb {} | decay {} s", Num(vol), Num(p[0]), Num(p[6]), Num(p[8]), Num(p[9]), Num(p[10])));
					}
				}
			}
		}
		if (const auto g = GetModuleHandleW(L"SoundGuard.dll")) {
			using Fn = void (*)(std::uint32_t*);
			if (const auto fn = reinterpret_cast<Fn>(GetProcAddress(g, "SoundGuard_GetCounts"))) {
				std::uint32_t c[3]{};
				fn(c);
				o.push_back(std::format("  Sound Guard: {} sounds with a broken position caught, {} broken values stopped, {} broken listener positions (details in SoundGuard.log)", c[0], c[1], c[2]));
			}
		} else {
			o.push_back("  Sound Guard: not installed");
		}
		for (const auto ini : { static_cast<RE::SettingCollectionList<RE::Setting>*>(RE::INISettingCollection::GetSingleton()), static_cast<RE::SettingCollectionList<RE::Setting>*>(RE::INIPrefSettingCollection::GetSingleton()) }) {
			std::string s;
			for (const auto set : ini->settings) {
				if (!set || !set->GetName()) {
					continue;
				}
				const std::string_view n = set->GetName();
				if (!n.ends_with(":Audio") && !n.ends_with(":AudioMenu")) {
					continue;
				}
				std::string v;
				switch (set->GetType()) {
				case RE::Setting::Type::kBool: v = set->GetBool() ? "1" : "0"; break;
				case RE::Setting::Type::kFloat: v = std::format("{:g}", set->GetFloat()); break;
				case RE::Setting::Type::kInteger: v = std::format("{}", set->GetInteger()); break;
				case RE::Setting::Type::kUnsignedInteger: v = std::format("{}", set->GetUnsignedInteger()); break;
				case RE::Setting::Type::kString: v = set->GetString() ? set->GetString() : ""; break;
				default: continue;
				}
				s += std::format("{}{}={}", s.empty() ? "" : " | ", n.substr(0, n.find(':')), v);
			}
			if (!s.empty()) {
				o.push_back("  ini: " + s);
			}
		}

		// ---- categories
		const auto dh = RE::TESDataHandler::GetSingleton();
		o.push_back("");
		o.push_back("SOUND CATEGORIES (volume a mod or the game's menu gave each group of sounds; 1.00 = full)");
		std::unordered_map<const void*, const RE::BGSSoundCategory*> cats;
		for (const auto c : dh->GetFormArray<RE::BGSSoundCategory>()) {
			if (!c) {
				continue;
			}
			cats[static_cast<const RE::BSISoundCategory*>(c)] = c;
			const bool low = !Finite(c->volumeMult) || c->volumeMult < 0.1f || !Finite(c->frequencyMult) || c->frequencyMult < 0.5f || c->frequencyMult > 2.0f || c->attenuation >= 2000;
			o.push_back(std::format("  {:<60} volume {} | pitch {} | turned down {:.1f} dB | in {}{}", FormName(c), Num(c->volumeMult), Num(c->frequencyMult), c->attenuation / 100.0f,
				c->parentCategory ? FormName(c->parentCategory) : "-", low ? "  <--" : ""));
		}

		// ---- playing now
		const auto list = std::make_unique<Playing[]>(kMaxPlaying);
		const int  n = Collect(list.get());
		o.push_back("");
		o.push_back(n < 0 ? std::string("SOUNDS PLAYING NOW: could not be read (the list was changing)") : std::format("SOUNDS PLAYING NOW ({})", n));
		if (n > 0) {
			std::unordered_map<std::string, const RE::TESForm*> names;
			for (const auto form : dh->GetFormArray<RE::BGSSoundDescriptorForm>()) {
				const auto def = form && form->soundDescriptor ? skyrim_cast<RE::BGSStandardSoundDef*>(form->soundDescriptor) : nullptr;
				if (def) {
					for (const auto& f : def->soundFiles) {
						names.emplace(Key(f), form);
					}
				}
			}
			for (int i = 0; i < n; ++i) {
				const auto& p = list[i];
				bool        bad = !Finite(p.pos[0]) || !Finite(p.pos[1]) || !Finite(p.pos[2]) || !Finite(p.volume);
				std::string m;
				for (int k = 0; k < p.matrixN; ++k) {
					bad = bad || !Finite(p.matrix[k]);
					m += (k ? " " : "") + Num(p.matrix[k]);
				}
				const auto nm = names.find(Key(p.file));
				const auto ct = cats.find(p.category);
				const auto ref = p.owner ? RE::TESForm::LookupByID<RE::TESObjectREFR>(p.owner) : nullptr;
				using F = RE::BSGameSound::Flags;
				o.push_back(std::format("  {} | {} | {}{} | volume {} | distance {} | turned down {:.1f} dB + {:.1f} dB by distance | speakers {}{}{}", nm != names.end() ? FormName(nm->second) : "voice line or a mod's own file",
					ct != cats.end() ? FormName(ct->second) : "no category", (p.flags & static_cast<std::uint32_t>(F::IsPlaying)) ? "playing" : "waiting",
					(p.flags & static_cast<std::uint32_t>(F::IsPaused)) ? " PAUSED" : "", Num(p.volume), Num(p.distance), p.attStatic / 100.0f, p.attDistance / 100.0f, m.empty() ? "-" : m,
					p.node[0] || ref ? std::format(" | on '{}' of {:08X} '{}'", p.node, p.owner, ref && ref->GetName() ? ref->GetName() : "") : "", bad ? "  <-- BROKEN NUMBER" : ""));
			}
		}
	}

	// ---------------------------------------------------------------- SoundWatch.log
	std::ofstream g_out;
	LogCap::Log   g_log;

	void Write(const std::string& a_text)
	{
		SYSTEMTIME t{};
		GetLocalTime(&t);
		const auto line = std::format("[{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}] {}\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, a_text);
		g_out << line;
		g_out.flush();
		g_log.Wrote(g_out, line.size());
	}

	void Watch(std::vector<const RE::BGSSoundCategory*> a_cats)
	{
		if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
			return;
		}
		Write("==== game started: watching the sound output ====");
		const DWORD                                            me = GetCurrentProcessId();
		std::string                                            lastRoute;
		std::unordered_map<const RE::BGSSoundCategory*, float> vol;
		float                                                  master = -1.0f;
		std::vector<Device>                                    devs;
		Peaks                                                  win;
		int                                                    tick = 0;
		int                                                    state = 0;  // 0 fine, 1 broken, 2 silent
		int                                                    silent = 0;
		for (;; ++tick) {
			if (tick % 20 == 0) {  // every 5 seconds: where the game's sound goes
				devs = Devices();
				std::string route;
				for (const auto& d : devs) {
					if (d.isDefault) {
						route += "default device: " + d.name + (d.mute ? " (MUTED)" : "") + std::format(" {:.0f}%", d.volume * 100.0f);
					}
				}
				for (const auto& d : devs) {
					for (const auto& s : d.sessions) {
						if (s.pid == me && s.state != 2) {
							route += std::format(" | the game plays on: {} at {:.0f}%{}", d.name, s.volume * 100.0f, s.mute ? " MUTED" : "");
						}
					}
				}
				if (route != lastRoute) {
					Write("ROUTE  " + route);
					lastRoute = route;
				}
			}
			for (const auto& d : devs) {
				for (const auto& s : d.sessions) {
					float v = 0.0f;
					if (s.pid == me && s.meter && SUCCEEDED(s.meter->GetPeakValue(&v))) {
						win.Add(v);
					}
				}
			}
			if (tick % 8 == 7) {  // every 2 seconds
				const bool quiet = win.Silent();
				silent = quiet ? silent + 1 : 0;
				const int now = win.Stuck() ? 1 : silent >= 8 ? 2 : (quiet && state == 2) ? 2 : 0;
				if (now != state) {
					Write(now == 1 ? std::string("SOUND BROKEN  the game's output stands still at full scale or is not a number: a broken number got into the mix") :
					      now == 2 ? std::string("SILENT  the game has sent no sound for 16 seconds (normal with the game paused or in the background)") :
					                 std::string("SOUND BACK  the game's output moves again"));
					state = now;
				}
				win = {};
			}
			if (tick % 4 == 3) {  // every second: volumes
				if (const auto mgr = RE::BSAudioManager::GetSingleton()) {
					if (const float m = mgr->masterVolume; std::bit_cast<std::uint32_t>(m) != std::bit_cast<std::uint32_t>(master)) {
						Write(std::format("MASTER VOLUME  {} -> {}", Num(master), Num(m)));
						master = m;
					}
				}
				for (const auto c : a_cats) {
					const float v = c->volumeMult;
					const auto  it = vol.find(c);
					if (it == vol.end()) {
						vol.emplace(c, v);
					} else if (!Finite(v) ? Finite(it->second) : std::abs(v - it->second) > 0.02f) {
						Write(std::format("CATEGORY  {}  volume {} -> {}", FormName(c), Num(it->second), Num(v)));
						it->second = v;
					}
				}
			}
			Sleep(250);
		}
	}
}

namespace Sound
{
	std::vector<std::string> Check()
	{
		Lines o;
		// own thread: the main thread's COM setup is not ours to choose
		std::thread([&o]() {
			try {
				WindowsSide(o);
			} catch (const std::exception& e) {
				o.push_back(std::string("  the Windows part failed: ") + e.what());
			}
		}).join();
		try {
			Engine(o);
		} catch (const std::exception& e) {
			o.push_back(std::string("  the engine part failed: ") + e.what());
		}
		return o;
	}

	void Start()
	{
		const auto dir = SKSE::log::log_directory();
		const auto dh = RE::TESDataHandler::GetSingleton();
		if (!dir || !dh) {
			return;
		}
		std::error_code ec;
		std::filesystem::create_directories(*dir / "Snapshot", ec);
		g_log.path = *dir / "Snapshot" / "SoundWatch.log";
		g_out.open(g_log.path, std::ios::out | std::ios::app | std::ios::binary);
		g_log.Opened();
		std::vector<const RE::BGSSoundCategory*> cats;
		for (const auto c : dh->GetFormArray<RE::BGSSoundCategory>()) {
			if (c) {
				cats.push_back(c);
			}
		}
		std::thread(Watch, std::move(cats)).detach();
		logger::info("SoundWatch started");
	}
}
