#include "resources/MaterialSamplerAdmission.hpp"
#include "resources/ShaderAdmission.hpp"
#include "resources/ShaderPlan.hpp"
#include "resources/ShaderPrograms.hpp"

#include <engine/assets/Shader.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/UserCache.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderBake.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/content/Shaders.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>

namespace engine::render {

	namespace {
		// How long a graph whose bake was named and has not arrived waits for it
		// before its shaders are compiled here. The asset is a few hundred
		// kilobytes and is asked for with the world, so past this it is not coming.
		constexpr std::chrono::milliseconds BAKED_PATIENCE{3000};

		uint64_t ModuleKey(core::Name name, core::Name owner) {
			return (uint64_t(owner.Id()) << 32) | name.Id();
		}

		// Accept only successful bytes. Failed attempts keep prior words and
		// their reflection together; device consumers see no replacement event.
		bool ApplySourceCompilation(
			ShaderModule &module, ShaderCompilation result, const scene::ShaderText &text, core::Name name
		) {
			if (module.StoreIdentity != text.StoreIdentity) {
				module = {};
			}
			module.StoreIdentity = text.StoreIdentity;
			module.AttemptSource = text.Source;
			module.Authored = true;
			module.AttemptRevision = text.Revision;
			module.AttemptError = std::move(result.Error);
			if (result.Failed) {
				if (module.Error.empty() && !module.SpirV.empty()) {
					ENGINE_WARN(
						"shader '{}': keeping accepted revision {} after failed edit: {}",
						name.Text(),
						module.Revision,
						module.AttemptError
					);
					return false;
				}
				module.Error = module.AttemptError;
				return true;
			}
			module.Error.clear();
			module.AttemptError.clear();
			module.Revision = text.Revision;
			module.BuiltIn = false;
			module.SpirV = std::move(result.SpirV);
			module.GBufferSpirV.clear();
			module.VertexSpirV = {};
			module.BakeSpirV.clear();
			module.CodeHash = assets::Hasher::Of(std::as_bytes(std::span(module.SpirV)));
			module.Capabilities = std::move(result.Capabilities);
			module.Optimizations = std::move(result.Optimizations);
			return true;
		}

		// The shaders this engine ships.
		//
		// **Two, and adding a third is a decision rather than a file drop.**
		// `docs/retired/DEFERRED.md` D00110 names the trap this list exists to close:
		// six fragments in `resources/shaders/` would compile, stage, pass every
		// test and be loaded by nothing. A name here is what loads one, so the
		// list and the directory are added to in one change or neither.
		constexpr std::array<std::string_view, 2> BUILT_IN{"unlit", "toon"};

		// The staged SPIR-V for a built-in, as words.
		//
		// **Whole-file rather than streamed**, because a shader module is a few
		// kilobytes and is read once. The two failures are told apart: a file
		// that is not there is a build that did not stage, and a length that is
		// not a multiple of four is not a SPIR-V module whatever else it is.
		std::vector<uint32_t> ReadWords(const std::filesystem::path &path, std::string &error) {
			std::ifstream file(path, std::ios::binary | std::ios::ate);
			if (!file) {
				error = "built-in shader not staged: " + path.string();
				return {};
			}

			const std::streamoff size = file.tellg();
			if (size <= 0 || size % 4 != 0) {
				error = "built-in shader is not a SPIR-V module: " + path.string();
				return {};
			}

			std::vector<uint32_t> words(static_cast<size_t>(size) / 4);
			file.seekg(0);
			file.read(reinterpret_cast<char *>(words.data()), size);
			if (!file) {
				error = "built-in shader could not be read: " + path.string();
				return {};
			}
			return words;
		}
	}

	std::span<const std::string_view> BuiltInShaderNames() {
		return BUILT_IN;
	}

	bool IsBuiltInShader(std::string_view name) {
		return std::find(BUILT_IN.begin(), BUILT_IN.end(), name) != BUILT_IN.end();
	}

	struct ShaderLibrary::Impl {
		explicit Impl(std::shared_ptr<ShaderPrograms> programs) : Programs(std::move(programs)) {
			static std::once_flag warmed;
			std::call_once(warmed, [this] {
				(void)Warmup.Start("render.shader-warmup", [this] { Programs->Warm(); });
			});
		}

		// The compiler and what it made, which other libraries share.
		const std::shared_ptr<ShaderPrograms> Programs;

		// Both ids are process-local. Names remain the serialized identity.
		std::unordered_map<uint64_t, ShaderModule> Modules;
		std::unordered_map<uint64_t, ShaderModule> Cooked;

