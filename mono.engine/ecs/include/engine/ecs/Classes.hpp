#pragma once

// The class table: what `Instance.new("Part")` resolves to.
//
// A class is three things and nothing else:
//
// - a **name**, which is what crosses a save file, a wire and a script,
// - a **`ComponentSet`**, which is the archetype its instances land in,
// - a **prototype row**, one hidden value per component, holding the defaults.
//
// The prototype is what makes `Instance.new` a column copy rather than a
// constructor call, and it is why `:Clone()` needs no separate machinery: both
// are the same copy from a different source row. It is also the only form a
// default can take that a snapshot can carry and the v0.5 bindings manifest can
// describe - a constructor function is neither.
//
// **Inheritance is set inclusion.** A derived class's set contains its base's,
// so `:IsA` is an ancestor test and a query for the base matches every derived
// instance without knowing they exist. That falls out of the storage rather
// than being built on top of it.
//
// Process-wide, like `Components`, and for the same reason: a class has to mean
// the same thing in every world, because a snapshot taken in one is restored
// into another.
//
// @tier L3 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/ComponentSet.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/PropertyType.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The value types a property can carry beyond the primitives. `ecs` is storage
// and must not know what a `Transform` is - it still has to be able to *name*
// the types userland holds, and these are `core/types` primitives rather than
// anything about a scene.
//
// **Declared rather than included, because naming is all this header does with
// them.** `TypeOf` asks `std::is_same_v`, which an incomplete type answers, and
// every caller that instantiates it holds the complete type already. The eight
// headers this replaced cost 35,742 preprocessed lines on a header 179
// translation units include, almost all of it `CFrame.hpp` reaching glm. A
// consumer that stores one of these includes `core/types/` itself.
namespace engine::core {
	struct CFrame;
	struct Color3;
	struct ColorSequence;
	struct NumberRange;
	struct NumberSequence;
	struct Ray;
	struct Rect;
	struct UDim;
	struct UDim2;
	struct Vector2;
	struct Vector3;
}

namespace engine::ecs {

	// How a property reaches the components underneath it.
	//
	// Every property is a conversion - see `PropertyDescriptor` - so this does
	// not select a *mechanism*. It tells a caller what a write is going to cost
	// and whether it is allowed where they are standing.
	//
	// @since v0.5
	enum class PropertyKind : uint8_t {
		// The getter copies a field out and the setter copies one in. The
		// conversion is generated rather than written.
		Field,

		// Arithmetic, a sub-range or a lookup. `Size` is a doubled half-extent;
		// `Position` is the translation of a `CFrame` with the rotation kept.
		Computed,

		// The write changes which components the entity has, so it moves the row
		// to another archetype. `Anchored` is the only one today. Cannot happen
		// inline during iteration and goes through the deferral queue.
		Structural,

		// The write lands on a world resource rather than on the instance.
		//
		// `Workspace.CurrentCamera` and `Workspace.SurfaceBounces` are the two:
		// both are read and written through an instance and neither touches a
		// row. `Reads` and `Writes` can only name components, so they name the
		// nearest one and a `.Changed` listener over-reports - which is the
		// direction `ecs::ChangeChannel` says to err in.
		//
		// **Declared rather than left implicit**, which is a correction to what
		// `Services.cpp` decided when there was one of these: a setter that
		// marks no component looks exactly like a setter that forgot to, and
		// `AuditProperties` cannot tell the two apart without being told. The
		// argument against inventing a member for a single property does not
		// survive a second property and a check that needs the distinction.
		//
		// @since v0.15
		Resource,
	};

	class Store;

