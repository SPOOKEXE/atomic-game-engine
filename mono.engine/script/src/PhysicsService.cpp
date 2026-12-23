// `PhysicsService`, the script view of this world's collision groups.
//
// Each group is handed back as a record of its properties rather than as a
// live object: `Name`, and `CollidesWith`, the names of every group it meets.
// The writes go through `scene/CollisionGroups.hpp`, which also moves the
// affected colliders. A replica's table belongs to its server, so a write
// there raises.
//
// What touches what, and how it feels, is in `PhysicsContacts.cpp`.
//
// No `Index` on the record. A group's index depends on registration order, so
// a script holding one would be holding an unstable number.
//
// @tier L9 · shared

#include "PhysicsServiceRows.hpp"

#include <engine/core/FindName.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/script/BreakSignals.hpp>
#include <engine/script/ContactSignals.hpp>
#include <engine/script/LuauTags.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceSurface.hpp>
#include <engine/script/ShardCopies.hpp>

#include <array>
#include <span>
#include <string>
#include <vector>

namespace engine::script {
	namespace {

		constexpr const char *PHYSICS_METHODS_KEY = "engine.physicsservice.methods";

		ScriptValue GroupNameValue(std::string_view text) {
			ScriptValue value{ValueTag::String};
			value.Text = std::string(text);
			return value;
		}

		// One group's properties, as the record both methods return.
		ScriptValue GroupRecord(const spatial::CollisionGroups &groups, core::Name group) {
			ScriptValue collides{ValueTag::Array};
			for (const core::Name other : groups.Names())
				if (groups.Collidable(group, other)) collides.Items.push_back(GroupNameValue(other.Text()));
			ScriptValue record{ValueTag::Map};
			record.Entries.emplace_back("Name", GroupNameValue(group.Text()));
			record.Entries.emplace_back("CollidesWith", std::move(collides));
			return record;
		}

		// A group name argument. Bounded before it is interned, because an
		// interned name is never freed.
		std::string GroupName(ScriptCall &call, size_t index) {
			std::string name = call.AsString(index);
			if (name.empty() || name.size() > scene::MAXIMUM_COLLISION_GROUP_NAME)
				call.Raise(std::string(Describe(scene::CollisionGroupStatus::InvalidName)).c_str());
			return name;
		}

		ecs::Store &WritableWorld(ScriptCall &call) {
			ecs::Store &store = call.World();
			if (store.AdoptOnly()) call.Raise("collision groups are set by the server");
			RaiseUnlessHome(call, "collision groups are");
			return store;
		}

		void RaiseUnlessOk(ScriptCall &call, scene::CollisionGroupStatus status, std::string_view name) {
			if (status == scene::CollisionGroupStatus::Ok) return;
			call.Raise(("'" + std::string(name) + "': " + std::string(Describe(status))).c_str());
		}

		// `PhysicsService:GetCollisionGroup(name)`: the group's record, or nil
		// when nothing registered that name.
		void GetCollisionGroup(ScriptCall &call) {
			const core::Name name(GroupName(call, 0));
			const spatial::CollisionGroups &groups = scene::CollisionGroupsOf(call.World());
			if (groups.IndexOf(name) == spatial::NO_GROUP) {
				call.ReturnNil();
				return;
			}
			call.ReturnValue(GroupRecord(groups, name));
		}

		// `PhysicsService:GetCollisionGroups()`: every group's record in index
		// order. `Default` is always first.
		void GetCollisionGroups(ScriptCall &call) {
			const spatial::CollisionGroups &groups = scene::CollisionGroupsOf(call.World());
			ScriptValue records{ValueTag::Array};
			for (const core::Name group : groups.Names())
				records.Items.push_back(GroupRecord(groups, group));
			call.ReturnValue(records);
		}

		// `PhysicsService:RegisterCollisionGroup(name)`. A name already there is
		// left alone.
		void RegisterCollisionGroup(ScriptCall &call) {
			const std::string name = GroupName(call, 0);
			if (scene::CollisionGroupsOf(call.World()).IndexOf(core::Name(name)) != spatial::NO_GROUP) return;
			RaiseUnlessOk(call, scene::RegisterCollisionGroup(WritableWorld(call), name), name);
		}