		// The programs of the `BakeMaterialGraph` assets installed, by owner and
		// asset name. The empty owner's serve every world.
		std::unordered_map<uint64_t, BakedPrograms> Baked;

		// When a shader first waited for the bake its graph names.
		std::unordered_map<uint64_t, std::chrono::steady_clock::time_point> Waiting;

		const BakedPrograms *BakedOf(core::Name asset, core::Name owner) const {
			if (!asset.IsValid()) return nullptr;
			for (const core::Name scope : {owner, core::Name{}})
				if (const auto held = Baked.find(ModuleKey(asset, scope)); held != Baked.end())
					return &held->second;
			return nullptr;
		}

		// Whether `text`'s bake is still expected, so its shader is not compiled yet.
		bool AwaitsBake(const scene::ShaderText &text, uint64_t key, core::Name owner) {
			if (!text.Baked.IsValid() || BakedOf(text.Baked, owner) != nullptr) {
				Waiting.erase(key);
				return false;
			}
			const auto now = std::chrono::steady_clock::now();
			return now - Waiting.try_emplace(key, now).first->second < BAKED_PATIENCE;
		}

		// What moved on the last `Refresh`, including what was dropped.
		std::vector<core::Name> Changed;

		// Scratch for the walk, kept so a steady frame allocates nothing.
		std::vector<core::Name> Demanded;

		// The other half of the walk - see `gui::DemandedShaders`. Kept
		// separate from `Demanded` and merged in, rather than widening that
		// scratch's own writer, because `scene::DemandedShaders` already owns
		// the contract "cleared first, sorted, deduplicated" and a second
		// caller into the same buffer would have to know not to violate it.
		std::vector<core::Name> GuiDemanded;

		// Scratch for the shaders nothing is drawn with yet.
		std::vector<core::Name> Idle;

		// One text on its way to a module, applied in demand order after the walk.
		struct PendingCompile {
			core::Name Name;
			scene::ShaderText Text;
			ShaderAssembly Assembled;
			assets::ContentHash CodeHash;
			// `scene::ShaderModuleStamp` when the text was put together.
			uint64_t ModuleStamp = 0;
			CompiledAssembly Output = {};
			// Whether `Output` is there already.
			bool Compiled = false;

			// Whether it is the text that `head` stands for.
			bool Is(const scene::ShaderText &head, uint64_t stamp) const {
				return Text.StoreIdentity == head.StoreIdentity && Text.Source == head.Source &&
					   Text.Revision == head.Revision && ModuleStamp == stamp;
			}
		};
		std::vector<PendingCompile> Pending;
		std::vector<CompileTask> Tasks;

		// A text that background tasks compile, one a stage. They read nothing of a world and
		// skip what nobody holds any more, so it may be forgotten at any time.
		struct EditCompile {
			PendingCompile Work;
			std::vector<CompileTask> Tasks;
			// How many stages are not made yet.
			std::atomic<size_t> Left = 0;

			bool Done() const {
				return Left.load(std::memory_order_acquire) == 0;
			}
			bool Failed() const {
				return !Work.Assembled.Error.empty() ||
					   std::ranges::any_of(Tasks, [](const CompileTask &task) { return task.Out->Failed; });
			}
		};
		using EditTable = std::unordered_map<uint64_t, std::shared_ptr<EditCompile>>;
		EditTable Edits, LensEdits;
		// Those a walk found, until `StartBegun`.
		std::vector<std::shared_ptr<EditCompile>> Begun;

		// Compiles one stage. Whatever goes wrong, whoever waits for it is told.
		void Make(const CompileTask &task) const {
			try {
				*task.Out = *Programs->Make(task.Stage, task.Source, task.Name);
			} catch (const std::exception &failure) {
				task.Out->Failed = true;
				task.Out->Error = failure.what();
			}
		}

		// Compiles `tasks` side by side and returns when all are there.
		void MakeAll(const std::vector<CompileTask> &tasks) const {
			parallel::Jobs::For(
				tasks.size(),
				1,
				[&](size_t first, size_t last) {
					for (size_t index = first; index < last; ++index)
						Make(tasks[index]);
				},
				2
			);
		}