	// How one property projects onto the components underneath it.
	//
	// **This used to be a component and a byte offset, and that was wrong** - it
	// could describe `Visible` and could not describe `Size`, `Position` or
	// `Anchored`, which is most of what a script reaches for. Roblox's `Size` is
	// a full extent and `Bounds::HalfExtent` is half of one; a member pointer
	// cannot express the doubling, so a member pointer was the wrong primitive.
	//
	// A property is a **conversion**: a getter that reads components and
	// produces a userland value, and a setter that takes one and writes them
	// back. A plain field is the degenerate case and its conversion is
	// generated, so there is one mechanism rather than a fast path and a slow
	// one - two would be two places to forget the change mark in.
	//
	// **The conversion cost is paid only by callers who arrived through a
	// name.** `Each<Transform, const Motion>` never sees any of this; physics
	// and render do not learn that a Roblox vocabulary exists.
	//
	// A clamp bound, carried as a template argument.
	//
	// **A `float` in everything but the one place it would stop compiling.** The
	// bounds have to be template arguments rather than parameters - see
	// `ClampedProperty` below for why the generated setter must stay captureless -
	// and a floating-point *non-type template parameter* is C++20 that GCC
	// implements and AppleClang does not. `ClampedProperty<&Sound::Volume, 0.0f,
	// 10.0f>` compiled here and stopped the macOS release build with "invalid
	// explicitly-specified argument for template parameter 'Low'".
	//
	// So this holds the IEEE-754 bits instead. An integer is a structural type on
	// every compiler, and a class type whose members are structural has been a
	// legal template argument since C++20 landed - which is a much older feature
	// than P1907 and is what makes this portable.
	//
	// **Nothing at a call site changes.** The converting constructor is
	// `constexpr`, so `0.0f` is still written as `0.0f` and the conversion happens
	// where the argument is formed. `Value()` gives the float back, and both
	// directions fold at compile time.
	struct Bound {
		// The bits of the float this stands for.
		uint32_t Bits = 0;

		// Not `explicit`, which is the point: it is what keeps the call sites
		// reading as the numbers they are.
		constexpr Bound(float value) : Bits(std::bit_cast<uint32_t>(value)) {}

		// The bound itself.
		constexpr float Value() const {
			return std::bit_cast<float>(Bits);
		}
	};

	// @since v0.2
	struct PropertyDescriptor {
		// The property's name, as scripts and files spell it.
		core::Name Name;

		// Studio's presentation group. An invalid name leaves the property unassigned.
		core::Name PropertiesTag;

		// What the property does, shown when Studio's name cell is hovered.
		// Empty when undocumented. Static lifetime; set by `Classes::Document`.
		std::string_view Description;

		// That same name's text, resolved once when the property is declared.
		//
		// **`core::Name::Text()` takes the process-wide name registry's lock**,
		// and a binding matching a script's key against a class's property list
		// calls it once per descriptor it walks - five times for `Position` on a
		// `Part`, thirteen for `CFrame`, and the whole list on a miss. At two
		// hundred property writes a frame that is over a thousand lock
		// acquisitions to compare strings that never change.
		//
		// `script/src/LuauInstances.cpp` compares keys as *text* rather than
		// interning them, and its comment records the measurement behind that:
		// interning takes the same registry lock plus a hash. That reasoning is
		// still right - what it assumed was that reading the text was free, and
		// it is not. This is what makes it free.
		//
		// Safe to hold forever: `core/src/Name.cpp` keeps its strings in a deque
		// that never moves an element and never removes one, which is the same
		// property `Text()`'s own return relies on.
		//
		// Filled by `Declare`, so every path that can produce a descriptor fills
		// it - `Property`, `ClampedProperty` and `Computed` all go through it.
		//
		// @since v0.8
		std::string_view Spelling;

		// The type of the value that crosses, not of anything stored.
		PropertyType Type = PropertyType::Opaque;

		// The size of that value, in bytes. Checked against what a caller
		// passes, so a `Vector3` handed to a `CFrame` property fails rather
		// than writing twelve bytes into twenty-eight and leaving the rest.
		uint32_t Size = 0;

		// What a write costs, and where it is legal.
		PropertyKind Kind = PropertyKind::Field;

		// False for a property that can be read and not written.
		//
		// **This flag is the whole enforcement, which is why it is worth
		// naming what checks it.** `Store::SetProperty`, both script bindings
		// and the properties panel each refuse on this alone, and the bindings
		// generator turns it into `readonly` in TypeScript and `read` in Luau -
		// so a script that tries is stopped at typecheck rather than at run
		// time. A read-only property therefore needs no `Set`, and leaving that
		// pointer null is the second refusal for a caller that reached past the
		// flag.
		//
		// `Services::LocalPlayer` (who you are is not yours to assign), the
		// `GuiObject` absolutes (derived from a layout pass) and
		// `MeshPart::TrianglesCount` (a fact about the mesh, which a publisher
		// owns) are the three today.
		bool Writable = true;

		// Whether authored documents write this property. An alias can remain
		// readable from older documents while its canonical properties are saved.
		bool DocumentWritable = true;

