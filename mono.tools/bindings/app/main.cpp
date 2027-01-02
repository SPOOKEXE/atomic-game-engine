// The bindings manifest, and the type declarations generated from it.
//
// **One source of truth for what a class is and what a property costs.** The
// class table already holds all of it - `ecs::Classes` knows the tree,
// `PropertyDescriptor` knows the types and the components each side touches -
// so this writes that out rather than restating it. A second hand-maintained
// list of what a script can touch is the thing this exists to prevent.
//
// **No offsets, and that is a property of the design rather than a choice made
// here.** A property is a conversion, so there is no byte offset to leak; every
// identity in the output is a string, which is rule 4 satisfied by construction
// instead of by a disclaimer about which fields survive a recompile.
//
// Run with `--check` it regenerates and compares instead of writing, which is
// what `just bindings-check` uses. The pattern is `expected_graph.json`'s: a
// checked-in expectation, a tool that compares, and a rule that says if the two
// disagree the question is which one is wrong.

#include "InputDeclarations.hpp"
#include "MathDeclarations.hpp"

#include <engine/core/Arguments.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Part.hpp>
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
#include <engine/scene/materials/ScatterStyle.hpp>
#include <engine/script/Datatypes.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/ServiceCatalogue.hpp>
#include <engine/script/Vocabulary.hpp>
#include <engine/vegetation/Layer.hpp>

#include <algorithm>
#include <apidump/ApiDump.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

	using engine::ecs::Classes;
	using engine::ecs::ClassId;
	using engine::ecs::ClassInfo;
	using engine::ecs::PropertyDescriptor;
	using engine::ecs::PropertyKind;
	using engine::ecs::PropertyType;

	// The format's own version, carried from the first commit.
	//
	// v0.4 bumped a snapshot format and argued that one bump beats two. A
	// manifest that shipped unversioned would make the first change to it an
	// archaeology problem.
	constexpr int MANIFEST_VERSION = 1;

	const char *TypeName(PropertyType type) {
		switch (type) {
		case PropertyType::Bool:
			return "bool";
		case PropertyType::Int32:
			return "int32";
		case PropertyType::Int64:
			return "int64";
		case PropertyType::Float:
			return "float";
		case PropertyType::Double:
			return "double";
		case PropertyType::Name:
			return "Name";
		case PropertyType::String:
			return "String";
		case PropertyType::Enum:
			return "enum";
		case PropertyType::Reference:
			return "Instance";
		case PropertyType::Vector3:
			return "Vector3";
		case PropertyType::CFrame:
			return "CFrame";
		case PropertyType::Color3:
			return "Color3";
		case PropertyType::Vector2:
			return "Vector2";
		case PropertyType::UDim:
			return "UDim";
		case PropertyType::UDim2:
			return "UDim2";
		case PropertyType::Rect:
			return "Rect";
		case PropertyType::NumberRange:
			return "NumberRange";
		case PropertyType::NumberSequence:
			return "NumberSequence";
		case PropertyType::ColorSequence:
			return "ColorSequence";
		case PropertyType::Ray:
			return "Ray";
		case PropertyType::Opaque:
			break;
		}
		return "opaque";
	}

	const char *KindName(PropertyKind kind) {
		switch (kind) {
		case PropertyKind::Field:
			return "field";
		case PropertyKind::Computed:
			return "computed";
		case PropertyKind::Structural:
			return "structural";
		case PropertyKind::Resource:
			return "resource";
		}
		return "field";
	}

	// The script type a property's value appears as, per language.
	//
	// **Takes the descriptor rather than the type**, because an `Enum` property
	// has no single answer: its script type is the enum it names, and that is
	// carried on the descriptor. A function of the type alone could only have
	// said `EnumItem`, which is the shape and not the type - and would have
	// given an author completion for every enum in the engine at once.
	std::string LuauType(const PropertyDescriptor &property) {
		if (property.Type == PropertyType::Reference && property.ReferenceClass.IsValid()) {
			return std::string(property.ReferenceClass.Text());
		}

		if (property.Type == PropertyType::Enum) {
			// **`Enum.Material`, the same as the TypeScript half**, and getting
			// here took a correction worth recording rather than editing out.
			//
			// This used to emit `Enum_Material` with a comment arguing that Luau
			// *could not* express the dotted form. That was wrong. What is true is
			// that a **definitions file** cannot declare one: `loadDefinitionFile`
			// only ever writes `exportedTypeBindings[name]`, a flat name, and
			// there is no `declare` syntax for anything else.
			//
			// What resolves `Enum.Material` is `Scope::lookupImportedType("Enum",
			// "Material")` - the `importedTypeBindings` map, which `require`
			// populates and which a **host** may populate directly. That is
			// precisely what Roblox does, and it is what
			// `mono.tools/scriptcheck` now does: it walks the `Enum_*` types this
			// file emits and aliases each under the `Enum` prefix.
			//
			// **The declaration file keeps the flat name and scripts get both**,
			// which is forced by the order things happen in rather than chosen.
			// The aliases are registered *after* `loadDefinitionFile` returns -
			// they are built by walking the `Enum_*` types it created - so this
			// file cannot use the dotted form in its own declarations. Emitting it
			// here made the file fail to load with "Unknown type
			// 'Enum.AspectType'" before a single script was checked.
			//
			// So: the vocabulary is declared flat, and `Enum.Material` is an alias
			// pointing at the same `TypeFun`. A script may write either, and they
			// are the same type rather than two that agree.
			return std::string("Enum_") + property.EnumName.Text().data();
		}

		switch (property.Type) {
		case PropertyType::Bool:
			return "boolean";
		case PropertyType::Int32:
		case PropertyType::Int64:
		case PropertyType::Float:
		case PropertyType::Double:
			return "number";
		case PropertyType::Name:
		case PropertyType::String:
			// **The same word in both languages, and it should be.** Whether
			// the engine interns text or owns it is a storage decision an
			// author has no way to observe from a script - `label.Text` is a
			// string either way. A declaration file that spelled them
			// differently would be leaking a C++ concern into a type position.
			return "string";
		case PropertyType::Vector3:
			return "Vector3";
		case PropertyType::CFrame:
			return "CFrame";
		case PropertyType::Color3:
			return "Color3";
		case PropertyType::Vector2:
			return "Vector2";
		case PropertyType::UDim:
			return "UDim";
		case PropertyType::UDim2:
			return "UDim2";
		case PropertyType::Rect:
			return "Rect";
		case PropertyType::NumberRange:
			return "NumberRange";
		case PropertyType::NumberSequence:
			return "NumberSequence";
		case PropertyType::ColorSequence:
			return "ColorSequence";
		case PropertyType::Ray:
			return "Ray";
		case PropertyType::Reference:
			return "Instance";
		case PropertyType::Enum:
		case PropertyType::Opaque:
			break;
		}
		return "unknown";
	}

	std::string TypeScriptType(const PropertyDescriptor &property) {
		if (property.Type == PropertyType::Reference && property.ReferenceClass.IsValid()) {
			return std::string(property.ReferenceClass.Text());
		}

		if (property.Type == PropertyType::Enum) {
			// **`Enum.Material`, which is what a Roblox script spells**, and this
			// is the half of `ROADMAP.md` v0.10's rename that a type system can
			// actually express. TypeScript merges an `interface Material` and a
			// `const Material` inside `namespace Enum`, so one name is both the
			// type and the table of members - see the namespace this emits below.
			//
			// The Luau half cannot do this and `LuauType` says why.
			return std::string("Enum.") + property.EnumName.Text().data();
		}

		switch (property.Type) {
		case PropertyType::Bool:
			return "boolean";
		case PropertyType::Int32:
		case PropertyType::Int64:
		case PropertyType::Float:
		case PropertyType::Double:
			return "number";
		case PropertyType::Name:
		case PropertyType::String:
			// **The same word in both languages, and it should be.** Whether
			// the engine interns text or owns it is a storage decision an
			// author has no way to observe from a script - `label.Text` is a
			// string either way. A declaration file that spelled them
			// differently would be leaking a C++ concern into a type position.
			return "string";
		case PropertyType::Vector3:
			return "Vector3";
		case PropertyType::CFrame:
			return "CFrame";
		case PropertyType::Color3:
			return "Color3";
		case PropertyType::Vector2:
			return "Vector2";
		case PropertyType::UDim:
			return "UDim";
		case PropertyType::UDim2:
			return "UDim2";
		case PropertyType::Rect:
			return "Rect";
		case PropertyType::NumberRange:
			return "NumberRange";
		case PropertyType::NumberSequence:
			return "NumberSequence";
		case PropertyType::ColorSequence:
			return "ColorSequence";
		case PropertyType::Ray:
			return "Ray";
		case PropertyType::Reference:
			return "Instance";
		case PropertyType::Enum:
		case PropertyType::Opaque:
			break;
		}
		return "unknown";
	}

	// The component names a set holds, sorted so the output is stable.
	//
	// **Sorted rather than in registration order**, because registration order
	// depends on which translation unit ran its static initialiser first. A
	// manifest that changed when a link line was reordered would fail its own
	// drift check for a reason nobody could act on.
	std::vector<std::string> ComponentNames(const engine::ecs::ComponentSet *set) {
		std::vector<std::string> names;
		if (set == nullptr) {
			return names;
		}
		for (const engine::ecs::ComponentId id : set->Ids()) {
			names.emplace_back(engine::ecs::Components::Describe(id).Name.Text());
		}
		std::sort(names.begin(), names.end());
		return names;
	}

	void WriteStrings(std::ostringstream &out, const std::vector<std::string> &values) {
		out << "[";
		for (size_t index = 0; index < values.size(); index++) {
			out << (index == 0 ? "" : ", ") << "\"" << values[index] << "\"";
		}
		out << "]";
	}

	// Every registered class, in registration order.
	//
	// Order is the tree's, not a sort: a base is always registered before what
	// derives from it, so this reads top-down and a declaration file generated
	// from it never forward-references.
	std::vector<ClassId> AllClasses() {
		std::vector<ClassId> ids;
		for (size_t index = 0; index < Classes::Count(); index++) {
			ids.emplace_back(static_cast<uint32_t>(index));
		}
		return ids;
	}

	// Whether `Instance.new` should offer this class.
	//
	// The class table owns this answer. Runtime creation, generated overloads
	// and Studio all read the same exact-class flag, while `IsA` keeps using the
	// ancestry regardless of whether the named base can be created itself.
	bool Constructible(ClassId id) {
		const ClassInfo &info = Classes::Describe(id);
		return info.Name.IsValid() && info.Creatable;
	}

	// The classes a script reaches through `GetService`.
	//
	// **Derived from the class table rather than listed by hand, and that is
	// the fix rather than the tidy-up.** `GetService` resolves a name against
	// the world's roots - `RunService.cpp` says so - so *every* service
	// `scene::InstallServices` furnishes is reachable, and the hand-written
	// list of five said otherwise. `Interface.luau` asking for `StarterGui`
	// typechecked as an error against an engine that answers it perfectly well.
	//
	// A hand-written list has to be edited every time a service is added, and
	// nothing fails when it is not: the run time keeps working and only the
	// types disagree. That is the drift this file exists to prevent everywhere
	// else, arriving through the one list that was still manual.
	//
	// The bus services are *not* here - they are globals installed by the
	// bindings rather than instances in the tree - so they are appended by the
	// caller. Every class carrying `ServiceComponent` is.
	std::vector<ClassId> ServiceClasses() {
		const ClassId service = Classes::Find(engine::core::Name("Service"));

		std::vector<ClassId> ids;
		for (const ClassId id : AllClasses()) {
			const ClassInfo &info = Classes::Describe(id);
			if (id != service && info.Set != nullptr &&
				info.Set->Contains(engine::ecs::Components::Of<engine::scene::ServiceComponent>())) {
				ids.push_back(id);
			}
		}
		return ids;
	}

	// The classes a script can construct, which is what both `Instance.new`
	// overload lists are built from.
	std::vector<ClassId> ConstructibleClasses() {
		std::vector<ClassId> ids;
		for (const ClassId id : AllClasses()) {
			if (Constructible(id)) {
				ids.push_back(id);
			}
		}
		return ids;
	}

	// The properties a class declares itself, sorted by name.
	//
	// **Own, not inherited.** Both declaration files now express inheritance -
	// TypeScript through `extends` on an interface and Luau through `extends` on
	// a `declare extern type` - so repeating an inherited property would be a
	// second declaration of one fact. TypeScript accepts a narrowing of one
	// silently, and Luau's would simply be noise growing with the depth of the
	// tree.
	std::vector<PropertyDescriptor> OwnProperties(const ClassInfo &info) {
		std::vector<PropertyDescriptor> own;
		for (const PropertyDescriptor &property : info.Properties) {
			bool inherited = false;
			if (info.Parent.IsValid()) {
				for (const PropertyDescriptor &above : Classes::Describe(info.Parent).Properties) {
					if (above.Name == property.Name) {
						inherited = true;
						break;
					}
				}
			}
			if (!inherited) {
				own.push_back(property);
			}
		}

		std::sort(own.begin(), own.end(), [](const auto &left, const auto &right) {
			return left.Name.Text() < right.Name.Text();
		});
		return own;
	}

	// Every way a property descriptor can contradict itself, checked against
	// the whole class table.
	//
	// **The manifest publishes `reads` and `writes`, so a descriptor that
	// declares the wrong thing is not a private slip - it is a wrong sentence in
	// a checked-in contract that script authors and both declaration files are
	// generated from.** Four read-only properties declared a write set:
	// `Attachment.WorldCFrame` and `WorldPosition`, `Humanoid.Grounded` and
	// `MeshPart.TrianglesCount` each said they wrote the component they merely
	// project. The manifest said so too, in the file, for two versions.
	//
	// **Here rather than in a suite**, because this is the one binary that
	// registers every class in the engine: `scene`, `script`, `effects`, `gui`
	// and the services all arrive in `main` below, and no test target links the
	// set. It runs on `--check`, which `just check` runs, so a descriptor that
	// drifts fails the build rather than the next reader.
	//
	// **What is deliberately not checked is an empty `reads` set.**
	// `Players.LocalPlayer` has one and is right to: it projects a world
	// *resource*, not a component on the row. The consequence - a property that
	// reads no component can never fire `.Changed`, because `script::ChangeQueue`
	// subscribes through `reads` - is a real limitation and not a contradiction,
	// and that descriptor says so in its own comment.
	//
	// @return How many contradictions were reported.
	size_t ReportDescriptorFaults() {
		size_t faults = 0;

		for (const ClassId id : AllClasses()) {
			const ClassInfo &info = Classes::Describe(id);
			for (const PropertyDescriptor &property : info.Properties) {
				// A property that cannot be written writes nothing. The
				// converse is not a fault: a writable property may legitimately
				// write nothing on a class that has no storage for it, which is
				// how `Set` reports `false` rather than aborting.
				if (!property.Writable && property.Writes != nullptr && !property.Writes->Ids().empty()) {
					ENGINE_ERROR(
						"{}.{} is read-only and declares a write set. `writes` reaches the "
						"manifest; a read-only property must write nothing.",
						info.Name.Text(),
						property.Name.Text()
					);
					faults++;
				}

				// **And the converse, which is what the studio's scale gizmo
				// went round.** `scene::SizeProperty` writes `Bounds` *and*
				// `Collider` - a caller that moved only the first left a part
				// drawn at one size and collided at another. A writable property
				// that declares nothing is a setter whose blast radius is
				// undocumented, and the manifest is where a caller would look.
				if (property.Writable && (property.Writes == nullptr || property.Writes->Ids().empty())) {
					ENGINE_ERROR(
						"{}.{} is writable and declares no write set. `writes` reaches the "
						"manifest; say what the setter touches.",
						info.Name.Text(),
						property.Name.Text()
					);
					faults++;
				}
			}
		}

		return faults;
	}

	std::string Manifest() {
		std::ostringstream out;
		out << "{\n";
		out << "\t\"_comment\": [\n";
		out << "\t\t\"Generated by mono.tools/bindings. Do not edit by hand.\",\n";
		out << "\t\t\"\",\n";
		out << "\t\t\"What a script can name and what each name costs, taken from the class\",\n";
		out << "\t\t\"table rather than restated beside it. A change here is a change to the\",\n";
		out << "\t\t\"scripting surface, and reviewing the diff is reviewing that change.\",\n";
		out << "\t\t\"\",\n";
		out << "\t\t\"Every identity is a string. There are no byte offsets and no component\",\n";
		out << "\t\t\"ids, because a property is a conversion rather than a field at an\",\n";
		out << "\t\t\"address -- so nothing here goes stale when a struct is reordered or a\",\n";
		out << "\t\t\"subdirectory moves in the link line.\",\n";
		out << "\t\t\"\",\n";
		out << "\t\t\"'reads' and 'writes' are what a getter needs and what a setter\",\n";
		out << "\t\t\"touches. Size writes two components; that is not a mistake.\"\n";
		out << "\t],\n";
		out << "\t\"version\": " << MANIFEST_VERSION << ",\n";
		out << "\t\"classes\": [\n";

		const std::vector<ClassId> ids = AllClasses();
		for (size_t index = 0; index < ids.size(); index++) {
			const ClassInfo &info = Classes::Describe(ids[index]);

			out << "\t\t{\n";
			out << "\t\t\t\"name\": \"" << info.Name.Text() << "\",\n";

			out << "\t\t\t\"parent\": ";
			if (info.Parent.IsValid()) {
				out << "\"" << Classes::Describe(info.Parent).Name.Text() << "\"";
			} else {
				out << "null";
			}
			out << ",\n";

			// **Answered from the tree rather than asserted.** This shipped
			// hard-coded `true` against the day a service arrived. Both declaration
			// files now use the class table's creatable flag.
			out << "\t\t\t\"constructible\": " << (Constructible(ids[index]) ? "true" : "false") << ",\n";

			out << "\t\t\t\"components\": ";
			WriteStrings(out, ComponentNames(info.Set));
			out << ",\n";

			out << "\t\t\t\"properties\": [\n";
			std::vector<PropertyDescriptor> properties(info.Properties.begin(), info.Properties.end());
			std::sort(
				properties.begin(),
				properties.end(),
				[](const PropertyDescriptor &left, const PropertyDescriptor &right) {
					return left.Name.Text() < right.Name.Text();
				}
			);

			for (size_t property = 0; property < properties.size(); property++) {
				const PropertyDescriptor &described = properties[property];
				out << "\t\t\t\t{";
				out << "\"name\": \"" << described.Name.Text() << "\", ";
				out << "\"type\": \"";
				if (described.Type == PropertyType::Reference && described.ReferenceClass.IsValid()) {
					out << described.ReferenceClass.Text();
				} else {
					out << TypeName(described.Type);
				}
				out << "\", ";
				out << "\"kind\": \"" << KindName(described.Kind) << "\", ";
				out << "\"bytes\": " << described.Size << ", ";
				out << "\"writable\": " << (described.Writable ? "true" : "false") << ", ";
				out << "\"nullable\": " << (described.Nullable ? "true" : "false") << ", ";
				if (described.Type == PropertyType::Enum) {
					// Only on an enum property, so the shape of every other row
					// is unchanged and the diff of this file reads as what
					// actually moved.
					out << "\"enum\": \"" << described.EnumName.Text() << "\", ";
				}
				out << "\"reads\": ";
				WriteStrings(out, ComponentNames(described.Reads));
				out << ", \"writes\": ";
				WriteStrings(out, ComponentNames(described.Writes));
				out << "}" << (property + 1 == properties.size() ? "" : ",") << "\n";
			}

			out << "\t\t\t]\n";
			out << "\t\t}" << (index + 1 == ids.size() ? "" : ",") << "\n";
		}

		out << "\t],\n";

		// **The enums, listed after the classes that name them.** A binding
		// generator that emitted a property typed `Enum.Material` without
		// saying what `Material` holds would be describing half a contract, and
		// an editor reading this file could offer no completion at all.
		//
		// Members in registration order rather than sorted: the order an author
		// reads them in should be the order they were declared, which is usually
		// meaningful - `Static`, `Kinematic`, `Dynamic` is a progression and
		// alphabetical is not. The enum *names* are sorted, because those come
		// from whichever translation unit ran first.
		out << "\t\"enums\": [\n";

		std::vector<engine::core::Name> enums = engine::ecs::EnumTable::Names();
		std::sort(enums.begin(), enums.end(), [](engine::core::Name left, engine::core::Name right) {
			return left.Text() < right.Text();
		});

		for (size_t index = 0; index < enums.size(); index++) {
			std::vector<std::string> members;
			for (const engine::core::Name member : engine::ecs::EnumTable::MembersOf(enums[index])) {
				members.emplace_back(member.Text());
			}

			out << "\t\t{\"name\": \"" << enums[index].Text() << "\", \"members\": ";
			WriteStrings(out, members);
			out << "}" << (index + 1 == enums.size() ? "" : ",") << "\n";
		}

		out << "\t]\n";
		out << "}\n";
		return out.str();
	}

	// Every registered enum, sorted by name.
	std::vector<engine::core::Name> SortedEnums() {
		std::vector<engine::core::Name> enums = engine::ecs::EnumTable::Names();
		std::sort(enums.begin(), enums.end(), [](engine::core::Name left, engine::core::Name right) {
			return left.Text() < right.Text();
		});
		return enums;
	}

	// The hand-written half of the Luau file: what the VM installs rather than
	// what the class table holds.
	//
	// **A nominal type rather than a table type, and the operators are why.**
	// `part.CFrame * CFrame.Angles(0, angle, 0)` is the idiom every rotation in
	// this repository is written with, and a table type has nowhere to put a
	// `__mul`. The same syntax is what lets the class tree below express
	// `extends`, so the Luau half stopped repeating every inherited property.
	//
	// **`declare extern type X with ... end`, not `declare class X ... end`, and
	// the difference is not cosmetic.** Both spellings parse in the Luau this
	// repository vendors, but the class form is gated behind
	// `FFlag::LuauAllowGlobalDeclarationToBeCalledClass` - whose own comment says
	// the plan is to remove `declare class X [extends Y]`. Anything that enables
	// Luau's flags therefore rejects the class form outright, and `luau-lsp` does
	// exactly that: pointed at a file using it, the language server fails to load
	// the definitions at all and an author gets *no* completion rather than
	// slightly wrong completion. `mono.tools/scriptcheck` runs with default flags
	// and accepts both, so this generator would not have caught it - `just
	// luau-lsp` did, which is the argument for that recipe existing.
	//
	// **The signals are three classes because a definition file cannot declare a
	// generic one.** Roblox spells this `RBXScriptSignal<T...>` and that syntax
	// does not parse here - so each signal is named for what it hands its
	// handler, which is the thing an author actually wants completed. Same
	// `Connect`, same `Once`, same `RBXScriptConnection` back.
	constexpr const char *LUAU_PRELUDE =
		R"LUAU(-- --- the value types -------------------------------------------------------

declare extern type Vector3 with
	X: number
	Y: number
	Z: number
	Magnitude: number
	Unit: Vector3
	function Abs(self): Vector3
	function Ceil(self): Vector3
	function Floor(self): Vector3
	function Sign(self): Vector3
	function Cross(self, other: Vector3): Vector3
	function Dot(self, other: Vector3): number
	-- Unsigned without an axis, and signed by which side of `axis` the turn goes
	-- with one. The unsigned form cannot tell left from right.
	function Angle(self, other: Vector3, axis: Vector3?): number
	function FuzzyEq(self, other: Vector3, epsilon: number?): boolean
	function Lerp(self, goal: Vector3, alpha: number): Vector3
	function Max(self, vector: Vector3): Vector3
	function Min(self, vector: Vector3): Vector3
	function __add(self, other: Vector3): Vector3
	function __sub(self, other: Vector3): Vector3
	function __mul(self, other: Vector3 | number): Vector3
	-- The vector has to be on the left of `/` and `//`. Roblox's operator table
	-- has no `number / Vector3` row, and `2 * v` is the one that does.
	function __div(self, other: Vector3 | number): Vector3
	function __idiv(self, other: Vector3 | number): Vector3
	function __unm(self): Vector3
end

declare Vector3: {
	new: (x: number?, y: number?, z: number?) -> Vector3,

	-- Capitalised, because Roblox capitalises these two and leaves `new` lower
	-- case. It reads as an inconsistency and is one, but it is the one a script
	-- written elsewhere already contains.
	FromNormalId: (normal: Enum_NormalId) -> Vector3,
	FromAxis: (axis: Enum_Axis) -> Vector3,

	-- **Lowercase, because Roblox's are.** Every other member of this vocabulary
	-- is capitalised and these five are not, which reads as a mistake until you
	-- try to run a script written elsewhere.
	zero: Vector3,
	one: Vector3,
	xAxis: Vector3,
	yAxis: Vector3,
	zAxis: Vector3,
}

declare extern type Color3 with
	R: number
	G: number
	B: number
	-- Hue, saturation and value, each in `[0, 1]`.
	function ToHSV(self): (number, number, number)
	-- Six lower-case hex digits, no `#`.
	function ToHex(self): string
	function Lerp(self, goal: Color3, alpha: number): Color3
end

declare Color3: {
	new: (r: number?, g: number?, b: number?) -> Color3,
	-- 0-255, the way an author reads a colour off a palette.
	fromRGB: (r: number?, g: number?, b: number?) -> Color3,
	-- Hue, saturation and value in `[0, 1]`; hue wraps.
	fromHSV: (hue: number, saturation: number, value: number) -> Color3,
	-- `rrggbb` or `rgb`, with or without `#`. Raises for anything else.
	fromHex: (hex: string) -> Color3,
	toHSV: (color: Color3) -> (number, number, number),
}

-- `CFrame * Vector3` takes a point into the frame's space and is the other half
-- of one run-time metamethod. It is not declared: `__mul` is one member here, so
-- the two argument types would have to share a return type, and a `CFrame |
-- Vector3` that every call site had to narrow is worse than the composition
-- overload alone.
declare extern type CFrame with
	Position: Vector3
	-- Roblox's alias for `Position`, kept because a long Roblox habit types it.
	p: Vector3
	X: number
	Y: number
	Z: number

	-- This frame's rotation at the world origin.
	Rotation: CFrame

	-- The three basis columns. `XVector`/`YVector` are the same directions as
	-- `RightVector`/`UpVector`; `ZVector` is the negation of `LookVector`, which
	-- is the one pair that differ.
	RightVector: Vector3
	UpVector: Vector3
	LookVector: Vector3
	XVector: Vector3
	YVector: Vector3
	ZVector: Vector3

	function __mul(self, other: CFrame): CFrame
	function __add(self, offset: Vector3): CFrame
	function __sub(self, offset: Vector3): CFrame

	function Inverse(self): CFrame
	function Orthonormalize(self): CFrame
	function Lerp(self, goal: CFrame, alpha: number): CFrame
	function ToWorldSpace(self, other: CFrame): CFrame
	function ToObjectSpace(self, other: CFrame): CFrame
	function PointToWorldSpace(self, point: Vector3): Vector3
	function PointToObjectSpace(self, point: Vector3): Vector3
	function VectorToWorldSpace(self, direction: Vector3): Vector3
	function VectorToObjectSpace(self, direction: Vector3): Vector3
	function AngleBetween(self, other: CFrame): number
	function FuzzyEq(self, other: CFrame, epsilon: number?): boolean

	-- Twelve values: the position, then the rotation matrix row by row. That is
	-- the order the twelve-argument `CFrame.new` takes them back in.
	function GetComponents(self): (number, number, number, number, number, number, number, number, number, number, number, number)
	function components(self): (number, number, number, number, number, number, number, number, number, number, number, number)

	function ToEulerAnglesXYZ(self): (number, number, number)
	function ToEulerAnglesYXZ(self): (number, number, number)
	function ToOrientation(self): (number, number, number)
	function ToAxisAngle(self): (Vector3, number)
end

declare CFrame: {
	new: ((x: number?, y: number?, z: number?) -> CFrame)
		& ((position: Vector3) -> CFrame)
		& ((x: number, y: number, z: number, qX: number, qY: number, qZ: number, qW: number) -> CFrame)
		& ((x: number, y: number, z: number, r00: number, r01: number, r02: number, r10: number, r11: number, r12: number, r20: number, r21: number, r22: number) -> CFrame),

	-- The identity: no turn, at the origin.
	identity: CFrame,

	-- Radians, because Roblox's is radians - while `Orientation` is degrees.
	--
	-- **X, then Y, then Z**, which is what Roblox means by `Angles` and by
	-- `fromEulerAnglesXYZ`; the two are one function. Until v0.18 this name was
	-- bound to the Y-X-Z composition, so a script pasted from Roblox turned the
	-- wrong way whenever it named two axes at once.
	Angles: (rx: number, ry: number, rz: number) -> CFrame,
	fromEulerAnglesXYZ: (rx: number, ry: number, rz: number) -> CFrame,

	-- Y, then X, then Z. The order `BasePart.Orientation` round-trips through,
	-- here and in Roblox. Two names for one function, as Roblox has.
	fromEulerAnglesYXZ: (rx: number, ry: number, rz: number) -> CFrame,
	fromOrientation: (rx: number, ry: number, rz: number) -> CFrame,

	lookAt: (from: Vector3, to: Vector3, up: Vector3?) -> CFrame,
	lookAlong: (at: Vector3, direction: Vector3, up: Vector3?) -> CFrame,
	fromAxisAngle: (axis: Vector3, angle: number) -> CFrame,

	-- The third basis vector is determined by the first two, so a fourth
	-- argument is accepted and ignored rather than honoured into a basis that is
	-- not a rotation.
	fromMatrix: (position: Vector3, vX: Vector3, vY: Vector3, vZ: Vector3?) -> CFrame,
	fromRotationBetweenVectors: (from: Vector3, to: Vector3) -> CFrame,
}

-- --- signals ---------------------------------------------------------------

declare extern type RBXScriptConnection with
	Connected: boolean
	function Disconnect(self): ()
end

declare extern type HeartbeatSignal with
	function Connect(self, handler: (deltaTime: number) -> ()): RBXScriptConnection
	function Once(self, handler: (deltaTime: number) -> ()): RBXScriptConnection
end

declare extern type ChangedSignal with
	function Connect(self, handler: (property: string) -> ()): RBXScriptConnection
	function Once(self, handler: (property: string) -> ()): RBXScriptConnection
end

)LUAU"
		// Split for the reason below: MSVC's 16380-byte cap.
		R"LUAU(-- What a `WebSocket` and a `WebSocketServer` say. Each fires in `Heartbeat`, in
-- the order things happened. Connect the handlers in the same step that made or
-- received the socket: what nobody was listening for is not kept.
declare extern type WebSocketOpenedSignal with
	function Connect(self, handler: () -> ()): RBXScriptConnection
	function Once(self, handler: () -> ()): RBXScriptConnection
end

declare extern type WebSocketMessageSignal with
	-- A text message is a string and a binary one is a buffer.
	function Connect(self, handler: (data: string | buffer, binary: boolean) -> ()): RBXScriptConnection
	function Once(self, handler: (data: string | buffer, binary: boolean) -> ()): RBXScriptConnection
end

declare extern type WebSocketClosedSignal with
	-- `clean` is whether both ends agreed to close.
	function Connect(self, handler: (code: number, reason: string, clean: boolean) -> ()): RBXScriptConnection
	function Once(self, handler: (code: number, reason: string, clean: boolean) -> ()): RBXScriptConnection
end

declare extern type WebSocketErrorSignal with
	function Connect(self, handler: (message: string) -> ()): RBXScriptConnection
	function Once(self, handler: (message: string) -> ()): RBXScriptConnection
end

declare extern type WebSocketClientSignal with
	function Connect(self, handler: (client: WebSocket) -> ()): RBXScriptConnection
	function Once(self, handler: (client: WebSocket) -> ()): RBXScriptConnection
end

declare extern type RemoteEventSignal with
	function Connect(self, handler: (sender: Player, ...any) -> ()): RBXScriptConnection
	function Once(self, handler: (sender: Player, ...any) -> ()): RBXScriptConnection
end

declare extern type RemoteClientEventSignal with
	function Connect(self, handler: (...any) -> ()): RBXScriptConnection
	function Once(self, handler: (...any) -> ()): RBXScriptConnection
end

-- `ChangeHistoryService`'s events, answered in Studio plugins only.
declare extern type HistoryWaypointSignal with
	function Connect(self, handler: (waypoint: string) -> ()): RBXScriptConnection
	function Once(self, handler: (waypoint: string) -> ()): RBXScriptConnection
end

declare extern type RecordingStartedSignal with
	function Connect(self, handler: (name: string, displayName: string) -> ()): RBXScriptConnection
	function Once(self, handler: (name: string, displayName: string) -> ()): RBXScriptConnection
end

declare extern type RecordingFinishedSignal with
	function Connect(self, handler: (name: string, displayName: string, identifier: string, operation: string) -> ()): RBXScriptConnection
	function Once(self, handler: (name: string, displayName: string, identifier: string, operation: string) -> ()): RBXScriptConnection
end

-- --- input ------------------------------------------------------------------
--
-- **Hand-written, because these two are script globals rather than classes.**
-- `RunService` and `MessagingService` are declared the same way for the same
-- reason: nothing about them is in the class table, so the generator has no way
-- to derive them and writing them out is the honest form.

-- What an input signal hands its listener.
--
-- **Roblox's `InputObject`, added at v0.16 because the three signals were
-- passing something no declaration described.** `InputBegan` fired with a bare
-- `Enum.KeyCode`, the bound-action handler took one as its third argument, and
-- these declarations said the signals passed *nothing at all* - three answers to
-- one question, none of them Roblox's. A script copied from a Roblox place
-- indexed `input.KeyCode` and got nil.
--
-- No constructor: a script cannot make one, because an input report is a fact
-- about a frame rather than a value anybody authors. Roblox offers none either.
declare extern type InputObject with
	-- The key, or `Enum.KeyCode.Unknown` for anything that is not one.
	read KeyCode: Enum_KeyCode

	-- Where it came from: mouse, keyboard or one of eight controller slots.
	-- `Enum.UserInputType` is shorter here than in Roblox; every absent member is
	-- one nothing in this engine can produce.
	read UserInputType: Enum_UserInputType

	-- `Begin`, `Change` or `End`.
	read UserInputState: Enum_UserInputState

	-- Where the pointer was, in pixels from the top-left of the window, with the
	-- wheel's notches in `Z`. Zero for a keyboard event.
	read Position: Vector3

	-- How far it moved since the previous frame, in the same space. Zero for a
	-- keyboard event and for a button edge - motion is reported by its own
	-- `InputChanged`, so counting it on the click as well would double it.
	read Delta: Vector3
end

-- What `InputBegan`, `InputEnded` and `InputChanged` call a handler with.
--
-- Its own type rather than `PropertyChangedSignal`, which these three were
-- declared as and which passes nothing.
--
-- **`gameProcessedEvent` is Roblox's second argument and it is real here**: it
	-- is true when the 2D interface took the pointer or keyboard this beat. A
	-- controller report is not claimed by the interface and answers false.
declare extern type InputSignal with
	function Connect(
		self, handler: (input: InputObject, gameProcessedEvent: boolean) -> ()
	): RBXScriptConnection
	function Once(
		self, handler: (input: InputObject, gameProcessedEvent: boolean) -> ()
	): RBXScriptConnection
end

-- What `LastInputTypeChanged` calls a handler with.
declare extern type LastInputTypeSignal with
	function Connect(self, handler: (lastInputType: Enum_UserInputType) -> ()): RBXScriptConnection
	function Once(self, handler: (lastInputType: Enum_UserInputType) -> ()): RBXScriptConnection
end

-- What `TouchTap` calls a handler with.
declare extern type TouchTapSignal with
	function Connect(
		self, handler: (touchPositions: { Vector2 }, gameProcessedEvent: boolean) -> ()
	): RBXScriptConnection
	function Once(
		self, handler: (touchPositions: { Vector2 }, gameProcessedEvent: boolean) -> ()
	): RBXScriptConnection
end

-- What `TouchPinch` calls a handler with.
declare extern type TouchPinchSignal with
	function Connect(
		self,
		handler: (
			touchPositions: { Vector2 },
			scale: number,
			velocity: number,
			state: Enum_UserInputState,
			gameProcessedEvent: boolean
		) -> ()
	): RBXScriptConnection
	function Once(
		self,
		handler: (
			touchPositions: { Vector2 },
			scale: number,
			velocity: number,
			state: Enum_UserInputState,
			gameProcessedEvent: boolean
		) -> ()
	): RBXScriptConnection
end

-- What `TouchPan` calls a handler with.
declare extern type TouchPanSignal with
	function Connect(
		self,
		handler: (
			touchPositions: { Vector2 },
			totalTranslation: Vector2,
			velocity: Vector2,
			state: Enum_UserInputState,
			gameProcessedEvent: boolean
		) -> ()
	): RBXScriptConnection
	function Once(
		self,
		handler: (
			touchPositions: { Vector2 },
			totalTranslation: Vector2,
			velocity: Vector2,
			state: Enum_UserInputState,
			gameProcessedEvent: boolean
		) -> ()
	): RBXScriptConnection
end

-- What `TouchSwipe` calls a handler with.
declare extern type TouchSwipeSignal with
	function Connect(
		self,
		handler: (
			swipeDirection: Enum_SwipeDirection,
			numberOfTouches: number,
			gameProcessedEvent: boolean
		) -> ()
	): RBXScriptConnection
	function Once(
		self,
		handler: (
			swipeDirection: Enum_SwipeDirection,
			numberOfTouches: number,
			gameProcessedEvent: boolean
		) -> ()
	): RBXScriptConnection
end

-- What `TouchLongPress` calls a handler with.
declare extern type TouchLongPressSignal with
	function Connect(
		self,
		handler: (
			touchPositions: { Vector2 },
			state: Enum_UserInputState,
			gameProcessedEvent: boolean
		) -> ()
	): RBXScriptConnection
	function Once(
		self,
		handler: (
			touchPositions: { Vector2 },
			state: Enum_UserInputState,
			gameProcessedEvent: boolean
		) -> ()
	): RBXScriptConnection
end

-- What `TouchTapInWorld` calls a handler with.
declare extern type TouchTapInWorldSignal with
	function Connect(
		self,
		handler: (
			position: Vector2,
			processedByUI: boolean
		) -> ()
	): RBXScriptConnection
	function Once(
		self,
		handler: (
			position: Vector2,
			processedByUI: boolean
		) -> ()
	): RBXScriptConnection
end

-- What `TouchRotate` calls a handler with.
declare extern type TouchRotateSignal with
	function Connect(
		self,
		handler: (
			touchPositions: { Vector2 },
			rotation: number,
			velocity: number,
			state: Enum_UserInputState,
			gameProcessedEvent: boolean
		) -> ()
	): RBXScriptConnection
	function Once(
		self,
		handler: (
			touchPositions: { Vector2 },
			rotation: number,
			velocity: number,
			state: Enum_UserInputState,
			gameProcessedEvent: boolean
		) -> ()
	): RBXScriptConnection
end

-- What the gamepad connection signals call a handler with.
declare extern type GamepadConnectionSignal with
	function Connect(self, handler: (gamepad: Enum_UserInputType) -> ()): RBXScriptConnection
	function Once(self, handler: (gamepad: Enum_UserInputType) -> ()): RBXScriptConnection
end

declare extern type UserInputServiceType with
	MouseBehavior: Enum_MouseBehavior

	-- Whether the pointer is drawn. **Separate from `MouseBehavior` because
	-- Roblox's two are**: an inventory screen wants the pointer visible while the
	-- camera stays locked. `LockCenter` and `LockCurrentPosition` hide it
	-- whatever this says, which is the client's rule and not a script's.
	MouseIconEnabled: boolean

	MouseDeltaSensitivity: number
	read KeyboardEnabled: boolean
	read MouseEnabled: boolean
)LUAU"
		// **Two literals rather than one, and they are concatenated by the
		// compiler.** MSVC caps a single string literal at 16380 bytes and
		// truncates the rest with `error C2026: string too big` - a *warning*
		// in shape, an error in effect, and one that would have shipped a
		// half-written declaration file if it had been the former. GCC and
		// Clang have no such cap, which is why this was only ever a problem
		// on the platform nobody builds daily.
		//
		// Adjacent literals are joined at translation phase 6, so the string
		// this produces is byte for byte the one it produced before - which
		// `just bindings-check` proves by regenerating every artefact and
		// comparing. Do not rejoin them.
		R"LUAU(
	-- Live when any mapped gamepad or raw joystick is connected.
	read GamepadEnabled: boolean

	-- True when the machine has a touch screen or a finger has landed.
	read TouchEnabled: boolean

	-- What to show prompts and controls for: the kind of device last used, among
	-- the ones this machine has.
	read PreferredInput: Enum_PreferredInput

	-- These devices are not implemented, so their capability flags stay false.
	read VREnabled: boolean
	read AccelerometerEnabled: boolean
	read GyroscopeEnabled: boolean

	read InputBegan: InputSignal
	read InputEnded: InputSignal

	-- Fires for pointer motion, wheel motion, controller sticks and triggers.
	-- **It fired for nothing at all before v0.16**, having been connectable and
	-- silent since v0.10.
	read InputChanged: InputSignal
	read GamepadConnected: GamepadConnectionSignal
	read GamepadDisconnected: GamepadConnectionSignal

	-- The window's focus edges. Everything reads as released on the frame focus
	-- is lost, and `WindowFocusReleased` is delivered before those releases so a
	-- listener can tell which explains which.
	read WindowFocused: PropertyChangedSignal
	read WindowFocusReleased: PropertyChangedSignal

	-- Which device the player switched to. **The edge beside
	-- `GetLastInputType`'s poll**, which is the pair a place needs to swap
	-- "press E" for "click here" and to know which to draw when a menu opens.
	read LastInputTypeChanged: LastInputTypeSignal

	-- One finger landing, moving and lifting. The same `InputObject` is
	-- handed over from `TouchStarted` to `TouchEnded`, with
	-- `UserInputType.Touch` and the finger's position in window pixels.
	-- `gameProcessedEvent` is true when the finger landed on a GUI element
	-- that takes input. `InputBegan`, `InputChanged` and `InputEnded` fire for
	-- each finger as well, and so do a `GuiObject`'s, all with the same object.
	read TouchStarted: InputSignal
	read TouchMoved: InputSignal
	read TouchEnded: InputSignal

	-- A finger lifted soon after landing without travelling. `TouchTapInWorld`
	-- fires for the same tap with its one position.
	read TouchTap: TouchTapSignal
	read TouchTapInWorld: TouchTapInWorldSignal

	-- A finger held half a second where it landed, then each move until it lifts.
	read TouchLongPress: TouchLongPressSignal

	-- Two fingers moving apart or together: their positions, their distance
	-- over the distance when the pinch began, how fast that changes per
	-- second, and `Begin`, `Change` or `End`.
	read TouchPinch: TouchPinchSignal

	-- The same two fingers turning around each other: the turn since it began, in
	-- radians and clockwise, and how fast it turns per second.
	read TouchRotate: TouchRotateSignal

	-- The held fingers dragged: the first two's positions, how far they moved
	-- together since the first landed, and pixels per second.
	read TouchPan: TouchPanSignal

	-- A quick drag that lifted: which way, and how many fingers.
	read TouchSwipe: TouchSwipeSignal

	-- Fires with nothing when the property's answer changes: `TouchEnabled` and
	-- the other device flags, `PreferredInput`, or a property a script wrote.
	function GetPropertyChangedSignal(self, property: string): PropertyChangedSignal

	function IsKeyDown(self, key: Enum_KeyCode): boolean

	-- False for every `Enum.UserInputType` member that is not a mouse button.
	function IsMouseButtonPressed(self, button: Enum_UserInputType): boolean

	function GetMouseLocation(self): Vector2
	function GetMouseDelta(self): Vector2
	function GetKeysPressed(self): { Enum_KeyCode }

	-- `InputObject`s and not `EnumItem`s, which is Roblox's shape: the object
	-- carries where the pointer was as well as which button it is.
	function GetMouseButtonsPressed(self): { InputObject }

	-- **`Enum.UserInputType.Keyboard` on a world nobody has touched**, where
	-- Roblox answers `None`. There is no such member here for `InputSource`'s
	-- reason: every member is one something in this engine can produce.
	function GetLastInputType(self): Enum_UserInputType

	-- The `TextBox` a person is typing into, or nil.
	--
	-- **A lookup rather than a tally of the focus signals**, because
	-- `gui::Focus` is the one door a focus change goes through and
	-- `GuiServiceState::FocusedTextBox` is where the answer rests. Nil for a
	-- world with no `GuiService`, and nil for a box destroyed while focused.
	function GetFocusedTextBox(self): Instance?

	function GetConnectedGamepads(self): { Enum_UserInputType }
	function GetGamepadState(self, gamepad: Enum_UserInputType): { InputObject }
	function GetSupportedGamepadKeyCodes(self, gamepad: Enum_UserInputType): { Enum_KeyCode }
	function IsGamepadButtonDown(self, gamepad: Enum_UserInputType, button: Enum_KeyCode): boolean
end

-- **What `UserInputService` deliberately does not have**, which is the half a
-- migrating author needs most. `script/src/UserInputService.cpp` names each and
-- what closing it would take; the short version is that there is no cursor
-- image in `render` or keyboard-layout query below L12, so `MouseIcon` and
-- `GetStringForKeyCode` remain absent.
-- `TextBoxFocused` and its twin are absent for a different reason: the
-- fact exists and reaches a script as `textBox.Focused`, and a world-subject row
-- firing about an instance would put the two input pumps in each other's work.

declare UserInputService: UserInputServiceType

-- What `GetBoundActionInfo` reports about one bound action.
declare extern type BoundActionInfo with
	-- The keys and input types this action claims, in the order they were bound.
	read inputTypes: { Enum_KeyCode | Enum_UserInputType }

	read priorityLevel: number

	-- **Higher wins, which is Roblox's direction.** The engine's own list is
	-- sorted highest-priority-first, so this is that index inverted rather than
	-- the same word meaning the opposite thing.
	read stackOrder: number

	-- Whether it has a button on a touch screen. A server has no screen, and there are
	-- seven places.
	read createTouchButton: boolean

	-- What `SetTitle`, `SetDescription` and `SetImage` were given.
	read title: string?
	read description: string?
	read image: string?
end

declare extern type ContextActionServiceType with
	-- With `createTouchButton` a client gets an `ImageButton` for the action in the
	-- player's `PlayerGui.ContextActionGui`, which is shown on a touch screen. Its
	-- press and release call the handler as a key would.
	--
	-- **The handler's third argument is an `InputObject` since v0.16**, which is
	-- what Roblox has always passed. It was an `Enum.KeyCode`, so a handler
	-- reading `input.KeyCode` - the form every Roblox place is written in - got
	-- nil.
	--
	-- **What it returns decides who else hears the key.**
	-- `Enum.ContextActionResult.Pass` hands the press to the next claim down;
	-- `Sink`, `nil`, or a handler that raised, stop it here. Returning nothing is
	-- the ordinary case and sinks, which is Roblox's default.
	--
	-- An `Enum.UserInputType` claims every input of that type: `MouseButton1`
	-- for clicks, `MouseWheel` for the wheel. A press the interface took, or a
	-- key typed into a `TextBox`, does not start an action.
	function BindAction(
		self,
		name: string,
		handler: (string, Enum_UserInputState, InputObject) -> Enum_ContextActionResult?,
		createTouchButton: boolean,
		...: Enum_KeyCode | Enum_UserInputType
	): ()

	function BindActionAtPriority(
		self,
		name: string,
		handler: (string, Enum_UserInputState, InputObject) -> Enum_ContextActionResult?,
		createTouchButton: boolean,
		priority: number,
		...: Enum_KeyCode | Enum_UserInputType
	): ()

	function UnbindAction(self, name: string): ()
	function UnbindAllActions(self): ()

	-- What the action's touch button shows and where its centre is. Nothing for a name
	-- that is not bound. The description is shown nowhere: `GetBoundActionInfo` has it.
	function SetTitle(self, name: string, title: string): ()
	function SetDescription(self, name: string, description: string): ()
	function SetImage(self, name: string, image: string): ()
	function SetPosition(self, name: string, position: UDim2): ()
	-- The button, to restyle. Nil for an action without one.
	function GetButton(self, name: string): ImageButton?

	-- `nil` for a name nothing has bound, which is what `if info then` reads.
	function GetBoundActionInfo(self, name: string): BoundActionInfo?

	function GetAllBoundActionInfo(self): { [string]: BoundActionInfo }
end

declare ContextActionService: ContextActionServiceType

declare extern type SettingsMenuActionSignal with
	function Connect(self, handler: (name: string) -> ()): RBXScriptConnection
	function Once(self, handler: (name: string) -> ()): RBXScriptConnection
end

declare extern type SettingsServiceType with
	-- Adds or relabels one named row and returns that row's activation signal.
	-- Client scripts only. At most twelve actions may exist at once.
	function SetMenuAction(self, name: string, label: string): SettingsMenuActionSignal
	function RemoveMenuAction(self, name: string): boolean
	function ClearMenuActions(self): ()
end

declare SettingsService: SettingsServiceType

declare extern type PropertyChangedSignal with
	function Connect(self, handler: () -> ()): RBXScriptConnection
	function Once(self, handler: () -> ()): RBXScriptConnection
end

-- The instance tree's signals, in two shapes because the arguments differ.
--
-- **These were undeclared until v0.13**, which is the same omission the
-- generator's own note about `AddTag` describes: `ChildAdded` and its four
-- neighbours have been answered by `InstanceIndex` since v0.6 and named
-- nowhere here, so every script connecting one typechecked as an error against
-- a signal the engine hands back. A host member is only declared where it is
-- written down.
declare extern type InstanceSignal with
	function Connect(self, handler: (instance: Instance) -> ()): RBXScriptConnection
	function Once(self, handler: (instance: Instance) -> ()): RBXScriptConnection
end

-- `Player.CharacterRosterChanged`, which takes no arguments: a handler reads
-- `GetCharacters()`.
declare extern type RosterSignal with
	function Connect(self, handler: () -> ()): RBXScriptConnection
	function Once(self, handler: () -> ()): RBXScriptConnection
end

-- `AncestryChanged` is the one that takes two: what moved, and where it is now.
declare extern type AncestrySignal with
	function Connect(self, handler: (instance: Instance, parent: Instance) -> ()): RBXScriptConnection
	function Once(self, handler: (instance: Instance, parent: Instance) -> ()): RBXScriptConnection
end

-- The 2D tree's input, in three shapes because the arguments differ.
--
-- `GuiSignal` takes no arguments: Roblox hands `Activated` an `InputObject`,
-- and here a key, a gamepad or a screen reader can activate a button with no
-- pointer report behind it.
declare extern type GuiSignal with
	function Connect(self, handler: () -> ()): RBXScriptConnection
	function Once(self, handler: () -> ()): RBXScriptConnection
end

-- What a `GuiObject`'s `InputBegan`, `InputChanged` and `InputEnded` call a
-- handler with: which button, finger, motion or wheel notch it was, in canvas
-- pixels.
declare extern type InputObjectSignal with
	function Connect(self, handler: (input: InputObject) -> ()): RBXScriptConnection
	function Once(self, handler: (input: InputObject) -> ()): RBXScriptConnection
end

-- `tween.Completed`, which takes no arguments.
--
-- **Its own type rather than `GuiSignal`**, which is structurally identical: a
-- name is what a reader gets from a declaration file, and a tween's completion
-- typed as a gui signal is a name that is simply false. Roblox passes a
-- `PlaybackState` here; this engine has no such enum, and one invented now
-- would have to change the day it arrives.
declare extern type TweenCompletedSignal with
	function Connect(self, handler: () -> ()): RBXScriptConnection
	function Once(self, handler: () -> ()): RBXScriptConnection
end

-- A track's `DidLoop` and `Stopped`, which take no arguments.
declare extern type AnimationTrackSignal with
	function Connect(self, handler: () -> ()): RBXScriptConnection
	function Once(self, handler: () -> ()): RBXScriptConnection
end

-- A `VideoFrame`'s signals, each called with the `Video` it is about.
declare extern type VideoSignal with
	function Connect(self, handler: (video: string) -> ()): RBXScriptConnection
	function Once(self, handler: (video: string) -> ()): RBXScriptConnection
end

-- A `Sound`'s signals, each called with the `SoundId` it is about.
declare extern type SoundSignal with
	function Connect(self, handler: (soundId: string) -> ()): RBXScriptConnection
	function Once(self, handler: (soundId: string) -> ()): RBXScriptConnection
end

-- `sound.DidLoop`, which adds how many times it has looped since `Play`.
declare extern type SoundLoopSignal with
	function Connect(self, handler: (soundId: string, numOfTimesLooped: number) -> ()): RBXScriptConnection
	function Once(self, handler: (soundId: string, numOfTimesLooped: number) -> ()): RBXScriptConnection
end

-- `humanoid.StateChanged`, called with the state left and the state entered.
declare extern type StateChangedSignal with
	function Connect(self, handler: (old: string, new: string) -> ()): RBXScriptConnection
	function Once(self, handler: (old: string, new: string) -> ()): RBXScriptConnection
end

-- `WorldStreamingService.CellActivated` and `CellDeactivated`.
declare extern type CellRevisionSignal with
	function Connect(self, handler: (cell: string, revision: number) -> ()): RBXScriptConnection
	function Once(self, handler: (cell: string, revision: number) -> ()): RBXScriptConnection
end

-- `WorldStreamingService.OriginMoved`, called with what to add to a position a
-- script kept, before anything else runs after the move.
declare extern type OriginMovedSignal with
	function Connect(self, handler: (shift: Vector3) -> ()): RBXScriptConnection
	function Once(self, handler: (shift: Vector3) -> ()): RBXScriptConnection
end

-- `Terrain.RegionChanged`, called with the key of the region.
declare extern type TerrainRegionSignal with
	function Connect(self, handler: (key: string) -> ()): RBXScriptConnection
	function Once(self, handler: (key: string) -> ()): RBXScriptConnection
end

-- `WorldStreamingService.CellSuspended`, called with the cell.
declare extern type CellSignal with
	function Connect(self, handler: (cell: string) -> ()): RBXScriptConnection
	function Once(self, handler: (cell: string) -> ()): RBXScriptConnection
end

-- `WorldStreamingService.PlayerEnteredRegion` and `PlayerLeftRegion`. The region
-- is nil when it was destroyed.
declare extern type RegionVisitSignal with
	function Connect(self, handler: (player: Player, region: StreamingRegion?) -> ()): RBXScriptConnection
	function Once(self, handler: (player: Player, region: StreamingRegion?) -> ()): RBXScriptConnection
end

-- `WorldStreamingService.RegionReady`, called with a group that is all here, and
-- `RegionLeaving`, with one nobody wants any more.
declare extern type RegionSignal with
	function Connect(self, handler: (region: StreamingRegion?) -> ()): RBXScriptConnection
	function Once(self, handler: (region: StreamingRegion?) -> ()): RBXScriptConnection
end

-- `WorldStreamingService.CellResumed`, called with the cell and the seconds of
-- simulation it stood still if it is `OfflineAdvance`, else zero.
declare extern type CellResumedSignal with
	function Connect(self, handler: (cell: string, seconds: number) -> ()): RBXScriptConnection
	function Once(self, handler: (cell: string, seconds: number) -> ()): RBXScriptConnection
end

-- `WorldStreamingService.CellFailed`, called with the cell and why.
declare extern type CellFailedSignal with
	function Connect(self, handler: (cell: string, reason: string) -> ()): RBXScriptConnection
	function Once(self, handler: (cell: string, reason: string) -> ()): RBXScriptConnection
end

-- `humanoid.Jumping`, `FreeFalling` and `PlatformStanding`, called with whether the state began.
declare extern type StateActiveSignal with
	function Connect(self, handler: (active: boolean) -> ()): RBXScriptConnection
	function Once(self, handler: (active: boolean) -> ()): RBXScriptConnection
end

-- `humanoid.Died`, which takes no arguments.
declare extern type DiedSignal with
	function Connect(self, handler: () -> ()): RBXScriptConnection
	function Once(self, handler: () -> ()): RBXScriptConnection
end

-- `humanoid.Running`, called with the horizontal speed.
declare extern type RunningSignal with
	function Connect(self, handler: (speed: number) -> ()): RBXScriptConnection
	function Once(self, handler: (speed: number) -> ()): RBXScriptConnection
end

-- `track:GetMarkerReachedSignal(name)`, called with the marker's name.
declare extern type MarkerReachedSignal with
	function Connect(self, handler: (name: string) -> ()): RBXScriptConnection
	function Once(self, handler: (name: string) -> ()): RBXScriptConnection
end

-- `(x, y)` in canvas pixels, which is Roblox's signature for the three pointer
-- signals exactly.
declare extern type PointerSignal with
	function Connect(self, handler: (x: number, y: number) -> ()): RBXScriptConnection
	function Once(self, handler: (x: number, y: number) -> ()): RBXScriptConnection
end

-- `uiDragDetector.DragStart`, `.DragContinue` and `.DragEnd`.
--
-- **Four numbers: where the pointer is, and how far it has come.** Roblox hands
-- a drag handler an `InputObject`; this engine has none for the reason
-- `GuiSignal` above gives, and the two things a handler actually reads off one
-- are exactly these. The travel is zero on `DragStart`, which is what "how far
-- has this gesture gone" means at its first frame.
declare extern type DragSignal with
	function Connect(self, handler: (x: number, y: number, dx: number, dy: number) -> ()): RBXScriptConnection
	function Once(self, handler: (x: number, y: number, dx: number, dy: number) -> ()): RBXScriptConnection
end

-- `textBox.Focused`, which takes no arguments.
--
-- **Its own name rather than `GuiSignal`**, for `TweenCompletedSignal`'s
-- reason: the two are structurally identical and a name is what a reader gets
-- out of a declaration file. This one is about the keyboard and the other three
-- are about the pointer.
declare extern type FocusSignal with
	function Connect(self, handler: () -> ()): RBXScriptConnection
	function Once(self, handler: () -> ()): RBXScriptConnection
end

-- `textBox.FocusLost`, which takes `enterPressed` and nothing after it.
--
-- **One of Roblox's two arguments.** The second is the `InputObject` that took
-- the focus away, and the router deals in `gui::GuiEvent` - there is no report
-- to hand over that would not be invented at the call site, which is the trade
-- `GuiSignal` above is on.
--
-- `enterPressed` is true when Return released the box and false when a press
-- somewhere else did, which is how a handler tells a submitted field from an
-- abandoned one.
declare extern type FocusLostSignal with
	function Connect(self, handler: (enterPressed: boolean) -> ()): RBXScriptConnection
	function Once(self, handler: (enterPressed: boolean) -> ()): RBXScriptConnection
end

-- `nodeCanvas.InsertRequested`: where a new node goes in the canvas's node
-- coordinates, where the pointer is, the port a dropped wire came from or nil,
-- and the wire whose `+` was pressed or nil. The canvas asks; the script
-- decides what to insert.
declare extern type NodeInsertSignal with
	function Connect(self, handler: (x: number, y: number, screenX: number, screenY: number, port: NodeCanvasPort?, link: NodeCanvasLink?) -> ()): RBXScriptConnection
	function Once(self, handler: (x: number, y: number, screenX: number, screenY: number, port: NodeCanvasPort?, link: NodeCanvasLink?) -> ()): RBXScriptConnection
end

-- --- queries ---------------------------------------------------------------

-- The filter every world query takes. What each member leaves out is decided
-- before any exact shape is tested.
declare extern type RaycastParams with
	-- Finds only what this group collides with. Raises for a group nobody
	-- registered.
	CollisionGroup: string

	-- The most parts an overlap or a cast reports, at most 65536. `Raycast` and
	-- the casts that answer with one hit ignore it.
	MaxParts: number

	-- `Exclude` passes through the listed instances and everything under them.
	-- `Include` finds only those.
	FilterType: "Exclude" | "Include"
	FilterDescendantsInstances: { Instance }

	-- What to do with parts whose `CanCollide` is false.
	Triggers: "Include" | "Exclude" | "Only"

	-- What the answer is for. A camera or an aim passes through parts marked
	-- with `PhysicsService:SetQueryPassThrough`. Movement passes through
	-- one-way surfaces that its direction may pass.
	Purpose: "Any" | "Movement" | "Camera" | "Aim"

	-- Whether the last query asked with this found more than it reported.
	read Truncated: boolean
end

declare RaycastParams: {
	new: () -> RaycastParams,
}

-- Where a query met a part. `Distance` is along the motion, and for
-- `GetClosestPoint` it is how far the surface is, negative inside.
export type RaycastResult = {
	Instance: Instance,
	Position: Vector3,
	Normal: Vector3,
	Distance: number,
	-- The part's surface name: what it feels like, not what it looks like.
	Material: string,
	-- The query began inside the part, so `Distance` is zero.
	StartsInside: boolean,
}

-- The water over or under a place. Heights are world Y; `RestHeight` leaves the
-- waves out, and `Depth` is from there to the bed. `Rapids` is 0 calm to 1 white.
export type WaterSample = {
	Body: Instance,
	Height: number,
	RestHeight: number,
	Depth: number,
	Normal: Vector3,
	Velocity: Vector3,
	Rapids: number,
}

-- One hit of a `PhysicalParticleField`'s particle. `Velocity` is what it came in
-- with, and `Speed` and `Direction` say the same. `Instance` is nil when the part
-- has gone since.
export type ParticleCollisionHit = {
	Instance: Instance?,
	Field: Instance,
	Position: Vector3,
	Direction: Vector3,
	Velocity: Vector3,
	Normal: Vector3,
	Speed: number,
	Age: number,
	ParticleId: number,
	ParticleComponents: { Radius: number, Color: Color3, Response: string },
}

-- `field.OnParticleCollision`.
declare extern type ParticleCollisionSignal with
	function Connect(self, handler: (hit: ParticleCollisionHit) -> ()): RBXScriptConnection
	function Once(self, handler: (hit: ParticleCollisionHit) -> ()): RBXScriptConnection
end

)LUAU";

	// The rest of the datatype vocabulary, emitted after the enums because
	// `TweenInfo` names two of them.
	//
	// **`Region3` is `core::AABB` and `Ray` is `core::Ray`**, which is why
	// neither carries a rotation: Roblox's `Region3` is an axis-aligned box and
	// the engine already had that box under the name every spatial query uses.
	//
	// A sequence keypoint is a table rather than a type of its own -
	// `{time, value, envelope}` for a number and `{time, Color3}` for a colour -
	// because two more userdata types for something written inline once is
	// surface nobody asked for.
	constexpr const char *LUAU_DATATYPES =
		R"LUAU(-- --- the datatype vocabulary ----------------------------------------------

declare extern type Vector2 with
	X: number
	Y: number
	Magnitude: number
	Unit: Vector2
	function __add(self, other: Vector2): Vector2
	function __sub(self, other: Vector2): Vector2
	function __mul(self, other: Vector2 | number): Vector2
	function __div(self, other: number): Vector2
	function __unm(self): Vector2
	function Dot(self, other: Vector2): number
	function Lerp(self, goal: Vector2, alpha: number): Vector2
end

declare Vector2: {
	new: (x: number?, y: number?) -> Vector2,
	zero: Vector2,
	one: Vector2,
	xAxis: Vector2,
	yAxis: Vector2,
}

declare extern type UDim with
	Scale: number
	Offset: number
end

declare UDim: {
	new: (scale: number?, offset: number?) -> UDim,
}

-- `Width` and `Height` are the same two members as `X` and `Y`, which is
-- Roblox's spelling and the run time's.
declare extern type UDim2 with
	X: UDim
	Y: UDim
	Width: UDim
	Height: UDim
	function __add(self, other: UDim2): UDim2
	function __sub(self, other: UDim2): UDim2
	function Lerp(self, goal: UDim2, alpha: number): UDim2
end

declare UDim2: {
	new: ((xScale: number?, xOffset: number?, yScale: number?, yOffset: number?) -> UDim2)
		& ((x: UDim, y: UDim) -> UDim2),
	-- Four numbers where two are zero is noise an author stops reading.
	fromScale: (x: number?, y: number?) -> UDim2,
	fromOffset: (x: number?, y: number?) -> UDim2,
}

declare extern type Rect with
	Min: Vector2
	Max: Vector2
	Width: number
	Height: number
end

declare Rect: {
	new: ((min: Vector2, max: Vector2) -> Rect)
		& ((minX: number?, minY: number?, maxX: number?, maxY: number?) -> Rect),
}

declare extern type Region3 with
	CFrame: CFrame
	Size: Vector3
end

declare Region3: {
	new: (min: Vector3, max: Vector3) -> Region3,
}

declare extern type NumberRange with
	Min: number
	Max: number
end

declare NumberRange: {
	-- One argument is the degenerate range, which is Roblox's shape.
	new: (min: number, max: number?) -> NumberRange,
}

-- The stops, added at v0.10 because a sequence became a *property* and a value
-- read back has to come back in a shape its own constructor accepts. Until then
-- `Keypoints` handed out `{time, value, envelope}` tables, and those are still
-- accepted by both constructors - the table form is how a gradient is written
-- inline and is not deprecated.
-- What an attribute may hold, which is `ecs::AttributeTypeAllowed`'s closed set.
--
-- At file scope because a `declare extern type ... with` block takes members and
-- not aliases, and because the TypeScript half needs the same for its own reason.
export type EngineAttribute =
	boolean | number | string | Vector3 | Color3 | CFrame
	| Vector2 | UDim | UDim2 | Rect | NumberRange | NumberSequence | ColorSequence
	| EnumItem

declare extern type NumberSequenceKeypoint with
	read Time: number
	read Value: number
	read Envelope: number
end

declare NumberSequenceKeypoint: {
	new: (time: number, value: number, envelope: number?) -> NumberSequenceKeypoint,
}

declare extern type ColorSequenceKeypoint with
	read Time: number
	read Value: Color3
end

declare ColorSequenceKeypoint: {
	-- No envelope: Roblox's colour keypoint has none and `core::ColorKeypoint`
	-- has no field for one.
	new: (time: number, value: Color3) -> ColorSequenceKeypoint,
}

declare extern type NumberSequence with
	read Keypoints: { NumberSequenceKeypoint }
	function Evaluate(self, time: number): number
end

declare NumberSequence: {
	new: ((value: number) -> NumberSequence)
		& ((from: number, to: number) -> NumberSequence)
		-- **Two overloads rather than one over a union**, which is a Luau
		-- inference limit rather than a design: `{ A | B }` does not unify
		-- against a table literal whose elements are all `A`, so the union form
		-- rejects the ordinary case to accept the mixed one. Both are listed and
		-- the run time takes either, element by element.
		& ((keypoints: { NumberSequenceKeypoint }) -> NumberSequence)
		& ((keypoints: { { number } }) -> NumberSequence),
}

declare extern type ColorSequence with
	read Keypoints: { ColorSequenceKeypoint }
	function Evaluate(self, time: number): Color3
end

declare ColorSequence: {
	new: ((value: Color3) -> ColorSequence)
		& ((from: Color3, to: Color3) -> ColorSequence)
		& ((keypoints: { ColorSequenceKeypoint }) -> ColorSequence)
		& ((keypoints: { { number | Color3 } }) -> ColorSequence),
}

declare extern type TweenInfo with
	Time: number
	DelayTime: number
	RepeatCount: number
	Reverses: boolean
	EasingStyle: Enum_EasingStyle
	EasingDirection: Enum_EasingDirection
	function Evaluate(self, time: number): number
end

declare TweenInfo: {
	new: (
		time: number?,
		style: Enum_EasingStyle?,
		direction: Enum_EasingDirection?,
		repeatCount: number?,
		reverses: boolean?,
		delayTime: number?
	) -> TweenInfo,
}

-- The direction is normalised on the way in, so the length an author passed is
-- not silently kept: `core::Ray::Direction` must be unit and Roblox's need not
-- be. `Ray.Unit` hands back the same ray.
declare extern type Ray with
	Origin: Vector3
	Direction: Vector3
	Unit: Ray
	function PointAt(self, distance: number): Vector3
end

declare Ray: {
	new: (origin: Vector3, direction: Vector3) -> Ray,
}

-- Indexed rather than streamed underneath: the seed is a salt and the draw
-- number is an index, so a script's sequence is a pure function of its seed and
-- how many values it has taken. Two runs agree and a recording replays.
declare extern type Random with
	function NextNumber(self, min: number?, max: number?): number
	-- As many calls of `NextNumber()` in one: `count` 32-bit floats from 0 to 1,
	-- for a script that makes meshes or plants. A million at most.
	function NextNumbers(self, count: number): buffer
	-- Inclusive of both ends, which is Roblox's contract.
	function NextInteger(self, min: number, max: number): number
	function NextUnitVector2(self): Vector2
	function NextUnitVector3(self): Vector3
end

declare Random: {
	new: (seed: number?) -> Random,
}

-- A curve through up to 128 points, immutable once made. t runs 0 to 1 over
-- the whole curve, each segment an equal share; distances are arc lengths.
-- Bezier points are anchor, handle, handle, anchor (3k + 1 open, 3k closed).
-- `core/types/Spline.hpp`.
declare extern type Spline with
	read Kind: EnumItem
	read Closed: boolean
	read Points: { Vector3 }
	read Length: number
	read SegmentCount: number
	function Position(self, t: number): Vector3
	-- Unit direction of travel.
	function Tangent(self, t: number): Vector3
	-- Looks along the tangent, its up as near up (default +Y) as it can be.
	function FrameAt(self, t: number, up: Vector3?): CFrame
	function PositionAtDistance(self, distance: number): Vector3
	function ParameterAtDistance(self, distance: number): number
	function DistanceAtParameter(self, t: number): number
	function ClosestParameter(self, point: Vector3): number
	-- count points evenly spaced by arc length, both ends included.
	function Sample(self, count: number): { Vector3 }
end

declare Spline: {
	-- kind defaults to CatmullRom (centripetal, through every point).
	new: (points: { Vector3 }, kind: (EnumItem | "Linear" | "CatmullRom" | "Bezier" | "BSpline")?, closed: boolean?) -> Spline,
}

declare extern type Scope with
	function Add(self, resource: any): Scope
	function AddBulk(self, resources: {any}): Scope
	function AddBulk(self, ...: any): Scope
	function Remove(self, resource: any): boolean
	function Clean(self): boolean
	function Destroy(self): boolean
	function IsAlive(self): boolean
	function Count(self): number
	function SetErrorHandler(self, handler: (message: string) -> ()): Scope
end

declare Scope: {
	new: () -> Scope,
}

-- A moment in UTC, held to the millisecond, with Roblox's members. Years
-- 1400 through 9999. `==`, `<` and `<=` compare two of them.
--
-- **Every date here replays.** `now` is the world's anchored real time plus its
-- simulated time, never a fresh read of the machine's clock, so two runs from
-- one snapshot see the same dates. Formats are en-us whatever locale is named.
declare extern type DateTime with
	UnixTimestamp: number
	UnixTimestampMillis: number
	function ToUniversalTime(self): DateTimeParts
	function ToLocalTime(self): DateTimeParts
	function ToIsoDate(self): string
	function FormatUniversalTime(self, format: string, locale: string): string
	function FormatLocalTime(self, format: string, locale: string): string
end

type DateTimeParts = {
	Year: number,
	Month: number,
	Day: number,
	Hour: number,
	Minute: number,
	Second: number,
	Millisecond: number,
}

declare DateTime: {
	now: () -> DateTime,
	-- This engine's sugar for `now`, callable with `.` or `:`.
	GetUTCNow: (self: any?) -> DateTime,
	-- This world's simulated seconds as a date in 1970.
	fromSimulated: () -> DateTime,
	fromUnixTimestamp: (seconds: number) -> DateTime,
	fromUnixTimestampMillis: (milliseconds: number) -> DateTime,
	fromUniversalTime: (
		year: number?, month: number?, day: number?, hour: number?, minute: number?,
		second: number?, millisecond: number?
	) -> DateTime,
	fromLocalTime: (
		year: number?, month: number?, day: number?, hour: number?, minute: number?,
		second: number?, millisecond: number?
	) -> DateTime,
	-- `nil` on text that is not an ISO 8601 date.
	fromIsoDate: (iso: string) -> DateTime?,
}

-- PNG bytes to and from 8-bit straight alpha RGBA, top row first, as a buffer
-- of width * height * 4 bytes, a flat array of those numbers, or rows
-- rows[y][x] = {r, g, b, a?}. level is the deflate level, 0 to 9 (default 6).
-- Bytes the codec refuses return nil and the reason.
declare Png: {
	Encode: (pixels: buffer, width: number, height: number, level: number?) -> (buffer?, string?),
	Decode: (png: buffer) -> (buffer?, number | string, number?),
	FromArray: (values: { number }, width: number, height: number, level: number?) -> (buffer?, string?),
	ToArray: (png: buffer) -> ({ number }?, number | string, number?),
	FromArray2D: (rows: { { { number } } }, level: number?) -> (buffer?, string?),
	ToArray2D: (png: buffer) -> ({ { { number } } }?, string?),
}

)LUAU";

	// The `BusStatus` string union, in each language's spelling.
	//
	// **Generated from `script::BusStatusWords` rather than written out, which is
	// what turns it from a comment into a check.** Both unions were hand-kept
	// text with a note asking whoever appended a status to remember, and nothing
	// in the build compared them against `script::DescribeStatus` - the third
	// category `AGENTS.md` rule 6 refuses. A status appended to
	// `world::BusStatus` now changes what this emits, so `just bindings-check`
	// fails by name until the checked-in declarations are regenerated.
	//
	// **Two layouts rather than one, because the two files are read by different
	// tools.** Luau's alias is one line, which is how the rest of that file
	// spells a union; TypeScript's is one member per line, which is what
	// `prettier` and every hand-written `.d.ts` in the ecosystem produce. A
	// shared layout would be wrong in one of the two.
	//
	// @param out  Where the declaration goes.
	// @param luau Luau's spelling when true, TypeScript's when false.
	void WriteBusStatus(std::ostream &out, bool luau) {
		const char *comment = luau ? "--" : "//";

		out << comment << " --- the bus services "
			<< "------------------------------------------------------\n\n";
		out << comment << " Every word `script::DescribeStatus` can hand back, generated from that\n"
			<< comment << " switch. A status a script branches on cannot be missing here, and a\n"
			<< comment << " status appended to `world::BusStatus` fails `just bindings-check` until\n"
			<< comment << " these files are regenerated.\n";

		const std::span<const std::string_view> words = engine::script::BusStatusWords();

		if (luau) {
			out << "export type BusStatus =";
			for (size_t index = 0; index < words.size(); index++) {
				out << (index == 0 ? " " : " | ") << '"' << words[index] << '"';
			}
			out << "\n\n";
			return;
		}

		out << "declare type BusStatus =\n";
		for (size_t index = 0; index < words.size(); index++) {
			out << "\t| \"" << words[index] << (index + 1 == words.size() ? "\";\n" : "\"\n");
		}
		out << "\n";
	}

	// `ScatterService` and the tables it takes and answers.
	//
	// The fields come from the tables the text and Studio's sliders are made from, with their help
	// as comments. What a method answers has all of them; what it takes may leave any out.
	void WriteScatterService(std::ostream &out, bool luau) {
		using engine::scene::StyleField;
		using engine::scene::StyleKind;
		const char *const comment = luau ? "--" : "//";
		const auto fields = [&](std::span<const StyleField> all, bool optional) {
			for (const StyleField &field : all) {
				const std::string type = field.Choice != nullptr
											 ? (luau ? "Enum_" : "Enum.") + std::string(field.Choice->Name)
										 : field.Count == 3				   ? "Color3"
										 : field.Kind == StyleKind::Switch ? "boolean"
																		   : "number";
				std::string name(field.Key);
				name[0] = static_cast<char>(name[0] - 'a' + 'A');
				if (!optional) out << "\t" << comment << " " << field.Help << ".\n";
				if (luau)
					out << "\t" << name << ": " << type << (optional ? "?" : "") << ",\n";
				else
					out << "\t" << name << (optional ? "?" : "") << ": " << type << ";\n";
			}
		};
		const auto table = [&](const std::string &name,
							   std::span<const StyleField> all,
							   bool optional,
							   std::string_view head) {
			out << (luau ? "export type " + name + " = {\n" : "interface " + name + " {\n") << head;
			fields(all, optional);
			out << "}\n";
		};

		out << comment
			<< " Stacks of biomes as tables, see `docs/engine/SCATTER.md`. What is read has every\n"
			<< comment << " field; the `Input` types may leave any out, which then has its default.\n"
			<< (luau ? R"LUAU(--
-- A mask is a block of cells that are solid or empty, which a piece names in `Mask`. `Solid` holds
-- the cells as short text.
export type ScatterMask = { Name: string, Cells: number, Layers: number, Solid: string }
-- Drawn by hand: layers from the foot up, each as many rows as a row has letters. A dot, a space
-- and a 0 are empty.
export type ScatterDrawing = { Name: string, Drawing: { { string } } }
export type ScatterMaskInput = ScatterMask | ScatterDrawing
)LUAU"
					 : R"TS(//
// A mask is a block of cells that are solid or empty, which a piece names in `Mask`. `Solid` holds
// the cells as short text.
interface ScatterMask { Name: string; Cells: number; Layers: number; Solid: string; }
// Drawn by hand: layers from the foot up, each as many rows as a row has letters. A dot, a space
// and a 0 are empty.
interface ScatterDrawing { Name: string; Drawing: string[][]; }
type ScatterMaskInput = ScatterMask | ScatterDrawing;
)TS");
		for (const bool optional : {false, true}) {
			const std::string end = optional ? "Input" : "";
			const std::string_view head =
				luau ? "\tName: string,\n\tIn: string?,\n" : "\tName: string;\n\tIn?: string;\n";
			table("ScatterBiome" + end, engine::scene::BiomeFields(), optional, head);
			table(
				"ScatterPiece" + end,
				engine::scene::PieceFields(),
				optional,
				std::string(head) + (luau ? "\tMask: string?,\n" : "\tMask?: string;\n")
			);
			const std::string lists =
				luau ? "\tBiomes: { ScatterBiome" + end + (optional ? " }?,\n" : " },\n") +
						   "\tPieces: { ScatterPiece" + end + (optional ? " }?,\n" : " },\n") +
						   "\tMasks: { ScatterMask" + end + (optional ? " }?,\n" : " },\n")
				: optional ? "\tBiomes?: ScatterBiomeInput[];\n\tPieces?: ScatterPieceInput[];\n"
							 "\tMasks?: ScatterMaskInput[];\n"
						   : "\tBiomes: ScatterBiome[];\n\tPieces: ScatterPiece[];\n"
							 "\tMasks: ScatterMask[];\n";
			table("ScatterStack" + end, engine::scene::ScatterCommonFields(), optional, lists);
		}
		out
			<< (luau ? R"LUAU(export type ScatterPreset = { Name: string, Size: number, Height: number }
export type ScatterAddOptions = { Name: string?, In: string?, Scale: number?, Amount: number? }

-- Makes, mixes and asks stacks of biomes. Every method takes a stack as a table, as its text or
-- as the name of a preset, and none changes what it is given.
declare extern type ScatterService with
	-- The stacks that come with the engine, with the size and height they were made for.
	function GetPresets(self): { ScatterPreset }
	-- The stack with every field filled in.
	function Read(self, stack: string | ScatterStack | ScatterStackInput): ScatterStack
	-- Its text, for `material:SetMaterialTexture("scatter", text)`.
	function Write(self, stack: string | ScatterStack | ScatterStackInput): string
	-- `stack` with `other` put in it as one biome that holds the rest: a small world of its own
	-- inside the biome `In`, at `Scale`, with `Amount` of its pieces.
	function Add(
		self,
		stack: string | ScatterStack | ScatterStackInput,
		other: string | ScatterStack | ScatterStackInput,
		options: ScatterAddOptions?
	): ScatterStack
	-- One biome with all that is in it, as a stack.
	function Take(self, stack: string | ScatterStack | ScatterStackInput, biome: string): ScatterStack
	-- A shape of your own, for the `Masks` of a stack. `solid` is asked once for each cell: `x` and
	-- `y` are -1 to 1 with `y` up the drawing, `z` is 0 at the foot and 1 at the top. 2 to 64
	-- `cells` on a side and 1 to 32 `layers`, 24 and 12 when left out.
	function CreateMask(
		self,
		name: string,
		solid: (x: number, y: number, z: number) -> boolean,
		cells: number?,
		layers: number?
	): ScatterMask
	-- How much of each biome there is at a place, 0 to 1. `place` is in sizes, `up` is how far the
	-- skin faces up, 1 when left out.
	function Sample(
		self, stack: string | ScatterStack | ScatterStackInput, place: Vector3, up: number?
	): { [string]: number }
	-- The same for a place in the world on a part that wears a stack, or nil for one that does not.
	function GetBiomesAt(self, part: Instance, position: Vector3, normal: Vector3?): { [string]: number }?
end

)LUAU"
					 : R"TS(interface ScatterPreset { Name: string; Size: number; Height: number; }
interface ScatterAddOptions { Name?: string; In?: string; Scale?: number; Amount?: number; }

// Makes, mixes and asks stacks of biomes. See the Luau half for what each method promises.
declare interface ScatterService {
	GetPresets(): ScatterPreset[];
	Read(stack: string | ScatterStackInput): ScatterStack;
	Write(stack: string | ScatterStackInput): string;
	Add(stack: string | ScatterStackInput, other: string | ScatterStackInput, options?: ScatterAddOptions): ScatterStack;
	Take(stack: string | ScatterStackInput, biome: string): ScatterStack;
	CreateMask(name: string, solid: (x: number, y: number, z: number) => boolean, cells?: number, layers?: number): ScatterMask;
	Sample(stack: string | ScatterStackInput, place: Vector3, up?: number): Record<string, number>;
	GetBiomesAt(part: Instance, position: Vector3, normal?: Vector3): Record<string, number> | null;
}

)TS");
	}

	// The globals that reach the class tree, so they are emitted after it.
	//
	// **`RunService` is a class and a value of the same name**, which is legal
	// because Luau keeps types and values in separate namespaces and is how
	// Roblox's own declarations spell a service.
	//
	// The bus services carry `(value, status, version)` back, which is the shape
	// `LuauBus.cpp` resumes a suspended thread with. Roblox's `GetAsync` returns
	// the value alone and swallows the rest; the status rides beside it here
	// because a refusal a script cannot see is a refusal it cannot handle.
	constexpr const char *LUAU_SERVICES =
		R"LUAU(declare extern type MessagingService with
	function PublishAsync(self, topic: string, message: any): (any, BusStatus, number)
	function SubscribeAsync(self, topic: string, handler: (message: any) -> ()): ()
end

declare extern type TeleportService with
	-- A correlated authority result, delivered at the next client script beat.
	TeleportResult: TeleportResultSignal

	-- A teleport did not happen: the destination does not exist, refused or
	-- never answered. The player is still here. `options` is the call's
	-- `TeleportOptions`, for a retry.
	TeleportInitFailed: TeleportInitFailedSignal

	-- This client's player got here by teleport. Fires once, and also for a
	-- handler connected after the arrival.
	LocalPlayerArrivedFromTeleport: TeleportArrivedSignal

	-- The authority request a client made. The server chooses whether it was
	-- handled, and only `Processed` makes the player leave this world.
	TeleportRequested: ((request: {
		Player: Instance,
		Place: string,
		Data: any,
		SpawnName: string,
		ServerInstanceId: string,
	}) -> {
		Decision: Enum_TeleportRequestDecision,
		Message: string?,
	})?

	-- Moves one player to another place. Nothing crosses but a name and the
	-- data, and the destination rebuilds them. The player stays here until the
	-- destination has it, so a failed teleport costs nothing.
	--
	-- On a client the player defaults to `LocalPlayer`, and the call asks the
	-- server's `TeleportRequested` rather than moving anybody.
	function Teleport(self, place: string, player: Instance?, data: any?, loadingGui: Instance?): ()

	-- Moves 1 to 50 players to one server, all together or not at all. Server
	-- only, like every call below that takes a list.
	function TeleportAsync(self, place: string, players: { Instance }, options: TeleportOptions?): {
		PrivateServerId: string,
		ReservedServerAccessCode: string,
	}

	-- Moves a party to one server and returns that server's `game.JobId`.
	function TeleportPartyAsync(self, place: string, players: { Instance }, data: any?, loadingGui: Instance?): string

	-- Moves one player to the server whose `game.JobId` is `instanceId`.
	function TeleportToPlaceInstance(
		self, place: string, instanceId: string, player: Instance?, spawnName: string?, data: any?, loadingGui: Instance?
	): ()

	-- Moves a group to the reserved server `accessCode` admits to.
	function TeleportToPrivateServer(
		self, place: string, accessCode: string, players: { Instance }, spawnName: string?, data: any?, loadingGui: Instance?
	): ()

	-- Moves one player to the `SpawnLocation` of that name in another place.
	function TeleportToSpawnByName(
		self, place: string, spawnName: string, player: Instance?, data: any?, loadingGui: Instance?
	): ()

	-- A new private server's access code and its `game.PrivateServerId`. The
	-- server starts when the first group is sent to it.
	function ReserveServerAsync(self, place: string): (string, string)
	function ReserveServer(self, place: string): (string, string)

	-- The data this client's player arrived with, or nil. Nil on a server:
	-- `Player:GetJoinData()` is its call.
	function GetLocalPlayerTeleportData(self): any

	-- The client's gui for the trip: what to show while leaving, and what came
	-- along on arrival.
	function SetTeleportGui(self, gui: Instance?): ()
	function GetArrivingTeleportGui(self): Instance?

	-- Values this client keeps across every teleport until it quits.
	function SetTeleportSetting(self, name: string, value: any): ()
	function GetTeleportSetting(self, name: string): any
end

declare extern type TeleportResultSignal with
	function Connect(
		self, handler: (id: number, decision: Enum_TeleportRequestDecision, message: string) -> ()
	): RBXScriptConnection
	function Once(
		self, handler: (id: number, decision: Enum_TeleportRequestDecision, message: string) -> ()
	): RBXScriptConnection
end

declare extern type TeleportInitFailedSignal with
	function Connect(self, handler: (
		player: Instance, result: Enum_TeleportResult, message: string, place: string, options: TeleportOptions?
	) -> ()): RBXScriptConnection
	function Once(self, handler: (
		player: Instance, result: Enum_TeleportResult, message: string, place: string, options: TeleportOptions?
	) -> ()): RBXScriptConnection
end

declare extern type TeleportArrivedSignal with
	function Connect(self, handler: (loadingGui: Instance?, data: any) -> ()): RBXScriptConnection
	function Once(self, handler: (loadingGui: Instance?, data: any) -> ()): RBXScriptConnection
end

-- `Player.OnTeleport`, on the server and on that player's own client.
declare extern type PlayerTeleportSignal with
	function Connect(self, handler: (state: Enum_TeleportState, place: string, spawnName: string) -> ()): RBXScriptConnection
	function Once(self, handler: (state: Enum_TeleportState, place: string, spawnName: string) -> ()): RBXScriptConnection
end

-- One channel's arrivals. `OpenChannel` hands one back per channel, so two
-- subsystems in one world listen to two of these rather than filtering one.
declare extern type CrossWorldSignal with
	function Connect(self, handler: (message: any, fromWorld: string) -> ()): RBXScriptConnection
	function Once(self, handler: (message: any, fromWorld: string) -> ()): RBXScriptConnection
end

-- The addressed route out of a world, which `MessagingService` is not.
--
-- A topic is a fan-out: the publisher does not know or care who is listening,
-- which is right for "the boss died" and wrong for "world B, here is the score
-- you asked me for". This names one channel on one world and delivers there
-- alone, so two subsystems talking between the same pair of worlds do not read
-- each other's traffic.
--
-- There is deliberately no `GetWorlds`. A world's storage cannot see its
-- siblings - the directory belongs to the barrier's router - so answering it
-- would mean the barrier stamping a list into every world every tick, which is
-- machinery nobody has asked for. `SendAsync` answering `NoSuchWorld` is the
-- honest half of the same question.
declare extern type CrossWorldService with
	-- Listens on a named channel and hands back that channel's signal. The
	-- handler is called `(message, fromWorldName)` - the sender's name is second
	-- because answering is the point, and the receiver already named the channel.
	--
	-- Takes effect at the next barrier, so a message sent in the same tick is
	-- refused. Raises when this world is over its bus budget for the tick.
	function OpenChannel(self, channel: string): CrossWorldSignal

	-- Stops delivery on a channel. Handlers already connected are left alone, so
	-- reopening it later finds them still there.
	function CloseChannel(self, channel: string): ()

	-- Sends a value to a named channel on a named world, and suspends until the
	-- barrier answers. `Ok`, or `NoSuchWorld`, `NoSuchChannel`, `WorldNotReady`
	-- or `Overflow` - a channel send carries no value back, so the status is the
	-- answer. Raises when this world is over its bus budget for the tick.
	function SendAsync(self, world: string, channel: string, message: any): (any, BusStatus, number)
end

declare extern type MemoryStoreService with
	function GetAsync(self, key: string): (any, BusStatus, number)
	function SetAsync(self, key: string, value: any): (any, BusStatus, number)
	function UpdateAsync(self, key: string, version: number, value: any): (any, BusStatus, number)
	function RemoveAsync(self, key: string): (any, BusStatus, number)
end

declare extern type DataStoreService with
	function GetAsync(self, key: string): (any, BusStatus, number)
	function SetAsync(self, key: string, value: any): (any, BusStatus, number)
	function RemoveAsync(self, key: string): (any, BusStatus, number)
end

-- What content this world holds, which is the other half of naming an asset.
--
-- A `MeshId` is a name a publisher wrote - an id does not cross - and until
-- this there was no way for a script to ask what those names were. Every list
-- is sorted, so a scene that lays content out arranges itself the same way on
-- every run.
declare extern type ContentService with
	-- Every mesh registered in this world, sorted. Empty on a headless server
	-- and before content has arrived, which are the same honest answer.
	function GetMeshes(self): { string }

	-- Every mesh the *store* published, sorted - the signed manifest, which a
	-- client verifies before it can fetch anything.
	--
	-- **This is what there is to name; `GetMeshes` is what has been named.** The
	-- two were one question until v0.10, because content was fetched by kind and
	-- so everything published arrived whether a scene wanted it or not. Nothing
	-- is fetched by kind now, which means a scene reading only `GetMeshes` sees
	-- what it has already asked for and can never discover anything.
	--
	-- Setting a `MeshId` from this list *is* the ask: the name enters the world
	-- and the next content pump fetches that one asset. Empty on a process with
	-- no content source, which is the honest answer.
	function GetPublishedMeshes(self): { string }

	-- The sheets a mesh's own submeshes name, in submesh order.
	--
	-- **What a model is wearing, which nothing else can answer.** A `MeshPart`
	-- wearing no `ColorMap` shows whatever each submesh recorded at bake time,
	-- and those names live inside the mesh file - so swapping a character's
	-- outfit meant guessing, with no way to learn the current sheet and no name
	-- to put back.
	--
	-- **Not sorted and not deduplicated**, unlike every other list here: which
	-- run wears which is a fact, and a character with twenty submeshes sharing
	-- four sheets is four names repeated. Empty for a built-in, which names
	-- none, and for a mesh this world has not been told about - the same two
	-- answers `GetTriangleCount` folds into zero, for the same reason.
	--
	-- A `Material`'s `ColorMap` overrides *every* run at once, so naming one of several is a
	-- character wearing one sheet all over.
	function GetMeshTextures(self, mesh: string): { string }

	-- Authored object-space mesh dimensions, or zero before content arrives.
	function GetMeshSize(self, mesh: string): Vector3

	-- Every texture registered in this world, sorted.
	function GetTextures(self): { string }

	-- A texture's flipbook grid and authored rate, or nil when it is a still
	-- image or this world has not been told about it.
	function GetFlipbook(self, texture: string): { Side: number, Frames: number, FrameRate: number }?

	-- The same number `MeshPart.TrianglesCount` gives, asked about a mesh
	-- rather than a part - so a layout can be sized before anything is built.
	function GetTriangleCount(self, mesh: string): number

	-- The lens shaders the engine ships, which `ShaderLens.Shader` may name
	-- without a `LensShader` instance.
	function GetBuiltInLensShaders(self): { string }

	-- A received mesh's geometry and skeleton, or nil before it arrives and
	-- on a headless server. `Vertices` is consecutive blocks that `Layout`
	-- describes, so it feeds `EditableMesh:SetGeometryFromBuffer` directly.
	-- Joint slots and `Parent` count from zero; a root's parent is -1.
	function ReadMesh(self, mesh: string): MeshReadout?
end

-- Where each field of a packed vertex buffer sits. A number is a byte offset
-- using `Stride`; a record gives its own. f32 fields, u16 joints, u16 or u32
-- indices.
export type EditableMeshBufferField = number | { Offset: number, Stride: number? }
export type EditableMeshBufferLayout = {
	VertexCount: number,
	IndexFormat: ("u16" | "u32")?,
	Stride: number?,
	Position: EditableMeshBufferField,
	Normal: EditableMeshBufferField?,
	UV: EditableMeshBufferField?,
	Color: EditableMeshBufferField?,
	Alpha: EditableMeshBufferField?,
	Joints: EditableMeshBufferField?,
	Weights: EditableMeshBufferField?,
	Attribute0: EditableMeshBufferField?,
	Attribute1: EditableMeshBufferField?,
	Attribute2: EditableMeshBufferField?,
	Attribute3: EditableMeshBufferField?,
}
-- `MotionDatabase:BuildFromClips` options. `Looped` names the clips that repeat.
export type MotionBuildOptions = {
	Looped: { string }?,
	SampleRate: number?,
	TrajectoryPositionWeight: number?,
	TrajectoryDirectionWeight: number?,
	FootPositionWeight: number?,
	FootVelocityWeight: number?,
	HipVelocityWeight: number?,
	ContactWeight: number?,
	EndingWeight: number?,
	LeftFoot: string?,
	RightFoot: string?,
	Hips: string?,
	LeftContact: string?,
	RightContact: string?,
}
-- What a MotionMatcher's last search did, for a readout.
export type MotionMatchInfo = {
	Clip: string,
	Time: number,
	Cost: number,
	Searches: number,
	Compared: number,
	Changes: number,
	Speed: number,
	-- The planned velocity now, on its way to the desired one.
	Velocity: Vector3,
}
export type MeshReadout = {
	VertexCount: number,
	IndexCount: number,
	JointCount: number,
	Layout: EditableMeshBufferLayout,
	Vertices: buffer,
	Indices: buffer,
	Submeshes: { { FirstIndex: number, IndexCount: number } },
	Skeleton: { { Name: string, Parent: number, Rest: CFrame, InverseBind: CFrame } },
}

export type ComputeElement = "u32" | "f32" | "f32x4"
export type ComputeAccess = "Read" | "Write" | "ReadWrite"
-- Opaque decimal ticket. Keep its string form; it can exceed exact numeric range.
export type ComputeTicket = string
export type ComputeBuffer = {
	Name: string,
	Type: ComputeElement,
	Capacity: number,
	Count: number?,
	CountBuffer: string?,
	Access: ComputeAccess?,
	External: boolean?,
}
export type ComputePort = {
	Name: string,
	Type: ComputeElement,
	Access: ComputeAccess?,
	Set: number,
	Binding: number,
	MinimumBytes: number?,
}
export type ComputeKernel = {
	Name: string,
	Version: number?,
	-- Exactly three local workgroup dimensions.
	Local: { number },
	Ports: { ComputePort },
	-- Exactly one of Source or BuiltIn must be supplied.
	Source: string?,
	BuiltIn: ("compute-classify.comp" | "compute-scan.comp" | "compute-add-offsets.comp" | "compute-scatter.comp")?,
}
export type ComputeBinding = { Port: string, Buffer: string }
export type ComputePass = {
	Name: string,
	Kernel: string,
	DispatchBuffer: string,
	Bindings: { ComputeBinding },
}
export type ComputePlan = {
	Buffers: { ComputeBuffer },
	Kernels: { ComputeKernel },
	Passes: { ComputePass },
	ErrorBuffers: { string }?,
}
export type ComputeInput = { Name: string, Type: ComputeElement, Count: number }
export type ComputeOutputRequest = { Name: string, MaximumElements: number }
export type ComputeRequest = { Inputs: { ComputeInput }, Outputs: { ComputeOutputRequest } }
export type ComputeOutput = { Name: string, Type: ComputeElement, Count: number, Bytes: number }
export type ComputePoll = {
	Status: "pending" | "complete" | "failed" | "cancelled",
	Code: string,
	Detail: string,
	Outputs: { ComputeOutput },
}
)LUAU"
		R"LUAU(
-- CPU noise batches and owner-bound asynchronous GPU buffer graphs.
declare extern type ComputeService with
	function NoiseGridAsync(
		self,
		width: number,
		depth: number,
		originX: number,
		originZ: number,
		step: number,
		context: "Serial" | "Threaded" | "Processed"?,
		originY: number?
	): { number }
	function StockGraph(self, name: "StableCompactU32", capacity: number): ComputePlan
	function DefineGraph(self, name: string, plan: ComputePlan): ComputeTicket
	-- Copied buffers follow Inputs order and contain exactly Count * element stride bytes.
	function SubmitGraph(self, name: string, request: ComputeRequest, ...: buffer): ComputeTicket
	function PollGraph(self, ticket: ComputeTicket): ComputePoll
	-- A read copies at most 65536 bytes from a completed output.
	function ReadGraphResult(self, ticket: ComputeTicket, name: string, offset: number, maximumBytes: number): buffer
	function CancelGraph(self, ticket: ComputeTicket): boolean
	function ReleaseGraph(self, ticket: ComputeTicket): boolean
end

export type NpcCadenceDomain = "perception" | "behaviour"
export type NpcCadenceReason = "current" | "first_update" | "scheduled" | "maximum_staleness"
	| "revision_changed" | "critical" | "demotion_hold" | "invalid_policy" | "clock_reset"
export type NpcCadenceAdmission = { due: boolean, reason: NpcCadenceReason, token: number }
export type NpcPerception = { visible: boolean, target_position: Vector3 }
export type NpcCoverPoint = { id: string, position: Vector3, distance: number, shields: boolean }
export type AffordancePoint = { id: string, position: Vector3, distance: number }
export type AffordanceInteractionResult = "interacted" | "unknown_affordance" | "no_character" | "out_of_range"

-- What `VegetationService` takes and answers. `docs/engine/VEGETATION.md` lists
-- a recipe's fields.
export type VegetationRecipe = { [string]: any }
export type VegetationInventOptions = { Seed: number?, Number: number?, Strangeness: number? }
export type VegetationPlantOptions = { Seed: number?, Age: number?, Season: number?, CFrame: CFrame?,
	Collide: boolean? }
export type VegetationMeshOptions = { Seed: number?, Age: number?, Season: number?, Level: number? }
export type VegetationQueryOptions = { Ground: boolean?, Species: string?, MaxPlants: number? }
-- `Standing` asks for the plants this machine has grown already, which costs next to nothing.
export type VegetationNearOptions = { Ground: boolean?, Species: string?, MaxPlants: number?, Standing: boolean? }
export type VegetationPlant = { Layer: Instance, Species: string, Position: Vector3, Up: Vector3, Height: number,
	Distance: number }
export type VegetationClimate = { Temperature: number, Moisture: number, Fertility: number, Slope: number,
	WaterDistance: number }
export type VegetationArea = { Layer: Instance, Position: Vector3, Radius: number }
export type VegetationStats = { Chunks: number, Tiles: number, Waiting: number, NearestMissing: number, Trees: number,
	GroundPlants: number, Trunks: number, Undrawn: number, Individuals: number, Triangles: number, MeshBytes: number,
	PlantBytes: number, PlaceMilliseconds: number, GrowMilliseconds: number }

-- Node graphs a script builds, runs and draws. The service works on handles;
-- the NodeGraph global wraps them in objects. See NodeGraphService.hpp.
export type NodeGraphHandle = number
export type NodeGraphPort = { Name: string, Type: string?, Optional: boolean?, MaximumLinks: number?, Default: any?,
	Generic: string?, Constraints: { string }? }
export type NodeGraphParam = { Name: string, Type: string?, Default: any?, Label: string?, Widget: string?,
	Minimum: number?, Maximum: number? }
export type NodeGraphNodeSpec = { Id: string, Version: number?, Category: string?, Label: string?,
	Inputs: { NodeGraphPort }?, Outputs: { NodeGraphPort }?, Params: { NodeGraphParam }?, Pure: boolean?,
	Bypass: { { Input: string, Output: string } }?, Evaluate: ((ctx: { Node: string, Params: { [string]: any } }, inputs: { [string]: any }) -> { [string]: any }?)? }
export type NodeGraphNodeReport = { Status: string, Note: string, Milliseconds: number, Bytes: number }
export type NodeGraphReport = { RunNumber: number, Ran: number, Cached: number, Skipped: number, Waiting: number,
	Failed: number, Bypassed: number, Budget: number, Milliseconds: number, Complete: boolean, PeakBytes: number,
	RetainedBytes: number, Nodes: { [string]: NodeGraphNodeReport } }
export type NodeGraphHookInfo = { Node: string?, Def: string?, Wave: number?, RunNumber: number, Status: string?,
	Milliseconds: number? }
export type NodeGraphConnection = { Connected: boolean, Disconnect: (self: NodeGraphConnection) -> () }
export type NodeGraphSignal = { Connect: (self: NodeGraphSignal, handler: (info: NodeGraphHookInfo) -> ()) -> NodeGraphConnection }
export type NodeGraphRegistry = {
	DefineType: (self: NodeGraphRegistry, id: string, spec: { Label: string?, Wire: Color3? }?) -> (),
	DefineNode: (self: NodeGraphRegistry, spec: NodeGraphNodeSpec) -> (),
	-- Defines the built-in geometry.* nodes over math.mesh.
	AddGeometryNodes: (self: NodeGraphRegistry) -> (),
	Destroy: (self: NodeGraphRegistry) -> (),
}
export type NodeGraphGraph = {
	Registry: NodeGraphRegistry,
	AddNode: (self: NodeGraphGraph, def: string, params: { [string]: any }?, position: Vector2?, id: string?) -> string,
	RemoveNode: (self: NodeGraphGraph, node: string) -> boolean,
	Link: (self: NodeGraphGraph, from: string, fromPort: string, to: string, toPort: string) -> (),
	Unlink: (self: NodeGraphGraph, from: string, fromPort: string, to: string, toPort: string) -> boolean,
	SetParam: (self: NodeGraphGraph, node: string, name: string, value: any) -> (),
	MoveNode: (self: NodeGraphGraph, node: string, position: Vector2) -> (),
	SetBypass: (self: NodeGraphGraph, node: string, bypassed: boolean) -> (),
	SetCollapsed: (self: NodeGraphGraph, node: string, collapsed: boolean) -> (),
	SetDisabled: (self: NodeGraphGraph, node: string, disabled: boolean) -> (),
	Save: (self: NodeGraphGraph) -> string,
	Load: (self: NodeGraphGraph, text: string) -> (),
	PublishTo: (self: NodeGraphGraph, instance: Instance) -> (),
	Commit: (self: NodeGraphGraph) -> (),
	-- Image graphs: export, commit, outputs, named inputs, bindings, precision.
	ToImageDocument: (self: NodeGraphGraph) -> string,
	CommitTo: (self: NodeGraphGraph, instance: ImageGraph) -> (),
	GetOutputs: (self: NodeGraphGraph) -> { { Name: string, Node: string, Space: string, Format: string } },
	SetOutput: (self: NodeGraphGraph, name: string, node: string, options: { Space: ("srgb" | "linear")?, Format: ("rgba8" | "r16f" | "rgba16f")? }?) -> (),
	RemoveOutput: (self: NodeGraphGraph, name: string) -> boolean,
	GetParameters: (self: NodeGraphGraph) -> { { Name: string, Default: number | boolean | Color3 | string } },
	SetParameter: (self: NodeGraphGraph, name: string, default: number | boolean | Color3 | string) -> (),
	RemoveParameter: (self: NodeGraphGraph, name: string) -> boolean,
	GetBindings: (self: NodeGraphGraph) -> { { Node: string, Property: string, Input: string } },
	Bind: (self: NodeGraphGraph, node: string, property: string, input: string) -> (),
	Unbind: (self: NodeGraphGraph, node: string, property: string) -> boolean,
	SetPrecision: (self: NodeGraphGraph, precision: "byte" | "wide") -> (),
	GetPrecision: (self: NodeGraphGraph) -> string,
	-- CPU evaluation: a stepped run, or the whole image at once.
	BeginImage: (self: NodeGraphGraph, output: string?) -> NodeGraphImageRun,
	BeginImageNode: (self: NodeGraphGraph, node: string) -> NodeGraphImageRun,
	ReadImage: (self: NodeGraphGraph, output: string?) -> (buffer, number, number),
	ReadNode: (self: NodeGraphGraph, node: string) -> (buffer, number, number),
	ClearCache: (self: NodeGraphGraph) -> (),
	GetNodes: (self: NodeGraphGraph) -> { { Id: string, Def: string, X: number, Y: number, Bypassed: boolean, Disabled: boolean, Collapsed: boolean, Params: { [string]: any } } },
	GetLinks: (self: NodeGraphGraph) -> { { From: string, FromPort: string, To: string, ToPort: string } },
	Validate: (self: NodeGraphGraph, domain: string?) -> { { Code: string, Message: string, Node: string, Port: string } },
	Destroy: (self: NodeGraphGraph) -> (),
}
export type NodeGraphImageProgress = { Done: number, Total: number, Finished: boolean, Next: string?,
	Nodes: { { Id: string, Kind: string, Done: boolean, Milliseconds: number, Width: number, Height: number } } }
export type NodeGraphImageRun = {
	Graph: NodeGraphGraph,
	Step: (self: NodeGraphImageRun, count: number?) -> NodeGraphImageProgress,
	Finish: (self: NodeGraphImageRun) -> NodeGraphImageProgress,
	Progress: (self: NodeGraphImageRun) -> NodeGraphImageProgress,
	ReadNode: (self: NodeGraphImageRun, node: string) -> (buffer, number, number),
	Result: (self: NodeGraphImageRun) -> (buffer, number, number),
	Destroy: (self: NodeGraphImageRun) -> (),
}
export type NodeGraphImageKind = { Id: string, Label: string, Inputs: { { Name: string, Optional: boolean } },
	Properties: { { Key: string, Kind: string, Minimum: number, Maximum: number, Choices: { string }, Bindable: boolean } } }
export type NodeGraphRunner = {
	Graph: NodeGraphGraph,
	Domain: string,
	PreRun: NodeGraphSignal, PostRun: NodeGraphSignal, PreNode: NodeGraphSignal, PostNode: NodeGraphSignal,
	PreCompute: NodeGraphSignal, PostCompute: NodeGraphSignal,
	Run: (self: NodeGraphRunner, inputs: { [string]: { [string]: any } }?) -> NodeGraphReport,
	RunAsync: (self: NodeGraphRunner, inputs: { [string]: { [string]: any } }?) -> NodeGraphReport,
	Output: (self: NodeGraphRunner, node: string, port: string) -> any,
	Destroy: (self: NodeGraphRunner) -> (),
}
export type NodeGraphDrawCommand = { Kind: string, Ax: number, Ay: number, Bx: number, By: number, Cx: number,
	Cy: number, Dx: number, Dy: number, Fill: Color3, FillAlpha: number, Stroke: Color3, StrokeAlpha: number,
	Thickness: number, Radius: number, TextSize: number, Text: string }
export type NodeGraphView = {
	Graph: NodeGraphGraph,
	Parent: Instance?,
	Paint: ((commands: { NodeGraphDrawCommand }, graph: NodeGraphGraph) -> ())?,
	Size: Vector2?,
	read Canvas: NodeCanvas?,
	SetTheme: (self: NodeGraphView, options: { [string]: any }) -> (),
	GetDrawCommands: (self: NodeGraphView, size: Vector2?) -> { NodeGraphDrawCommand },
	Refresh: (self: NodeGraphView) -> (),
	Destroy: (self: NodeGraphView) -> (),
}
export type NodeGraphEvent<T...> = {
	Connect: (self: NodeGraphEvent<T...>, handler: (T...) -> ()) -> { Connected: boolean, Disconnect: (self: any) -> () },
	Once: (self: NodeGraphEvent<T...>, handler: (T...) -> ()) -> { Connected: boolean, Disconnect: (self: any) -> () },
}
-- Templates and a live graph of built-in NodeCanvas instances on one canvas.
-- Template specs and status, style and link tables are documented in
-- NodeGraphPrelude.cpp beside each member.
export type NodeGraphManager = {
	read Canvas: NodeCanvas,
	NodeAdded: NodeGraphEvent<NodeCanvasNode>,
	NodeRemoved: NodeGraphEvent<string>,
	Linked: NodeGraphEvent<NodeCanvasLink>,
	Unlinked: NodeGraphEvent<string, string, string, string>,
	ValueChanged: NodeGraphEvent<NodeCanvasNode, string, any>,
	InsertRequested: NodeGraphEvent<Vector2, NodeCanvasPort?, NodeCanvasLink?>,
	DefineType: (self: NodeGraphManager, id: string, spec: { [string]: any }?) -> (),
	DefineNode: (self: NodeGraphManager, spec: { [string]: any }) -> (),
	GetTemplates: (self: NodeGraphManager) -> { { [string]: any } },
	AddNode: (self: NodeGraphManager, template: string, position: Vector2?, id: string?) -> NodeCanvasNode,
	GetNode: (self: NodeGraphManager, id: string) -> NodeCanvasNode?,
	GetNodes: (self: NodeGraphManager) -> { NodeCanvasNode },
	RemoveNode: (self: NodeGraphManager, node: string | NodeCanvasNode) -> (),
	Connect: (self: NodeGraphManager, from: string | NodeCanvasNode, fromPort: string, to: string | NodeCanvasNode, toPort: string) -> NodeCanvasLink,
	Disconnect: (self: NodeGraphManager, link: NodeCanvasLink) -> (),
	GetLinks: (self: NodeGraphManager) -> { NodeCanvasLink },
	GetLinksOf: (self: NodeGraphManager, node: string | NodeCanvasNode) -> { NodeCanvasLink },
	GetPort: (self: NodeGraphManager, node: string | NodeCanvasNode, name: string, direction: (string | Enum_NodePortDirection)?) -> NodeCanvasPort?,
	GetValue: (self: NodeGraphManager, node: string | NodeCanvasNode, key: string) -> any,
	SetValue: (self: NodeGraphManager, node: string | NodeCanvasNode, key: string, value: any) -> (),
	GetValues: (self: NodeGraphManager, node: string | NodeCanvasNode) -> { [string]: any },
	SetStatus: (self: NodeGraphManager, node: string | NodeCanvasNode, status: { [string]: any }) -> (),
	StyleNode: (self: NodeGraphManager, node: string | NodeCanvasNode, style: { [string]: any }) -> (),
	StyleLink: (self: NodeGraphManager, link: NodeCanvasLink, style: { [string]: any }) -> (),
	SetLinkValue: (self: NodeGraphManager, link: NodeCanvasLink, value: any) -> (),
	SetOutputValue: (self: NodeGraphManager, node: string | NodeCanvasNode, port: string, value: any) -> (),
	AddWaypoint: (self: NodeGraphManager, link: NodeCanvasLink, position: Vector2, showValue: boolean?) -> NodeCanvasWaypoint,
	GetWaypoints: (self: NodeGraphManager, link: NodeCanvasLink) -> { NodeCanvasWaypoint },
	OpenPalette: (self: NodeGraphManager, at: Vector2, screen: Vector2, port: NodeCanvasPort?, link: NodeCanvasLink?) -> (),
	ClosePalette: (self: NodeGraphManager) -> (),
	Splice: (self: NodeGraphManager, node: string | NodeCanvasNode, link: NodeCanvasLink) -> boolean,
	SetSteps: (self: NodeGraphManager, node: string | NodeCanvasNode, steps: { { Label: string?, State: string?, Note: string? } }) -> (),
	Group: (self: NodeGraphManager, nodes: { string | NodeCanvasNode }, title: string?, color: Color3?) -> NodeCanvasGroup,
	Ungroup: (self: NodeGraphManager, group: NodeCanvasGroup) -> (),
	GetGroups: (self: NodeGraphManager) -> { NodeCanvasGroup },
	Compress: (self: NodeGraphManager, nodes: { string | NodeCanvasNode }, title: string?, id: string?) -> NodeCanvasNode,
	Expand: (self: NodeGraphManager, node: string | NodeCanvasNode) -> { NodeCanvasNode },
	SaveAsTemplate: (self: NodeGraphManager, node: string | NodeCanvasNode, id: string, category: string?) -> { [string]: any },
	GetCustomSpec: (self: NodeGraphManager, node: string | NodeCanvasNode) -> { [string]: any }?,
	Serialize: (self: NodeGraphManager) -> { [string]: any },
	Load: (self: NodeGraphManager, data: { [string]: any }) -> (),
	Clear: (self: NodeGraphManager) -> (),
	Destroy: (self: NodeGraphManager) -> (),
}
declare NodeGraph: {
	Registry: { new: () -> NodeGraphRegistry },
	Graph: {
		new: (registry: NodeGraphRegistry) -> NodeGraphGraph,
		load: (registry: NodeGraphRegistry, text: string) -> NodeGraphGraph,
		subscribe: (registry: NodeGraphRegistry, instance: Instance) -> NodeGraphGraph,
		fromImageGraph: (instance: ImageGraph) -> NodeGraphGraph,
		newImage: () -> NodeGraphGraph,
		fromImageDocument: (document: string) -> NodeGraphGraph,
		fromProcedural: () -> NodeGraphGraph,
		hostNames: () -> { string },
		fromHost: (name: string) -> NodeGraphGraph,
	},
	Runner: { new: (graph: NodeGraphGraph, domain: string?) -> NodeGraphRunner },
	View: { new: (graph: NodeGraphGraph, options: { [string]: any }?) -> NodeGraphView },
	Manager: { new: (canvas: NodeCanvas, options: { Palette: boolean? }?) -> NodeGraphManager },
	Icons: { string },
	Themes: { string },
	Domains: { string },
	ImageKinds: () -> { NodeGraphImageKind },
}

)LUAU"
		R"LUAU(declare extern type NodeGraphService with
	function CreateRegistry(self): NodeGraphHandle
	function DefineType(self, registry: NodeGraphHandle, id: string, spec: any?): ()
	function DefineNode(self, registry: NodeGraphHandle, spec: any, evaluate: any?): ()
	function CreateGraph(self, registry: NodeGraphHandle): NodeGraphHandle
	function AddNode(self, graph: NodeGraphHandle, def: string, params: any?, x: number?, y: number?, id: string?): string
	function RemoveNode(self, graph: NodeGraphHandle, node: string): boolean
	function Link(self, graph: NodeGraphHandle, from: string, fromPort: string, to: string, toPort: string): ()
	function Unlink(self, graph: NodeGraphHandle, from: string, fromPort: string, to: string, toPort: string): boolean
	function SetParam(self, graph: NodeGraphHandle, node: string, name: string, value: any): ()
	function MoveNode(self, graph: NodeGraphHandle, node: string, x: number, y: number): ()
	function SetBypass(self, graph: NodeGraphHandle, node: string, bypassed: boolean?): ()
	function SetCollapsed(self, graph: NodeGraphHandle, node: string, collapsed: boolean?): ()
	function SetDisabled(self, graph: NodeGraphHandle, node: string, disabled: boolean?): ()
	function Save(self, graph: NodeGraphHandle): string
	function Load(self, graph: NodeGraphHandle, text: string): ()
	function OpenImageGraph(self, document: string): { Graph: NodeGraphHandle, Registry: NodeGraphHandle }
	function WriteImageGraph(self, graph: NodeGraphHandle): string
	function NewImageGraph(self): { Graph: NodeGraphHandle, Registry: NodeGraphHandle }
	function ImageOutputs(self, graph: NodeGraphHandle): any
	function SetImageOutput(self, graph: NodeGraphHandle, name: string, node: string, options: any?): ()
	function RemoveImageOutput(self, graph: NodeGraphHandle, name: string): boolean
	function ImageParameters(self, graph: NodeGraphHandle): any
	function SetImageParameter(self, graph: NodeGraphHandle, name: string, value: any): ()
	function RemoveImageParameter(self, graph: NodeGraphHandle, name: string): boolean
	function ImageBindings(self, graph: NodeGraphHandle): any
	function BindImage(self, graph: NodeGraphHandle, node: string, property: string, input: string): ()
	function UnbindImage(self, graph: NodeGraphHandle, node: string, property: string): boolean
	function SetImagePrecision(self, graph: NodeGraphHandle, precision: string): ()
	function ImagePrecision(self, graph: NodeGraphHandle): string
	function ImageKinds(self): any
	function BeginImageRun(self, graph: NodeGraphHandle, target: string?, node: boolean?): NodeGraphHandle
	function StepImageRun(self, run: NodeGraphHandle, count: number?): any
	function ImageRunProgress(self, run: NodeGraphHandle): any
	function ReadImageRun(self, run: NodeGraphHandle, node: string?): buffer
	function OpenProcedural(self): { Graph: NodeGraphHandle, Registry: NodeGraphHandle }
	function HostGraphNames(self): { string }
	function OpenHostGraph(self, name: string): { Graph: NodeGraphHandle, Registry: NodeGraphHandle }
	function GetNodes(self, graph: NodeGraphHandle): any
	function GetLinks(self, graph: NodeGraphHandle): any
	function Validate(self, graph: NodeGraphHandle, domain: string?): any
	function CreateRunner(self, graph: NodeGraphHandle, domain: string?): NodeGraphHandle
	function SetHook(self, runner: NodeGraphHandle, name: string, hook: any?): ()
	function Run(self, runner: NodeGraphHandle, inputs: any?): NodeGraphReport
	function Output(self, runner: NodeGraphHandle, node: string, port: string): any
	function CreateView(self, graph: NodeGraphHandle, options: any?): NodeGraphHandle
	function SetViewTheme(self, view: NodeGraphHandle, options: any): ()
	function SetViewRun(self, view: NodeGraphHandle, runner: NodeGraphHandle): ()
	function GetDrawCommands(self, view: NodeGraphHandle, width: number, height: number): { NodeGraphDrawCommand }
	function RenderView(self, view: NodeGraphHandle, canvas: Instance): NodeCanvas?
	function SyncView(self, view: NodeGraphHandle): ()
	function ResetView(self, view: NodeGraphHandle): ()
	function InsertMatches(self, view: NodeGraphHandle, filter: string?, port: Instance?): { { Id: string, Label: string } }
	function LinkInserted(self, view: NodeGraphHandle, node: string, port: Instance?): boolean
	function SpliceInserted(self, view: NodeGraphHandle, node: string, link: Instance): boolean
	function Destroy(self, handle: NodeGraphHandle): ()
	function IconNames(self): { string }
	function ObjectCount(self): number
	function ThemeNames(self): { string }
	function Domains(self): { string }
end

-- Admission and publication for authored NPC work and optional presentation tiers.
-- Omitted presentation pairs preserve existing policy or keep new subjects full fidelity.
declare extern type UpdateCadenceService with
	function Configure(self, actor: Instance, identity: string, perceptionIntervalTicks: number,
		perceptionMaximumStalenessTicks: number, behaviourIntervalTicks: number,
		behaviourMaximumStalenessTicks: number, demotionDelayTicks: number,
		visualPoseIntervalTicks: number?, visualPoseMaximumStalenessTicks: number?,
		cosmeticEffectsIntervalTicks: number?, cosmeticEffectsMaximumStalenessTicks: number?): boolean
	function SetCombat(self, actor: Instance, active: boolean): boolean
	function BeginUpdate(self, actor: Instance, domain: NpcCadenceDomain, sourceRevision: number): NpcCadenceAdmission
	function CommitPerception(self, actor: Instance, token: number, sourceRevision: number,
		visible: boolean, targetPosition: Vector3, completed: boolean): boolean
	function CommitBehaviour(self, actor: Instance, token: number, sourceRevision: number,
		moveDirection: Vector3, completed: boolean): boolean
	function Perception(self, actor: Instance): NpcPerception?
	function Behaviour(self, actor: Instance): Vector3?
	function CombatReady(self, actor: Instance, sourceRevision: number): boolean
	function Cover(self, actor: Instance, radius: number): { NpcCoverPoint }
end

-- Authored affordances by id: find a part, the nearest Interactable for a
-- prompt, an interaction that fires the part's Interacted signal, and the
-- Climbable a character is on.
declare extern type AffordanceService with
	function FindAffordance(self, id: string): Instance?
	function GetNearestInteractable(self, character: Instance): AffordancePoint?
	function Interact(self, character: Instance, id: string): AffordanceInteractionResult
	function GetClimbing(self, character: Instance): string?
end

-- Plants grown from recipes. A `VegetationLayer` instance under `Workspace` grows
-- species on a surface mask or on the terrain; this service holds the species,
-- makes single plants, and answers and clears what a layer grew.
--
-- Recipes and clearings belong to the server, and changing them on a client
-- raises. Every option is optional, and an unknown one raises.
declare extern type VegetationService with
	-- Every species name this world knows, built in and stored.
	function GetSpecies(self): { string }
	-- The species of each built-in biome, by the biome's name.
	function GetBiomes(self): { [string]: { string } }
	function GetRecipe(self, species: string): VegetationRecipe
	-- Makes up a species for a biome, the same for the same options on every machine.
	-- Stores nothing: pass the recipe to `SetRecipe` under its `Name`.
	function InventRecipe(self, biome: string, options: VegetationInventOptions?): VegetationRecipe
	-- Fields left out keep what the species has now. A new name makes a species.
	function SetRecipe(self, species: string, recipe: VegetationRecipe): Instance

	-- One plant as a `Model` with four levels of detail.
	function CreatePlant(self, species: string, options: VegetationPlantOptions?): Model
	-- One plant's mesh at one level of detail, 0 the finest and 3 the coarsest.
	function CreatePlantMesh(self, species: string, options: VegetationMeshOptions?): EditableMesh

	-- The plants whose roots are within `radius`, nearest first. Works out what
	-- a layer grows there, so it answers for ground no viewer is near. That takes
	-- milliseconds: ask often only with `Standing`.
	function GetPlantsNear(
		self, position: Vector3, radius: number, layer: Instance?, options: VegetationNearOptions?
	): { VegetationPlant }
	-- Takes what `GetPlantsNear` would find, and returns it. The plants stay
	-- gone until `Restore`.
	function Harvest(
		self, position: Vector3, radius: number, layer: Instance?, options: VegetationQueryOptions?
	): { VegetationPlant }
	-- Clears a circle. False when a layer remembers no more clearings.
	function Clear(self, position: Vector3, radius: number, layer: Instance?): boolean
	-- Lets everything grow back, and returns how many clearings it forgot.
	function Restore(self, layer: Instance?): number

	-- Presses grass, ferns and bushes down in a circle, for layers with a
	-- `TrailSeconds`. On the server every player sees it, on a client its own.
	-- `strength` is 0 to 1, and 1 when left out.
	function Trample(self, position: Vector3, radius: number, strength: number?): ()
	-- How trodden the ground is there, 0 to 1.
	function GetTrample(self, position: Vector3): number

	function SampleClimate(self, layer: Instance, position: Vector3, normal: Vector3?): VegetationClimate
	-- The colour the ground cover has there, for tinting the ground below it.
	function GetGroundColor(self, layer: Instance, position: Vector3, normal: Vector3?): Color3
	-- Grows a layer again, after a script moved its ground.
	function Refresh(self, layer: Instance?): ()
	function GetStats(self, layer: Instance): VegetationStats

	PlantsCleared: VegetationAreaSignal
	PlantsRestored: VegetationAreaSignal
	-- A layer has grown everything near its viewers.
	LayerGrown: VegetationLayerSignal
end
declare extern type VegetationAreaSignal with
	function Connect(self, handler: (area: VegetationArea) -> ()): RBXScriptConnection
	function Once(self, handler: (area: VegetationArea) -> ()): RBXScriptConnection
end
declare extern type VegetationLayerSignal with
	function Connect(self, handler: (grown: { Layer: Instance }) -> ()): RBXScriptConnection
	function Once(self, handler: (grown: { Layer: Instance }) -> ()): RBXScriptConnection
end

-- One row of a LocalizationTable. Key or Source names it; Values holds a
-- text for each locale.
export type LocalizationEntry = {
	Key: string?,
	Source: string?,
	Context: string?,
	Example: string?,
	Values: { [string]: string }?,
}

-- One chat message as a handler receives it. Status is "Success" for a
-- delivered message, "Sending" for this host's own queued send, or the reason
-- the authority refused it.
export type ChatMessage = {
	MessageId: string,
	Channel: string,
	Text: string,
	Status: string,
	Timestamp: number,
	SenderUserId: number,
	SenderName: string,
}

declare extern type ChatMessageSignal with
	function Connect(self, handler: (message: ChatMessage) -> ()): RBXScriptConnection
	function Once(self, handler: (message: ChatMessage) -> ()): RBXScriptConnection
end

export type ProceduralTicket = string
export type ProceduralRegion = { X: number, Z: number, Cells: number }
export type ProceduralSourceKey = { Kind: "Village" | "Entrance", Name: string }
export type ProceduralSource = {
	Kind: "Village" | "Entrance",
	Name: string,
	X: number,
	Z: number,
	TargetVillage: string?,
}
export type ProceduralParameter = { Node: string, Name: string, Value: number }
export type ForestVillageConfiguration = {
	Name: string,
	-- Unsigned 64-bit seed in decimal string form.
	Seed: string,
	Regions: { ProceduralRegion },
	Sources: { ProceduralSource },
	Parameters: { ProceduralParameter }?,
}
export type ProceduralSpline = { Name: string, EntranceName: string, ControlX: number, ControlZ: number }
export type ProceduralOverride = { TargetId: string, Action: "Delete" } | {
	TargetId: string,
	Action: "Replace",
	X: number,
	Z: number,
	RotationQuarterTurns: number,
	Variant: number,
	Material: number,
	SourceName: string,
}
export type ProceduralProgress = {
	Status: "Pending" | "Ready" | "Canceled" | "Failed" | "Published",
	CandidateCells: number,
	WorkUnits: number,
	SpatialTests: number,
	Placements: number,
	Roads: number,
	ArtifactDigest: string,
	Diagnostic: string,
}
)LUAU"
		R"LUAU(
-- Copied CPU generation and signed baked-region references.
declare extern type ProceduralService with
	function ConfigureForestVillage(self, configuration: ForestVillageConfiguration): boolean
	function SetSource(self, source: ProceduralSource): boolean
	function RemoveSource(self, source: ProceduralSourceKey): boolean
	function SetSpline(self, spline: ProceduralSpline): boolean
	function RemoveSpline(self, name: string): boolean
	function SetOverride(self, override: ProceduralOverride): boolean
	function RemoveOverride(self, targetId: string): boolean
	function Generate(self, scope: ProceduralRegion, mesh: EditableMesh, part: MeshPart): ProceduralTicket
	function UseBaked(self, scope: ProceduralRegion, mesh: EditableMesh, part: MeshPart, descriptionName: string): boolean
	function Progress(self, ticket: ProceduralTicket): ProceduralProgress
	function Cancel(self, ticket: ProceduralTicket): boolean
	function Publish(self, tickets: { ProceduralTicket }): boolean
	function Release(self, ticket: ProceduralTicket): boolean
end

-- A copied, non-parented capture request. CameraId is `current_view` or a
-- stable DataFactoryId for a Camera, never a live Instance reference.
export type DataSceneOptions = {
	SchemaVersion: "data-scene-options/v1",
	Channels: { string },
	CameraId: string,
	Pipeline: string,
	CaptureNode: string,
	ViewSlot: number,
	TemporalHistory: "preserve",
	StorageProfile: "lossless" | "training_compact",
	Output: "raw_planes",
	IncludeSceneData: boolean,
	IncludeExactMasks: false,
	CoordinateSpace: "world_camera_image",
	NoiseMode: "none" | "gaussian",
	NoiseSeed: number,
	NoiseSigma: number,
}

-- Read-only ECS observations for a data factory. Returned records are copies;
-- entities without a unique DataFactoryId string are intentionally omitted.
declare extern type DataSceneService with
	function GetCapabilities(self): any
	function GetSceneSnapshot(self, limit: number?): any
	function GetCameraRenderingData(self, camera: Instance, objectLimit: number?): any
	function GetEditableImageMetadata(self, image: Instance): any
	function GetCaptureChannels(self): any
	function Capture(self, request: any): any
	function SubmitViewCameraMutation(self, request: any): any
	function CancelViewCameraMutation(self, ticket: string): any
	function PollViewCameraMutation(self, ticket: string): any
	function CreateOptions(self): DataSceneOptions
	function CaptureBundle(self, snapshotId: string, options: DataSceneOptions): any
	function PollCapture(self, ticket: string): any
	function CancelCapture(self, ticket: string): any
	function GetCaptureBuffer(self, ticket: string, resource: string, offset: number, maximumBytes: number): buffer
	function ReleaseCapture(self, ticket: string): any
	function SetCaptureDriver(self, driver: ((snapshotId: string, ticket: string?) -> any)?): any
	-- A render_only lifecycle request reaches submitted after frame-command submission.
	-- GPU readback readiness is not part of this lifecycle surface.
	function RequestLifecycle(self, request: any): any
	function PollLifecycle(self, ticket: string): any
	function ReleaseLifecycle(self, ticket: string): any
	function GetResources(self): any
	function SetEventNarratives(self, bundle: any): any
	function GetEventNarratives(self): any
	function Raycast(self, request: any): any
	function OverlapAABB(self, request: any): any
	function OverlapOBB(self, request: any): any
	function GetColliderBev(self, request: any): any
	function GetFilledOccupancy(self, request: any): any
	function GetSignedDistanceField(self, request: any): any
	function GetAuthoredAffordances(self, request: any): any
end

-- What carries a tag, which is the half `Instance:AddTag` cannot answer.
--
-- The same three methods the instance has, plus the one nothing else can do:
-- finding an instance you are not already holding. A scene that wanted every
-- door used to keep its own list beside the tags, and that list goes stale the
-- first time one is destroyed.
--
-- Any instance can carry tags, a `Folder` as much as a part.
--
-- The signals fire at the next frame barrier for edits made on this machine.
-- A replica, an undo that restores a tag set and a destroyed instance fire
-- nothing; `CollectionService.cpp` says why.
declare extern type CollectionService with
	-- The same call `Instance:AddTag` makes, so which side a script spells it
	-- from cannot change what happens. `false` only when this world's
	-- thirty-two tags are all held by something.
	function AddTag(self, instance: Instance, tag: string): boolean

	-- The tag's *name* stays registered in this world afterwards, so
	-- `GetAllTags` still lists one nothing carries, until a full table
	-- reclaims it for a new name.
	function RemoveTag(self, instance: Instance, tag: string): boolean
	function HasTag(self, instance: Instance, tag: string): boolean

	-- Every instance in this world carrying the tag, and empty for a tag
	-- nothing has ever added - a script polling before another has run is the
	-- ordinary case, not a mistake.
	--
	-- **Sorted by the order the world was built in**, so a scene laying its
	-- tagged instances out arranges itself the same way on every run.
	function GetTagged(self, tag: string): { Instance }

	-- What one instance carries, sorted.
	function GetTags(self, instance: Instance): { string }

	-- Every tag this world has registered, sorted, carried or not.
	function GetAllTags(self): { string }

	-- Fires with the instance when it gains or loses this one tag.
	function GetInstanceAddedSignal(self, tag: string): InstanceSignal
	function GetInstanceRemovedSignal(self, tag: string): InstanceSignal

	-- Fire with the name when a tag is first registered, and when a full
	-- table reclaims it.
	TagAdded: TagSignal
	TagRemoved: TagSignal
end

-- How a brush of `MaskService` presses. `Hardness` is the share of the radius at
-- full strength, 0.5 unless given. `Normal` is the way the painted side faces;
-- without it each position takes the nearest side. `AllSides` paints every side
-- in reach. `Erase` takes paint away instead.
export type MaskBrushOptions = {
	Hardness: number?,
	Normal: Vector3?,
	AllSides: boolean?,
	Erase: boolean?,
}

-- Which points `MaskService:Scatter` generates. `Spacing` is the least distance
-- between two, 1 metre unless given. Slopes are degrees from level: 0 is a floor
-- and 90 a wall. `Min` and `Max` are the box to fill, in world space or in the
-- space of `Frame`; boxes side by side give together what one around them gives.
export type MaskScatterOptions = {
	Spacing: number?,
	Seed: number?,
	MinSlope: number?,
	MaxSlope: number?,
	MaxPoints: number?,
	Min: Vector3?,
	Max: Vector3?,
	Frame: CFrame?,
}

-- One generated point. `Key` names the place: the same place has the same key in
-- every call, whatever else is painted.
export type MaskPoint = {
	Position: Vector3,
	Normal: Vector3,
	Weight: number,
	Key: string,
	Instance: Instance,
}

-- Named areas painted on parts and on the terrain, and points generated on them.
--
-- Only a server paints. A client can ask and generate, and gets the same points.
-- An `instance` of nil paints every part in Workspace the brush reaches.
declare extern type MaskService with
	-- Each answers how many instances changed.
	function Paint(
		self, instance: Instance?, position: Vector3, radius: number, strength: number, mask: string,
		options: MaskBrushOptions?
	): number
	function Erase(
		self, instance: Instance?, position: Vector3, radius: number, strength: number, mask: string,
		options: MaskBrushOptions?
	): number
	-- One edit however many positions, up to 65536, and far cheaper than as many
	-- calls of `Paint`.
	function PaintStroke(
		self, instance: Instance?, positions: { Vector3 }, radius: number, strength: number, mask: string,
		options: MaskBrushOptions?
	): number

	-- Gives a whole part one weight, or only the side facing `normal`.
	function Fill(self, instance: Instance, mask: string, weight: number?, normal: Vector3?): boolean
	-- Takes one mask off a part, or every mask when none is named.
	function Clear(self, instance: Instance, mask: string?): boolean

	-- The weight at a place on a surface, 0 to 1. Give the surface's normal when
	-- it is known, which is faster and never asks another side.
	function Sample(self, instance: Instance, mask: string, position: Vector3, normal: Vector3?): number
	-- One 32-bit float for each position.
	function SamplePoints(
		self, instance: Instance, mask: string, positions: { Vector3 }, normal: Vector3?
	): buffer

	-- The masks painted on an instance, or every mask this world names, sorted.
	function GetMasks(self, instance: Instance?): { string }
	function GetPainted(self, mask: string): { Instance }
	-- Square metres, a half-painted one counting half.
	function GetArea(self, instance: Instance, mask: string): number

	-- Evenly spread points on everything painted with a mask, or on one
	-- instance. The same options give the same points on every machine.
	function Scatter(self, mask: string, options: MaskScatterOptions?, instance: Instance?): { MaskPoint }
	-- The same points as seven 32-bit floats each: position, normal and weight.
	function ScatterBuffer(
		self, mask: string, options: MaskScatterOptions?, instance: Instance?
	): { Count: number, Points: buffer }

	-- The colour Studio shows a mask in.
	function SetMaskColor(self, mask: string, color: Color3): boolean
	function GetMaskColor(self, mask: string): Color3

	-- Fires with each instance whose paint of this mask changed, and with nil for
	-- one that was destroyed or left Workspace.
	function GetMaskChangedSignal(self, mask: string): MaskChangedSignal
end

declare extern type MaskChangedSignal with
	function Connect(self, handler: (instance: Instance?) -> ()): RBXScriptConnection
	function Once(self, handler: (instance: Instance?) -> ()): RBXScriptConnection
end

-- `CollectionService.TagAdded` and `TagRemoved`, called with the tag's name.
declare extern type TagSignal with
	function Connect(self, handler: (tag: string) -> ()): RBXScriptConnection
	function Once(self, handler: (tag: string) -> ()): RBXScriptConnection
end

export type HttpRequestOptions = {
	-- `http://` or `https://`, whose certificate is always checked.
	Url: string,
	-- `GET` by default. Also `HEAD`, `POST`, `PUT`, `PATCH`, `DELETE`, `OPTIONS`.
	Method: string?,
	Headers: { [string]: string }?,
	-- `GET` and `HEAD` take none.
	Body: (string | buffer)?,
	-- Whether the response's body is a buffer and not a string.
	Binary: boolean?,
	-- Seconds. The host's limit, 60 by default, is the most it can be.
	Timeout: number?,
}

export type HttpResponse = {
	-- Whether the status is from 200 to 299.
	Success: boolean,
	StatusCode: number,
	StatusMessage: string,
	-- Names in lower case. Repeated ones are joined with a comma, and `set-cookie`
	-- with a line break.
	Headers: { [string]: string },
	-- A string, or a buffer when `Binary` was asked for.
	Body: any,
}

-- JSON, a GUID, a URL escape, and requests to other servers.
-- `docs/engine/SCRIPT_HTTP.md` has the requests.
--
-- **Requests are for server scripts only, and refused unless the person running it
-- allows it** with `--http-request HOST:PORT`.
--
-- The other four observe nothing, which is what lets them exist in a VM
-- whose runs have to replay. `GenerateGUID` is *deterministic* for that reason -
-- read its note before using one as a name anything outside this world has to
-- agree is unique.
-- Binary glTF 2.0 (`.glb`) to and from a scene table. The scene's shape:
--   Meshes = { { Name, Positions, Normals?, Uvs?, Joints?, Weights?, Indices?,
--               Targets? = { { Name, Positions } }, Material? } }
--   Skeleton? = { { Name, Parent, Rest: CFrame, World: CFrame } }
--   Materials? = { { Name, BaseColor?, Normal?, BaseColorFactor?: Color3,
--                    Roughness?, Metalness? } }
--   Scale? (metres per unit, default 1), Extras? (any JSON value)
-- Streams are flat number arrays; indices, parents and materials count from 0.
-- `script/GltfCodec.hpp` has every rule. Malformed input raises.
declare Gltf: {
	Encode: (scene: { [string]: any }) -> buffer,
	-- The scene in Encode's shape, positions divided by scale (default 1).
	Decode: (glb: buffer, scale: number?) -> { [string]: any },
	ReadDocument: (glb: buffer) -> { Document: { [string]: any }, Binary: buffer },
	-- One accessor's values, components in order.
	ReadAccessor: (glb: buffer, accessor: number) -> { number },
}

declare extern type HttpService with
	-- **The same rules `MessagingService` encodes by**, because it is the same
	-- table walk: an array is a table keyed exactly 1 to `#t` and writes as a
	-- JSON array, anything else is an object, a mixed table's numeric keys
	-- become their decimal text, and an empty table is `{}` rather than `[]`.
	--
	-- Keys are written in sorted order, so one table is one document on every
	-- run. Raises for a cycle, for nesting past sixteen deep, for a NaN or an
	-- infinity, and for anything with no JSON form - an `Instance`, a function
	-- or a datatype such as `Vector3` - naming its type and its place. A buffer
	-- is written as Roblox writes it and `JSONDecode` gives the buffer back.
	function JSONEncode(self, value: any): string
)LUAU"
		// Split for the reason the first of these gives: MSVC's 16380-byte cap.
		R"LUAU(
	-- Arrays come back **one-based**, which is what `#` and `ipairs` mean.
	-- `null` becomes `nil`. Raises on malformed text, on text after the value,
	-- and on a number a double cannot hold.
	function JSONDecode(self, text: string): any

	-- `{XXXXXXXX-XXXX-4XXX-YXXX-XXXXXXXXXXXX}`, upper case, braces by default.
	--
	-- **Deterministic**, and that is a decision rather than an oversight: a
	-- value drawn from a clock or from system entropy makes a run that does not
	-- replay, which is why `os` reads an anchored clock here. Two runs of one world
	-- hand out the same sequence, so this is an identifier for things inside a
	-- world and never a token, a secret, or a name a second machine has to
	-- agree is distinct.
	function GenerateGUID(self, wrapInCurlyBraces: boolean?): string

	-- RFC 3986: the unreserved set through unchanged, every other byte as
	-- `%XX`. A space is `%20` and never `+`.
	function UrlEncode(self, text: string): string

	-- Sends one request and waits for the response. Raises when the host does not
	-- allow it, the options are wrong, or no response came. A status such as 404 is
	-- a response, with `Success` false. A redirect is one too, and not followed.
	function RequestAsync(self, options: HttpRequestOptions): HttpResponse

	-- The body of a GET, or of a POST. Raises for a status outside 200 to 299.
	-- `contentType` is `application/json` when it is left out.
	function GetAsync(self, url: string): string
	function PostAsync(self, url: string, data: string | buffer, contentType: string?): string
end

)LUAU"
		// Split for the reason the first of these gives: MSVC's 16380-byte cap.
		R"LUAU(-- WebSockets to and from outside the engine. `docs/engine/SCRIPT_WEBSOCKETS.md`.
--
-- **Server scripts only, and refused unless the person running it allows it** with
-- `--websocket-connect HOST:PORT` and `--websocket-listen PORT`. `wss://` always
-- checks the certificate.
declare extern type WebSocketService with
	-- Starts a connection. Raises when the host does not allow it, or the URL is
	-- not one. How it went is `Opened` or `Error` and `Closed`.
	function Connect(self, url: string, options: {
		-- Seconds. The host's limit, 10 by default, is the most it can be.
		ConnectTimeout: number?,
		MaximumMessageBytes: number?,
	}?): WebSocket

	-- Listens on a port the host allows, or raises. Zero is any free one.
	function Listen(self, port: number, options: {
		MaximumClients: number?,
		MaximumMessageBytes: number?,
	}?): WebSocketServer
end

)LUAU"
		R"LUAU(-- Interpolating a property from wherever it is to wherever it should end up.
--
-- **A tween is not an instance and is not parented.** `TweenService:Create`
-- hands back the only handle there is, and dropping it does not stop a tween
-- that is playing - the service holds it until it finishes, exactly as Roblox
-- does.
--
-- **Only a value with a midpoint may be tweened**: the numbers, `Vector2`,
-- `Vector3`, `Color3`, `CFrame`, `UDim`, `UDim2` and `Rect`. A `Bool`, a string
-- or an enum is refused *by name* when the tween is created, rather than
-- running for its whole duration and moving nothing.
declare extern type Tween with
	-- Starts it, or resumes a paused one. A tween that has already finished
	-- starts again from wherever its target is now.
	--
	-- False when the target instance has been destroyed, which is the one
	-- ordinary way this fails.
	function Play(self): boolean

	-- Holds it where it is. False when it was not playing.
	function Pause(self): boolean

	-- Stops it and rewinds. **The properties are left where they are** - a
	-- cancel is a stop and not an undo - and `Completed` does not fire.
	function Cancel(self): boolean

	Completed: TweenCompletedSignal
end

declare extern type TweenService with
	-- The easing curve on its own, with no target and nothing to build.
	--
	-- Alpha is clamped: past the end a tween is finished, and an elastic curve
	-- extrapolated past one grows without bound.
	function GetValue(self, alpha: number, easingStyle: Enum_EasingStyle, easingDirection: Enum_EasingDirection): number

	-- A tween over one instance, from where it is now to the values named.
	--
	-- The start is captured when the tween is **played**, not here, so one built
	-- ahead of time interpolates from wherever the instance has got to.
	--
	-- Raises for a property this instance does not have, for one a script may
	-- not assign, and for one whose type has no midpoint - each named.
	function Create(self, instance: Instance, info: TweenInfo, goals: { [string]: any }): Tween
end

-- Destroying something later, without a script left waiting to do it.
--
-- **The lifetime is seconds in and ticks underneath**, exactly as `task.wait`
-- is: a deadline measured against a wall clock arrives after a different amount
-- of simulation on a busy machine, and a recording would stop replaying. Half a
-- second is thirty ticks at sixty hertz on every machine that runs it.
--
-- **A thousand items at once, and the thousand-and-first destroys the oldest
-- early.** A cleanup call that refused would leave a script's rubbish in the
-- world forever, which is the worse of the two ways to be wrong. There is no
-- `MaxItems`: a cap a script can raise is not a cap.
declare extern type Debris with
	-- Ten seconds by default, which is Roblox's. A lifetime of zero destroys on
	-- the next beat rather than inside this call.
	function AddItem(self, instance: Instance, lifetime: number?): ()
end

declare extern type RunService with
	Heartbeat: HeartbeatSignal
	-- Once per presented frame on a client, with the frame's seconds.
	RenderStepped: HeartbeatSignal
	function IsServer(self): boolean
	function IsClient(self): boolean
	function IsStudio(self): boolean
	-- Not Roblox's, and the more precise question: whether this world's rows
	-- belong to somebody else. A single-player process is a server whose
	-- client-side world is still a replica.
	function IsReplica(self): boolean
	-- Runs fn(delta) once per presented frame on a client, lowest priority first
	-- (Enum.RenderPriority: First 0, Input 100, Camera 200, Character 300, Last
	-- 2000), before RenderStepped fires. Rebinding a name replaces it.
	function BindToRenderStep(self, name: string, priority: number | Enum_RenderPriority, fn: (delta: number) -> ()): ()
	function UnbindFromRenderStep(self, name: string): ()
end

-- Copied accepted weather values in the named physical units. Tick and Epoch are exact decimal
-- uint64 text. Mutating this dictionary never changes the atmosphere.
declare extern type WeatherSample with
	Layer: string
	Mode: string
	Tick: string
	Epoch: string
	DefinitionRevision: number
	CondensateKilogramsPerCubicMetre: number
	VapourKilogramsPerKilogram: number
	TemperatureCelsius: number
	PressureHectopascals: number
	WindMetresPerSecond: Vector3
	IceFraction: number
	LiquidMillimetresPerHour: number
	SnowMillimetresPerHour: number
	HailMillimetresPerHour: number
	MeltingFraction: number
	HailDiameterMetres: number
	EvaporatedFraction: number
	SpawnSeed: number
	FogExtinctionPerMetre: number
	ChargeSeparation: number
	HailGrowth: number
	Debris: number
	DamagePotential: number
end

-- One tornado's own air at a position, at its layer's presented time. Influence is the share of the
-- air the layer gives up to it there.
declare extern type WeatherVortexSample with
	ElapsedSeconds: number
	CentreMetres: Vector3
	Energy: number
	WindMetresPerSecond: Vector3
	PressureDeficitHectopascals: number
	Condensation: number
	Debris: number
	DamagePotential: number
	Influence: number
end

)LUAU"
		R"LUAU(-- --- virtual devices -------------------------------------------------------

-- What one field of a virtual device may hold.
export type VirtualDeviceFieldValue = boolean | number | Vector2 | Vector3 | CFrame | VirtualDevicePose

-- A pose whose position and orientation are tracked apart. A CFrame alone
-- stands for a pose with both valid.
export type VirtualDevicePose = { CFrame: CFrame, PositionValid: boolean?, OrientationValid: boolean? }

-- One field of a schema. A scalar outside Min and Max is refused. A field with no
-- value in a sample refuses that sample.
export type VirtualDeviceFieldSchema = {
	Type: Enum_VirtualDeviceValueType,
	Default: VirtualDeviceFieldValue?,
	Optional: boolean?,
	Min: number?,
	Max: number?,
	Units: string?,
	Space: string?,
}

-- A field as `definition.Fields` lists it, in schema order.
export type VirtualDeviceFieldInfo = {
	read Name: string,
	read Type: Enum_VirtualDeviceValueType,
	read Default: any,
	read Optional: boolean,
	read Min: number?,
	read Max: number?,
	read Units: string?,
	read Space: string?,
}

-- How one field is corrected after preprocessing. From, Press, Release and
-- DebounceTicks turn a scalar into a boolean that does not flicker.
export type VirtualDeviceFieldProfile = {
	Scale: (number | Vector2 | Vector3)?,
	Offset: (number | Vector2 | Vector3)?,
	Deadzone: number?,
	Transform: CFrame?,
	From: string?,
	Press: number?,
	Release: number?,
	DebounceTicks: number?,
}

export type VirtualDeviceProfile = { Name: string, Fields: { [string]: VirtualDeviceFieldProfile }? }

-- Which sample of which capture session this is. A sequence that does not grow
-- within one session is counted as reordered and dropped.
export type VirtualDeviceSource = {
	SourceSequence: number?,
	SourceTimestamp: number?,
	SourceSession: string?,
	[string]: any,
}

export type VirtualDeviceCreateOptions = {
	StaleAfterTicks: number?,
	LocalPlayer: number?,
	ExternalSource: string?,
	ServerLocal: boolean?,
	Profile: VirtualDeviceProfile?,
}

-- What a signal says beside the values.
export type VirtualDeviceEventInfo = {
	read Tick: number,
	read Definition: string,
	read Device: string,
	read LocalPlayer: number,
	read SchemaRevision: number,
	read Sequence: number,
	read Session: number,
	read Cancelled: boolean,
	read Reason: string?,
	read Admission: number?,
	read SourceSession: string?,
	read SourceSequence: number?,
	read SourceTimestamp: number?,
}

export type VirtualDeviceStatusSnapshot = {
	read Status: Enum_VirtualDeviceStatus,
	read Reason: string,
	read StatusTick: number?,
	read LastDataTick: number?,
	read LastDataAgeTicks: number?,
	read StaleAfterTicks: number?,
	read Sequence: number?,
	read Session: number?,
	read SourceSession: string?,
	read SourceSequence: number?,
	read Profile: string?,
	read ExternalSource: string?,
	read ServerLocal: boolean?,
}

export type VirtualDeviceDiagnostics = {
	read Accepted: number,
	read Rejected: number,
	read Dropped: number,
	read Reordered: number,
	read Refused: number,
	read Cancellations: number,
	read Pending: number,
	read PendingBytes: number,
	read LastRefusal: string?,
	read LastMessage: string?,
	read Ranges: { [string]: { Min: number, Max: number } },
}

export type VirtualDeviceError = { read Reason: string, read Message: string, read Tick: number }

declare extern type VirtualDeviceConnectedSignal with
	function Connect(self, handler: (device: VirtualDevice, info: VirtualDeviceEventInfo) -> ()): RBXScriptConnection
	function Once(self, handler: (device: VirtualDevice, info: VirtualDeviceEventInfo) -> ()): RBXScriptConnection
end

declare extern type VirtualDeviceDisconnectedSignal with
	function Connect(self, handler: (device: VirtualDevice, reason: string, info: VirtualDeviceEventInfo) -> ()): RBXScriptConnection
	function Once(self, handler: (device: VirtualDevice, reason: string, info: VirtualDeviceEventInfo) -> ()): RBXScriptConnection
end

declare extern type VirtualDeviceDataSignal with
	function Connect(self, handler: (sample: { [string]: any }, info: VirtualDeviceEventInfo) -> ()): RBXScriptConnection
	function Once(self, handler: (sample: { [string]: any }, info: VirtualDeviceEventInfo) -> ()): RBXScriptConnection
end

declare extern type VirtualDeviceValueSignal with
	function Connect(self, handler: (field: string, value: any, previous: any, info: VirtualDeviceEventInfo) -> ()): RBXScriptConnection
	function Once(self, handler: (field: string, value: any, previous: any, info: VirtualDeviceEventInfo) -> ()): RBXScriptConnection
end

declare extern type VirtualDeviceStatusSignal with
	function Connect(self, handler: (status: Enum_VirtualDeviceStatus, reason: string, info: VirtualDeviceEventInfo) -> ()): RBXScriptConnection
	function Once(self, handler: (status: Enum_VirtualDeviceStatus, reason: string, info: VirtualDeviceEventInfo) -> ()): RBXScriptConnection
end

declare extern type VirtualDeviceErrorSignal with
	function Connect(self, handler: (problem: VirtualDeviceError) -> ()): RBXScriptConnection
	function Once(self, handler: (problem: VirtualDeviceError) -> ()): RBXScriptConnection
end

-- One virtual device. The handle `CreateDevice` returns may write. Every other
-- handle only reads, and a write through it raises `NotOwner`.
declare extern type VirtualDevice with
	Name: string
	DefinitionName: string
	LocalPlayer: number
	IsProducer: boolean
	-- Turns raw data into a record of the schema's fields, once for each sample.
	-- It may not wait. Nil means raw data already is that record.
	PreprocessData: ((raw: any, source: VirtualDeviceSource) -> { [string]: any }?)?
	-- One accepted sample, before the changed values are told.
	OnDataReceived: VirtualDeviceDataSignal
	-- One changed field, in schema order.
	OnValueChanged: VirtualDeviceValueSignal
	OnStatusChanged: VirtualDeviceStatusSignal
	OnError: VirtualDeviceErrorSignal
	-- Queues raw data for the next tick. False and a reason when a limit refuses it.
	function PushData(self, raw: any, source: VirtualDeviceSource?): (boolean, string?)
	function GetLatestSample(self): { [string]: any }?
	function GetValue(self, field: string): any
	function GetStatus(self): VirtualDeviceStatusSnapshot
	function GetDiagnostics(self): VirtualDeviceDiagnostics
	function SetProfile(self, profile: VirtualDeviceProfile?): ()
	-- Puts every field back to its default. The next sample connects it again.
	function Disconnect(self, reason: string?): ()
	function Destroy(self): ()
end

declare extern type VirtualDeviceDefinition with
	Name: string
	Multiplicity: Enum_VirtualDeviceDefinitions
	Revision: number
	Fields: { VirtualDeviceFieldInfo }
	-- A Singleton takes no name. A Multiple needs one.
	function CreateDevice(self, name: string?, options: VirtualDeviceCreateOptions?): VirtualDevice
	function Destroy(self): ()
end

-- Input devices a script makes: a hand tracker, a wheel, a gesture model.
declare extern type VirtualDeviceService with
	OnDeviceConnected: VirtualDeviceConnectedSignal
	OnDeviceDisconnected: VirtualDeviceDisconnectedSignal
	function DefineDevice(
		self,
		name: string,
		multiplicity: Enum_VirtualDeviceDefinitions,
		schema: { [string]: VirtualDeviceFieldSchema },
		options: { Revision: number? }?
	): VirtualDeviceDefinition
	function GetDefinitions(self): { VirtualDeviceDefinition }
	function GetDefinition(self, name: string): VirtualDeviceDefinition?
	function GetDevices(
		self,
		filter: { Definition: string?, LocalPlayer: number?, Status: Enum_VirtualDeviceStatus? }?
	): { VirtualDevice }
	function GetDevice(self, definition: string, name: string?, localPlayer: number?): VirtualDevice?
end

)LUAU"
		R"LUAU(-- What `AutomationService` looks for. Everything given has to match, and only an
-- element that can be seen is found.
export type GuiQuery = {
	Name: string?,
	Text: string?,
	TextContains: string?,
	-- A class name, such as "TextButton". A class that derives from it matches too.
	Class: string?,
	-- Whether a press on it does something.
	Interactive: boolean?,
}

export type AutomationStatus = {
	-- Whether a request is taken now.
	Available: boolean,
	-- Why not: "NoHost", "StoppedByUser" or "NotFocused".
	Reason: string?,
	-- This script's inputs that have not been fed.
	Waiting: number,
	-- The controls this script holds down.
	Held: number,
	-- Inputs fed and requests refused in this world, by every script.
	Fed: number,
	Refused: number,
}

export type HeldInput = {
	Keys: { string },
	MouseButtons: { string },
	MousePosition: Vector2,
	Thumbstick1: Vector2,
	Thumbstick2: Vector2,
}

export type CharacterReport = {
	Position: Vector3,
	LookVector: Vector3,
	Velocity: Vector3,
	MoveDirection: Vector3,
	State: string,
	Grounded: boolean,
	Health: number,
	MaxHealth: number,
	WalkSpeed: number,
	JumpSpeed: number,
}

declare extern type AutomationStoppedSignal with
	function Connect(self, handler: (reason: string) -> ()): RBXScriptConnection
	function Once(self, handler: (reason: string) -> ()): RBXScriptConnection
end

-- Plays the game as the player at this screen would. Client scripts only.
--
-- A request answers true, or false and why: "NoHost", "StoppedByUser", "NotFocused",
-- "QueueFull", "RateLimited", "OutsideViewport" or "NotVisible". Points are pixels from
-- the top left of the screen, as `UserInputService:GetMouseLocation` counts them.
declare extern type AutomationService with
	-- The player or the host stopped automation. Everything held was let go.
	OnStopped: AutomationStoppedSignal
	function MoveMouse(self, point: Vector2): (boolean, string?)
	function MoveMouseBy(self, delta: Vector2): (boolean, string?)
	-- A press and a release one tick later. Without a target, where the pointer is.
	function Click(self, target: (Vector2 | GuiObject)?, button: Enum_UserInputType?): (boolean, string?)
	function MouseDown(self, button: Enum_UserInputType?): (boolean, string?)
	function MouseUp(self, button: Enum_UserInputType?): (boolean, string?)
	function Scroll(self, notches: number): (boolean, string?)
	-- A key of the keyboard, or a gamepad button from `ButtonA` on.
	function KeyDown(self, key: Enum_KeyCode): (boolean, string?)
	function KeyUp(self, key: Enum_KeyCode): (boolean, string?)
	function TapKey(self, key: Enum_KeyCode): (boolean, string?)
	function HoldKey(self, key: Enum_KeyCode, seconds: number): (boolean, string?)
	-- Into the text box that has the keyboard.
	function TypeText(self, text: string): (boolean, string?)
	-- `Thumbstick1` or `Thumbstick2`. Held until it is set again.
	function SetThumbstick(self, stick: Enum_KeyCode, value: Vector2): (boolean, string?)
	function TouchTap(self, point: Vector2, finger: number?): (boolean, string?)
	function TouchDrag(self, from: Vector2, to: Vector2, seconds: number, finger: number?): (boolean, string?)
	-- Forgets what this script asked for and lets go of what it holds.
	function ReleaseAll(self): ()

	function GetViewportSize(self): Vector2
	-- The middle of what can be seen of an element, or nil.
	function GetGuiPoint(self, gui: GuiObject): Vector2?
	-- The element a press at a point goes to.
	function GetGuiAtPoint(self, point: Vector2): GuiObject?
	-- A name, or a table of what has to match. The front one is found first.
	function FindGui(self, query: string | GuiQuery, root: Instance?): GuiObject?
	function FindAllGui(self, query: string | GuiQuery, root: Instance?): { GuiObject }
	function GetInteractiveGui(self, root: Instance?): { GuiObject }
	-- The pixel, whether it is on the screen, and how far in front of the camera it is.
	function WorldToScreen(self, position: Vector3): (Vector2, boolean, number)
	-- What is behind a pixel, looking through the player's own character.
	function GetWorldAtPoint(self, point: Vector2, distance: number?): RaycastResult?
	-- The parts in view and how far each is, nearest first.
	function GetVisibleParts(
		self,
		options: { MaxDistance: number?, MaxParts: number?, Unobstructed: boolean? }?,
		root: Instance?
	): ({ BasePart }, { number })
	function GetCharacterState(self): CharacterReport?
	function GetHeldInput(self): HeldInput
	function GetStatus(self): AutomationStatus

	function WaitForGui(self, query: string | GuiQuery, seconds: number, root: Instance?): GuiObject?
	-- Until everything this script asked for was fed and the game had a tick to react.
	-- False when time ran out or automation was stopped. 60 seconds when not given.
	function WaitUntilIdle(self, seconds: number?): boolean
end

)LUAU"
		R"LUAU(-- --- the globals -----------------------------------------------------------

declare MessagingService: MessagingService
declare TeleportService: TeleportService
declare CrossWorldService: CrossWorldService
declare MemoryStoreService: MemoryStoreService
declare DataStoreService: DataStoreService
declare RunService: RunService
declare ComputeService: ComputeService
declare UpdateCadenceService: UpdateCadenceService
declare AffordanceService: AffordanceService
declare VirtualDeviceService: VirtualDeviceService
declare AutomationService: AutomationService
declare VegetationService: VegetationService
declare ScatterService: ScatterService
declare NodeGraphService: NodeGraphService
declare ProceduralService: ProceduralService
-- One collision group's properties, as `PhysicsService` hands them back. A
-- record and not a live object: read it again to see a later change.
export type CollisionGroup = {
	Name: string,
	-- Every group this one collides with, itself included when it does.
	CollidesWith: { string },
}

-- How two surfaces agree on one coefficient. The surface with the higher
-- priority decides, and between equal priorities the one whose name sorts first.
export type CombineMode = "GeometricMean" | "Average" | "Minimum" | "Maximum" | "Multiply"

-- What a part made of something feels like.
export type Surface = {
	Name: string?,
	-- Grip while sliding, from 0 to 100, and grip while at rest, which is the
	-- same unless set.
	Friction: number?,
	StaticFriction: number?,
	-- How much of an impact comes back, from 0 to 1.
	Restitution: number?,
	-- What slows a rolling ball, in metres, from 0 to 10.
	RollingResistance: number?,
	FrictionCombine: CombineMode?,
	FrictionPriority: number?,
	RestitutionCombine: CombineMode?,
	RestitutionPriority: number?,
	RollingResistanceCombine: CombineMode?,
	RollingResistancePriority: number?,
	-- The speed a conveyor gives what lies on it, in the part's own axes.
	SurfaceVelocity: Vector3?,
}

-- What happens between two names, in place of what their surfaces say.
export type ContactRule = {
	-- Whether the names are surfaces or collision groups. `Material` unless set.
	Match: ("Material" | "CollisionGroup")?,
	-- Left out, the rule is for `Second` against everything.
	First: string?,
	Second: string,
	Friction: number?,
	Restitution: number?,
	-- False lets the two pass through each other. True unless set.
	Enabled: boolean?,
	-- `Second` is a platform that `First` passes from below and lands on from
	-- above, seen along the platform's own up axis.
	OneWay: boolean?,
}

-- Which news a part makes about what it touches.
export type ContactEvents = {
	-- True unless set.
	Began: boolean?,
	Ended: boolean?,
	-- One report every step while the two touch. False unless set.
	Persisted: boolean?,
	-- The push, in newton seconds, that fires `ContactImpact`. Zero fires none.
	ImpulseThreshold: number?,
}

-- One contact. The normal points from `Part0` to `Part1`, and the velocity is
-- that of `Part1` as seen from `Part0` before the step. `ContactEnded` has no
-- `Position`, `Normal`, `RelativeVelocity` or impulses, and either part may be
-- gone.
export type Contact = {
	Part0: Instance,
	Part1: Instance,
	-- One of the two is a trigger, so nothing was pushed.
	Overlap: boolean,
	Material0: string,
	Material1: string,
	Position: Vector3?,
	Normal: Vector3?,
	RelativeVelocity: Vector3?,
	NormalImpulse: number?,
	TangentImpulse: number?,
}

declare extern type ContactSignal with
	function Connect(self, handler: (contact: Contact) -> ()): RBXScriptConnection
	function Once(self, handler: (contact: Contact) -> ()): RBXScriptConnection
end

-- A part struck past its `BreakImpulse`. `Direction` is the way the push went,
-- `Impulse` is in newton seconds, `Speed` is how fast the two met and `Energy` is
-- what that motion held, in joules. A part that is gone reads as nil.
export type PartStruck = {
	Part: Instance?,
	Other: Instance?,
	Tick: number,
	Position: Vector3,
	Direction: Vector3,
	Impulse: number,
	Speed: number,
	Energy: number,
}

-- A part that carried `Force` newtons for `Seconds`.
export type PartStressed = { Part: Instance?, Tick: number, Force: number, Seconds: number }

-- What a constraint was carrying when it broke.
export type ConstraintBroke = {
	Constraint: Instance?,
	Part0: Instance?,
	Part1: Instance?,
	Tick: number,
	Force: number,
	Torque: number,
}

export type DestructionLimits = {
	PiecesPerTick: number?,
	FallenPieces: number?,
	GroupPieces: number?,
	GroupLinks: number?,
}

declare extern type PartStruckSignal with
	function Connect(self, handler: (news: PartStruck) -> ()): RBXScriptConnection
	function Once(self, handler: (news: PartStruck) -> ()): RBXScriptConnection
end

declare extern type PartStressedSignal with
	function Connect(self, handler: (news: PartStressed) -> ()): RBXScriptConnection
	function Once(self, handler: (news: PartStressed) -> ()): RBXScriptConnection
end

declare extern type ConstraintBrokeSignal with
	function Connect(self, handler: (news: ConstraintBroke) -> ()): RBXScriptConnection
	function Once(self, handler: (news: ConstraintBroke) -> ()): RBXScriptConnection
end

-- This world's collision groups, at most 32, its surfaces and its contact rules.
-- The server sets them: a method that writes them raises on a client, for an
-- unknown group and for a full table.
declare extern type PhysicsService with
	-- How many groups are registered, at least one: `Default` always exists.
	read CollisionGroupCount: number

	-- The named group, or nil when nothing registered it.
	function GetCollisionGroup(self, name: string): CollisionGroup?

	-- Every group, `Default` first.
	function GetCollisionGroups(self): { CollisionGroup }

	-- Adds a group that collides with every other. Does nothing when it exists.
	function RegisterCollisionGroup(self, name: string): ()

	-- Removes a group and moves its parts to `Default`.
	function UnregisterCollisionGroup(self, name: string): ()

	-- Gives a group another name. Its parts stay in it.
	function RenameCollisionGroup(self, from: string, to: string): ()

	-- Sets whether two groups collide. The same name twice sets whether a group
	-- collides with itself.
	function CollisionGroupSetCollidable(self, first: string, second: string, collidable: boolean): ()

	-- Whether two groups collide.
	function CollisionGroupsAreCollidable(self, first: string, second: string): boolean

	-- Makes or replaces what a surface name feels like. A part gets it from
	-- `Material` or `SurfaceName`. What the record leaves out takes the default.
	function SetSurface(self, name: string, surface: Surface): ()

	-- Removes a surface. Parts that name it feel like a part nobody set.
	-- Returns whether there was one.
	function RemoveSurface(self, name: string): boolean

	-- A surface with every field filled in, or nil.
	function GetSurface(self, name: string): Surface?
	function GetSurfaces(self): { Surface }

	-- Makes or replaces the rule between two names. It wins over both surfaces.
	function SetContactRule(self, rule: ContactRule): ()

	-- Removes the rule with the same `Match`, `First` and `Second`. Returns
	-- whether there was one.
	function RemoveContactRule(self, rule: ContactRule): boolean
	function GetContactRules(self): { ContactRule }

	-- Keeps two parts apart whatever their groups say, such as a projectile and
	-- its owner, or lets them meet again. The pair is forgotten when either part
	-- is destroyed.
	function SetPartsCollidable(self, first: Instance, second: Instance, collidable: boolean): ()

	-- Whether every filter lets two parts meet.
	function PartsAreCollidable(self, first: Instance, second: Instance): boolean

	-- Which filter decides about two parts, in words.
	function GetPairFilter(self, first: Instance, second: Instance): string

	-- Which contact news a part makes. Either part of a pair can silence its
	-- beginnings and endings, `Touched` and `TouchEnded` with them, and either
	-- can ask for the rest.
	function SetContactEvents(self, part: Instance, events: ContactEvents): ()
	function GetContactEvents(self, part: Instance): ContactEvents

	-- Whether camera and aim queries go through a part.
	function SetQueryPassThrough(self, part: Instance, purposes: { Camera: boolean?, Aim: boolean? }): ()
	function GetQueryPassThrough(self, part: Instance): { Camera: boolean, Aim: boolean }

	-- Two parts began to touch, stopped, still touch, or met harder than a
	-- part's `ImpulseThreshold`. Fired at the barrier after the step.
	read ContactBegan: ContactSignal
	read ContactEnded: ContactSignal
	read ContactPersisted: ContactSignal
	read ContactImpact: ContactSignal

	-- A part with a `BreakImpulse` was struck past it, or one with a `BreakStress`
	-- carried it for its `BreakStressTime`. Fired once, after its `BreakGroup`,
	-- if it has one with `AutoBreak`, let it go.
	read PartStruck: PartStruckSignal
	read PartStressed: PartStressedSignal
	-- A constraint went past its `BreakForce` or `BreakTorque`.
	read ConstraintBroke: ConstraintBrokeSignal

	-- How many pieces this world's BreakGroups let go in one tick and hold fallen
	-- at once, and how large one may be. A field left out keeps what it was.
	function SetDestructionLimits(self, limits: DestructionLimits): ()
	function GetDestructionLimits(self): DestructionLimits
end

-- What `UserCFrameChanged` calls a handler with.
declare extern type UserCFrameSignal with
	function Connect(self, handler: (userCFrame: Enum_UserCFrame, value: CFrame) -> ()): RBXScriptConnection
	function Once(self, handler: (userCFrame: Enum_UserCFrame, value: CFrame) -> ()): RBXScriptConnection
end

-- A headset's presence and its tracked head and hands, emulated by Studio's
-- device emulator or read from a runtime. Poses are in tracking space with
-- the neutral head at the origin.
declare extern type VRService with
	-- Whether a headset is present and tracking.
	read VREnabled: boolean

	-- The tracked pose, or the identity when it is not tracked.
	function GetUserCFrame(self, userCFrame: Enum_UserCFrame): CFrame

	-- Whether this point is tracked now.
	function GetUserCFrameEnabled(self, userCFrame: Enum_UserCFrame): boolean

	-- Makes where the head is looking the new forward.
	function RecenterUserHeadCFrame(self): ()

	-- A tracked point moved: which one, and its new pose.
	read UserCFrameChanged: UserCFrameSignal
end

declare DataSceneService: DataSceneService
declare ContentService: ContentService
declare CollectionService: CollectionService
declare MaskService: MaskService
declare HttpService: HttpService
declare WebSocketService: WebSocketService
-- The world's `SoundService` instance, which `GetService` also answers.
declare SoundService: SoundService
declare PhysicsService: PhysicsService
declare VRService: VRService
declare TweenService: TweenService
declare Debris: Debris

-- The world this script runs on. `game` is the universe above it.
declare workspace: Workspace

)LUAU";

	// The rest of the service declarations, written straight after
	// `LUAU_SERVICES`. A constant of its own because MSVC refuses adjacent
	// literals whose joined length passes 65,535 bytes.
	constexpr const char *LUAU_WORLD =
		R"LUAU(-- The storage underneath the class tree.
--
-- **`workspace` is this world's scene and `World` is this world's storage**, and
-- the two are the same world seen from either end: `Instance.new("Part")` is an
-- entity in the archetype the `Part` class names, and `World:Query` is that
-- archetype asked about directly.
--
-- A component a script declares is a real component - the same dense id, the
-- same column, iterated by a C++ system that never heard of the script. What it
-- is not is *typed*: the field list is a run-time fact, so every value table
-- here is `{ [string]: any }` and a definition file cannot do better. See
-- `script/src/LuauEcs.cpp` for what this refuses and why.
declare extern type EngineWorld with
	-- Declares a component, or agrees with one already declared with exactly
	-- these fields. Returns whether this call created it.
	--
	-- The field types are the engine's own spellings - `number`, `boolean`,
	-- `string`, `float`, `int32`, `Vector3`, `CFrame`, `Color3`, `Instance` and
	-- the rest - or `Enum.<set>` for a value that must be a registered member.
	-- A `string` value holds at most 65536 bytes. Legal at any time, including
	-- after startup; a declaration that disagrees with one already held raises
	-- an error a `pcall` can read.
	function DefineComponent(self, component: string, fields: { [string]: string }): boolean

	function HasComponentType(self, component: string): boolean

	-- The field list a component was declared with, in a shape
	-- `DefineComponent` accepts back.
	function GetComponentSchema(self, component: string): { [string]: string }?
	-- Replaces a component's tags. `replicated` shares it with clients, which
	-- learn the definition from the server. A world save carries every script
	-- component an instance holds, tagged or not.
	function SetComponentTags(self, component: string, tags: { string }): boolean
	function SetComponentFieldTags(self, component: string, field: string, tags: { string }): boolean
	function ExposeComponentField(self, component: string, field: string, exposed: boolean): boolean
	function GetComponentMetadata(self, component: string): {
		Tags: { string },
		Fields: { [string]: { Type: string, Tags: { string }, Exposed: boolean } },
	}?

	-- An entity carrying nothing: no class, no place in the tree, nothing drawn.
	-- Still an `Instance`, because an instance *is* an entity.
	function CreateEntity(self, name: string?): Instance

	-- Every entity carrying all of the named components, in a deterministic
	-- order. Naming a component nothing declared is an error rather than an
	-- empty result.
	function Query(self, ...: string): { Instance }

	-- Every entity carrying all included components and none of the excluded
	-- components.
	function QueryFiltered(self, include: { string }, exclude: { string }): { Instance }

	function Count(self, ...: string): number

	-- Calls the last argument once per entity carrying every named component,
	-- as `body(entity, value...)`, each value what `GetComponent` answers.
	-- Engine components work too. Matches are gathered first, and an entity an
	-- earlier call destroyed or stripped is skipped, so a body may write.
	function ForEach(self, ...: any): ()

	-- `ForEach` as a read-only pass. Every write (`SetComponent`, a property
	-- assignment, `Instance.new`, a method not named like a read) raises inside
	-- the body, and the visit order is not promised.
	function ForEachParallel(self, ...: any): ()
end

declare World: EngineWorld

-- Engine component names by short name: EngineComponents.Visual is "scene.Visual".
declare EngineComponents: { [string]: string }

-- The instance this chunk was loaded from, set on the thread after the sandbox.
declare script: LuaSourceContainer

-- A Studio plugin's own `Plugin` instance. Nil in every script that is not
-- running as a plugin, which is the only place this name is defined.
declare plugin: Plugin

-- Studio's selection, offered to plugins by the editor's host surface. Each
-- call takes and answers an array of instances.
declare extern type SelectionService with
	function Get(self): { Instance }
	function Set(self, instances: { Instance }): ()
	function Add(self, instances: { Instance }): ()
	function Remove(self, instances: { Instance }): ()
	SelectionChanged: GuiSignal
end

-- The universe's rendering profiles, offered to plugins by the editor's host
-- surface. A profile is named by the string a world's
-- `RenderingProfile` setting holds.
declare extern type RenderPipelineService with
	-- Every profile a world can select. A subgraph, which is a profile with an
	-- `input` or `output` line, is not one.
	function GetProfiles(self): { string }
	-- Where each moved node sits on the canvas. A node never moved is absent.
	-- Nil for an unknown profile.
	function GetNodePositions(self, profile: string): { [string]: { X: number, Y: number } }?
	-- What wiring a `from` output into a `to` input drops, such as
	-- `("RGBA16F", "RGBA8")`, or nil when nothing is lost.
	function WhatIsLost(self, from: string, to: string): string?
	-- Every node in the order they run, with composites expanded. `Resource` is
	-- nil for an empty row. While a composite waits for an input, the profile's
	-- own nodes, composites with the kind `composite`. Nil for an unknown
	-- profile.
	function GetNodes(self, profile: string): { RenderPipelineNode }?
	-- What `AddNode` takes: every registered node kind, sorted by `Kind`, then
	-- every subgraph, with the category `Subsystem`.
	function GetNodeKinds(self): { RenderPipelineNodeKind }
	-- Every composite that names a subgraph, in every profile.
	function GetInstances(self, subgraph: string): { RenderPipelineInstance }
	-- The layers of a frame in the order they draw. Empty for one without layers,
	-- nil for an unknown profile.
	function GetLayers(self, profile: string): { RenderPipelineLayer }?
	-- Adds a copy of a subgraph that never changes, called `name@version`, and
	-- answers that name. Raises when that version is published with other content.
	function PublishSubgraph(self, subgraph: string): string

	-- The edits. Each is one undoable step in Studio's history, groups into a
	-- `ChangeHistoryService` recording like any other edit, and raises with
	-- the reason when refused. Every world selecting the profile renders it.

	-- Adds a node of a registered kind, or a composite when `kind` names a
	-- subgraph, at `(x, y)` with every port unwired.
	function AddNode(self, profile: string, name: string, kind: string, x: number?, y: number?): ()
	function MoveNode(self, profile: string, name: string, x: number, y: number): ()
	function SetNodeEnabled(self, profile: string, name: string, enabled: boolean): ()
	-- Gives a node a parameter of its kind, or the default again for nil. A node
	-- inside a composite is reached by the name `GetNodes` lists. `precision`
	-- sets the width of every output that can take it, `precision.<port>` of one:
	-- `SetNodeParameter(profile, "bloom", "precision", "float16")`.
	function SetNodeParameter(self, profile: string, name: string, parameter: string, value: (string | number | boolean)?): ()
	-- Wires an output into an input of the same resource kind, and answers
	-- the resource they now share. An unwired output gets a new resource
	-- named `<node>.<port>`. The node that writes moves in front of the one that
	-- reads when it ran after it.
	function ConnectPorts(self, profile: string, from: string, output: string, to: string, input: string): string
	-- Leaves one port's row empty.
	function DisconnectPort(self, profile: string, node: string, port: string): ()
	-- Adds an empty layer in front of the layer `before`, or last without one.
	function AddLayer(self, profile: string, name: string, before: string?): ()
	-- Moves a layer with everything in it. Raises when the frame cannot run in that
	-- order.
	function MoveLayer(self, profile: string, name: string, before: string?): ()
	-- Removes a layer that holds nothing.
	function RemoveLayer(self, profile: string, name: string): ()
	-- What a hidden layer would have drawn on goes to the next one unchanged.
	function SetLayerHidden(self, profile: string, name: string, hidden: boolean): ()
	-- Puts a composite of `subgraph` into a layer, wired to the picture there. `point`
	-- is `start`, `end`, `before` or `after`, `end` without one, and the last two take
	-- the name of a node of that layer as `GetNodes` lists it:
	-- `AddEffect(profile, "glow", "my.glow", "post", "before", "tonemap")`.
	function AddEffect(self, profile: string, name: string, subgraph: string, layer: string, point: string?, node: string?): ()
	function MoveEffect(self, profile: string, name: string, layer: string, point: string?, node: string?): ()
end

-- One port binding of a pipeline node.
export type RenderPipelineBinding = { Port: string, Resource: string? }

-- One node of a rendering profile, as `RenderPipelineService:GetNodes` reads it.
export type RenderPipelineNode = {
	Name: string,
	Kind: string,
	Scope: string,
	Enabled: boolean,
	X: number,
	Y: number,
	-- Whether the node has been placed at all; an unplaced node sits at 0, 0.
	Moved: boolean,
	Reads: { RenderPipelineBinding },
	Writes: { RenderPipelineBinding },
	Parameters: { [string]: string },
	-- The composite it came out of, as `outer/inner` when they nest.
	Composite: string?,
	-- The subgraph that holds it and its name in there.
	Subgraph: string?,
	SubgraphNode: string?,
}

-- One slot of a node kind.
export type RenderPipelinePort = {
	Name: string,
	Kind: string,
	Format: string,
	Required: boolean,
	Summary: string,
	-- The words a precision parameter may give this output. Empty for an input
	-- and for an output with a fixed format.
	Precisions: { string },
}

-- One node kind or subgraph and its slots.
export type RenderPipelineNodeKind = {
	Kind: string,
	Label: string,
	Summary: string,
	Category: string,
	-- Produces something from nothing, so it needs no input.
	Source: boolean,
	-- May appear more than once in one profile.
	Repeatable: boolean,
	Inputs: { RenderPipelinePort },
	Outputs: { RenderPipelinePort },
	-- A subgraph's own: the version it states, a hash of its content, and what a
	-- composite of it may set.
	Version: number?,
	Revision: string?,
	Parameters: { RenderPipelineParameter }?,
}

-- A setting a subgraph hands to its composites, and what it drives.
export type RenderPipelineParameter = {
	Name: string,
	Default: string,
	Targets: { { Node: string, Setting: string } },
}

-- One composite of a subgraph. `Path` is `outer/inner` for one inside another
-- subgraph, and `Version` the one it was wired for.
export type RenderPipelineInstance = {
	Profile: string,
	Path: string,
	Version: number?,
}

-- One layer of a frame. `Takes` is the image it draws on and `Makes` the one it
-- hands on.
export type RenderPipelineLayer = {
	Name: string,
	Hidden: boolean,
	-- Whether the canvas shows its nodes collapsed.
	Closed: boolean,
	Takes: string?,
	Makes: string?,
	Nodes: { string },
	Effects: { { Node: string, Point: string, Anchor: string? } },
}

-- `DockWidgetPluginGuiInfo.new(...)`, a plain table here rather than a userdata.
type DockWidgetPluginGuiInfo = {
	InitialDockState: string?,
	InitialEnabled: boolean?,
	InitialEnabledShouldOverrideRestore: boolean?,
	FloatingXSize: number?,
	FloatingYSize: number?,
	MinWidth: number?,
	MinHeight: number?,
}
declare DockWidgetPluginGuiInfo: {
	new: (initialDockState: Enum_InitialDockState | string?, initialEnabled: boolean?,
		initialEnabledShouldOverrideRestore: boolean?, floatingXSize: number?, floatingYSize: number?,
		minWidth: number?, minHeight: number?) -> DockWidgetPluginGuiInfo,
}

-- `require(moduleScript)`, and declaring it here is what makes it checkable.
--
-- **Upstream's `require` is resolved by the *frontend* rather than typed by the
-- checker**: seeing a call to the global, it hands the argument to a module
-- resolver expecting a path, and reports `Unknown require: unsupported path` for
-- anything else. Every argument in this engine is an instance, so every module
-- a script loaded was an error - which made `require` unusable under
-- `scriptcheck` even where it worked perfectly at run time.
--
-- Declaring it overrides the global and the resolver leaves it alone. The return
-- is `any` because it genuinely is: a module returns one value of whatever type
-- it likes, and there is no static link from an instance to the file behind it.
-- That is the cost of `require` taking an instance, and it is the same cost
-- Roblox pays.
--
-- A string is a path relative to the calling script (`./a`, `../shared/b`,
-- `@self/x`), in game scripts and plugins alike. `scriptcheck` and luau-lsp (`definitions-string-require.patch`)
-- put the frontend's resolver back on this binding, so a string require is
-- typed as the module it names.
declare require: (module: Instance | string) -> any

-- One line of a `Traceback`. `Kind` is "Frame" for a function that was running,
-- "Label" for a `debug.addlabel` mark in the frame above it, "Start" and "Stop"
-- around what `insert` put in, and "Gap" for lines left out of a deep one.
-- `Line` is 0 where it is not known, and `Depth` counts the blocks around it.
export type TracebackStep = {
	read Kind: "Frame" | "Label" | "Start" | "Stop" | "Gap",
	read Source: string,
	read Line: number,
	read Name: string,
	read Thread: string,
	read Depth: number,
}

-- What `debug.traceback` returns: a message and the steps under it, innermost
-- first. `tostring`, `..`, `print`, `#` and every string method read it as the
-- text Roblox's returns; `type`, `==` and `table.concat` need `tostring` first.
-- `Steps` is a copy, and `for index, step in trace do` walks one too.
declare extern type Traceback with
	read Message: string?
	read Steps: { TracebackStep }
	-- Copies `other` in below the calling function's own frame, or at the end when
	-- this holds no such frame. `at` names a label or a step number to put it below
	-- instead. `start` and `stop` copy only what lies between those two labels of
	-- `other`. Returns the same traceback.
	function insert(self, other: Traceback, at: (string | number)?, start: string?, stop: string?): Traceback
	function byte(self, i: number?, j: number?): ...number
	function find(self, pattern: string, init: number?, plain: boolean?): (number?, number?, ...string)
	function format(self, ...: any): string
	function gmatch(self, pattern: string): () -> ...string
	function gsub(self, pattern: string, replace: any, most: number?): (string, number)
	function len(self): number
	function lower(self): string
	function match(self, pattern: string, init: number?): ...string
	function rep(self, count: number): string
	function reverse(self): string
	function split(self, separator: string?): { string }
	function sub(self, i: number, j: number?): string
	function upper(self): string
	function __concat(self, other: string | number | Traceback): string
	function __len(self): number
	function __iter(self): ((any, number?) -> (number?, TracebackStep), { TracebackStep }, number)
end

-- Joins tracebacks: `traceback.insert(target, other)` is `target:insert(other)`.
declare traceback: {
	insert: (
		target: Traceback,
		other: Traceback,
		at: (string | number)?,
		start: string?,
		stop: string?
	) -> Traceback,
}

-- Roblox's `debug`, whose `traceback` returns a `Traceback`. `addlabel` marks the
-- current line of the calling function in every later traceback of its thread,
-- until that call returns; the same name moves the mark. `traceback` takes
-- `(message: string?, level: number?)`, with a thread before them or not. Its
-- type names neither form, or the checker refuses `xpcall(f, debug.traceback)`.
--
-- `info` takes any of the options "slnaf" and answers in their order. Nothing
-- here reaches a local, an upvalue or an environment. A profile label opens a
-- span in the frame graph, and the end of the callback closes any left open.
declare debug: {
	info: ((thread: thread, level: number, options: string) -> ...any)
		& ((level: number, options: string) -> ...any)
		& ((func: (...any) -> ...any, options: string) -> ...any),
	traceback: (...any) -> Traceback,
	addlabel: (name: string) -> (),
	profilebegin: (label: string) -> (),
	profileend: () -> (),
}

declare warn: (...any) -> ()
declare wait: (seconds: number?) -> number
declare spawn: (callback: (...any) -> (), ...any) -> thread
declare delay: (seconds: number, callback: (...any) -> ()) -> thread
declare time: () -> number
declare elapsedTime: () -> number
declare tick: () -> number

declare task: {
	wait: (seconds: number?) -> number,
	spawn: (callback: (...any) -> (), ...any) -> thread,
	defer: (callback: (...any) -> (), ...any) -> thread,
	delay: (seconds: number, callback: (...any) -> ()) -> thread,
	cancel: (task: thread) -> (),
}

)LUAU";

	// The Luau declaration file.
	std::string LuauDeclarations() {
		std::ostringstream out;
		out << "--!strict\n";
		out << "-- Generated by mono.tools/bindings. Do not edit by hand.\n";
		out << "--\n";
		out << "-- What a Luau script can name, typed. The class tree and the enums come out\n";
		out << "-- of the class table; the globals come out of what the VM installs. Both\n";
		out << "-- halves are written by one program alongside the TypeScript declarations, so\n";
		out << "-- the two surfaces cannot drift into two APIs by accident - where they do\n";
		out << "-- differ, they differ because the two VMs do, and the difference is written\n";
		out << "-- down rather than smoothed over.\n";
		out << "--\n";
		out << "-- This is a definition file rather than a module: point a language server at\n";
		out << "-- it, do not `require` it. For luau-lsp that is\n";
		out << "-- `luau-lsp.types.definitionFiles`, which `.vscode/settings.json` sets --\n";
		out << "-- and that file is gitignored because editor configuration is personal, so\n";
		out << "-- the path is written here too. `.luaurc` beside it is checked in and is\n";
		out << "-- what makes a new script strict by default.\n\n";

		out << LUAU_PRELUDE;

		// **The enums, declared before the classes that name them.** A property
		// typed `Enum.Material` with no declaration of `Material` would be half
		// a contract, and `--!strict` would reject the file outright.
		//
		// A member is a *class* rather than a string literal, so
		// `part.Material = "Plastic"` is a type error at authoring time even
		// though the binding accepts it at run time. That gap is deliberate: the
		// run-time acceptance exists for scripts being migrated, and the type
		// error exists so new code does not acquire the habit.
		//
		// One class per enum rather than one shared `EnumItem`, which is the
		// brand the TypeScript half gets from `__enum`: two classes deriving
		// from a common base are not assignable to one another, so the
		// wrong-enum mistake the run time refuses does not typecheck either.
		out << "-- --- the enums ------------------------------------------------------------\n\n";
		out << "declare extern type EnumItem with\n";
		out << "\tName: string\n";
		out << "\tEnumType: string\n";
		out << "end\n\n";
		for (const engine::core::Name enumName : SortedEnums()) {
			out << "declare extern type Enum_" << enumName.Text() << " extends EnumItem with\n";
			out << "end\n\n";
		}

		out << "declare Enum: {\n";
		for (const engine::core::Name enumName : SortedEnums()) {
			out << "\t" << enumName.Text() << ": {\n";
			for (const engine::core::Name member : engine::ecs::EnumTable::MembersOf(enumName)) {
				out << "\t\t" << member.Text() << ": Enum_" << enumName.Text() << ",\n";
			}
			out << "\t},\n";
		}
		out << "}\n\n";

		out << LUAU_DATATYPES << "\n" << LUAU_MATH_DECLARATION;

		out << "-- --- the class tree -------------------------------------------------------\n\n";
		for (const ClassId id : AllClasses()) {
			const ClassInfo &info = Classes::Describe(id);
			const std::string name(info.Name.Text());

			// **Which inherited members are the ones about this class**, for the
			// two where that is genuinely hard to guess.
			//
			// **A note and not a redeclaration.** Every instance method lives on
			// one shared table, so they are declared on `Instance` and inherited
			// - see the block above. Spelling `GetPlayers` again here would be a
			// second declaration of one member, and Luau would be right to
			// complain; what an author is missing is not the type, it is knowing
			// that the member exists and which instance to call it on. That is a
			// sentence, so this emits a sentence.
			if (name == "Players") {
				out << "-- The service every game asks who is in it. `LocalPlayer` and the\n"
					   "-- rest are below; `GetPlayers`, `GetPlayerByUserId`,\n"
					   "-- `GetPlayerFromCharacter`, `PlayerAdded` and `PlayerRemoving` are\n"
					   "-- inherited from `Instance` and are about this one - nothing fires a\n"
					   "-- player signal at any other subject.\n";
			}
			if (name == "Player") {
				out << "-- One occupant. `LoadCharacter`, `CharacterAdded` and\n"
					   "-- `CharacterRemoving` are inherited from `Instance` and are about\n"
					   "-- this one: the first destroys the possessed body and spawns a new one\n"
					   "-- at `SpawnLocation`, and the other two fire when the active character\n"
					   "-- arrives and goes. The roster methods below keep several characters.\n"
					   "-- `PlayerGui`, `PlayerScripts`, `Backpack` and `StarterGear` are the\n"
					   "-- four containers a join makes, and every one of them is private to\n"
					   "-- this player on the wire.\n";
			}
			if (name == "NodeCanvas") {
				out << "-- Connect validates the typed graph immediately. The callback that reacts to\n"
					   "-- a graph edit belongs on Changed, so no VM closure is retained by the graph.\n"
					   "-- RefreshGroups applies group fitting and each node's InputPortLayout.\n";
			}

			if (!info.Retired.empty()) out << "-- Deprecated. " << info.Retired << "\n";
			out << "declare extern type " << name;
			if (info.Parent.IsValid()) {
				out << " extends " << Classes::Describe(info.Parent).Name.Text();
			}
			out << " with\n";

			// **No hand-written `Name` line, and removing it was a fix rather
			// than a tidy-up.** `Name` was special-cased here because it *was* a
			// special case: until v0.5 it was not a declared property at all, so
			// the generator had to know about it. The moment
			// `Classes::Property<&InstanceName::Value>` landed it started coming
			// out of the loop below as well, and every class in this file
			// carried the field twice.
			for (const PropertyDescriptor &property : OwnProperties(info)) {
				// **A property a script may not touch is not declared to
				// scripts.** `PropertyDescriptor::Scriptable` is enforced in
				// both bindings by answering "no such member"; a declaration
				// here would tell an author about a member that then does not
				// exist, which is worse than not mentioning it - a typecheck
				// that passes and a run that fails is the pairing this file
				// exists to prevent.
				if (!property.Scriptable) {
					continue;
				}

				// A Name always reads as text, while nil on write clears it to an
				// invalid Name. Keep those two directions distinct so scripts can
				// express an empty authored slot without weakening every read.
				if (property.Writable && property.Type == PropertyType::Name) {
					out << "\tread " << property.Name.Text() << ": string\n";
					out << "\twrite " << property.Name.Text() << ": string?\n";
					continue;
				}

				out << "\t";

				// **`read` is Luau's `readonly`, and without it the two
				// languages disagreed about the same descriptor.** The
				// TypeScript half below has emitted `readonly` since it was
				// written; this half emitted nothing, so a Luau script
				// assigning `MeshPart.TrianglesCount` typechecked clean and was
				// then refused at run time by `Store::SetProperty` - a
				// diagnostic arriving one layer later than the one that exists
				// to prevent it.
				if (!property.Writable) {
					out << "read ";
				}

				out << property.Name.Text() << ": " << LuauType(property);
				if (property.Nullable && property.Type == PropertyType::Reference) out << "?";
				out << "\n";
			}

			// `Source` is the program text, answered by the bindings rather
			// than a property descriptor, and PluginSecurity: a game script
			// that touches it is refused at run time, as in Roblox.
			if (name == "LuaSourceContainer") {
				out << "\tSource: string\n";
			}

			// **Studio's plugin object model**, answered by the plugin host
			// surface as `@Class` members (`script/Host.hpp`). Declared on the
			// classes they belong to; outside a plugin none of these instances
			// exists, so the declarations name nothing a game can reach.
			if (name == "Plugin") {
				out << "\tread GridSize: number\n";
				out << "\tread CollisionEnabled: boolean\n";
				out << "\tread IsDebuggable: boolean\n";
				out << "\tDeactivation: GuiSignal\n";
				out << "\tUnloading: GuiSignal\n";
				// `tab` joins another plugin's toolbar tab: "<plugin id>/<toolbar id>".
				out << "\tfunction CreateToolbar(self, name: string, tab: string?): PluginToolbar\n";
				out << "\tfunction CreatePluginAction(self, actionId: string, text: string, statusTip: "
					   "string, "
					   "iconName: string?, allowBinding: boolean?): PluginAction\n";
				out << "\tfunction CreateDockWidgetPluginGui(self, pluginGuiId: string, info: "
					   "DockWidgetPluginGuiInfo): DockWidgetPluginGui\n";
				out << "\tfunction CreateDockWidgetPluginGuiAsync(self, pluginGuiId: string, info: "
					   "DockWidgetPluginGuiInfo): DockWidgetPluginGui\n";
				out << "\tfunction GetMouse(self): PluginMouse\n";
				out << "\tfunction GetSetting(self, key: string): any\n";
				out << "\tfunction SetSetting(self, key: string, value: any): ()\n";
				out << "\tfunction Activate(self, exclusiveMouse: boolean): ()\n";
				out << "\tfunction Deactivate(self): ()\n";
				out << "\tfunction IsActivated(self): boolean\n";
				out << "\tfunction IsActivatedWithExclusiveMouse(self): boolean\n";
				out << "\tfunction GetSelectedRibbonTool(self): string\n";
				out << "\tfunction SelectRibbonTool(self, tool: Enum_RibbonTool | string): ()\n";
				out << "\tfunction OpenScript(self, script: Instance, lineNumber: number?): ()\n";
				out << "\tfunction CreatePluginMenu(self, id: string, title: string?, icon: string?): "
					   "PluginMenu\n";
				// The file calls wait for a native dialog and answer nil when
				// it is cancelled.
				out << "\tfunction SaveFile(self, name: string, data: string | buffer, filters: { { Name: "
					   "string?, Pattern: string } }?): string?\n";
				out << "\tfunction OpenFile(self, filters: { { Name: string?, Pattern: string } }?, asText: "
					   "boolean?): { Name: string, Data: buffer | string }?\n";
				out << "\tfunction SaveFolder(self, name: string, files: { [string]: string | buffer }): "
					   "string?\n";
				// Reads a data file the plugin shipped in its own folder.
				out << "\tfunction ReadFile(self, path: string): buffer?\n";
				out << "\tfunction SetClipboard(self, text: string): ()\n";
				out << "\tfunction GetClipboard(self): string\n";
			}
			if (name == "PluginMenu") {
				out << "\tTitle: string\n";
				out << "\tIcon: string\n";
				out << "\tfunction AddAction(self, action: PluginAction): ()\n";
				out << "\tfunction AddNewAction(self, actionId: string, text: string, icon: string?): "
					   "PluginAction\n";
				out << "\tfunction AddMenu(self, menu: PluginMenu): ()\n";
				out << "\tfunction AddSeparator(self): ()\n";
				out << "\tfunction Clear(self): boolean\n";
				out << "\tfunction ShowAsync(self): PluginAction?\n";
			}
			if (name == "PluginToolbar") {
				out << "\tfunction CreateButton(self, buttonId: string, tooltip: string, iconName: string, "
					   "text: string?): PluginToolbarButton\n";
			}
			if (name == "PluginToolbarButton") {
				out << "\tEnabled: boolean\n";
				out << "\tIcon: string\n";
				out << "\tClickableWhenViewportHidden: boolean\n";
				out << "\tClick: GuiSignal\n";
				out << "\tfunction SetActive(self, active: boolean): ()\n";
			}
			if (name == "PluginAction") {
				out << "\tread ActionId: string\n";
				out << "\tread Text: string\n";
				out << "\tread StatusTip: string\n";
				out << "\tread AllowBinding: boolean\n";
				out << "\tTriggered: GuiSignal\n";
			}
			if (name == "PluginMouse") {
				out << "\tread X: number\n";
				out << "\tread Y: number\n";
				out << "\tread ViewSizeX: number\n";
				out << "\tread ViewSizeY: number\n";
				out << "\tread Hit: CFrame\n";
				out << "\tread Origin: CFrame\n";
				out << "\tread Target: Instance?\n";
				out << "\tButton1Down: GuiSignal\n";
				out << "\tButton1Up: GuiSignal\n";
				out << "\tMove: GuiSignal\n";
			}
			if (name == "DockWidgetPluginGui") {
				out << "\tTitle: string\n";
				// A section name lists the widget in Studio's Windows menu.
				out << "\tWindowsMenuSection: string\n";
				out << "\tfunction BindToClose(self, callback: (() -> ())?): ()\n";
			}

			// **The host members, which project onto no component and never
			// will.** `.Changed` and the methods below it are the binding's
			// rather than the class table's - declaring components for them so
			// this loop could find them is the change `script/AGENTS.md` says to
			// refuse. They are written here, against the one class that has
			// them, so they are declared once and inherited by the rest.
			if (name == "Instance") {
				out << "\tChanged: ChangedSignal\n";
				out << "\tfunction IsA(self, className: string): boolean\n";

				// **The tags, which sit beside `IsA` in `OpenInstances`' method
				// table and were missing here.** v0.9 added them to the run time
				// and not to this generator, so every script calling `AddTag`
				// typechecked as an error against a method the engine answers -
				// `examples/MeshGrid.luau` among them. A host member is only
				// declared where it is written down, and there is no test that
				// would notice one of these tables growing without the other.
				out << "\tfunction AddTag(self, tag: string): boolean\n";
				out << "\tfunction RemoveTag(self, tag: string): boolean\n";
				out << "\tfunction HasTag(self, tag: string): boolean\n";

				// **`GetTags`, which Roblox puts on `Instance` and this engine
				// only had on `CollectionService`.** The other three had been on
				// both surfaces since v0.9, so the instance side was three
				// quarters of a pair - the shape a script copied from a Roblox
				// place trips over. Sorted, matching the service's.
				out << "\tfunction GetTags(self): { string }\n";

				out << "\tfunction Destroy(self): ()\n";
				out << "\tfunction Clone(self): Instance\n";
				out << "\tfunction GetChildren(self): { Instance }\n";
				out << "\tfunction GetDescendants(self): { Instance }\n";

				// **The lookups, and six of the seven had never been declared at
				// all.** Every one of them has been bound in both languages
				// since the neutral layer took the instance table, and an author
				// writing `model:FindFirstChildOfClass("Humanoid")` got a
				// typecheck error against a method the engine answers - the exact
				// failure the tag calls had before v0.9 and the reason this block
				// is written where the run-time table is.
				//
				// **`FindFirstChild`'s second argument was the seventh**, and
				// leaving it out was worse than an absent member: the call
				// typechecked, ran, and silently answered the non-recursive
				// question.
				out << "\tfunction FindFirstChild(self, name: string, recursive: boolean?): Instance?\n";

				// **`WaitForChild`'s timeout is not optional, and that is the one
				// place this surface is deliberately stricter than Roblox's.**
				// Roblox's `WaitForChild(name)` waits for ever; this engine refuses
				// that form at run time because a script that never finishes its
				// tick is work crossing a tick boundary, and `ScriptMethods.cpp`
				// carries the whole argument. Declaring the argument `number?` would
				// typecheck the exact call the run time then raises on - which is
				// the failure the lookups above were fixed for, the other way round.
				out << "\tfunction WaitForChild(self, name: string, timeout: number): Instance?\n";
				out << "\tfunction FindFirstChildOfClass(self, className: string): Instance?\n";
				out << "\tfunction FindFirstChildWhichIsA(self, className: string, recursive: boolean?): "
					   "Instance?\n";
				out << "\tfunction FindFirstChildWhichHasComponent(self, component: string, recursive: "
					   "boolean?): Instance?\n";
				out << "\tfunction FindFirstChildWhichHasComponents(self, components: { string }, recursive: "
					   "boolean?): Instance?\n";
				out << "\tfunction FindFirstAncestor(self, name: string): Instance?\n";
				out << "\tfunction FindFirstAncestorOfClass(self, className: string): Instance?\n";
				out << "\tfunction FindFirstAncestorWhichIsA(self, className: string): Instance?\n";
				out << "\tfunction GetFullName(self): string\n";

				out << "\tfunction IsDescendantOf(self, ancestor: Instance): boolean\n";
				out << "\tfunction IsAncestorOf(self, descendant: Instance): boolean\n";
				out << "\tfunction ClearAllChildren(self): ()\n";
				out << "\tfunction Emit(self, count: number): ()\n";
				out << "\tfunction Stamp(self, place: CFrame, part: Instance?): boolean\n";

				// **The pivot pair, declared on `Instance` rather than on
				// `PVInstance`.** Roblox puts them on the latter and the binding
				// puts every method here for one reason: the method table is one
				// table, shared by every instance userdata, so a declaration on a
				// subclass would type-check something the run time does not
				// enforce. `scene::PivotOf` answers the identity for anything
				// with no placement, which is what makes that honest rather than
				// merely convenient.
				out << "\tfunction GetPivot(self): CFrame\n";
				out << "\tfunction PivotTo(self, target: CFrame): ()\n";

				// **The batch pair, declared here for the same reason.**
				// Roblox puts `BulkMoveTo` on `WorldRoot`; the method table is
				// one table and the subject carries nothing - every part is
				// named in the argument - so declaring it narrower would type
				// against a rule the run time does not have. `BulkPivotTo` has
				// no Roblox counterpart at all and is the engine's own, because
				// its single-instance pair is `CFrame =` *and* `PivotTo`.
				//
				// **`{ Instance }` and not `{ Part }`**, which is what the run
				// time takes: a list is whatever a script put in it and
				// anything with no placement is skipped rather than refused.
				// Luau's arrays are invariant, so a caller holding a `{ Part }`
				// annotates it `{ Instance }` - the demos in `examples/` do.
				out << "\tfunction BulkMoveTo(self, parts: { Instance }, placements: { CFrame }): ()\n";
				out << "\tfunction BulkPivotTo(self, parts: { Instance }, targets: { CFrame }): ()\n";
				out << "\tfunction GetPropertyChangedSignal(self, property: string): "
					   "PropertyChangedSignal\n";

				// **Attributes, and the value type is a union rather than
				// `any`.** An attribute holds one of a closed set -
				// `ecs::AttributeTypeAllowed` refuses everything else - so a
				// union is what the run time actually accepts, and `any` would
				// typecheck `part:SetAttribute("k", part)` which the binding
				// refuses at run time.
				//
				// `nil` is in the union on the way *in* because that is how an
				// attribute is removed, and on the way *out* because that is what
				// an unset one reads as.
				//
				// **The alias is at file scope, not here.** A `declare extern
				// type ... with` block takes members and not type aliases -
				// putting one inside is a syntax error four lines later that
				// reads as an unclosed function, which is exactly how it was
				// found. `EngineAttribute` is declared beside the datatypes.
				// **Ownership, declared on `Instance` like everything above it,
				// and the argument is an `Instance` rather than a `Player`.**
				// There is no `Player` type in this file - a class is a run-time
				// registration and the declared vocabulary stops at `Instance` -
				// so pinning the argument tighter than the file can spell would
				// mean inventing a type the run time does not check. What it is
				// checked against is `scene::PlayerClass`, at the call.
				//
				// Optional on the way in because that is how a body is given back
				// to the server, and optional on the way out because that is what
				// a server-owned body reads as.
				// **The `Players` pair, declared on `Instance` like every signal
				// above it.** Nothing fires one at a subject that is not the
				// service, so a connection on anything else is inert by
				// construction - the same answer a class gate would give, at
				// none of the cost. `GetPlayers` is the same shape: the
				// `Player` children of the receiver, which is the answer on
				// `Players` and an empty table anywhere else.
				out << "\tChildAdded: InstanceSignal\n";
				out << "\tChildRemoved: InstanceSignal\n";
				out << "\tDescendantAdded: InstanceSignal\n";
				out << "\tDescendantRemoving: InstanceSignal\n";
				out << "\tAncestryChanged: AncestrySignal\n";
				out << "\tPlayerAdded: InstanceSignal\n";
				out << "\tPlayerRemoving: InstanceSignal\n";

				// **A player's own pair, on `Instance` like every signal above
				// it and for the same reason.** Nothing fires one at a subject
				// that is not a `Player`, so a connection anywhere else is inert
				// by construction - which is the answer a class gate would give
				// at none of the cost.
				out << "\tCharacterAdded: InstanceSignal\n";
				out << "\tCharacterRemoving: InstanceSignal\n";
				out << "\tfunction GetPlayers(self): { Instance }\n";
				out << "\tfunction GetPlayerByUserId(self, userId: number): Instance?\n";

				// **The two the neutral method layer added first**, and they are
				// here for the same reason every method above is: the method
				// table is one table shared by every instance userdata, so a
				// declaration on `Players` alone would type-check something the
				// run time does not enforce. Which instance each is *for* is the
				// note above the generated `Players` and `Player` blocks.
				// **`Equals`, which Roblox does not have and this engine needs.**
				// JavaScript has no operator overloading and every instance
				// handle is a fresh object, so `===` on two handles to one part
				// is always false - see `ScriptMethods.cpp`. Declared for Luau
				// too, where it is a longer spelling of `==`, because a method
				// that exists in one language is the drift the neutral layer
				// ended.
				out << "\tfunction Equals(self, other: Instance): boolean\n";
				out << "\tfunction GetPlayerFromCharacter(self, character: Instance): Instance?\n";
				out << "\tfunction LoadCharacter(self): Instance?\n";
				out << "\tfunction AddAccessory(self, accessory: Instance): boolean\n";
				out << "\tfunction CutTo(self, frame: CFrame): boolean\n";
				out << "\tfunction ViewportPointToRay(self, x: number, y: number, depth: number?): Ray\n";

				out << "\tfunction KeepWorldAwake(self, reason: string): ()\n";
				out << "\tfunction LetWorldSleep(self): ()\n";
				out << "\tfunction IsKeepingWorldAwake(self): boolean\n";
				out << "\tfunction SetNetworkOwner(self, player: Instance?): ()\n";
				out << "\tfunction GetNetworkOwner(self): Instance?\n";
				out << "\tfunction GetLinearVelocity(self): Vector3\n";
				out << "\tfunction GetAngularVelocity(self): Vector3\n";
				out << "\t-- What pulls this part, a `GravityController` over it included, and its way up.\n";
				out << "\tfunction GetGravity(self): Vector3\n";
				out << "\tfunction GetGravityUp(self): Vector3\n";
				out << "\tfunction GetAppliedForce(self): Vector3\n";
				out << "\tfunction GetAppliedTorque(self): Vector3\n";
				out << "\tfunction SetLinearVelocity(self, velocity: Vector3): ()\n";
				out << "\tfunction SetAngularVelocity(self, velocity: Vector3): ()\n";
				out << "\tfunction ApplyImpulse(self, impulse: Vector3): ()\n";
				out << "\tfunction ApplyImpulseAtPosition(self, impulse: Vector3, position: Vector3): ()\n";
				out << "\tfunction ApplyAngularImpulse(self, impulse: Vector3): ()\n";
				out << "\t-- A constraint's load over the last physics step, newtons and newton metres.\n";
				out << "\tfunction GetConstraintForce(self): number\n";
				out << "\tfunction GetConstraintTorque(self): number\n";
				out << "\tfunction SetAppliedForce(self, force: Vector3): ()\n";
				out << "\tfunction SetAppliedTorque(self, torque: Vector3): ()\n";
				out << "\t-- WeatherCompute only. Missing, disabled or unavailable models return nil.\n";
				out << "\tfunction Sample(self, positionMetres: Vector3, groundHeightMetres: number?): "
					   "WeatherSample?\n";
				out << "\t-- WeatherVortex only. Nil while it is disabled or outside a WeatherCompute.\n";
				out << "\tfunction SampleVortex(self, positionMetres: Vector3): WeatherVortexSample?\n";
				out << "\tfunction SetSpawnSamples(self, samples: buffer): boolean\n";
				out << "\tfunction SetLayer(self, index: number, colour: Color3, alpha: number, size: "
					   "number, acceleration: Vector3): boolean\n";
				out << "\tfunction Break(self): number\n";
				out << "\t-- BreakGroup only. Breaks one piece off and lets go what it held up.\n";
				out << "\tfunction BreakPiece(self, piece: Instance): number\n";
				out << "\t-- BreakGroup only. Replaces a Block part with a grid of welded pieces, held up "
					   "by\n";
				out << "\t-- `foundation`. Answers how many were made.\n";
				out << "\tfunction BakePieces(self, part: Instance, divisions: Vector3, foundation: "
					   "Instance?): number\n";

				// **The one door onto `LocalTransparency`, for the same reason
				// `SetAttribute` is a method rather than a property write.**
				// `part.LocalTransparency = x` would go through the ordinary
				// property door, which a replica refuses regardless of which
				// property - see `scene::SetLocalTransparency`. Declared on
				// `Instance` for the reason every method above it is: the
				// method table is one table, and a part that is not a
				// `BasePart` gets the runtime's refusal rather than a
				// type-checked one.
				out << "\tfunction SetLocalTransparency(self, value: number): ()\n";
				// The portal map a part has crossed and where it is drawn, for
				// the camera script. Declared on `Instance` for the reason the
				// method above is.
				out << "\tfunction GetPortalTransit(self): (number, CFrame, number)\n";
				out << "\tfunction GetRenderCFrame(self): CFrame\n";

				// **The `EditableMesh` core, declared on `Instance` for the
				// reason every method above it is.**
				//
				// **`AddVertex` returns a `number` and `AddTriangle` returns a
				// `number?`, and the difference is the point.**
				// `AddTriangle`'s own header in `ScriptMethods.cpp` draws the
				// line: a bad vertex id is the ordinary shape of building a
				// mesh from computed indices, so asking "did that work" is
				// control flow rather than a bug to stop a script over, and it
				// answers `nil`. `AddVertex` has no such case - the only thing
				// it can fail on is being called on an instance that is not an
				// `EditableMesh`, which raises, and `ScriptCall::Raise` is
				// `[[noreturn]]`.
				//
				// Typing it optional anyway used to make every caller narrow a
				// `nil` that cannot arrive: `mesh:SetVertexNormal(id, ...)`
				// right after `local id = mesh:AddVertex(...)` was a type error
				// in `examples/Terrain.luau` for exactly that reason. A binding
				// that describes a failure the engine does not have costs every
				// script that reads it.
				out << "\tfunction AddVertex(self, position: Vector3, normal: Vector3?, uv: Vector2?): "
					   "number\n";
				out << "\tfunction AddTriangle(self, a: number, b: number, c: number): number?\n";
				out << "\tfunction RemoveTriangle(self, triangle: number): boolean\n";
				out << "\tfunction SetVertexPosition(self, vertex: number, position: Vector3): boolean\n";
				out << "\tfunction SetVertexNormal(self, vertex: number, normal: Vector3): boolean\n";
				out << "\tfunction SetVertexUV(self, vertex: number, uv: Vector2): boolean\n";
				out << "\tfunction SetVertexColor(self, vertex: number, colour: Color3, alpha: number?): "
					   "boolean\n";
				out << "\tfunction SetGeometry(self, vertices: { { Position: Vector3, Normal: Vector3?, "
					   "UV: Vector2?, Color: Color3?, Alpha: number?, Joints: { number }?, Weights: { number "
					   "}? "
					   "} }, indices: { number }): boolean\n";
				// Packed little-endian bytes, decoded in C++. `EditableMeshBufferLayout`
				// names where each field sits; joints are palette slots from zero.
				out << "\tfunction SetGeometryFromBuffer(self, layout: EditableMeshBufferLayout, vertices: "
					   "buffer, indices: buffer): boolean\n";
				// A mesh of lists from `math.mesh`: normals computed, UVs zero, white.
				out << "\tfunction SetGeometryFromMesh(self, mesh: MathMesh): boolean\n";
				// The vertex buffer packed in C++ from fields read out of the
				// trailing source buffers (sources counted from 1).
				out << "\tfunction SetGeometryFromFields(self, layout: EditableMeshBufferLayout, fields: { { "
					   "at: number, "
					   "type: string, components: number, source: number, offset: number?, stride: number?, "
					   "from: string, "
					   "rows: number?, rowOffset: number?, multiply: number?, divide: number? } }, indices: "
					   "buffer, "
					   "...: buffer): boolean\n";
				out << "\tfunction SetVertexSkin(self, vertex: number, joints: { number }, weights: { number "
					   "}): boolean\n";
				out << "\tfunction GetVertexSkin(self, vertex: number): { Joints: { number }, Weights: { "
					   "number } }?\n";
				out << "\tfunction SetVertexAttribute(self, vertex: number, channel: number, values: { "
					   "number "
					   "}): boolean\n";
				// Packed little-endian records: f32 x3 Position and Normal, x2 UV, x4
				// Color (rgb then transparency) and attributes, u32 Weld.
				out << "\tfunction SetVertexStreamFromBuffer(self, field: \"Position\" | \"Normal\" | "
					   "\"UV\" | \"Color\" | \"Attribute0\" | \"Attribute1\" | \"Attribute2\" | "
					   "\"Attribute3\" | \"Weld\", buffer: buffer, first: number?, count: number?): "
					   "boolean\n";
				out << "\tfunction RecalculateNormals(self, first: number?, count: number?): boolean\n";
				// SkinnedMeshPart: numbers every Bone under the rig, parents first.
				out << "\tfunction SetBones(self, bones: { Instance }): ()\n";
				out << "\tfunction Clear(self): boolean\n";

				// AnimationBuffer stores canonical AAN1 bytes. BakeAnimation accepts
				// fixed little-endian keyframe records described by KeyframeBytes.
				out << "\t-- Each keyframe is little-endian: joint u16 at 0, reserved u16 at 2, "
					   "time f32 at 4, position xyz at 8, and quaternion xyzw at 20.\n";
				out << "\tfunction BakeAnimation(self, duration: number, keyframes: buffer): boolean\n";
				out << "\tfunction SetAnimationData(self, data: buffer): boolean\n";
				out << "\tfunction GetAnimationData(self): buffer\n";
				out << "\tfunction ClearAnimationData(self): boolean\n";
				out << "\tfunction SetMarkers(self, markers: { { Name: string, Time: number } }): boolean\n";
				out << "\tfunction GetMarkers(self): { { Name: string, Time: number } }\n";

				// Animator and AnimationTrack playback over the stored track rows.
				// Fade, weight and speed default to 0.1, 1 and 1 as in Roblox.
				out << "\tfunction LoadAnimation(self, animation: Instance): Instance\n";
				out << "\tfunction Play(self, fadeTime: number?, weight: number?, speed: number?): ()\n";
				out << "\tfunction Stop(self, fadeTime: number?): ()\n";
				out << "\tfunction AdjustSpeed(self, speed: number): ()\n";
				out << "\tfunction AdjustWeight(self, weight: number, fadeTime: number?): ()\n";
				out << "\tfunction GetMarkerReachedSignal(self, name: string): MarkerReachedSignal\n";
				out << "\tfunction SetMask(self, bones: { string }?, includeDescendants: boolean?): ()\n";
				out << "\tfunction GetMask(self): { string }\n";
				// Motion matching, retargeting, compression and faces. See
				// `script/src/MotionMethods.hpp` for what each one is called on.
				out << "\t-- MotionDatabase only. With no rig, the built-in walking's own.\n";
				out << "\tfunction BuildLocomotion(self, rig: Instance?, maximumError: number?): ()\n";
				out << "\t-- MotionDatabase only. Bakes its own Animation children.\n";
				out << "\tfunction BuildFromClips(self, rig: Instance?, options: MotionBuildOptions?): ()\n";
				out << "\tfunction GetClips(self): { { Name: string, Duration: number, Looped: boolean, "
					   "Frames: number } }\n";
				out << "\tfunction GetLocomotionRig(self): { { Name: string, Parent: number, Rest: CFrame } "
					   "}\n";
				out << "\t-- Animator only. The answer is an AnimationTrack that picks its own clip.\n";
				out << "\tfunction LoadMotionMatcher(self, database: Instance): Instance\n";
				out << "\tfunction GetMatchInfo(self): MotionMatchInfo\n";
				out << "\t-- RetargetProfile only. Answers how many bones were paired.\n";
				out << "\tfunction MatchRigs(self, source: Instance?, target: Instance?): number\n";
				out << "\tfunction SetBone(self, source: string, target: string?, adjust: CFrame?): ()\n";
				out << "\tfunction GetBones(self): { { Source: string, Target: string, Adjust: CFrame } }\n";
				out << "\tfunction RetargetClip(self, animation: Instance, parent: Instance?): Instance\n";
				out << "\t-- AnimationBuffer only. Answers the greatest error measured, in metres.\n";
				out << "\tfunction CompressClip(self, rig: Instance?, maximumError: number?): number\n";
				out << "\t-- Any part with a mesh. A nil weight clears it.\n";
				out << "\tfunction SetMorphWeight(self, target: string, weight: number?): ()\n";
				out << "\tfunction GetMorphWeight(self, target: string): number\n";
				out << "\tfunction GetMorphTargets(self): { string }\n";
				out << "\t-- EditableMesh only. Positions and normals are changes from the vertex.\n";
				out << "\tfunction SetMorphTarget(self, name: string, vertices: { number }?, positions: { "
					   "Vector3 }?, normals: { Vector3 }?): ()\n";
				out << "\t-- FaceController only. Nil stops talking.\n";
				out << "\tfunction SayLine(self, cues: { { Time: number, Viseme: string, Weight: number? } "
					   "}?, "
					   "duration: number?): ()\n";
				out << "\tfunction IsSpeaking(self): boolean\n";
				out << "\tfunction SetPose(self, name: string, weights: { [string]: number }?): ()\n";
				out << "\tfunction GetPose(self, name: string): { [string]: number }\n";
				out << "\tfunction GetPoses(self): { string }\n";
				out << "\tDidLoop: AnimationTrackSignal\n";
				out << "\tStopped: AnimationTrackSignal\n";

				// ClothLattice: particles counted from column 0, row 0; push and
				// place change this side's simulation only.
				out << "\tfunction GetParticles(self): { Vector3 }\n";
				out << "\tfunction GetParticleUVs(self): { Vector3 }\n";
				out << "\tfunction GetParticle(self, column: number, row: number): Vector3?\n";
				out << "\tfunction PushParticle(self, column: number, row: number, velocity: Vector3): "
					   "boolean\n";
				out << "\tfunction PlaceParticle(self, column: number, row: number, position: Vector3): "
					   "boolean\n";
				out << "\tfunction GetParticleVelocity(self, column: number, row: number): Vector3?\n";
				out << "\tfunction FindNearestParticle(self, point: Vector3): { Column: number, Row: number, "
					   "Distance: number }?\n";
				out << "\tfunction PinParticle(self, column: number, row: number, pinned: boolean?): "
					   "boolean\n";
				// ClothLattice and SoftBody; Reset also takes a ClothGroup.
				out << "\tfunction GetTornCount(self): number\n";
				out << "\tfunction Mend(self): number\n";
				out << "\tfunction Reset(self): boolean\n";
				// Cloth pieces: GetPieces and DropPiece on a ClothGroup;
				// GetParticlePieces and GetStretch on a ClothLattice, in
				// GetParticles' order.
				out << "\tfunction GetPieces(self): { { Id: number, Held: boolean, Particles: number, "
					   "Stretch: number } }\n";
				out << "\tfunction GetParticlePieces(self): { number }\n";
				out << "\tfunction DropPiece(self, id: number): boolean\n";
				out << "\tfunction GetStretch(self): { number }\n";
				// IK bone controllers. SetChain, AddBone and ClearChain are for the
				// custom kind; interpolation rows name a bone by its GetChain index.
				out << "\tfunction Solve(self): boolean\n";
				out << "\tfunction GetChain(self): { Instance }\n";
				out << "\tfunction SetChain(self, bones: { Instance }): boolean\n";
				out << "\tfunction AddBone(self, bone: Instance): boolean\n";
				out << "\tfunction ClearChain(self): ()\n";
				out << "\tfunction GetBoneInterpolations(self, alpha: number?): { { Index: number, Previous: "
					   "CFrame, "
					   "Current: CFrame, Interpolated: CFrame? } }\n";
				out << "\tfunction GetTargetError(self): number?\n";
				// SoftBody: one entry per Mesh vertex, in the Mesh's order.
				out << "\tfunction GetDeformedVertices(self): { Vector3 }\n";
				out << "\tfunction GetDisplacements(self): { number }\n";
				out << "\tfunction Poke(self, point: Vector3, radius: number, velocity: Vector3): number\n";
				out << "\tfunction FindNearestVertex(self, point: Vector3): { Vertex: number, Distance: "
					   "number }?\n";
				out << "\tfunction GetVertexVelocity(self, vertex: number): Vector3?\n";
				out << "\tfunction PlaceVertex(self, vertex: number, position: Vector3): boolean\n";
				out << "\tfunction PinVertex(self, vertex: number, pinned: boolean?): boolean\n";
				out << "\tfunction GetVolumeRatio(self): number?\n";
				// SoftTissue on lattices: region counts from 0.
				out << "\tfunction GetLatticeNodes(self, region: number): { Vector3 }\n";
				out << "\tfunction SetRestOffsets(self, region: number, direction: Vector3, offsets: { "
					   "Vector3 }): "
					   "boolean\n";
				// The post-skin stage: a part's drawn vertices after its deformers,
				// and a SkinContact's contacts, as last read back.
				out << "\tfunction GetDeformedPositionsAsync(self): { Vector3 }\n";
				out << "\tfunction GetDeformedAttributesAsync(self, channel: number): { number }\n";
				out << "\tfunction GetDeformedReadTime(self): number\n";
				out << "\tfunction GetContacts(self): { { Contactor: string, Point: Vector3, "
					   "Normal: Vector3, Depth: number, Pressure: number } }\n";
				out << "\tfunction GetContactors(self): { Instance }\n";
				// A part's contacts, each called with the other part. On a SkinContact,
				// `Touched` fires with each contactor that begins pressing it.
				out << "\tTouched: InstanceSignal\n";
				out << "\tTouchEnded: InstanceSignal\n";
				// MeshTracker: indices count from 0; Track* creates the child.
				out << "\tfunction TrackVertex(self, vertex: number): Instance\n";
				out << "\tfunction TrackTriangle(self, triangle: number, weights: Vector3?, normalOffset: "
					   "number?): Instance\n";
				out << "\tfunction TrackClosest(self, point: Vector3): Instance?\n";
				out << "\tfunction TrackSurface(self, count: number, seed: number?): { Instance }\n";
				// A MeshPart's mesh as it stands, posed and deformed.
				out << "\tfunction RaycastMesh(self, origin: Vector3, direction: Vector3, limit: number?): { "
					   "Triangle: number, "
					   "A: number, B: number, C: number, Distance: number, Position: Vector3, Normal: "
					   "Vector3, U: number, "
					   "V: number, Color: Color3 }?\n";
				out << "\tfunction GetVertexPosition(self, vertex: number): Vector3?\n";
				out << "\tfunction GetVertexPositions(self): { Vector3 }\n";
				out << "\tfunction GetTriangleVertices(self, triangle: number): { number }?\n";
				// WaterBody, and any part in water. `AddWater` is the authority's.
				out << "\tfunction GetSurfaceAt(self, position: Vector3): WaterSample?\n";
				out << "\tfunction GetVolume(self): number\n";
				out << "\tfunction AddWater(self, cubicMetres: number, position: Vector3?, radius: "
					   "number?): boolean\n";
				out << "\tfunction GetWaterContact(self): { Body: Instance, Submerged: number, "
					   "SurfaceHeight: number, Impact: number }?\n";
				// SurfaceWetness: strokes in world metres; drops five float32 each.
				out << "\tfunction Splash(self, point: Vector3, radius: number, amount: number?): ()\n";
				out << "\tfunction Wipe(self, point: Vector3, radius: number): ()\n";
				out << "\tfunction SetDrops(self, drops: buffer): ()\n";
				out << "\tfunction GetWetness(self, at: (Vector3 | Vector2)?): { Film: number, Soak: number, "
					   "Drops: "
					   "number, Covered: number, Readings: number }\n";

				// The `EditableImage` core, declared the same way.
				out << "\tfunction Resize(self, width: number, height: number): boolean\n";
				out << "\tfunction DrawRectangle(self, position: Vector2, size: Vector2, colour: Color3, "
					   "transparency: number?): boolean\n";
				out << "\tfunction DrawLine(self, from: Vector2, to: Vector2, colour: Color3, transparency: "
					   "number?): boolean\n";
				out << "\tfunction DrawCircle(self, centre: Vector2, radius: number, colour: Color3, "
					   "transparency: number?): boolean\n";
				out << "\t-- Copied row-major top-first RGBA8 pixels: linear RGB UNORM8 and straight "
					   "alpha.\n";
				out << "\t-- FromBuffer requires exactly Size.X * Size.Y * 4 bytes and returns false for a "
					   "length mismatch.\n";
				out << "\t-- Buffers above the 64 MiB image ceiling raise before the image changes.\n";
				out << "\tfunction ToBuffer(self): buffer\n";
				out << "\tfunction FromBuffer(self, buffer: buffer): boolean\n";
				out << "\t-- Bounded 1920x1080 imports; malformed data leaves the image unchanged.\n";
				out << "\tfunction FromBase64(self, encoded: string, format: \"rgba8\" | \"png\" | "
					   "\"jpeg\"): boolean\n";
				out << "\tfunction FromEncodedBuffer(self, buffer: buffer, format: \"png\" | \"jpeg\"): "
					   "boolean\n";
				out << "\t-- Raw RGBA8 bytes in the current image space; empty string on export refusal.\n";
				out << "\tfunction ToBase64(self): string\n";
				// EditableImage: PNG bytes of the pixels, or nil when empty.
				out << "\tfunction ToEncodedBuffer(self, format: \"png\"?): buffer?\n";
				// EditableMesh: a one-mesh .glb, or nil with no triangles; and
				// back from mesh `mesh` (from 0) of a .glb.
				out << "\tfunction ToGltf(self): buffer?\n";
				out << "\tfunction FromGltf(self, bytes: buffer, mesh: number?): boolean\n";

				out << "\tfunction GetAttribute(self, name: string): EngineAttribute?\n";
				out << "\tfunction SetAttribute(self, name: string, value: EngineAttribute?): ()\n";
				out << "\t-- ImageGraph overrides; nil restores the graph default.\n";
				out << "\tfunction SetInput(self, name: string, value: (number | boolean | Color3 | "
					   "string)?): ()\n";
				out << "\tfunction GetInput(self, name: string): (number | boolean | Color3 | string)?\n";
				out << "\tfunction GetImage(self, output: string?): string\n";
				out << "\t-- ImageGraph JSON authored at runtime; validated like cooked content, nil "
					   "clears.\n";
				out << "\tfunction SetGraphDocument(self, document: string?): ()\n";
				out << "\tfunction GetGraphDocument(self): string\n";
				out << "\t-- Drops an ImageGraph's cached images; hosts evaluate it again from scratch.\n";
				out << "\tfunction ClearCache(self): ()\n";
				out << "\t-- CPU-evaluated texels of an ImageGraph output in its format, or an "
					   "EditableImage's\n";
				out << "\t-- RGBA8; nil when a graph source cannot resolve in this world.\n";
				out << "\tfunction ReadImage(self, output: string?): buffer?\n";
				out << "\t-- Material UDIM set for one texture slot such as ColorMap; nil or {} clears it.\n";
				out << "\tfunction SetTileTextures(self, slot: string, tiles: { [number]: string }?): ()\n";
				out << "\t-- A value the part's shader declares with #pragma parameter; nil restores its "
					   "default.\n";
				out << "\tfunction SetMaterialParameter(self, name: string, value: (number | Vector2 | "
					   "Vector3 | "
					   "Color3 | Rect)?): ()\n";
				out << "\t-- A texture it declares with #pragma texture: one content id or a UDIM set.\n";
				out << "\tfunction SetMaterialTexture(self, name: string, content: (string | { [number]: "
					   "string "
					   "})?): ()\n";
				out << "\tfunction GetAttributes(self): { [string]: EngineAttribute }\n";
				out << "\tfunction GetAttributeChangedSignal(self, name: string): "
					   "PropertyChangedSignal\n";

				// **The storage underneath, declared on `Instance` for the
				// reason every method above it is: the method table is one
				// table.** An instance is an entity, so the thing a component
				// attaches to is already in hand - see `script/src/LuauEcs.cpp`.
				//
				// The value tables are `{ [string]: any }` and that is honest
				// rather than lazy: a component's fields are declared at run
				// time, so there is no static type for one. What a definition
				// file *can* pin is that the keys are field names and the call
				// takes a table, which is what stops `SetComponent("Health", 5)`.
				// The table is optional: a tag takes none, and an engine
				// component is added at its defaults without one.
				out << "\tfunction SetComponent(self, component: string, values: { [string]: any }?): ()\n";
				out << "\tfunction GetComponent(self, component: string): { [string]: any }?\n";
				out << "\tfunction HasComponent(self, component: string): boolean\n";
				out << "\tfunction RemoveComponent(self, component: string): ()\n";
				out << "\tfunction GetComponents(self): { string }\n";

				// **The 2D tree's input, declared on `Instance` rather than on
				// `GuiObject`.** That is what the run time does - `InstanceIndex`
				// answers these for any instance, because gating them by class
				// would put a class test on a lookup that runs for every field
				// access on every instance, to produce a connection that never
				// fires instead of an error. `gui::Router` only ever names
				// elements it found in a compiled draw list, so one on a `Part`
				// is inert by construction.
				//
				// Declaring them here keeps the two in step: a type that
				// offered them only on `GuiObject` would refuse code the engine
				// accepts, which is worse than the reverse.
				out << "\tActivated: GuiSignal\n";

				// **Roblox's second name for the one event, and it is one
				// `SignalKind` under both.** A `GuiButton` carries
				// `MouseButton1Click` there and most scripts connect to that
				// rather than to `Activated`; this engine's router produces
				// exactly one primary button, so the two questions have one
				// answer. `LuauInstances.cpp` says the same from the run time's side.
				out << "\tMouseButton1Click: GuiSignal\n";
				out << "\tMouseButton1Down: GuiSignal\n";
				out << "\tMouseButton1Up: GuiSignal\n";
				out << "\tOnMouse1Down: GuiSignal\n";
				out << "\tOnMouse1Up: GuiSignal\n";
				out << "\tOnMouse1Changed: PointerSignal\n";
				out << "\tMouseButton2Click: GuiSignal\n";
				out << "\tMouseButton2Down: GuiSignal\n";
				out << "\tMouseButton2Up: GuiSignal\n";
				out << "\tOnMouse2Down: GuiSignal\n";
				out << "\tOnMouse2Up: GuiSignal\n";
				out << "\tOnMouse2Changed: PointerSignal\n";

				out << "\tInputBegan: InputObjectSignal\n";
				out << "\tInputChanged: InputObjectSignal\n";
				out << "\tInputEnded: InputObjectSignal\n";
				out << "\tMouseEnter: PointerSignal\n";
				out << "\tMouseLeave: PointerSignal\n";
				out << "\tMouseMoved: PointerSignal\n";

				// **A `UIDragDetector`'s three, on `Instance` for the reason the
				// six above are.** Only a detector is ever the subject of one -
				// `gui::Router` names the modifier it found - so a connection
				// anywhere else is inert by construction.
				out << "\tDragStart: DragSignal\n";
				out << "\tDragContinue: DragSignal\n";
				out << "\tDragEnd: DragSignal\n";

				// **A `TextBox`'s pair, on `Instance` for the reason the six
				// above it are.** Only a box can take the keyboard -
				// `gui::Focus` refuses anything with no `Entry` - so a
				// connection made anywhere else is inert by construction, and
				// declaring them on `TextBox` alone would refuse code the engine
				// accepts.
				out << "\tFocused: FocusSignal\n";
				out << "\tFocusLost: FocusLostSignal\n";

				// **The interface surface, declared on `Instance` for the reason
				// every method above it is.** Which instance each is *for* is
				// Roblox's answer and not the run time's: `GetGuiObjectsAtPosition`
				// is a `PlayerGui`'s and answers an empty list anywhere else,
				// because a container with no laid-out elements under it has
				// nothing at any position.
				out << "\tfunction GetGuiObjectsAtPosition(self, x: number, y: number): { Instance }\n";

				// **The goal is a `UDim2` or a `Vector3` and the union is the
				// honest type**, which is the one place these three depart from
				// Roblox's declaration. The run time reads the argument as the
				// *target's own* `Position` or `Size` - see
				// `ScriptCall::ReadProperty` - so on a `GuiObject` it is a
				// `UDim2` and on a `BasePart` it is a `Vector3`, and both calls
				// work. Narrowing to Roblox's `UDim2` would refuse a call the
				// engine serves, which every comment above says is the worse
				// direction to be wrong in.
				//
				// **Easing *direction* before *style***, which is Roblox's order
				// and the opposite of `TweenInfo.new`'s. Correcting it here would
				// silently swap two arguments of the same kind.
				const char *const tweenTail =
					"easingDirection: Enum_EasingDirection?, easingStyle: Enum_EasingStyle?, "
					"time: number?, override: boolean?, callback: (() -> ())?): boolean\n";

				out << "\tfunction TweenPosition(self, endPosition: UDim2 | Vector3, " << tweenTail;
				out << "\tfunction TweenSize(self, endSize: UDim2 | Vector3, " << tweenTail;
				out << "\tfunction TweenSizeAndPosition(self, endSize: UDim2 | Vector3, "
					   "endPosition: UDim2 | Vector3, "
					<< tweenTail;
			}
			if (name == "NodeCanvas") {
				out << "\tfunction Connect(self, output: NodeCanvasPort, input: NodeCanvasPort): "
					   "NodeCanvasLink\n";
				out << "\tfunction Disconnect(self, input: NodeCanvasPort): boolean\n";
				out << "\tfunction RefreshGroups(self): number\n";
				out << "\tInsertRequested: NodeInsertSignal\n";
			}
			if (name == "RenderCamera") out << "\tfunction Render(self): ()\n";
			if (name == "GuiService") {
				out << "\tfunction GetGuiInset(self): (Vector2, Vector2)\n";
				out << "\tfunction GetInsetArea(self, screenInsets: Enum_ScreenInsets): Rect\n";
				out << "\tfunction IsTenFootInterface(self): boolean\n";
			}
			if (name == "VisualEffect") {
				out << "\tfunction Play(self): ()\n";
				out << "\tfunction Stop(self, clear: boolean?): ()\n";
			}
			if (name == "Sound") {
				for (const char *method : {"Play", "Pause", "Resume", "Stop"})
					out << "\tfunction " << method << "(self): ()\n";
				for (const char *signal : {"Loaded", "Played", "Paused", "Resumed", "Stopped", "Ended"})
					out << "\t" << signal << ": SoundSignal\n";
				out << "\tDidLoop: SoundLoopSignal\n";
			}
			if (name == "PhysicalParticleField") out << "\tOnParticleCollision: ParticleCollisionSignal\n";
			if (name == "VideoFrame") {
				out << "\tfunction Pause(self): ()\n";
				for (const char *signal : {"Loaded", "Played", "Paused", "DidLoop", "Ended"}) {
					out << "\t" << signal << ": VideoSignal\n";
				}
			}
			if (name == "GuiButton") {
				// This is narrower than the shared method table on purpose. The
				// runtime refuses a non-button receiver, so declaring it on
				// `Instance` would type-check a call that cannot succeed.
				out << "\tfunction EmulateClick(self): ()\n";
				out << "\tfunction VirtualLeftClick(self): ()\n";
				out << "\tfunction VirtualLeftHold(self): ()\n";
				out << "\tfunction VirtualLeftRelease(self): ()\n";
				out << "\tfunction VirtualRightClick(self): ()\n";
				out << "\tfunction VirtualRightHold(self): ()\n";
				out << "\tfunction VirtualRightRelease(self): ()\n";
			}
			// Values a label's translation fills in.
			if (name == "TextLabel" || name == "TextButton" || name == "TextBox") {
				out << "\tfunction SetLocalizedStringArgument(self, name: string, value: string): ()\n";
				out << "\tfunction SetLocalizedNumberArgument(self, name: string, value: number): ()\n";
				out << "\tfunction SetLocalizedDateArgument(self, name: string, unixSeconds: number): ()\n";
				out << "\tfunction ClearLocalizedArgument(self, name: string): ()\n";
			}
			if (name == "GuiObject") {
				out << "\tfunction VirtualHover(self): ()\n";
				out << "\tfunction VirtualUnhover(self): ()\n";
				out << "\tfunction VirtualMove(self, x: number, y: number): ()\n";
			}
			if (name == "ScrollingFrame") {
				out << "\tfunction VirtualScroll(self, notches: number): ()\n";
			}
			if (name == "UIDragDetector") {
				out << "\tfunction VirtualDragBegin(self, x: number, y: number): ()\n";
				out << "\tfunction VirtualDragContinue(self, x: number, y: number, dx: number, dy: number): "
					   "()\n";
				out << "\tfunction VirtualDragEnd(self, x: number, y: number, dx: number, dy: number): ()\n";
			}
			// Player text chat: `ChatService` fires the messages and each
			// channel sends. See `script/TextChatService.hpp`.
			if (name == "ChatService") {
				out << "\tMessageReceived: ChatMessageSignal\n";
				out << "\tSendingMessage: ChatMessageSignal\n";
				out << "\tfunction GetRecentMessages(self): { ChatMessage }\n";
			}
			// The device's side of sound. `script/src/SoundService.cpp` lists the
			// Roblox members that are absent and what each would need.
			if (name == "SoundService") {
				out << "\t-- Plays a copy of the sound for this client alone, heard at one level\n";
				out << "\t-- wherever the sound is. From a client only.\n";
				out << "\tfunction PlayLocalSound(self, sound: Sound): ()\n";
				out << "\t-- The mode, then what it points at, which is nil for `Camera`.\n";
				out << "\tfunction GetListener(self): (Enum_ListenerType, Instance?)\n";
				out << "\tfunction SetListener(self, listenerType: Enum_ListenerType, listener: Instance?): "
					   "()\n";
			}
			// Translation. See `script/LocalizationService.hpp`.
			if (name == "LocalizationService") {
				out << "\tfunction GetTranslatorForLocaleAsync(self, locale: string): Translator\n";
				out << "\tfunction GetTranslatorForPlayerAsync(self, player: Player): Translator\n";
				out << "\tfunction GetTableEntries(self, table: LocalizationTable?): { LocalizationEntry }\n";
			}
			if (name == "Translator") {
				out << "\tfunction Translate(self, context: Instance?, text: string): string\n";
				out << "\tfunction FormatByKey(self, key: string, args: { [string]: string | number } | "
					   "{ string | number } | nil): string\n";
			}
			if (name == "LocalizationTable") {
				out << "\tfunction GetEntries(self): { LocalizationEntry }\n";
				out << "\tfunction SetEntries(self, entries: { LocalizationEntry }): ()\n";
				out << "\tfunction SetEntry(self, entry: LocalizationEntry): ()\n";
				out << "\tfunction SetEntryValue(self, key: string?, source: string?, context: string?, "
					   "localeId: string, text: string): ()\n";
				out << "\tfunction SetEntryKey(self, key: string?, source: string?, context: string?, "
					   "newKey: string): ()\n";
				out << "\tfunction RemoveEntry(self, key: string?, source: string?, context: string?): ()\n";
				out << "\tfunction RemoveEntryValue(self, key: string?, source: string?, context: string?, "
					   "localeId: string): ()\n";
				out << "\tfunction RemoveTargetLocale(self, localeId: string): ()\n";
			}
			// Steering, the roster and the character factory. See
			// `script/CharacterMethods.hpp`; every writer is the server's.
			if (name == "Humanoid") {
				out << "\t-- Steers through a script lease taken when nothing else drives it. "
					   "relativeToCamera is ignored where there is no camera (a dedicated server).\n";
				out << "\tfunction Move(self, direction: Vector3, relativeToCamera: boolean?): ()\n";
				// The state row and its signals. See `script/CharacterController.hpp`.
				out << "\tfunction GetState(self): string\n";
				out << "\tfunction ChangeState(self, state: string | EnumItem): boolean\n";
				out << "\tfunction SetStateEnabled(self, state: string | EnumItem, enabled: boolean): ()\n";
				out << "\tfunction GetStateEnabled(self, state: string | EnumItem): boolean\n";
				out << "\tStateChanged: StateChangedSignal\n";
				out << "\tDied: DiedSignal\n";
				out << "\tJumping: StateActiveSignal\n";
				out << "\tFreeFalling: StateActiveSignal\n";
				out << "\tPlatformStanding: StateActiveSignal\n";
				out << "\tRunning: RunningSignal\n";
			}
			if (name == "Player") {
				out << "\tCharacterRosterChanged: RosterSignal\n";
				out << "\tfunction GetCharacters(self): { Model }\n";
				out << "\tfunction AddCharacter(self, character: Model): boolean\n";
				out << "\tfunction RemoveCharacter(self, character: Model): boolean\n";
				out << "\tfunction SetActiveCharacter(self, character: Model?): boolean\n";
				out << "\t-- The local player's move request on its own client; on the authority, it "
					   "steers the active character.\n";
				out << "\tfunction Move(self, direction: Vector3, relativeToCamera: boolean?): ()\n";
				out << "\t-- The local player's facing request, sent with its moves. Zero faces the walk.\n";
				out << "\tfunction SetFacingDirection(self, direction: Vector3): ()\n";
				out << "\tOnTeleport: PlayerTeleportSignal\n";
				out << "\t-- How the player got here. Empty for one who connected directly; `Members` are "
					   "the `UserId`s here of everyone who arrived together.\n";
				out << "\tfunction GetJoinData(self): { SourcePlaceId: string?, SourceJobId: string?, "
					   "Members: { number }?, TeleportData: any }\n";
			}
			if (name == "TeleportOptions") {
				out << "\tfunction SetTeleportData(self, data: any): ()\n";
				out << "\tfunction GetTeleportData(self): any\n";
			}
			if (name == "VehicleController") {
				out << "\t-- Server only. Takes the wheel when nobody has it; false while somebody else "
					   "drives. The controls stand until the next call.\n";
				out << "\tfunction Drive(self, steering: number, throttle: number, brake: number?, "
					   "handbrake: boolean?): boolean\n";
				out << "\tfunction StopDriving(self): boolean\n";
			}
			if (name == "GpuBodyField") {
				const std::string shapeOptions =
					"options: { Color: Color3?, Density: number?, MinimumScale: number?, Layer: number?, "
					"EventMask: number?, Events: number?, ImpulseThreshold: number? }?";
				out << "\t-- Shape slots are 0 to 7 and sizes are full sizes in metres.\n";
				out << "\tfunction SetShape(self, index: number, kind: \"Sphere\" | \"Box\" | \"Capsule\" | "
					   "\"None\", size: Vector3, "
					<< shapeOptions << "): boolean\n";
				out << "\tfunction SetHull(self, index: number, points: { Vector3 }, " << shapeOptions
					<< "): boolean\n";
				out << "\tfunction Spawn(self, index: number, frame: CFrame, velocity: Vector3?, "
					   "angularVelocity: Vector3?, lifetime: number?): boolean\n";
				out << "\tfunction Burst(self, count: number, frame: CFrame, size: Vector3, options: { "
					   "Shape: "
					   "number?, Velocity: Vector3?, AngularVelocity: Vector3?, Spread: number?, Lifetime: "
					   "number?, Seed: number? }?): boolean\n";
				out << "\tfunction Impulse(self, position: Vector3, radius: number, speed: number): "
					   "boolean\n";
				out << "\tfunction ClearBodies(self): boolean\n";
			}
			if (name == "ClothStrand") {
				// On its own type and not beside the lattice's on `Instance`, since other classes
				// have these names with other types. In its parent's frame, at most 64.
				out << "\tfunction SetPoints(self, points: { Vector3 }): ()\n";
				out << "\tfunction GetPoints(self): { Vector3 }\n";
			}
			if (name == "InstanceGroup") {
				out << "\t-- A point is 48 bytes: position, turn (x, y, z of a quaternion) and scale as "
					   "float32,\n"
					   "\t-- RGBA8 colour, the mesh's Index as uint32, and a float32 value. Nought past the\n"
					   "\t-- position is a whole point. Points count from 0. False when refused.\n";
				out << "\tfunction SetPoints(self, points: buffer): boolean\n";
				out << "\tfunction WritePoints(self, first: number, points: buffer): boolean\n";
				out << "\tfunction SetFrames(self, frames: { CFrame }, mesh: number?): boolean\n";
				out << "\tfunction AddFrames(self, frames: { CFrame }, mesh: number?): boolean\n";
				out << "\tfunction GetPoints(self): buffer\n";
				out << "\tfunction GetPointCount(self): number\n";
			}
			if (name == "Terrain") {
				out << "\t-- These change ground that is `Smooth`. A layer is the `Index` of a "
					   "TerrainLayer;\n"
					   "\t-- without one the ground keeps to the layers' own rules. False when refused.\n";
				out << "\tfunction FillBall(self, centre: Vector3, radius: number, layer: number?, blend: "
					   "number?): boolean\n";
				out << "\tfunction FillBlock(self, centre: Vector3, size: Vector3, layer: number?, blend: "
					   "number?): boolean\n";
				out << "\t-- `heights` are float32, metres over `corner`, `spacing` apart: `columns` along "
					   "X, "
					   "then row after row along Z.\n";
				out << "\tfunction FillHeights(self, corner: Vector3, spacing: number, columns: number, "
					   "heights: buffer, layer: number?, blend: number?): boolean\n";
				out << "\tfunction DigBall(self, centre: Vector3, radius: number, blend: number?): boolean\n";
				out << "\tfunction DigBlock(self, centre: Vector3, size: Vector3, blend: number?): boolean\n";
				out << "\t-- Paints water, which stays where it is put, or takes it away.\n";
				out << "\tfunction FillWaterBall(self, centre: Vector3, radius: number, blend: number?): "
					   "boolean\n";
				out << "\tfunction FillWaterBlock(self, centre: Vector3, size: Vector3, blend: number?): "
					   "boolean\n";
				out << "\tfunction DrainBall(self, centre: Vector3, radius: number, blend: number?): "
					   "boolean\n";
				out << "\tfunction DrainBlock(self, centre: Vector3, size: Vector3, blend: number?): "
					   "boolean\n";
				out << "\tfunction SmoothBall(self, centre: Vector3, radius: number, strength: number?): "
					   "boolean\n";
				out << "\tfunction FlattenBall(self, centre: Vector3, radius: number, strength: number?): "
					   "boolean\n";
				out << "\tfunction PaintBall(self, centre: Vector3, radius: number, layer: number?): "
					   "boolean\n";
				out << "\tfunction Clear(self): boolean\n";
				out << "\t-- Metres to the ground, negative inside it.\n";
				out << "\tfunction GetDistance(self, position: Vector3): number?\n";
				out << "\t-- Where a line as long as `direction` meets the ground, with no chunk needed.\n";
				out << "\tfunction FindGround(self, origin: Vector3, direction: Vector3): Vector3?\n";
				out << "\t-- The keys of all regions that were edited, each 32 voxels a side. Server only.\n";
				out << "\tfunction GetEditedRegions(self): { string }\n";
				out << "\t-- The edits of a region to keep somewhere, or nil where there are none.\n";
				out << "\tfunction ReadRegion(self, key: string): buffer?\n";
				out << "\t-- Puts them back, or takes them away for an empty buffer. Raises for damaged "
					   "bytes.\n";
				out << "\tfunction WriteRegion(self, key: string, data: buffer): ()\n";
				out << "\tRegionChanged: TerrainRegionSignal\n";
				out << "\t-- float32 metres over Y zero, `spacing` apart along X, then row after row along "
					   "Z: "
					   "the ground with its rivers, roads and pads, without what was dug or filled.\n";
				out << "\tfunction ReadHeights(self, corner: Vector3, spacing: number, columns: number, "
					   "rows: "
					   "number): buffer\n";
				out << "\t-- Metres from the edge of the nearest river or pond, below zero in it and 6 "
					   "further "
					   "off.\n";
				out << "\tfunction ReadWater(self, corner: Vector3, spacing: number, columns: number, rows: "
					   "number): buffer\n";
			}
			if (name == "TerrainPlanet") {
				out << "\t-- Metres over its zero height.\n";
				out << "\tfunction GetAltitudeAt(self, position: Vector3): number\n";
				out << "\t-- Degrees, and metres over its zero height, or none for on it.\n";
				out << "\tfunction PointAt(self, latitude: number, longitude: number, altitude: number?): "
					   "Vector3\n";
				out << "\t-- Nil while its `Map` is not loaded.\n";
				out << "\tfunction GetClimateAt(self, position: Vector3): { Temperature: number, Moisture: "
					   "number, Rock: number }?\n";
				out << "\t-- The biomes of the ground there by name, whose shares add up to one. Nil "
					   "likewise.\n";
				out << "\tfunction GetBiomeAt(self, position: Vector3): { [string]: number }?\n";
				out << "\tfunction GetWeatherAt(self, position: Vector3): { Cloud: number, "
					   "LiquidMillimetresPerHour: number, SnowMillimetresPerHour: number }?\n";
			}
			if (name == "TerrainRoad") {
				out << "\t-- The points it runs through. Y is not read.\n";
				out << "\tfunction SetPoints(self, points: { Vector3 }): ()\n";
				out << "\tfunction GetPoints(self): { Vector3 }\n";
				out << "\t-- The middle of the finished road at its own height, a point each four metres or "
					   "less.\n";
				out << "\tfunction GetPath(self): { Vector3 }\n";
				out << "\t-- Where it stops for a river or a pond, and goes on behind it.\n";
				out << "\tfunction GetBridges(self): { { From: Vector3, To: Vector3, Width: number, Water: "
					   "number } }\n";
			}
			if (name == "FoliageField") {
				out << "\t-- Plants are 32 bytes each in the field's frame: position and scale as float32, "
					   "rotation x, y, z, w as int16, tint RGBA8, wind weight and phase as uint16.\n";
				out << "\tfunction AddPlants(self, species: string, plants: buffer): boolean\n";
				out << "\t-- Removes plants near a world point and answers how many went.\n";
				out << "\tfunction ErasePlants(self, position: Vector3, radius: number, species: string?): "
					   "number\n";
				out << "\tfunction GetPlants(self, species: string?): buffer\n";
				out << "\tfunction GetPlantCount(self): number\n";
			}
			if (name == "WorldStreamingService") {
				out << "\tCellActivated: CellRevisionSignal\n";
				out << "\tCellDeactivated: CellRevisionSignal\n";
				out << "\tCellFailed: CellFailedSignal\n";
				out << "\tCellSuspended: CellSignal\n";
				out << "\tCellResumed: CellResumedSignal\n";
				out << "\tBudgetPressureChanged: StateActiveSignal\n";
				out << "\tOriginMoved: OriginMovedSignal\n";
				out << "\tPlayerEnteredRegion: RegionVisitSignal\n";
				out << "\tPlayerLeftRegion: RegionVisitSignal\n";
				out << "\tRegionReady: RegionSignal\n";
				out << "\tRegionLeaving: RegionSignal\n";
				out << "\t-- Makes a region that stays loaded and running until it is destroyed: a ball of\n";
				out << "\t-- a radius, or a box of a size. Server only.\n";
				out << "\tfunction KeepLoaded(self, centre: Vector3, extent: number | Vector3): "
					   "StreamingRegion\n";
				out << "\tfunction GetRegions(self): { StreamingRegion }\n";
				out << "\tfunction GetRegionAt(self, position: Vector3): StreamingRegion?\n";
				out << "\tfunction IsRegionReady(self, region: StreamingRegion, player: Player?): boolean\n";
				out << "\t-- For a region whose `Load` is `Manual`, for everybody without a player. Server "
					   "only.\n";
				out << "\tfunction LoadRegion(self, region: StreamingRegion, player: Player?): ()\n";
				out << "\tfunction UnloadRegion(self, region: StreamingRegion, player: Player?): ()\n";
				out << "\t-- Places as plain numbers, which a move of the origin does not change. Save and\n";
				out << "\t-- send these rather than a Vector3.\n";
				out << "\tfunction GetOrigin(self): { X: number, Y: number, Z: number }\n";
				out << "\tfunction ToAbsolute(self, position: Vector3): { X: number, Y: number, Z: number "
					   "}\n";
				out << "\tfunction FromAbsolute(self, point: { X: number, Y: number, Z: number }): Vector3\n";
				out << "\tfunction GetCellName(self, position: Vector3): string?\n";
				out << "\tfunction GetCellsInRegion(self, centre: Vector3, size: Vector3): { string }\n";
				out << "\tfunction GetCellInfo(self, name: string): { Name: string, State: string, Policy: "
					   "string, Simulation: string, Revision: number, Wanted: boolean, Priority: string, "
					   "Failure: string, Attempts: number, Distance: number, Bytes: number, Instances: "
					   "number }?\n";
				out << "\tfunction RequestRegion(self, centre: Vector3, size: Vector3, seconds: number, "
					   "options: { Purpose: string?, Player: Player?, Priority: (\"gameplay\" | \"travel\" | "
					   "\"speculative\")? }?): number?\n";
				out << "\tfunction ReleaseRegion(self, lease: number): boolean\n";
				out << "\tfunction GetStreamingStatistics(self): { Enabled: boolean, Declared: number, "
					   "Active: number, Wanted: number, Failed: number, Bytes: number, Resting: number, "
					   "Stored: number, Leases: number, UnderPressure: boolean }\n";
			}
			if (name == "CharacterService") {
				out << "\tfunction CreateCharacter(self, options: { Name: string?, CFrame: CFrame?, Outfit: "
					   "string?, Parent: Instance? }?): Model\n";
				out << "\tfunction GetOutfits(self): { string }\n";
				out << "\tfunction AcquireDriver(self, character: Model, kind: \"Script\" | \"Bot\" | "
					   "\"Replay\"): number?\n";
				out << "\tfunction SetIntent(self, character: Model, token: number, move: Vector3, jump: "
					   "boolean, facing: Vector3?): boolean\n";
				out << "\tfunction ReleaseDriver(self, character: Model, token: number): ()\n";
				out << "\tfunction GetDriver(self, character: Model): string\n";
				out << "\tfunction SetImportant(self, character: Model, important: boolean): ()\n";
				out << "\tfunction Promote(self, character: Model, seconds: number): ()\n";
				out << "\tfunction GetFidelity(self, character: Model): { Tier: string, Reason: string, "
					   "Interval: "
					   "number }\n";
				out << "\tfunction SetFidelitySettings(self, settings: { ReducedDistance: number?, "
					   "CoarseDistance: "
					   "number?, DormantDistance: number?, Hysteresis: number?, PromotionSeconds: number?, "
					   "Enabled: "
					   "boolean? }): ()\n";
				out << "\tfunction GetFidelitySettings(self): { ReducedDistance: number, CoarseDistance: "
					   "number, "
					   "DormantDistance: number, Hysteresis: number, PromotionSeconds: number, Enabled: "
					   "boolean }\n";
				out << "\tfunction GetStatistics(self): { Stepped: number, StepMicroseconds: number, Full: "
					   "number, "
					   "Reduced: number, Coarse: number, Dormant: number }\n";
			}
			// Using a held tool. See `scene/characters/ToolActivation.hpp`.
			if (name == "Tool") {
				out << "\tActivated: GuiSignal\n";
				out << "\tDeactivated: GuiSignal\n";
				out << "\tfunction Activate(self): ()\n";
				out << "\tfunction Deactivate(self): ()\n";
			}
			if (name == "ChatChannel") {
				out << "\tfunction SendAsync(self, text: string): string\n";
				out << "\tfunction DisplaySystemMessage(self, text: string): string\n";
			}
			if (name == "TextBox") {
				out << "\tfunction CaptureFocus(self): ()\n";
				out << "\tfunction ReleaseFocus(self): ()\n";
				out << "\tfunction VirtualFocus(self): ()\n";
				out << "\tfunction VirtualUnfocus(self): ()\n";
				out << "\tfunction VirtualText(self, text: string): ()\n";
				out << "\tfunction VirtualSubmit(self): ()\n";
			}
			if (name == "UIVirtualCollection") {
				out << "\tfunction SetVirtualPage(self, first: number, extentBefore: number, records: { { "
					   "Key: string, Extent: number?, Fields: { [string]: any } } }, revision: number): ()\n";
			}
			if (name == "RemoteEvent") {
				out << "\tfunction FireServer(self, ...: any): ()\n";
				out << "\tfunction FireClient(self, player: Player, ...: any): ()\n";
				out << "\tfunction FireAllClients(self, ...: any): ()\n";
				out << "\tOnServerEvent: RemoteEventSignal\n";
				out << "\tOnClientEvent: RemoteClientEventSignal\n";
			}
			// The callbacks take any results, and are written and never read.
			if (name == "RemoteFunction") {
				out << "\tfunction InvokeServer(self, ...: any): ...any\n";
				out << "\tfunction InvokeClient(self, player: Player, ...: any): ...any\n";
				out << "\twrite OnServerInvoke: ((player: Player, ...any) -> ...any)?\n";
				out << "\twrite OnClientInvoke: ((...any) -> ...any)?\n";
			}
			// `script/WebSocketService.cpp` has both classes.
			if (name == "WebSocket") {
				out << "\t-- Text from a string and binary from a buffer, unless `binary` says otherwise.\n";
				out << "\t-- False when the socket is not open.\n";
				out << "\tfunction Send(self, data: string | buffer, binary: boolean?): boolean\n";
				out << "\t-- The code is 1000, the default, or 3000 to 4999.\n";
				out << "\tfunction Close(self, code: number?, reason: string?): ()\n";
				out << "\tread Opened: WebSocketOpenedSignal\n";
				out << "\tread MessageReceived: WebSocketMessageSignal\n";
				out << "\tread Closed: WebSocketClosedSignal\n";
				out << "\t-- Why it failed, always followed by `Closed`.\n";
				out << "\tread Error: WebSocketErrorSignal\n";
			}
			if (name == "WebSocketServer") {
				out << "\t-- Stops listening and closes every client.\n";
				out << "\tfunction Close(self): ()\n";
				out << "\tread ClientConnected: WebSocketClientSignal\n";
			}
			if (name == "BindableEvent") {
				out << "\tfunction Fire(self, ...: any): ()\n";
				out << "\tread Event: RemoteClientEventSignal\n";
			}
			if (name == "BindableFunction") {
				out << "\tfunction Invoke(self, ...: any): ...any\n";
				out << "\twrite OnInvoke: ((...any) -> ...any)?\n";
			}

			// Studio's undo history, answered by `mono.studio`'s plugin host
			// (`PluginSurface.cpp`). A game script's instance has no such members.
			if (name == "ChangeHistoryService") {
				out << "\tfunction TryBeginRecording(self, name: string, displayName: string?): string?\n";
				out << "\tfunction FinishRecording(self, identifier: string, operation: "
					   "Enum_FinishRecordingOperation, finalOptions: { [string]: any }?): boolean\n";
				out << "\tfunction IsRecordingInProgress(self, identifier: string?): boolean\n";
				out << "\tfunction GetCanUndo(self): (boolean, string?)\n";
				out << "\tfunction GetCanRedo(self): (boolean, string?)\n";
				out << "\tfunction Undo(self): ()\n";
				out << "\tfunction Redo(self): ()\n";
				out << "\tfunction SetWaypoint(self, name: string): ()\n";
				out << "\tfunction ResetWaypoints(self): ()\n";
				out << "\tfunction SetEnabled(self, enabled: boolean): ()\n";
				out << "\tOnUndo: HistoryWaypointSignal\n";
				out << "\tOnRedo: HistoryWaypointSignal\n";
				out << "\tOnRecordingStarted: RecordingStartedSignal\n";
				out << "\tOnRecordingFinished: RecordingFinishedSignal\n";
			}

			// The member only the Workspace answers, for the reason
			// `LuauInstances.cpp` keeps it in a table of its own: a `Raycast` on a
			// `Folder` would be an answer that means nothing.
			//
			// A raycast result is a plain table at run time - read once and
			// discarded - so it is written inline rather than given a name.
			//
			// **`CurrentCamera` used to be written here too, and removing it was
			// a fix rather than a tidy-up** - the same correction the `Name` line
			// on `Instance` went through at v0.5, and it failed the same way. It
			// was hand-written because it *was* a special case: `PushCurrentCamera`
			// served it from the `ActiveCamera` resource and no property projected
			// it. v0.10 declared one, so the loop below started emitting it as
			// well - and an extern type with the member twice is not a warning,
			// it is an assertion failure inside Luau's constraint generator, which
			// `just typecheck` reports as `SIGILL` on every script in the tree.
			//
			// What is lost is the type: a declared `Reference` property is
			// `Instance` and this said `Camera?`, so a script assigning a `Part`
			// to `workspace.CurrentCamera` now typechecks and is refused at run
			// time instead. That is the same trade every other reference property
			// makes - `Parent: Instance` - and narrowing it needs
			// `PropertyDescriptor` to carry which class a reference points at,
			// which is a change to `ecs` rather than to this generator.
			if (name == "Workspace") {
				// `WorkspaceQueryMethods` in `WorldQueries.cpp`.
				out << "\t-- The first part on the way, or nil. The direction's length is how far to\n";
				out << "\t-- look.\n";
				out << "\tfunction Raycast(self, origin: Vector3, direction: Vector3, params: "
					   "RaycastParams?): RaycastResult?\n";
				out << "\t-- The same cast, for scripts written against planar portals.\n";
				out << "\tfunction RaycastThroughPortals(self, origin: Vector3, direction: Vector3, "
					   "params: RaycastParams?): RaycastResult?\n";
				out << "\t-- Every part on the way, nearest first.\n";
				out << "\tfunction RaycastAll(self, origin: Vector3, direction: Vector3, params: "
					   "RaycastParams?): { RaycastResult }\n";
				out << "\t-- Up to 4096 rays in one call, run over every core: one answer per ray in\n";
				out << "\t-- order, `false` for a miss.\n";
				out << "\tfunction RaycastBatch(self, origins: { Vector3 }, directions: { Vector3 }, "
					   "params: RaycastParams?): { RaycastResult | false }\n";
				out << "\t-- Where a moving box, ball, capsule or part first lands, or nil.\n";
				out << "\tfunction Blockcast(self, from: CFrame, size: Vector3, direction: Vector3, "
					   "params: RaycastParams?): RaycastResult?\n";
				out << "\tfunction Spherecast(self, from: Vector3, radius: number, direction: Vector3, "
					   "params: RaycastParams?): RaycastResult?\n";
				out << "\tfunction Capsulecast(self, from: CFrame, radius: number, height: number, "
					   "direction: Vector3, params: RaycastParams?): RaycastResult?\n";
				out << "\tfunction Shapecast(self, part: Instance, direction: Vector3, params: "
					   "RaycastParams?): RaycastResult?\n";
				out << "\t-- Up to 4096 balls of one radius, answered as `RaycastBatch` answers.\n";
				out << "\tfunction SpherecastBatch(self, from: { Vector3 }, radius: number, directions: "
					   "{ Vector3 }, params: RaycastParams?): { RaycastResult | false }\n";
				out << "\t-- Every part a moving volume meets on its way, nearest first.\n";
				out << "\tfunction BlockCast(self, from: CFrame, size: Vector3, motion: Vector3, "
					   "params: RaycastParams?): { Instance }\n";
				out << "\tfunction SphereCast(self, from: Vector3, radius: number, motion: Vector3, "
					   "params: RaycastParams?): { Instance }\n";
				out << "\t-- Every part a volume touches. `GetPartBoundsInBox` takes a turned box.\n";
				out << "\tfunction OverlapBox(self, centre: Vector3, size: Vector3, params: "
					   "RaycastParams?): { Instance }\n";
				out << "\tfunction GetPartBoundsInBox(self, frame: CFrame, size: Vector3, params: "
					   "RaycastParams?): { Instance }\n";
				out << "\tfunction OverlapSphere(self, centre: Vector3, radius: number, params: "
					   "RaycastParams?): { Instance }\n";
				out << "\tfunction GetPartBoundsInRadius(self, centre: Vector3, radius: number, params: "
					   "RaycastParams?): { Instance }\n";
				out << "\tfunction OverlapCapsule(self, frame: CFrame, radius: number, height: number, "
					   "params: RaycastParams?): { Instance }\n";
				out << "\tfunction GetPartsInPart(self, part: Instance, params: RaycastParams?): { "
					   "Instance }\n";
				out << "\t-- One list of parts per ball, up to 4096 balls and 65536 parts in one call.\n";
				out << "\tfunction OverlapSphereBatch(self, centres: { Vector3 }, radius: number, "
					   "params: RaycastParams?): { { Instance } }\n";
				out << "\t-- The nearest surface within `radius`, or nil.\n";
				out << "\tfunction GetClosestPoint(self, position: Vector3, radius: number, params: "
					   "RaycastParams?): RaycastResult?\n";
				out << "\t-- The surface name of what is at a point, or nil for open air.\n";
				out << "\tfunction GetMaterialAt(self, position: Vector3, params: RaycastParams?): "
					   "string?\n";
				out << "\t-- The water over or under a point, waves included, or nil on dry land.\n";
				out << "\tfunction GetWaterAt(self, position: Vector3): WaterSample?\n";
				out << "\t-- Away from the nearest `TerrainPlanet`, or +Y in a flat world.\n";
				out << "\tfunction GetUpAt(self, position: Vector3): Vector3\n";
				out << "\t-- The world's or the planets' pull. A `GravityController` does not count.\n";
				out << "\tfunction GetGravityAt(self, position: Vector3): Vector3\n";
				out << "\t-- How fast time runs at a point, 0 to 4, by the `TimeVolume`s there.\n";
				out << "\tfunction GetTimeRate(self, position: Vector3): number\n";
				// The authority's Unix seconds, which a client reads from replication.
				out << "\tfunction GetServerTimeNow(self): number\n";

				// 1 where rain reaches a point, 0 under a roof.
				out << "\tfunction GetRainExposure(self, position: Vector3): number\n";

				// Where a camera arm goes through the first wormhole mouth it
				// enters, so a camera script can cast the far part in the far
				// mouth's space. The exit fields are present when `Exits` is true;
				// `ExitWorld` names the far world of a cross-world mouth, and
				// `FarDistance` is that world's answer for the far part.
				out << "\tfunction GetWormholeArm(self, origin: Vector3, direction: Vector3): {\n";
				out << "\t\tEntryDistance: number,\n";
				out << "\t\tExits: boolean,\n";
				out << "\t\tExitPosition: Vector3?,\n";
				out << "\t\tExitDirection: Vector3?,\n";
				out << "\t\tExitLength: number?,\n";
				out << "\t\tExitWorld: string?,\n";
				out << "\t\tFarDistance: number?,\n";
				out << "\t}?\n";
			}

			out << "end\n\n";
		}

		WriteBusStatus(out, true);
		WriteScatterService(out, true);
		out << LUAU_SERVICES;
		out << LUAU_INPUT_DECLARATION;
		out << LUAU_WORLD;

		// **A table of names to types, read with `index`, rather than one
		// overload per class.** Both of these started as an intersection of
		// function types - which is how a reader would first write "one
		// signature per class name" - and the type checker refused the file
		// outright with *"Code is too complex to typecheck"* at nine of them.
		// An intersection is solved by trying every branch; a lookup is one
		// step, and it stays one step when the tree doubles.
		//
		// `keyof` narrows the argument to a name that exists, so a typo is
		// still an error at the call rather than an `Instance` handed back.
		out << "-- --- what a name resolves to --------------------------------------------\n\n";

		out << "type Services = {\n";

		// Everything in the tree, from the class table - see `ServiceClasses`
		// for why this is derived rather than listed.
		for (const ClassId id : ServiceClasses()) {
			const std::string_view name = Classes::Describe(id).Name.Text();
			out << "\t" << name << ": " << name << ",\n";
		}

		// The bus services, which are globals rather than instances and so are
		// not in the tree for the walk above to find.
		out << "\tRunService: RunService,\n";
		out << "\tMessagingService: MessagingService,\n";
		out << "\tTeleportService: TeleportService,\n";
		out << "\tContentService: ContentService,\n";
		out << "\tComputeService: ComputeService,\n";
		out << "\tUpdateCadenceService: UpdateCadenceService,\n";
		out << "\tAffordanceService: AffordanceService,\n";
		out << "\tVirtualDeviceService: VirtualDeviceService,\n";
		out << "\tAutomationService: AutomationService,\n";
		out << "\tVegetationService: VegetationService,\n";
		out << "\tScatterService: ScatterService,\n";
		out << "\tNodeGraphService: NodeGraphService,\n";
		out << "\tProceduralService: ProceduralService,\n";
		out << "\tDataSceneService: DataSceneService,\n";
		out << "\tCollectionService: CollectionService,\n";
		out << "\tMaskService: MaskService,\n";
		out << "\tHttpService: HttpService,\n";
		out << "\tWebSocketService: WebSocketService,\n";
		out << "\tCrossWorldService: CrossWorldService,\n";
		out << "\tContextActionService: ContextActionServiceType,\n";
		out << "\tSettingsService: SettingsServiceType,\n";
		out << "\tInputActionService: InputActionServiceType,\n";
		// Studio's selection, a plugin host service rather than an instance.
		out << "\tSelection: SelectionService,\n";
		out << "\tRenderPipelineService: RenderPipelineService,\n";

		// The ones that carry a live property. Globals and not instances in the
		// tree, so their types are hand-written above.
		out << "\tPhysicsService: PhysicsService,\n";
		out << "\tVRService: VRService,\n";
		out << "\tUserInputService: UserInputServiceType,\n";
		out << "\tMemoryStoreService: MemoryStoreService,\n";
		out << "\tDataStoreService: DataStoreService,\n";

		// The two that step on the tick. Both languages bind them, so they are
		// here *and* in the TypeScript map - which is the ordinary case and the
		// one the four above are the exception to.
		out << "\tTweenService: TweenService,\n";
		out << "\tDebris: Debris,\n";
		out << "}\n\n";

		out << "type CreatableInstances = {\n";
		for (const ClassId id : ConstructibleClasses()) {
			const std::string_view name = Classes::Describe(id).Name.Text();
			out << "\t" << name << ": " << name << ",\n";
		}
		out << "}\n\n";

		// **`game` is the universe, and `GetService` is a global lookup at run
		// time** - so `Services` above is exactly the globals that exist, plus
		// `Workspace`, which `RunService.cpp` special-cases because its global
		// is spelled lower case.
		//
		// **Named `DataModel`, and `self` is that name rather than `any`.** The
		// name is the run time's - `OpenGame` sets `__metatable` to the same
		// string - and it has to be written down because a generic method whose
		// `self` is `any` does not infer: `game:GetService("RunService")`
		// resolved `T` to `any` and handed back a service with no members. A
		// concrete `self` is what makes the singleton argument reach `T`.
		//
		// **An `Instance`**, so a service's `Parent` compares with it and a script
		// that climbs parents can hold it. See `script/DataModel.hpp`.
		//
		// The generic goes through a name: an extern type's members bind no type
		// parameter of their own.
		out << "type GetServiceMethod = <T>(self: DataModel, service: keyof<Services> & T) "
			   "-> index<Services, T>\n\n";
		out << "declare extern type DataModel extends Instance with\n";
		out << "\tread Workspace: Workspace\n";

		// **Which world this script is standing on**, by name. Roblox's
		// `JobId` identifies the server instance, and a world here *is* that
		// instance - see `RunService.cpp`. `Mirrors-4-worlds` is the caller:
		// `--worlds N` runs one file in every world, so without this every view
		// would be identical and a compositor that placed them in the wrong
		// order would look correct.
		out << "\tread JobId: string\n";
		// Its two halves: the place name, and the id of a reserved server.
		out << "\tread PlaceId: string\n";
		out << "\tread PrivateServerId: string\n";
		out << "\tGetService: GetServiceMethod\n";
		out << "end\n\n";
		out << "declare game: DataModel\n\n";

		// So that `Instance.new("Part")` is a `Part` rather than an `Instance`
		// an author has to cast.
		out << "declare Instance: {\n";
		out << "\tnew: <T>(className: keyof<CreatableInstances> & T, parent: Instance?) "
			   "-> index<CreatableInstances, T>,\n";
		out << "}\n";
		return out.str();
	}

	// The hand-written half of the TypeScript file.
	//
	// **`Vector3.new(...)`, not `new Vector3(...)`, and the difference was a
	// bug.** This declared `{ new(x?: number, ...): Vector3 }` - which inside an
	// object type is a *construct signature*, so the declaration said
	// `new Vector3(1, 2, 3)` while `JsBindings.cpp` provides a `new` **method**
	// and `Mirrors-1-world.ts` calls it. The file disagreed with its own
	// example. A property typed as a function is the unambiguous spelling.
	//
	// **Methods rather than operators**, because JavaScript has no operator
	// overloading: `a.add(b)` and `cf.mul(other)` are the same run-time
	// arithmetic the Luau half spells `+` and `*`.
	constexpr const char *TYPESCRIPT_PRELUDE =
		R"TS(// --- the value types -------------------------------------------------------

declare interface Vector3 {
	readonly X: number;
	readonly Y: number;
	readonly Z: number;
	readonly Magnitude: number;
	readonly Unit: Vector3;
	add(other: Vector3): Vector3;
	sub(other: Vector3): Vector3;
	mul(other: Vector3 | number): Vector3;
	div(other: Vector3 | number): Vector3;
	// `//` in Luau: each quotient floored.
	idiv(other: Vector3 | number): Vector3;
	// Unary minus, which is an operator in Luau and has no method form there.
	neg(): Vector3;
	Equals(other: Vector3): boolean;
	Abs(): Vector3;
	Ceil(): Vector3;
	Floor(): Vector3;
	Sign(): Vector3;
	Cross(other: Vector3): Vector3;
	Dot(other: Vector3): number;
	// Unsigned without an axis, signed by which side of `axis` the turn goes with one.
	Angle(other: Vector3, axis?: Vector3): number;
	FuzzyEq(other: Vector3, epsilon?: number): boolean;
	Lerp(goal: Vector3, alpha: number): Vector3;
	Max(vector: Vector3): Vector3;
	Min(vector: Vector3): Vector3;
}

declare interface Color3 {
	readonly R: number;
	readonly G: number;
	readonly B: number;
	Equals(other: Color3): boolean;
	// `[hue, saturation, value]`, each in `[0, 1]`.
	ToHSV(): [number, number, number];
	// Six lower-case hex digits, no `#`.
	ToHex(): string;
	Lerp(goal: Color3, alpha: number): Color3;
}

declare interface CFrame {
	readonly Position: Vector3;
	readonly X: number;
	readonly Y: number;
	readonly Z: number;

	// This frame's rotation at the world origin.
	readonly Rotation: CFrame;

	// The three basis columns. `XVector`/`YVector` are the same directions as
	// `RightVector`/`UpVector`; `ZVector` is the negation of `LookVector`.
	readonly RightVector: Vector3;
	readonly UpVector: Vector3;
	readonly LookVector: Vector3;
	readonly XVector: Vector3;
	readonly YVector: Vector3;
	readonly ZVector: Vector3;

	// **Methods, where Luau writes operators.** JavaScript has no operator
	// overloading, so `a.mul(b)` is the honest spelling rather than pretending
	// the language has something it does not.
	mul(other: CFrame): CFrame;
	mul(point: Vector3): Vector3;
	add(offset: Vector3): CFrame;
	sub(offset: Vector3): CFrame;

	Inverse(): CFrame;
	Orthonormalize(): CFrame;
	Lerp(goal: CFrame, alpha: number): CFrame;
	ToWorldSpace(other: CFrame): CFrame;
	ToObjectSpace(other: CFrame): CFrame;
	PointToWorldSpace(point: Vector3): Vector3;
	PointToObjectSpace(point: Vector3): Vector3;
	VectorToWorldSpace(direction: Vector3): Vector3;
	VectorToObjectSpace(direction: Vector3): Vector3;
	AngleBetween(other: CFrame): number;
	FuzzyEq(other: CFrame, epsilon?: number): boolean;

	// **Arrays, where Luau returns several values.** Same reason as the methods
	// above: JavaScript has no multiple return.
	GetComponents(): number[];
	components(): number[];
	ToEulerAnglesXYZ(): [number, number, number];
	ToEulerAnglesYXZ(): [number, number, number];
	ToOrientation(): [number, number, number];
	ToAxisAngle(): [Vector3, number];
}

declare const Vector3: {
	new: (x?: number, y?: number, z?: number) => Vector3;

	// Capitalised, because Roblox capitalises these two. The Luau half carries
	// the argument.
	FromNormalId: (normal: Enum.NormalId) => Vector3;
	FromAxis: (axis: Enum.Axis) => Vector3;

	// Lowercase, because Roblox's are. The Luau half carries the argument.
	readonly zero: Vector3;
	readonly one: Vector3;
	readonly xAxis: Vector3;
	readonly yAxis: Vector3;
	readonly zAxis: Vector3;
};

declare const Color3: {
	new: (r?: number, g?: number, b?: number) => Color3;
	// 0-255, the way an author reads a colour off a palette.
	fromRGB: (r?: number, g?: number, b?: number) => Color3;
	// Hue, saturation and value in `[0, 1]`; hue wraps.
	fromHSV: (hue: number, saturation: number, value: number) => Color3;
	// `rrggbb` or `rgb`, with or without `#`. Throws for anything else.
	fromHex: (hex: string) => Color3;
	toHSV: (color: Color3) => [number, number, number];
};

declare const CFrame: {
	new: {
		(x?: number, y?: number, z?: number): CFrame;
		(position: Vector3): CFrame;
		(x: number, y: number, z: number, qX: number, qY: number, qZ: number, qW: number): CFrame;
		(
			x: number, y: number, z: number,
			r00: number, r01: number, r02: number,
			r10: number, r11: number, r12: number,
			r20: number, r21: number, r22: number
		): CFrame;
	};

	// The identity: no turn, at the origin.
	identity: CFrame;

	// Radians, because Roblox's is radians - while `Orientation` is degrees.
	//
	// X, then Y, then Z, which is what Roblox means by `Angles` and by
	// `fromEulerAnglesXYZ`. Until v0.18 this name was bound to the Y-X-Z
	// composition, so a pasted script turned the wrong way when it named two
	// axes at once.
	Angles: (rx: number, ry: number, rz: number) => CFrame;
	fromEulerAnglesXYZ: (rx: number, ry: number, rz: number) => CFrame;

	// Y, then X, then Z. The order `BasePart.Orientation` round-trips through.
	fromEulerAnglesYXZ: (rx: number, ry: number, rz: number) => CFrame;
	fromOrientation: (rx: number, ry: number, rz: number) => CFrame;

	lookAt: (from: Vector3, to: Vector3, up?: Vector3) => CFrame;
	lookAlong: (at: Vector3, direction: Vector3, up?: Vector3) => CFrame;
	fromAxisAngle: (axis: Vector3, angle: number) => CFrame;
	fromMatrix: (position: Vector3, vX: Vector3, vY: Vector3, vZ?: Vector3) => CFrame;
	fromRotationBetweenVectors: (from: Vector3, to: Vector3) => CFrame;
};

// --- signals ---------------------------------------------------------------
//
// `Heartbeat.Connect(fn)` rather than `Heartbeat:Connect(fn)` -- the colon is
// Lua's and a JavaScript author writes the dot. Same signal, same list.

declare interface RBXScriptConnection {
	readonly Connected: boolean;
	Disconnect(): void;
}

declare interface HeartbeatSignal {
	Connect(handler: (deltaTime: number) => void): RBXScriptConnection;
	Once(handler: (deltaTime: number) => void): RBXScriptConnection;
}

declare interface ChangedSignal {
	Connect(handler: (property: string) => void): RBXScriptConnection;
	Once(handler: (property: string) => void): RBXScriptConnection;
	Equals(other: ChangedSignal): boolean;
}

// `ChangeHistoryService`'s events, answered in Studio plugins only.
declare interface HistoryWaypointSignal {
	Connect(handler: (waypoint: string) => void): RBXScriptConnection;
	Once(handler: (waypoint: string) => void): RBXScriptConnection;
}

declare interface RecordingStartedSignal {
	Connect(handler: (name: string, displayName: string) => void): RBXScriptConnection;
	Once(handler: (name: string, displayName: string) => void): RBXScriptConnection;
}

declare interface RecordingFinishedSignal {
	Connect(handler: (name: string, displayName: string, identifier: string, operation: string) => void): RBXScriptConnection;
	Once(handler: (name: string, displayName: string, identifier: string, operation: string) => void): RBXScriptConnection;
}

// What a `WebSocket` and a `WebSocketServer` say. Each fires in `Heartbeat`, in
// the order things happened. Connect the handlers in the same step that made or
// received the socket: what nobody was listening for is not kept.
declare interface WebSocketOpenedSignal {
	Connect(handler: () => void): RBXScriptConnection;
	Once(handler: () => void): RBXScriptConnection;
}

declare interface WebSocketMessageSignal {
	// A text message is a string and a binary one is an `ArrayBuffer`.
	Connect(handler: (data: string | ArrayBuffer, binary: boolean) => void): RBXScriptConnection;
	Once(handler: (data: string | ArrayBuffer, binary: boolean) => void): RBXScriptConnection;
}

declare interface WebSocketClosedSignal {
	// `clean` is whether both ends agreed to close.
	Connect(handler: (code: number, reason: string, clean: boolean) => void): RBXScriptConnection;
	Once(handler: (code: number, reason: string, clean: boolean) => void): RBXScriptConnection;
}

declare interface WebSocketErrorSignal {
	Connect(handler: (message: string) => void): RBXScriptConnection;
	Once(handler: (message: string) => void): RBXScriptConnection;
}

declare interface WebSocketClientSignal {
	Connect(handler: (client: WebSocket) => void): RBXScriptConnection;
	Once(handler: (client: WebSocket) => void): RBXScriptConnection;
}

declare interface RemoteEventSignal {
	Connect(handler: (sender: Player, ...values: any[]) => void): RBXScriptConnection;
	Once(handler: (sender: Player, ...values: any[]) => void): RBXScriptConnection;
}

declare interface RemoteClientEventSignal {
	Connect(handler: (...values: any[]) => void): RBXScriptConnection;
	Once(handler: (...values: any[]) => void): RBXScriptConnection;
}

// The instance tree's signals, matching the Luau half - undeclared until v0.13
// for the reason given there.
declare interface InstanceSignal {
	Connect(handler: (instance: Instance) => void): RBXScriptConnection;
	Once(handler: (instance: Instance) => void): RBXScriptConnection;
}

// `Player.CharacterRosterChanged`, matching the Luau half.
declare interface RosterSignal {
	Connect(handler: () => void): RBXScriptConnection;
	Once(handler: () => void): RBXScriptConnection;
}

declare interface AncestrySignal {
	Connect(handler: (instance: Instance, parent: Instance) => void): RBXScriptConnection;
	Once(handler: (instance: Instance, parent: Instance) => void): RBXScriptConnection;
}

// What an attribute may hold, which is `ecs::AttributeTypeAllowed`'s closed set.
//
// **Named at file scope rather than nested**, because TypeScript has no
// interface-scoped type alias the way the Luau half does - so the name is
// prefixed to say where it belongs rather than risking a collision with a game's
// own `Attribute`.
// --- input ------------------------------------------------------------------
//
// **`UserInputService` is declared here at last, and the history is the reason
// to say so.** `engine.d.ts` once declared it and `ContextActionService` because
// its prelude was written by mirroring Luau's, and neither global existed in
// that VM - a TypeScript file naming one typechecked and then failed. That is
// the failure `ServiceCatalogue.hpp` opens by naming, and the rule that came out
// of it is that a declaration here is a claim the catalogue has to back.
//
// It does now. `ServiceProperty` gave a live property a neutral shape, so both
// VMs install `UserInputService` from one description - `MouseBehavior` is an
// accessor here where it is a userdata's `__index` there - and
// `engine.script.servicecatalogue` asks a running VM whether every row it
// claims is reachable.
//
// **The two that were absent here are declared now**, which is what
// `ScriptCall::ReturnBoundAction` bought: `GetBoundActionInfo` and
// `GetAllBoundActionInfo` answer a record holding `Enum.KeyCode` members the
// way each language holds them - so the *fact*
// became a `BoundActionReport` and each adapter builds its own record, exactly as
// each builds its own `InputObject`.

// What a bound action's handler is handed. Roblox's `InputObject`, and the same
// five fields the Luau half offers over the same report.
declare interface InputObject {
	readonly KeyCode: Enum.KeyCode;
	readonly UserInputType: Enum.UserInputType;
	readonly UserInputState: Enum.UserInputState;

	// Pixels from the top-left of the window, with the wheel's notches in Z.
	readonly Position: Vector3;
	readonly Delta: Vector3;
}
)TS"
		// Split for the reason the first of these gives: MSVC's 16380-byte cap.
		R"TS(
// What `InputBegan`, `InputEnded` and `InputChanged` call a handler with.
//
// Its own type rather than `PropertyChangedSignal`, which passes nothing.
//
// `gameProcessedEvent` is true when the 2D interface took the pointer or keyboard
// this beat. Controller reports are not claimed by the interface and answer false.
declare interface InputSignal {
	Connect(handler: (input: InputObject, gameProcessedEvent: boolean) => void): RBXScriptConnection;
	Once(handler: (input: InputObject, gameProcessedEvent: boolean) => void): RBXScriptConnection;
}

// The window's focus edges, which Roblox calls with nothing.
declare interface WindowFocusSignal {
	Connect(handler: () => void): RBXScriptConnection;
	Once(handler: () => void): RBXScriptConnection;
}

// What `LastInputTypeChanged` calls a handler with.
declare interface LastInputTypeSignal {
	Connect(handler: (lastInputType: Enum.UserInputType) => void): RBXScriptConnection;
	Once(handler: (lastInputType: Enum.UserInputType) => void): RBXScriptConnection;
}

// What `TouchTap` calls a handler with.
declare interface TouchTapSignal {
	Connect(handler: (touchPositions: Vector2[], gameProcessedEvent: boolean) => void): RBXScriptConnection;
	Once(handler: (touchPositions: Vector2[], gameProcessedEvent: boolean) => void): RBXScriptConnection;
}

// What `TouchPinch` calls a handler with.
declare interface TouchPinchSignal {
	Connect(
		handler: (
			touchPositions: Vector2[],
			scale: number,
			velocity: number,
			state: Enum.UserInputState,
			gameProcessedEvent: boolean
		) => void
	): RBXScriptConnection;
	Once(
		handler: (
			touchPositions: Vector2[],
			scale: number,
			velocity: number,
			state: Enum.UserInputState,
			gameProcessedEvent: boolean
		) => void
	): RBXScriptConnection;
}

// What `TouchPan` calls a handler with.
declare interface TouchPanSignal {
	Connect(
		handler: (
			touchPositions: Vector2[],
			totalTranslation: Vector2,
			velocity: Vector2,
			state: Enum.UserInputState,
			gameProcessedEvent: boolean
		) => void
	): RBXScriptConnection;
	Once(
		handler: (
			touchPositions: Vector2[],
			totalTranslation: Vector2,
			velocity: Vector2,
			state: Enum.UserInputState,
			gameProcessedEvent: boolean
		) => void
	): RBXScriptConnection;
}

// What `TouchSwipe` calls a handler with.
declare interface TouchSwipeSignal {
	Connect(
		handler: (
			swipeDirection: Enum.SwipeDirection,
			numberOfTouches: number,
			gameProcessedEvent: boolean
		) => void
	): RBXScriptConnection;
	Once(
		handler: (
			swipeDirection: Enum.SwipeDirection,
			numberOfTouches: number,
			gameProcessedEvent: boolean
		) => void
	): RBXScriptConnection;
}

// What `TouchLongPress` calls a handler with.
declare interface TouchLongPressSignal {
	Connect(
		handler: (
			touchPositions: Vector2[],
			state: Enum.UserInputState,
			gameProcessedEvent: boolean
		) => void
	): RBXScriptConnection;
	Once(
		handler: (
			touchPositions: Vector2[],
			state: Enum.UserInputState,
			gameProcessedEvent: boolean
		) => void
	): RBXScriptConnection;
}

// What `TouchTapInWorld` calls a handler with.
declare interface TouchTapInWorldSignal {
	Connect(
		handler: (
			position: Vector2,
			processedByUI: boolean
		) => void
	): RBXScriptConnection;
	Once(
		handler: (
			position: Vector2,
			processedByUI: boolean
		) => void
	): RBXScriptConnection;
}

// What `TouchRotate` calls a handler with.
declare interface TouchRotateSignal {
	Connect(
		handler: (
			touchPositions: Vector2[],
			rotation: number,
			velocity: number,
			state: Enum.UserInputState,
			gameProcessedEvent: boolean
		) => void
	): RBXScriptConnection;
	Once(
		handler: (
			touchPositions: Vector2[],
			rotation: number,
			velocity: number,
			state: Enum.UserInputState,
			gameProcessedEvent: boolean
		) => void
	): RBXScriptConnection;
}

// What the gamepad connection signals call a handler with.
declare interface GamepadConnectionSignal {
	Connect(handler: (gamepad: Enum.UserInputType) => void): RBXScriptConnection;
	Once(handler: (gamepad: Enum.UserInputType) => void): RBXScriptConnection;
}

declare interface UserInputService {
	MouseBehavior: Enum.MouseBehavior;

	// Whether the pointer is drawn. Separate from `MouseBehavior` because
	// Roblox's two are; the two locking modes hide it whatever this says.
	MouseIconEnabled: boolean;

	MouseDeltaSensitivity: number;
	readonly KeyboardEnabled: boolean;
	readonly MouseEnabled: boolean;

	// Live when any mapped gamepad or raw joystick is connected.
	readonly GamepadEnabled: boolean;

	// True when the machine has a touch screen or a finger has landed.
	readonly TouchEnabled: boolean;

	// What to show prompts and controls for: the kind of device last used, among
	// the ones this machine has.
	readonly PreferredInput: Enum.PreferredInput;

	// These devices are not implemented, so their capability flags stay false.
	readonly VREnabled: boolean;
	readonly AccelerometerEnabled: boolean;
	readonly GyroscopeEnabled: boolean;

	readonly InputBegan: InputSignal;
	readonly InputEnded: InputSignal;

	// Fires for pointer motion, wheel motion, controller sticks and triggers.
	readonly InputChanged: InputSignal;
	readonly GamepadConnected: GamepadConnectionSignal;
	readonly GamepadDisconnected: GamepadConnectionSignal;

	// Everything reads as released on the frame focus is lost, and
	// `WindowFocusReleased` is delivered before those releases so a listener can
	// tell which explains which.
	readonly WindowFocused: WindowFocusSignal;
	readonly WindowFocusReleased: WindowFocusSignal;

	// Which device the player switched to, beside `GetLastInputType`'s poll.
	readonly LastInputTypeChanged: LastInputTypeSignal;

	// One finger landing, moving and lifting, as `UserInputType.Touch` in
	// window pixels. The same `InputObject` is handed over from `TouchStarted` to
	// `TouchEnded`, and by a `GuiObject`'s input signals.
	// `gameProcessedEvent` is true when the finger landed on a GUI element that
	// takes input.
	readonly TouchStarted: InputSignal;
	readonly TouchMoved: InputSignal;
	readonly TouchEnded: InputSignal;

	// A finger lifted soon after landing without travelling. `TouchTapInWorld`
	// fires for the same tap with its one position.
	readonly TouchTap: TouchTapSignal;
	readonly TouchTapInWorld: TouchTapInWorldSignal;

	// A finger held half a second where it landed, then each move until it lifts.
	readonly TouchLongPress: TouchLongPressSignal;

	// Two fingers' positions, their distance over the distance at the start,
	// how fast that changes per second, and `Begin`, `Change` or `End`.
	readonly TouchPinch: TouchPinchSignal;

	// The same two fingers turning around each other: the turn since it began, in
	// radians and clockwise, and how fast it turns per second.
	readonly TouchRotate: TouchRotateSignal;

	// The held fingers dragged: the first two's positions, how far they moved
	// together since the first landed, and pixels per second.
	readonly TouchPan: TouchPanSignal;

	// A quick drag that lifted: which way, and how many fingers.
	readonly TouchSwipe: TouchSwipeSignal;

	// Fires with nothing when the property's answer changes: `TouchEnabled` and
	// the other device flags, `PreferredInput`, or a property a script wrote.
	GetPropertyChangedSignal(property: string): PropertyChangedSignal;

	IsKeyDown(key: Enum.KeyCode): boolean;

	// False for every `Enum.UserInputType` member that is not a mouse button.
	IsMouseButtonPressed(button: Enum.UserInputType): boolean;

	GetMouseLocation(): Vector2;
	GetMouseDelta(): Vector2;
	GetKeysPressed(): Enum.KeyCode[];

	// `InputObject`s and not `EnumItem`s, which is Roblox's shape: the object
	// carries where the pointer was as well as which button it is.
	GetMouseButtonsPressed(): InputObject[];

	// `Enum.UserInputType.Keyboard` on a world nobody has touched, where Roblox
	// answers `None` - there is no such member here.
	GetLastInputType(): Enum.UserInputType;

	// The `TextBox` a person is typing into, or null. A lookup rather than a
	// tally of the focus signals: `gui::Focus` is the one door a focus change
	// goes through and `GuiServiceState::FocusedTextBox` is where it rests.
	GetFocusedTextBox(): Instance | null;

	GetConnectedGamepads(): Enum.UserInputType[];
	GetGamepadState(gamepad: Enum.UserInputType): InputObject[];
	GetSupportedGamepadKeyCodes(gamepad: Enum.UserInputType): Enum.KeyCode[];
	IsGamepadButtonDown(gamepad: Enum.UserInputType, button: Enum.KeyCode): boolean;
}

// What `UserInputService` deliberately does not have, and it is the half a
// migrating author needs most: no cursor image in `render` and no
// keyboard-layout query below L12. `MouseIcon` and `GetStringForKeyCode` are
// absent rather than present and useless.
// `TextBoxFocused` and its twin are absent for a different reason: the fact
// exists and reaches a script as `textBox.Focused`, and a world-subject row
// firing about an instance would put the two input pumps in each other's work.
// `script/src/UserInputService.cpp` names each one and what closing it would
// take.

// One collision group's properties, as `PhysicsService` hands them back. A
// record and not a live object: read it again to see a later change.
declare interface CollisionGroup {
	Name: string;
	// Every group this one collides with, itself included when it does.
	CollidesWith: string[];
}

// How two surfaces agree on one coefficient. The surface with the higher
// priority decides, and between equal priorities the one whose name sorts first.
declare type CombineMode = "GeometricMean" | "Average" | "Minimum" | "Maximum" | "Multiply";

// What a part made of something feels like.
declare interface Surface {
	Name?: string;
	// Grip while sliding, from 0 to 100, and grip while at rest, which is the
	// same unless set.
	Friction?: number;
	StaticFriction?: number;
	// How much of an impact comes back, from 0 to 1.
	Restitution?: number;
	// What slows a rolling ball, in metres, from 0 to 10.
	RollingResistance?: number;
	FrictionCombine?: CombineMode;
	FrictionPriority?: number;
	RestitutionCombine?: CombineMode;
	RestitutionPriority?: number;
	RollingResistanceCombine?: CombineMode;
	RollingResistancePriority?: number;
	// The speed a conveyor gives what lies on it, in the part's own axes.
	SurfaceVelocity?: Vector3;
}

// What happens between two names, in place of what their surfaces say.
declare interface ContactRule {
	// Whether the names are surfaces or collision groups. `Material` unless set.
	Match?: "Material" | "CollisionGroup";
	// Left out, the rule is for `Second` against everything.
	First?: string;
	Second: string;
	Friction?: number;
	Restitution?: number;
	// False lets the two pass through each other. True unless set.
	Enabled?: boolean;
	// `Second` is a platform that `First` passes from below and lands on from
	// above, seen along the platform's own up axis.
	OneWay?: boolean;
}

// Which news a part makes about what it touches.
declare interface ContactEvents {
	// True unless set.
	Began?: boolean;
	Ended?: boolean;
	// One report every step while the two touch. False unless set.
	Persisted?: boolean;
	// The push, in newton seconds, that fires `ContactImpact`. Zero fires none.
	ImpulseThreshold?: number;
}

// One contact. The normal points from `Part0` to `Part1`, and the velocity is
// that of `Part1` as seen from `Part0` before the step. `ContactEnded` has no
// `Position`, `Normal`, `RelativeVelocity` or impulses, and either part may be
// gone.
declare interface Contact {
	Part0: Instance;
	Part1: Instance;
	// One of the two is a trigger, so nothing was pushed.
	Overlap: boolean;
	Material0: string;
	Material1: string;
	Position?: Vector3;
	Normal?: Vector3;
	RelativeVelocity?: Vector3;
	NormalImpulse?: number;
	TangentImpulse?: number;
}

declare interface ContactSignal {
	Connect(handler: (contact: Contact) => void): RBXScriptConnection;
	Once(handler: (contact: Contact) => void): RBXScriptConnection;
}

// A part struck past its `BreakImpulse`. `Direction` is the way the push went,
// `Impulse` is in newton seconds, `Speed` is how fast the two met and `Energy` is
// what that motion held, in joules. A part that is gone is undefined.
declare interface PartStruck {
	Part?: Instance;
	Other?: Instance;
	Tick: number;
	Position: Vector3;
	Direction: Vector3;
	Impulse: number;
	Speed: number;
	Energy: number;
}

// A part that carried `Force` newtons for `Seconds`.
declare interface PartStressed {
	Part?: Instance;
	Tick: number;
	Force: number;
	Seconds: number;
}

// What a constraint was carrying when it broke.
declare interface ConstraintBroke {
	Constraint?: Instance;
	Part0?: Instance;
	Part1?: Instance;
	Tick: number;
	Force: number;
	Torque: number;
}

declare interface DestructionLimits {
	PiecesPerTick?: number;
	FallenPieces?: number;
	GroupPieces?: number;
	GroupLinks?: number;
}

declare interface PhysicsSignal<News> {
	Connect(handler: (news: News) => void): RBXScriptConnection;
	Once(handler: (news: News) => void): RBXScriptConnection;
}

// This world's collision groups, at most 32, its surfaces and its contact rules.
// The server sets them: a method that writes them throws on a client, for an
// unknown group and for a full table.
declare interface PhysicsService {
	// How many groups are registered, at least one: `Default` always exists.
	readonly CollisionGroupCount: number;

	// The named group, or null when nothing registered it.
	GetCollisionGroup(name: string): CollisionGroup | null;

	// Every group, `Default` first.
	GetCollisionGroups(): CollisionGroup[];

	// Adds a group that collides with every other. Does nothing when it exists.
	RegisterCollisionGroup(name: string): void;

	// Removes a group and moves its parts to `Default`.
	UnregisterCollisionGroup(name: string): void;

	// Gives a group another name. Its parts stay in it.
	RenameCollisionGroup(from: string, to: string): void;

	// Sets whether two groups collide. The same name twice sets whether a group
	// collides with itself.
	CollisionGroupSetCollidable(first: string, second: string, collidable: boolean): void;

	// Whether two groups collide.
	CollisionGroupsAreCollidable(first: string, second: string): boolean;

	// Makes or replaces what a surface name feels like. A part gets it from
	// `Material` or `SurfaceName`. What the record leaves out takes the default.
	SetSurface(name: string, surface: Surface): void;

	// Removes a surface. Parts that name it feel like a part nobody set.
	// Returns whether there was one.
	RemoveSurface(name: string): boolean;

	// A surface with every field filled in, or null.
	GetSurface(name: string): Surface | null;
	GetSurfaces(): Surface[];

	// Makes or replaces the rule between two names. It wins over both surfaces.
	SetContactRule(rule: ContactRule): void;

	// Removes the rule with the same `Match`, `First` and `Second`. Returns
	// whether there was one.
	RemoveContactRule(rule: ContactRule): boolean;
	GetContactRules(): ContactRule[];

	// Keeps two parts apart whatever their groups say, such as a projectile and
	// its owner, or lets them meet again. The pair is forgotten when either part
	// is destroyed.
	SetPartsCollidable(first: Instance, second: Instance, collidable: boolean): void;

	// Whether every filter lets two parts meet.
	PartsAreCollidable(first: Instance, second: Instance): boolean;

	// Which filter decides about two parts, in words.
	GetPairFilter(first: Instance, second: Instance): string;

	// Which contact news a part makes. Either part of a pair can silence its
	// beginnings and endings, `Touched` and `TouchEnded` with them, and either
	// can ask for the rest.
	SetContactEvents(part: Instance, events: ContactEvents): void;
	GetContactEvents(part: Instance): ContactEvents;

	// Whether camera and aim queries go through a part.
	SetQueryPassThrough(part: Instance, purposes: { Camera?: boolean; Aim?: boolean }): void;
	GetQueryPassThrough(part: Instance): { Camera: boolean; Aim: boolean };

	// Two parts began to touch, stopped, still touch, or met harder than a
	// part's `ImpulseThreshold`. Fired at the barrier after the step.
	readonly ContactBegan: ContactSignal;
	readonly ContactEnded: ContactSignal;
	readonly ContactPersisted: ContactSignal;
	readonly ContactImpact: ContactSignal;

	// A part with a `BreakImpulse` was struck past it, or one with a `BreakStress`
	// carried it for its `BreakStressTime`. Fired once, after its `BreakGroup`,
	// if it has one with `AutoBreak`, let it go.
	readonly PartStruck: PhysicsSignal<PartStruck>;
	readonly PartStressed: PhysicsSignal<PartStressed>;
	// A constraint went past its `BreakForce` or `BreakTorque`.
	readonly ConstraintBroke: PhysicsSignal<ConstraintBroke>;

	// How many pieces this world's BreakGroups let go in one tick and hold fallen
	// at once, and how large one may be. A field left out keeps what it was.
	SetDestructionLimits(limits: DestructionLimits): void;
	GetDestructionLimits(): DestructionLimits;
}

// What `UserCFrameChanged` calls a handler with.
declare interface UserCFrameSignal {
	Connect(handler: (userCFrame: Enum.UserCFrame, value: CFrame) => void): RBXScriptConnection;
	Once(handler: (userCFrame: Enum.UserCFrame, value: CFrame) => void): RBXScriptConnection;
}

// A headset's presence and its tracked head and hands, emulated by Studio's
// device emulator or read from a runtime. Poses are in tracking space with
// the neutral head at the origin.
declare interface VRService {
	// Whether a headset is present and tracking.
	readonly VREnabled: boolean;

	// The tracked pose, or the identity when it is not tracked.
	GetUserCFrame(userCFrame: Enum.UserCFrame): CFrame;

	// Whether this point is tracked now.
	GetUserCFrameEnabled(userCFrame: Enum.UserCFrame): boolean;

	// Makes where the head is looking the new forward.
	RecenterUserHeadCFrame(): void;

	// A tracked point moved: which one, and its new pose.
	readonly UserCFrameChanged: UserCFrameSignal;
}

declare type EngineAttribute =
	| boolean
	| number
	| string
	| Vector3
	| Color3
	| CFrame
	| Vector2
	| UDim
	| UDim2
	| Rect
	| NumberRange
	| NumberSequence
	| ColorSequence
	| EnumItem;

declare interface PropertyChangedSignal {
	Connect(handler: () => void): RBXScriptConnection;
	Once(handler: () => void): RBXScriptConnection;
	Equals(other: PropertyChangedSignal): boolean;
}

// The 2D tree's input, in three shapes because the arguments differ. See the
// Luau half for why `GuiSignal` takes none.
declare interface GuiSignal {
	Connect(handler: () => void): RBXScriptConnection;
	Once(handler: () => void): RBXScriptConnection;
	Equals(other: GuiSignal): boolean;
}

declare interface InputObjectSignal {
	Connect(handler: (input: InputObject) => void): RBXScriptConnection;
	Once(handler: (input: InputObject) => void): RBXScriptConnection;
	Equals(other: InputObjectSignal): boolean;
}

// `(x, y)` in canvas pixels, which is Roblox's signature exactly.
declare interface PointerSignal {
	Connect(handler: (x: number, y: number) => void): RBXScriptConnection;
	Once(handler: (x: number, y: number) => void): RBXScriptConnection;
	Equals(other: PointerSignal): boolean;
}

// `uiDragDetector.DragStart`, `.DragContinue` and `.DragEnd`. Four numbers:
// where the pointer is, then how far the gesture has come. The Luau half says
// why there is no input object.
declare interface DragSignal {
	Connect(handler: (x: number, y: number, dx: number, dy: number) => void): RBXScriptConnection;
	Once(handler: (x: number, y: number, dx: number, dy: number) => void): RBXScriptConnection;
	Equals(other: DragSignal): boolean;
}

// `textBox.Focused`. Its own name rather than `GuiSignal` for the reason the
// Luau half gives: the two are structurally identical and this one is about the
// keyboard.
declare interface FocusSignal {
	Connect(handler: () => void): RBXScriptConnection;
	Once(handler: () => void): RBXScriptConnection;
	Equals(other: FocusSignal): boolean;
}

// `textBox.FocusLost`, with one of Roblox's two arguments. See the Luau half for
// why the `InputObject` is not the second, and for what `enterPressed`
// distinguishes.
declare interface FocusLostSignal {
	Connect(handler: (enterPressed: boolean) => void): RBXScriptConnection;
	Once(handler: (enterPressed: boolean) => void): RBXScriptConnection;
	Equals(other: FocusLostSignal): boolean;
}

// `nodeCanvas.InsertRequested`. See the Luau half for the arguments.
declare interface NodeInsertSignal {
	Connect(handler: (x: number, y: number, screenX: number, screenY: number, port: NodeCanvasPort | undefined, link: NodeCanvasLink | undefined) => void): RBXScriptConnection;
	Once(handler: (x: number, y: number, screenX: number, screenY: number, port: NodeCanvasPort | undefined, link: NodeCanvasLink | undefined) => void): RBXScriptConnection;
	Equals(other: NodeInsertSignal): boolean;
}

// --- queries ---------------------------------------------------------------

// The filter every world query takes. What each member leaves out is decided
// before any exact shape is tested.
declare interface RaycastParams {
	// Finds only what this group collides with. Throws for a group nobody
	// registered.
	CollisionGroup: string;

	// The most parts an overlap or a cast reports, at most 65536. `Raycast` and
	// the casts that answer with one hit ignore it.
	MaxParts: number;

	// `Exclude` passes through the listed instances and everything under them.
	// `Include` finds only those.
	FilterType: "Exclude" | "Include";
	FilterDescendantsInstances: Instance[];

	// What to do with parts whose `CanCollide` is false.
	Triggers: "Include" | "Exclude" | "Only";

	// What the answer is for. A camera or an aim passes through parts marked
	// with `PhysicsService:SetQueryPassThrough`. Movement passes through
	// one-way surfaces that its direction may pass.
	Purpose: "Any" | "Movement" | "Camera" | "Aim";

	// Whether the last query asked with this found more than it reported.
	readonly Truncated: boolean;
}

declare const RaycastParams: {
	new: () => RaycastParams;
};

// Where a query met a part. `Distance` is along the motion, and for
// `GetClosestPoint` it is how far the surface is, negative inside.
declare interface RaycastResult {
	readonly Instance: Instance;
	readonly Position: Vector3;
	readonly Normal: Vector3;
	readonly Distance: number;

	// The part's surface name: what it feels like, not what it looks like.
	readonly Material: string;

	// The query began inside the part, so `Distance` is zero.
	readonly StartsInside: boolean;
}

// The water over or under a place. Heights are world Y; `RestHeight` leaves the
// waves out, and `Depth` is from there to the bed. `Rapids` is 0 calm to 1 white.
declare interface WaterSample {
	readonly Body: Instance;
	readonly Height: number;
	readonly RestHeight: number;
	readonly Depth: number;
	readonly Normal: Vector3;
	readonly Velocity: Vector3;
	readonly Rapids: number;
}

// One hit of a `PhysicalParticleField`'s particle, matching the Luau half.
declare interface ParticleCollisionHit {
	readonly Instance?: Instance;
	readonly Field: Instance;
	readonly Position: Vector3;
	readonly Direction: Vector3;
	readonly Velocity: Vector3;
	readonly Normal: Vector3;
	readonly Speed: number;
	readonly Age: number;
	readonly ParticleId: number;
	readonly ParticleComponents: { readonly Radius: number; readonly Color: Color3; readonly Response: string };
}

// `field.OnParticleCollision`.
declare interface ParticleCollisionSignal {
	Connect(handler: (hit: ParticleCollisionHit) => void): RBXScriptConnection;
	Once(handler: (hit: ParticleCollisionHit) => void): RBXScriptConnection;
}

)TS";

	// The rest of the datatype vocabulary.
	//
	// **Two of these carry less than the Luau half, and none of it is an
	// omission here.** `JsDatatypes.cpp` installs what is listed below and
	// nothing more:
	//
	//   - `UDim2` has no `Width`/`Height` aliases and no arithmetic;
	//   - `Ray` has no `Unit`.
	//
	// Each of those is a gap in the JavaScript binding rather than in this file,
	// and writing them down is what makes the gap visible instead of a run-time
	// `undefined`.
	constexpr const char *TYPESCRIPT_DATATYPES =
		R"TS(// --- the datatype vocabulary ----------------------------------------------

declare interface Vector2 {
	readonly X: number;
	readonly Y: number;
	readonly Magnitude: number;
	readonly Unit: Vector2;
	add(other: Vector2): Vector2;
	sub(other: Vector2): Vector2;
	mul(other: Vector2 | number): Vector2;
	div(other: number): Vector2;
	Dot(other: Vector2): number;
	Lerp(goal: Vector2, alpha: number): Vector2;
	Equals(other: Vector2): boolean;
}

declare const Vector2: {
	new: (x?: number, y?: number) => Vector2;
	readonly zero: Vector2;
	readonly one: Vector2;
	readonly xAxis: Vector2;
	readonly yAxis: Vector2;
};

declare interface UDim {
	readonly Scale: number;
	readonly Offset: number;
}

declare const UDim: {
	new: (scale?: number, offset?: number) => UDim;
};

declare interface UDim2 {
	readonly X: UDim;
	readonly Y: UDim;
	Lerp(goal: UDim2, alpha: number): UDim2;
}

declare const UDim2: {
	new: {
		(xScale?: number, xOffset?: number, yScale?: number, yOffset?: number): UDim2;
		(x: UDim, y: UDim): UDim2;
	};
	// Four numbers where two are zero is noise an author stops reading.
	fromScale: (x?: number, y?: number) => UDim2;
	fromOffset: (x?: number, y?: number) => UDim2;
};

declare interface Rect {
	readonly Min: Vector2;
	readonly Max: Vector2;
	readonly Width: number;
	readonly Height: number;
}

declare const Rect: {
	new: {
		(min: Vector2, max: Vector2): Rect;
		(minX?: number, minY?: number, maxX?: number, maxY?: number): Rect;
	};
};

declare interface Region3 {
	readonly CFrame: CFrame;
	readonly Size: Vector3;
}

declare const Region3: {
	new: (min: Vector3, max: Vector3) => Region3;
};

declare interface NumberRange {
	readonly Min: number;
	readonly Max: number;
}

declare const NumberRange: {
	// One argument is the degenerate range, which is Roblox's shape.
	new: (min: number, max?: number) => NumberRange;
};

// The stops. See the Luau half for why these arrived at v0.10.
declare interface NumberSequenceKeypoint {
	readonly Time: number;
	readonly Value: number;
	readonly Envelope: number;
}

declare const NumberSequenceKeypoint: {
	new: (time: number, value: number, envelope?: number) => NumberSequenceKeypoint;
};

declare interface ColorSequenceKeypoint {
	readonly Time: number;
	readonly Value: Color3;
}

declare const ColorSequenceKeypoint: {
	new: (time: number, value: Color3) => ColorSequenceKeypoint;
};

declare interface NumberSequence {
	readonly Keypoints: readonly NumberSequenceKeypoint[];
	Evaluate(time: number): number;
}

declare const NumberSequence: {
	new: {
		(value: number): NumberSequence;
		(from: number, to: number): NumberSequence;
		// Either form. `[time, value, envelope]` is the table one; the Luau half
		// says the same thing in its own syntax.
		(keypoints: (NumberSequenceKeypoint | [number, number] | [number, number, number])[]):
			NumberSequence;
	};
};

declare interface ColorSequence {
	readonly Keypoints: readonly ColorSequenceKeypoint[];
	Evaluate(time: number): Color3;
}

declare const ColorSequence: {
	new: {
		(value: Color3): ColorSequence;
		(from: Color3, to: Color3): ColorSequence;
		(keypoints: (ColorSequenceKeypoint | [number, Color3])[]): ColorSequence;
	};
};

declare interface TweenInfo {
	readonly Time: number;
	readonly EasingStyle: Enum.EasingStyle;
	readonly EasingDirection: Enum.EasingDirection;
	readonly DelayTime: number;
	readonly RepeatCount: number;
	readonly Reverses: boolean;
	Evaluate(time: number): number;
}

declare const TweenInfo: {
	new: (
		time?: number,
		style?: Enum.EasingStyle,
		direction?: Enum.EasingDirection,
		repeatCount?: number,
		reverses?: boolean,
		delayTime?: number
	) => TweenInfo;
};

// The direction is normalised on the way in, so the length an author passed is
// not silently kept.
declare interface Ray {
	readonly Origin: Vector3;
	readonly Direction: Vector3;
	PointAt(distance: number): Vector3;
}

declare const Ray: {
	new: (origin: Vector3, direction: Vector3) => Ray;
};

// Indexed rather than streamed underneath: the seed is a salt and the draw
// number is an index, so a script's sequence is a pure function of its seed and
// how many values it has taken. Two runs agree and a recording replays.
declare interface Random {
	NextNumber(min?: number, max?: number): number;
	// As many calls of `NextNumber()` in one: `count` 32-bit floats from 0 to 1.
	// A million at most.
	NextNumbers(count: number): ArrayBuffer;
	// Inclusive of both ends, which is Roblox's contract.
	NextInteger(min: number, max: number): number;
	NextUnitVector2(): Vector2;
	NextUnitVector3(): Vector3;
}

declare const Random: {
	new: (seed?: number) => Random;
};

// A curve through up to 128 points, as the Luau declaration describes.
declare interface Spline {
	readonly Kind: EnumItem;
	readonly Closed: boolean;
	readonly Points: Vector3[];
	readonly Length: number;
	readonly SegmentCount: number;
	Position(t: number): Vector3;
	Tangent(t: number): Vector3;
	FrameAt(t: number, up?: Vector3): CFrame;
	PositionAtDistance(distance: number): Vector3;
	ParameterAtDistance(distance: number): number;
	DistanceAtParameter(t: number): number;
	ClosestParameter(point: Vector3): number;
	Sample(count: number): Vector3[];
	// Same kind, closure and points.
	Equals(other: Spline): boolean;
}

declare const Spline: {
	new: (points: Vector3[], kind?: EnumItem | "Linear" | "CatmullRom" | "Bezier" | "BSpline", closed?: boolean) => Spline;
};

declare interface Scope {
	Add(resource: unknown): this;
	AddBulk(resources: unknown[]): this;
	AddBulk(...resources: unknown[]): this;
	Remove(resource: unknown): boolean;
	Clean(): boolean;
	Destroy(): boolean;
	IsAlive(): boolean;
	Count(): number;
	SetErrorHandler(handler: (message: string) => void): this;
}

declare const Scope: {
	new: () => Scope;
};

// A moment in UTC, held to the millisecond, with Roblox's members. `valueOf`
// is its milliseconds, so `<` and `>` compare two of them; `Equals` is `==`.
// Every date here replays: `now` is the world's anchored real time plus its
// simulated time. Formats are en-us whatever locale is named.
declare interface DateTimeParts {
	Year: number;
	Month: number;
	Day: number;
	Hour: number;
	Minute: number;
	Second: number;
	Millisecond: number;
}

declare interface DateTime {
	readonly UnixTimestamp: number;
	readonly UnixTimestampMillis: number;
	ToUniversalTime(): DateTimeParts;
	ToLocalTime(): DateTimeParts;
	ToIsoDate(): string;
	FormatUniversalTime(format: string, locale: string): string;
	FormatLocalTime(format: string, locale: string): string;
	Equals(other: DateTime): boolean;
	valueOf(): number;
}

declare const DateTime: {
	now: () => DateTime;
	// This engine's sugar for `now`.
	GetUTCNow: () => DateTime;
	// This world's simulated seconds as a date in 1970.
	fromSimulated: () => DateTime;
	fromUnixTimestamp: (seconds: number) => DateTime;
	fromUnixTimestampMillis: (milliseconds: number) => DateTime;
	fromUniversalTime: (
		year?: number, month?: number, day?: number, hour?: number, minute?: number,
		second?: number, millisecond?: number
	) => DateTime;
	fromLocalTime: (
		year?: number, month?: number, day?: number, hour?: number, minute?: number,
		second?: number, millisecond?: number
	) => DateTime;
	// `undefined` on text that is not an ISO 8601 date.
	fromIsoDate: (iso: string) => DateTime | undefined;
};

declare interface OsDateTable {
	year: number;
	month: number;
	day: number;
	hour?: number;
	min?: number;
	sec?: number;
	wday?: number;
	yday?: number;
	isdst?: boolean;
}

// Luau's `os`, over the same anchored clock as `DateTime`. `clock` is a real
// timer sampled once per tick, so every script in one tick reads one value.
declare const os: {
	clock: () => number;
	time: (date?: OsDateTable) => number;
	date: (format?: string, time?: number) => string | OsDateTable;
	difftime: (later: number, earlier?: number) => number;
};

// One line of a `Traceback`. `Kind` is "Frame" for a function that was running,
// "Label" for a `debug.addlabel` mark in the frame above it, "Start" and "Stop"
// around what `insert` put in, and "Gap" for lines left out of a deep one.
// `Line` is 0 where it is not known, and `Depth` counts the blocks around it.
declare interface TracebackStep {
	readonly Kind: "Frame" | "Label" | "Start" | "Stop" | "Gap";
	readonly Source: string;
	readonly Line: number;
	readonly Name: string;
	readonly Thread: string;
	readonly Depth: number;
}

// What `debug.traceback` returns: a message and the steps under it, innermost
// first. It has every method of a string, and `+`, a template and `String()` read
// it as its text; `typeof` and `===` need `String()` first. Iterating it walks a
// copy of the steps.
declare interface Traceback extends Omit<String, typeof Symbol.iterator> {
	readonly Message: string | null;
	readonly Steps: readonly TracebackStep[];
	// Copies `other` in below the calling function's own frame, or at the end when
	// this holds no such frame. `at` names a label or a step number, from one, to
	// put it below instead. `start` and `stop` copy only what lies between those
	// two labels of `other`. Returns the same traceback.
	insert(other: Traceback, at?: string | number | null, start?: string | null, stop?: string | null): Traceback;
	toJSON(): string;
	[Symbol.iterator](): IterableIterator<TracebackStep>;
}

// Joins tracebacks: `traceback.insert(target, other)` is `target.insert(other)`.
declare const traceback: {
	insert: (
		target: Traceback,
		other: Traceback,
		at?: string | number | null,
		start?: string | null,
		stop?: string | null
	) => Traceback;
};

// `traceback` is the message and the caller's stack. `addlabel` marks the current
// line of the calling function in every later `debug.traceback`, until that call
// returns; the same name moves the mark, and `Error.stack` does not show it. A
// profile label opens a span in the frame graph, and the end of the callback
// closes any left open. Luau's `debug.info` has no form here.
declare const debug: {
	traceback: (message?: string | Traceback | null, level?: number) => Traceback;
	addlabel: (name: string) => void;
	profilebegin: (label: string) => void;
	profileend: () => void;
};

// PNG bytes to and from 8-bit straight alpha RGBA, top row first, as bytes, a
// flat array of numbers, or rows rows[y][x] = [r, g, b, a?]. level is the
// deflate level, 0 to 9 (default 6). Bytes the codec refuses throw.
declare const Png: {
	readonly Encode: (pixels: MeshStream, width: number, height: number, level?: number) => ArrayBuffer;
	readonly Decode: (png: MeshStream) => { Pixels: ArrayBuffer; Width: number; Height: number };
	readonly FromArray: (values: number[], width: number, height: number, level?: number) => ArrayBuffer;
	readonly ToArray: (png: MeshStream) => { Pixels: number[]; Width: number; Height: number };
	readonly FromArray2D: (rows: number[][][], level?: number) => ArrayBuffer;
	readonly ToArray2D: (png: MeshStream) => number[][][];
};

)TS";

	// The TypeScript globals, emitted after the class tree they reach.
	//
	// **`RunService` carries `Heartbeat` and `RenderStepped` here, and that is
	// not an omission in this file.** `JsBindings.cpp` builds the service out of one
	// property; `IsServer`, `IsClient`, `IsStudio` and `IsReplica` exist on the
	// Luau side only. Declaring them anyway would turn a missing binding into a
	// run-time `undefined is not a function` instead of a red squiggle.
	//
	// A store call suspends on a promise rather than on a coroutine, and the
	// reply arrives as one object because a promise resolves with a single
	// value. That is the same `(value, status, version)` the Luau side returns.
	constexpr const char *TYPESCRIPT_SERVICES =
		R"TS(declare interface StoreReply {
	readonly Value: unknown;
	readonly Status: BusStatus;
	readonly Version: number;
}

declare interface MessagingService {
	PublishAsync(topic: string, message: unknown): Promise<StoreReply>;
	SubscribeAsync(topic: string, handler: (message: unknown) => void): void;
}

declare interface TeleportService {
	/** A correlated authority result, delivered at the next client script beat. */
	readonly TeleportResult: TeleportResultSignal;

	/** A teleport did not happen; the player is still here. `options` is the call's, for a retry. */
	readonly TeleportInitFailed: TeleportInitFailedSignal;

	/** This client's player got here by teleport. Fires once, for a late handler too. */
	readonly LocalPlayerArrivedFromTeleport: TeleportArrivedSignal;

	// The ProcessReceipt-style authority hook. Only `Processed` permits the
	// server to move the assigned player; `Message` travels back to the client.
	TeleportRequested: ((request: {
		Player: Instance;
		Place: string;
		Data: unknown;
		SpawnName: string;
		ServerInstanceId: string;
	}) => {
		Decision: Enum.TeleportRequestDecision;
		Message?: string;
	}) | null;

	/** Moves one player. On a client the player defaults to `LocalPlayer` and the server decides. */
	Teleport(place: string, player?: Instance | null, data?: unknown, loadingGui?: Instance | null): void;

	/** Moves 1 to 50 players to one server, together or not at all. Server only. */
	TeleportAsync(place: string, players: Instance[], options?: TeleportOptions | null): {
		PrivateServerId: string;
		ReservedServerAccessCode: string;
	};

	/** Moves a party to one server and returns that server's `game.JobId`. */
	TeleportPartyAsync(place: string, players: Instance[], data?: unknown, loadingGui?: Instance | null): string;

	/** Moves one player to the server whose `game.JobId` is `instanceId`. */
	TeleportToPlaceInstance(
		place: string, instanceId: string, player?: Instance | null, spawnName?: string | null,
		data?: unknown, loadingGui?: Instance | null
	): void;

	/** Moves a group to the reserved server `accessCode` admits to. */
	TeleportToPrivateServer(
		place: string, accessCode: string, players: Instance[], spawnName?: string | null,
		data?: unknown, loadingGui?: Instance | null
	): void;

	/** Moves one player to the `SpawnLocation` of that name in another place. */
	TeleportToSpawnByName(
		place: string, spawnName: string, player?: Instance | null, data?: unknown, loadingGui?: Instance | null
	): void;

	/** `[accessCode, privateServerId]` of a new private server, which starts on first use. */
	ReserveServerAsync(place: string): [string, string];
	ReserveServer(place: string): [string, string];

	/** The data this client's player arrived with, or null. */
	GetLocalPlayerTeleportData(): unknown;

	SetTeleportGui(gui: Instance | null): void;
	GetArrivingTeleportGui(): Instance | null;

	/** Values this client keeps across every teleport until it quits. */
	SetTeleportSetting(name: string, value: unknown): void;
	GetTeleportSetting(name: string): unknown;
}

declare interface TeleportResultSignal {
	Connect(handler: (id: number, decision: Enum.TeleportRequestDecision, message: string) => void): RBXScriptConnection;
	Once(handler: (id: number, decision: Enum.TeleportRequestDecision, message: string) => void): RBXScriptConnection;
}

declare interface TeleportInitFailedSignal {
	Connect(handler: (player: Instance, result: Enum.TeleportResult, message: string, place: string, options: TeleportOptions | null) => void): RBXScriptConnection;
	Once(handler: (player: Instance, result: Enum.TeleportResult, message: string, place: string, options: TeleportOptions | null) => void): RBXScriptConnection;
}

declare interface TeleportArrivedSignal {
	Connect(handler: (loadingGui: Instance | null, data: unknown) => void): RBXScriptConnection;
	Once(handler: (loadingGui: Instance | null, data: unknown) => void): RBXScriptConnection;
}

/** `Player.OnTeleport`, on the server and on that player's own client. */
declare interface PlayerTeleportSignal {
	Connect(handler: (state: Enum.TeleportState, place: string, spawnName: string) => void): RBXScriptConnection;
	Once(handler: (state: Enum.TeleportState, place: string, spawnName: string) => void): RBXScriptConnection;
}

declare interface MemoryStoreService {
	GetAsync(key: string): Promise<StoreReply>;
	SetAsync(key: string, value: unknown): Promise<StoreReply>;
	UpdateAsync(key: string, version: number, value: unknown): Promise<StoreReply>;
	RemoveAsync(key: string): Promise<StoreReply>;
}

declare interface DataStoreService {
	GetAsync(key: string): Promise<StoreReply>;
	SetAsync(key: string, value: unknown): Promise<StoreReply>;
	RemoveAsync(key: string): Promise<StoreReply>;
}

// Copied accepted weather values in the named physical units. Tick and Epoch are exact decimal
// uint64 text. Mutating this dictionary never changes the atmosphere.
declare interface WeatherSample {
	Layer: string;
	Mode: "Procedural" | "Stateful";
	Tick: string;
	Epoch: string;
	DefinitionRevision: number;
	CondensateKilogramsPerCubicMetre: number;
	VapourKilogramsPerKilogram: number;
	TemperatureCelsius: number;
	PressureHectopascals: number;
	WindMetresPerSecond: Vector3;
	IceFraction: number;
	LiquidMillimetresPerHour: number;
	SnowMillimetresPerHour: number;
	HailMillimetresPerHour: number;
	MeltingFraction: number;
	HailDiameterMetres: number;
	EvaporatedFraction: number;
	SpawnSeed: number;
	FogExtinctionPerMetre: number;
	ChargeSeparation: number;
	HailGrowth: number;
	Debris: number;
	DamagePotential: number;
}

/** `MotionDatabase.BuildFromClips` options. `Looped` names the clips that repeat. */
declare interface MotionBuildOptions {
	Looped?: string[];
	SampleRate?: number;
	TrajectoryPositionWeight?: number;
	TrajectoryDirectionWeight?: number;
	FootPositionWeight?: number;
	FootVelocityWeight?: number;
	HipVelocityWeight?: number;
	ContactWeight?: number;
	EndingWeight?: number;
	LeftFoot?: string;
	RightFoot?: string;
	Hips?: string;
	LeftContact?: string;
	RightContact?: string;
}

/** What a MotionMatcher's last search did, for a readout. */
declare interface MotionMatchInfo {
	Clip: string;
	Time: number;
	Cost: number;
	Searches: number;
	Compared: number;
	Changes: number;
	Speed: number;
	/** The planned velocity now, on its way to the desired one. */
	Velocity: Vector3;
}

// One tornado's own air at a position, at its layer's presented time. Influence is the share of the
// air the layer gives up to it there.
declare interface WeatherVortexSample {
	ElapsedSeconds: number;
	CentreMetres: Vector3;
	Energy: number;
	WindMetresPerSecond: Vector3;
	PressureDeficitHectopascals: number;
	Condensation: number;
	Debris: number;
	DamagePotential: number;
	Influence: number;
}

declare interface RunService {
	readonly Heartbeat: HeartbeatSignal;
	/** Once per presented frame on a client, with the frame's seconds. */
	readonly RenderStepped: HeartbeatSignal;
	IsServer(): boolean;
	IsClient(): boolean;
	IsStudio(): boolean;
	IsReplica(): boolean;
	/** Runs `fn(delta)` once per presented frame on a client, lowest priority first, before `RenderStepped`. */
	BindToRenderStep(name: string, priority: number | Enum.RenderPriority, fn: (delta: number) => void): void;
	UnbindFromRenderStep(name: string): void;
}

// One channel's arrivals, handed back by `OpenChannel`. `(message,
// fromWorldName)`: the sender's name is second because answering is the point,
// and the receiver already named the channel.
declare interface CrossWorldSignal {
	Connect(handler: (message: unknown, fromWorld: string) => void): RBXScriptConnection;
	Once(handler: (message: unknown, fromWorld: string) => void): RBXScriptConnection;
}

// The addressed route out of a world, where `MessagingService` is the fan-out.
// One channel on one world, so two subsystems talking between the same pair of
// worlds do not read each other's traffic. There is deliberately no
// `GetWorlds`: a world's storage cannot see its siblings, and `SendAsync`
// answering `NoSuchWorld` is the honest half of the same question.
declare interface CrossWorldService {
	// Listens on a named channel and hands back that channel's signal. Takes
	// effect at the next barrier, so a message sent in the same tick is refused.
	// Throws when this world is over its bus budget for the tick.
	OpenChannel(channel: string): CrossWorldSignal;

	// Stops delivery. Handlers already connected are left alone, so reopening
	// the channel later finds them still there.
	CloseChannel(channel: string): void;

	// `Ok`, or `NoSuchWorld`, `NoSuchChannel`, `WorldNotReady` or `Overflow` - a
	// channel send carries no value back, so the status is the answer.
	SendAsync(world: string, channel: string, message: unknown): Promise<StoreReply>;
}

// What content this world holds, which is the other half of naming an asset.
// Every list is sorted, so a scene that lays content out arranges itself the
// same way on every run. See the Luau half for what each answer means.
declare interface ContentService {
	GetMeshes(): string[];

	// What there is to name, where `GetMeshes` is what has been named. Setting a
	// `MeshId` from this list is what fetches that one asset.
	GetPublishedMeshes(): string[];

	// The sheets a mesh's own submeshes name, in submesh order - not sorted and
	// not deduplicated, unlike every other list here. An untextured run keeps
	// its slot as an empty string.
	GetMeshTextures(mesh: string): string[];

	// Authored object-space mesh dimensions, or zero before content arrives.
	GetMeshSize(mesh: string): Vector3;

	GetTextures(): string[];

	// Null for a still image and for a texture this world has not been told
	// about, which are the same answer.
	GetFlipbook(texture: string): { Side: number; Frames: number; FrameRate: number } | null;

	GetTriangleCount(mesh: string): number;

	// The lens shaders the engine ships, which `ShaderLens.Shader` may name
	// without a `LensShader` instance.
	GetBuiltInLensShaders(): string[];

	// A received mesh's geometry and skeleton, or null before it arrives and on
	// a headless server. `Vertices` feeds `EditableMesh.SetGeometryFromBuffer`.
	ReadMesh(mesh: string): MeshReadout | null;
}

type EditableMeshBufferField = number | { Offset: number; Stride?: number };
interface EditableMeshBufferLayout {
	VertexCount: number;
	IndexFormat?: "u16" | "u32";
	Stride?: number;
	Position: EditableMeshBufferField;
	Normal?: EditableMeshBufferField;
	UV?: EditableMeshBufferField;
	Color?: EditableMeshBufferField;
	Alpha?: EditableMeshBufferField;
	Joints?: EditableMeshBufferField;
	Weights?: EditableMeshBufferField;
	Attribute0?: EditableMeshBufferField;
	Attribute1?: EditableMeshBufferField;
	Attribute2?: EditableMeshBufferField;
	Attribute3?: EditableMeshBufferField;
}
interface MeshReadout {
	VertexCount: number;
	IndexCount: number;
	JointCount: number;
	Layout: EditableMeshBufferLayout;
	Vertices: ArrayBuffer;
	Indices: ArrayBuffer;
	Submeshes: { FirstIndex: number; IndexCount: number }[];
	Skeleton: { Name: string; Parent: number; Rest: CFrame; InverseBind: CFrame }[];
}

type ComputeElement = "u32" | "f32" | "f32x4";
type ComputeAccess = "Read" | "Write" | "ReadWrite";
// Opaque decimal ticket. Keep its string form; it can exceed exact numeric range.
declare const computeTicketBrand: unique symbol;
type ComputeTicket = string & { readonly [computeTicketBrand]: true };
interface ComputeBuffer {
	Name: string;
	Type: ComputeElement;
	Capacity: number;
	Count?: number;
	CountBuffer?: string;
	Access?: ComputeAccess;
	External?: boolean;
}
interface ComputePort {
	Name: string;
	Type: ComputeElement;
	Access?: ComputeAccess;
	Set: number;
	Binding: number;
	MinimumBytes?: number;
}
type ComputeBuiltIn = "compute-classify.comp" | "compute-scan.comp" | "compute-add-offsets.comp" | "compute-scatter.comp";
type ComputeKernel = {
	Name: string;
	Version?: number;
	Local: [number, number, number];
	Ports: ComputePort[];
} & ({ Source: string; BuiltIn?: never } | { Source?: never; BuiltIn: ComputeBuiltIn });
interface ComputeBinding { Port: string; Buffer: string; }
interface ComputePass {
	Name: string;
	Kernel: string;
	DispatchBuffer: string;
	Bindings: ComputeBinding[];
}
interface ComputePlan {
	Buffers: ComputeBuffer[];
	Kernels: ComputeKernel[];
	Passes: ComputePass[];
	ErrorBuffers?: string[];
}
interface ComputeInput { Name: string; Type: ComputeElement; Count: number; }
interface ComputeOutputRequest { Name: string; MaximumElements: number; }
interface ComputeRequest { Inputs: ComputeInput[]; Outputs: ComputeOutputRequest[]; }
interface ComputeOutput { Name: string; Type: ComputeElement; Count: number; Bytes: number; }
interface ComputePoll {
	Status: "pending" | "complete" | "failed" | "cancelled";
	Code: string;
	Detail: string;
	Outputs: ComputeOutput[];
}

// CPU noise batches and owner-bound asynchronous GPU buffer graphs.
declare interface ComputeService {
	NoiseGridAsync(
		width: number,
		depth: number,
		originX: number,
		originZ: number,
		step: number,
		context?: "Serial" | "Threaded" | "Processed",
		originY?: number
	): Promise<number[]>;
	StockGraph(name: "StableCompactU32", capacity: number): ComputePlan;
	DefineGraph(name: string, plan: ComputePlan): ComputeTicket;
	// Copied buffers follow Inputs order and contain exactly Count * element stride bytes.
	SubmitGraph(name: string, request: ComputeRequest, ...inputs: ArrayBuffer[]): ComputeTicket;
	PollGraph(ticket: ComputeTicket): ComputePoll;
	// A read copies at most 65536 bytes from a completed output.
	ReadGraphResult(ticket: ComputeTicket, name: string, offset: number, maximumBytes: number): ArrayBuffer;
	CancelGraph(ticket: ComputeTicket): boolean;
	ReleaseGraph(ticket: ComputeTicket): boolean;
}

type NpcCadenceDomain = "perception" | "behaviour";
type NpcCadenceReason = "current" | "first_update" | "scheduled" | "maximum_staleness"
	| "revision_changed" | "critical" | "demotion_hold" | "invalid_policy" | "clock_reset";
interface NpcCadenceAdmission { due: boolean; reason: NpcCadenceReason; token: number; }
interface NpcPerception { visible: boolean; target_position: Vector3; }
interface NpcCoverPoint { id: string; position: Vector3; distance: number; shields: boolean; }
interface AffordancePoint { id: string; position: Vector3; distance: number; }
type AffordanceInteractionResult = "interacted" | "unknown_affordance" | "no_character" | "out_of_range";
)TS"
		R"TS(
// What `VegetationService` takes and answers. `docs/engine/VEGETATION.md` lists
// a recipe's fields.
type VegetationRecipe = Record<string, unknown>;
interface VegetationInventOptions { Seed?: number; Number?: number; Strangeness?: number; }
interface VegetationPlantOptions { Seed?: number; Age?: number; Season?: number; CFrame?: CFrame;
	Collide?: boolean; }
interface VegetationMeshOptions { Seed?: number; Age?: number; Season?: number; Level?: number; }
interface VegetationQueryOptions { Ground?: boolean; Species?: string; MaxPlants?: number; }
/** `Standing` asks for the plants this machine has grown already, which costs next to nothing. */
interface VegetationNearOptions extends VegetationQueryOptions { Standing?: boolean; }
interface VegetationPlant { Layer: Instance; Species: string; Position: Vector3; Up: Vector3; Height: number;
	Distance: number; }
interface VegetationClimate { Temperature: number; Moisture: number; Fertility: number; Slope: number;
	WaterDistance: number; }
interface VegetationArea { Layer: Instance; Position: Vector3; Radius: number; }
interface VegetationStats { Chunks: number; Tiles: number; Waiting: number; NearestMissing: number; Trees: number;
	GroundPlants: number; Trunks: number; Undrawn: number; Individuals: number; Triangles: number; MeshBytes: number;
	PlantBytes: number; PlaceMilliseconds: number; GrowMilliseconds: number; }
)TS"
		R"TS(
// Node graphs a script builds, runs and draws. See NodeGraphService.hpp.
type NodeGraphHandle = number;
interface NodeGraphNodeReport { Status: string; Note: string; Milliseconds: number; Bytes: number; }
interface NodeGraphReport { RunNumber: number; Ran: number; Cached: number; Skipped: number; Waiting: number;
	Failed: number; Bypassed: number; Budget: number; Milliseconds: number; Complete: boolean; PeakBytes: number;
	RetainedBytes: number; Nodes: Record<string, NodeGraphNodeReport>; }
interface NodeGraphConnection { Connected: boolean; Disconnect(): void; }
interface NodeGraphSignal { Connect(handler: (info: any) => void): NodeGraphConnection; }
declare class NodeGraphRegistry {
	constructor();
	DefineType(id: string, spec?: { Label?: string; Wire?: Color3 }): void;
	DefineNode(spec: { Id: string; Version?: number; Category?: string; Label?: string; Inputs?: any[]; Outputs?: any[];
		Params?: any[]; Pure?: boolean; Bypass?: { Input: string; Output: string }[];
		Evaluate?: (ctx: { Node: string; Params: Record<string, any> }, inputs: Record<string, any>) => Record<string, any> | undefined }): void;
	// Defines the built-in geometry.* nodes over math.mesh.
	AddGeometryNodes(): void;
	Destroy(): void;
}
declare class NodeGraphGraph {
	constructor(registry: NodeGraphRegistry);
	Registry: NodeGraphRegistry;
	AddNode(def: string, params?: Record<string, any>, position?: { X: number; Y: number }, id?: string): string;
	RemoveNode(node: string): boolean;
	Link(from: string, fromPort: string, to: string, toPort: string): void;
	Unlink(from: string, fromPort: string, to: string, toPort: string): boolean;
	SetParam(node: string, name: string, value: any): void;
	MoveNode(node: string, position: { X: number; Y: number }): void;
	SetBypass(node: string, bypassed: boolean): void;
	SetCollapsed(node: string, collapsed: boolean): void;
	SetDisabled(node: string, disabled: boolean): void;
	Save(): string;
	Load(text: string): void;
	PublishTo(instance: Instance): void;
	Commit(): void;
	ToImageDocument(): string;
	CommitTo(instance: ImageGraph): void;
	GetOutputs(): { Name: string; Node: string; Space: string; Format: string }[];
	SetOutput(name: string, node: string, options?: { Space?: "srgb" | "linear"; Format?: "rgba8" | "r16f" | "rgba16f" }): void;
	RemoveOutput(name: string): boolean;
	GetParameters(): { Name: string; Default: number | boolean | Color3 | string }[];
	SetParameter(name: string, value: number | boolean | Color3 | string): void;
	RemoveParameter(name: string): boolean;
	GetBindings(): { Node: string; Property: string; Input: string }[];
	Bind(node: string, property: string, input: string): void;
	Unbind(node: string, property: string): boolean;
	SetPrecision(precision: "byte" | "wide"): void;
	GetPrecision(): string;
	BeginImage(output?: string): NodeGraphImageRun;
	BeginImageNode(node: string): NodeGraphImageRun;
	ReadImage(output?: string): NodeGraphImage;
	ReadNode(node: string): NodeGraphImage;
	ClearCache(): void;
	static newImage(): NodeGraphGraph;
	static fromImageDocument(document: string): NodeGraphGraph;
	static load(registry: NodeGraphRegistry, text: string): NodeGraphGraph;
	static subscribe(registry: NodeGraphRegistry, instance: Instance): NodeGraphGraph;
	static fromImageGraph(instance: ImageGraph): NodeGraphGraph;
	static fromProcedural(): NodeGraphGraph;
	static hostNames(): string[];
	static fromHost(name: string): NodeGraphGraph;
	GetNodes(): any[];
	GetLinks(): any[];
	Validate(domain?: string): any[];
	Destroy(): void;
}
interface NodeGraphImage { Pixels: ArrayBuffer; Width: number; Height: number; }
interface NodeGraphImageProgress { Done: number; Total: number; Finished: boolean; Next?: string;
	Nodes: { Id: string; Kind: string; Done: boolean; Milliseconds: number; Width: number; Height: number }[]; }
interface NodeGraphImageRun {
	Graph: NodeGraphGraph;
	Step(count?: number): NodeGraphImageProgress;
	Finish(): NodeGraphImageProgress;
	Progress(): NodeGraphImageProgress;
	ReadNode(node: string): NodeGraphImage;
	Result(): NodeGraphImage;
	Destroy(): void;
}
interface NodeGraphImageKind { Id: string; Label: string; Inputs: { Name: string; Optional: boolean }[];
	Properties: { Key: string; Kind: string; Minimum: number; Maximum: number; Choices: string[]; Bindable: boolean }[]; }
declare class NodeGraphRunner {
	constructor(graph: NodeGraphGraph, domain?: string);
	Graph: NodeGraphGraph;
	Domain: string;
	PreRun: NodeGraphSignal; PostRun: NodeGraphSignal; PreNode: NodeGraphSignal; PostNode: NodeGraphSignal;
	PreCompute: NodeGraphSignal; PostCompute: NodeGraphSignal;
	Run(inputs?: Record<string, Record<string, any>>): NodeGraphReport;
	RunAsync(inputs?: Record<string, Record<string, any>>): Promise<NodeGraphReport>;
	Output(node: string, port: string): any;
	Destroy(): void;
}
declare class NodeGraphView {
	constructor(graph: NodeGraphGraph, options?: Record<string, any>);
	Graph: NodeGraphGraph;
	Parent: Instance | undefined;
	Paint: ((commands: any[], graph: NodeGraphGraph) => void) | undefined;
	Size: { X: number; Y: number } | undefined;
	readonly Canvas: NodeCanvas | undefined;
	SetTheme(options: Record<string, any>): void;
	GetDrawCommands(size?: { X: number; Y: number }): any[];
	Refresh(): void;
	Destroy(): void;
}
declare interface NodeGraphEvent<T extends any[]> {
	Connect(handler: (...args: T) => void): { Connected: boolean; Disconnect(): void };
	Once(handler: (...args: T) => void): { Connected: boolean; Disconnect(): void };
}
// Templates and a live graph of built-in NodeCanvas instances on one canvas.
declare class NodeGraphManager {
	constructor(canvas: NodeCanvas, options?: { Palette?: boolean });
	readonly Canvas: NodeCanvas;
	readonly NodeAdded: NodeGraphEvent<[NodeCanvasNode]>;
	readonly NodeRemoved: NodeGraphEvent<[string]>;
	readonly Linked: NodeGraphEvent<[NodeCanvasLink]>;
	readonly Unlinked: NodeGraphEvent<[string, string, string, string]>;
	readonly ValueChanged: NodeGraphEvent<[NodeCanvasNode, string, any]>;
	readonly InsertRequested: NodeGraphEvent<[Vector2, NodeCanvasPort | undefined, NodeCanvasLink | undefined]>;
	DefineType(id: string, spec?: Record<string, any>): void;
	DefineNode(spec: Record<string, any>): void;
	GetTemplates(): Record<string, any>[];
	AddNode(template: string, position?: Vector2, id?: string): NodeCanvasNode;
	GetNode(id: string): NodeCanvasNode | undefined;
	GetNodes(): NodeCanvasNode[];
	RemoveNode(node: string | NodeCanvasNode): void;
	Connect(from: string | NodeCanvasNode, fromPort: string, to: string | NodeCanvasNode, toPort: string): NodeCanvasLink;
	Disconnect(link: NodeCanvasLink): void;
	GetLinks(): NodeCanvasLink[];
	GetLinksOf(node: string | NodeCanvasNode): NodeCanvasLink[];
	GetPort(node: string | NodeCanvasNode, name: string, direction?: string | EnumItem): NodeCanvasPort | undefined;
	GetValue(node: string | NodeCanvasNode, key: string): any;
	SetValue(node: string | NodeCanvasNode, key: string, value: any): void;
	GetValues(node: string | NodeCanvasNode): Record<string, any>;
	SetStatus(node: string | NodeCanvasNode, status: Record<string, any>): void;
	StyleNode(node: string | NodeCanvasNode, style: Record<string, any>): void;
	StyleLink(link: NodeCanvasLink, style: Record<string, any>): void;
	SetLinkValue(link: NodeCanvasLink, value: any): void;
	SetOutputValue(node: string | NodeCanvasNode, port: string, value: any): void;
	AddWaypoint(link: NodeCanvasLink, position: Vector2, showValue?: boolean): NodeCanvasWaypoint;
	GetWaypoints(link: NodeCanvasLink): NodeCanvasWaypoint[];
	OpenPalette(at: Vector2, screen: Vector2, port?: NodeCanvasPort, link?: NodeCanvasLink): void;
	ClosePalette(): void;
	Splice(node: string | NodeCanvasNode, link: NodeCanvasLink): boolean;
	SetSteps(node: string | NodeCanvasNode, steps: { Label?: string; State?: string; Note?: string }[]): void;
	Group(nodes: (string | NodeCanvasNode)[], title?: string, color?: Color3): NodeCanvasGroup;
	Ungroup(group: NodeCanvasGroup): void;
	GetGroups(): NodeCanvasGroup[];
	Compress(nodes: (string | NodeCanvasNode)[], title?: string, id?: string): NodeCanvasNode;
	Expand(node: string | NodeCanvasNode): NodeCanvasNode[];
	SaveAsTemplate(node: string | NodeCanvasNode, id: string, category?: string): Record<string, any>;
	GetCustomSpec(node: string | NodeCanvasNode): Record<string, any> | undefined;
	Serialize(): Record<string, any>;
	Load(data: Record<string, any>): void;
	Clear(): void;
	Destroy(): void;
}
declare const NodeGraph: {
	Registry: typeof NodeGraphRegistry;
	Graph: typeof NodeGraphGraph;
	Runner: typeof NodeGraphRunner;
	View: typeof NodeGraphView;
	Manager: typeof NodeGraphManager;
	Icons: string[];
	Themes: string[];
	Domains: string[];
	ImageKinds(): NodeGraphImageKind[];
};
declare interface NodeGraphService {
	CreateRegistry(): NodeGraphHandle;
	DefineType(registry: NodeGraphHandle, id: string, spec?: any): void;
	DefineNode(registry: NodeGraphHandle, spec: any, evaluate?: any): void;
	CreateGraph(registry: NodeGraphHandle): NodeGraphHandle;
	AddNode(graph: NodeGraphHandle, def: string, params?: any, x?: number, y?: number, id?: string): string;
	RemoveNode(graph: NodeGraphHandle, node: string): boolean;
	Link(graph: NodeGraphHandle, from: string, fromPort: string, to: string, toPort: string): void;
	Unlink(graph: NodeGraphHandle, from: string, fromPort: string, to: string, toPort: string): boolean;
	SetParam(graph: NodeGraphHandle, node: string, name: string, value: any): void;
	MoveNode(graph: NodeGraphHandle, node: string, x: number, y: number): void;
	SetBypass(graph: NodeGraphHandle, node: string, bypassed?: boolean): void;
	SetCollapsed(graph: NodeGraphHandle, node: string, collapsed?: boolean): void;
	SetDisabled(graph: NodeGraphHandle, node: string, disabled?: boolean): void;
	Save(graph: NodeGraphHandle): string;
	Load(graph: NodeGraphHandle, text: string): void;
	OpenImageGraph(document: string): { Graph: NodeGraphHandle; Registry: NodeGraphHandle };
	WriteImageGraph(graph: NodeGraphHandle): string;
	NewImageGraph(): { Graph: NodeGraphHandle; Registry: NodeGraphHandle };
	ImageOutputs(graph: NodeGraphHandle): any[];
	SetImageOutput(graph: NodeGraphHandle, name: string, node: string, options?: any): void;
	RemoveImageOutput(graph: NodeGraphHandle, name: string): boolean;
	ImageParameters(graph: NodeGraphHandle): any[];
	SetImageParameter(graph: NodeGraphHandle, name: string, value: any): void;
	RemoveImageParameter(graph: NodeGraphHandle, name: string): boolean;
	ImageBindings(graph: NodeGraphHandle): any[];
	BindImage(graph: NodeGraphHandle, node: string, property: string, input: string): void;
	UnbindImage(graph: NodeGraphHandle, node: string, property: string): boolean;
	SetImagePrecision(graph: NodeGraphHandle, precision: string): void;
	ImagePrecision(graph: NodeGraphHandle): string;
	ImageKinds(): any[];
	BeginImageRun(graph: NodeGraphHandle, target?: string, node?: boolean): NodeGraphHandle;
	StepImageRun(run: NodeGraphHandle, count?: number): any;
	ImageRunProgress(run: NodeGraphHandle): any;
	ReadImageRun(run: NodeGraphHandle, node?: string): ArrayBuffer;
	OpenProcedural(): { Graph: NodeGraphHandle; Registry: NodeGraphHandle };
	HostGraphNames(): string[];
	OpenHostGraph(name: string): { Graph: NodeGraphHandle; Registry: NodeGraphHandle };
	GetNodes(graph: NodeGraphHandle): any[];
	GetLinks(graph: NodeGraphHandle): any[];
	Validate(graph: NodeGraphHandle, domain?: string): any[];
	CreateRunner(graph: NodeGraphHandle, domain?: string): NodeGraphHandle;
	SetHook(runner: NodeGraphHandle, name: string, hook?: any): void;
	Run(runner: NodeGraphHandle, inputs?: any): NodeGraphReport;
	Output(runner: NodeGraphHandle, node: string, port: string): any;
	CreateView(graph: NodeGraphHandle, options?: any): NodeGraphHandle;
	SetViewTheme(view: NodeGraphHandle, options: any): void;
	SetViewRun(view: NodeGraphHandle, runner: NodeGraphHandle): void;
	GetDrawCommands(view: NodeGraphHandle, width: number, height: number): any[];
	RenderView(view: NodeGraphHandle, canvas: Instance): NodeCanvas | undefined;
	SyncView(view: NodeGraphHandle): void;
	ResetView(view: NodeGraphHandle): void;
	InsertMatches(view: NodeGraphHandle, filter?: string, port?: Instance): { Id: string; Label: string }[];
	LinkInserted(view: NodeGraphHandle, node: string, port?: Instance): boolean;
	SpliceInserted(view: NodeGraphHandle, node: string, link: Instance): boolean;
	Destroy(handle: NodeGraphHandle): void;
	IconNames(): string[];
	ObjectCount(): number;
	ThemeNames(): string[];
	Domains(): string[];
}

// Admission and publication for authored NPC work and optional presentation tiers.
// Omitted presentation pairs preserve existing policy or keep new subjects full fidelity.
declare interface UpdateCadenceService {
	Configure(actor: Instance, identity: string, perceptionIntervalTicks: number,
		perceptionMaximumStalenessTicks: number, behaviourIntervalTicks: number,
		behaviourMaximumStalenessTicks: number, demotionDelayTicks: number,
		visualPoseIntervalTicks?: number, visualPoseMaximumStalenessTicks?: number,
		cosmeticEffectsIntervalTicks?: number, cosmeticEffectsMaximumStalenessTicks?: number): boolean;
	SetCombat(actor: Instance, active: boolean): boolean;
	BeginUpdate(actor: Instance, domain: NpcCadenceDomain, sourceRevision: number): NpcCadenceAdmission;
	CommitPerception(actor: Instance, token: number, sourceRevision: number,
		visible: boolean, targetPosition: Vector3, completed: boolean): boolean;
	CommitBehaviour(actor: Instance, token: number, sourceRevision: number,
		moveDirection: Vector3, completed: boolean): boolean;
	Perception(actor: Instance): NpcPerception | null;
	Behaviour(actor: Instance): Vector3 | null;
	CombatReady(actor: Instance, sourceRevision: number): boolean;
	Cover(actor: Instance, radius: number): NpcCoverPoint[];
}

// Authored affordances by id: find a part, the nearest Interactable for a
// prompt, an interaction that fires the part's Interacted signal, and the
// Climbable a character is on.
declare interface AffordanceService {
	FindAffordance(id: string): Instance | null;
	GetNearestInteractable(character: Instance): AffordancePoint | null;
	Interact(character: Instance, id: string): AffordanceInteractionResult;
	GetClimbing(character: Instance): string | null;
}

)TS"
		R"TS(// Plants grown from recipes. See the Luau half for what each method promises.
declare interface VegetationService {
	GetSpecies(): string[];
	GetBiomes(): Record<string, string[]>;
	GetRecipe(species: string): VegetationRecipe;
	InventRecipe(biome: string, options?: VegetationInventOptions): VegetationRecipe;
	SetRecipe(species: string, recipe: VegetationRecipe): Instance;

	CreatePlant(species: string, options?: VegetationPlantOptions): Model;
	CreatePlantMesh(species: string, options?: VegetationMeshOptions): EditableMesh;

	GetPlantsNear(
		position: Vector3, radius: number, layer?: Instance | null, options?: VegetationNearOptions
	): VegetationPlant[];
	Harvest(
		position: Vector3, radius: number, layer?: Instance | null, options?: VegetationQueryOptions
	): VegetationPlant[];
	Clear(position: Vector3, radius: number, layer?: Instance | null): boolean;
	Restore(layer?: Instance | null): number;

	Trample(position: Vector3, radius: number, strength?: number): void;
	GetTrample(position: Vector3): number;

	SampleClimate(layer: Instance, position: Vector3, normal?: Vector3): VegetationClimate;
	GetGroundColor(layer: Instance, position: Vector3, normal?: Vector3): Color3;
	Refresh(layer?: Instance | null): void;
	GetStats(layer: Instance): VegetationStats;

	readonly PlantsCleared: VegetationAreaSignal;
	readonly PlantsRestored: VegetationAreaSignal;
	readonly LayerGrown: VegetationLayerSignal;
}
declare interface VegetationAreaSignal {
	Connect(handler: (area: VegetationArea) => void): RBXScriptConnection;
	Once(handler: (area: VegetationArea) => void): RBXScriptConnection;
}
declare interface VegetationLayerSignal {
	Connect(handler: (grown: { Layer: Instance }) => void): RBXScriptConnection;
	Once(handler: (grown: { Layer: Instance }) => void): RBXScriptConnection;
}

// One row of a LocalizationTable. Key or Source names it; Values holds a
// text for each locale.
interface LocalizationEntry {
	Key?: string;
	Source?: string;
	Context?: string;
	Example?: string;
	Values?: Record<string, string>;
}

// One chat message as a handler receives it. Status is "Success" for a
// delivered message, "Sending" for this host's own queued send, or the reason
// the authority refused it.
interface ChatMessage {
	MessageId: string;
	Channel: string;
	Text: string;
	Status: string;
	Timestamp: number;
	SenderUserId: number;
	SenderName: string;
}

declare interface ChatMessageSignal {
	Connect(handler: (message: ChatMessage) => void): RBXScriptConnection;
	Once(handler: (message: ChatMessage) => void): RBXScriptConnection;
}

declare const proceduralTicketBrand: unique symbol;
type ProceduralTicket = string & { readonly [proceduralTicketBrand]: true };
interface ProceduralRegion { X: number; Z: number; Cells: number; }
interface ProceduralSourceKey { Kind: "Village" | "Entrance"; Name: string; }
interface ProceduralSource extends ProceduralSourceKey {
	X: number;
	Z: number;
	TargetVillage?: string;
}
interface ProceduralParameter { Node: string; Name: string; Value: number; }
interface ForestVillageConfiguration {
	Name: string;
	// Unsigned 64-bit seed in decimal string form.
	Seed: string;
	Regions: ProceduralRegion[];
	Sources: ProceduralSource[];
	Parameters?: ProceduralParameter[];
}
interface ProceduralSpline { Name: string; EntranceName: string; ControlX: number; ControlZ: number; }
type ProceduralOverride = { TargetId: string; Action: "Delete" } | {
	TargetId: string;
	Action: "Replace";
	X: number;
	Z: number;
	RotationQuarterTurns: number;
	Variant: number;
	Material: number;
	SourceName: string;
};
interface ProceduralProgress {
	Status: "Pending" | "Ready" | "Canceled" | "Failed" | "Published";
	CandidateCells: number;
	WorkUnits: number;
	SpatialTests: number;
	Placements: number;
	Roads: number;
	ArtifactDigest: string;
	Diagnostic: string;
}

// Copied CPU generation and signed baked-region references.
declare interface ProceduralService {
	ConfigureForestVillage(configuration: ForestVillageConfiguration): boolean;
	SetSource(source: ProceduralSource): boolean;
	RemoveSource(source: ProceduralSourceKey): boolean;
	SetSpline(spline: ProceduralSpline): boolean;
	RemoveSpline(name: string): boolean;
	SetOverride(override: ProceduralOverride): boolean;
	RemoveOverride(targetId: string): boolean;
	Generate(scope: ProceduralRegion, mesh: EditableMesh, part: MeshPart): ProceduralTicket;
	UseBaked(scope: ProceduralRegion, mesh: EditableMesh, part: MeshPart, descriptionName: string): boolean;
	Progress(ticket: ProceduralTicket): ProceduralProgress;
	Cancel(ticket: ProceduralTicket): boolean;
	Publish(tickets: ProceduralTicket[]): boolean;
	Release(ticket: ProceduralTicket): boolean;
}

interface DataSceneOptions {
	SchemaVersion: "data-scene-options/v1";
	Channels: string[];
	CameraId: string;
	Pipeline: string;
	CaptureNode: string;
	ViewSlot: number;
	TemporalHistory: "preserve";
	StorageProfile: "lossless" | "training_compact";
	Output: "raw_planes";
	IncludeSceneData: boolean;
	IncludeExactMasks: false;
	CoordinateSpace: "world_camera_image";
	NoiseMode: "none" | "gaussian";
	NoiseSeed: number;
	NoiseSigma: number;
}

// Read-only ECS observations. The result records are intentionally typed as
// unknown-shaped maps while negotiated capture and lifecycle adapters evolve.
declare interface DataSceneService {
	GetCapabilities(): Record<string, unknown>;
	GetSceneSnapshot(limit?: number): Record<string, unknown>;
	GetCameraRenderingData(camera: Instance, objectLimit?: number): Record<string, unknown>;
	GetEditableImageMetadata(image: Instance): Record<string, unknown>;
	GetCaptureChannels(): Record<string, unknown>;
	Capture(request: unknown): Record<string, unknown>;
	SubmitViewCameraMutation(request: unknown): Record<string, unknown>;
	CancelViewCameraMutation(ticket: string): Record<string, unknown>;
	PollViewCameraMutation(ticket: string): Record<string, unknown>;
	CreateOptions(): DataSceneOptions;
	CaptureBundle(snapshotId: string, options: DataSceneOptions): Record<string, unknown>;
	PollCapture(ticket: string): Record<string, unknown>;
	CancelCapture(ticket: string): Record<string, unknown>;
	GetCaptureBuffer(ticket: string, resource: string, offset: number, maximumBytes: number): ArrayBuffer;
	ReleaseCapture(ticket: string): Record<string, unknown>;
	SetCaptureDriver(driver: ((snapshotId: string, ticket?: string) => Record<string, unknown>) | null): Record<string, unknown>;
	// A render_only lifecycle request reaches submitted after frame-command submission.
	// GPU readback readiness is not part of this lifecycle surface.
	RequestLifecycle(request: unknown): Record<string, unknown>;
	PollLifecycle(ticket: string): Record<string, unknown>;
	ReleaseLifecycle(ticket: string): Record<string, unknown>;
	GetResources(): Record<string, unknown>;
	SetEventNarratives(bundle: unknown): Record<string, unknown>;
	GetEventNarratives(): Record<string, unknown>;
	Raycast(request: unknown): Record<string, unknown>;
	OverlapAABB(request: unknown): Record<string, unknown>;
	OverlapOBB(request: unknown): Record<string, unknown>;
	GetColliderBev(request: unknown): Record<string, unknown>;
	GetFilledOccupancy(request: unknown): Record<string, unknown>;
	GetSignedDistanceField(request: unknown): Record<string, unknown>;
	GetAuthoredAffordances(request: { limit: number }): Record<string, unknown>;
}
)TS"
		// Split for MSVC's 16380-byte literal cap. Keep the declaration text
		// adjacent so the generated TypeScript remains byte-identical.
		R"TS(

// What carries a tag, which is the half `Instance.AddTag` cannot answer.
//
// The signals fire at the next frame barrier for edits made on this machine,
// matching the Luau half.
declare interface CollectionService {
	// False only when this world's thirty-two tags are all held by something.
	AddTag(instance: Instance, tag: string): boolean;

	// The tag's name stays registered afterwards, so `GetAllTags` still lists
	// one nothing carries, until a full table reclaims it.
	RemoveTag(instance: Instance, tag: string): boolean;
	HasTag(instance: Instance, tag: string): boolean;

	// Sorted by the order the world was built in, and empty for a tag nothing
	// has ever added.
	GetTagged(tag: string): Instance[];

	GetTags(instance: Instance): string[];
	GetAllTags(): string[];

	GetInstanceAddedSignal(tag: string): InstanceSignal;
	GetInstanceRemovedSignal(tag: string): InstanceSignal;
	readonly TagAdded: TagSignal;
	readonly TagRemoved: TagSignal;
}

// How a brush of `MaskService` presses. `Hardness` is the share of the radius at
// full strength, 0.5 unless given. `Normal` is the way the painted side faces;
// without it each position takes the nearest side.
declare interface MaskBrushOptions {
	Hardness?: number;
	Normal?: Vector3;
	AllSides?: boolean;
	Erase?: boolean;
}

// Which points `MaskService.Scatter` generates. `Spacing` is the least distance
// between two, 1 metre unless given. Slopes are degrees from level. Boxes from
// `Min` to `Max` side by side give together what one around them gives.
declare interface MaskScatterOptions {
	Spacing?: number;
	Seed?: number;
	MinSlope?: number;
	MaxSlope?: number;
	MaxPoints?: number;
	Min?: Vector3;
	Max?: Vector3;
	Frame?: CFrame;
}

// One generated point. The same place has the same `Key` in every call.
declare interface MaskPoint {
	Position: Vector3;
	Normal: Vector3;
	Weight: number;
	Key: string;
	Instance: Instance;
}

// Named areas painted on parts and on the terrain, and points generated on them.
//
// Only a server paints. An `instance` of null paints every part in Workspace the
// brush reaches.
declare interface MaskService {
	// Each answers how many instances changed.
	Paint(instance: Instance | null, position: Vector3, radius: number, strength: number, mask: string, options?: MaskBrushOptions): number;
	Erase(instance: Instance | null, position: Vector3, radius: number, strength: number, mask: string, options?: MaskBrushOptions): number;
	// One edit however many positions, up to 65536.
	PaintStroke(instance: Instance | null, positions: Vector3[], radius: number, strength: number, mask: string, options?: MaskBrushOptions): number;

	// Gives a whole part one weight, or only the side facing `normal`.
	Fill(instance: Instance, mask: string, weight?: number, normal?: Vector3): boolean;
	// Takes one mask off a part, or every mask when none is named.
	Clear(instance: Instance, mask?: string): boolean;

	// The weight at a place on a surface, 0 to 1.
	Sample(instance: Instance, mask: string, position: Vector3, normal?: Vector3): number;
	// One 32-bit float for each position.
	SamplePoints(instance: Instance, mask: string, positions: Vector3[], normal?: Vector3): ArrayBuffer;

	// The masks painted on an instance, or every mask this world names, sorted.
	GetMasks(instance?: Instance): string[];
	GetPainted(mask: string): Instance[];
	// Square metres, a half-painted one counting half.
	GetArea(instance: Instance, mask: string): number;

	// Evenly spread points on everything painted with a mask, or on one instance.
	Scatter(mask: string, options?: MaskScatterOptions, instance?: Instance): MaskPoint[];
	// The same points as seven 32-bit floats each: position, normal and weight.
	ScatterBuffer(mask: string, options?: MaskScatterOptions, instance?: Instance): { Count: number; Points: ArrayBuffer };

	// The colour Studio shows a mask in.
	SetMaskColor(mask: string, color: Color3): boolean;
	GetMaskColor(mask: string): Color3;

	// Fires with each instance whose paint of this mask changed, and with null
	// for one that was destroyed or left Workspace.
	GetMaskChangedSignal(mask: string): MaskChangedSignal;
}

declare interface MaskChangedSignal {
	Connect(handler: (instance: Instance | null) => void): RBXScriptConnection;
	Once(handler: (instance: Instance | null) => void): RBXScriptConnection;
}

// `CollectionService.TagAdded` and `TagRemoved`, called with the tag's name.
declare interface TagSignal {
	Connect(handler: (tag: string) => void): RBXScriptConnection;
	Once(handler: (tag: string) => void): RBXScriptConnection;
}

// Binary glTF 2.0 (`.glb`) to and from a scene object, in the shape the Luau
// declaration gives. `script/GltfCodec.hpp` has every rule. Malformed input
// throws.
declare const Gltf: {
	Encode(scene: Record<string, unknown>): ArrayBuffer;
	// The scene in Encode's shape, positions divided by scale (default 1).
	Decode(glb: ArrayBuffer | ArrayBufferView, scale?: number): Record<string, unknown>;
	ReadDocument(glb: ArrayBuffer | ArrayBufferView): { Document: Record<string, unknown>; Binary: ArrayBuffer };
	// One accessor's values, components in order.
	ReadAccessor(glb: ArrayBuffer | ArrayBufferView, accessor: number): number[];
};

declare interface HttpRequestOptions {
	// `http://` or `https://`, whose certificate is always checked.
	Url: string;
	// `GET` by default. Also `HEAD`, `POST`, `PUT`, `PATCH`, `DELETE`, `OPTIONS`.
	Method?: string;
	Headers?: Record<string, string>;
	// `GET` and `HEAD` take none.
	Body?: string | ArrayBuffer | ArrayBufferView;
	// Whether the response's body is an `ArrayBuffer` and not a string.
	Binary?: boolean;
	// Seconds. The host's limit, 60 by default, is the most it can be.
	Timeout?: number;
}

declare interface HttpResponse<Body> {
	// Whether the status is from 200 to 299.
	readonly Success: boolean;
	readonly StatusCode: number;
	readonly StatusMessage: string;
	// Names in lower case. Repeated ones are joined with a comma, and `set-cookie`
	// with a line break.
	readonly Headers: Record<string, string>;
	readonly Body: Body;
}

// JSON, a GUID, a URL escape, and requests to other servers.
// `docs/engine/SCRIPT_HTTP.md` has the requests.
//
// **Requests are for server scripts only, and refused unless the person running it
// allows it** with `--http-request HOST:PORT`.
declare interface HttpService {
	// The same rules `MessagingService` encodes by, because it is the same table
	// walk. Keys are written in sorted order. Throws for a cycle, for nesting
	// past sixteen deep, for a NaN or an infinity, and for anything with no JSON
	// form, naming its type and its place. An `ArrayBuffer` is written as Roblox
	// writes a buffer, and `JSONDecode` gives it back.
	JSONEncode(value: unknown): string;

	// `null` becomes `null`. Throws on malformed text, on text after the value,
	// and on a number a double cannot hold.
	JSONDecode(text: string): unknown;

	// **Deterministic**, and that is a decision rather than an oversight - two
	// runs of one world hand out the same sequence, so this is an identifier for
	// things inside a world and never a token or a secret.
	//
	// Braces by default. **`GenerateGUID(0)` differs from Luau's**, because the
	// argument is read with this language's own truthiness and zero is falsy
	// here and truthy there.
	GenerateGUID(wrapInCurlyBraces?: boolean): string;

	// RFC 3986: the unreserved set through unchanged, every other byte as `%XX`.
	// A space is `%20` and never `+`.
	UrlEncode(text: string): string;

	// Sends one request. Rejects when the host does not allow it, the options are
	// wrong, or no response came. A status such as 404 is a response, with
	// `Success` false. A redirect is one too, and not followed.
	RequestAsync(options: HttpRequestOptions & { Binary: true }): Promise<HttpResponse<ArrayBuffer>>;
	RequestAsync(options: HttpRequestOptions): Promise<HttpResponse<string>>;

	// The body of a GET, or of a POST. Rejects for a status outside 200 to 299.
	// `contentType` is `application/json` when it is left out.
	GetAsync(url: string): Promise<string>;
	PostAsync(url: string, data: string | ArrayBuffer | ArrayBufferView, contentType?: string): Promise<string>;
}

// WebSockets to and from outside the engine. `docs/engine/SCRIPT_WEBSOCKETS.md`.
//
// **Server scripts only, and refused unless the person running it allows it** with
// `--websocket-connect HOST:PORT` and `--websocket-listen PORT`. `wss://` always
// checks the certificate.
declare interface WebSocketService {
	// Starts a connection. Throws when the host does not allow it, or the URL is
	// not one. How it went is `Opened` or `Error` and `Closed`. `ConnectTimeout`
	// is in seconds and at most the host's limit.
	Connect(url: string, options?: { ConnectTimeout?: number; MaximumMessageBytes?: number }): WebSocket;

	// Listens on a port the host allows, or throws. Zero is any free one.
	Listen(port: number, options?: { MaximumClients?: number; MaximumMessageBytes?: number }): WebSocketServer;
}

// What `GetBoundActionInfo` reports about one bound action.
declare interface BoundActionInfo {
	// The keys and input types this action claims, in the order they were bound.
	readonly inputTypes: (Enum.KeyCode | Enum.UserInputType)[];

	readonly priorityLevel: number;

	// **Higher wins, which is Roblox's direction.** The engine's own list is
	// sorted highest-priority-first, so this is that index inverted rather than
	// the same word meaning the opposite thing.
	readonly stackOrder: number;

	// Whether it has a button on a touch screen. A server has no screen, and there are
	// seven places.
	readonly createTouchButton: boolean;

	// What `SetTitle`, `SetDescription` and `SetImage` were given.
	readonly title?: string;
	readonly description?: string;
	readonly image?: string;
}

// A priority stack over keys and buttons, which is what this adds over polling: the
// highest claim on a key decides, and what its handler returns decides whether
// anything below it hears the press.
declare interface ContextActionService {
	// With `createTouchButton` a client gets an `ImageButton` for the action in the
	// player's `PlayerGui.ContextActionGui`, which is shown on a touch screen. Its
	// press and release call the handler as a key would.
	//
	// **What the handler returns decides who else hears the key.**
	// `Enum.ContextActionResult.Pass` hands the press to the next claim down;
	// `Sink`, `undefined`, or a handler that threw, stop it here.
	//
	// An `Enum.UserInputType` claims every input of that type: `MouseButton1`
	// for clicks, `MouseWheel` for the wheel. A press the interface took, or a
	// key typed into a `TextBox`, does not start an action.
	BindAction(
		name: string,
		handler: (
			name: string,
			state: Enum.UserInputState,
			input: InputObject
		) => Enum.ContextActionResult | void,
		createTouchButton: boolean,
		...inputs: (Enum.KeyCode | Enum.UserInputType)[]
	): void;

	BindActionAtPriority(
		name: string,
		handler: (
			name: string,
			state: Enum.UserInputState,
			input: InputObject
		) => Enum.ContextActionResult | void,
		createTouchButton: boolean,
		priority: number,
		...inputs: (Enum.KeyCode | Enum.UserInputType)[]
	): void;

	UnbindAction(name: string): void;
	UnbindAllActions(): void;

	// What the action's touch button shows and where its centre is. Nothing for a name
	// that is not bound. The description is shown nowhere: `GetBoundActionInfo` has it.
	SetTitle(name: string, title: string): void;
	SetDescription(name: string, description: string): void;
	SetImage(name: string, image: string): void;
	SetPosition(name: string, position: UDim2): void;
	// The button, to restyle. Null for an action without one.
	GetButton(name: string): ImageButton | null;

	// `null` for a name nothing has bound, which is what `if (info)` reads.
	GetBoundActionInfo(name: string): BoundActionInfo | null;

	GetAllBoundActionInfo(): Record<string, BoundActionInfo>;
}

declare interface SettingsMenuActionSignal {
	Connect(handler: (name: string) => void): RBXScriptConnection;
	Once(handler: (name: string) => void): RBXScriptConnection;
}

declare interface SettingsService {
	// Adds or relabels one named row and returns that row's activation signal.
	// Client scripts only. At most twelve actions may exist at once.
	SetMenuAction(name: string, label: string): SettingsMenuActionSignal;
	RemoveMenuAction(name: string): boolean;
	ClearMenuActions(): void;
}

// `tween.Completed`, which takes no arguments. Its own type rather than
// `GuiSignal` for the reason the Luau half gives: they are structurally
// identical and one of the two names would be false.
declare interface TweenCompletedSignal {
	Connect(handler: () => void): RBXScriptConnection;
	Once(handler: () => void): RBXScriptConnection;
	Equals(other: TweenCompletedSignal): boolean;
}

// A track's `DidLoop` and `Stopped`, matching the Luau half.
declare interface AnimationTrackSignal {
	Connect(handler: () => void): RBXScriptConnection;
	Once(handler: () => void): RBXScriptConnection;
}

// A `VideoFrame`'s signals, matching the Luau half.
declare interface VideoSignal {
	Connect(handler: (video: string) => void): RBXScriptConnection;
	Once(handler: (video: string) => void): RBXScriptConnection;
}

// A `Sound`'s signals, matching the Luau half.
declare interface SoundSignal {
	Connect(handler: (soundId: string) => void): RBXScriptConnection;
	Once(handler: (soundId: string) => void): RBXScriptConnection;
}

declare interface SoundLoopSignal {
	Connect(handler: (soundId: string, numOfTimesLooped: number) => void): RBXScriptConnection;
	Once(handler: (soundId: string, numOfTimesLooped: number) => void): RBXScriptConnection;
}

// A humanoid's state signals, matching the Luau half.
declare interface StateChangedSignal {
	Connect(handler: (old: string, next: string) => void): RBXScriptConnection;
	Once(handler: (old: string, next: string) => void): RBXScriptConnection;
}

declare interface CellRevisionSignal {
	Connect(handler: (cell: string, revision: number) => void): RBXScriptConnection;
	Once(handler: (cell: string, revision: number) => void): RBXScriptConnection;
}

declare interface OriginMovedSignal {
	Connect(handler: (shift: Vector3) => void): RBXScriptConnection;
	Once(handler: (shift: Vector3) => void): RBXScriptConnection;
}

declare interface TerrainRegionSignal {
	Connect(handler: (key: string) => void): RBXScriptConnection;
	Once(handler: (key: string) => void): RBXScriptConnection;
}

declare interface CellSignal {
	Connect(handler: (cell: string) => void): RBXScriptConnection;
	Once(handler: (cell: string) => void): RBXScriptConnection;
}

declare interface RegionVisitSignal {
	Connect(handler: (player: Player, region: StreamingRegion | null) => void): RBXScriptConnection;
	Once(handler: (player: Player, region: StreamingRegion | null) => void): RBXScriptConnection;
}

declare interface RegionSignal {
	Connect(handler: (region: StreamingRegion | null) => void): RBXScriptConnection;
	Once(handler: (region: StreamingRegion | null) => void): RBXScriptConnection;
}

declare interface CellResumedSignal {
	Connect(handler: (cell: string, seconds: number) => void): RBXScriptConnection;
	Once(handler: (cell: string, seconds: number) => void): RBXScriptConnection;
}

declare interface CellFailedSignal {
	Connect(handler: (cell: string, reason: string) => void): RBXScriptConnection;
	Once(handler: (cell: string, reason: string) => void): RBXScriptConnection;
}

declare interface StateActiveSignal {
	Connect(handler: (active: boolean) => void): RBXScriptConnection;
	Once(handler: (active: boolean) => void): RBXScriptConnection;
}

declare interface DiedSignal {
	Connect(handler: () => void): RBXScriptConnection;
	Once(handler: () => void): RBXScriptConnection;
}

declare interface RunningSignal {
	Connect(handler: (speed: number) => void): RBXScriptConnection;
	Once(handler: (speed: number) => void): RBXScriptConnection;
}

// `track.GetMarkerReachedSignal(name)`, called with the marker's name.
declare interface MarkerReachedSignal {
	Connect(handler: (name: string) => void): RBXScriptConnection;
	Once(handler: (name: string) => void): RBXScriptConnection;
}

// Interpolating a property from wherever it is to wherever it should end up.
// See the Luau half for what a tween is, what it may drive, and why dropping
// the handle does not stop one that is playing.
declare interface Tween {
	// False when the target instance has been destroyed.
	Play(): boolean;
	Pause(): boolean;

	// A stop and not an undo: the properties stay where they are, and
	// `Completed` does not fire.
	Cancel(): boolean;

	readonly Completed: TweenCompletedSignal;

	// **Two handles to one tween are not `===`**, because `Create` and every
	// return build a fresh object - the same reason `Instance.Equals` exists.
	Equals(other: Tween): boolean;
}

declare interface TweenService {
	GetValue(alpha: number, easingStyle: Enum.EasingStyle, easingDirection: Enum.EasingDirection): number;

	// Raises for a property this instance does not have, for one a script may
	// not assign, and for one whose type has no midpoint - each named.
	Create(instance: Instance, info: TweenInfo, goals: { [property: string]: unknown }): Tween;
}

// Destroying something later, without a script left waiting to do it. The
// lifetime is seconds in and ticks underneath, exactly as `task.wait` is.
declare interface Debris {
	// Ten seconds by default. A lifetime of zero destroys on the next beat
	// rather than inside this call.
	AddItem(instance: Instance, lifetime?: number): void;
}

)TS"
		R"TS(// --- virtual devices -------------------------------------------------------

// A pose whose position and orientation are tracked apart. A CFrame alone
// stands for a pose with both valid.
interface VirtualDevicePose { CFrame: CFrame; PositionValid?: boolean; OrientationValid?: boolean; }

// What one field of a virtual device may hold.
type VirtualDeviceFieldValue = boolean | number | Vector2 | Vector3 | CFrame | VirtualDevicePose;

// One field of a schema. A scalar outside Min and Max is refused. A field with no
// value in a sample refuses that sample.
interface VirtualDeviceFieldSchema {
	Type: Enum.VirtualDeviceValueType;
	Default?: VirtualDeviceFieldValue;
	Optional?: boolean;
	Min?: number;
	Max?: number;
	Units?: string;
	Space?: string;
}

// A field as `definition.Fields` lists it, in schema order.
interface VirtualDeviceFieldInfo {
	readonly Name: string;
	readonly Type: Enum.VirtualDeviceValueType;
	readonly Default: VirtualDeviceFieldValue;
	readonly Optional: boolean;
	readonly Min?: number;
	readonly Max?: number;
	readonly Units?: string;
	readonly Space?: string;
}

// How one field is corrected after preprocessing. From, Press, Release and
// DebounceTicks turn a scalar into a boolean that does not flicker.
interface VirtualDeviceFieldProfile {
	Scale?: number | Vector2 | Vector3;
	Offset?: number | Vector2 | Vector3;
	Deadzone?: number;
	Transform?: CFrame;
	From?: string;
	Press?: number;
	Release?: number;
	DebounceTicks?: number;
}

interface VirtualDeviceProfile { Name: string; Fields?: Record<string, VirtualDeviceFieldProfile>; }

// Which sample of which capture session this is. A sequence that does not grow
// within one session is counted as reordered and dropped.
interface VirtualDeviceSource {
	SourceSequence?: number;
	SourceTimestamp?: number;
	SourceSession?: string;
	[name: string]: unknown;
}

interface VirtualDeviceCreateOptions {
	StaleAfterTicks?: number;
	LocalPlayer?: number;
	ExternalSource?: string;
	ServerLocal?: boolean;
	Profile?: VirtualDeviceProfile;
}

// What a signal says beside the values.
interface VirtualDeviceEventInfo {
	readonly Tick: number;
	readonly Definition: string;
	readonly Device: string;
	readonly LocalPlayer: number;
	readonly SchemaRevision: number;
	readonly Sequence: number;
	readonly Session: number;
	readonly Cancelled: boolean;
	readonly Reason?: string;
	readonly Admission?: number;
	readonly SourceSession?: string;
	readonly SourceSequence?: number;
	readonly SourceTimestamp?: number;
}

interface VirtualDeviceStatusSnapshot {
	readonly Status: Enum.VirtualDeviceStatus;
	readonly Reason: string;
	readonly StatusTick?: number;
	readonly LastDataTick?: number;
	readonly LastDataAgeTicks?: number;
	readonly StaleAfterTicks?: number;
	readonly Sequence?: number;
	readonly Session?: number;
	readonly SourceSession?: string;
	readonly SourceSequence?: number;
	readonly Profile?: string;
	readonly ExternalSource?: string;
	readonly ServerLocal?: boolean;
}

interface VirtualDeviceDiagnostics {
	readonly Accepted: number;
	readonly Rejected: number;
	readonly Dropped: number;
	readonly Reordered: number;
	readonly Refused: number;
	readonly Cancellations: number;
	readonly Pending: number;
	readonly PendingBytes: number;
	readonly LastRefusal?: string;
	readonly LastMessage?: string;
	readonly Ranges: Readonly<Record<string, { Min: number; Max: number }>>;
}

interface VirtualDeviceError { readonly Reason: string; readonly Message: string; readonly Tick: number; }

type VirtualDeviceSample = Readonly<Record<string, VirtualDeviceFieldValue>>;

declare interface VirtualDeviceConnectedSignal {
	Connect(handler: (device: VirtualDevice, info: VirtualDeviceEventInfo) => void): RBXScriptConnection;
	Once(handler: (device: VirtualDevice, info: VirtualDeviceEventInfo) => void): RBXScriptConnection;
}

declare interface VirtualDeviceDisconnectedSignal {
	Connect(handler: (device: VirtualDevice, reason: string, info: VirtualDeviceEventInfo) => void): RBXScriptConnection;
	Once(handler: (device: VirtualDevice, reason: string, info: VirtualDeviceEventInfo) => void): RBXScriptConnection;
}

declare interface VirtualDeviceDataSignal {
	Connect(handler: (sample: VirtualDeviceSample, info: VirtualDeviceEventInfo) => void): RBXScriptConnection;
	Once(handler: (sample: VirtualDeviceSample, info: VirtualDeviceEventInfo) => void): RBXScriptConnection;
}

declare interface VirtualDeviceValueSignal {
	Connect(handler: (field: string, value: VirtualDeviceFieldValue, previous: VirtualDeviceFieldValue, info: VirtualDeviceEventInfo) => void): RBXScriptConnection;
	Once(handler: (field: string, value: VirtualDeviceFieldValue, previous: VirtualDeviceFieldValue, info: VirtualDeviceEventInfo) => void): RBXScriptConnection;
}

declare interface VirtualDeviceStatusSignal {
	Connect(handler: (status: Enum.VirtualDeviceStatus, reason: string, info: VirtualDeviceEventInfo) => void): RBXScriptConnection;
	Once(handler: (status: Enum.VirtualDeviceStatus, reason: string, info: VirtualDeviceEventInfo) => void): RBXScriptConnection;
}

declare interface VirtualDeviceErrorSignal {
	Connect(handler: (problem: VirtualDeviceError) => void): RBXScriptConnection;
	Once(handler: (problem: VirtualDeviceError) => void): RBXScriptConnection;
}

// One virtual device. The handle `CreateDevice` returns may write. Every other
// handle only reads, and a write through it throws `NotOwner`.
declare interface VirtualDevice {
	readonly Name: string;
	readonly DefinitionName: string;
	readonly LocalPlayer: number;
	readonly IsProducer: boolean;
	// Turns raw data into a record of the schema's fields, once for each sample.
	// It may not wait. Null means raw data already is that record.
	PreprocessData:
		| ((raw: any, source: VirtualDeviceSource) => Record<string, VirtualDeviceFieldValue> | null | undefined)
		| null;
	// One accepted sample, before the changed values are told.
	readonly OnDataReceived: VirtualDeviceDataSignal;
	// One changed field, in schema order.
	readonly OnValueChanged: VirtualDeviceValueSignal;
	readonly OnStatusChanged: VirtualDeviceStatusSignal;
	readonly OnError: VirtualDeviceErrorSignal;
	// Queues raw data for the next tick. False and a reason when a limit refuses it.
	PushData(raw: any, source?: VirtualDeviceSource): [boolean, string | null];
	GetLatestSample(): VirtualDeviceSample | null;
	GetValue(field: string): VirtualDeviceFieldValue;
	GetStatus(): VirtualDeviceStatusSnapshot;
	GetDiagnostics(): VirtualDeviceDiagnostics;
	SetProfile(profile?: VirtualDeviceProfile | null): void;
	// Puts every field back to its default. The next sample connects it again.
	Disconnect(reason?: string): void;
	Destroy(): void;
	// Whether two handles name one device.
	Equals(other: VirtualDevice): boolean;
}

declare interface VirtualDeviceDefinition {
	readonly Name: string;
	readonly Multiplicity: Enum.VirtualDeviceDefinitions;
	readonly Revision: number;
	readonly Fields: readonly VirtualDeviceFieldInfo[];
	// A Singleton takes no name. A Multiple needs one.
	CreateDevice(name?: string | null, options?: VirtualDeviceCreateOptions): VirtualDevice;
	Destroy(): void;
	// Whether two handles name one definition.
	Equals(other: VirtualDeviceDefinition): boolean;
}

// Input devices a script makes: a hand tracker, a wheel, a gesture model.
declare interface VirtualDeviceService {
	readonly OnDeviceConnected: VirtualDeviceConnectedSignal;
	readonly OnDeviceDisconnected: VirtualDeviceDisconnectedSignal;
	DefineDevice(
		name: string,
		multiplicity: Enum.VirtualDeviceDefinitions,
		schema: Record<string, VirtualDeviceFieldSchema>,
		options?: { Revision?: number },
	): VirtualDeviceDefinition;
	GetDefinitions(): VirtualDeviceDefinition[];
	GetDefinition(name: string): VirtualDeviceDefinition | null;
	GetDevices(filter?: {
		Definition?: string;
		LocalPlayer?: number;
		Status?: Enum.VirtualDeviceStatus;
	}): VirtualDevice[];
	GetDevice(definition: string, name?: string | null, localPlayer?: number): VirtualDevice | null;
}

)TS"
		R"TS(// What `AutomationService` looks for. Everything given has to match, and only an
// element that can be seen is found.
interface GuiQuery {
	Name?: string;
	Text?: string;
	TextContains?: string;
	// A class name, such as "TextButton". A class that derives from it matches too.
	Class?: string;
	// Whether a press on it does something.
	Interactive?: boolean;
}

interface AutomationStatus {
	// Whether a request is taken now.
	readonly Available: boolean;
	// Why not: "NoHost", "StoppedByUser" or "NotFocused".
	readonly Reason?: string;
	// This script's inputs that have not been fed.
	readonly Waiting: number;
	// The controls this script holds down.
	readonly Held: number;
	// Inputs fed and requests refused in this world, by every script.
	readonly Fed: number;
	readonly Refused: number;
}

interface HeldInput {
	readonly Keys: readonly string[];
	readonly MouseButtons: readonly string[];
	readonly MousePosition: Vector2;
	readonly Thumbstick1: Vector2;
	readonly Thumbstick2: Vector2;
}

interface CharacterReport {
	readonly Position: Vector3;
	readonly LookVector: Vector3;
	readonly Velocity: Vector3;
	readonly MoveDirection: Vector3;
	readonly State: string;
	readonly Grounded: boolean;
	readonly Health: number;
	readonly MaxHealth: number;
	readonly WalkSpeed: number;
	readonly JumpSpeed: number;
}

declare interface AutomationStoppedSignal {
	Connect(handler: (reason: string) => void): RBXScriptConnection;
	Once(handler: (reason: string) => void): RBXScriptConnection;
}

// Whether a request was taken, and why not: "NoHost", "StoppedByUser", "NotFocused",
// "QueueFull", "RateLimited", "OutsideViewport" or "NotVisible".
type AutomationAnswer = [boolean, string | null];

// Plays the game as the player at this screen would. Client scripts only.
//
// Points are pixels from the top left of the screen, as
// `UserInputService.GetMouseLocation` counts them.
declare interface AutomationService {
	// The player or the host stopped automation. Everything held was let go.
	readonly OnStopped: AutomationStoppedSignal;
	MoveMouse(point: Vector2): AutomationAnswer;
	MoveMouseBy(delta: Vector2): AutomationAnswer;
	// A press and a release one tick later. Without a target, where the pointer is.
	Click(target?: Vector2 | GuiObject | null, button?: Enum.UserInputType): AutomationAnswer;
	MouseDown(button?: Enum.UserInputType): AutomationAnswer;
	MouseUp(button?: Enum.UserInputType): AutomationAnswer;
	Scroll(notches: number): AutomationAnswer;
	// A key of the keyboard, or a gamepad button from `ButtonA` on.
	KeyDown(key: Enum.KeyCode): AutomationAnswer;
	KeyUp(key: Enum.KeyCode): AutomationAnswer;
	TapKey(key: Enum.KeyCode): AutomationAnswer;
	HoldKey(key: Enum.KeyCode, seconds: number): AutomationAnswer;
	// Into the text box that has the keyboard.
	TypeText(text: string): AutomationAnswer;
	// `Thumbstick1` or `Thumbstick2`. Held until it is set again.
	SetThumbstick(stick: Enum.KeyCode, value: Vector2): AutomationAnswer;
	TouchTap(point: Vector2, finger?: number): AutomationAnswer;
	TouchDrag(from: Vector2, to: Vector2, seconds: number, finger?: number): AutomationAnswer;
	// Forgets what this script asked for and lets go of what it holds.
	ReleaseAll(): void;

	GetViewportSize(): Vector2;
	// The middle of what can be seen of an element, or null.
	GetGuiPoint(gui: GuiObject): Vector2 | null;
	// The element a press at a point goes to.
	GetGuiAtPoint(point: Vector2): GuiObject | null;
	// A name, or an object of what has to match. The front one is found first.
	FindGui(query: string | GuiQuery, root?: Instance): GuiObject | null;
	FindAllGui(query: string | GuiQuery, root?: Instance): GuiObject[];
	GetInteractiveGui(root?: Instance): GuiObject[];
	// The pixel, whether it is on the screen, and how far in front of the camera it is.
	WorldToScreen(position: Vector3): [Vector2, boolean, number];
	// What is behind a pixel, looking through the player's own character.
	GetWorldAtPoint(point: Vector2, distance?: number): RaycastResult | null;
	// The parts in view and how far each is, nearest first.
	GetVisibleParts(
		options?: { MaxDistance?: number; MaxParts?: number; Unobstructed?: boolean } | null,
		root?: Instance,
	): [BasePart[], number[]];
	GetCharacterState(): CharacterReport | null;
	GetHeldInput(): HeldInput;
	GetStatus(): AutomationStatus;

	WaitForGui(
		query: string | GuiQuery,
		seconds: number,
		root?: Instance,
	): GuiObject | Promise<GuiObject | null>;
	// Until everything this script asked for was fed and the game had a tick to react.
	// False when time ran out or automation was stopped. 60 seconds when not given.
	WaitUntilIdle(seconds?: number): Promise<boolean>;
}

)TS"
		R"TS(// --- the globals -----------------------------------------------------------

declare const MessagingService: MessagingService;
declare const TeleportService: TeleportService;
declare const MemoryStoreService: MemoryStoreService;
declare const DataStoreService: DataStoreService;
declare const RunService: RunService;
declare const ComputeService: ComputeService;
declare const UpdateCadenceService: UpdateCadenceService;
declare const AffordanceService: AffordanceService;
declare const VirtualDeviceService: VirtualDeviceService;
declare const AutomationService: AutomationService;
declare const VegetationService: VegetationService;
declare const ScatterService: ScatterService;
declare const NodeGraphService: NodeGraphService;
declare const ProceduralService: ProceduralService;
declare const DataSceneService: DataSceneService;
declare const TweenService: TweenService;
declare const Debris: Debris;

// **Every surface service this engine has is in both languages**, and
// `BreakpointService` is not one: it is absent outside a studio and refuses
// a JavaScript chunk outright, which is a debugger feature and not a binding.
declare const CrossWorldService: CrossWorldService;
declare const ContentService: ContentService;
declare const CollectionService: CollectionService;
declare const MaskService: MaskService;
declare const HttpService: HttpService;
declare const WebSocketService: WebSocketService;
declare const ContextActionService: ContextActionService;
declare const SettingsService: SettingsService;
declare const UserInputService: UserInputService;
// The world's `SoundService` instance, which `GetService` also answers.
declare const SoundService: SoundService;
declare const PhysicsService: PhysicsService;
declare const VRService: VRService;

// The world this script runs on. `game` is the universe above it.
declare const workspace: Workspace;

)TS"
		R"TS(// The storage underneath the class tree. See the Luau half for the whole
// argument; the only difference here is that there is no colon call, so the
// world object is not an argument.
interface EngineWorld {
	// Declares a component, or agrees with one already declared with exactly
	// these fields. Returns whether this call created it. A `string` value
	// holds at most 65536 bytes. Legal at any time; a declaration that
	// disagrees with one already held throws.
	DefineComponent(component: string, fields: { [field: string]: string }): boolean;

	HasComponentType(component: string): boolean;

	// The field list a component was declared with, in a shape
	// `DefineComponent` accepts back.
	GetComponentSchema(component: string): { [field: string]: string } | null;
	// Replaces a component's tags. `replicated` shares it with clients, which
	// learn the definition from the server. A world save carries every script
	// component an instance holds, tagged or not.
	SetComponentTags(component: string, tags: string[]): boolean;
	SetComponentFieldTags(component: string, field: string, tags: string[]): boolean;
	ExposeComponentField(component: string, field: string, exposed: boolean): boolean;
	GetComponentMetadata(component: string): {
		Tags: string[];
		Fields: { [field: string]: { Type: string; Tags: string[]; Exposed: boolean } };
	} | null;

	// An entity carrying nothing: no class, no place in the tree, nothing drawn.
	// Still an `Instance`, because an instance is an entity.
	CreateEntity(name?: string): Instance;

	// Every entity carrying all of the named components, in a deterministic
	// order. Naming a component nothing declared is an error rather than an
	// empty result.
	Query(...components: string[]): Instance[];

	// Every entity carrying all included components and none of the excluded
	// components.
	QueryFiltered(include: string[], exclude: string[]): Instance[];

	Count(...components: string[]): number;

	// Calls the last argument once per entity carrying every named component,
	// as `body(entity, value...)`, each value what `GetComponent` answers.
	// Engine components work too. Matches are gathered first, and an entity an
	// earlier call destroyed or stripped is skipped, so a body may write.
	ForEach(
		...args: [...components: string[], body: (entity: Instance, ...values: ({ [field: string]: any } | null)[]) => void]
	): void;

	// `ForEach` as a read-only pass. Every write (`SetComponent`, a property
	// assignment, `Instance.new`, a method not named like a read) throws inside
	// the body, and the visit order is not promised.
	ForEachParallel(
		...args: [...components: string[], body: (entity: Instance, ...values: ({ [field: string]: any } | null)[]) => void]
	): void;
}

declare const World: EngineWorld;

// Engine component names by short name: EngineComponents.Visual is "scene.Visual".
declare const EngineComponents: Readonly<Record<string, string>>;

// A Studio plugin's own `Plugin` instance, matching the Luau half. The plugin
// host installs it, with `Selection`, `ChangeHistoryService` and
// `DockWidgetPluginGuiInfo` below, in a plugin VM and nowhere else.
declare const plugin: Plugin;

// Studio's selection. Each call takes and answers an array of instances.
declare interface SelectionService {
	Get(): Instance[];
	Set(instances: Instance[]): void;
	Add(instances: Instance[]): void;
	Remove(instances: Instance[]): void;
	readonly SelectionChanged: GuiSignal;
}

declare const Selection: SelectionService;

// The universe's rendering profiles. A profile is named by the
// string a world's `RenderingProfile` setting holds.
declare interface RenderPipelineService {
	// Every profile a world can select. A subgraph, which is a profile with an
	// `input` or `output` line, is not one.
	GetProfiles(): string[];
	// Where each moved node sits on the canvas. A node never moved is absent.
	// Null for an unknown profile.
	GetNodePositions(profile: string): { [node: string]: { X: number; Y: number } } | null;
	// What wiring a `from` output into a `to` input drops, such as
	// `("RGBA16F", "RGBA8")`, or null when nothing is lost.
	WhatIsLost(from: string, to: string): string | null;
	// Every node in the order they run, with composites expanded. While a
	// composite waits for an input, the profile's own nodes, composites with the
	// kind `composite`. Null for an unknown profile.
	GetNodes(profile: string): RenderPipelineNode[] | null;
	// What `AddNode` takes: every registered node kind, sorted by `Kind`, then
	// every subgraph, with the category `Subsystem`.
	GetNodeKinds(): RenderPipelineNodeKind[];
	// Every composite that names a subgraph, in every profile.
	GetInstances(subgraph: string): RenderPipelineInstance[];
	// The layers of a frame in the order they draw. Empty for one without layers,
	// null for an unknown profile.
	GetLayers(profile: string): RenderPipelineLayer[] | null;
	// Adds a copy of a subgraph that never changes, called `name@version`, and
	// returns that name. Throws when that version is published with other content.
	PublishSubgraph(subgraph: string): string;

	// The edits. Each is one undoable step in Studio's history, groups into a
	// `ChangeHistoryService` recording like any other edit, and throws with
	// the reason when refused. Every world selecting the profile renders it.

	// Adds a node of a registered kind, or a composite when `kind` names a
	// subgraph, at `(x, y)` with every port unwired.
	AddNode(profile: string, name: string, kind: string, x?: number, y?: number): void;
	MoveNode(profile: string, name: string, x: number, y: number): void;
	SetNodeEnabled(profile: string, name: string, enabled: boolean): void;
	// Gives a node a parameter of its kind, or the default again when absent. A
	// node inside a composite is reached by the name `GetNodes` lists.
	// `precision` sets the width of every output that can take it,
	// `precision.<port>` of one.
	SetNodeParameter(profile: string, name: string, parameter: string, value?: string | number | boolean | null): void;
	// Wires an output into an input of the same resource kind, and returns
	// the resource they now share. An unwired output gets a new resource named
	// `<node>.<port>`. The node that writes moves in front of the one that reads
	// when it ran after it.
	ConnectPorts(profile: string, from: string, output: string, to: string, input: string): string;
	// Leaves one port's row empty.
	DisconnectPort(profile: string, node: string, port: string): void;
	// Adds an empty layer in front of the layer `before`, or last without one.
	AddLayer(profile: string, name: string, before?: string | null): void;
	// Moves a layer with everything in it. Throws when the frame cannot run in that
	// order.
	MoveLayer(profile: string, name: string, before?: string | null): void;
	// Removes a layer that holds nothing.
	RemoveLayer(profile: string, name: string): void;
	// What a hidden layer would have drawn on goes to the next one unchanged.
	SetLayerHidden(profile: string, name: string, hidden: boolean): void;
	// Puts a composite of `subgraph` into a layer, wired to the picture there. `point`
	// is `end` when absent, and `before` and `after` take the name of a node of that
	// layer as `GetNodes` lists it.
	AddEffect(profile: string, name: string, subgraph: string, layer: string, point?: "start" | "end" | "before" | "after" | null, node?: string | null): void;
	MoveEffect(profile: string, name: string, layer: string, point?: "start" | "end" | "before" | "after" | null, node?: string | null): void;
}

// One port binding of a pipeline node. `Resource` is absent for an empty row.
declare interface RenderPipelineBinding {
	Port: string;
	Resource?: string;
}

// One node of a rendering profile, as `RenderPipelineService.GetNodes` reads it.
declare interface RenderPipelineNode {
	Name: string;
	Kind: string;
	Scope: string;
	Enabled: boolean;
	X: number;
	Y: number;
	// Whether the node has been placed at all; an unplaced node sits at 0, 0.
	Moved: boolean;
	Reads: RenderPipelineBinding[];
	Writes: RenderPipelineBinding[];
	Parameters: { [key: string]: string };
	// The composite it came out of, as `outer/inner` when they nest.
	Composite?: string;
	// The subgraph that holds it and its name in there.
	Subgraph?: string;
	SubgraphNode?: string;
}

// One slot of a node kind.
declare interface RenderPipelinePort {
	Name: string;
	Kind: string;
	Format: string;
	Required: boolean;
	Summary: string;
	// The words a precision parameter may give this output. Empty for an input
	// and for an output with a fixed format.
	Precisions: string[];
}

// One node kind or subgraph and its slots.
declare interface RenderPipelineNodeKind {
	Kind: string;
	Label: string;
	Summary: string;
	Category: string;
	// Produces something from nothing, so it needs no input.
	Source: boolean;
	// May appear more than once in one profile.
	Repeatable: boolean;
	Inputs: RenderPipelinePort[];
	Outputs: RenderPipelinePort[];
	// A subgraph's own: the version it states, a hash of its content, and what a
	// composite of it may set.
	Version?: number;
	Revision?: string;
	Parameters?: RenderPipelineParameter[];
}

// A setting a subgraph hands to its composites, and what it drives.
declare interface RenderPipelineParameter {
	Name: string;
	Default: string;
	Targets: { Node: string; Setting: string }[];
}

// One composite of a subgraph. `Path` is `outer/inner` for one inside another
// subgraph, and `Version` the one it was wired for.
declare interface RenderPipelineInstance {
	Profile: string;
	Path: string;
	Version?: number;
}

// One layer of a frame. `Takes` is the image it draws on and `Makes` the one it
// hands on.
declare interface RenderPipelineLayer {
	Name: string;
	Hidden: boolean;
	// Whether the canvas shows its nodes collapsed.
	Closed: boolean;
	Takes?: string;
	Makes?: string;
	Nodes: string[];
	Effects: { Node: string; Point: string; Anchor?: string }[];
}

declare const RenderPipelineService: RenderPipelineService;
declare const ChangeHistoryService: ChangeHistoryService;

// `DockWidgetPluginGuiInfo.new(...)`, a plain object rather than an instance.
interface DockWidgetPluginGuiInfo {
	InitialDockState?: string;
	InitialEnabled?: boolean;
	InitialEnabledShouldOverrideRestore?: boolean;
	FloatingXSize?: number;
	FloatingYSize?: number;
	MinWidth?: number;
	MinHeight?: number;
}

declare const DockWidgetPluginGuiInfo: {
	new: (
		initialDockState?: Enum.InitialDockState | string,
		initialEnabled?: boolean,
		initialEnabledShouldOverrideRestore?: boolean,
		floatingXSize?: number,
		floatingYSize?: number,
		minWidth?: number,
		minHeight?: number
	) => DockWidgetPluginGuiInfo;
};

// An alias for `null`, because this is a Roblox-shaped API and a Roblox author
// writes `part.Parent = nil`. A third empty value would be a footgun wearing a
// familiar name, so it is not one.
declare const nil: null;

declare function print(...values: unknown[]): void;
declare function warn(...values: unknown[]): void;
declare function typeOf(value: unknown): string;
declare function time(): number;
declare function tick(): number;

declare const task: {
	wait: (seconds?: number) => number;
	spawn: (callback: (...args: unknown[]) => void, ...args: unknown[]) => void;
	defer: (callback: (...args: unknown[]) => void, ...args: unknown[]) => void;
	delay: (seconds: number, callback: (...args: unknown[]) => void) => void;
	cancel: (handle: unknown) => void;
};

)TS";

	// The TypeScript declaration file.
	std::string TypeScriptDeclarations() {
		std::ostringstream out;
		out << "// Generated by mono.tools/bindings. Do not edit by hand.\n";
		out << "//\n";
		out << "// What a TypeScript author can name, typed. TypeScript is the typed\n";
		out << "// authoring surface over the JavaScript VM -- it erases its types by\n";
		out << "// design, so this describes what the bindings expose and nothing about\n";
		out << "// how a value is represented at run time.\n";
		out << "//\n";
		out << "// This is a type root: a `tsconfig.json` lists it in place of\n";
		out << "// `@rbxts/types`. The one in the repository root already does, and\n";
		out << "// `bunx tsc --noEmit` is what checks a script against it.\n";
		out << "//\n";
		out << "// Written alongside the Luau declarations by one program. Where the two\n";
		out << "// disagree -- `game.GetService(\"Workspace\")`, the `RunService`\n";
		out << "// predicates -- they disagree because the two VMs do, and each file says\n";
		out << "// what its own VM installs rather than what the other one has.\n\n";

		out << TYPESCRIPT_PRELUDE;

		// The enums, for the reason the Luau file declares them: a property
		// typed `Enum.Material` needs `Material` to exist.
		//
		// **A branded interface per enum**, so `Enum.Material.Plastic` and
		// `Enum.EasingStyle.Linear` are not assignable to one another. Without
		// the brand every `EnumItem` would be interchangeable, and the wrong-enum
		// mistake the run time refuses would compile.
		out << "declare interface EnumItem { readonly Name: string; readonly EnumType: string; ";
		out << "Equals(other: EnumItem): boolean; }\n\n";

		// **One namespace holding both declaration spaces**, which is what makes
		// `Enum.Material` a type here where the Luau half could only have the
		// alias. TypeScript keeps types and values in separate namespaces, so an
		// `interface Material` and a `const Material` under `namespace Enum` are
		// one name meaning two things rather than a redeclaration - the type in a
		// type position, the table of members in an expression.
		//
		// **The brand stays.** `__enum` is what stops `Enum.Material.Plastic` and
		// `Enum.EasingStyle.Linear` being assignable to one another; without it
		// every `EnumItem` is interchangeable and the wrong-enum mistake the run
		// time refuses would compile. Moving the interface inside the namespace
		// changed where it is spelled and nothing about what it does.
		out << "declare namespace Enum {\n";
		for (const engine::core::Name enumName : SortedEnums()) {
			out << "\tinterface " << enumName.Text() << " extends EnumItem { ";
			out << "readonly __enum: \"" << enumName.Text() << "\"; }\n";
		}
		out << "\n";
		for (const engine::core::Name enumName : SortedEnums()) {
			// Members are typed by the bare name rather than `Enum.Material`,
			// because inside the namespace the bare name is already this
			// interface. Both spell the same type; the short one is what a reader
			// of a generated file wants to see repeated a few hundred times.
			out << "\tconst " << enumName.Text() << ": {\n";
			for (const engine::core::Name member : engine::ecs::EnumTable::MembersOf(enumName)) {
				out << "\t\treadonly " << member.Text() << ": " << enumName.Text() << ";\n";
			}
			out << "\t};\n";
		}
		out << "}\n\n";

		out << TYPESCRIPT_DATATYPES << "\n" << TS_MATH_DECLARATION;

		out << "// --- the class tree -------------------------------------------------------\n\n";
		for (const ClassId id : AllClasses()) {
			const ClassInfo &info = Classes::Describe(id);
			const std::string name(info.Name.Text());

			if (!info.Retired.empty()) out << "/** @deprecated " << info.Retired << " */\n";
			out << "declare interface " << name;
			if (info.Parent.IsValid()) {
				out << " extends " << Classes::Describe(info.Parent).Name.Text();
			}
			out << " {\n";

			// **The root's `Name` is not written by hand either, and this one was
			// actively wrong rather than merely redundant.** It emitted
			// `readonly Name: string;` on `Instance` - which then declared
			// `Name: string;` again from the property loop, because `Name` has
			// been a real property since v0.5. Two declarations of one member
			// that *disagree about whether it can be assigned*, in the file whose
			// whole job is to tell an author what they may write.
			//
			// A Roblox script sets `.Name`, so the property's own answer -
			// writable - is the right one, and it is the one that survives now
			// that nothing competes with it.
			for (const PropertyDescriptor &property : OwnProperties(info)) {
				// Left out for the reason the Luau half above gives.
				if (!property.Scriptable) {
					continue;
				}

				out << "\t";
				if (!property.Writable) {
					out << "readonly ";
				}
				out << property.Name.Text() << ": " << TypeScriptType(property);
				if (property.Nullable && property.Type == PropertyType::Reference) out << " | null";
				out << ";\n";
			}

			// The host members, for the reason the Luau half states: they
			// project onto no component, so the loop above cannot find them and
			// declaring components so that it could is the change
			// `script/AGENTS.md` says to refuse.
			if (name == "Instance") {
				out << "\treadonly Changed: ChangedSignal;\n";
				out << "\tIsA(className: string): boolean;\n";

				// The tags, for the reason the Luau half states - including
				// `GetTags`, which was the missing quarter of the set.
				out << "\tAddTag(tag: string): boolean;\n";
				out << "\tRemoveTag(tag: string): boolean;\n";
				out << "\tHasTag(tag: string): boolean;\n";
				out << "\tGetTags(): string[];\n";

				out << "\tDestroy(): void;\n";
				out << "\tClone(): Instance;\n";
				out << "\tGetChildren(): Instance[];\n";
				out << "\tGetDescendants(): Instance[];\n";

				// The lookups, matching the Luau half - six of the seven had
				// never been declared and the seventh was declared without its
				// second argument. `null` rather than `undefined` because that is
				// what a JavaScript lookup answers for nothing found.
				out << "\tFindFirstChild(name: string, recursive?: boolean): Instance | null;\n";

				// **The required timeout of the Luau half, plus the one thing a
				// JavaScript author has to know: this may or may not be a promise.**
				// A child that is already there is answered directly and a wait is a
				// `Promise` the barrier resolves, so `await` is what reads either -
				// and the union is what says so. A bare `Promise<Instance | null>`
				// would have typechecked a `.then` that fails on the direct answer,
				// which is the same class of lie as an optional timeout.
				out << "\tWaitForChild(name: string, timeout: number): Instance | Promise<Instance | null> | "
					   "null;\n";
				out << "\tFindFirstChildOfClass(className: string): Instance | null;\n";
				out << "\tFindFirstChildWhichIsA(className: string, recursive?: boolean): Instance | null;\n";
				out << "\tFindFirstChildWhichHasComponent(component: string, recursive?: boolean): "
					   "Instance | null;\n";
				out << "\tFindFirstChildWhichHasComponents(components: string[], recursive?: boolean): "
					   "Instance | null;\n";
				out << "\tFindFirstAncestor(name: string): Instance | null;\n";
				out << "\tFindFirstAncestorOfClass(className: string): Instance | null;\n";
				out << "\tFindFirstAncestorWhichIsA(className: string): Instance | null;\n";
				out << "\tGetFullName(): string;\n";

				out << "\tIsDescendantOf(ancestor: Instance): boolean;\n";
				out << "\tIsAncestorOf(descendant: Instance): boolean;\n";
				out << "\tClearAllChildren(): void;\n";
				out << "\tEmit(count: number): void;\n";
				out << "\tStamp(place: CFrame, part?: Instance | null): boolean;\n";

				// The pivot pair, matching the Luau half and declared in the
				// same place for the same reason.
				out << "\tGetPivot(): CFrame;\n";
				out << "\tPivotTo(target: CFrame): void;\n";

				// The batch pair, matching the Luau half.
				out << "\tBulkMoveTo(parts: Instance[], placements: CFrame[]): void;\n";
				out << "\tBulkPivotTo(parts: Instance[], targets: CFrame[]): void;\n";
				out << "\tGetPropertyChangedSignal(property: string): PropertyChangedSignal;\n";

				// Ownership, matching the Luau half. `Instance` rather than a
				// `Player` type for the reason given there, and `null` rather
				// than `undefined` because `null` is what `GetNetworkOwner`
				// returns for a server-owned body.
				// The `Players` pair, matching the Luau half.
				out << "\treadonly ChildAdded: InstanceSignal;\n";
				out << "\treadonly ChildRemoved: InstanceSignal;\n";
				out << "\treadonly DescendantAdded: InstanceSignal;\n";
				out << "\treadonly DescendantRemoving: InstanceSignal;\n";
				out << "\treadonly AncestryChanged: AncestrySignal;\n";
				out << "\treadonly PlayerAdded: InstanceSignal;\n";
				out << "\treadonly PlayerRemoving: InstanceSignal;\n";

				// A player's own pair, matching the Luau half and declared on
				// `Instance` for the reason given there.
				out << "\treadonly CharacterAdded: InstanceSignal;\n";
				out << "\treadonly CharacterRemoving: InstanceSignal;\n";
				out << "\tGetPlayers(): Instance[];\n";
				out << "\tGetPlayerByUserId(userId: number): Instance | undefined;\n";

				// The two the neutral method layer added first. Declared here as
				// well as on the Luau side because they are genuinely bound in
				// both languages now - which is what that layer is for, and is
				// the opposite of the nine it started by closing, where this file
				// declared methods JavaScript did not have.
				out << "\tEquals(other: Instance): boolean;\n";
				out << "\tGetPlayerFromCharacter(character: Instance): Instance | undefined;\n";
				out << "\tLoadCharacter(): Instance | undefined;\n";
				out << "\tAddAccessory(accessory: Instance): boolean;\n";
				out << "\tCutTo(frame: CFrame): boolean;\n";
				out << "\tViewportPointToRay(x: number, y: number, depth?: number): Ray;\n";

				out << "\tKeepWorldAwake(reason: string): void;\n";
				out << "\tLetWorldSleep(): void;\n";
				out << "\tIsKeepingWorldAwake(): boolean;\n";
				out << "\tSetNetworkOwner(player?: Instance | null): void;\n";
				out << "\tGetNetworkOwner(): Instance | null;\n";
				out << "\tGetLinearVelocity(): Vector3;\n";
				out << "\tGetAngularVelocity(): Vector3;\n";
				out << "\t// What pulls this part, a `GravityController` over it included, and its way up.\n";
				out << "\tGetGravity(): Vector3;\n";
				out << "\tGetGravityUp(): Vector3;\n";
				out << "\tGetAppliedForce(): Vector3;\n";
				out << "\tGetAppliedTorque(): Vector3;\n";
				out << "\tSetLinearVelocity(velocity: Vector3): void;\n";
				out << "\tSetAngularVelocity(velocity: Vector3): void;\n";
				out << "\tApplyImpulse(impulse: Vector3): void;\n";
				out << "\tApplyImpulseAtPosition(impulse: Vector3, position: Vector3): void;\n";
				out << "\tApplyAngularImpulse(impulse: Vector3): void;\n";
				out << "\t// A constraint's load over the last physics step, newtons and newton metres.\n";
				out << "\tGetConstraintForce(): number;\n";
				out << "\tGetConstraintTorque(): number;\n";
				out << "\tSetAppliedForce(force: Vector3): void;\n";
				out << "\tSetAppliedTorque(torque: Vector3): void;\n";
				out << "\t// WeatherCompute only. Missing, disabled or unavailable models return null.\n";
				out << "\tSample(positionMetres: Vector3, groundHeightMetres?: number | null): WeatherSample "
					   "| null;\n";
				out << "\t// WeatherVortex only. Null while it is disabled or outside a WeatherCompute.\n";
				out << "\tSampleVortex(positionMetres: Vector3): WeatherVortexSample | null;\n";
				out << "\tSetSpawnSamples(samples: ArrayBuffer): boolean;\n";
				out << "\tSetLayer(index: number, colour: Color3, alpha: number, size: number, acceleration: "
					   "Vector3): boolean;\n";
				out << "\tBreak(): number;\n";
				out << "\t// BreakGroup only. Breaks one piece off and lets go what it held up.\n";
				out << "\tBreakPiece(piece: Instance): number;\n";
				out << "\t// BreakGroup only. Replaces a Block part with a grid of welded pieces, held up "
					   "by\n";
				out << "\t// `foundation`. Answers how many were made.\n";
				out << "\tBakePieces(part: Instance, divisions: Vector3, foundation?: Instance): number;\n";

				// The one door onto `LocalTransparency`, matching the Luau half
				// and for the same reason declared there.
				out << "\tSetLocalTransparency(value: number): void;\n";
				out << "\tGetPortalTransit(): [number, CFrame, number];\n";
				out << "\tGetRenderCFrame(): CFrame;\n";

				// The `EditableMesh` core, matching the Luau half and for
				// the same reason declared there.
				out << "\tAddVertex(position: Vector3, normal?: Vector3, uv?: Vector2): number;\n";
				out << "\tAddTriangle(a: number, b: number, c: number): number | undefined;\n";
				out << "\tRemoveTriangle(triangle: number): boolean;\n";
				out << "\tSetVertexPosition(vertex: number, position: Vector3): boolean;\n";
				out << "\tSetVertexNormal(vertex: number, normal: Vector3): boolean;\n";
				out << "\tSetVertexUV(vertex: number, uv: Vector2): boolean;\n";
				out << "\tSetVertexColor(vertex: number, colour: Color3, alpha?: number): boolean;\n";
				out << "\tSetGeometry(vertices: { Position: Vector3; Normal?: Vector3; UV?: Vector2; "
					   "Color?: Color3; Alpha?: number; Joints?: number[]; Weights?: number[] }[], indices: "
					   "number[]): Promise<boolean>;\n";
				out << "\tSetGeometryFromBuffer(layout: EditableMeshBufferLayout, vertices: ArrayBuffer | "
					   "ArrayBufferView, indices: ArrayBuffer | ArrayBufferView): Promise<boolean>;\n";
				out << "\tSetGeometryFromMesh(mesh: MathMesh): boolean;\n";
				out << "\tSetGeometryFromFields(layout: EditableMeshBufferLayout, fields: { at: number; "
					   "type: string; "
					   "components: number; source: number; offset?: number; stride?: number; from: string; "
					   "rows?: number; "
					   "rowOffset?: number; multiply?: number; divide?: number }[], indices: ArrayBuffer | "
					   "ArrayBufferView, "
					   "...sources: (ArrayBuffer | ArrayBufferView)[]): Promise<boolean>;\n";
				out << "\tSetVertexSkin(vertex: number, joints: number[], weights: number[]): boolean;\n";
				out << "\tGetVertexSkin(vertex: number): { Joints: number[]; Weights: number[] } | null;\n";
				out << "\tSetVertexAttribute(vertex: number, channel: number, values: number[]): boolean;\n";
				out << "\tSetVertexStreamFromBuffer(field: \"Position\" | \"Normal\" | \"UV\" | "
					   "\"Color\" | \"Attribute0\" | \"Attribute1\" | \"Attribute2\" | \"Attribute3\" | "
					   "\"Weld\", buffer: ArrayBuffer | ArrayBufferView, first?: number, count?: number): "
					   "boolean;\n";
				out << "\tRecalculateNormals(first?: number, count?: number): boolean;\n";
				out << "\tSetBones(bones: Instance[]): void;\n";
				out << "\tClear(): boolean;\n";

				// AnimationBuffer uses ArrayBuffer here for the same owned byte block
				// Luau exposes as buffer.
				out << "\t/** Each keyframe is little-endian: joint u16 at 0, reserved u16 at 2, "
					   "time f32 at 4, position xyz at 8, and quaternion xyzw at 20. */\n";
				out << "\tBakeAnimation(duration: number, keyframes: ArrayBuffer): boolean;\n";
				out << "\tSetAnimationData(data: ArrayBuffer): boolean;\n";
				out << "\tGetAnimationData(): ArrayBuffer;\n";
				out << "\tClearAnimationData(): boolean;\n";
				out << "\tSetMarkers(markers: { Name: string; Time: number }[]): boolean;\n";
				out << "\tGetMarkers(): { Name: string; Time: number }[];\n";

				// Animator and AnimationTrack playback, matching the Luau half.
				out << "\tLoadAnimation(animation: Instance): Instance;\n";
				out << "\tPlay(fadeTime?: number, weight?: number, speed?: number): void;\n";
				out << "\tStop(fadeTime?: number): void;\n";
				out << "\tAdjustSpeed(speed: number): void;\n";
				out << "\tAdjustWeight(weight: number, fadeTime?: number): void;\n";
				out << "\tGetMarkerReachedSignal(name: string): MarkerReachedSignal;\n";
				out << "\tSetMask(bones?: string[] | null, includeDescendants?: boolean): void;\n";
				out << "\tGetMask(): string[];\n";
				// Motion matching, retargeting, compression and faces, matching the
				// Luau half.
				out << "\t/** MotionDatabase only. With no rig, the built-in walking's own. */\n";
				out << "\tBuildLocomotion(rig?: Instance | null, maximumError?: number): void;\n";
				out << "\t/** MotionDatabase only. Bakes its own Animation children. */\n";
				out << "\tBuildFromClips(rig?: Instance | null, options?: MotionBuildOptions): void;\n";
				out << "\tGetClips(): { Name: string; Duration: number; Looped: boolean; Frames: number "
					   "}[];\n";
				out << "\tGetLocomotionRig(): { Name: string; Parent: number; Rest: CFrame }[];\n";
				out << "\t/** Animator only. The answer is an AnimationTrack that picks its own clip. */\n";
				out << "\tLoadMotionMatcher(database: Instance): Instance;\n";
				out << "\tGetMatchInfo(): MotionMatchInfo;\n";
				out << "\t/** RetargetProfile only. Answers how many bones were paired. */\n";
				out << "\tMatchRigs(source?: Instance | null, target?: Instance | null): number;\n";
				out << "\tSetBone(source: string, target?: string | null, adjust?: CFrame): void;\n";
				out << "\tGetBones(): { Source: string; Target: string; Adjust: CFrame }[];\n";
				out << "\tRetargetClip(animation: Instance, parent?: Instance): Instance;\n";
				out << "\t/** AnimationBuffer only. Answers the greatest error measured, in metres. */\n";
				out << "\tCompressClip(rig?: Instance | null, maximumError?: number): number;\n";
				out << "\t/** Any part with a mesh. No weight clears it. */\n";
				out << "\tSetMorphWeight(target: string, weight?: number): void;\n";
				out << "\tGetMorphWeight(target: string): number;\n";
				out << "\tGetMorphTargets(): string[];\n";
				out << "\t/** EditableMesh only. Positions and normals are changes from the vertex. */\n";
				out << "\tSetMorphTarget(name: string, vertices?: number[], positions?: Vector3[], normals?: "
					   "Vector3[]): void;\n";
				out << "\t/** FaceController only. No cues stops talking. */\n";
				out << "\tSayLine(cues?: { Time: number; Viseme: string; Weight?: number }[], duration?: "
					   "number): void;\n";
				out << "\tIsSpeaking(): boolean;\n";
				out << "\tSetPose(name: string, weights?: { [target: string]: number }): void;\n";
				out << "\tGetPose(name: string): { [target: string]: number };\n";
				out << "\tGetPoses(): string[];\n";
				out << "\treadonly DidLoop: AnimationTrackSignal;\n";
				out << "\treadonly Stopped: AnimationTrackSignal;\n";

				// ClothLattice, matching the Luau half.
				out << "\tGetParticles(): Vector3[];\n";
				out << "\tGetParticleUVs(): Vector3[];\n";
				out << "\tGetParticle(column: number, row: number): Vector3 | undefined;\n";
				out << "\tPushParticle(column: number, row: number, velocity: Vector3): boolean;\n";
				out << "\tPlaceParticle(column: number, row: number, position: Vector3): boolean;\n";
				out << "\tGetParticleVelocity(column: number, row: number): Vector3 | undefined;\n";
				out << "\tFindNearestParticle(point: Vector3): { Column: number; Row: number; Distance: "
					   "number } | undefined;\n";
				out << "\tPinParticle(column: number, row: number, pinned?: boolean): boolean;\n";
				out << "\tGetTornCount(): number;\n";
				out << "\tMend(): number;\n";
				out << "\tReset(): boolean;\n";
				out << "\tGetPieces(): { Id: number; Held: boolean; Particles: number; "
					   "Stretch: number }[];\n";
				out << "\tGetParticlePieces(): number[];\n";
				out << "\tDropPiece(id: number): boolean;\n";
				out << "\tGetStretch(): number[];\n";
				// IK bone controllers, matching the Luau half.
				out << "\tSolve(): boolean;\n";
				out << "\tGetChain(): Instance[];\n";
				out << "\tSetChain(bones: Instance[]): boolean;\n";
				out << "\tAddBone(bone: Instance): boolean;\n";
				out << "\tClearChain(): void;\n";
				out << "\tGetBoneInterpolations(alpha?: number): { Index: number; Previous: CFrame; Current: "
					   "CFrame; "
					   "Interpolated?: CFrame }[];\n";
				out << "\tGetTargetError(): number | undefined;\n";
				// SoftBody, matching the Luau half.
				out << "\tGetDeformedVertices(): Vector3[];\n";
				out << "\tGetDisplacements(): number[];\n";
				out << "\tPoke(point: Vector3, radius: number, velocity: Vector3): number;\n";
				out << "\tFindNearestVertex(point: Vector3): { Vertex: number; Distance: number } | "
					   "undefined;\n";
				out << "\tGetVertexVelocity(vertex: number): Vector3 | undefined;\n";
				out << "\tPlaceVertex(vertex: number, position: Vector3): boolean;\n";
				out << "\tPinVertex(vertex: number, pinned?: boolean): boolean;\n";
				out << "\tGetVolumeRatio(): number | undefined;\n";
				out << "\tGetLatticeNodes(region: number): Vector3[];\n";
				out << "\tSetRestOffsets(region: number, direction: Vector3, offsets: Vector3[]): boolean;\n";
				// The post-skin stage, matching the Luau half.
				out << "\tGetDeformedPositionsAsync(): Vector3[];\n";
				out << "\tGetDeformedAttributesAsync(channel: number): number[];\n";
				out << "\tGetDeformedReadTime(): number;\n";
				out << "\tGetContacts(): { Contactor: string; Point: Vector3; Normal: Vector3; "
					   "Depth: number; Pressure: number }[];\n";
				out << "\tGetContactors(): Instance[];\n";
				out << "\treadonly Touched: InstanceSignal;\n";
				out << "\treadonly TouchEnded: InstanceSignal;\n";
				// MeshTracker, matching the Luau half.
				out << "\tTrackVertex(vertex: number): Instance;\n";
				out << "\tTrackTriangle(triangle: number, weights?: Vector3, normalOffset?: number): "
					   "Instance;\n";
				out << "\tTrackClosest(point: Vector3): Instance | undefined;\n";
				out << "\tTrackSurface(count: number, seed?: number): Instance[];\n";
				// A MeshPart's mesh as it stands, matching the Luau half.
				out << "\tRaycastMesh(origin: Vector3, direction: Vector3, limit?: number): { Triangle: "
					   "number; A: number; "
					   "B: number; C: number; Distance: number; Position: Vector3; Normal: Vector3; U: "
					   "number; V: number; "
					   "Color: Color3 } | undefined;\n";
				out << "\tGetVertexPosition(vertex: number): Vector3 | undefined;\n";
				out << "\tGetVertexPositions(): Vector3[];\n";
				out << "\tGetTriangleVertices(triangle: number): number[] | undefined;\n";
				// WaterBody, matching the Luau half.
				out << "\tGetSurfaceAt(position: Vector3): WaterSample | null;\n";
				out << "\tGetVolume(): number;\n";
				out << "\tAddWater(cubicMetres: number, position?: Vector3, radius?: number): boolean;\n";
				out << "\tGetWaterContact(): { Body: Instance; Submerged: number; SurfaceHeight: number; "
					   "Impact: number } | null;\n";
				// SurfaceWetness, matching the Luau half.
				out << "\tSplash(point: Vector3, radius: number, amount?: number): void;\n";
				out << "\tWipe(point: Vector3, radius: number): void;\n";
				out << "\tSetDrops(drops: ArrayBuffer): void;\n";
				out << "\tGetWetness(at?: Vector3 | Vector2): { Film: number; Soak: number; Drops: number; "
					   "Covered: "
					   "number; Readings: number };\n";

				// The `EditableImage` core, matching the Luau half.
				out << "\tResize(width: number, height: number): boolean;\n";
				out << "\tDrawRectangle(position: Vector2, size: Vector2, colour: Color3, transparency?: "
					   "number): boolean;\n";
				out << "\tDrawLine(from: Vector2, to: Vector2, colour: Color3, transparency?: number): "
					   "boolean;\n";
				out << "\tDrawCircle(centre: Vector2, radius: number, colour: Color3, transparency?: "
					   "number): boolean;\n";
				out << "\t/** Copied row-major top-first RGBA8 pixels: linear RGB UNORM8 and straight "
					   "alpha.\n";
				out << "\t * FromBuffer requires exactly Size.X * Size.Y * 4 bytes and returns false for a "
					   "length mismatch.\n";
				out << "\t * Buffers above the 64 MiB image ceiling raise before the image changes. */\n";
				out << "\tToBuffer(): ArrayBuffer;\n";
				out << "\tFromBuffer(buffer: ArrayBuffer): boolean;\n";
				out << "\t/** Bounded 1920x1080 imports; malformed data leaves the image unchanged. */\n";
				out << "\tFromBase64(encoded: string, format: 'rgba8' | 'png' | 'jpeg'): boolean;\n";
				out << "\tFromEncodedBuffer(buffer: ArrayBuffer, format: 'png' | 'jpeg'): boolean;\n";
				out << "\t/** Raw RGBA8 bytes in current image space; empty string on export refusal. */\n";
				out << "\tToBase64(): string;\n";
				out << "\tToEncodedBuffer(format?: 'png'): ArrayBuffer | undefined;\n";
				out << "\tToGltf(): ArrayBuffer | undefined;\n";
				out << "\tFromGltf(bytes: ArrayBuffer, mesh?: number): boolean;\n";

				// Attributes, matching the Luau half. The union is the same
				// closed set and for the same reason.
				out << "\tGetAttribute(name: string): EngineAttribute | null;\n";
				out << "\tSetAttribute(name: string, value: EngineAttribute | null): void;\n";
				out << "\t/** ImageGraph overrides; null restores the graph default. */\n";
				out << "\tSetInput(name: string, value: number | boolean | Color3 | string | null): void;\n";
				out << "\tGetInput(name: string): number | boolean | Color3 | string | null;\n";
				out << "\tGetImage(output?: string): string;\n";
				out << "\t/** ImageGraph JSON authored at runtime; validated like cooked content, null "
					   "clears. */\n";
				out << "\tSetGraphDocument(document: string | null): void;\n";
				out << "\tGetGraphDocument(): string;\n";
				out << "\t/** Drops an ImageGraph's cached images; hosts evaluate it again from scratch. "
					   "*/\n";
				out << "\tClearCache(): void;\n";
				out << "\t/** CPU-evaluated texels of an ImageGraph output in its format, or an "
					   "EditableImage's "
					   "RGBA8; null when a graph source cannot resolve in this world. */\n";
				out << "\tReadImage(output?: string): ArrayBuffer | null;\n";
				out << "\t/** Material UDIM set for one texture slot such as ColorMap; null or {} clears it. "
					   "*/\n";
				out << "\tSetTileTextures(slot: string, tiles: { [tile: number]: string } | null): void;\n";
				out << "\t/** A value the part's shader declares with #pragma parameter; null restores its "
					   "default. */\n";
				out << "\tSetMaterialParameter(name: string, value: number | Vector2 | Vector3 | Color3 | "
					   "Rect | null): "
					   "void;\n";
				out << "\t/** A texture it declares with #pragma texture: one content id or a UDIM set. */\n";
				out << "\tSetMaterialTexture(name: string, content: string | { [tile: number]: string } | "
					   "null): "
					   "void;\n";
				out << "\tGetAttributes(): { [name: string]: EngineAttribute };\n";
				out << "\tGetAttributeChangedSignal(name: string): PropertyChangedSignal;\n";

				// The storage underneath, matching the Luau half and declared in
				// the same place for the same reason: the method table is one
				// table, so a declaration on a subclass would type-check
				// something the run time does not enforce.
				out << "\tSetComponent(component: string, values?: { [field: string]: any }): void;\n";
				out << "\tGetComponent(component: string): { [field: string]: any } | null;\n";
				out << "\tHasComponent(component: string): boolean;\n";
				out << "\tRemoveComponent(component: string): void;\n";
				out << "\tGetComponents(): string[];\n";

				// The 2D tree's input, on `Instance` for the reason the Luau
				// half states at length: the run time answers them for any
				// instance, and a type narrower than the run time refuses code
				// the engine accepts.
				out << "\treadonly Activated: GuiSignal;\n";

				// Roblox's second name for the one event, matching the Luau half.
				out << "\treadonly MouseButton1Click: GuiSignal;\n";
				out << "\treadonly MouseButton1Down: GuiSignal;\n";
				out << "\treadonly MouseButton1Up: GuiSignal;\n";
				out << "\treadonly OnMouse1Down: GuiSignal;\n";
				out << "\treadonly OnMouse1Up: GuiSignal;\n";
				out << "\treadonly OnMouse1Changed: PointerSignal;\n";
				out << "\treadonly MouseButton2Click: GuiSignal;\n";
				out << "\treadonly MouseButton2Down: GuiSignal;\n";
				out << "\treadonly MouseButton2Up: GuiSignal;\n";
				out << "\treadonly OnMouse2Down: GuiSignal;\n";
				out << "\treadonly OnMouse2Up: GuiSignal;\n";
				out << "\treadonly OnMouse2Changed: PointerSignal;\n";

				out << "\treadonly InputBegan: InputObjectSignal;\n";
				out << "\treadonly InputChanged: InputObjectSignal;\n";
				out << "\treadonly InputEnded: InputObjectSignal;\n";
				out << "\treadonly MouseEnter: PointerSignal;\n";
				out << "\treadonly MouseLeave: PointerSignal;\n";
				out << "\treadonly MouseMoved: PointerSignal;\n";

				// A `UIDragDetector`'s three, on `Instance` and inert anywhere
				// else - the Luau half says why.
				out << "\treadonly DragStart: DragSignal;\n";
				out << "\treadonly DragContinue: DragSignal;\n";
				out << "\treadonly DragEnd: DragSignal;\n";

				// A `TextBox`'s pair, on `Instance` and inert anywhere else -
				// the Luau half says why.
				out << "\treadonly Focused: FocusSignal;\n";
				out << "\treadonly FocusLost: FocusLostSignal;\n";

				// The interface surface, matching the Luau half - including the
				// `UDim2 | Vector3` goal, which is the target's own property type
				// rather than Roblox's narrower one.
				out << "\tGetGuiObjectsAtPosition(x: number, y: number): Instance[];\n";

				// `Enum.EasingStyle` rather than `Enum_EasingStyle`, which is the
				// one spelling difference between the two declaration files: the
				// TypeScript half puts the enums in a namespace where the Luau
				// half prefixes them.
				const char *const tweenTail =
					"easingDirection?: Enum.EasingDirection, easingStyle?: Enum.EasingStyle, "
					"time?: number, override?: boolean, callback?: () => void): boolean;\n";

				out << "\tTweenPosition(endPosition: UDim2 | Vector3, " << tweenTail;
				out << "\tTweenSize(endSize: UDim2 | Vector3, " << tweenTail;
				out << "\tTweenSizeAndPosition(endSize: UDim2 | Vector3, endPosition: UDim2 | Vector3, "
					<< tweenTail;
			}
			if (name == "NodeCanvas") {
				out << "\tConnect(output: NodeCanvasPort, input: NodeCanvasPort): NodeCanvasLink;\n";
				out << "\tDisconnect(input: NodeCanvasPort): boolean;\n";
				out << "\tRefreshGroups(): number;\n";
				out << "\treadonly InsertRequested: NodeInsertSignal;\n";
			}
			if (name == "RenderCamera") out << "\tRender(): void;\n";
			if (name == "GuiService") {
				out << "\tGetGuiInset(): [Vector2, Vector2];\n";
				out << "\tGetInsetArea(screenInsets: Enum.ScreenInsets): Rect;\n";
				out << "\tIsTenFootInterface(): boolean;\n";
			}
			if (name == "VisualEffect") {
				out << "\tPlay(): void;\n";
				out << "\tStop(clear?: boolean): void;\n";
				// Every instance type also has an animation track's form, and TypeScript
				// wants an interface to keep what it extends.
				out << "\tStop(fadeTime?: number): void;\n";
			}
			if (name == "Sound") {
				for (const char *method : {"Play", "Pause", "Resume", "Stop"})
					out << "\t" << method << "(): void;\n";
				for (const char *signal : {"Loaded", "Played", "Paused", "Resumed", "Stopped", "Ended"})
					out << "\treadonly " << signal << ": SoundSignal;\n";
				out << "\treadonly DidLoop: SoundLoopSignal;\n";
			}
			if (name == "PhysicalParticleField")
				out << "\treadonly OnParticleCollision: ParticleCollisionSignal;\n";
			if (name == "VideoFrame") {
				out << "\tPause(): void;\n";
				for (const char *signal : {"Loaded", "Played", "Paused", "DidLoop", "Ended"}) {
					out << "\treadonly " << signal << ": VideoSignal;\n";
				}
			}
			if (name == "GuiButton") {
				// This is narrower than the shared method table on purpose. The
				// runtime refuses a non-button receiver, so declaring it on
				// `Instance` would type-check a call that cannot succeed.
				out << "\tEmulateClick(): void;\n";
				out << "\tVirtualLeftClick(): void;\n";
				out << "\tVirtualLeftHold(): void;\n";
				out << "\tVirtualLeftRelease(): void;\n";
				out << "\tVirtualRightClick(): void;\n";
				out << "\tVirtualRightHold(): void;\n";
				out << "\tVirtualRightRelease(): void;\n";
			}
			if (name == "TextLabel" || name == "TextButton" || name == "TextBox") {
				out << "\tSetLocalizedStringArgument(name: string, value: string): void;\n";
				out << "\tSetLocalizedNumberArgument(name: string, value: number): void;\n";
				out << "\tSetLocalizedDateArgument(name: string, unixSeconds: number): void;\n";
				out << "\tClearLocalizedArgument(name: string): void;\n";
			}
			if (name == "GuiObject") {
				out << "\tVirtualHover(): void;\n";
				out << "\tVirtualUnhover(): void;\n";
				out << "\tVirtualMove(x: number, y: number): void;\n";
			}
			if (name == "ScrollingFrame") {
				out << "\tVirtualScroll(notches: number): void;\n";
			}
			if (name == "UIDragDetector") {
				out << "\tVirtualDragBegin(x: number, y: number): void;\n";
				out << "\tVirtualDragContinue(x: number, y: number, dx: number, dy: number): void;\n";
				out << "\tVirtualDragEnd(x: number, y: number, dx: number, dy: number): void;\n";
			}
			if (name == "ChatService") {
				out << "\treadonly MessageReceived: ChatMessageSignal;\n";
				out << "\treadonly SendingMessage: ChatMessageSignal;\n";
				out << "\tGetRecentMessages(): ChatMessage[];\n";
			}
			if (name == "SoundService") {
				out << "\t// Plays a copy of the sound for this client alone, heard at one level\n";
				out << "\t// wherever the sound is. From a client only.\n";
				out << "\tPlayLocalSound(sound: Sound): void;\n";
				out << "\t// An array, where Luau answers two values:\n";
				out << "\t// `const [mode, ear] = SoundService.GetListener()`.\n";
				out << "\tGetListener(): [Enum.ListenerType, Instance | null];\n";
				out << "\tSetListener(listenerType: Enum.ListenerType, listener?: Instance | null): void;\n";
			}
			if (name == "LocalizationService") {
				out << "\tGetTranslatorForLocaleAsync(locale: string): Translator;\n";
				out << "\tGetTranslatorForPlayerAsync(player: Player): Translator;\n";
				out << "\tGetTableEntries(table?: LocalizationTable | null): LocalizationEntry[];\n";
			}
			if (name == "Translator") {
				out << "\tTranslate(context: Instance | null, text: string): string;\n";
				out << "\tFormatByKey(key: string, args?: Record<string, string | number> | "
					   "(string | number)[]): string;\n";
			}
			if (name == "LocalizationTable") {
				out << "\tGetEntries(): LocalizationEntry[];\n";
				out << "\tSetEntries(entries: LocalizationEntry[]): void;\n";
				out << "\tSetEntry(entry: LocalizationEntry): void;\n";
				out << "\tSetEntryValue(key: string | null, source: string | null, context: string | null, "
					   "localeId: string, text: string): void;\n";
				out << "\tSetEntryKey(key: string | null, source: string | null, context: string | null, "
					   "newKey: string): void;\n";
				out << "\tRemoveEntry(key: string | null, source?: string | null, context?: string | null): "
					   "void;\n";
				out << "\tRemoveEntryValue(key: string | null, source: string | null, context: string | "
					   "null, "
					   "localeId: string): void;\n";
				out << "\tRemoveTargetLocale(localeId: string): void;\n";
			}
			// The character surface, matching the Luau half.
			if (name == "Humanoid") {
				out << "\tMove(direction: Vector3, relativeToCamera?: boolean): void;\n";
				out << "\tGetState(): string;\n";
				out << "\tChangeState(state: string | EnumItem): boolean;\n";
				out << "\tSetStateEnabled(state: string | EnumItem, enabled: boolean): void;\n";
				out << "\tGetStateEnabled(state: string | EnumItem): boolean;\n";
				out << "\treadonly StateChanged: StateChangedSignal;\n";
				out << "\treadonly Died: DiedSignal;\n";
				out << "\treadonly Jumping: StateActiveSignal;\n";
				out << "\treadonly FreeFalling: StateActiveSignal;\n";
				out << "\treadonly PlatformStanding: StateActiveSignal;\n";
				out << "\treadonly Running: RunningSignal;\n";
			}
			if (name == "Player") {
				out << "\treadonly CharacterRosterChanged: RosterSignal;\n";
				out << "\tGetCharacters(): Model[];\n";
				out << "\tAddCharacter(character: Model): boolean;\n";
				out << "\tRemoveCharacter(character: Model): boolean;\n";
				out << "\tSetActiveCharacter(character?: Model | null): boolean;\n";
				out << "\tMove(direction: Vector3, relativeToCamera?: boolean): void;\n";
				out << "\tSetFacingDirection(direction: Vector3): void;\n";
				out << "\treadonly OnTeleport: PlayerTeleportSignal;\n";
				out << "\tGetJoinData(): { SourcePlaceId?: string; SourceJobId?: string; Members?: number[]; "
					   "TeleportData?: unknown };\n";
			}
			if (name == "TeleportOptions") {
				out << "\tSetTeleportData(data: unknown): void;\n";
				out << "\tGetTeleportData(): unknown;\n";
			}
			if (name == "VehicleController") {
				out << "\t// Server only. Takes the wheel when nobody has it; false while somebody else "
					   "drives. The controls stand until the next call.\n";
				out << "\tDrive(steering: number, throttle: number, brake?: number, handbrake?: boolean): "
					   "boolean;\n";
				out << "\tStopDriving(): boolean;\n";
			}
			if (name == "GpuBodyField") {
				const std::string shapeOptions =
					"options?: { Color?: Color3; Density?: number; MinimumScale?: number; Layer?: number; "
					"EventMask?: number; Events?: number; ImpulseThreshold?: number }";
				out << "\t// Shape slots are 0 to 7 and sizes are full sizes in metres.\n";
				out << "\tSetShape(index: number, kind: \"Sphere\" | \"Box\" | \"Capsule\" | \"None\", size: "
					   "Vector3, "
					<< shapeOptions << "): boolean;\n";
				out << "\tSetHull(index: number, points: Vector3[], " << shapeOptions << "): boolean;\n";
				out << "\tSpawn(index: number, frame: CFrame, velocity?: Vector3, angularVelocity?: Vector3, "
					   "lifetime?: number): boolean;\n";
				out << "\tBurst(count: number, frame: CFrame, size: Vector3, options?: { Shape?: number; "
					   "Velocity?: Vector3; AngularVelocity?: Vector3; Spread?: number; Lifetime?: number; "
					   "Seed?: number }): boolean;\n";
				out << "\tImpulse(position: Vector3, radius: number, speed: number): boolean;\n";
				out << "\tClearBodies(): boolean;\n";
			}
			if (name == "ClothStrand") {
				out << "\tSetPoints(points: Vector3[]): void;\n";
				out << "\tGetPoints(): Vector3[];\n";
			}
			if (name == "InstanceGroup") {
				out << "\t// A point is 48 bytes: position, turn (x, y, z of a quaternion) and scale as "
					   "float32,\n"
					   "\t// RGBA8 colour, the mesh's Index as uint32, and a float32 value. Nought past the\n"
					   "\t// position is a whole point. Points count from 0. False when refused.\n";
				out << "\tSetPoints(points: ArrayBuffer): boolean;\n";
				out << "\tWritePoints(first: number, points: ArrayBuffer): boolean;\n";
				out << "\tSetFrames(frames: CFrame[], mesh?: number): boolean;\n";
				out << "\tAddFrames(frames: CFrame[], mesh?: number): boolean;\n";
				out << "\tGetPoints(): ArrayBuffer;\n";
				out << "\tGetPointCount(): number;\n";
			}
			if (name == "Terrain") {
				out << "\t// These change ground that is `Smooth`. A layer is the `Index` of a "
					   "TerrainLayer;\n"
					   "\t// without one the ground keeps to the layers' own rules. False when refused.\n";
				out << "\tFillBall(centre: Vector3, radius: number, layer?: number, blend?: number): "
					   "boolean;\n";
				out << "\tFillBlock(centre: Vector3, size: Vector3, layer?: number, blend?: number): "
					   "boolean;\n";
				out << "\t// `heights` are float32, metres over `corner`, `spacing` apart: `columns` along "
					   "X, "
					   "then row after row along Z.\n";
				out << "\tFillHeights(corner: Vector3, spacing: number, columns: number, heights: "
					   "ArrayBuffer, "
					   "layer?: number, blend?: number): boolean;\n";
				out << "\tDigBall(centre: Vector3, radius: number, blend?: number): boolean;\n";
				out << "\tDigBlock(centre: Vector3, size: Vector3, blend?: number): boolean;\n";
				out << "\t// Paints water, which stays where it is put, or takes it away.\n";
				out << "\tFillWaterBall(centre: Vector3, radius: number, blend?: number): boolean;\n";
				out << "\tFillWaterBlock(centre: Vector3, size: Vector3, blend?: number): boolean;\n";
				out << "\tDrainBall(centre: Vector3, radius: number, blend?: number): boolean;\n";
				out << "\tDrainBlock(centre: Vector3, size: Vector3, blend?: number): boolean;\n";
				out << "\tSmoothBall(centre: Vector3, radius: number, strength?: number): boolean;\n";
				out << "\tFlattenBall(centre: Vector3, radius: number, strength?: number): boolean;\n";
				out << "\tPaintBall(centre: Vector3, radius: number, layer?: number): boolean;\n";
				out << "\tClear(): boolean;\n";
				out << "\t// Metres to the ground, negative inside it.\n";
				out << "\tGetDistance(position: Vector3): number | null;\n";
				out << "\t// Where a line as long as `direction` meets the ground, with no chunk needed.\n";
				out << "\tFindGround(origin: Vector3, direction: Vector3): Vector3 | null;\n";
				out << "\t// The keys of all regions that were edited, each 32 voxels a side. Server only.\n";
				out << "\tGetEditedRegions(): string[];\n";
				out << "\t// The edits of a region to keep somewhere, or null where there are none.\n";
				out << "\tReadRegion(key: string): ArrayBuffer | null;\n";
				out << "\t// Puts them back, or takes them away for an empty buffer. Raises for damaged "
					   "bytes.\n";
				out << "\tWriteRegion(key: string, data: ArrayBuffer): void;\n";
				out << "\treadonly RegionChanged: TerrainRegionSignal;\n";
				out << "\t// float32 metres over Y zero, `spacing` apart along X, then row after row along "
					   "Z: "
					   "the ground with its rivers, roads and pads, without what was dug or filled.\n";
				out << "\tReadHeights(corner: Vector3, spacing: number, columns: number, rows: number): "
					   "ArrayBuffer;\n";
				out << "\t// Metres from the edge of the nearest river or pond, below zero in it and 6 "
					   "further "
					   "off.\n";
				out << "\tReadWater(corner: Vector3, spacing: number, columns: number, rows: number): "
					   "ArrayBuffer;\n";
			}
			if (name == "TerrainPlanet") {
				out << "\t// Metres over its zero height.\n";
				out << "\tGetAltitudeAt(position: Vector3): number;\n";
				out << "\t// Degrees, and metres over its zero height, or none for on it.\n";
				out << "\tPointAt(latitude: number, longitude: number, altitude?: number): Vector3;\n";
				out << "\t// Null while its `Map` is not loaded.\n";
				out << "\tGetClimateAt(position: Vector3): { Temperature: number; Moisture: number; Rock: "
					   "number } | null;\n";
				out << "\t// The biomes of the ground there by name, whose shares add up to one. Null "
					   "likewise.\n";
				out << "\tGetBiomeAt(position: Vector3): Record<string, number> | null;\n";
				out << "\tGetWeatherAt(position: Vector3): { Cloud: number; LiquidMillimetresPerHour: "
					   "number; SnowMillimetresPerHour: number } | null;\n";
			}
			if (name == "TerrainRoad") {
				out << "\t// The points it runs through. Y is not read.\n";
				out << "\tSetPoints(points: Vector3[]): void;\n";
				out << "\tGetPoints(): Vector3[];\n";
				out << "\t// The middle of the finished road at its own height, a point each four metres or "
					   "less.\n";
				out << "\tGetPath(): Vector3[];\n";
				out << "\t// Where it stops for a river or a pond, and goes on behind it.\n";
				out << "\tGetBridges(): { From: Vector3; To: Vector3; Width: number; Water: number }[];\n";
			}
			if (name == "FoliageField") {
				out << "\t// Plants are 32 bytes each in the field's frame: position and scale as float32, "
					   "rotation x, y, z, w as int16, tint RGBA8, wind weight and phase as uint16.\n";
				out << "\tAddPlants(species: string, plants: ArrayBuffer): boolean;\n";
				out << "\t// Removes plants near a world point and answers how many went.\n";
				out << "\tErasePlants(position: Vector3, radius: number, species?: string): number;\n";
				out << "\tGetPlants(species?: string): ArrayBuffer;\n";
				out << "\tGetPlantCount(): number;\n";
			}
			if (name == "WorldStreamingService") {
				out << "\treadonly CellActivated: CellRevisionSignal;\n";
				out << "\treadonly CellDeactivated: CellRevisionSignal;\n";
				out << "\treadonly CellFailed: CellFailedSignal;\n";
				out << "\treadonly CellSuspended: CellSignal;\n";
				out << "\treadonly CellResumed: CellResumedSignal;\n";
				out << "\treadonly BudgetPressureChanged: StateActiveSignal;\n";
				out << "\treadonly OriginMoved: OriginMovedSignal;\n";
				out << "\treadonly PlayerEnteredRegion: RegionVisitSignal;\n";
				out << "\treadonly PlayerLeftRegion: RegionVisitSignal;\n";
				out << "\treadonly RegionReady: RegionSignal;\n";
				out << "\treadonly RegionLeaving: RegionSignal;\n";
				out << "\t// Makes a region that stays loaded and running until it is destroyed: a ball of\n";
				out << "\t// a radius, or a box of a size. Server only.\n";
				out << "\tKeepLoaded(centre: Vector3, extent: number | Vector3): StreamingRegion;\n";
				out << "\tGetRegions(): StreamingRegion[];\n";
				out << "\tGetRegionAt(position: Vector3): StreamingRegion | undefined;\n";
				out << "\tIsRegionReady(region: StreamingRegion, player?: Player): boolean;\n";
				out << "\t// For a region whose `Load` is `Manual`, for everybody without a player. Server "
					   "only.\n";
				out << "\tLoadRegion(region: StreamingRegion, player?: Player): void;\n";
				out << "\tUnloadRegion(region: StreamingRegion, player?: Player): void;\n";
				out << "\t// Places as plain numbers, which a move of the origin does not change. Save and\n";
				out << "\t// send these rather than a Vector3.\n";
				out << "\tGetOrigin(): { X: number; Y: number; Z: number };\n";
				out << "\tToAbsolute(position: Vector3): { X: number; Y: number; Z: number };\n";
				out << "\tFromAbsolute(point: { X: number; Y: number; Z: number }): Vector3;\n";
				out << "\tGetCellName(position: Vector3): string | undefined;\n";
				out << "\tGetCellsInRegion(centre: Vector3, size: Vector3): string[];\n";
				out << "\tGetCellInfo(name: string): { Name: string; State: string; Policy: string; "
					   "Simulation: string; Revision: number; Wanted: boolean; Priority: string; Failure: "
					   "string; Attempts: number; "
					   "Distance: number; Bytes: number; Instances: number } | undefined;\n";
				out << "\tRequestRegion(centre: Vector3, size: Vector3, seconds: number, options?: { "
					   "Purpose?: "
					   "string; Player?: Player; Priority?: \"gameplay\" | \"travel\" | \"speculative\" }): "
					   "number | undefined;\n";
				out << "\tReleaseRegion(lease: number): boolean;\n";
				out << "\tGetStreamingStatistics(): { Enabled: boolean; Declared: number; Active: number; "
					   "Wanted: number; Failed: number; Bytes: number; Resting: number; Stored: number; "
					   "Leases: "
					   "number; UnderPressure: boolean };\n";
			}
			if (name == "CharacterService") {
				out << "\tCreateCharacter(options?: { Name?: string; CFrame?: CFrame; Outfit?: string; "
					   "Parent?: "
					   "Instance }): Model;\n";
				out << "\tGetOutfits(): string[];\n";
				out << "\tAcquireDriver(character: Model, kind: \"Script\" | \"Bot\" | \"Replay\"): number | "
					   "undefined;\n";
				out << "\tSetIntent(character: Model, token: number, move: Vector3, jump: boolean, facing?: "
					   "Vector3): boolean;\n";
				out << "\tReleaseDriver(character: Model, token: number): void;\n";
				out << "\tGetDriver(character: Model): string;\n";
				out << "\tSetImportant(character: Model, important: boolean): void;\n";
				out << "\tPromote(character: Model, seconds: number): void;\n";
				out << "\tGetFidelity(character: Model): { Tier: string; Reason: string; Interval: number "
					   "};\n";
				out << "\tSetFidelitySettings(settings: { ReducedDistance?: number; CoarseDistance?: number; "
					   "DormantDistance?: number; Hysteresis?: number; PromotionSeconds?: number; Enabled?: "
					   "boolean "
					   "}): void;\n";
				out << "\tGetFidelitySettings(): { ReducedDistance: number; CoarseDistance: number; "
					   "DormantDistance: "
					   "number; Hysteresis: number; PromotionSeconds: number; Enabled: boolean };\n";
				out << "\tGetStatistics(): { Stepped: number; StepMicroseconds: number; Full: number; "
					   "Reduced: number; "
					   "Coarse: number; Dormant: number };\n";
			}
			// Using a held tool, matching the Luau half.
			if (name == "Tool") {
				out << "\treadonly Activated: GuiSignal;\n";
				out << "\treadonly Deactivated: GuiSignal;\n";
				out << "\tActivate(): void;\n";
				out << "\tDeactivate(): void;\n";
			}
			if (name == "ChatChannel") {
				out << "\tSendAsync(text: string): string;\n";
				out << "\tDisplaySystemMessage(text: string): string;\n";
			}
			if (name == "TextBox") {
				out << "\tCaptureFocus(): void;\n";
				out << "\tReleaseFocus(): void;\n";
				out << "\tVirtualFocus(): void;\n";
				out << "\tVirtualUnfocus(): void;\n";
				out << "\tVirtualText(text: string): void;\n";
				out << "\tVirtualSubmit(): void;\n";
			}
			if (name == "UIVirtualCollection") {
				out << "\tSetVirtualPage(first: number, extentBefore: number, records: { Key: string; "
					   "Extent?: number; Fields: Record<string, unknown> }[], revision: number): void;\n";
			}
			if (name == "RemoteEvent") {
				out << "\tFireServer(...values: unknown[]): void;\n";
				out << "\tFireClient(player: Player, ...values: unknown[]): void;\n";
				out << "\tFireAllClients(...values: unknown[]): void;\n";
				out << "\treadonly OnServerEvent: RemoteEventSignal;\n";
				out << "\treadonly OnClientEvent: RemoteClientEventSignal;\n";
			}
			// An answer is one value, so several results from a Luau callback
			// arrive as an array.
			if (name == "RemoteFunction") {
				out << "\tInvokeServer(...values: unknown[]): Promise<any>;\n";
				out << "\tInvokeClient(player: Player, ...values: unknown[]): Promise<any>;\n";
				out << "\tset OnServerInvoke(callback: ((player: Player, ...values: any[]) => unknown) | "
					   "null);\n";
				out << "\tset OnClientInvoke(callback: ((...values: any[]) => unknown) | null);\n";
			}
			if (name == "WebSocket") {
				out << "\t// Text from a string and binary from bytes, unless `binary` says otherwise.\n";
				out << "\t// False when the socket is not open.\n";
				out << "\tSend(data: string | ArrayBuffer | ArrayBufferView, binary?: boolean): boolean;\n";
				out << "\t// The code is 1000, the default, or 3000 to 4999.\n";
				out << "\tClose(code?: number, reason?: string): void;\n";
				out << "\treadonly Opened: WebSocketOpenedSignal;\n";
				out << "\treadonly MessageReceived: WebSocketMessageSignal;\n";
				out << "\treadonly Closed: WebSocketClosedSignal;\n";
				out << "\t// Why it failed, always followed by `Closed`.\n";
				out << "\treadonly Error: WebSocketErrorSignal;\n";
			}
			if (name == "WebSocketServer") {
				out << "\t// Stops listening and closes every client.\n";
				out << "\tClose(): void;\n";
				out << "\treadonly ClientConnected: WebSocketClientSignal;\n";
			}
			if (name == "BindableEvent") {
				out << "\tFire(...values: unknown[]): void;\n";
				out << "\treadonly Event: RemoteClientEventSignal;\n";
			}
			if (name == "BindableFunction") {
				out << "\tInvoke(...values: unknown[]): Promise<any>;\n";
				out << "\tset OnInvoke(callback: ((...values: any[]) => unknown) | null);\n";
			}

			// Studio's undo history, matching the Luau half. A tuple answer
			// arrives in JavaScript as an array.
			if (name == "ChangeHistoryService") {
				out << "\tTryBeginRecording(name: string, displayName?: string): string | null;\n";
				out << "\tFinishRecording(identifier: string, operation: Enum.FinishRecordingOperation, "
					   "finalOptions?: Record<string, unknown>): boolean;\n";
				out << "\tIsRecordingInProgress(identifier?: string): boolean;\n";
				out << "\tGetCanUndo(): [boolean, string?];\n";
				out << "\tGetCanRedo(): [boolean, string?];\n";
				out << "\tUndo(): void;\n";
				out << "\tRedo(): void;\n";
				out << "\tSetWaypoint(name: string): void;\n";
				out << "\tResetWaypoints(): void;\n";
				out << "\tSetEnabled(enabled: boolean): void;\n";
				out << "\treadonly OnUndo: HistoryWaypointSignal;\n";
				out << "\treadonly OnRedo: HistoryWaypointSignal;\n";
				out << "\treadonly OnRecordingStarted: RecordingStartedSignal;\n";
				out << "\treadonly OnRecordingFinished: RecordingFinishedSignal;\n";
			}

			// The program text, PluginSecurity, as in the Luau half.
			if (name == "LuaSourceContainer") {
				out << "\tSource: string;\n";
			}

			// Studio's plugin object model, matching the Luau half. JavaScript
			// reaches each member with a dot; a waiting call is a promise.
			if (name == "Plugin") {
				out << "\treadonly GridSize: number;\n";
				out << "\treadonly CollisionEnabled: boolean;\n";
				out << "\treadonly IsDebuggable: boolean;\n";
				out << "\treadonly Deactivation: GuiSignal;\n";
				out << "\treadonly Unloading: GuiSignal;\n";
				out << "\tCreateToolbar(name: string, tab?: string): PluginToolbar;\n";
				out << "\tCreatePluginAction(actionId: string, text: string, statusTip: string, iconName?: "
					   "string, allowBinding?: boolean): PluginAction;\n";
				out << "\tCreatePluginMenu(id: string, title?: string, icon?: string): PluginMenu;\n";
				out << "\tCreateDockWidgetPluginGui(pluginGuiId: string, info: DockWidgetPluginGuiInfo): "
					   "DockWidgetPluginGui;\n";
				out << "\tCreateDockWidgetPluginGuiAsync(pluginGuiId: string, info: "
					   "DockWidgetPluginGuiInfo): "
					   "DockWidgetPluginGui;\n";
				out << "\tGetMouse(): PluginMouse;\n";
				out << "\tGetSetting(key: string): unknown;\n";
				out << "\tSetSetting(key: string, value: unknown): void;\n";
				out << "\tActivate(exclusiveMouse: boolean): void;\n";
				out << "\tDeactivate(): void;\n";
				out << "\tIsActivated(): boolean;\n";
				out << "\tIsActivatedWithExclusiveMouse(): boolean;\n";
				out << "\tGetSelectedRibbonTool(): string;\n";
				out << "\tSelectRibbonTool(tool: Enum.RibbonTool | string): void;\n";
				out << "\tOpenScript(script: Instance, lineNumber?: number): void;\n";
				out << "\tSaveFile(name: string, data: string | Uint8Array | ArrayBuffer, filters?: { Name?: "
					   "string; Pattern: string }[]): Promise<string | null>;\n";
				out << "\tOpenFile(filters?: { Name?: string; Pattern: string }[], asText?: boolean): "
					   "Promise<{ Name: string; Data: Uint8Array | string } | null>;\n";
				out << "\tSaveFolder(name: string, files: Record<string, string | Uint8Array | "
					   "ArrayBuffer>): "
					   "Promise<string | null>;\n";
				out << "\tReadFile(path: string): Uint8Array | null;\n";
				out << "\tSetClipboard(text: string): void;\n";
				out << "\tGetClipboard(): string;\n";
			}
			if (name == "PluginToolbar") {
				out << "\tCreateButton(buttonId: string, tooltip: string, iconName: string, text?: string): "
					   "PluginToolbarButton;\n";
			}
			if (name == "PluginToolbarButton") {
				out << "\tEnabled: boolean;\n";
				out << "\tIcon: string;\n";
				out << "\tClickableWhenViewportHidden: boolean;\n";
				out << "\treadonly Click: GuiSignal;\n";
				out << "\tSetActive(active: boolean): void;\n";
			}
			if (name == "PluginAction") {
				out << "\treadonly ActionId: string;\n";
				out << "\treadonly Text: string;\n";
				out << "\treadonly StatusTip: string;\n";
				out << "\treadonly AllowBinding: boolean;\n";
				out << "\treadonly Triggered: GuiSignal;\n";
			}
			if (name == "PluginMouse") {
				out << "\treadonly X: number;\n";
				out << "\treadonly Y: number;\n";
				out << "\treadonly ViewSizeX: number;\n";
				out << "\treadonly ViewSizeY: number;\n";
				out << "\treadonly Hit: CFrame;\n";
				out << "\treadonly Origin: CFrame;\n";
				out << "\treadonly Target: Instance | null;\n";
				out << "\treadonly Button1Down: GuiSignal;\n";
				out << "\treadonly Button1Up: GuiSignal;\n";
				out << "\treadonly Move: GuiSignal;\n";
			}
			if (name == "DockWidgetPluginGui") {
				out << "\tTitle: string;\n";
				out << "\tWindowsMenuSection: string;\n";
				out << "\tBindToClose(callback?: () => void): void;\n";
			}
			if (name == "PluginMenu") {
				out << "\tTitle: string;\n";
				out << "\tIcon: string;\n";
				out << "\tAddAction(action: PluginAction): void;\n";
				out << "\tAddNewAction(actionId: string, text: string, icon?: string): PluginAction;\n";
				out << "\tAddMenu(menu: PluginMenu): void;\n";
				out << "\tAddSeparator(): void;\n";
				// `Instance` declares `Clear(): boolean`, so this answers true.
				out << "\tClear(): boolean;\n";
				out << "\tShowAsync(): Promise<PluginAction | null>;\n";
			}

			// The member only the Workspace answers, matching the Luau half.
			//
			// `CurrentCamera` is gone from here for the reason the Luau half
			// gives: it is a declared property now and the loop above emits it.
			// TypeScript would have merged the duplicate rather than crashing,
			// which is worse - the hand-written `Camera | null` and the generated
			// `Instance` would have intersected to something no assignment
			// satisfies.
			if (name == "Workspace") {
				out << "\t// The first part on the way, or null. The direction's length is how far to\n";
				out << "\t// look.\n";
				out << "\tRaycast(origin: Vector3, direction: Vector3, params?: RaycastParams): "
					   "RaycastResult | null;\n";
				out << "\t// The same cast, for scripts written against planar portals.\n";
				out << "\tRaycastThroughPortals(origin: Vector3, direction: Vector3, params?: "
					   "RaycastParams): RaycastResult | null;\n";
				out << "\t// Every part on the way, nearest first.\n";
				out << "\tRaycastAll(origin: Vector3, direction: Vector3, params?: RaycastParams): "
					   "RaycastResult[];\n";
				out << "\t// Up to 4096 rays in one call, run over every core: one answer per ray in\n";
				out << "\t// order, `false` for a miss.\n";
				out << "\tRaycastBatch(origins: Vector3[], directions: Vector3[], params?: "
					   "RaycastParams): (RaycastResult | false)[];\n";
				out << "\t// Where a moving box, ball, capsule or part first lands, or null.\n";
				out << "\tBlockcast(from: CFrame, size: Vector3, direction: Vector3, params?: "
					   "RaycastParams): RaycastResult | null;\n";
				out << "\tSpherecast(from: Vector3, radius: number, direction: Vector3, params?: "
					   "RaycastParams): RaycastResult | null;\n";
				out << "\tCapsulecast(from: CFrame, radius: number, height: number, direction: Vector3, "
					   "params?: RaycastParams): RaycastResult | null;\n";
				out << "\tShapecast(part: Instance, direction: Vector3, params?: RaycastParams): "
					   "RaycastResult | null;\n";
				out << "\t// Up to 4096 balls of one radius, answered as `RaycastBatch` answers.\n";
				out << "\tSpherecastBatch(from: Vector3[], radius: number, directions: Vector3[], "
					   "params?: RaycastParams): (RaycastResult | false)[];\n";
				out << "\t// Every part a moving volume meets on its way, nearest first.\n";
				out << "\tBlockCast(from: CFrame, size: Vector3, motion: Vector3, params?: "
					   "RaycastParams): Instance[];\n";
				out << "\tSphereCast(from: Vector3, radius: number, motion: Vector3, params?: "
					   "RaycastParams): Instance[];\n";
				out << "\t// Every part a volume touches. `GetPartBoundsInBox` takes a turned box.\n";
				out << "\tGetWaterAt(position: Vector3): WaterSample | null;\n";
				out << "\t// Away from the nearest `TerrainPlanet`, or +Y in a flat world.\n";
				out << "\tGetUpAt(position: Vector3): Vector3;\n";
				out << "\t// The world's or the planets' pull. A `GravityController` does not count.\n";
				out << "\tGetGravityAt(position: Vector3): Vector3;\n";
				out << "\t// How fast time runs at a point, 0 to 4, by the `TimeVolume`s there.\n";
				out << "\tGetTimeRate(position: Vector3): number;\n";
				out << "\tGetServerTimeNow(): number;\n";
			}

			out << "}\n\n";
		}

		WriteBusStatus(out, false);
		WriteScatterService(out, false);
		out << TYPESCRIPT_SERVICES;
		out << TS_INPUT_DECLARATION;

		// An `Instance` as well, so a service's `Parent` compares with it. See
		// `script/DataModel.hpp`.
		out << "declare const game: Instance & {\n";
		out << "\treadonly Workspace: Workspace;\n";

		// Which world this script is standing on, by name - the same value the
		// Luau half answers and for the same reason. `JsBindings.cpp` sets it
		// as a plain string property rather than a getter, because a world's
		// name is fixed for its life and a getter would imply otherwise.
		out << "\treadonly JobId: string;\n";
		out << "\treadonly PlaceId: string;\n";
		out << "\treadonly PrivateServerId: string;\n";
		// **Every service in the tree, from the class table.** This was a
		// hand-written four while the Luau half had already been made to derive
		// its list, and the two drifted immediately: a panel asking for
		// `StarterGui` typechecked as an error against an engine that answers it
		// perfectly well, and the overloads collapsed to an intersection that
		// was not an `Instance` at all.
		//
		// A list edited by hand is a list nothing fails to update - the run time
		// keeps working and only the types disagree, which is the drift this
		// whole file exists to prevent.
		out << "\tGetService: {\n";
		for (const ClassId id : ServiceClasses()) {
			const std::string_view name = Classes::Describe(id).Name.Text();
			out << "\t\t(service: \"" << name << "\"): " << name << ";\n";
		}
		out << "\t\t(service: \"RunService\"): RunService;\n";
		out << "\t\t(service: \"ComputeService\"): ComputeService;\n";
		out << "\t\t(service: \"UpdateCadenceService\"): UpdateCadenceService;\n";
		out << "\t\t(service: \"AffordanceService\"): AffordanceService;\n";
		out << "\t\t(service: \"VirtualDeviceService\"): VirtualDeviceService;\n";
		out << "\t\t(service: \"AutomationService\"): AutomationService;\n";
		out << "\t\t(service: \"VegetationService\"): VegetationService;\n";
		out << "\t\t(service: \"ScatterService\"): ScatterService;\n";
		out << "\t\t(service: \"ProceduralService\"): ProceduralService;\n";
		out << "\t\t(service: \"DataSceneService\"): DataSceneService;\n";
		out << "\t\t(service: \"MessagingService\"): MessagingService;\n";
		out << "\t\t(service: \"TeleportService\"): TeleportService;\n";
		out << "\t\t(service: \"MemoryStoreService\"): MemoryStoreService;\n";
		out << "\t\t(service: \"DataStoreService\"): DataStoreService;\n";

		// The two that step on the tick, which this language binds as well.
		out << "\t\t(service: \"TweenService\"): TweenService;\n";
		out << "\t\t(service: \"Debris\"): Debris;\n";

		// Services both VMs install from one `ServiceSurface`.
		out << "\t\t(service: \"CrossWorldService\"): CrossWorldService;\n";
		out << "\t\t(service: \"ContentService\"): ContentService;\n";
		out << "\t\t(service: \"CollectionService\"): CollectionService;\n";
		out << "\t\t(service: \"MaskService\"): MaskService;\n";
		out << "\t\t(service: \"HttpService\"): HttpService;\n";
		out << "\t\t(service: \"WebSocketService\"): WebSocketService;\n";
		out << "\t\t(service: \"ContextActionService\"): ContextActionService;\n";
		out << "\t\t(service: \"UserInputService\"): UserInputService;\n";
		out << "\t\t(service: \"PhysicsService\"): PhysicsService;\n";
		out << "\t\t(service: \"VRService\"): VRService;\n";

		// Studio's selection, a plugin host global that `GetService` finds first.
		out << "\t\t(service: \"Selection\"): SelectionService;\n";
		out << "\t\t(service: \"RenderPipelineService\"): RenderPipelineService;\n";
		out << "\t};\n";
		out << "};\n\n";

		// **A `new` property carrying overloads, not a construct signature.**
		// `Instance.new("Part")` is what the binding provides; `new
		// Instance("Part")` is what a construct signature would have described,
		// and this file described that for three versions.
		//
		// Services are absent because a script does not mint one - the same
		// `constructible` answer the manifest now carries.
		out << "declare const Instance: {\n";
		out << "\tnew: {\n";
		for (const ClassId id : ConstructibleClasses()) {
			const std::string_view name = Classes::Describe(id).Name.Text();
			out << "\t\t(className: \"" << name << "\", parent?: Instance): " << name << ";\n";
		}
		out << "\t};\n";
		out << "};\n";
		return out.str();
	}

	// Studio plugin surface: `plugin` hands these out and nothing else does.
	bool PluginOnly(const std::string_view name) {
		return name.starts_with("Plugin") || name.ends_with("PluginGui");
	}

	// What the class table and the service catalogue know, in the shape the
	// API dump merges with the Luau declarations.
	apidump::Reflection DumpReflection() {
		using engine::ecs::ClassKind;
		using engine::script::ScriptCapabilities;

		apidump::Reflection reflection;
		const std::vector<ClassId> services = ServiceClasses();

		for (const ClassId id : AllClasses()) {
			const ClassInfo &info = Classes::Describe(id);
			if (!info.Name.IsValid()) {
				continue;
			}

			apidump::ReflectedClass klass;
			klass.Name = std::string(info.Name.Text());
			if (info.Parent.IsValid()) {
				klass.Parent = std::string(Classes::Describe(info.Parent).Name.Text());
			}
			if (!info.Creatable) {
				klass.Tags.emplace_back("NotCreatable");
			}
			if (info.Kind == ClassKind::Abstract) {
				klass.Tags.emplace_back("Abstract");
			}
			if (info.Kind == ClassKind::Internal) {
				klass.Tags.emplace_back("Internal");
			}
			if (std::find(services.begin(), services.end(), id) != services.end()) {
				klass.Tags.emplace_back("Service");
			}
			if (!info.StudioVisible) {
				klass.Tags.emplace_back("NotBrowsable");
			}
			if (!info.Retired.empty()) {
				klass.Tags.emplace_back("Deprecated");
			}
			if (info.RuntimeLocal) {
				klass.Tags.emplace_back("RuntimeLocal");
			}
			if (PluginOnly(klass.Name)) {
				klass.Tags.emplace_back("PluginSecurity");
			}

			for (const PropertyDescriptor &property : info.Properties) {
				if (!property.Scriptable || !property.Name.IsValid()) {
					continue;
				}
				std::string type = TypeName(property.Type);
				if (property.Type == PropertyType::Reference && property.ReferenceClass.IsValid()) {
					type = std::string(property.ReferenceClass.Text());
				} else if (property.Type == PropertyType::Enum) {
					type = "Enum." + std::string(property.EnumName.Text());
				}
				klass.Properties.push_back(
					{std::string(property.Name.Text()), type, KindName(property.Kind), property.Writable}
				);
			}
			reflection.Classes.push_back(std::move(klass));
		}

		std::vector<engine::core::Name> enums = engine::ecs::EnumTable::Names();
		std::sort(enums.begin(), enums.end(), [](engine::core::Name left, engine::core::Name right) {
			return left.Text() < right.Text();
		});
		for (const engine::core::Name set : enums) {
			apidump::ReflectedEnum described{std::string(set.Text()), {}};
			for (const engine::core::Name member : engine::ecs::EnumTable::MembersOf(set)) {
				described.Items.emplace_back(member.Text());
			}
			reflection.Enums.push_back(std::move(described));
		}

		constexpr ScriptCapabilities EACH[] = {
			ScriptCapabilities::World,
			ScriptCapabilities::Messaging,
			ScriptCapabilities::Persistence,
			ScriptCapabilities::Teleport,
			ScriptCapabilities::Input,
			ScriptCapabilities::Audio,
			ScriptCapabilities::StudioDebug,
			ScriptCapabilities::PluginHost,
			ScriptCapabilities::Automation,
		};
		for (const engine::script::ServiceDefinition &service : engine::script::Services()) {
			apidump::ReflectedService row;
			row.Name = service.Name;
			for (const ScriptCapabilities capability : EACH) {
				if (engine::script::HasCapabilities(service.RequiredCapabilities, capability)) {
					row.Capabilities.emplace_back(engine::script::CapabilityName(capability));
				}
			}
			row.Availability =
				service.Availability == engine::script::ServiceAvailability::Studio ? "studio" : "always";
			if (engine::script::Binds(service.Languages, engine::script::ServiceLanguages::Luau)) {
				row.Languages.emplace_back("luau");
			}
			if (engine::script::Binds(service.Languages, engine::script::ServiceLanguages::JavaScript)) {
				row.Languages.emplace_back("javascript");
			}
			reflection.Services.push_back(std::move(row));
		}

		// The runtime refuses this service without the plugin host capability.
		reflection.Services.push_back(
			{"PluginGuiService", {"plugin-host"}, "studio", {"luau", "javascript"}}
		);

		reflection.GlobalTags.push_back({"plugin", {"plugin-host"}});
		return reflection;
	}

	std::string Read(const std::filesystem::path &path) {
		std::ifstream file(path, std::ios::binary);
		if (!file) {
			return {};
		}
		std::ostringstream contents;
		contents << file.rdbuf();
		return contents.str();
	}

	bool Write(const std::filesystem::path &path, const std::string &contents) {
		std::filesystem::create_directories(path.parent_path());
		std::ofstream file(path, std::ios::binary);
		if (!file) {
			ENGINE_ERROR("could not write {}", path.string());
			return false;
		}
		file << contents;
		return true;
	}

	struct Artefact {
		const char *Name;
		std::filesystem::path Path;
		std::string Contents;
	};
}

int main(int argc, char **argv) {
	engine::core::Log::Initialise("bindings");

	engine::core::Arguments arguments(
		"bindings", "atomic - generates the scripting manifest and declarations."
	);
	arguments.Flag("check", "Compare against the checked-in files instead of writing them");
	arguments.Value("out", "DIR", "Where the generated files live");

	const engine::core::Arguments::Result parsed = arguments.Parse(argc, argv);
	// Guarded on `parsed.Ok` because the block below folds a parse failure in
	// with `--help`, and a command line that did not parse should report that
	// rather than answer a question it may not have been asked.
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

	// Registering the classes is what populates the table: a manifest generated
	// from an empty table would be a valid file describing nothing, and its
	// drift check would pass forever.
	(void)engine::scene::PartClass();

	// **`ShaderScript` and `EditableMesh`, which `PartClass` does not reach.**
	// Both self-register through their own accessor rather than through
	// `RegisterSceneClasses` - `Registration.cpp`'s own comment on the first
	// explains why - so a bootstrap that only ever called `PartClass` and
	// `ServiceClass` left two classes' worth of properties undeclared in
	// both languages, silently: `Instance.new("EditableMesh")` still worked
	// at runtime, and an author reached for `.VertexCount` with no
	// completion and no type error to say the property was real.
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

	// The script classes too. A manifest that described `Part` and not `Script`
	// would be describing what a script can *build* and not what a world can
	// *hold*, and the second is the half a save file needs.
	(void)engine::script::ScriptClass();

	// The particle and ribbon classes, for the reason above: they are part of
	// what a script can name.
	engine::effects::RegisterEffectClasses();
	engine::inputactions::RegisterInputActionClasses();
	engine::vegetation::RegisterVegetationClasses();

	// **And the 2D tree, which a game file can carry and a script can build.**
	// A manifest that stopped at `Part` and `Script` would leave every
	// `TextLabel` property untyped in both declaration files - so an author
	// gets no completion for the half of v0.8 that is meant to be authored from
	// TypeScript, which is the point of generating this at all.
	(void)engine::gui::RegisterGuiClasses();

	// **And the services, because `workspace` is one.** Every script opens by
	// reaching into the world through the `Workspace` global, and a manifest
	// that stopped at `Part` had no type to give it - so the declaration files
	// either left the most-used global in the engine untyped or hand-wrote a
	// class the table already knew. This is also what makes `constructible`
	// answerable: `Service` is the ancestor that says a class is reached by
	// name rather than minted.
	(void)engine::scene::ServiceClass();

	// **The datatype enums, which no class registration reaches.** `EasingStyle`
	// and `EasingDirection` belong to `TweenInfo` rather than to any class, so
	// they arrive through the enum table alone - and both VMs used to register
	// them while opening, which is a moment this tool never has. The result was
	// a manifest that described `Material` and not `EasingStyle`, and a script
	// that got no completion for a value the run time accepts.
	engine::script::RegisterDatatypeEnums();

	const std::filesystem::path directory = arguments.Get("out").has_value()
												? std::filesystem::path(*arguments.Get("out"))
												: std::filesystem::path("mono.engine/script/bindings");

	const std::string luau = LuauDeclarations();

	// The API dump reads the Luau declarations this run just produced, so the
	// two cannot describe different surfaces.
	const apidump::Result dump = apidump::Generate(luau, DumpReflection());
	if (!dump.Ok) {
		for (const std::string &error : dump.Errors) {
			ENGINE_ERROR("engine.d.luau: {}", error);
		}
		ENGINE_ERROR("the generated Luau declarations do not load, so the API dump cannot be built.");
		return 1;
	}

	const std::vector<Artefact> artefacts{
		{"manifest", directory / "manifest.json", Manifest()},
		{"luau declarations", directory / "engine.d.luau", luau},
		{"typescript declarations", directory / "engine.d.ts", TypeScriptDeclarations()},
		{"api dump", directory / "api-dump.json", dump.Json},
	};

	// **Before the artefacts are compared, and it runs on a write too.** A
	// descriptor that contradicts itself would otherwise be written into the
	// manifest, checked in, and then agree with itself for ever.
	if (const size_t faults = ReportDescriptorFaults(); faults > 0) {
		ENGINE_ERROR("{} property descriptor(s) contradict themselves; see above.", faults);
		return 1;
	}

	if (!arguments.Has("check")) {
		for (const Artefact &artefact : artefacts) {
			if (!Write(artefact.Path, artefact.Contents)) {
				return 1;
			}
			ENGINE_INFO("wrote {}", artefact.Path.string());
		}
		return 0;
	}

	bool drifted = false;
	for (const Artefact &artefact : artefacts) {
		if (Read(artefact.Path) == artefact.Contents) {
			continue;
		}

		drifted = true;
		ENGINE_ERROR(
			"{} is out of date: {} does not match what the class table says.",
			artefact.Name,
			artefact.Path.string()
		);
	}

	if (drifted) {
		ENGINE_ERROR(
			"The scripting surface changed. Run `just bindings` and review the diff - a change "
			"here is a change to what every script can name."
		);
		return 1;
	}

	ENGINE_INFO("bindings ok - {} artefact(s) match the class table", artefacts.size());
	return 0;
}