		// The compiles `pending` needs, less those the graph's bake holds. The key is the
		// text that would be compiled, so an edit since the bake, or an engine whose own GLSL
		// moved, finds nothing and compiles. `tasks` point into `pending`.
		void Plan(PendingCompile &pending, core::Name owner, std::vector<CompileTask> &tasks) const {
			const size_t first = tasks.size();
			PlanCompiles(pending.Assembled, pending.Name.Text(), pending.Output, tasks);
			const BakedPrograms *baked = BakedOf(pending.Text.Baked, owner);
			if (baked == nullptr) return;
			size_t left = first;
			for (size_t index = first; index < tasks.size(); ++index) {
				const CompileTask task = tasks[index];
				const auto held = baked->find(ProgramKey(task.Stage, task.Source));
				if (held == baked->end() || held->second.Stage != task.Stage) {
					tasks[left++] = task;
					continue;
				}
				task.Out->SpirV = held->second.SpirV;
				task.Out->Capabilities = held->second.Capabilities;
			}
			core::Metrics::Count("shader.baked.hits", tasks.size() - left);
			core::Metrics::Count("shader.baked.misses", left - first);
			tasks.resize(left);
		}

		// Has `pending` compiled behind the frame, one text of a shader at a time. What this
		// process already made for another world or view is there at once.
		//
		// @param edits Where this shader's text waits.
		// @return Whether `pending` may be applied now. It is then a compiled text: the one
		//         given, or an older one of the same script while the one given is made.
		bool MakeBehind(PendingCompile &pending, core::Name owner, EditTable &edits) {
			const uint64_t key = ModuleKey(pending.Name, owner);
			std::shared_ptr<EditCompile> done;
			if (const auto found = edits.find(key); found != edits.end()) {
				if (!found->second->Done()) return false;
				done = std::move(found->second);
				edits.erase(found);
				if (done->Work.CodeHash == pending.CodeHash) {
					pending.Output = std::move(done->Work.Output);
					return pending.Compiled = true;
				}
			}
			auto next = std::make_shared<EditCompile>();
			next->Work = pending;
			Plan(next->Work, owner, next->Tasks);
			std::erase_if(next->Tasks, [this](const CompileTask &task) {
				const auto held = Programs->Find(ShaderPrograms::KeyOf(task.Stage, task.Source));
				if (held != nullptr) *task.Out = *held;
				return held != nullptr;
			});
			if (next->Tasks.empty()) {
				pending = std::move(next->Work);
				return pending.Compiled = true;
			}
			next->Left = next->Tasks.size();
			edits[key] = next;
			Begun.push_back(std::move(next));
			// Whoever drags a value makes a text every frame, and would see none of them until
			// they stop. A text that failed is not worth telling once it was replaced.
			if (done == nullptr || done->Failed() || done->Work.Text.Source != pending.Text.Source ||
				done->Work.Text.StoreIdentity != pending.Text.StoreIdentity)
				return false;
			pending = std::move(done->Work);
			return pending.Compiled = true;
		}

		// Hands what the walk began to background tasks, all of it at once. Those of `last`
		// come after the others, and a shader's stages stay together, as it needs them all.
		void StartBegun(std::span<const core::Name> last) {
			std::ranges::stable_partition(Begun, [&](const std::shared_ptr<EditCompile> &edit) {
				return std::ranges::find(last, edit->Work.Name) == last.end();
			});
			for (const std::shared_ptr<EditCompile> &edit : Begun)
				for (size_t index = 0; index < edit->Tasks.size(); ++index)
					(void)Behind.Start(
						"render.shader-edit", [this, index, wanted = std::weak_ptr<EditCompile>(edit)] {
							const std::shared_ptr<EditCompile> held = wanted.lock();
							if (held == nullptr) return;
							Make(held->Tasks[index]);
							held->Left.fetch_sub(1, std::memory_order_release);
						}
					);
			Begun.clear();
		}

		std::unordered_map<uint64_t, ShaderModule> LensModules;
		std::vector<core::Name> LensChanged;
		std::vector<core::Name> LensDemanded;

		// glslang builds its built-in fragment symbol table on the first
		// fragment compile in the process, about 100 ms. The first library
		// pays that on a worker while the client is still starting, so the first
		// frame that compiles a script does not.
		parallel::TaskScope Warmup{
			"render.shader-warmup", parallel::TaskLane::Background, core::ProfileCategory::Assets
		};
		// Below what its tasks read, so that they have ended before that goes.
		parallel::TaskScope Behind{
			"render.shader-edits", parallel::TaskLane::Background, core::ProfileCategory::Assets
		};
	};

	ShaderLibrary::ShaderLibrary() : ShaderLibrary(ShaderPrograms::Shared()) {}

	ShaderLibrary::ShaderLibrary(std::shared_ptr<ShaderPrograms> programs)
		: State(std::make_unique<Impl>(std::move(programs))) {}

	ShaderLibrary::~ShaderLibrary() = default;

	std::filesystem::path KeepShaderPrograms() {
		std::filesystem::path folder = core::UserCacheFolder("shader-programs");
		ShaderPrograms::Shared()->Keep(folder);
		return folder;
	}