		// Whether documents write this property at its default too, for an instance that
		// has the components it reads. For a component whose presence is a setting: one
		// left out would load as an instance without it.
		bool DocumentsPresence = false;

		// A legacy alias is redundant when a canonical property has the same
		// document value. The names have static lifetime.
		std::span<const core::Name> DocumentSupersededBy;

		// An explicitly selected value can require the alias even when another
		// canonical property has the same text.
		core::Name DocumentAliasRequiredBy;
		// The selector value that makes the legacy alias necessary.
		core::Name DocumentAliasRequiredValue;
		// A matching canonical property can satisfy that selected value directly.
		core::Name DocumentAliasSatisfiedBy;

		// This name-valued property references a source-cache entry in a subtree.
		bool DocumentSourcePath = false;

		// Allows runtime writes on live, client-owned predicted instances in a
		// replica. The setter must not mutate authority-owned rows through references.
		// Store::SetProperty enforces both this opt-in and the predicted index range.
		bool PredictedWritable = false;

		// Allows runtime writes on any live instance in a replica, because the
		// setter writes only client-local state and never the instance's
		// replicated rows. `Humanoid.Jump` is the one: on the local player's
		// active character it latches the client's own jump request. The setter
		// refuses what it cannot keep local.
		bool ReplicaLocalWrite = false;

		// False for a property a *script* may not touch, in either direction.
		//
		// **A different question from `Writable`, and the difference is who is
		// asking.** `Writable` is about the value: a mass derived from a density
		// has no assignment that could mean anything, so nobody may write it -
		// not a script, not a panel, not a file. This is about the *caller*: a
		// script container's source is edited by an author every day, and a
		// script rewriting another script's source is the sandbox escape that
		// makes every other boundary in this engine decorative.
		//
		// **Enforced in the two script bindings and nowhere else.** The
		// properties panel, a game file, the Rojo sync and the control surface
		// all write through `Store::SetProperty` and are unaffected - they are
		// the author, not the program. The bindings generator leaves a
		// non-scriptable property out of the Luau and TypeScript declarations
		// entirely, so a script that reaches for one fails at typecheck rather
		// than at run time.
		//
		// Roblox draws the same line and calls it the same thing: `Source` is
		// editable in Studio and not from a game script.
		//
		// @since v0.14
		bool Scriptable = true;

		// Which set an `Enum` property's value must belong to.
		//
		// Invalid for every other type. Named rather than pointed at, so the
		// enum can be registered after the property that uses it - a class tree
		// is built by several files in whatever order the linker ran them, which
		// is the same reason `Classes` merges inherited properties lazily.
		core::Name EnumName;

		// The concrete class returned by a `Reference` property, when known.
		// Empty keeps the general `Instance` script type. This is declaration
		// metadata only; runtime references remain entity handles.
		core::Name ReferenceClass;

		// True when a Reference property's value may be NULL_ENTITY. Binding
		// declarations and schema consumers use this without changing storage.
		bool Nullable = false;

		// Whether the property does anything on this instance as it is now, as a
		// cell size does nothing while children are stacked in a list. Null means
		// always. An inspector hides a property that does nothing; reading,
		// writing and saving it work as usual.
		//
		// @since v0.27
		bool (*Applies)(const Store &store, Entity instance) = nullptr;

		// A cheaper reading for whoever asks every tick whether the value moved:
		// what the last pass over the world settled on. Null when `Get` is as
		// cheap. It may trail `Get` until the next pass.
		//
		// @since v0.27
		bool (*Settled)(const Store &store, Entity instance, void *out) = nullptr;

		// The components the getter reads and the setter touches.
		//
		// Not decoration. The manifest reports them, a future editor needs to
		// know what dirties what, and v0.6's per-instance `.Changed` has to fan
		// one component write out to every property name observing it - writing
		// `Transform` fires `CFrame`, `Position` *and* `Orientation`.
		const ComponentSet *Reads = nullptr;

		// The components the setter touches. The same set as `Reads` for a
		// plain field, and deliberately a separate pointer: a computed property
		// may read more than it writes, and a caller asking what a write
		// dirties must not be told what a read needed.
		const ComponentSet *Writes = nullptr;

		// Reads the property into `out`, which holds `Size` bytes.
		//
		// @return `false` when the entity does not have what the getter needs.
		bool (*Get)(const Store &store, Entity instance, void *out) = nullptr;