		// `PhysicsService:UnregisterCollisionGroup(name)`. Its parts move to
		// `Default`.
		void UnregisterCollisionGroup(ScriptCall &call) {
			const std::string name = GroupName(call, 0);
			RaiseUnlessOk(call, scene::RemoveCollisionGroup(WritableWorld(call), name), name);
		}

		// `PhysicsService:RenameCollisionGroup(from, to)`.
		void RenameCollisionGroup(ScriptCall &call) {
			const std::string from = GroupName(call, 0);
			const std::string to = GroupName(call, 1);
			RaiseUnlessOk(call, scene::RenameCollisionGroup(WritableWorld(call), from, to), from);
		}

		// `PhysicsService:CollisionGroupSetCollidable(first, second, collidable)`.
		void CollisionGroupSetCollidable(ScriptCall &call) {
			const std::string first = GroupName(call, 0);
			const std::string second = GroupName(call, 1);
			const bool collidable = call.OptionalBoolean(2, true);
			RaiseUnlessOk(
				call,
				scene::SetCollisionGroupsCollidable(WritableWorld(call), first, second, collidable),
				first + "' and '" + second
			);
		}

		// `PhysicsService:CollisionGroupsAreCollidable(first, second)`.
		void CollisionGroupsAreCollidable(ScriptCall &call) {
			const std::string first = GroupName(call, 0);
			const std::string second = GroupName(call, 1);
			const spatial::CollisionGroups &groups = scene::CollisionGroupsOf(call.World());
			for (const std::string &name : {first, second})
				if (groups.IndexOf(core::FindName(name)) == spatial::NO_GROUP)
					RaiseUnlessOk(call, scene::CollisionGroupStatus::Unknown, name);
			call.ReturnBoolean(groups.Collidable(core::FindName(first), core::FindName(second)));
		}

		// `PhysicsService.CollisionGroupCount`, read only.
		void GetCollisionGroupCount(ScriptCall &call) {
			call.ReturnNumber(scene::CollisionGroupsOf(call.World()).Count());
		}
	}

	const ServiceSurface &PhysicsServiceSurface() {
		static constexpr std::array<ServiceMethod, 7> GROUP_METHODS{{
			{"GetCollisionGroup", GetCollisionGroup},
			{"GetCollisionGroups", GetCollisionGroups},
			{"RegisterCollisionGroup", RegisterCollisionGroup},
			{"UnregisterCollisionGroup", UnregisterCollisionGroup},
			{"RenameCollisionGroup", RenameCollisionGroup},
			{"CollisionGroupSetCollidable", CollisionGroupSetCollidable},
			{"CollisionGroupsAreCollidable", CollisionGroupsAreCollidable, true},
		}};

		static const std::vector<ServiceMethod> METHODS = [] {
			std::vector<ServiceMethod> all(GROUP_METHODS.begin(), GROUP_METHODS.end());
			const std::span<const ServiceMethod> contacts = PhysicsContactMethods();
			all.insert(all.end(), contacts.begin(), contacts.end());
			return all;
		}();

		static constexpr auto SIGNALS = [] {
			constexpr size_t CONTACTS = physics::CONTACT_REPORT_KIND_COUNT;
			std::array<ServiceSignal, CONTACTS + BREAK_SIGNALS.size()> signals{};
			for (size_t at = 0; at < CONTACTS; at++)
				signals[at] = {CONTACT_SIGNALS[at], SignalKind::PhysicsContact, CONTACT_SIGNALS[at]};
			for (size_t at = 0; at < BREAK_SIGNALS.size(); at++)
				signals[CONTACTS + at] = {BREAK_SIGNALS[at], SignalKind::PhysicsContact, BREAK_SIGNALS[at]};
			return signals;
		}();

		static constexpr std::array<ServiceProperty, 1> PROPERTIES{{
			{"CollisionGroupCount", GetCollisionGroupCount, nullptr},
		}};

		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "PhysicsService";
			surface.Methods = METHODS;
			surface.Properties = PROPERTIES;
			surface.Signals = SIGNALS;

			// A live property needs a userdata in Luau; see `ServiceSurface`.
			surface.Tag = TAG_PHYSICS_SERVICE;
			surface.MethodsKey = PHYSICS_METHODS_KEY;
			return surface;
		}();
		return SURFACE;
	}
}