	std::optional<std::string> ShaderLibrary::InstallCooked(
		core::Name name, const assets::ShaderData &data, std::string_view variant, core::Name owner
	) {
		ENGINE_PROFILE_CAT("cooked material shader admission", core::ProfileCategory::Assets);
		if (!name.IsValid() || !owner.IsValid()) return "cooked shader requires a name and owner";
		if (!data.IsValid() || data.ShaderAbi != "atomic.material.v1")
			return "cooked material shader requires a valid atomic.material.v1 container";
		const auto selected =
			std::find_if(data.Variants.begin(), data.Variants.end(), [&](const auto &entry) {
				return entry.Name == variant;
			});
		if (selected == data.Variants.end()) return "cooked material variant is not declared";
		if (selected->Stage != "fragment" || !selected->Features.empty() ||
			!selected->Specializations.empty())
			return "cooked material variant requires an unspecialized fragment for the fixed material vertex "
				   "stage";
		const auto payload =
			std::find_if(selected->Payloads.begin(), selected->Payloads.end(), [](const auto &entry) {
				return entry.Backend == "spirv";
			});
		if (payload == selected->Payloads.end() || payload->EntryPoint != "main" ||
			payload->Bytes.size() % 4 != 0)
			return "cooked material variant requires a main SPIR-V payload";
		const uint64_t key = ModuleKey(name, owner);
		size_t bytes = payload->Bytes.size();
		size_t count = 1;
		for (const auto &[heldKey, held] : State->Cooked) {
			if (heldKey == key || static_cast<uint32_t>(heldKey >> 32) != owner.Id()) continue;
			bytes += held.SpirV.size() * sizeof(uint32_t);
			++count;
		}
		if (count > 256 || bytes > 64 * 1024 * 1024) return "cooked material shader owner budget exceeded";
		ShaderModule candidate;
		core::ByteReader reader(payload->Bytes);
		candidate.SpirV.reserve(payload->Bytes.size() / 4);
		while (reader.Remaining() != 0)
			candidate.SpirV.push_back(reader.ReadUInt32());
		if (const auto error = AdmitShaderModule(candidate.SpirV, ShaderStage::Fragment))
			return "cooked material shader: " + *error;
		if (const auto error = AdmitCookedMaterialInterface(candidate.SpirV)) return error;
		candidate.Capabilities = InspectShaderCapabilities(candidate.SpirV);
		candidate.CodeHash = assets::Hasher::Of(std::as_bytes(std::span(candidate.SpirV)));
		State->Cooked[key] = std::move(candidate);
		// Logical accepted payload copies, separate from allocator residency.
		core::Metrics::Count("shader.cooked.installed_spirv_bytes", payload->Bytes.size());
		core::Metrics::Count("shader.cooked.installations", 1);
		return std::nullopt;
	}

	std::optional<std::string>
	ShaderLibrary::InstallBaked(core::Name name, const assets::ShaderData &data, core::Name owner) {
		ENGINE_PROFILE_CAT("baked surface admission", core::ProfileCategory::Assets);
		if (!name.IsValid()) return "baked shaders require a name";
		const uint64_t key = ModuleKey(name, owner);
		size_t count = 0, bytes = 0;
		for (const auto &[heldKey, held] : State->Baked) {
			if (heldKey == key || static_cast<uint32_t>(heldKey >> 32) != owner.Id()) continue;
			count += held.size();
			for (const auto &[text, program] : held)
				bytes += program.SpirV.size() * sizeof(uint32_t);
		}
		BakedPrograms programs;
		if (auto error = ReadBakedPrograms(data, programs)) return error;
		size_t arriving = 0;
		for (const auto &[text, program] : programs)
			arriving += program.SpirV.size() * sizeof(uint32_t);
		if (count + programs.size() > MAXIMUM_BAKED_PROGRAMS || bytes + arriving > MAXIMUM_BAKED_BYTES)
			return "baked shader owner budget exceeded";
		State->Baked[key] = std::move(programs);
		core::Metrics::Count("shader.baked.installed_spirv_bytes", arriving);
		core::Metrics::Count("shader.baked.installations", 1);
		return std::nullopt;
	}