		// Reads the stored handle of a computed reference without masking a
		// target that has been destroyed. Null means no such read is available.
		bool (*GetStoredReference)(const Store &store, Entity instance, void *out) = nullptr;

		// Validates a replacement and marks its component dirty before returning
		// its slot. The callback must not change storage structure or the value.
		Entity *(*PrepareStoredReference)(Store &store, Entity instance, Entity replacement) = nullptr;

		// Writes `value`, which holds `Size` bytes.
		//
		// @return `false` when the entity cannot take it.
		bool (*Set)(Store &store, Entity instance, const void *value) = nullptr;

		// Restores a reference during document loading or clone remapping.
		// Validates the target like Set, while preserving separately authored
		// selection state. Null uses the ordinary setter.
		bool (*RestoreReference)(Store &store, Entity instance, const void *value) = nullptr;

		// Resolves a prerequisite named by a value arriving from a document.
		//
		// Most properties are self-contained, so this remains null. A property
		// whose value names world state can provide it to make a document
		// portable: the document reader calls it after parsing and before the
		// ordinary setter. The callback receives exactly `Size` bytes and must
		// leave an existing prerequisite unchanged when it is already present.
		//
		// This is deliberately not part of `Store::SetProperty`: a script's
		// misspelled group should still be refused instead of silently changing
		// the world's configuration. It is only for authored-document dependencies.
		//
		// @return `false` when the prerequisite cannot be prepared.
		bool (*PrepareDocument)(Store &store, const void *value) = nullptr;
	};

	// The role a class has in the object model. Abstract classes contribute
	// ancestry and properties without being instances an author can create.
	enum class ClassKind : uint8_t {
		Concrete,
		Abstract,
		Service,
		Internal,
	};

	// Everything registered about one class.
	//
	// @since v0.2
	struct ClassInfo {
		// The stable identity, and what a file or a script carries.
		core::Name Name;

		// The class this one derives from, or invalid for a root.
		ClassId Parent;

		// This class and every ancestor, nearest first.
		//
		// Stored rather than walked, so `:IsA` is a scan of a handful of ids
		// instead of a chain of lookups. Class trees are shallow - `Instance`,
		// `PVInstance`, `BasePart`, `Part` - so a scan beats an interval
		// numbering that would have to be recomputed on every registration.
		std::span<const ClassId> Ancestry;

		// The full component set, including everything inherited.
		const ComponentSet *Set = nullptr;

		// The properties this class exposes, including inherited ones.
		std::span<const PropertyDescriptor> Properties;

		// Whether authored code may create this exact class.
		//
		// This flag is not inherited. A virtual base such as `BasePart` is not
		// creatable while its concrete `Part` child is.
		bool Creatable = true;

		// This exact class belongs to a viewer, including its descendants.
		// Derived classes choose separately so authored surface cameras stay content.
		bool RuntimeLocal = false;

		// This exact class stays with the authority, and so does everything
		// under an instance of it: `scene::SyncReplicate` places it like an
		// instance outside every client-visible service. The server still sees,
		// saves and runs it; only clients never receive it.
		bool AuthorityOnly = false;

		// Whether Studio may offer this class for insertion. A class can remain
		// part of `IsA` while being absent from authoring surfaces.
		bool StudioVisible = true;

		// What to use instead of a class that is kept only for old files and
		// scripts. Empty for every other class. Static lifetime; see `Classes::Retire`.
		std::string_view Retired;

		// The class's object-model role.
		ClassKind Kind = ClassKind::Concrete;
	};

	// One property's description, for `Classes::Document`.
	//
	// Both strings are views and must have static lifetime: write them as
	// literals in a `constexpr` table beside the class's declarations.
	//
	// @since v0.26
	struct PropertyDoc {
		// The declared property name.
		std::string_view Property;
		// One short sentence on what it does, with units where they matter.
		std::string_view Description;
	};

	// Registers classes and answers questions about them.
	//
	// @since v0.2
	// @threadsafe
	class Classes {
	  public:
		// Registers a class deriving from `parent` and adding `components`.
		//
		// The resulting set is the parent's plus the additions, so a derived
		// class is always a superset of its base and `:IsA` needs no separate
		// table. Registering the same name twice returns the existing id.
		//
		// @param name       The stable name.
		// @param parent     The base class, or an invalid id for a root.
		// @param components The components this class adds to its parent's set.
		// @return The class id.
		static ClassId
		Register(std::string_view name, ClassId parent, std::span<const ComponentId> components);

