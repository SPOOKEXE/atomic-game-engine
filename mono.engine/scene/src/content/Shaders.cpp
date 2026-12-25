#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/ContentEffect.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace engine::scene {

	namespace {
		// The GLSL, as a property, with the revision moved by the write.
		//
		// **`Computed` rather than `Property<&ShaderSource::Code>`, and the
		// difference is the counter.** A generated field setter writes the
		// string and nothing else, which would leave `Revision` saying the
		// shader had not changed - so a library holding the last revision it
		// compiled would go on drawing the previous one, for ever, and the
		// symptom is an edit that does nothing.
		ecs::PropertyDescriptor SourceProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Source");
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ShaderSource>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const ShaderSource *held = store.Get<ShaderSource>(instance);
				if (held == nullptr) {
					return false;
				}
				*static_cast<std::string *>(out) = held->Code;
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				return SetShaderSource(store, instance, *static_cast<const std::string *>(value));
			};
			return property;
		}

		// How many times the source has been written, read-only.
		//
		// **Read-only rather than absent**, because it is the number a consumer
		// acts on and a consumer that cannot see it cannot be debugged: a shader
		// that will not recompile is either a revision that is not moving or a
		// compile that is failing, and those have different fixes. Writable it
		// would be a way to make the library skip a real edit.
		ecs::PropertyDescriptor RevisionProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Revision");
			property.Type = ecs::PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ShaderSource>()});
			property.Writable = false;

			// **Empty, and deliberately not `Reads`.** `Writes` reaches the
			// bindings manifest, so a read-only property naming a component
			// there would tell every script author that setting it moves
			// storage it cannot even be given a value for -
			// `TrianglesCountProperty`'s own comment carries the argument.
			// Caught by `mono.tools/bindings` only once something finally
			// called `ShaderScriptClass()` from that tool's own bootstrap -
			// see `main.cpp`'s own comment on why nothing had, until now.
			property.Writes = &ecs::ComponentSet::Intern({});

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const ShaderSource *held = store.Get<ShaderSource>(instance);
				if (held == nullptr) {
					return false;
				}
				*static_cast<int32_t *>(out) = static_cast<int32_t>(held->Revision);
				return true;
			};
			return property;
		}

		ecs::PropertyDescriptor CompileErrorProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("CompileError");
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ShaderSource>()});
			property.Writable = false;
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				if (store.Get<ShaderSource>(instance) == nullptr) return false;
				*static_cast<std::string *>(out) = ShaderErrorOf(store, instance);
				return true;
			};
			return property;
		}

		// `BakedShader` as a property: naming an asset adds the row, and an empty
		// name takes it away.
		ecs::PropertyDescriptor BakedShaderProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("BakedShader");
			property.Type = ecs::PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Kind = ecs::PropertyKind::Structural;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<BakedShader>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const BakedShader *baked = store.Get<BakedShader>(instance);
				*static_cast<core::Name *>(out) = baked == nullptr ? core::Name{} : baked->Asset;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const core::Name asset = *static_cast<const core::Name *>(value);
				if (asset.IsValid() && !asset.Text().empty())
					store.Set(instance, BakedShader{asset});
				else if (store.Has<BakedShader>(instance))
					store.Remove<BakedShader>(instance);
				return true;
			};
			return property;
		}

		core::Name BakedShaderOf(const ecs::Store &store, ecs::Entity source) {
			const BakedShader *baked = store.Get<BakedShader>(source);
			return baked == nullptr ? core::Name{} : baked->Asset;
		}

		// The class, built once for the process.
		//
		// A function-local static in `ShaderScriptClass`, so the class exists
		// before the first caller reads an id from it - `RegisterScriptClasses`
		// is the pattern and carries the reason.
		ecs::ClassId RegisterShaderScriptClass() {
			// Through `EnsureClassTree` rather than registering `Instance`
			// again, and it registers this module's components on the way - a
			// class is a set of component ids and cannot be declared before
			// they exist.
			EnsureClassTree();

			const ecs::ClassId instance = ecs::Classes::Find(core::Name("Instance"));

			// **An `Instance` and not a `PVInstance`**, for `Attachment`'s
			// reason: it has no place in the world of its own, and a
			// `Transform` on this row would be a second opinion about where the
			// thing that uses it is.
			const std::array source{ecs::Components::Of<ShaderSource>()};
			const ecs::ClassId script = ecs::Classes::Register("ShaderScript", instance, source);

			ecs::Classes::Computed(script, SourceProperty());
			ecs::Classes::Computed(script, RevisionProperty());
			ecs::Classes::Computed(script, CompileErrorProperty());
			(void)ecs::Classes::SetPropertiesTag(script, "CompileError", core::Name("Data"));
			(void)ecs::Classes::SetPropertiesTag(script, "Source", core::Name("Rendering"));
			(void)ecs::Classes::SetPropertiesTag(script, "Revision", core::Name("Data"));
			constexpr ecs::PropertyDoc SCRIPT_PROPERTY_DOCS[] = {
				{"Source",
				 "The GLSL fragment code; a Material whose Shader names this script draws with it."},
				{"Revision", "How many times Source has been written, read-only; a new value recompiles."},
				{"CompileError",
				 "Why the latest Source did not compile on this machine, or empty, read-only."},
			};
			ecs::Classes::Document(script, SCRIPT_PROPERTY_DOCS);
			return script;
		}

		ecs::ClassId RegisterShaderModuleClass() {
			EnsureClassTree();
			const ecs::ClassId instance = ecs::Classes::Find(core::Name("Instance"));
			const std::array source{ecs::Components::Of<ShaderSource>()};
			const ecs::ClassId module = ecs::Classes::Register("ShaderModule", instance, source);
			ecs::Classes::Computed(module, SourceProperty());
			ecs::Classes::Computed(module, RevisionProperty());
			(void)ecs::Classes::SetPropertiesTag(module, "Source", core::Name("Rendering"));
			(void)ecs::Classes::SetPropertiesTag(module, "Revision", core::Name("Data"));
			constexpr ecs::PropertyDoc MODULE_PROPERTY_DOCS[] = {
				{"Source", "GLSL that shaders #include by this instance's name."},
				{"Revision", "How many times Source has been written, read-only."},
			};
			ecs::Classes::Document(module, MODULE_PROPERTY_DOCS);
			return module;
		}

		// A material graph: its document is the Source; it compiles to a surface.
		ecs::ClassId RegisterMaterialGraphClass() {
			EnsureClassTree();
			const ecs::ClassId instance = ecs::Classes::Find(core::Name("Instance"));
			const std::array source{ecs::Components::Of<ShaderSource>()};
			const ecs::ClassId graph = ecs::Classes::Register("MaterialGraph", instance, source);
			ecs::Classes::Computed(graph, SourceProperty());
			ecs::Classes::Computed(graph, RevisionProperty());
			ecs::Classes::Computed(graph, CompileErrorProperty());
			ecs::Classes::Computed(graph, BakedShaderProperty());
			(void)ecs::Classes::SetPropertiesTag(graph, "BakedShader", core::Name("Rendering"));
			(void)ecs::Classes::SetPropertiesTag(graph, "Source", core::Name("Rendering"));
			(void)ecs::Classes::SetPropertiesTag(graph, "Revision", core::Name("Data"));
			(void)ecs::Classes::SetPropertiesTag(graph, "CompileError", core::Name("Data"));
			constexpr ecs::PropertyDoc GRAPH_PROPERTY_DOCS[] = {
				{"Source",
				 "The graph document, one statement per line, compiled to a surface a Material names."},
				{"Revision", "How many times Source has been written, read-only; a new value recompiles."},
				{"CompileError",
				 "Why the latest Source did not compile on this machine, or empty, read-only."},
				{"BakedShader",
				 "The .ashader asset holding this graph's compiled shaders, or empty; text it does not hold "
				 "is "
				 "compiled."},
			};
			ecs::Classes::Document(graph, GRAPH_PROPERTY_DOCS);
			return graph;
		}

		ecs::ClassId RegisterLensShaderClass() {
			EnsureClassTree();

			const ecs::ClassId instance = ecs::Classes::Find(core::Name("Instance"));
			const std::array source{ecs::Components::Of<ShaderSource>()};
			const ecs::ClassId lens = ecs::Classes::Register("LensShader", instance, source);

			// The source surface is intentionally shared. The class determines the
			// shader contract, while the revision-on-write rule remains one rule.
			ecs::Classes::Computed(lens, SourceProperty());
			ecs::Classes::Computed(lens, RevisionProperty());
			(void)ecs::Classes::SetPropertiesTag(lens, "Source", core::Name("Rendering"));
			(void)ecs::Classes::SetPropertiesTag(lens, "Revision", core::Name("Data"));
			constexpr ecs::PropertyDoc LENS_PROPERTY_DOCS[] = {
				{"Source", "The GLSL lens program, compiled against the lens pass's own bindings."},
				{"Revision", "How many times Source has been written, read-only; a new value recompiles."},
			};
			ecs::Classes::Document(lens, LENS_PROPERTY_DOCS);
			return lens;
		}
	}

	ecs::ClassId ShaderScriptClass() {
		static const ecs::ClassId script = RegisterShaderScriptClass();
		return script;
	}

	ecs::ClassId MaterialGraphClass() {
		static const ecs::ClassId graph = RegisterMaterialGraphClass();
		return graph;
	}

	ecs::ClassId ShaderModuleClass() {
		static const ecs::ClassId module = RegisterShaderModuleClass();
		return module;
	}

	std::optional<std::string_view> StockShaderModule(std::string_view name) {
		// Lagarde's wet response over whatever the stack has so far. On an
		// upward face with `wetPuddles` set, the soaked water is the standing
		// level and fills the height map's hollows first.
		static constexpr std::string_view WET = R"glsl(#include "engine/wet"
#pragma parameter float wetPuddles = 0
void Layer(SurfaceInput i, inout SurfaceOutput o) {
	vec4 state = SurfaceWetnessAt(i);
	if (wetPuddles > 0.5) {
		float height = lighting.Surface.z > 0.5 ? texture(heightMap, i.UV).r : o.Height;
		float water = PuddleWater(state.y, height, height);
		ApplyWetness(o, max(state.x, water), state.y, WetnessPorosity());
		ApplyStandingWater(o, i, water);
	} else {
		ApplyWetness(o, state.x, state.y, WetnessPorosity());
	}
}
)glsl";
		// Drops drawn as lenses, procedural and from `SetDrops`.
		static constexpr std::string_view RAIN_DROPS = R"glsl(#include "engine/raindrops"