	size_t ShaderLibrary::Refresh(ecs::Store &store, core::Name owner, ShaderEdits edits) {
		State->Changed.clear();
		State->Pending.clear();
		scene::DemandedShaders(store, State->Demanded);

		// **Merged in rather than resolved by a second pass**, because every
		// name below this line is treated identically regardless of which
		// module asked - a `ShaderScript` an `ImageLabel` selects compiles
		// through the exact door a `Material` selecting the same name does.
		gui::DemandedShaders(store, State->GuiDemanded);
		State->Demanded.insert(State->Demanded.end(), State->GuiDemanded.begin(), State->GuiDemanded.end());
		std::sort(
			State->Demanded.begin(),
			State->Demanded.end(),
			[](const core::Name &left, const core::Name &right) { return left.Id() < right.Id(); }
		);
		State->Demanded.erase(
			std::unique(State->Demanded.begin(), State->Demanded.end()), State->Demanded.end()
		);

		// **Dropped first, so a name that stops being asked for and starts again
		// in the same call is resolved rather than skipped.** That is not a
		// contrived order: an author retyping a shader's name goes through the
		// invalid name for one keystroke, and the walk below sees the new one.
		for (auto entry = State->Modules.begin(); entry != State->Modules.end();) {
			if (static_cast<uint32_t>(entry->first >> 32) != owner.Id()) {
				++entry;
				continue;
			}
			const core::Name name = core::Name::FromId(static_cast<uint32_t>(entry->first));
			const bool wanted =
				std::find(State->Demanded.begin(), State->Demanded.end(), name) != State->Demanded.end();
			if (wanted) {
				++entry;
				continue;
			}
			State->Changed.push_back(name);
			State->Edits.erase(entry->first);
			entry = State->Modules.erase(entry);
		}

		const auto names = [](const std::vector<core::Name> &list, core::Name name) {
			return std::ranges::find(list, name) != list.end();
		};
		// A first text on its way has no module above.
		std::erase_if(State->Edits, [&](const auto &entry) {
			return static_cast<uint32_t>(entry.first >> 32) == owner.Id() &&
				   !names(State->Demanded, core::Name::FromId(static_cast<uint32_t>(entry.first)));
		});
		// Without workers this is where an edit is compiled, so what nobody asks for any more
		// went before it.
		if (!State->Edits.empty() || !State->LensEdits.empty()) State->Behind.Poll();

		const uint64_t moduleStamp = scene::ShaderModuleStamp(store);
		const ShaderModuleResolver modules = [&store](std::string_view module) -> std::optional<std::string> {
			scene::ShaderText held = scene::ShaderModuleTextOf(store, core::Name(module));
			if (!held.Found) return std::nullopt;
			return std::move(held.Code);
		};
		State->Begun.clear();
		for (const core::Name &name : State->Demanded) {
			const uint64_t key = ModuleKey(name, owner);
			const auto found = State->Modules.find(key);
			const bool held = found != State->Modules.end();
			const auto cooked = State->Cooked.find(key);

			// Asked without the text, which is copied only for a shader that has to
			// be looked at. Failed overrides also record the attempt, so a retained
			// built-in does not trigger another compile until the selected source
			// changes.
			const scene::ShaderText head = scene::ShaderHeadOf(store, name);
			if (head.Found && !(head.Stock && cooked != State->Cooked.end())) {
				if (held && found->second.Authored && found->second.StoreIdentity == head.StoreIdentity &&
					found->second.AttemptSource == head.Source &&
					found->second.AttemptRevision == head.Revision &&
					found->second.AttemptModuleStamp == moduleStamp) {
					// Taken back before the newer text was there.
					State->Edits.erase(key);
					continue;
				}
				// On its way already, which many frames may ask before it is there.
				const auto made = State->Edits.find(key);
				if (edits == ShaderEdits::Behind && made != State->Edits.end() &&
					made->second->Work.Is(head, moduleStamp)) {
					if (!made->second->Done()) continue;
					State->Pending.push_back(std::move(made->second->Work));
					State->Pending.back().Compiled = true;
					State->Edits.erase(made);
					continue;
				}
			}
			// A shader already held draws on while its replacement compiles, so only
			// one never built waits.
			if (head.Found && !held && State->AwaitsBake(head, key, owner)) continue;

			const scene::ShaderText text = scene::ShaderTextOf(store, name);
			if (text.Found && !(text.Stock && cooked != State->Cooked.end())) {
				// The text compiled is the script with its modules in it, so editing a
				// module recompiles the scripts that include it and no others.
				ShaderAssembly assembled = AssembleShader(name.Text(), text.Code, modules);
				const std::string &identity = assembled.Error.empty() ? assembled.Forward : assembled.Error;
				const assets::ContentHash codeHash = assets::Hasher::Of(std::as_bytes(std::span(identity)));
				if (held && found->second.Authored && found->second.StoreIdentity == text.StoreIdentity &&
					found->second.AttemptSource == text.Source &&
					found->second.AttemptRevision == text.Revision &&
					found->second.AttemptCodeHash == codeHash) {
					found->second.AttemptModuleStamp = moduleStamp;
					continue;
				}
				if (held && found->second.Authored && found->second.AttemptCodeHash == codeHash &&
					(found->second.StoreIdentity != text.StoreIdentity || !text.Error.empty())) {
					// The same text in another store, such as a Play replica, or a graph
					// whose edit does not compile and which stands by its last text. A new
					// revision in the same store still compiles, as an edit should.
					found->second.StoreIdentity = text.StoreIdentity;
					found->second.AttemptSource = text.Source;
					found->second.AttemptRevision = text.Revision;
					found->second.AttemptModuleStamp = moduleStamp;
					if (!text.Error.empty()) found->second.AttemptError = text.Error;
					scene::SetShaderError(store, text.Source, found->second.AttemptError);
					continue;
				}

				Impl::PendingCompile pending{name, text, std::move(assembled), codeHash, moduleStamp};
				if (edits == ShaderEdits::Finish)
					State->Edits.erase(key);
				else if (!State->MakeBehind(pending, owner, State->Edits))
					continue;
				State->Pending.push_back(std::move(pending));
				continue;
			}

			// The script it came from is gone.
			State->Edits.erase(key);

			if (cooked != State->Cooked.end()) {
				if (!held || found->second.Authored || found->second.CodeHash != cooked->second.CodeHash) {
					State->Modules[ModuleKey(name, owner)] = cooked->second;
					State->Changed.push_back(name);
				}
				State->Modules[ModuleKey(name, owner)].StoreIdentity = store.Identity();
				continue;
			}

			// **Neither a built-in nor a missing name can change while the
			// engine runs**, so a held module of either kind is left alone. That
			// is what stops a typo being re-reported once a frame for the life
			// of a session.
			if (held && !found->second.Authored) {
				found->second.StoreIdentity = store.Identity();
				continue;
			}

			ShaderModule module;
			module.StoreIdentity = store.Identity();
			if (IsBuiltInShader(name.Text())) {
				module.BuiltIn = true;
				// SPIR-V, whatever the device takes. This library's output is
				// the intermediate the renderer then translates if it has to, so
				// a built-in and a `ShaderScript` reach `AddShaderVariant` as the
				// same kind of thing.
				module.SpirV = ReadWords(
					resources::Shader(std::string(name.Text()) + ".frag", resources::ShaderForm::SpirV),
					module.Error
				);
				if (module.Error.empty()) {
					module.CodeHash = assets::Hasher::Of(std::as_bytes(std::span(module.SpirV)));
					module.Capabilities = InspectShaderCapabilities(module.SpirV);
				}
			} else {
				// **Said out loud rather than passed over.** A misspelled shader
				// and a part deliberately left on the engine's default look
				// identical from the frame - `MissingTexture` makes the same
				// argument for a texture and exists for the same reason.
				module.Error = "no ShaderScript named '" + std::string(name.Text()) +
							   "' and the engine ships no shader of that name";
			}

			State->Modules[ModuleKey(name, owner)] = std::move(module);
			State->Changed.push_back(name);
		}

		if (!State->Begun.empty()) {
			(void)scene::IdleShaders(store, State->Idle);
			std::erase_if(State->Idle, [&](const core::Name &name) {
				return names(State->GuiDemanded, name);
			});
			State->StartBegun(State->Idle);
		}

		// **Every compile a caller waits for runs side by side.** Each is a glslang
		// parse plus optimisation of tens of kilobytes, so a world arriving
		// with several surfaces waits for the slowest compile, not their sum.
		State->Tasks.clear();
		for (auto &pending : State->Pending)
			if (!pending.Compiled) State->Plan(pending, owner, State->Tasks);
		State->MakeAll(State->Tasks);

		for (auto &pending : State->Pending) {
			const core::Name name = pending.Name;
			const scene::ShaderText &text = pending.Text;
			ShaderAssembly &assembled = pending.Assembled;
			CompiledAssembly &out = pending.Output;

			// The first failure in compile order is the one reported, and a
			// failed script keeps none of its stages.
			ShaderCompilation result;
			std::vector<uint32_t> gbuffer, bake;
			std::array<std::vector<uint32_t>, VERTEX_STAGE_COUNT> vertex;
			std::array<std::vector<uint32_t>, CONTENT_PROGRAM_COUNT - 1> content;
			const auto take = [&](ShaderCompilation &compiled, std::vector<uint32_t> &words) {
				if (result.Failed) return;
				if (compiled.Failed) {
					result.Failed = true;
					result.Error = std::move(compiled.Error);
				} else {
					words = std::move(compiled.SpirV);
				}
			};
			if (!assembled.Error.empty()) {
				result.Failed = true;
				result.Error = std::move(assembled.Error);
			} else {
				result = std::move(out.Forward);
				if (assembled.Surface) take(out.GBuffer, gbuffer);
				for (size_t index = 1; assembled.Content && index < assembled.ContentPrograms.size(); ++index)
					take(out.Content[index - 1], content[index - 1]);
				if (assembled.Surface && name.Text().starts_with("bake/")) take(out.Bake, bake);
				for (size_t stage = 0; stage < assembled.Vertex.size(); ++stage)
					if (!assembled.Vertex[stage].empty()) take(out.Vertex[stage], vertex[stage]);
			}

			ShaderModule &module = State->Modules[ModuleKey(name, owner)];
			const bool changed = ApplySourceCompilation(module, std::move(result), text, name);
			module.AttemptCodeHash = pending.CodeHash;
			module.AttemptModuleStamp = pending.ModuleStamp;
			if (module.AttemptError.empty()) module.AttemptError = text.Error;
			if (changed && module.Error.empty()) {
				module.GBufferSpirV = std::move(gbuffer);
				module.VertexSpirV = std::move(vertex);
				module.BakeSpirV = std::move(bake);
				// A change to Vertex alone is a change to the module.
				assets::Hasher hasher;
				hasher.Update(std::as_bytes(std::span(module.SpirV)));
				for (const auto &stage : module.VertexSpirV)
					hasher.Update(std::as_bytes(std::span(stage)));
				module.ContentSpirV = std::move(content);
				for (const auto &program : module.ContentSpirV)
					hasher.Update(std::as_bytes(std::span(program)));
				module.CodeHash = hasher.Finish();
				module.Content = assembled.Content;
				module.Pass = assembled.Pass;
				module.Compute = assembled.Compute;
				module.Images.clear();
				for (const std::string &image : assembled.Images)
					module.Images.emplace_back(image);
			}
			scene::SetShaderError(store, text.Source, module.AttemptError);
			if (changed) State->Changed.push_back(name);
		}
		State->Pending.clear();

		return State->Changed.size();
	}