		// Registers a root class adding `components`.
		//
		// @param name       The stable name.
		// @param components The components this class holds.
		// @return The class id.
		static ClassId Register(std::string_view name, std::span<const ComponentId> components);

		// Declares a plain field as a property, generating its conversion.
		//
		// The member pointer is a **template argument** rather than a runtime
		// one, which is what lets the generated getter and setter be ordinary
		// function pointers with nothing captured. That is the whole reason the
		// signature changed at v0.5: a captureless conversion is what makes one
		// mechanism cover fields and computed properties alike.
		//
		//     Classes::Property<&Visual::Visible>(part, "Visible");
		//
		// The field is reached through `Store::GetMutable`, so a write is
		// **marked changed for free** - handing out a mutable pointer already
		// counts as a write in `StoreState`. A setter that reached the bytes any
		// other way would be a script write `replication` never sends.
		//
		// **Defined in `Property.hpp`, not here**, because the generated
		// conversion calls `Store` and this header is below it - `Store.hpp`
		// does not include this one and must not have to. Include
		// `engine/ecs/Property.hpp` to declare a property; include this header
		// to read one.
		//
		// @tparam Member    A pointer-to-member of a registered component type.
		// @tparam SkipEqual Whether a write of the value already there is no write
		//                   and marks nothing. For a field scripts set again and
		//                   again, and only where no reader waits for the write
		//                   itself rather than for a new value.
		// @param owner      The class exposing the property.
		// @param name       The name scripts and files use.
		template <auto Member, bool SkipEqual = false>
		static void Property(ClassId owner, std::string_view name);

		// The same, for a field whose legal values are a closed range.
		//
		// **Because `PropertyDescriptor` could not say "this is a fraction", and
		// the first two properties that needed to say it abandoned the generated
		// form to do it.** Each became thirty-odd lines that were character for
		// character `Property<Member>` plus one `std::clamp` - and the next 0..1
		// float would have been a third copy.
		//
		// **Clamped rather than refused**, which is the right answer for a
		// continuous quantity: a fade driven off a sine or a distance overshoots
		// by a hair at both ends, and refusing the write would make a smooth fade
		// stutter at exactly the two values it is aiming for. An enum is refused
		// because a wrong name means nothing; a number out of range has an
		// obvious nearest meaning.
		//
		// **The bounds are template arguments, not parameters, and that is
		// forced rather than stylistic.** `PropertyDescriptor::Set` is a raw
		// function pointer - `Property` is written the way it is precisely so the
		// generated setter is captureless - so bounds passed as values would need
		// a capturing lambda and would not convert. As template arguments they
		// are baked into the generated function and the descriptor stays a
		// pointer.
		//
		// They are `Bound` rather than `float` for a second reason that has
		// nothing to do with this design and everything to do with one compiler:
		// a floating-point non-type template parameter is C++20 that AppleClang
		// does not implement. `Bound` holds the bits and hands the float back,
		// and a call site is written exactly as it was.
		//
		// Usage: `ClampedProperty<&Visual::Transparency, 0.0f, 1.0f>(basePart,
		// "Transparency")`.
		//
		// @tparam Member A pointer-to-member of a registered component type. Its
		//                type must be `float`.
		// @tparam Low    The smallest legal value, written as a float.
		// @tparam High   The largest.
		// @param owner   The class that declares it.
		// @param name    The property's name.
		template <auto Member, Bound Low, Bound High>
		static void ClampedProperty(ClassId owner, std::string_view name);

		// Declares a property whose conversion is written rather than generated.
		//
		// For everything a field cannot express: a doubled half-extent, the
		// translation of a `CFrame` with its rotation kept, a name over a bit
		// mask, a flag that is really an archetype move.
		//
		// @param owner      The class exposing the property.
		// @param descriptor The full description, conversions included.
		static void Computed(ClassId owner, const PropertyDescriptor &descriptor) {
			Declare(owner, descriptor);
		}