#pragma parameter float dropsMetresPerUv = 0
void Layer(SurfaceInput i, inout SurfaceOutput o) {
	ApplyRainDrops(o, i, dropsMetresPerUv);
}
)glsl";
		if (name == "Wet") return WET;
		if (name == "RainDrops") return RAIN_DROPS;
		return std::nullopt;
	}

	std::optional<std::string_view> StockSurfaceShader(std::string_view name) {
		const auto files = StockShaderFiles();
		const auto found = std::ranges::find(files, name, &StockShaderFile::Name);
		if (found == files.end()) return std::nullopt;
		return found->Source;
	}

	ShaderText ShaderModuleTextOf(ecs::Store &store, const core::Name &name) {
		if (!name.IsValid()) return {};
		const ecs::ClassId moduleClass = ShaderModuleClass();
		ecs::Entity found = ecs::NULL_ENTITY;
		store.Each<const ShaderSource>([&](ecs::Entity entity, const ShaderSource &) {
			if (!store.IsA(entity, moduleClass) || store.InstanceNameOf(entity) != name) return;
			if (found == ecs::NULL_ENTITY || entity.Id < found.Id) found = entity;
		});
		const ShaderSource *held = found == ecs::NULL_ENTITY ? nullptr : store.Get<ShaderSource>(found);
		if (held == nullptr) {
			const ecs::Entity graph = MaterialGraphNamed(store, name);
			const CompiledGraphs::Entry *compiled = CompiledGraphOf(store, graph);
			if (compiled != nullptr && !compiled->Functions.empty())
				return ShaderText{
					.Code = compiled->Functions,
					.StoreIdentity = store.Identity(),
					.Source = graph,
					.Revision = compiled->Revision,
					.Found = true
				};
			// A world's own module of the name wins; the stock one answers otherwise.
			const auto stock = StockShaderModule(name.Text());
			if (!stock) return {};
			return ShaderText{
				.Code = std::string(*stock), .StoreIdentity = store.Identity(), .Revision = 1, .Found = true
			};
		}
		return ShaderText{
			.Code = held->Code,
			.StoreIdentity = store.Identity(),
			.Source = found,
			.Revision = held->Revision,
			.Found = true
		};
	}

	uint64_t ShaderModuleStamp(ecs::Store &store) {
		const ecs::ClassId moduleClass = ShaderModuleClass();
		const ecs::ClassId graphClass = MaterialGraphClass();
		// A sum, so archetype order does not matter.
		uint64_t stamp = 0;
		store.Each<const ShaderSource>([&](ecs::Entity entity, const ShaderSource &source) {
			// Only a graph with functions is a module. The word is looked for in the text
			// rather than compiled for: a false hit costs one more assembly.
			if (!store.IsA(entity, moduleClass) &&
				(!store.IsA(entity, graphClass) || source.Code.find("function") == std::string::npos))
				return;
			uint64_t row = entity.Id * 0x9E3779B97F4A7C15ull;
			row ^= (uint64_t(store.InstanceNameOf(entity).Id()) << 32) | source.Revision;
			row *= 0xBF58476D1CE4E5B9ull;
			stamp += row ^ (row >> 29);
		});
		return stamp;
	}

	void SetShaderError(ecs::Store &store, ecs::Entity script, std::string_view error) {
		// An engine shader has no row to report on.
		if (script == ecs::NULL_ENTITY) return;
		ShaderDiagnostics *held = store.ResourceMutable<ShaderDiagnostics>();
		if (held == nullptr) {
			if (error.empty()) return;
			store.SetResource(ShaderDiagnostics{});
			held = store.ResourceMutable<ShaderDiagnostics>();
		}
		if (error.empty())
			held->Errors.erase(script.Id);
		else
			held->Errors[script.Id] = std::string(error);
	}

	std::string ShaderErrorOf(const ecs::Store &store, ecs::Entity script) {
		if (const CompiledGraphs *graphs = store.Resource<CompiledGraphs>()) {
			const auto found = graphs->Entries.find(script.Id);
			if (found != graphs->Entries.end() && !found->second.Error.empty()) return found->second.Error;
		}
		const ShaderDiagnostics *held = store.Resource<ShaderDiagnostics>();
		if (held == nullptr) return {};
		const auto found = held->Errors.find(script.Id);
		return found == held->Errors.end() ? std::string{} : found->second;
	}

	ecs::ClassId LensShaderClass() {
		static const ecs::ClassId lens = RegisterLensShaderClass();
		return lens;
	}

	ecs::Entity ShaderScriptNamed(ecs::Store &store, const core::Name &name) {
		if (!name.IsValid()) {
			return ecs::NULL_ENTITY;
		}

		// **The lowest entity id wins**, so a world holding two scripts of one
		// name resolves the same way every run. `ScriptsIn` sorts its result for
		// the same reason: an archetype walk reorders itself the first time an
		// unrelated component is added to one of the rows.
		ecs::Entity found = ecs::NULL_ENTITY;
		const ecs::ClassId scriptClass = ShaderScriptClass();
		store.Each<const ShaderSource>([&](ecs::Entity entity, const ShaderSource &) {
			if (!store.IsA(entity, scriptClass) || store.InstanceNameOf(entity) != name) {
				return;
			}
			if (found == ecs::NULL_ENTITY || entity.Id < found.Id) {
				found = entity;
			}
		});
		return found;
	}

	ecs::Entity LensShaderNamed(ecs::Store &store, const core::Name &name) {
		if (!name.IsValid()) {
			return ecs::NULL_ENTITY;
		}

		const ecs::ClassId lensClass = LensShaderClass();
		ecs::Entity found = ecs::NULL_ENTITY;
		store.Each<const ShaderSource>([&](ecs::Entity entity, const ShaderSource &) {
			if (!store.IsA(entity, lensClass) || store.InstanceNameOf(entity) != name) {
				return;
			}
			if (found == ecs::NULL_ENTITY || entity.Id < found.Id) {
				found = entity;
			}
		});
		return found;
	}

	ShaderText ShaderTextOf(ecs::Store &store, const core::Name &name) {
		const ecs::Entity script = ShaderScriptNamed(store, name);
		if (script == ecs::NULL_ENTITY && name.IsValid()) {
			// A material graph, compiled once per revision.
			const ecs::Entity graph = MaterialGraphNamed(store, name);
			if (const CompiledGraphs::Entry *compiled = CompiledGraphOf(store, graph))
				return ShaderText{
					// One that never compiled is a surface that says why.
					.Code = !compiled->Code.empty()
								? compiled->Code
								: "#error " + compiled->Error +
									  "\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) {}\n",
					.StoreIdentity = store.Identity(),
					.Source = graph,
					.Revision = compiled->Revision,
					.Found = true,
					.Error = compiled->Error,
					.Baked = BakedShaderOf(store, graph)
				};
		}
		if (script == ecs::NULL_ENTITY) {
			// A layer stack's generated surface, named by its stack.
			if (const LayeredShaders *layered = store.Resource<LayeredShaders>()) {
				const auto found = layered->Surfaces.find(name.Id());
				if (name.IsValid() && found != layered->Surfaces.end())
					return ShaderText{
						.Code = found->second.Source,
						.StoreIdentity = store.Identity(),
						.Source = found->second.Reporter,
						.Revision = found->second.Revision,
						.Found = true,
						.Baked = BakedShaderOf(store, found->second.Reporter)
					};
			}
			if (const auto stock = StockSurfaceShader(name.Text()))
				return ShaderText{
					.Code = std::string(*stock),
					.StoreIdentity = store.Identity(),
					.Revision = 1,
					.Found = true,
					.Stock = true
				};
			return {};
		}

		const ShaderSource *held = store.Get<ShaderSource>(script);
		if (held == nullptr) {
			return {};
		}
		return ShaderText{
			.Code = held->Code,
			.StoreIdentity = store.Identity(),
			.Source = script,
			.Revision = held->Revision,
			.Found = true
		};
	}

	ShaderText LensShaderTextOf(ecs::Store &store, const core::Name &name) {
		const ecs::Entity shader = LensShaderNamed(store, name);
		if (shader == ecs::NULL_ENTITY) {
			return {};
		}

		const ShaderSource *held = store.Get<ShaderSource>(shader);
		if (held == nullptr) {
			return {};
		}
		return ShaderText{
			.Code = held->Code,
			.StoreIdentity = store.Identity(),
			.Source = shader,
			.Revision = held->Revision,
			.Found = true
		};
	}

	bool SetShaderSource(ecs::Store &store, ecs::Entity script, std::string_view code) {
		ShaderSource *held = store.GetMutable<ShaderSource>(script);
		if (held == nullptr) {
			return false;
		}

		// **The counter moves even when the text is identical**, and that is
		// deliberate: comparing first would make the revision mean "the source
		// differs from last time", which is a second answer to a question the
		// library already asks by holding the revision it compiled. One writer,
		// one meaning - this counts writes.
		held->Code.assign(code);
		held->Revision++;
		return true;
	}

	namespace {
		void SortUnique(std::vector<core::Name> &names) {
			// By id rather than by text: a `core::Name` is already an integer in
			// this process, and the order only has to be stable rather than
			// alphabetical.
			std::sort(names.begin(), names.end(), [](const core::Name &left, const core::Name &right) {
				return left.Id() < right.Id();
			});
			names.erase(std::unique(names.begin(), names.end()), names.end());
		}
	}

	size_t DemandedSurfaceShaders(ecs::Store &store, std::vector<core::Name> &out) {
		out.clear();

		// **Walked over the materials**, which is what a world asks for rather
		// than what it holds - the header carries the argument.
		store.Each<const MaterialRef>([&out](ecs::Entity, const MaterialRef &material) {
			// One with keywords is drawn by the surface generated for them, which is
			// below when a part wears it, so its plain shader is not built for it.
			const bool switched = material.Keywords.IsValid() && !material.Keywords.Text().empty();
			if (material.Shader.IsValid() && !switched) out.push_back(material.Shader);
		});
		store.Each<const ContentEffect>([&out](ecs::Entity, const ContentEffect &effect) {
			if (effect.Shader.IsValid()) out.push_back(effect.Shader);
		});
		if (const LayeredShaders *layered = store.Resource<LayeredShaders>())
			for (const auto &[id, surface] : layered->Surfaces)
				out.push_back(core::Name::FromId(id));
		SortUnique(out);
		return out.size();
	}

	size_t IdleSurfaceShaders(ecs::Store &store, std::vector<core::Name> &out) {
		if (DemandedSurfaceShaders(store, out) == 0) return 0;
		std::vector<core::Name> drawn;
		(void)DemandedPassShaders(store, drawn);
		drawn.push_back(PostProcessShaderOf(store));
		std::unordered_set<uint32_t> ids;
		for (const core::Name &name : drawn)
			ids.insert(name.Id());
		// Every drawn row takes its shader from here, once its material is resolved.
		store.Each<const SurfaceAppearance>([&ids](ecs::Entity, const SurfaceAppearance &row) {
			if (row.Shader.IsValid()) ids.insert(row.Shader.Id());
		});
		store.Each<const ContentEffect>([&ids](ecs::Entity, const ContentEffect &effect) {
			if (effect.Shader.IsValid()) ids.insert(effect.Shader.Id());
		});
		if (const LayeredShaders *layered = store.Resource<LayeredShaders>())
			for (const auto &[id, surface] : layered->Surfaces)
				ids.insert(id);
		std::erase_if(out, [&ids](const core::Name &name) { return ids.contains(name.Id()); });
		return out.size();
	}

	size_t DemandedShaders(ecs::Store &store, std::vector<core::Name> &out) {
		(void)DemandedSurfaceShaders(store, out);

		// The screen's own shader, asked for the identical way - a resource
		// rather than a row, so it is a plain read rather than a walk.
		const core::Name postProcess = PostProcessShaderOf(store);
		if (postProcess.IsValid()) out.push_back(postProcess);
		std::vector<core::Name> passes;
		(void)DemandedPassShaders(store, passes);
		out.insert(out.end(), passes.begin(), passes.end());
		SortUnique(out);
		return out.size();
	}

	core::Name PostProcessShaderOf(const ecs::Store &store) {
		const PostProcessing *held = store.Resource<PostProcessing>();
		return held == nullptr ? core::Name{} : held->Shader;
	}

	void SetPostProcessShader(ecs::Store &store, const core::Name &name) {
		PostProcessing *held = store.ResourceMutable<PostProcessing>();
		if (held == nullptr) {
			store.SetResource(PostProcessing{name});
			return;
		}
		held->Shader = name;
	}
}