	size_t ShaderLibrary::RefreshLenses(ecs::Store &store, core::Name owner, ShaderEdits edits) {
		State->LensChanged.clear();
		State->Pending.clear();
		State->Begun.clear();
		scene::DemandedLensShaders(store, State->LensDemanded);

		for (auto entry = State->LensModules.begin(); entry != State->LensModules.end();) {
			if (static_cast<uint32_t>(entry->first >> 32) != owner.Id()) {
				++entry;
				continue;
			}
			const core::Name name = core::Name::FromId(static_cast<uint32_t>(entry->first));
			const bool wanted = std::find(State->LensDemanded.begin(), State->LensDemanded.end(), name) !=
								State->LensDemanded.end();
			if (wanted) {
				++entry;
				continue;
			}
			State->LensChanged.push_back(name);
			entry = State->LensModules.erase(entry);
		}
		std::erase_if(State->LensEdits, [&](const auto &entry) {
			return static_cast<uint32_t>(entry.first >> 32) == owner.Id() &&
				   std::ranges::find(
					   State->LensDemanded, core::Name::FromId(static_cast<uint32_t>(entry.first))
				   ) == State->LensDemanded.end();
		});

		for (const core::Name &name : State->LensDemanded) {
			const scene::ShaderText text = scene::LensShaderTextOf(store, name);
			const auto found = State->LensModules.find(ModuleKey(name, owner));
			const bool held = found != State->LensModules.end();

			if (text.Found) {
				if (held && found->second.Authored && found->second.StoreIdentity == text.StoreIdentity &&
					found->second.AttemptSource == text.Source &&
					found->second.AttemptRevision == text.Revision) {
					continue;
				}
				const assets::ContentHash codeHash = assets::Hasher::Of(std::as_bytes(std::span(text.Code)));
				if (held && found->second.Authored && found->second.StoreIdentity != text.StoreIdentity &&
					found->second.AttemptCodeHash == codeHash) {
					// The same text in another store, such as a Play replica. A new
					// revision in the same store still compiles, as an edit should.
					found->second.StoreIdentity = text.StoreIdentity;
					found->second.AttemptSource = text.Source;
					found->second.AttemptRevision = text.Revision;
					continue;
				}

				// A lens is one whole fragment, as its author wrote it.
				ShaderAssembly whole;
				whole.Forward = text.Code;
				Impl::PendingCompile pending{name, text, std::move(whole), codeHash, 0};
				if (edits == ShaderEdits::Finish)
					State->LensEdits.erase(ModuleKey(name, owner));
				else if (!State->MakeBehind(pending, owner, State->LensEdits))
					continue;
				State->Pending.push_back(std::move(pending));
				continue;
			}

			State->LensEdits.erase(ModuleKey(name, owner));
			// A built-in or a missing name is stable until the world changes. An
			// authored module is not: its LensShader can be deleted while a live
			// ShaderLens still names it, so resolve the fallback rather than
			// retaining the removed source's old GPU pipeline.
			if (held && !found->second.Authored) {
				found->second.StoreIdentity = store.Identity();
				continue;
			}

			ShaderModule module;
			module.StoreIdentity = store.Identity();
			if (scene::IsBuiltInLensShader(name.Text())) {
				module.BuiltIn = true;
				module.SpirV = ReadWords(
					resources::Shader(std::string(name.Text()) + ".frag", resources::ShaderForm::SpirV),
					module.Error
				);
				if (module.Error.empty()) {
					module.CodeHash = assets::Hasher::Of(std::as_bytes(std::span(module.SpirV)));
					module.Capabilities = InspectShaderCapabilities(module.SpirV);
				}
			} else {
				module.Error = "no LensShader named '" + std::string(name.Text()) +
							   "' and the engine ships no lens shader of that name";
			}

			State->LensModules[ModuleKey(name, owner)] = std::move(module);
			State->LensChanged.push_back(name);
		}
		State->StartBegun({});

		State->Tasks.clear();
		for (auto &pending : State->Pending)
			if (!pending.Compiled) State->Plan(pending, owner, State->Tasks);
		State->MakeAll(State->Tasks);
		for (auto &pending : State->Pending) {
			ShaderModule &module = State->LensModules[ModuleKey(pending.Name, owner)];
			const bool changed =
				ApplySourceCompilation(module, std::move(pending.Output.Forward), pending.Text, pending.Name);
			module.AttemptCodeHash = pending.CodeHash;
			if (changed) State->LensChanged.push_back(pending.Name);
		}
		State->Pending.clear();

		return State->LensChanged.size();
	}