		// The `Instance` root, with `Name` and `Parent` on it.
		//
		// **Here rather than in whichever module registers a tree first**, and
		// that is the same correction `ecs.Hierarchy` already went through:
		// `InstanceName` and `Hierarchy` are this module's own types, so the two
		// properties projecting them are this module's to declare. `scene` owned
		// them until v0.8, which was fine while `scene` was the only class tree
		// - and stopped being fine the moment `gui` needed the same root without
		// being allowed to link `scene`.
		//
		// Idempotent, like every registration here: the second caller gets the
		// same id, and the two property declarations are one declaration rather
		// than two that agree until somebody edits one.
		//
		// @return The `Instance` class id.
		static ClassId RegisterInstanceRoot();

		// The defaults a class's instances start from.
		//
		// Setting a default before any instance exists is the ordinary case.
		// Setting one afterwards changes what *later* instances get and leaves
		// existing ones alone, because a default is a starting value rather
		// than a rule.
		//
		// @param owner The class whose prototype to write.
		// @param value The value later instances start their `T` from.
		template <class T> static void Default(ClassId owner, const T &value) {
			SetDefault(owner, Components::Of<T>(), &value);
		}

		// Everything registered about a class.
		//
		// @param id The class to describe.
		// @return The information, or an empty record for an invalid id.
		static const ClassInfo &Describe(ClassId id);

		// Makes `Find` answer `target` for a retired class name, so documents,
		// snapshots and scripts naming it load as the class that replaced it.
		// The alias is not a class: `Count` and `Describe` never list it, and an
		// instance made through it reports the target's name. A name already
		// registered keeps its class.
		//
		// @param name   The retired class name.
		// @param target The registered class it now means.
		static void Alias(std::string_view name, ClassId target);

		// The class registered under a name, or the class a retired name aliases.
		//
		// @param name The registered name.
		// @return The id, or an invalid id when nothing is registered under it.
		static ClassId Find(core::Name name);

		// Changes whether authored code may create one exact class.
		//
		// Class registration defaults to creatable. Abstract bases and fixtures
		// opt out during their owning module's registration.
		//
		// @param id        The registered class.
		// @param creatable Whether creation is allowed.
		static void SetCreatable(ClassId id, bool creatable);

		// Declares viewer ownership for this exact class, without inheriting it.
		static void SetRuntimeLocal(ClassId id, bool local);

		// Declares that this exact class and its instances' subtrees never
		// replicate to clients, without inheriting it.
		static void SetAuthorityOnly(ClassId id, bool authorityOnly);

		// Advances whenever a declaration changes what `Describe` answers for
		// an existing class: a property list, a viewer-only flag or an
		// authority-only flag. A cached property lookup or locality answer is
		// valid while this repeats, and descriptor pointers stay put while it
		// does.
		//
		// @return A counter that only increases.
		static uint64_t Revision();

		// Changes the object-model role of one exact class.
		//
		// The role is independent from creation: an abstract class is normally
		// non-creatable, while a service or internal class may have a different
		// creation policy owned by its module.
		//
		// @param id   The registered class.
		// @param kind The role the class serves.
		static void SetKind(ClassId id, ClassKind kind);

		// Changes whether Studio may present one exact class for insertion.
		//
		// @param id      The registered class.
		// @param visible Whether Studio may offer the class.
		static void SetStudioVisible(ClassId id, bool visible);

		// Keeps a class only for the files and scripts that already name it. They go on
		// working, Studio stops offering it, and the script types carry the note.
		//
		// @param id   The registered class.
		// @param note One or two sentences on why it stays and what replaces it, with
		//             static lifetime.
		// @since v0.28
		static void Retire(ClassId id, std::string_view note);

		// Assigns a presentation group to a property declared by one exact class.
		// Descendants receive the tag through the merged descriptor; a derived
		// declaration can assign its own tag independently.
		//
		// @param owner        The class that declares the property.
		// @param propertyName The declared property name.
		// @param tag          The presentation group, or invalid to leave it unassigned.
		// @return Whether that exact class declares the property.
		static bool SetPropertiesTag(ClassId owner, std::string_view propertyName, core::Name tag);

		// Says when a property declared by one exact class does anything.
		//
		// @param owner        The class that declares the property.
		// @param propertyName The declared property name.
		// @param applies      See `PropertyDescriptor::Applies`.
		// @return Whether that exact class declares the property.
		// @since v0.27
		static bool
		SetApplies(ClassId owner, std::string_view propertyName, bool (*applies)(const Store &, Entity));

