// The storage, as a script sees it.
//
// **Everything above this is the Roblox vocabulary and this is what is
// underneath it**, which `script/AGENTS.md` already states in one line:
//
//   > An instance is an entity. A class is a set of components. A property is a
//   > projection of one or more of them. Nothing else exists.
//
// `Instance.new("Part")` and `part.Size = v` are that model reached through a
// *class*, and a class is something the engine registered. A game has data the
// engine never heard of - a health, a cooldown, an inventory slot - and until
// v0.12 the only places to put it were an attribute, which is one loose value
// per instance with no query behind it, or a component in C++, which needs a
// rebuild.
//
// So this surface is the same storage named directly: declare a component,
// attach it to an entity, and ask the world who has one. **It adds no storage
// and no concept.** `World:Query` is `Store::EachMatching`, `SetComponent` is
// `Store::SetComponent`, and a component a script declared is iterated by a C++
// system through `Each` with no idea a script named it - which is the property
// that makes this worth having rather than a scripting-only side table.
//
// ## What a script may not reach, and why each refusal is the design
//
// - **A component the engine declared is read and written through its
//   properties.** `scene::Visual` is a C++ struct with no field list at run
//   time, so `GetComponent` answers with the scriptable properties that read
//   it (`EngineComponentProperties`) and `SetComponent` assigns them. There is
//   no byte-level path, so a component still has one way to be written.
// - **Declaring a component is a registration, and it may happen at any time.**
//   Its id never leaves the process; saves and the wire carry the name. A
//   declaration that disagrees with one already registered is refused with a
//   message the script can `pcall`, because the caller can fix a line.
// - **A query names components and gets entities.** It does not get the values:
//   a script reads those with `GetComponent`, because handing back a table per
//   component per row would allocate more than the query costs. `ForEach` is
//   the call that does hand back values, for a body that wants them.
// - **`ForEachParallel` is a read-only contract.** One Luau VM runs on one
//   thread, so the body runs on the script thread today. Every write binding
//   refuses inside it, and the visit order is not promised, so the engine can
//   move it onto workers without a script noticing.

#include "LuauBindings.hpp"

#include <engine/ecs/Schema.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/script/EcsInstanceMethods.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/ShardCopies.hpp>

