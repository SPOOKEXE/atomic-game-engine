// The component catalogue, generated from the registry rather than written out.
//
// **A hand-maintained list of 136 components is wrong within a month, and wrong
// quietly.** Everything mechanical about a component - its registered name, its
// size, whether it is a tag, whether it can be serialised, whether it has a
// compact wire form, whether it has padding a raw writer would leak - is already
// in `ecs::Components`. This walks that table and writes it out.
//
// What a component is *for* is written in code, as an `ecs::ComponentDoc` table
// beside each module's registration and applied with `Components::Document`,
// so Studio can show the same text on hover; class properties carry theirs in
// `ecs::PropertyDoc` tables. Run with `--check` the tool regenerates and
// compares instead of writing, and it fails when a registered component or a
// class property has no description - which is what makes adding a component to the
// engine also add it to the catalogue, rather than leaving the catalogue to
// drift.
//
// **It writes the class properties too**, to `docs/api/properties.json`: what
// each one does and what a new instance holds in it, for the reference pages
// `scripts/docs-site` builds. `api-dump.json` has their types.
//
// `--missing` lists every component and every class property without a
// description, and exits 1 when there are any.
//
// **It also refuses a component that is saved, raw-serialised and padded at
// once**, which is the trio that leaks uninitialised bytes into an `.agame` and
// turns `just determinism` red a very long way from the type at fault. That was
// a paragraph in `docs/retired/ARCH_REVIEW.md` §D claiming to be a check until v0.19;
// the tool printed the two columns and compared neither.
//
// The pattern is `expected_graph.json`'s and `bindings`': a checked-in
// expectation, a tool that compares, and a rule that says if the two disagree
// the question is which one is wrong.
//
// Worth knowing, and the same caveat `bindings` carries: `expected_graph.json`
// does not track a bare `add_executable`, so this link row is reviewed here and
// nowhere else. Keep it short. A component registered by a *program* rather than
// by the engine - `mono.server` has two, `mono.client` one - is deliberately not
// covered, because linking a program library into a build tool to document three
// rows is a worse trade than saying so in the output.