		// Sets descriptions on properties declared by one exact class.
		//
		// Descendants receive them through the merged descriptor. A name the
		// class does not declare is logged as an error, so a typo in a table
		// shows up on the first run rather than as a silently missing tooltip.
		//
		// @param owner The class that declares the properties.
		// @param docs  Property names and descriptions, with static lifetime.
		// @return Whether every name was declared by `owner`.
		static bool Document(ClassId owner, std::span<const PropertyDoc> docs);

		// Reports whether `derived` is `base` or descends from it.
		//
		// @param derived The class to test.
		// @param base    The class to test against.
		// @return `true` when derived is base or one of its descendants.
		static bool IsA(ClassId derived, ClassId base);

		// Every default a class's instances start with, resolved through its
		// ancestry in one pass under one lock: one entry per component of the
		// class that has a default, nearest declaration winning.
		//
		// @param id  The class.
		// @param out Replaced with (component, value) pairs.
		static void ResolveDefaults(ClassId id, std::vector<std::pair<ComponentId, const void *>> &out);

		// Changes whenever a class is registered or a default is set, so a
		// caller holding `ResolveDefaults` output knows when to ask again.
		// Default values never move once stored, so the pointers stay valid
		// for as long as this number does not change.
		static uint64_t DefaultsRevision();

		// The number of registered classes.
		//
		// @return The current registration count.
		static size_t Count();

	  private:
		// Splits a pointer-to-member into the class holding it and the type it
		// has. Only needed because `Property` takes the member as a template
		// argument, which is what makes its generated conversion captureless.
		template <class T> struct MemberOf;
		template <class C, class M> struct MemberOf<M C::*> {
			using Class = C;
			using Type = M;
		};

		// The property type for a C++ type, or Opaque when there is no better
		// answer. Not a failure - a component may hold something userland never
		// sees, and the storage still handles it.
		template <class T> static constexpr PropertyType TypeOf() {
			using Bare = std::remove_cv_t<T>;
			if constexpr (std::is_same_v<Bare, core::Vector3>) {
				return PropertyType::Vector3;
			} else if constexpr (std::is_same_v<Bare, core::CFrame>) {
				return PropertyType::CFrame;
			} else if constexpr (std::is_same_v<Bare, core::Color3>) {
				return PropertyType::Color3;
			} else if constexpr (std::is_same_v<Bare, core::Vector2>) {
				return PropertyType::Vector2;
			} else if constexpr (std::is_same_v<Bare, core::UDim>) {
				return PropertyType::UDim;
			} else if constexpr (std::is_same_v<Bare, core::UDim2>) {
				return PropertyType::UDim2;
			} else if constexpr (std::is_same_v<Bare, core::Rect>) {
				return PropertyType::Rect;
			} else if constexpr (std::is_same_v<Bare, core::NumberRange>) {
				return PropertyType::NumberRange;
			} else if constexpr (std::is_same_v<Bare, core::NumberSequence>) {
				return PropertyType::NumberSequence;
			} else if constexpr (std::is_same_v<Bare, core::ColorSequence>) {
				return PropertyType::ColorSequence;
			} else if constexpr (std::is_same_v<Bare, core::Ray>) {
				return PropertyType::Ray;
			} else if constexpr (std::is_same_v<Bare, bool>) {
				return PropertyType::Bool;
			} else if constexpr (std::is_same_v<Bare, int32_t> || std::is_same_v<Bare, uint32_t>) {
				return PropertyType::Int32;
			} else if constexpr (std::is_same_v<Bare, int64_t> || std::is_same_v<Bare, uint64_t>) {
				return PropertyType::Int64;
			} else if constexpr (std::is_same_v<Bare, float>) {
				return PropertyType::Float;
			} else if constexpr (std::is_same_v<Bare, double>) {
				return PropertyType::Double;
			} else if constexpr (std::is_same_v<Bare, core::Name>) {
				return PropertyType::Name;
			} else if constexpr (std::is_same_v<Bare, std::string>) {
				return PropertyType::String;
			} else if constexpr (std::is_same_v<Bare, Entity>) {
				return PropertyType::Reference;
			} else {
				return PropertyType::Opaque;
			}
		}

		static void Declare(ClassId owner, const PropertyDescriptor &descriptor);
		static void SetDefault(ClassId owner, ComponentId component, const void *value);
	};

	// Returns a stable, human-readable name for a property type.
	//
	// @param type The type to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(PropertyType type);
}