	const ShaderModule *ShaderLibrary::Find(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) {
			return nullptr;
		}
		const auto found = State->Modules.find(ModuleKey(name, owner));
		return found == State->Modules.end() ? nullptr : &found->second;
	}

	const ShaderModule *ShaderLibrary::FindLens(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) {
			return nullptr;
		}
		const auto found = State->LensModules.find(ModuleKey(name, owner));
		return found == State->LensModules.end() ? nullptr : &found->second;
	}

	size_t ShaderLibrary::DropOwner(core::Name owner) {
		State->Changed.clear();
		State->LensChanged.clear();
		if (!owner.IsValid()) return 0;
		const auto drop = [&](auto &modules, auto &changed) {
			for (auto entry = modules.begin(); entry != modules.end();) {
				if (static_cast<uint32_t>(entry->first >> 32) != owner.Id()) {
					++entry;
					continue;
				}
				changed.push_back(core::Name::FromId(static_cast<uint32_t>(entry->first)));
				entry = modules.erase(entry);
			}
			return changed.size();
		};
		const size_t materials = drop(State->Modules, State->Changed);
		for (Impl::EditTable *edits : {&State->Edits, &State->LensEdits})
			std::erase_if(*edits, [owner](const auto &entry) {
				return static_cast<uint32_t>(entry.first >> 32) == owner.Id();
			});
		std::erase_if(State->Cooked, [owner](const auto &entry) {
			return static_cast<uint32_t>(entry.first >> 32) == owner.Id();
		});
		std::erase_if(State->Baked, [owner](const auto &entry) {
			return static_cast<uint32_t>(entry.first >> 32) == owner.Id();
		});
		std::erase_if(State->Waiting, [owner](const auto &entry) {
			return static_cast<uint32_t>(entry.first >> 32) == owner.Id();
		});
		return materials + drop(State->LensModules, State->LensChanged);
	}

	bool ShaderLibrary::Making() const {
		// One that is done waits for its owner, who may not be drawn any more.
		const auto going = [](const Impl::EditTable &edits) {
			return std::ranges::any_of(edits, [](const auto &entry) { return !entry.second->Done(); });
		};
		return going(State->Edits) || going(State->LensEdits);
	}

	std::span<const core::Name> ShaderLibrary::Changed() const {
		return State->Changed;
	}

	std::span<const core::Name> ShaderLibrary::ChangedLenses() const {
		return State->LensChanged;
	}

	size_t ShaderLibrary::Size() const {
		return State->Modules.size();
	}

	size_t ShaderLibrary::LensSize() const {
		return State->LensModules.size();
	}
}