#include <engine/core/Arguments.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/game/Values.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/replication/SnapshotBuffer.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/materials/Fur.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

	using engine::ecs::ComponentId;
	using engine::ecs::ComponentKind;
	using engine::ecs::Components;
	using engine::ecs::TypeDescriptor;

	// One row of the catalogue: what the registry knows, plus what it cannot.
	struct Row {
		std::string Name;
		std::string Module;
		uint32_t Size = 0;
		uint32_t Alignment = 1;
		bool Tag = false;
		bool Serialisable = false;
		bool RawSerialisation = false;
		bool Padded = false;
		uint32_t WireSize = 0;
		bool Hidden = false;
		std::string Purpose;
	};

	// The module a component belongs to is the part of its name before the
	// first dot. That is a convention rather than a rule the build checks, so a
	// name with no dot is reported as `(unprefixed)` rather than silently
	// filed somewhere - an unprefixed component is a finding, not a module.
	std::string ModuleOf(std::string_view name) {
		const size_t dot = name.find('.');
		return dot == std::string_view::npos ? std::string("(unprefixed)") : std::string(name.substr(0, dot));
	}

	// Registration order depends on which translation unit ran first, so the
	// output sorts by name. A document that reordered itself when a link line
	// moved would fail its own drift check for a reason nobody could act on -
	// the same argument `bindings::ComponentNames` makes.
	std::vector<Row> Collect() {
		std::vector<Row> rows;
		rows.reserve(Components::Count());

		for (uint32_t index = 0; index < static_cast<uint32_t>(Components::Count()); index++) {
			const TypeDescriptor &type = Components::Describe(ComponentId(index));

			Row row;
			row.Name = std::string(type.Name.Text());
			row.Module = ModuleOf(row.Name);
			row.Size = type.Size;
			row.Alignment = type.Alignment;
			row.Tag = type.Kind == ComponentKind::Tag;
			row.Serialisable = type.Serialisable;
			row.RawSerialisation = type.RawSerialisation;
			row.Padded = type.Padded;
			row.WireSize = type.Wire.Present() ? type.Wire.Size : 0;
			row.Hidden = Components::Hidden(ComponentId(index));
			row.Purpose = std::string(Components::Description(ComponentId(index)));
			rows.push_back(std::move(row));
		}

		std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
			return a.Module == b.Module ? a.Name < b.Name : a.Module < b.Module;
		});
		return rows;
	}

	void Registrations() {
		// **A `Store` first, because three of `ecs`'s own components are
		// registered lazily.** `Hierarchy`, `InstanceClass` and `InstanceName`
		// come from `RegisterInstanceComponents`, which is declared in
		// `ecs/src/` and so cannot be called from here; `Store`'s constructor
		// calls it, which is how every real program gets them. A catalogue
		// built without this is short by three and says nothing about it.
		const engine::ecs::Store store("componentdoc");
		(void)store;

		// Every engine-side entry point that registers components. Missing one
		// produces a catalogue that passes its own drift check while describing
		// less than the tree holds, which is the single failure mode this tool
		// exists to make impossible.
		engine::ecs::RegisterAttributeComponents();
		engine::world::RegisterMailboxTypes();
		engine::scene::RegisterSceneComponents();
		engine::weather::RegisterWeatherRuntimeComponents();
		engine::gui::RegisterGuiComponents();
		engine::physics::RegisterPhysicsComponents();
		engine::water::RegisterWaterTypes();
		engine::effects::RegisterEffectComponents();
		engine::vegetation::RegisterVegetationComponents();
		engine::graph::RegisterPipelineComponents();
		engine::script::RegisterScriptComponents();
		engine::replication::RegisterReplicationComponents();

		// **The classes too, because a class registration registers the
		// components it names.** `bindings` makes the same call for the same
		// reason: a table built from the component entry points alone describes
		// what a system reads and not what a world can hold.
		engine::scene::RegisterSceneClasses();
		engine::effects::RegisterEffectClasses();
		engine::inputactions::RegisterInputActionClasses();
		engine::vegetation::RegisterVegetationClasses();

		// The classes `RegisterSceneClasses` does not reach, as `bindings`
		// lists them, so `--missing` walks every property a script can name.
		(void)engine::scene::PartClass();
		(void)engine::scene::ShaderScriptClass();
		(void)engine::scene::ShaderModuleClass();
		(void)engine::scene::MaterialLayerClass();
		(void)engine::scene::FurClass();
		(void)engine::scene::MaterialGraphClass();
		(void)engine::scene::RenderPassClass();
		(void)engine::scene::RenderCameraClass();
		(void)engine::scene::LensShaderClass();
		(void)engine::scene::EditableMeshClass();
		(void)engine::scene::EditableImageClass();
		(void)engine::scene::ImageGraphClass();
		(void)engine::scene::ServiceClass();
		(void)engine::script::ScriptClass();
		(void)engine::gui::RegisterGuiClasses();
	}

	// One class property with no description, named by the class that
	// declares it.
	struct MissingProperty {
		std::string Class;
		std::string Property;
	};

	// Every class property without a description, reported once at the class
	// that declares it. An inherited property is the parent's to document; an
	// override that drops a parent's description is reported on the override.
	std::vector<MissingProperty> UndocumentedProperties() {
		using engine::ecs::Classes;
		using engine::ecs::ClassId;
		using engine::ecs::PropertyDescriptor;

		std::vector<MissingProperty> missing;
		for (uint32_t index = 0; index < static_cast<uint32_t>(Classes::Count()); index++) {
			const auto &info = Classes::Describe(ClassId(index));
			const std::span<const PropertyDescriptor> inherited =
				info.Parent.IsValid() ? Classes::Describe(info.Parent).Properties
									  : std::span<const PropertyDescriptor>{};
			for (const PropertyDescriptor &property : info.Properties) {
				if (!property.Description.empty()) {
					continue;
				}
				const auto parent = std::find_if(
					inherited.begin(), inherited.end(), [&](const PropertyDescriptor &candidate) {
						return candidate.Name == property.Name;
					}
				);
				if (parent != inherited.end() && parent->Description.empty()) {
					continue;
				}
				missing.push_back({std::string(info.Name.Text()), std::string(property.Spelling)});
			}
		}
		std::sort(missing.begin(), missing.end(), [](const MissingProperty &a, const MissingProperty &b) {
			return a.Class == b.Class ? a.Property < b.Property : a.Class < b.Class;
		});
		return missing;
	}

	// Prints every undocumented component and class property with counts per
	// module or class, and returns the exit status `--missing` reports.
	int ReportMissing(const std::vector<Row> &rows) {
		std::map<std::string, size_t> components;
		size_t componentTotal = 0;
		for (const Row &row : rows) {
			if (row.Purpose.empty()) {
				std::cout << "component " << row.Name << "\n";
				components[row.Module]++;
				componentTotal++;
			}
		}

		const std::vector<MissingProperty> properties = UndocumentedProperties();
		std::map<std::string, size_t> classes;
		for (const MissingProperty &missing : properties) {
			std::cout << "property " << missing.Class << "." << missing.Property << "\n";
			classes[missing.Class]++;
		}

		std::cout << "\n" << componentTotal << " component(s) without a description";
		for (const auto &[module, count] : components) {
			std::cout << (module == components.begin()->first ? ": " : ", ") << module << " " << count;
		}
		std::cout << "\n"
				  << properties.size() << " class propert" << (properties.size() == 1 ? "y" : "ies")
				  << " without a description";
		for (const auto &[name, count] : classes) {
			std::cout << (name == classes.begin()->first ? ": " : ", ") << name << " " << count;
		}
		std::cout << "\n";
		return componentTotal == 0 && properties.empty() ? 0 : 1;
	}

	// The value a new instance of a class holds in one property, as a game file
	// spells it. Empty when the property cannot be read on a new instance, and
	// for a reference, which starts as nil.
	std::string DefaultOf(
		const engine::ecs::Store &store,
		engine::ecs::Entity instance,
		const engine::ecs::PropertyDescriptor &property
	) {
		engine::game::PropertyValue value;
		if (property.Type == engine::ecs::PropertyType::Reference ||
			property.Type == engine::ecs::PropertyType::Opaque ||
			!engine::game::ReadProperty(store, instance, property, value)) {
			return {};
		}
		return engine::game::FormatValue(value);
	}

	// Every class with the properties it declares itself, as JSON. A property
	// an ancestor declares is the ancestor's to list, unless the class says
	// something else about it.
	std::string RenderProperties() {
		using engine::ecs::Classes;
		using engine::ecs::ClassId;
		using engine::ecs::PropertyDescriptor;

		// `ordered_json` keeps the keys below in the order written; the map
		// sorts the classes, whose ids depend on registration order.
		std::map<std::string, nlohmann::ordered_json> classes;
		for (uint32_t index = 0; index < static_cast<uint32_t>(Classes::Count()); index++) {
			const ClassId id(index);
			const auto &info = Classes::Describe(id);
			const std::span<const PropertyDescriptor> inherited =
				info.Parent.IsValid() ? Classes::Describe(info.Parent).Properties
									  : std::span<const PropertyDescriptor>{};

			// A world of its own, so one class's singletons are not another's defaults.
			engine::ecs::Store store("componentdoc");
			const engine::ecs::Entity instance = store.CreateInstance(id);

			std::map<std::string, nlohmann::ordered_json> properties;
			for (const PropertyDescriptor &property : info.Properties) {
				const auto parent = std::find_if(
					inherited.begin(), inherited.end(), [&](const PropertyDescriptor &candidate) {
						return candidate.Name == property.Name;
					}
				);
				if (!property.Scriptable ||
					(parent != inherited.end() && parent->Description == property.Description)) {
					continue;
				}
				nlohmann::ordered_json row;
				row["description"] = property.Description;
				if (const std::string value = DefaultOf(store, instance, property); !value.empty()) {
					row["default"] = value;
				}
				properties.emplace(property.Spelling, std::move(row));
			}

			nlohmann::ordered_json entry = nlohmann::ordered_json::object();
			if (!info.Retired.empty()) entry["retired"] = info.Retired;
			entry["properties"] = nlohmann::ordered_json::object();
			for (auto &[name, row] : properties)
				entry["properties"][name] = std::move(row);
			classes.emplace(info.Name.Text(), std::move(entry));
		}

		nlohmann::ordered_json out;
		out["_comment"] = "Generated by `just components`. Do not edit. Descriptions come from the "
						  "ecs::PropertyDoc tables beside each class.";
		out["classes"] = nlohmann::ordered_json::object();
		for (auto &[name, entry] : classes)
			out["classes"][name] = std::move(entry);
		return out.dump(1, '\t') + "\n";
	}

	std::string Yes(bool value) {
		return value ? "yes" : ".";
	}

	std::string Render(const std::vector<Row> &rows) {
		std::ostringstream out;

		out << "# ECS components\n\n";
		out << "**Generated by `just components`. Do not edit this file.** Every column comes\n";
		out << "from `ecs::Components` at runtime. The description and `hidden` come from the\n";
		out << "`ecs::ComponentDoc` table beside each module's component registration, which\n";
		out << "is where to write.\n\n";
		out << "**Components a *program* registers rather than the engine are absent**:\n";
		out << "`mono.server` has two and `mono.client` one, and linking a program library into\n";
		out << "a build tool to document three rows is the worse trade.\n\n";
		out << "A component registered by `Components::Of<T>()` rather than under an explicit\n";
		out << "name would appear here under the compiler's spelling of its type, in an\n";
		out << "`(unprefixed)` section. **That section being absent is the check**: such a name\n";
		out << "is stable within one build and nothing wider, and decision 21 says a name that\n";
		out << "crosses a save file is a string somebody chose. Four components were in that\n";
		out << "state until v0.19.\n\n";
		out << "| Column | Meaning |\n|---|---|\n";
		out << "| size | `sizeof`, in bytes. `0` is a tag: a type with no data that exists to be matched by "
			   "a query |\n";
		out << "| align | `alignof` |\n";
		out << "| save | has `Write`/`Read`, so a snapshot can carry it. A component without this refuses to "
			   "be saved rather than writing bytes that cannot be read back |\n";
		out << "| raw | `Write` copies the object representation. Padding and any process-local id inside it "
			   "reach the file, which is why `pad` below only matters here |\n";
		out << "| pad | has bytes no member occupies. `just components-check` refuses a component "
			   "that is `save` **and** `raw` **and** `pad` at once: that trio writes uninitialised "
			   "bytes into every `.agame` |\n";
		out << "| wire | bytes in the compact replication form. Blank means the wire carries `Write`'s bytes "
			   "unchanged |\n";
		out << "| hidden | internal bookkeeping Studio's Components panel leaves out unless View Hidden "
			   "Components is on |\n\n";

		std::string module;
		size_t undocumented = 0;
		for (const Row &row : rows) {
			if (row.Module != module) {
				module = row.Module;
				out << "\n## `" << module << "`\n\n";
				out << "| component | size | align | save | raw | pad | wire | hidden | what it is for |\n";
				out << "|---|---|---|---|---|---|---|---|---|\n";
			}

			out << "| `" << row.Name << "` | " << row.Size << " | " << row.Alignment << " | "
				<< Yes(row.Serialisable) << " | " << Yes(row.RawSerialisation) << " | " << Yes(row.Padded)
				<< " | ";
			if (row.WireSize > 0) {
				out << row.WireSize;
			} else {
				out << ".";
			}
			out << " | " << Yes(row.Hidden) << " | "
				<< (row.Purpose.empty() ? "**undocumented**" : row.Purpose) << " |\n";
			if (row.Purpose.empty()) {
				undocumented++;
			}
		}

		out << "\n---\n\n";
		out << rows.size() << " components registered by the engine, " << undocumented
			<< " without a description.\n";
		return out.str();
	}

	bool WriteFile(const std::filesystem::path &path, const std::string &text) {
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		if (!file) {
			return false;
		}
		file << text;
		return file.good();
	}

	std::string ReadFile(const std::filesystem::path &path) {
		std::ifstream file(path, std::ios::binary);
		if (!file) {
			return {};
		}
		return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	}

	// Replaces the `pad` cell of every component row with `?`.
	//
	// Used by `--check` on a toolchain without `__builtin_clear_padding` (AppleClang
	// on macOS; Linux builds are pinned to GCC), where every row would read `.` and
	// the catalogue GCC wrote would look stale. Masking both sides still compares every other
	// column. The cell is the sixth `|`-delimited field of a line opening "| `".
	std::string MaskPadColumn(const std::string &text) {
		std::string masked;
		masked.reserve(text.size());
		size_t start = 0;
		while (start < text.size()) {
			size_t end = text.find('\n', start);
			end = end == std::string::npos ? text.size() : end + 1;
			std::string line = text.substr(start, end - start);
			start = end;

			if (line.rfind("| `", 0) == 0) {
				size_t open = 0;
				for (int bar = 0; bar < 6 && open != std::string::npos; bar++) {
					open = line.find('|', bar == 0 ? 0 : open + 1);
				}
				const size_t close = open == std::string::npos ? open : line.find('|', open + 1);
				if (close != std::string::npos) {
					line.replace(open + 1, close - open - 1, " ? ");
				}
			}
			masked += line;
		}
		return masked;
	}

} // namespace

