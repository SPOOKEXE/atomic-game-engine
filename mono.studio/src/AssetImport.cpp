#include "AssetImport.hpp"

#include <engine/assets/WorkLog.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/resources/ShaderBake.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <set>

namespace studio {

	namespace {
		using engine::assets::AssetKind;
		using engine::assets::WorkScope;
		using engine::assets::WorkStage;

		// Decoded assets waiting for a frame. Past this the worker pauses, so a
		// folder of thousands is never all in memory.
		constexpr size_t READY_LIMIT = 64u * 1024 * 1024;

		// Sources a memory-only cook holds at once, for the same reason.
		constexpr size_t MEMORY_BATCH = 32;

		constexpr size_t KEPT_RESULTS = 32;

		uint64_t SecondsNow() {
			return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
											 std::chrono::system_clock::now().time_since_epoch()
			)
											 .count());
		}

		// Skips what cannot be read rather than stopping: a real art folder has a
		// broken link in it sooner or later.
		bool ListFiles(const std::filesystem::path &given, std::vector<std::filesystem::path> &out) {
			namespace fs = std::filesystem;
			std::error_code error;
			if (fs::is_regular_file(given, error)) {
				out.push_back(given);
				return true;
			}
			if (!fs::is_directory(given, error)) return false;
			std::vector<fs::path> found;
			for (fs::recursive_directory_iterator walk(
					 given, fs::directory_options::skip_permission_denied, error
				 );
				 !error && walk != fs::recursive_directory_iterator();
				 walk.increment(error))
				if (std::error_code unreadable; walk->is_regular_file(unreadable))
					found.push_back(walk->path());
			std::sort(found.begin(), found.end());
			out.insert(out.end(), found.begin(), found.end());
			return true;
		}

		std::vector<std::byte> ReadWhole(const std::filesystem::path &path) {
			std::ifstream file(path, std::ios::binary);
			const std::string held((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			const auto bytes = std::as_bytes(std::span(held.data(), held.size()));
			return {bytes.begin(), bytes.end()};
		}

		void Append(assetc::Report &into, assetc::Report &&from) {
			std::move(from.Assets.begin(), from.Assets.end(), std::back_inserter(into.Assets));
			std::move(from.Notes.begin(), from.Notes.end(), std::back_inserter(into.Notes));
			into.Failures += from.Failures;
			into.Cooked += from.Cooked;
			into.Reused += from.Reused;
			into.Written += from.Written;
			into.Unchanged += from.Unchanged;
			into.Removed += from.Removed;
			into.Cancelled |= from.Cancelled;
			into.SourceBytes += from.SourceBytes;
			into.OutputBytes += from.OutputBytes;
			into.DanglingTextures += from.DanglingTextures;
			into.Refused += from.Refused;
		}
	}

	const char *Describe(AssetImportStage stage) {
		switch (stage) {
		case AssetImportStage::Waiting:
			return "waiting";
		case AssetImportStage::Copying:
			return "copying";
		case AssetImportStage::Cooking:
			return "cooking";
		case AssetImportStage::Loading:
			return "loading";
		case AssetImportStage::Done:
			return "done";
		case AssetImportStage::Cancelled:
			return "cancelled";
		case AssetImportStage::Failed:
			return "failed";
		}
		return "unknown";
	}

	std::string Summary(const AssetImportResult &result) {
		if (result.Stage == AssetImportStage::Failed) return "import failed: " + result.Failure;
		std::string out;
		const auto say = [&out](size_t count, std::string_view what) {
			if (count == 0) return;
			if (!out.empty()) out += ", ";
			out += std::to_string(count) + " " + std::string(what);
		};
		say(result.Copied, "imported");
		say(result.Duplicates, "already in the store");
		say(result.Unreadable, "unreadable");
		say(result.Report.Cooked, "cooked");
		say(result.Report.Reused, "unchanged");
		say(result.Report.Removed, "removed");
		say(result.Report.Failures, "failed");
		say(result.Report.Refused, "refused");
		if (out.empty()) out = "nothing to do";
		if (result.Stage == AssetImportStage::Cancelled) out = "stopped: " + out;
		return out;
	}

	size_t ReadyAsset::Weight() const {
		size_t bytes = Audio.size() + Texture.Pixels.size();
		for (const auto &level : Texture.Mips)
			bytes += level.size();
		bytes +=
			Mesh.Vertices.size() * sizeof(Mesh.Vertices[0]) + Mesh.Indices.size() * sizeof(Mesh.Indices[0]);
		return bytes;
	}

	bool ReadCookedAsset(const std::string &name, std::span<const std::byte> bytes, ReadyAsset &out) {
		if (bytes.empty()) return false;
		ReadyAsset ready;
		ready.Name = name;
		ready.Kind = engine::assets::KindOfName(name);
		engine::core::ByteReader reader(bytes);
		switch (ready.Kind) {
		case AssetKind::Audio:
			ready.Audio.assign(bytes.begin(), bytes.end());
			break;
		case AssetKind::Texture:
			if (!engine::assets::Texture::Read(reader, ready.Texture)) return false;
			break;
		case AssetKind::Mesh:
			if (!engine::assets::Mesh::Read(reader, ready.Mesh)) return false;
			ready.Facts = engine::script::MeshFactsOf(ready.Mesh);
			engine::game::AddCollisionShapes(ready.Shapes, engine::core::Name(name), ready.Mesh);
			break;
		case AssetKind::Material: {
			engine::assets::MaterialData material;
			if (!engine::assets::Material::Read(reader, material)) return false;
			ready.Material = MaterialMapsOf(material);
			break;
		}
		case AssetKind::Shader:
			// Shaders baked for another surface contract would not match this build's.
			if (!engine::assets::Shader::Read(reader, ready.Shader) ||
				ready.Shader.ShaderAbi != engine::render::BAKED_SURFACE_ABI)
				return false;
			break;
		default:
			return false;
		}
		out = std::move(ready);
		return true;
	}

	engine::scene::MaterialMaps MaterialMapsOf(const engine::assets::MaterialData &material) {
		using engine::core::Name;
		engine::scene::MaterialMaps maps{
			.Colour = Name(material.ColourMap),
			.Normal = Name(material.NormalMap),
			.Roughness = Name(material.RoughnessMap),
			.Occlusion = Name(material.OcclusionMap),
			.Height = Name(material.HeightMap),
			.Metalness = Name(material.MetalnessMap),
			.Emissive = Name(material.EmissiveMap),
			.PackedPbr = Name(material.PackedPbrMap),
			.RoughnessChannel = material.RoughnessChannel,
			.OcclusionChannel = material.OcclusionChannel,
			.HeightChannel = material.HeightChannel,
			.MetalnessChannel = material.MetalnessChannel,
			.SpecularFactor = material.SpecularFactor,
			.TransmissionFactor = material.TransmissionFactor,
			.IndexOfRefraction = material.IndexOfRefraction,
			.Thickness = material.Thickness,
			.Scatter = Name(material.ScatterMap),
			.Scattering = material.Scattering,
			.Sparkle = material.Sparkle,
			.SparkleGrains = material.SparkleGrains,
			.Shader = Name(material.Shader),
			.Texture0 = Name(material.Texture0),
			.Texture1 = Name(material.Texture1),
		};
		std::copy(std::begin(material.Parameters), std::end(material.Parameters), maps.Parameters.begin());
		maps.ParameterMask = material.ParameterMask;
		return maps;
	}

	struct AssetImports::Job {
		uint64_t Ticket = 0;
		AssetImportRequest Request;
		engine::assets::LocalPaths Paths;

		// Guards the fields down to `ReadyBytes`, which both threads use.
		mutable std::mutex Lock;
		AssetImportProgress Now;
		std::deque<ReadyAsset> Ready;
		size_t ReadyBytes = 0;

		// What the author called each file of the store, by its hash.
		std::map<std::string, std::string, std::less<>> Authored;

		engine::parallel::Arrival<AssetImportResult> Result{"asset import"};
		// Last, so it is drained before what the worker uses goes.
		engine::parallel::TaskScope Work{
			"studio.asset-import",
			engine::parallel::TaskLane::Background,
			engine::core::ProfileCategory::Assets
		};

		bool Stopped() const {
			return Work.CancelFlag().load(std::memory_order_relaxed);
		}

		void Report(AssetImportStage stage, size_t done, size_t total, std::string_view source) {
			const std::scoped_lock held(Lock);
			Now.Stage = stage;
			Now.Done = done;
			Now.Total = total;
			Now.Source = source;
		}

		// What to call a file of the store, or something cooked from one, to a person.
		std::string_view Spoken(std::string_view name) const {
			const auto known = Authored.find(name.substr(0, name.find('.')));
			return known == Authored.end() ? name : std::string_view(known->second);
		}

		// Copies `Request.Files` in and adds them to the sources to cook.
		bool Copy(AssetImportResult &result) {
			if (Request.Files.empty()) return true;
			if (!engine::assets::EnsureLocalStore(Paths)) {
				result.Failure = "the content store cannot be created";
				return false;
			}
			std::vector<std::filesystem::path> files;
			for (const auto &given : Request.Files)
				if (!ListFiles(given, files)) {
					result.Failure = "not a file or a folder: " + given.string();
					return false;
				}
			const uint64_t seconds = SecondsNow();
			std::set<std::string> cooked(Request.Sources.begin(), Request.Sources.end());
			for (size_t index = 0; index < files.size() && !Stopped(); index++) {
				Report(AssetImportStage::Copying, index, files.size(), files[index].filename().string());
				WorkScope work(files[index].filename().string(), WorkStage::Copy);
				const auto copied = engine::assets::ImportFile(Paths, files[index], seconds);
				if (std::error_code unread; copied) {
					const auto bytes = std::filesystem::file_size(copied->Stored, unread);
					if (!unread) work.In(bytes);
				}
				if (!copied) {
					result.Unreadable++;
					result.Report.Notes.push_back(
						{engine::bake::ImportSeverity::Error,
						 files[index].string(),
						 {},
						 "is empty or cannot be read"}
					);
					continue;
				}
				(copied->Duplicate ? result.Duplicates : result.Copied)++;
				// One the store already held is cooked too: it costs nothing
				// when its result stands, and repairs a store where it does not.
				if (const std::string stored = copied->Stored.filename().generic_string();
					cooked.insert(stored).second)
					Request.Sources.push_back(stored);
			}
			return true;
		}

		assetc::Settings Settings() const {
			assetc::Settings settings;
			settings.Input = Request.Folder.empty() ? Paths.Raw : Request.Folder;
			// A unit box, as `contentimport` cooks: a part's `Size` then means
			// metres, whichever tool made the mesh.
			settings.ModelSize = 1.0f;
			if (!Request.MemoryOnly) {
				settings.Output = Paths.Baked;
				settings.Cache = Paths.Root / "cook";
				settings.Profiles = Request.Profiles;
				settings.MeshLods = Request.MeshLods;
			}
			settings.Called = [this](std::string_view source) { return std::string(Spoken(source)); };
			// The store is flat and only its log knows which picture a model
			// means. A folder of art is still as the author laid it out.
			if (Request.Folder.empty()) settings.ResolveTexture = engine::assets::StoreTextureResolver(Paths);
			return settings;
		}

		// The rows an editor registers: plain assets, and of a whole-store cook
		// only those that changed.
		bool Wanted(const assetc::Baked &row) const {
			return !row.Output.empty() && row.Profile == engine::assets::DeliveryProfile::Base &&
				   engine::assets::IsAuthored(row.Output) && (!Request.Everything || row.Written);
		}

		// Reads one cooked row back for the editor. A call of its own, so that the
		// work it records ends before the task may wait.
		bool Load(const assetc::Baked &row, ReadyAsset &ready) const {
			WorkScope work(Spoken(row.Source), WorkStage::Load);
			if (Request.MemoryOnly) {
				work.In(row.Payload.size());
				return ReadCookedAsset(row.Output, row.Payload, ready);
			}
			const std::vector<std::byte> bytes = ReadWhole(Paths.Baked / row.Output);
			work.In(bytes.size());
			return ReadCookedAsset(row.Output, bytes, ready);
		}

		static engine::parallel::Task<AssetImportResult> Run(Job &job) {
			AssetImportResult result;
			result.Ticket = job.Ticket;
			if (!job.Copy(result)) co_return result;
			if (job.Request.Sources.empty() && !job.Request.Everything) {
				// Stopped before the first file came in, so nothing was found wanting.
				if (job.Stopped()) {
					result.Stage = AssetImportStage::Cancelled;
					co_return result;
				}
				if (result.Failure.empty() && result.Unreadable == 0)
					result.Failure = "there is nothing to import";
				else
					result.Failure = "nothing given can be read";
				co_return result;
			}

			if (job.Request.Folder.empty())
				for (const engine::assets::LogEntry &entry : engine::assets::ReadLog(job.Paths))
					if (!entry.Hash.empty())
						job.Authored[entry.Hash] = std::filesystem::path(entry.Subject).filename().string();

			assetc::Settings settings = job.Settings();
			const std::vector<std::string> &sources = job.Request.Sources;
			const size_t batch = job.Request.MemoryOnly ? MEMORY_BATCH : std::max<size_t>(1, sources.size());
			size_t first = 0;
			bool stopped = job.Stopped();
			while (!stopped) {
				const size_t last = std::min(first + batch, sources.size());
				if (!job.Request.Everything)
					settings.Only.assign(sources.begin() + first, sources.begin() + last);
				settings.Progress =
					[&job, first, &sources](size_t done, size_t total, std::string_view name) {
						job.Report(
							AssetImportStage::Cooking,
							first + done,
							job.Request.Everything ? total : sources.size(),
							job.Spoken(name)
						);
						return !job.Stopped();
					};
				assetc::Report report = assetc::Bake(settings, result.Failure);
				if (!result.Failure.empty()) co_return result;
				if (job.Request.Folder.empty()) assetc::NameImportedFiles(report, job.Paths);
				stopped = report.Cancelled;

				for (size_t index = 0; index < report.Assets.size(); index++) {
					assetc::Baked &row = report.Assets[index];
					if (stopped || !job.Wanted(row)) {
						row.Payload = {};
						continue;
					}
					job.Report(
						AssetImportStage::Loading, index, report.Assets.size(), job.Spoken(row.Output)
					);
					ReadyAsset ready;
					const bool read = job.Load(row, ready);
					row.Payload = {};
					if (!read) continue;
					const size_t weight = ready.Weight();
					while (!stopped) {
						{
							const std::scoped_lock held(job.Lock);
							if (job.Ready.empty() || job.ReadyBytes + weight <= READY_LIMIT) {
								job.ReadyBytes += weight;
								job.Ready.push_back(std::move(ready));
								break;
							}
						}
						try {
							co_await engine::parallel::Pause(
								std::chrono::milliseconds(4), "a frame to load assets"
							);
						} catch (const engine::parallel::TaskCancelled &) {
							stopped = true;
						}
					}
				}
				Append(result.Report, std::move(report));
				first = last;
				if (job.Request.Everything || first >= sources.size()) break;
				stopped = stopped || job.Stopped();
			}
			if (result.Copied > 0) result.Raw = engine::assets::RawContents(job.Paths);
			result.Stage = stopped ? AssetImportStage::Cancelled : AssetImportStage::Done;
			co_return result;
		}
	};

	AssetImports::AssetImports(engine::assets::LocalPaths paths) : Paths(std::move(paths)) {}

	AssetImports::~AssetImports() = default;

	uint64_t AssetImports::Start(AssetImportRequest request) {
		Waiting.emplace_back(++Tickets, std::move(request));
		if (!Running) Next();
		return Tickets;
	}

	void AssetImports::Next() {
		if (Waiting.empty()) return;
		Running = std::make_unique<Job>();
		Running->Ticket = Waiting.front().first;
		Running->Request = std::move(Waiting.front().second);
		Running->Paths = Paths;
		Running->Now.Ticket = Running->Ticket;
		Waiting.pop_front();
		Job &job = *Running;
		job.Result = job.Work.Start("studio.asset-import", [&job] { return Job::Run(job); });
	}

	void AssetImports::Cancel() {
		for (auto &[ticket, request] : Waiting) {
			AssetImportResult result;
			result.Ticket = ticket;
			result.Stage = AssetImportStage::Cancelled;
			Ended.push_back(std::move(result));
		}
		Waiting.clear();
		if (Running) Running->Work.Cancel();
	}

	bool AssetImports::Busy() const {
		return Running != nullptr;
	}

	AssetImportProgress AssetImports::Progress() const {
		if (!Running) return {};
		const std::scoped_lock held(Running->Lock);
		AssetImportProgress now = Running->Now;
		now.Queued = Waiting.size();
		return now;
	}

	const AssetImportResult *AssetImports::Find(uint64_t ticket) const {
		const auto found =
			std::find_if(Ended.begin(), Ended.end(), [ticket](const AssetImportResult &result) {
				return result.Ticket == ticket;
			});
		return found == Ended.end() ? nullptr : &*found;
	}

	const AssetImportResult *AssetImports::Last() const {
		return Ended.empty() ? nullptr : &Ended.back();
	}

	bool AssetImports::Poll(size_t bytes, const std::function<void(ReadyAsset &)> &take) {
		if (!Running) return false;
		Job &job = *Running;
		job.Work.Poll();
		// Asked first: everything a finished worker made is in the queue by then.
		const bool over = job.Result.Ready();

		size_t given = 0;
		size_t left = 0;
		while (true) {
			ReadyAsset asset;
			{
				const std::scoped_lock held(job.Lock);
				left = job.Ready.size();
				if (left == 0) break;
				const size_t weight = job.Ready.front().Weight();
				if (given > 0 && given + weight > bytes) break;
				given += std::max<size_t>(1, weight);
				asset = std::move(job.Ready.front());
				job.Ready.pop_front();
				job.ReadyBytes -= weight;
			}
			take(asset);
			Loaded++;
		}
		if (!over || left > 0) return false;

		AssetImportResult result;
		if (job.Result.Failed()) {
			// A cancel that arrived before the worker began ends it by throwing.
			result.Ticket = job.Ticket;
			result.Stage = job.Stopped() ? AssetImportStage::Cancelled : AssetImportStage::Failed;
			result.Failure = "the import stopped unexpectedly";
			try {
				(void)job.Result.Take();
			} catch (const std::exception &error) {
				if (result.Stage == AssetImportStage::Failed) result.Failure = error.what();
			}
		} else {
			result = job.Result.Take();
		}
		result.Loaded = std::exchange(Loaded, 0);
		Ended.push_back(std::move(result));
		while (Ended.size() > KEPT_RESULTS)
			Ended.pop_front();
		Running.reset();
		Next();
		return true;
	}
}