#include <algorithm>
#include <array>
#include <lualib.h>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	namespace {
		using core::Name;
		using ecs::ComponentId;
		using ecs::Components;
		using ecs::Entity;
		using ecs::FieldDescriptor;
		using ecs::FieldPacking;
		using ecs::FieldSpec;
		using ecs::PropertyType;
		using ecs::QueryTerms;
		using ecs::Schema;
		using ecs::Schemas;
		using ecs::Store;

		Store &StoreOf(lua_State *state) {
			return *UpvalueContext(state).World;
		}

		bool ClientExecution(lua_State *state) {
			const HostRole role = ExecutionRole(state);
			return (role.Client && !role.Server) || StoreOf(state).AdoptOnly();
		}

		void RequireServer(lua_State *state) {
			if (ClientExecution(state)) luaL_errorL(state, "component metadata belongs to the server");
		}

		void RequireLocalComponent(lua_State *state, Entity entity, ComponentId component) {
			const Store &store = StoreOf(state);
			if (!ClientExecution(state)) {
				if (const std::string refusal = ShardCopyRefusal(store, entity); !refusal.empty())
					luaL_errorL(state, "%s", refusal.c_str());
				if (ecs::IsClientLocalInstance(store, entity))
					luaL_errorL(state, "server component writes cannot change client-local instances");
				return;
			}
			if (!store.Alive(entity) || !Store::IsPredicted(entity) ||
				!ecs::IsClientLocalInstance(store, entity) || component == Components::Of<ecs::Hierarchy>() ||
				component == Components::Of<ecs::InstanceClass>() ||
				component == Components::Of<ecs::ClientLocal>()) {
				luaL_errorL(
					state,
					"client component writes need an owned local instance and a non-structural component"
				);
			}
		}

		Entity CheckEntity(lua_State *state, int index) {
			void *value = lua_touserdatatagged(state, index, TAG_INSTANCE);
			if (value == nullptr) {
				luaL_typeerrorL(state, index, "Instance");
			}
			return *static_cast<Entity *>(value);
		}

		// One component value, constructed and destroyed properly.
		//
		// **A holder rather than a stack buffer, and both halves of that matter.**
		// A described component's width is decided at run time, so there is no
		// array to size; and a schema holding a `String` field owns an
		// allocation, so the bytes have to be default-constructed before they
		// are written and destroyed afterwards. A `memset` and a `memcpy` would
		// leak one allocation per write and free a garbage pointer on the next.
		//
		// Luau raises by throwing a C++ exception - `luaD_throw` - so a field
		// conversion that rejects a script's value unwinds through this
		// destructor rather than leaking past it.
		class ComponentValue {
		  public:
			ComponentValue(const Schema &schema, const ecs::TypeDescriptor &descriptor)
				: Layout(schema), Type(descriptor) {
				if (Layout.Size() == 0) {
					return;
				}
				Bytes = ::operator new(Layout.Size(), std::align_val_t(Layout.Alignment()));
				Type.DefaultConstruct(Bytes, 1);
			}

			~ComponentValue() {
				if (Bytes == nullptr) {
					return;
				}
				Type.Destruct(Bytes, 1);
				::operator delete(Bytes, std::align_val_t(Layout.Alignment()));
			}

			ComponentValue(const ComponentValue &) = delete;
			ComponentValue &operator=(const ComponentValue &) = delete;
			ComponentValue(ComponentValue &&) = delete;
			ComponentValue &operator=(ComponentValue &&) = delete;

			// Overwrites this value with a copy of one the store holds.
			void CopyFrom(const void *source) {
				if (Bytes == nullptr || source == nullptr) {
					return;
				}
				Type.Destruct(Bytes, 1);
				Type.CopyConstruct(Bytes, source, 1);
			}

			void *At(const FieldDescriptor &field) {
				return static_cast<std::byte *>(Bytes) + field.Offset;
			}

			void *RawMutable() {
				return Bytes;
			}

			const void *Raw() const {
				return Bytes;
			}

		  private:
			const Schema &Layout;
			const ecs::TypeDescriptor &Type;
			void *Bytes = nullptr;
		};

		// --- resolving what a script named -----------------------------------

		// The described component behind a name, or an error saying which of the
		// two things went wrong.
		//
		// **A component the engine declared and a component nobody declared are
		// different mistakes**, and telling them apart is most of the value of
		// this function: "there is no such component" sends an author looking for
		// a typo, where the real answer is often "that one is reached through its
		// properties".
		//
		// @return The schema of a script component, or null for an engine one.
		const Schema *CheckComponent(lua_State *state, const char *name, ComponentId &out) {
			const ComponentId id = Components::Find(Name(name));
			if (!id.IsValid()) {
				luaL_errorL(
					state, "no component named '%s' - declare it with World:DefineComponent first", name
				);
			}
			out = id;
			return Schemas::Of(id);
		}

		// Raises for an engine component a script may not add or remove.
		void RequireScriptWritableEngine(lua_State *state, ComponentId id, const char *name) {
			if (!EngineComponentScriptWritable(id)) {
				luaL_errorL(
					state,
					"'%s' is part of what makes an entity an instance, so scripts cannot write it",
					name
				);
			}
		}

		// Pushes one engine property of `entity`, or raises naming it.
		void PushEngineProperty(
			lua_State *state,
			const Store &store,
			Entity entity,
			const ecs::PropertyDescriptor &property,
			bool client
		) {
			const char *field = property.Spelling.data();
			if (property.Type == PropertyType::String) {
				std::string text;
				if (!ReadInstanceProperty(store, entity, property, &text, sizeof(text), client)) {
					luaL_errorL(state, "could not read '%s'", field);
				}
				lua_pushlstring(state, text.data(), text.size());
				return;
			}
			alignas(16) unsigned char bytes[WIDEST_PROPERTY] = {};
			if (property.Size > sizeof(bytes) ||
				!ReadInstanceProperty(store, entity, property, bytes, property.Size, client)) {
				luaL_errorL(state, "could not read '%s'", field);
			}
			if (!PushPropertyValue(state, property.Type, property.EnumName, bytes)) {
				luaL_errorL(state, "'%s' has no script representation", field);
			}
		}

		// Writes the Luau value at `index` into one engine property, or raises.
		void WriteEngineProperty(
			lua_State *state,
			Store &store,
			Entity entity,
			const ecs::PropertyDescriptor &property,
			int index,
			bool client
		) {
			const char *field = property.Spelling.data();
			if (!property.Writable) {
				luaL_errorL(state, "'%s' is read-only", field);
			}
			bool written = false;
			if (property.Type == PropertyType::String) {
				size_t length = 0;
				const char *text = luaL_checklstring(state, index, &length);
				const std::string value(text, length);
				written = WriteInstanceProperty(store, entity, property, &value, sizeof(value), client);
			} else {
				alignas(16) unsigned char bytes[WIDEST_PROPERTY] = {};
				if (property.Size > sizeof(bytes) ||
					!ReadPropertyValue(state, index, property.Type, property.EnumName, bytes)) {
					luaL_errorL(state, "'%s' cannot take that value", field);
				}
				written = WriteInstanceProperty(store, entity, property, bytes, property.Size, client);
			}
			if (!written) {
				luaL_errorL(state, "could not set '%s'", field);
			}
		}

		// Pushes `entity`'s value of a component as a table, or nil when the
		// entity does not carry it. `GetComponent` and `ForEach` both answer this.
		//
		// **Nil rather than an empty table**, so "not carried" and "carried and
		// every field is zero" are different answers. A tag is the case that
		// makes it matter: it has no fields either way.
		void PushComponentValue(
			lua_State *state,
			const Store &store,
			Entity entity,
			ComponentId id,
			const Schema *schema,
			bool client
		) {
			if (entity == ecs::NULL_ENTITY || !store.HasComponent(entity, id)) {
				lua_pushnil(state);
				return;
			}

			lua_newtable(state);
			if (schema == nullptr) {
				for (const ecs::PropertyDescriptor *property : EngineComponentProperties(store, entity, id)) {
					PushEngineProperty(state, store, entity, *property, client);
					lua_setfield(state, -2, property->Spelling.data());
				}
				return;
			}

			const void *held = store.GetComponent(entity, id);
			for (const FieldDescriptor &field : schema->Fields()) {
				alignas(8) std::array<std::byte, 8> scratch{};
				const void *bytes = Schemas::ReadField(held, field, scratch.data());

				if (field.Type == PropertyType::String) {
					const auto &text = *static_cast<const std::string *>(bytes);
					lua_pushlstring(state, text.data(), text.size());
				} else if (!PushPropertyValue(state, field.Type, field.Enum, bytes)) {
					luaL_errorL(
						state,
						"'%s.%s' has no script representation",
						Components::Describe(id).Name.Text().data(),
						field.Spelling.data()
					);
				}

				lua_setfield(state, -2, field.Spelling.data());
			}
		}

		// What a `Schemas::Status` means, in words an author can act on.
		const char *Explain(Schemas::Status status) {
			switch (status) {
			case Schemas::Status::Ok:
				return "";
			case Schemas::Status::BadField:
				return "a field named a type the storage cannot hold";
			case Schemas::Status::DuplicateField:
				return "two fields share a name";
			case Schemas::Status::Conflict:
				return "that name is already a component with different fields";
			case Schemas::Status::Unnamed:
				return "a component needs a name";
			case Schemas::Status::Exhausted:
				return "this process has described as many components as it can hold";
			}
			return "the declaration was refused";
		}

		std::vector<std::string> CheckTags(lua_State *state, int index);
		std::vector<std::string_view> TagViews(const std::vector<std::string> &tags);

		// --- World:DefineComponent -------------------------------------------

		// The field list a script wrote, read out of a Luau table.
		//
		// **The strings are owned here**, because `FieldSpec` holds views and the
		// Luau stack values they would otherwise point into are popped by
		// `lua_next` before `Register` ever runs.
		struct Declaration {
			std::vector<std::string> Names;
			std::vector<std::string> Enums;
			std::vector<PropertyType> Types;
			std::vector<FieldPacking> Packings;
		};

		// `Kind = "Enum.BodyKind"` names an enum field; everything else is a
		// plain type spelling. One string per field rather than a nested table,
		// because a field declaration is one fact and `{ Type = ..., Enum = ... }`
		// would be two lines to say it.
		void ReadFieldType(lua_State *state, std::string_view spelling, Declaration &into) {
			constexpr std::string_view ENUM_PREFIX = "Enum.";

			if (spelling.rfind(ENUM_PREFIX, 0) == 0) {
				const std::string_view set = spelling.substr(ENUM_PREFIX.size());
				if (set.empty()) {
					luaL_errorL(state, "'Enum.' needs the name of a registered enum after it");
				}
				into.Types.push_back(PropertyType::Enum);
				into.Enums.emplace_back(set);
				into.Packings.push_back(FieldPacking::Native);
				return;
			}

			PropertyType type = PropertyType::Opaque;
			FieldPacking packing = FieldPacking::Native;
			if (!Schemas::FieldTypeNamed(spelling, type, packing)) {
				luaL_errorL(state, "'%s' is not a field type", std::string(spelling).c_str());
			}

			into.Types.push_back(type);
			into.Enums.emplace_back();
			into.Packings.push_back(packing);
		}

		// `World:DefineComponent(name, { Field = "type", ... })`
		int WorldDefineComponent(lua_State *state) {
			RequireWorldWritable(state, "World:DefineComponent");
			const char *name = luaL_checkstring(state, 2);
			if (ClientExecution(state) && Schemas::Find(Name(name)) == nullptr)
				luaL_errorL(state, "new component definitions belong to the server");
			luaL_checktype(state, 3, LUA_TTABLE);

			Declaration declaration;

			lua_pushnil(state);
			while (lua_next(state, 3) != 0) {
				// **The key is copied before it is read as a string.** `lua_next`
				// needs the key back on the stack unchanged for the next step,
				// and `lua_tostring` on a number key rewrites it in place - which
				// ends the traversal in the middle.
				if (lua_type(state, -2) != LUA_TSTRING) {
					luaL_errorL(state, "a component's fields are named, so every key must be a string");
				}

				size_t length = 0;
				const char *field = lua_tolstring(state, -2, &length);
				declaration.Names.emplace_back(field, length);

				const char *spelling = luaL_checkstring(state, -1);
				ReadFieldType(state, spelling, declaration);

				lua_pop(state, 1);
			}

			std::vector<FieldSpec> fields;
			fields.reserve(declaration.Names.size());
			for (size_t at = 0; at < declaration.Names.size(); at++) {
				fields.push_back(
					FieldSpec{
						declaration.Names[at],
						declaration.Types[at],
						declaration.Enums[at],
						declaration.Packings[at]
					}
				);
			}

			const Schemas::Result result = Schemas::Register(name, fields);
			if (result.Why != Schemas::Status::Ok) {
				luaL_errorL(state, "cannot declare component '%s': %s", name, Explain(result.Why));
			}

			// Whether this call created it or agreed with a declaration already
			// there. Two scripts declaring one component is legal and an author
			// loading a library may want to know which happened.
			lua_pushboolean(state, result.Created);
			return 1;
		}

		// `World:HasComponentType(name)`
		int WorldHasComponentType(lua_State *state) {
			const char *name = luaL_checkstring(state, 2);
			lua_pushboolean(state, Schemas::Find(Name(name)) != nullptr);
			return 1;
		}

		// `World:GetComponentSchema(name)` -> `{ Field = "type" }`
		//
		// **Sorted by field name rather than in layout order.** The layout is
		// widest-first because that is what packs; a person reading a list wants
		// it alphabetical, and nothing about a script's view of a component
		// should depend on how the storage chose to arrange it.
		int WorldGetComponentSchema(lua_State *state) {
			const char *name = luaL_checkstring(state, 2);

			const Schema *schema = Schemas::Find(Name(name));
			if (schema == nullptr) {
				lua_pushnil(state);
				return 1;
			}

			lua_newtable(state);
			for (const FieldDescriptor &field : schema->Fields()) {
				if (field.Packing != FieldPacking::Native) {
					lua_pushstring(state, ecs::Describe(field.Packing));
				} else if (field.Type == PropertyType::Enum) {
					const std::string spelling = "Enum." + std::string(field.Enum.Text());
					lua_pushstring(state, spelling.c_str());
				} else {
					lua_pushstring(state, ecs::Describe(field.Type));
				}
				lua_setfield(state, -2, field.Spelling.data());
			}
			return 1;
		}

		// `World:SetComponentTags(name, { "tag" })`
		int WorldSetComponentTags(lua_State *state) {
			RequireWorldWritable(state, "component metadata");
			RequireServer(state);
			const char *name = luaL_checkstring(state, 2);
			const ComponentId component = Components::Find(Name(name));
			if (!component.IsValid() || Schemas::Of(component) == nullptr) {
				luaL_errorL(state, "'%s' is not a script component", name);
			}
			const std::vector<std::string> tags = CheckTags(state, 3);
			const std::vector<std::string_view> views = TagViews(tags);
			lua_pushboolean(state, Schemas::SetTags(component, views));
			return 1;
		}

		// `World:SetComponentFieldTags(name, field, { "tag" })`
		int WorldSetComponentFieldTags(lua_State *state) {
			RequireWorldWritable(state, "component metadata");
			RequireServer(state);
			const char *name = luaL_checkstring(state, 2);
			const ComponentId component = Components::Find(Name(name));
			if (!component.IsValid() || Schemas::Of(component) == nullptr) {
				luaL_errorL(state, "'%s' is not a script component", name);
			}
			const char *field = luaL_checkstring(state, 3);
			const std::vector<std::string> tags = CheckTags(state, 4);
			const std::vector<std::string_view> views = TagViews(tags);
			lua_pushboolean(state, Schemas::SetFieldTags(component, Name(field), views));
			return 1;
		}

		// `World:ExposeComponentField(name, field, exposed)`
		int WorldExposeComponentField(lua_State *state) {
			RequireWorldWritable(state, "component metadata");
			RequireServer(state);
			const char *name = luaL_checkstring(state, 2);
			const ComponentId component = Components::Find(Name(name));
			if (!component.IsValid() || Schemas::Of(component) == nullptr) {
				luaL_errorL(state, "'%s' is not a script component", name);
			}
			const char *field = luaL_checkstring(state, 3);
			const bool exposed = lua_toboolean(state, 4) != 0;
			lua_pushboolean(state, Schemas::SetFieldExposed(component, Name(field), exposed));
			return 1;
		}

		// `World:GetComponentMetadata(name)` -> `{ Tags = {}, Fields = {} }`
		int WorldGetComponentMetadata(lua_State *state) {
			const char *name = luaL_checkstring(state, 2);
			const Schema *schema = Schemas::Find(Name(name));
			if (schema == nullptr) {
				lua_pushnil(state);
				return 1;
			}

			const std::vector<std::string> componentTags = schema->Tags();
			lua_newtable(state);
			lua_newtable(state);
			for (size_t at = 0; at < componentTags.size(); at++) {
				lua_pushlstring(state, componentTags[at].data(), componentTags[at].size());
				lua_rawseti(state, -2, static_cast<int>(at) + 1);
			}
			lua_setfield(state, -2, "Tags");

			lua_newtable(state);
			for (const FieldDescriptor &field : schema->Fields()) {
				lua_newtable(state);
				const std::string type = field.Type == PropertyType::Enum
											 ? "Enum." + std::string(field.Enum.Text())
											 : std::string(ecs::Describe(field.Type));
				lua_pushlstring(state, type.data(), type.size());
				lua_setfield(state, -2, "Type");
				lua_pushstring(state, ecs::Describe(field.Packing));
				lua_setfield(state, -2, "Packing");
				lua_newtable(state);
				for (size_t at = 0; at < field.Tags.size(); at++) {
					lua_pushlstring(state, field.Tags[at].data(), field.Tags[at].size());
					lua_rawseti(state, -2, static_cast<int>(at) + 1);
				}
				lua_setfield(state, -2, "Tags");
				lua_pushboolean(state, field.Exposed);
				lua_setfield(state, -2, "Exposed");
				lua_setfield(state, -2, field.Spelling.data());
			}
			lua_setfield(state, -2, "Fields");
			return 1;
		}

		// `World:CreateEntity(name?)`
		//
		// **A bare entity: no class, no place in the tree, nothing drawn.** That
		// is what makes it the ECS surface rather than a second `Instance.new` -
		// an entity is a directory slot and a row is what a component buys, so
		// one created here costs a handle until a script attaches something.
		//
		// It is still an `Instance` on the script side, because it is still an
		// entity and there is nothing else for a handle to be. Asking one for
		// `.Name` or `.Parent` fails the way any missing member does: those are
		// properties of the `Instance` class, and this is not an instance of any
		// class.
		int WorldCreateEntity(lua_State *state) {
			RequireWorldWritable(state, "World:CreateEntity");
			Store &store = StoreOf(state);
			const bool local = ClientExecution(state);
			if (!local && !lua_isnoneornil(state, 2) &&
				ecs::IsClientLocalInstance(store, store.Find(luaL_checkstring(state, 2))))
				luaL_errorL(state, "a server entity name is already owned by the client");
			if (local && !lua_isnoneornil(state, 2)) {
				const Entity existing = store.Find(luaL_checkstring(state, 2));
				if (store.Alive(existing) &&
					(!Store::IsPredicted(existing) || !ecs::IsClientLocalInstance(store, existing)))
					luaL_errorL(state, "a local entity name is already owned by another runtime");
			}
			const Entity entity = lua_isnoneornil(state, 2)
									  ? (local ? store.CreatePredicted() : store.Create())
									  : (local ? store.CreatePredicted(luaL_checkstring(state, 2))
											   : store.Create(luaL_checkstring(state, 2)));
			if (local && entity != ecs::NULL_ENTITY) {
				if (!Store::IsPredicted(entity))
					luaL_errorL(state, "a local entity name is already owned by the authority");
				store.Set(entity, ecs::ClientLocal{});
			}

			if (entity == ecs::NULL_ENTITY) {
				// The realistic cause, and the one worth naming: a replica may
				// not mint an authoritative entity, because that index belongs
				// to whoever owns the simulation.
				if (store.AdoptOnly()) {
					luaL_errorL(
						state,
						"this world is a replica and the authority owns its entities. "
						"Test RunService:IsServer() first"
					);
				}
				luaL_errorL(state, "the world could not create an entity");
			}

			PushInstanceValue(state, entity);
			return 1;
		}

		// The component ids a query's arguments name, checked.
		//
		// **A name nothing registered is an error rather than an empty result.**
		// A typo in a query would otherwise be a loop that never runs, which
		// reads exactly like a world with nothing in it.
		std::vector<ComponentId> CheckTerms(lua_State *state, int first) {
			const int top = lua_gettop(state);
			if (top < first) {
				luaL_errorL(state, "a query has to name at least one component");
			}

			std::vector<ComponentId> terms;
			terms.reserve(static_cast<size_t>(top - first + 1));

			for (int argument = first; argument <= top; argument++) {
				const char *name = luaL_checkstring(state, argument);
				const ComponentId id = Components::Find(Name(name));
				if (!id.IsValid()) {
					luaL_errorL(state, "no component named '%s'", name);
				}
				terms.push_back(id);
			}
			return terms;
		}

		std::vector<ComponentId> CheckTermTable(lua_State *state, int index, const char *label) {
			luaL_checktype(state, index, LUA_TTABLE);
			std::vector<ComponentId> terms;
			const size_t count = lua_objlen(state, index);
			terms.reserve(count);
			for (size_t at = 1; at <= count; at++) {
				lua_rawgeti(state, index, static_cast<int>(at));
				const char *name = luaL_checkstring(state, -1);
				const ComponentId id = Components::Find(Name(name));
				if (!id.IsValid()) {
					luaL_errorL(state, "no component named '%s' in %s filter", name, label);
				}
				terms.push_back(id);
				lua_pop(state, 1);
			}
			return terms;
		}

		std::vector<std::string> CheckTags(lua_State *state, int index) {
			luaL_checktype(state, index, LUA_TTABLE);
			std::vector<std::string> tags;
			const size_t count = lua_objlen(state, index);
			tags.reserve(count);
			for (size_t at = 1; at <= count; at++) {
				lua_rawgeti(state, index, static_cast<int>(at));
				size_t length = 0;
				const char *tag = luaL_checklstring(state, -1, &length);
				tags.emplace_back(tag, length);
				lua_pop(state, 1);
			}
			return tags;
		}

		std::vector<std::string_view> TagViews(const std::vector<std::string> &tags) {
			std::vector<std::string_view> views;
			views.reserve(tags.size());
			for (const std::string &tag : tags) {
				views.emplace_back(tag);
			}
			return views;
		}

		// `World:Query(...componentNames)` -> `{ Instance }`
		//
		// **An array, not an iterator.** A coroutine-shaped iterator would hold
		// the storage open across a yield, and `Store::EachMatching` defers
		// structural changes for the length of the call precisely so a body may
		// create and destroy - a suspended iterator would have that scope open
		// for as long as the script felt like. The array is also what lets a
		// script destroy every match without walking a collection it is editing.
		int WorldQuery(lua_State *state) {
			Store &store = StoreOf(state);
			const std::vector<ComponentId> terms = CheckTerms(state, 2);

			const bool client = ClientExecution(state);
			lua_newtable(state);
			int index = 0;

			store.EachMatching(terms, [state, &store, client, &index](Entity entity) {
				if (!InstanceVisibleToScript(store, entity, client)) return;
				PushInstanceValue(state, entity);
				lua_rawseti(state, -2, ++index);
			});
			return 1;
		}

		// `World:QueryFiltered({ include... }, { exclude... })`
		int WorldQueryFiltered(lua_State *state) {
			Store &store = StoreOf(state);
			const std::vector<ComponentId> required = CheckTermTable(state, 2, "include");
			const std::vector<ComponentId> excluded = CheckTermTable(state, 3, "exclude");
			const QueryTerms terms{
				{},
				std::span<const ComponentId>(required),
				std::span<const ComponentId>(excluded),
			};

			const bool client = ClientExecution(state);
			lua_newtable(state);
			int index = 0;
			store.EachMatching(terms, [state, &store, client, &index](Entity entity) {
				if (!InstanceVisibleToScript(store, entity, client)) return;
				PushInstanceValue(state, entity);
				lua_rawseti(state, -2, ++index);
			});
			return 1;
		}

		// `World:Count(...componentNames)`
		int WorldCount(lua_State *state) {
			Store &store = StoreOf(state);
			const std::vector<ComponentId> terms = CheckTerms(state, 2);
			const bool client = ClientExecution(state);
			size_t count = 0;
			store.EachMatching(terms, [&](Entity entity) {
				if (InstanceVisibleToScript(store, entity, client)) ++count;
			});
			lua_pushinteger(state, static_cast<int>(count));
			return 1;
		}

		// Holds a read-only pass open, and closes it when a body raises too:
		// Luau raises by throwing a C++ exception, so this destructor runs.
		class ReadOnlyScope {
		  public:
			explicit ReadOnlyScope(LuauContext &context) : Context(context) {
				Context.ReadOnlyDepth++;
			}
			~ReadOnlyScope() {
				Context.ReadOnlyDepth--;
			}
			ReadOnlyScope(const ReadOnlyScope &) = delete;
			ReadOnlyScope &operator=(const ReadOnlyScope &) = delete;

		  private:
			LuauContext &Context;
		};

		// The body of `ForEach` and `ForEachParallel`.
		//
		// `World:ForEach(name..., function(entity, value...) end)`. The matches
		// are collected first, as `Query` does, so a body may destroy or add
		// components freely. Before each call the entity is checked again: one
		// an earlier body destroyed or stripped of a term is skipped, never
		// handed over half-matching. Each value is what `GetComponent` answers.
		int ForEachMatch(lua_State *state, bool readOnly) {
			const int top = lua_gettop(state);
			if (top < 3 || !lua_isfunction(state, top)) {
				luaL_errorL(state, "ForEach takes component names and then a function");
			}
			const int body = top;

			std::vector<ComponentId> terms;
			std::vector<const Schema *> schemas;
			for (int argument = 2; argument < body; argument++) {
				ComponentId id;
				schemas.push_back(CheckComponent(state, luaL_checkstring(state, argument), id));
				terms.push_back(id);
			}

			Store &store = StoreOf(state);
			const bool client = ClientExecution(state);
			std::vector<Entity> found;
			store.EachMatching(terms, [&](Entity entity) {
				if (InstanceVisibleToScript(store, entity, client)) found.push_back(entity);
			});

			LuauContext &context = ContextOf(state);
			std::optional<ReadOnlyScope> scope;
			if (readOnly) scope.emplace(context);

			const int arguments = 1 + static_cast<int>(terms.size());
			for (const Entity entity : found) {
				bool matches = store.Alive(entity);
				for (const ComponentId id : terms) {
					matches = matches && store.HasComponent(entity, id);
				}
				if (!matches) continue;

				lua_rawcheckstack(state, arguments + 1);
				lua_pushvalue(state, body);
				PushInstanceValue(state, entity);
				const Entity readable = InstanceForScriptRead(store, entity, client);
				for (size_t at = 0; at < terms.size(); at++) {
					PushComponentValue(state, store, readable, terms[at], schemas[at], client);
				}
				lua_call(state, arguments, 0);
			}
			return 0;
		}

		// `World:ForEach(name..., body)`
		int WorldForEach(lua_State *state) {
			return ForEachMatch(state, false);
		}

		// `World:ForEachParallel(name..., body)`, the read-only pass.
		int WorldForEachParallel(lua_State *state) {
			return ForEachMatch(state, true);
		}

		// --- the instance half -------------------------------------------------

		// `entity:SetComponent(name, values)`
		//
		// **Adds or replaces, and the fields a script left out keep what they
		// had.** `SetComponent("Health", { Current = 50 })` on an entity that
		// already has one is a write to `Current` alone, because that is what
		// anybody writing that line means. On an entity that does not, the
		// missing fields take the type's zero - which is what a fresh component
		// is, and is why the value is default-constructed before the table is
		// applied rather than after.
		int InstanceSetComponent(lua_State *state) {
			Store &store = StoreOf(state);
			const Entity entity = CheckEntity(state, 1);
			const char *name = luaL_checkstring(state, 2);

			RequireWorldWritable(state, "SetComponent");
			ComponentId id;
			const Schema *described = CheckComponent(state, name, id);
			RequireLocalComponent(state, entity, id);

			// **An engine component is assigned through its properties.** Added
			// default-constructed first when missing, so the properties that
			// read it have something to write into.
			if (described == nullptr) {
				RequireScriptWritableEngine(state, id, name);
				if (!lua_isnoneornil(state, 3)) luaL_checktype(state, 3, LUA_TTABLE);
				if (!AddDefaultComponent(store, entity, id)) {
					luaL_errorL(state, "could not add '%s'", name);
				}
				if (lua_isnoneornil(state, 3)) return 0;

				const bool client = ClientExecution(state);
				const auto properties = EngineComponentProperties(store, entity, id);
				lua_pushnil(state);
				while (lua_next(state, 3) != 0) {
					if (lua_type(state, -2) != LUA_TSTRING) {
						luaL_errorL(state, "a component's fields are named, so every key must be a string");
					}
					const std::string_view key = lua_tostring(state, -2);
					const ecs::PropertyDescriptor *match = nullptr;
					for (const ecs::PropertyDescriptor *property : properties) {
						if (property->Spelling == key) match = property;
					}
					if (match == nullptr) {
						luaL_errorL(state, "'%s' has no field '%s'", name, std::string(key).c_str());
					}
					WriteEngineProperty(state, store, entity, *match, -1, client);
					lua_pop(state, 1);
				}
				return 0;
			}
			const Schema &schema = *described;

			// A tag - a component with no fields - takes no value at all, and
			// the table is optional for one.
			const bool tag = schema.Fields().empty();
			if (!tag) {
				luaL_checktype(state, 3, LUA_TTABLE);
			}

			ComponentValue value(schema, Components::Describe(id));

			// The current value first, so an unmentioned field keeps it. Null
			// when the entity does not carry the component yet, and then the
			// default-constructed blob is already the right starting point.
			value.CopyFrom(store.GetComponent(entity, id));

			if (!tag) {
				lua_pushnil(state);
				while (lua_next(state, 3) != 0) {
					if (lua_type(state, -2) != LUA_TSTRING) {
						luaL_errorL(state, "a component's fields are named, so every key must be a string");
					}

					const char *key = lua_tostring(state, -2);
					const FieldDescriptor *field = schema.Find(std::string_view(key));
					if (field == nullptr) {
						luaL_errorL(state, "'%s' has no field '%s'", name, key);
					}

					// **The string case is separate here for the reason it is
					// separate everywhere else**: the destination is a live
					// `std::string` and the shared marshaller writes into raw
					// bytes, which would overwrite an allocated pointer.
					alignas(8) std::array<std::byte, 8> scratch{};
					void *target = field->Packing == FieldPacking::Native ? value.At(*field) : scratch.data();
					bool written = true;
					if (field->Type == PropertyType::String) {
						size_t length = 0;
						const char *text = luaL_checklstring(state, -1, &length);
						if (length > Schemas::MAXIMUM_STRING_BYTES) {
							luaL_errorL(
								state,
								"'%s.%s' is longer than %d bytes",
								name,
								key,
								static_cast<int>(Schemas::MAXIMUM_STRING_BYTES)
							);
						}
						*static_cast<std::string *>(target) = std::string(text, length);
					} else {
						written = ReadPropertyValue(state, -1, field->Type, field->Enum, target);
					}
					if (written && field->Packing != FieldPacking::Native) {
						written = Schemas::WriteField(value.RawMutable(), *field, target);
					}
					if (!written) {
						luaL_errorL(state, "'%s.%s' cannot take that value", name, key);
					}

					lua_pop(state, 1);
				}
			}

			store.SetComponent(entity, id, value.Raw());
			return 0;
		}

		// `entity:GetComponent(name)` -> `{ Field = value }` or nil
		int InstanceGetComponent(lua_State *state) {
			Store &store = StoreOf(state);
			const Entity entity = InstanceForScriptRead(store, CheckEntity(state, 1), ClientExecution(state));
			const char *name = luaL_checkstring(state, 2);

			ComponentId id;
			const Schema *schema = CheckComponent(state, name, id);
			PushComponentValue(state, store, entity, id, schema, ClientExecution(state));
			return 1;
		}

		// `entity:HasComponent(name)`
		int InstanceHasComponent(lua_State *state) {
			Store &store = StoreOf(state);
			const Entity entity = InstanceForScriptRead(store, CheckEntity(state, 1), ClientExecution(state));
			const char *name = luaL_checkstring(state, 2);

			// **Not `CheckComponent`, because asking is not reaching.** A name
			// nothing declared is a "no" rather than an error: the entity either
			// carries it or does not.
			const ComponentId id = Components::Find(Name(name));
			lua_pushboolean(state, id.IsValid() && store.HasComponent(entity, id));
			return 1;
		}

		// `entity:RemoveComponent(name)`
		int InstanceRemoveComponent(lua_State *state) {
			Store &store = StoreOf(state);
			const Entity entity = CheckEntity(state, 1);
			const char *name = luaL_checkstring(state, 2);

			RequireWorldWritable(state, "RemoveComponent");
			ComponentId id;
			if (CheckComponent(state, name, id) == nullptr) RequireScriptWritableEngine(state, id, name);
			RequireLocalComponent(state, entity, id);

			store.RemoveComponent(entity, id);
			return 0;
		}

		// `entity:GetComponents()` -> `{ string }`
		//
		// **Every component, including the ones the engine declared.** A `Part`
		// answers with `scene.Visual` and the rest, which is the honest view of
		// what an instance is and is exactly what a debug panel needs. Sorted by
		// name so two runs agree - the storage's own order is by registration id,
		// which is stable within a build and says nothing to a reader.
		int InstanceGetComponents(lua_State *state) {
			Store &store = StoreOf(state);
			const Entity entity = InstanceForScriptRead(store, CheckEntity(state, 1), ClientExecution(state));

			std::vector<std::string_view> names;
			for (const ComponentId id : store.ComponentsOf(entity)) {
				names.push_back(Components::Describe(id).Name.Text());
			}
			std::sort(names.begin(), names.end());

			lua_newtable(state);
			for (size_t at = 0; at < names.size(); at++) {
				lua_pushlstring(state, names[at].data(), names[at].size());
				lua_rawseti(state, -2, static_cast<int>(at) + 1);
			}
			return 1;
		}
	}

	void RequireWorldWritable(lua_State *state, const char *what) {
		if (ContextOf(state).ReadOnlyDepth > 0) {
			luaL_errorL(state, "%s writes the world, and World:ForEachParallel is read-only", what);
		}
	}

	void OpenEcs(lua_State *state) {
		LuauContext &context = ContextOf(state);

		static const struct {
			const char *Name;
			lua_CFunction Function;
		} WORLD[] = {
			{"DefineComponent", WorldDefineComponent},
			{"HasComponentType", WorldHasComponentType},
			{"GetComponentSchema", WorldGetComponentSchema},
			{"SetComponentTags", WorldSetComponentTags},
			{"SetComponentFieldTags", WorldSetComponentFieldTags},
			{"ExposeComponentField", WorldExposeComponentField},
			{"GetComponentMetadata", WorldGetComponentMetadata},
			{"CreateEntity", WorldCreateEntity},
			{"Query", WorldQuery},
			{"QueryFiltered", WorldQueryFiltered},
			{"Count", WorldCount},
			{"ForEach", WorldForEach},
			{"ForEachParallel", WorldForEachParallel},
		};

		lua_newtable(state);
		for (const auto &entry : WORLD) {
			lua_pushlightuserdata(state, &context);
			lua_pushcclosure(state, entry.Function, entry.Name, 1);
			lua_setfield(state, -2, entry.Name);
		}
		lua_setglobal(state, "World");

		// `EngineComponents.Visual` -> "scene.Visual", for the component finders
		// and every other method that takes a component name. Reading a name
		// that is not there raises, so a typo is not a silent nil.
		lua_newtable(state);
		for (const auto &[shortName, fullName] : EngineComponentNames()) {
			lua_pushlstring(state, fullName.data(), fullName.size());
			lua_setfield(state, -2, std::string(shortName).c_str());
		}
		lua_newtable(state);
		lua_pushcfunction(
			state,
			[](lua_State *inner) -> int {
				luaL_errorL(inner, "no engine component named '%s'", luaL_tolstring(inner, 2, nullptr));
			},
			"EngineComponents.__index"
		);
		lua_setfield(state, -2, "__index");
		lua_setmetatable(state, -2);
		lua_setreadonly(state, -1, true);
		lua_setglobal(state, "EngineComponents");

		// **On the shared instance method table rather than on a wrapper**, and
		// that follows from the model rather than being a convenience: the thing
		// a component is attached to is an entity, and every `Instance` userdata
		// already is one. A separate `Entity` type would have been a second
		// handle onto the same sixty-four bits.
		//
		// `OpenInstances` builds that table, so this runs after it -
		// `LuauRuntime` orders the two.
		static const struct {
			const char *Name;
			lua_CFunction Function;
		} METHODS[] = {
			{EcsInstanceMethodName(EcsInstanceMethod::SetComponent), InstanceSetComponent},
			{EcsInstanceMethodName(EcsInstanceMethod::GetComponent), InstanceGetComponent},
			{EcsInstanceMethodName(EcsInstanceMethod::HasComponent), InstanceHasComponent},
			{EcsInstanceMethodName(EcsInstanceMethod::RemoveComponent), InstanceRemoveComponent},
			{EcsInstanceMethodName(EcsInstanceMethod::GetComponents), InstanceGetComponents},
		};

		lua_getfield(state, LUA_REGISTRYINDEX, "engine.instance.methods");
		for (const auto &entry : METHODS) {
			lua_pushlightuserdata(state, &context);
			lua_pushcclosure(state, entry.Function, entry.Name, 1);
			lua_setfield(state, -2, entry.Name);
		}
		lua_pop(state, 1);
	}
}