int main(int argc, char **argv) {
	engine::core::Log::Initialise("componentdoc");

	engine::core::Arguments arguments(
		"componentdoc", "atomic - generates the ECS component catalogue from the registry."
	);
	arguments.Flag("check", "Compare against the checked-in catalogue instead of writing it");
	arguments.Value("out", "FILE", "Where the catalogue is written");
	arguments.Value("properties", "FILE", "Where the class properties are written");
	arguments.Flag("missing", "List every component and class property without a description");

	const engine::core::Arguments::Result parsed = arguments.Parse(argc, argv);
	if (parsed.Ok && parsed.VersionRequested) {
		std::cout << arguments.VersionLine();
		return 0;
	}
	if (!parsed.Ok || parsed.HelpRequested) {
		return parsed.Ok ? 0 : 2;
	}
	if (parsed.DescribeRequested) {
		std::fputs(arguments.Describe().c_str(), stdout);
		return 0;
	}

	// `Get` hands back an optional, so the default lives in the `value_or`
	// rather than in a `Has` test that would read the option twice.
	const std::filesystem::path out{
		std::string(arguments.Get("out").value_or("docs/engine/ECS_COMPONENTS.md"))
	};

	const std::filesystem::path propertiesOut{
		std::string(arguments.Get("properties").value_or("docs/api/properties.json"))
	};

	Registrations();
	const std::vector<Row> rows = Collect();
	if (rows.empty()) {
		std::cerr << "no components registered - the catalogue would describe nothing.\n";
		return 2;
	}
	if (arguments.Has("missing")) {
		return ReportMissing(rows);
	}

	const std::string rendered = Render(rows);
	const std::string renderedProperties = RenderProperties();

	size_t undocumented = 0;
	for (const Row &row : rows) {
		if (row.Purpose.empty()) {
			undocumented++;
		}
	}

	// **Saved, raw-serialised and padded at once is a determinism bug waiting
	// for a scene big enough to notice it.**
	//
	// A raw serialiser copies the object representation, and a byte no member
	// occupies is a byte nobody initialised - so two runs of one scene write
	// different `.agame` bytes and `just determinism` reports it from
	// `mono.server` with no clue which type is at fault. Every component in this
	// engine that is raw-serialised names its padding as a `Reserved` run for
	// exactly this reason, and `ecs::HasPadding` is what notices when one stops.
	//
	// **The trio was clean when the catalogue landed and nothing checked it.**
	// `docs/retired/ARCH_REVIEW.md` §D said it was "checked every time the catalogue
	// regenerates"; the tool printed the two columns and compared neither, so
	// the rule was a paragraph. Root `AGENTS.md` rule 6 is what this closes.
	//
	// Two of the three are needed for a failure and the third is what makes it
	// reachable: `Padded` is meaningless for a type that is not trivially
	// copyable, `RawSerialisation` is what puts the bytes in a file, and
	// `Serialisable` is what makes a file happen at all.
	std::vector<std::string> leaky;
	for (const Row &row : rows) {
		if (row.Serialisable && row.RawSerialisation && row.Padded) {
			leaky.push_back(row.Name);
		}
	}

	// Reported whichever way the tool was run, because a generated catalogue
	// that quietly records a leak is worse than one that refuses.
	for (const std::string &name : leaky) {
		std::cerr << "'" << name
				  << "' is saved, raw-serialised and padded. Its padding reaches every .agame "
					 "uninitialised. Name the hole as a `Reserved` member, or give the type a "
					 "hand-written Write/Read pair.\n";
	}

	// Without `__builtin_clear_padding` every `pad` cell reads `.` and the leak
	// check above cannot fire. Writing would record that as fact, so refuse and
	// name the build that can answer; `--check` compares the other columns.
	const bool padding = engine::ecs::PaddingIsDetectable();

	if (!arguments.Has("check")) {
		if (!padding) {
			std::cerr << "this toolchain cannot detect padding (no __builtin_clear_padding), so the "
						 "`pad` column would be wrong. Regenerate on Linux, where builds use GCC.\n";
			return 2;
		}
		if (!WriteFile(out, rendered)) {
			std::cerr << "cannot write " << out << "\n";
			return 2;
		}
		if (!WriteFile(propertiesOut, renderedProperties)) {
			std::cerr << "cannot write " << propertiesOut << "\n";
			return 2;
		}
		std::cout << "componentdoc - " << rows.size() << " component(s) written to " << out << ", "
				  << undocumented << " undocumented\n";
		return leaky.empty() ? 0 : 1;
	}

	int status = 0;
	const std::string existing = ReadFile(out);
	const bool stale = padding ? existing != rendered : MaskPadColumn(existing) != MaskPadColumn(rendered);
	if (stale) {
		std::cerr << out.string() << " is out of date. Run `just components`.\n";
		status = 1;
	}
	if (ReadFile(propertiesOut) != renderedProperties) {
		std::cerr << propertiesOut.string() << " is out of date. Run `just components`.\n";
		status = 1;
	}
	if (undocumented > 0) {
		for (const Row &row : rows) {
			if (row.Purpose.empty()) {
				std::cerr << "'" << row.Name
						  << "' is registered and has no description. Add it to its module's "
							 "ecs::ComponentDoc table.\n";
			}
		}
		status = 1;
	}
	for (const MissingProperty &missing : UndocumentedProperties()) {
		std::cerr << "property '" << missing.Class << "." << missing.Property
				  << "' has no description. Add it to its class's ecs::PropertyDoc table.\n";
		status = 1;
	}
	if (!leaky.empty()) {
		status = 1;
	}
	if (status == 0 && !padding) {
		std::cout << "componentdoc ok - " << rows.size()
				  << " component(s), all documented with every class property. Padding NOT checked: this "
					 "toolchain has no "
					 "__builtin_clear_padding, run `just components-check` on Linux for that.\n";
	} else if (status == 0) {
		std::cout
			<< "componentdoc ok - " << rows.size()
			<< " component(s), all documented with every class property, none leaking padding into a save\n";
	}
	return status;
}
