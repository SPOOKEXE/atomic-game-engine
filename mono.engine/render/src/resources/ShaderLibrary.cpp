#include "resources/MaterialSamplerAdmission.hpp"

#include <engine/assets/Shader.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/content/Shaders.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <utility>

namespace engine::render {

	namespace {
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
		// **One compiler for the library rather than one per compile.** Building
		// a `shaderc` instance acquires its options and its include resolver;
		// `ShaderCompiler`'s own header says it is reusable, and a world being
		// edited compiles the same script repeatedly.
		ShaderCompiler Compiler;

		// Both ids are process-local. Names remain the serialized identity.
		std::unordered_map<uint64_t, ShaderModule> Modules;
		std::unordered_map<uint64_t, ShaderModule> Cooked;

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

		std::unordered_map<uint64_t, ShaderModule> LensModules;
		std::vector<core::Name> LensChanged;
		std::vector<core::Name> LensDemanded;

		Impl() {
			Compiler.SetOptimise(true);
		}
	};

	ShaderLibrary::ShaderLibrary() : State(std::make_unique<Impl>()) {}

	ShaderLibrary::~ShaderLibrary() = default;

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
		if (const auto error = AdmitCookedMaterialInterface(candidate.SpirV)) return error;
		candidate.Capabilities = InspectShaderCapabilities(candidate.SpirV);
		candidate.CodeHash = assets::Hasher::Of(std::as_bytes(std::span(candidate.SpirV)));
		State->Cooked[key] = std::move(candidate);
		// Logical accepted payload copies, separate from allocator residency.
		core::Metrics::Count("shader.cooked.installed_spirv_bytes", payload->Bytes.size());
		core::Metrics::Count("shader.cooked.installations", 1);
		return std::nullopt;
	}

	size_t ShaderLibrary::Refresh(ecs::Store &store, core::Name owner) {
		State->Changed.clear();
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
			entry = State->Modules.erase(entry);
		}

		const uint64_t moduleStamp = scene::ShaderModuleStamp(store);
		const ShaderModuleResolver modules = [&store](std::string_view module) -> std::optional<std::string> {
			scene::ShaderText held = scene::ShaderModuleTextOf(store, core::Name(module));
			if (!held.Found) return std::nullopt;
			return std::move(held.Code);
		};
		for (const core::Name &name : State->Demanded) {
			const scene::ShaderText text = scene::ShaderTextOf(store, name);
			const auto found = State->Modules.find(ModuleKey(name, owner));
			const bool held = found != State->Modules.end();

			if (text.Found) {
				// Failed overrides also record the attempt, so a retained built-in
				// does not trigger another compile until the selected source changes.
				if (held && found->second.Authored && found->second.StoreIdentity == text.StoreIdentity &&
					found->second.AttemptSource == text.Source &&
					found->second.AttemptRevision == text.Revision &&
					found->second.AttemptModuleStamp == moduleStamp) {
					continue;
				}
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
				if (held && found->second.Authored && found->second.StoreIdentity != text.StoreIdentity &&
					found->second.AttemptCodeHash == codeHash) {
					// The same text in another store, such as a Play replica. A new
					// revision in the same store still compiles, as an edit should.
					found->second.StoreIdentity = text.StoreIdentity;
					found->second.AttemptSource = text.Source;
					found->second.AttemptRevision = text.Revision;
					found->second.AttemptModuleStamp = moduleStamp;
					scene::SetShaderError(store, text.Source, found->second.AttemptError);
					continue;
				}

				ShaderCompilation result, gbuffer;
				std::array<std::vector<uint32_t>, 4> vertex;
				std::array<std::vector<uint32_t>, 5> content;
				std::vector<uint32_t> bake;
				if (!assembled.Error.empty()) {
					result.Failed = true;
					result.Error = std::move(assembled.Error);
				} else {
					result = State->Compiler.Compile(
						assembled.Forward,
						assembled.Compute ? ShaderStage::Compute : ShaderStage::Fragment,
						name.Text()
					);
					if (!result.Failed && assembled.Surface) {
						gbuffer =
							State->Compiler.Compile(assembled.GBuffer, ShaderStage::Fragment, name.Text());
						if (gbuffer.Failed) {
							result.Failed = true;
							result.Error = std::move(gbuffer.Error);
						}
					}
					// A content hook is compiled into every program it reaches.
					for (size_t index = 1;
						 !result.Failed && assembled.Content && index < assembled.ContentPrograms.size();
						 ++index) {
						auto compiled = State->Compiler.Compile(
							assembled.ContentPrograms[index],
							IsContentCompute(index) ? ShaderStage::Compute : ShaderStage::Fragment,
							name.Text()
						);
						if (compiled.Failed) {
							result.Failed = true;
							result.Error = std::move(compiled.Error);
						} else {
							content[index - 1] = std::move(compiled.SpirV);
						}
					}
					// Only a generated layer prefix is ever baked.
					if (!result.Failed && assembled.Surface && name.Text().starts_with("bake/")) {
						auto compiled =
							State->Compiler.Compile(assembled.Bake, ShaderStage::Fragment, name.Text());
						if (compiled.Failed) {
							result.Failed = true;
							result.Error = std::move(compiled.Error);
						} else {
							bake = std::move(compiled.SpirV);
						}
					}
					for (size_t stage = 0; !result.Failed && stage < assembled.Vertex.size(); ++stage) {
						if (assembled.Vertex[stage].empty()) continue;
						auto compiled = State->Compiler.Compile(
							assembled.Vertex[stage], ShaderStage::Vertex, name.Text()
						);
						if (compiled.Failed) {
							result.Failed = true;
							result.Error = std::move(compiled.Error);
						} else {
							vertex[stage] = std::move(compiled.SpirV);
						}
					}
				}

				ShaderModule &module = State->Modules[ModuleKey(name, owner)];
				const bool changed = ApplySourceCompilation(module, std::move(result), text, name);
				module.AttemptCodeHash = codeHash;
				module.AttemptModuleStamp = moduleStamp;
				if (changed && module.Error.empty()) {
					module.GBufferSpirV = std::move(gbuffer.SpirV);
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
				continue;
			}

			const auto cooked = State->Cooked.find(ModuleKey(name, owner));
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

		return State->Changed.size();
	}

	size_t ShaderLibrary::RefreshLenses(ecs::Store &store, core::Name owner) {
		State->LensChanged.clear();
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

				ShaderCompilation result =
					State->Compiler.Compile(text.Code, ShaderStage::Fragment, name.Text());
				ShaderModule &module = State->LensModules[ModuleKey(name, owner)];
				const bool changed = ApplySourceCompilation(module, std::move(result), text, name);
				module.AttemptCodeHash = codeHash;
				if (changed) State->LensChanged.push_back(name);
				continue;
			}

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
		std::erase_if(State->Cooked, [owner](const auto &entry) {
			return static_cast<uint32_t>(entry.first >> 32) == owner.Id();
		});
		return materials + drop(State->LensModules, State->LensChanged);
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
