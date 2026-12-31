#include "Answers.hpp"
#include "History.hpp"
#include "Machine.hpp"
#include "Page.hpp"
#include "Recorder.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/FrameReaders.hpp>
#include <engine/core/GpuTraffic.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/ThreadName.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/net/http/Server.hpp>
#include <engine/parallel/Process.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace engine::dashboard {
	namespace {
		namespace http = net::http;

		constexpr double POINT_SECONDS = 0.25;
		constexpr double MACHINE_SECONDS = 1.0;
		// How long a page's last question keeps the program reading what costs something.
		constexpr double WANTED_SECONDS = 5.0;
		// How often it reads that.
		constexpr double DETAIL_SECONDS = 1.0;

		// A path and the numbers and words after its question mark.
		struct RequestLine {
			explicit RequestLine(std::string_view target) {
				const size_t mark = target.find('?');
				Path = target.substr(0, mark);
				if (mark != std::string_view::npos) Query = target.substr(mark + 1);
			}

			std::string_view Word(std::string_view name) const {
				for (std::string_view rest = Query; !rest.empty();) {
					const size_t end = rest.find('&');
					const std::string_view pair = rest.substr(0, end);
					rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
					const size_t equals = pair.find('=');
					if (pair.substr(0, equals) == name && equals != std::string_view::npos)
						return pair.substr(equals + 1);
				}
				return {};
			}
			uint64_t Whole(std::string_view name, uint64_t otherwise) const {
				const std::string_view word = Word(name);
				uint64_t value = 0;
				const auto [end, failure] = std::from_chars(word.data(), word.data() + word.size(), value);
				return failure == std::errc{} && end == word.data() + word.size() && !word.empty()
						   ? value
						   : otherwise;
			}

			std::string_view Path;
			std::string_view Query;
		};

		// `%20` and the like. Anything else that begins with a percent sign stays as it is.
		std::string Unescape(std::string_view text) {
			std::string plain;
			for (size_t index = 0; index < text.size(); index++) {
				unsigned value = 0;
				if (text[index] == '%' && index + 2 < text.size()) {
					const char *digits = text.data() + index + 1;
					if (std::from_chars(digits, digits + 2, value, 16).ptr == digits + 2) {
						plain.push_back(static_cast<char>(value));
						index += 2;
						continue;
					}
				}
				plain.push_back(text[index]);
			}
			return plain;
		}

		// Whether a request was sent to this machine by name. A page of another site can point a
		// name of its own at 127.0.0.1 and would then be allowed to read the answers.
		bool IsLocalHost(std::optional<std::string_view> host) {
			if (!host) return false;
			std::string_view name = *host;
			if (name.starts_with('[')) return name.substr(0, name.find(']') + 1) == "[::1]";
			name = name.substr(0, name.find(':'));
			return name == "127.0.0.1" || name == "localhost";
		}

		std::string_view TypeOf(std::string_view name) {
			if (name.ends_with(".html")) return "text/html; charset=utf-8";
			if (name.ends_with(".css")) return "text/css; charset=utf-8";
			if (name.ends_with(".js")) return "text/javascript; charset=utf-8";
			return "application/octet-stream";
		}

		http::Response Reply(http::Status code, std::string_view type, std::string_view body) {
			http::Response response;
			response.Code = code;
			response.Set("Content-Type", type);
			response.Set("Cache-Control", "no-store");
			response.Set("X-Content-Type-Options", "nosniff");
			response.Set("Referrer-Policy", "no-referrer");
			response.Set(
				"Content-Security-Policy",
				"default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; frame-ancestors "
				"'none'"
			);
			const auto bytes = std::as_bytes(std::span(body));
			response.Body.assign(bytes.begin(), bytes.end());
			return response;
		}

		http::Response Refuse(http::Status code, std::string_view reason) {
			return Reply(code, "text/plain; charset=utf-8", reason);
		}
	}

	struct Dashboard::Impl {
		explicit Impl(dashboard::Settings settings) : Options(std::move(settings)) {}

		~Impl() {
			Stopping.store(true, std::memory_order_relaxed);
			if (Thread.joinable()) Thread.join();
			core::SetFrameReader({});
			core::SetGpuFrameReader({});
		}

		bool Start() {
			http::ServerSettings limits;
			limits.LoopbackOnly = true;
			limits.Limits.BodyBytes = 4096;
			limits.MaximumConnections = 32;
			Listener = http::Listen(Options.Port, limits);
			if (Listener == nullptr || !Listener->Open()) return false;
			Port = Listener->Local().Port;

			core::SetFrameReader([this](const core::AnalysedFrame &frame) {
				ENGINE_HEAP_SCOPE("dashboard");
				Frames.Add(frame);
			});
			core::SetGpuFrameReader([this](std::span<const core::FrameSpan> ranges) {
				ENGINE_HEAP_SCOPE("dashboard");
				Frames.AddGpu(ranges);
			});
			Thread = std::thread([this] { Run(); });
			return true;
		}

		// The page's thread: answers, and makes a point of the graphs four times a second.
		void Run() {
			ENGINE_HEAP_SCOPE("dashboard");
			core::NameThread("dashboard");
			double nextPoint = Started + POINT_SECONDS;
			while (!Stopping.load(std::memory_order_relaxed)) {
				Listener->Pump([this](const http::Request &request) { return Answer(request); });
				const double now = core::Clock::Seconds();
				if (now >= nextPoint) {
					// A machine that slept does not make up for the points it missed.
					nextPoint = std::max(nextPoint + POINT_SECONDS, now);
					MakePoint(now);
				}
				// Nobody looks, so nobody waits for an answer.
				const auto pause = std::chrono::milliseconds(Listener->Connections() > 0 ? 4 : 25);
				std::this_thread::sleep_for(pause);
			}
			Listener->Close();
		}

		void TakeSample() {
			std::optional<HostSample> given;
			double seconds = 0.0;
			{
				const std::lock_guard lock(Guard);
				if (!Given) return;
				given = std::exchange(Given, std::nullopt);
				seconds = GivenSeconds;
			}
			Worlds.Add(seconds, given->Worlds);
			Links.Add(seconds, given->Links);
			Images.Add(seconds, static_cast<double>(given->ImagesShown));
			// Most samples come without the rows of the memory graphs.
			if (!given->CpuMemory.empty()) CpuMemory = std::move(given->CpuMemory);
			if (!given->GpuMemory.empty()) {
				GpuMemory = std::move(given->GpuMemory);
				GpuMemoryIsPrecise = given->PreciseMemory;
			}
			Sample = std::move(*given);
			SampleSeconds = seconds;
		}

		void MakePoint(double now) {
			TakeSample();
			if (now - MachineSeconds >= MACHINE_SECONDS) {
				MachineSeconds = now;
				Load = Reader.Read(now);
			}
			Counters.Tick(now);

			const FrameInterval interval = Frames.TakeInterval();
			LivePoint point;
			point[Column::Time] = static_cast<float>(now - Started);
			FramesSeen += static_cast<double>(interval.Frames);
			const float drawn = FrameRate.Add(now, FramesSeen);
			point[Column::Fps] = Sample.ImagesShown > 0 ? Images.Value() : drawn;
			if (interval.Frames > 0) {
				point[Column::FrameMedian] = interval.Median;
				point[Column::FrameNinetyFifth] = interval.NinetyFifth;
				point[Column::FrameLongest] = interval.Longest;
				point[Column::Busy] = interval.Busy;
				point[Column::Idle] = interval.Idle;
				point[Column::CoreWait] = interval.CoreWait;
				point[Column::Unmarked] = interval.Unmarked;
			}
			if (interval.GpuFrames > 0) point[Column::Gpu] = interval.Gpu;
			AddWorlds(point);
			AddMemory(point, interval);
			AddTraffic(point);
			if (Load.ProcessCores >= 0.0f) point[Column::ProcessCores] = Load.ProcessCores;
			if (Load.Whole >= 0.0f) point[Column::MachineLoad] = Load.Whole;
			if (Sample.HasGpu) {
				point[Column::DrawCalls] = static_cast<float>(Sample.Gpu.DrawCalls);
				point[Column::Triangles] = static_cast<float>(Sample.Gpu.Triangles);
			}
			Live.Add(point);
		}

		void AddWorlds(LivePoint &point) {
			if (SampleSeconds == 0.0) return;
			float rate = 0.0f;
			float milliseconds = 0.0f;
			uint64_t entities = 0;
			uint64_t bytes = 0;
			for (const WorldRow &world : Sample.Worlds) {
				const WorldHistory::Entry *entry = Worlds.Find(world.Name);
				const float ticks = entry != nullptr ? entry->Ticks.Value() : UNKNOWN;
				// Every comparison with an unknown rate is false.
				if (ticks > rate) rate = ticks;
				if (ticks > 0.0f && world.Host.empty()) milliseconds += world.LastTickMilliseconds;
				entities += world.Entities;
				bytes += world.Bytes;
			}
			point[Column::TickRate] = rate;
			point[Column::TickTime] = milliseconds;
			point[Column::Worlds] = static_cast<float>(Sample.Worlds.size());
			point[Column::Entities] = static_cast<float>(entities);
			point[Column::WorldMemory] = static_cast<float>(bytes);
			float sent = 0.0f;
			float received = 0.0f;
			for (const LinkRow &link : Sample.Links) {
				const LinkHistory::Entry *entry = Links.Find(link.Name);
				if (entry == nullptr) continue;
				sent += std::isfinite(entry->Sent.Value()) ? entry->Sent.Value() : 0.0f;
				received += std::isfinite(entry->Received.Value()) ? entry->Received.Value() : 0.0f;
			}
			if (Sample.Links.empty()) return;
			point[Column::NetworkOut] = sent;
			point[Column::NetworkIn] = received;
		}

		void AddMemory(LivePoint &point, const FrameInterval &interval) {
			point[Column::Resident] = static_cast<float>(parallel::ResidentBytes());
			if (Sample.HasGpu) point[Column::GpuMemory] = static_cast<float>(Sample.Gpu.LiveBytes);
			if (!core::HeapProfile::IsCompiledIn()) return;
			const core::HeapTotals heap = core::HeapProfile::Totals();
			point[Column::Heap] = static_cast<float>(heap.LiveBytes);
			if (interval.Frames > 0 && AllocatedBytes > 0 && heap.TotalBytes >= AllocatedBytes)
				point[Column::Allocated] = static_cast<float>(heap.TotalBytes - AllocatedBytes) /
										   static_cast<float>(interval.Frames);
			AllocatedBytes = heap.TotalBytes;
		}

		void AddTraffic(LivePoint &point) {
			if (!core::GpuTraffic::IsEnabled()) return;
			core::GpuTraffic::Read(Traffic);
			const uint64_t before = std::exchange(TrafficFrames, Traffic.ClosedFrames);
			// Fewer than before: somebody pressed reset.
			const uint64_t closed = Traffic.ClosedFrames - (before <= Traffic.ClosedFrames ? before : 0);
			const size_t count = std::min<size_t>(closed, Traffic.Frames.size());
			if (count == 0) return;
			core::GpuTrafficFrame sum;
			for (size_t index = Traffic.Frames.size() - count; index < Traffic.Frames.size(); index++) {
				sum.UploadBytes += Traffic.Frames[index].UploadBytes;
				sum.DownloadBytes += Traffic.Frames[index].DownloadBytes;
				sum.WaitMicroseconds += Traffic.Frames[index].WaitMicroseconds;
			}
			const auto each = [&](uint64_t total) {
				return static_cast<float>(total) / static_cast<float>(count);
			};
			point[Column::Upload] = each(sum.UploadBytes);
			point[Column::Download] = each(sum.DownloadBytes);
			point[Column::GpuWait] = each(sum.WaitMicroseconds) / 1000.0f;
		}

		http::Response Answer(const http::Request &request) {
			if (!IsLocalHost(request.Find("host")))
				return Refuse(
					http::Status::Forbidden, "This page answers on 127.0.0.1 and localhost only.\n"
				);
			const RequestLine line(request.Target);
			const bool isApi = line.Path.starts_with("/api/");
			if (request.Verb == http::Method::Put) {
				if (line.Path != "/api/clear")
					return Refuse(http::Status::NotFound, "There is no such command.\n");
				Frames.Clear();
				return Reply(http::Status::Ok, "application/json", "{}");
			}
			if (request.Verb != http::Method::Get && request.Verb != http::Method::Head)
				return Refuse(http::Status::NotImplemented, "Only GET, HEAD and PUT are answered.\n");
			if (isApi) {
				TakeSample();
				const std::optional<std::string> body = AnswerApi(line, core::Clock::Seconds());
				if (!body) return Refuse(http::Status::NotFound, "There is no such answer.\n");
				return Reply(http::Status::Ok, "application/json", *body);
			}
			const std::string_view name = line.Path == "/" ? "index.html" : line.Path.substr(1);
			for (const PageFile &file : PageFiles())
				if (file.Name == name) return Reply(http::Status::Ok, TypeOf(name), file.Text);
			return Refuse(http::Status::NotFound, "There is no such file.\n");
		}

		std::optional<std::string> AnswerApi(const RequestLine &line, double now) {
			const std::string_view name = line.Path.substr(std::string_view("/api/").size());
			if (name == "info") return AnswerInfo(Options, now - Started);
			if (name == "live") return AnswerLive(Live, line.Whole("after", 0), Load);
			if (name == "frames")
				return AnswerFrames(Frames.Newest(line.Whole("count", Recorder::MAXIMUM_FRAMES)));
			if (name == "frame") {
				uint64_t id = line.Whole("id", 0);
				if (id == 0) {
					const std::vector<FrameFigures> newest = Frames.Newest(1);
					if (!newest.empty()) id = newest.front().Id;
				}
				const std::shared_ptr<const RecordedFrame> frame = Frames.Find(id);
				if (frame == nullptr) return std::nullopt;
				return AnswerFrame(*frame, Frames.Sites(), now);
			}
			if (name == "tree") {
				const auto seconds = static_cast<double>(line.Whole("seconds", 10));
				const MergedTree tree = Frames.Merge(std::clamp(seconds, 1.0, Recorder::KEPT_SECONDS), now);
				return AnswerTree(tree, Frames.Sites());
			}
			if (name == "worst") {
				const auto worst = Frames.Worst();
				return AnswerWorst(worst, Frames.Sites(), now);
			}
			if (name == "threads") return AnswerThreads(Load);
			if (name == "worlds") {
				const std::string details = Unescape(line.Word("details"));
				if (!details.empty()) DetailsAsked.store(now, std::memory_order_relaxed);
				return AnswerWorlds(Sample.Worlds, Worlds, details);
			}
			if (name == "memory") return ReadMemory(line.Whole("precise", 0) != 0, now);
			if (name == "traffic") return AnswerTraffic();
			if (name == "updates") return AnswerUpdates();
			if (name == "counters")
				return AnswerCounters(Counters, now, static_cast<double>(line.Whole("seconds", 10)));
			if (name == "links") return AnswerLinks(Sample.Links, Links);
			return std::nullopt;
		}

		std::string ReadMemory(bool precise, double now) {
			MemoryAsked.store(now, std::memory_order_relaxed);
			if (precise) PreciseAsked.store(now, std::memory_order_relaxed);
			MemoryAnswer answer;
			std::vector<core::MemoryRow> rows = CpuMemory;
			core::AddHeapMemory(rows);
			// The tags know the worlds' storage already. Without them it is said here, unless the
			// program said it.
			if (!core::HeapProfile::IsCompiledIn() && CpuMemory.empty()) AddWorldRows(rows);
			std::vector<core::MemoryRow> rest;
			if (precise) {
				const parallel::ResidentKinds kinds = parallel::ReadResidentKinds();
				rest.push_back({.Name = "program and library files", .Bytes = kinds.FileBytes});
				rest.push_back({.Name = "shared memory", .Bytes = kinds.SharedBytes});
			}
			answer.Cpu =
				core::BuildMemoryReading(Options.Program, parallel::ResidentBytes(), rows, precise, rest);
			answer.HasGpu = Sample.HasGpu;
			answer.Figures = Sample.Gpu;
			// Rows from before the page asked for the other kind would look like a mistake.
			answer.GpuKnown = !GpuMemory.empty() && (GpuMemoryIsPrecise || !precise);
			if (answer.GpuKnown)
				answer.Gpu = core::BuildMemoryReading("graphics card", 0, GpuMemory, precise);
			return AnswerMemory(answer);
		}

		void AddWorldRows(std::vector<core::MemoryRow> &rows) const {
			for (const WorldRow &world : Sample.Worlds) {
				const auto storage = static_cast<uint32_t>(rows.size());
				rows.push_back({.Name = world.Name, .System = core::ProfileCategory::ECS});
				uint64_t columns = 0;
				if (const WorldHistory::Entry *entry = Worlds.Find(world.Name); entry != nullptr)
					for (const ComponentRow &component : entry->Components) {
						columns += component.Bytes;
						rows.push_back(
							{.Name = component.Name,
							 .Parent = storage,
							 .System = core::ProfileCategory::ECS,
							 .Bytes = component.Bytes,
							 .Count = component.Rows}
						);
					}
				rows[storage].Bytes = world.Bytes - std::min(world.Bytes, columns);
			}
		}

		const dashboard::Settings Options;
		const double Started = core::Clock::Seconds();
		uint16_t Port = 0;
		std::unique_ptr<http::Server> Listener;
		std::thread Thread;
		std::atomic<bool> Stopping{false};

		// Written by the threads that finish frames.
		Recorder Frames;
		// Written by the program's thread.
		//@{
		CounterHistory Counters;
		std::mutex Guard;
		std::optional<HostSample> Given;
		double GivenSeconds = 0.0;
		double DueSeconds = 0.0;
		double DetailsGiven = 0.0;
		double MemoryGiven = 0.0;
		//@}
		// When a page last asked, on `Clock`.
		//@{
		std::atomic<double> DetailsAsked{-WANTED_SECONDS};
		std::atomic<double> MemoryAsked{-WANTED_SECONDS};
		std::atomic<double> PreciseAsked{-WANTED_SECONDS};
		//@}

		// The page's thread alone from here on.
		HostSample Sample;
		double SampleSeconds = 0.0;
		std::vector<core::MemoryRow> CpuMemory;
		std::vector<core::MemoryRow> GpuMemory;
		bool GpuMemoryIsPrecise = false;
		WorldHistory Worlds;
		LinkHistory Links;
		LiveHistory Live;
		Machine Reader;
		MachineLoad Load;
		double MachineSeconds = -MACHINE_SECONDS;
		Rate Images;
		Rate FrameRate;
		double FramesSeen = 0.0;
		uint64_t AllocatedBytes = 0;
		uint64_t TrafficFrames = 0;
		core::GpuTrafficSample Traffic;
	};

	Dashboard::Dashboard() = default;
	Dashboard::~Dashboard() = default;

	bool Dashboard::Start(const Settings &settings) {
		Stop();
		ENGINE_HEAP_SCOPE("dashboard");
		auto state = std::make_unique<Impl>(settings);
		if (!state->Start()) {
			ENGINE_ERROR("dashboard: port {} cannot be opened, so there is no page", settings.Port);
			return false;
		}
		State = std::move(state);
		ENGINE_INFO("dashboard: {}", Address());
		return true;
	}

	void Dashboard::Stop() {
		State.reset();
	}

	uint16_t Dashboard::Port() const {
		return State != nullptr ? State->Port : 0;
	}

	std::string Dashboard::Address() const {
		return State != nullptr ? "http://127.0.0.1:" + std::to_string(State->Port) + "/" : std::string();
	}

	bool Dashboard::Due() const {
		return State != nullptr && core::Clock::Seconds() >= State->DueSeconds;
	}

	Wants Dashboard::Wanted() const {
		Wants wants;
		if (State == nullptr) return wants;
		const double now = core::Clock::Seconds();
		const auto asked = [&](const std::atomic<double> &when) {
			return now - when.load(std::memory_order_relaxed) < WANTED_SECONDS;
		};
		wants.Memory = asked(State->MemoryAsked) && now - State->MemoryGiven >= DETAIL_SECONDS;
		wants.PreciseMemory = wants.Memory && asked(State->PreciseAsked);
		// Without heap tags the storage of the worlds is most of what the memory graph can tell.
		const bool worldsInMemory = asked(State->MemoryAsked) && !core::HeapProfile::IsCompiledIn();
		wants.WorldDetails =
			(asked(State->DetailsAsked) || worldsInMemory) && now - State->DetailsGiven >= DETAIL_SECONDS;
		return wants;
	}

	void Dashboard::Give(HostSample sample) {
		if (State == nullptr) return;
		const double now = core::Clock::Seconds();
		State->DueSeconds = now + POINT_SECONDS;
		if (!sample.GpuMemory.empty() || !sample.CpuMemory.empty()) State->MemoryGiven = now;
		if (std::ranges::any_of(sample.Worlds, [](const WorldRow &world) {
				return !world.Components.empty();
			}))
			State->DetailsGiven = now;
		const std::lock_guard lock(State->Guard);
		if (State->Given) {
			// The page's thread has not come round. What only some samples hold is kept.
			if (sample.CpuMemory.empty()) sample.CpuMemory = std::move(State->Given->CpuMemory);
			if (sample.GpuMemory.empty()) {
				sample.GpuMemory = std::move(State->Given->GpuMemory);
				sample.PreciseMemory = State->Given->PreciseMemory;
			}
		}
		State->Given = std::move(sample);
		State->GivenSeconds = now;
	}

	void Dashboard::KeepCounters(std::span<const core::Counter> counters) {
		if (State == nullptr) return;
		ENGINE_HEAP_SCOPE("dashboard");
		State->Counters.Keep(counters);
	}
}
