#include "ScriptEdits.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Values.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <exception>
#include <functional>
#include <string_view>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>

namespace studio {

	namespace {
		using engine::core::Name;
		using engine::ecs::ClassId;
		using engine::ecs::ComponentId;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::PropertyDescriptor;
		using engine::ecs::PropertyKind;
		using engine::ecs::PropertyType;
		using engine::ecs::Store;
		using engine::game::PropertyValue;

		// What a command recorded outside a recording is called until a
		// `SetWaypoint` names it.
		constexpr std::string_view PLUGIN_EDIT = "Plugin edit";

		// Whether an instance and everything under it stay out of the photograph:
		// a row that is not an instance, or one a save leaves out.
		bool Excluded(const Store &store, Entity instance) {
			return !store.ClassOf(instance).IsValid() || store.Has<engine::ecs::NotArchivable>(instance) ||
				   store.Has<engine::scene::TransientComponent>(instance) ||
				   engine::ecs::IsClientLocalInstance(store, instance);
		}

		// Visits every photographed instance, parents before their children.
		template <class Body> void EachAuthored(Store &store, Body &&body) {
			std::vector<Entity> pending;
			store.EachRoot([&](Entity root) { pending.push_back(root); });
			std::reverse(pending.begin(), pending.end());
			std::vector<Entity> children;
			while (!pending.empty()) {
				const Entity instance = pending.back();
				pending.pop_back();
				if (Excluded(store, instance)) continue;
				body(instance);
				children.clear();
				store.EachChild(instance, [&](Entity child) { children.push_back(child); });
				pending.insert(pending.end(), children.rbegin(), children.rend());
			}
		}

		// Whether a property is a camera's viewer mode, which belongs to the
		// viewer rather than to the scene. A save leaves it out for that reason.
		bool IsViewerCameraMode(ClassId klass, const PropertyDescriptor &property) {
			return property.Spelling == "CameraType" && property.Kind == PropertyKind::Resource &&
				   engine::ecs::Classes::IsA(klass, engine::scene::CameraClass());
		}
	}

	ScriptEditCapture::ScriptEditCapture() : Token(std::make_shared<int>(0)) {}

	ScriptEditCapture::~ScriptEditCapture() = default;

	void
	ScriptEditCapture::Arm(engine::world::Universe &universe, Store &store, engine::world::WorldId world) {
		if (Store_ == &store && World_ == world) return;
		if (Armed()) Release(&universe);
		Store_ = &store;
		World_ = world;
		// The observer holds the token weakly, so a store that outlives this
		// object calls into nothing.
		std::weak_ptr<int> alive = Token;
		store.OnDestroyingInstance([this, alive, &store](Entity doomed) {
			if (alive.expired()) return;
			Destroying(store, doomed);
		});
	}

	void ScriptEditCapture::BeginRecording(
		engine::world::Universe &universe,
		Store &store,
		engine::world::WorldId world,
		CommandLog &log,
		std::string identifier,
		std::string description
	) {
		Arm(universe, store, world);
		Log = &log;
		RecordingIdentifier = std::move(identifier);
		RecordingDescription = std::move(description);
		Retake(store, log);
	}

	void ScriptEditCapture::BeginWaypoints(
		engine::world::Universe &universe, Store &store, engine::world::WorldId world, CommandLog &log
	) {
		const bool watching = Store_ == &store && World_ == world;
		if (!watching && !RecordingIdentifier.empty()) return;
		Arm(universe, store, world);
		Log = &log;
		Waypoints = true;
		if (!watching) Retake(store, log);
	}

	void ScriptEditCapture::EndRecording(Store &store, CommandLog &log) {
		if (Store_ != &store) return;
		RecordingIdentifier.clear();
		RecordingDescription.clear();
		if (!Waypoints) {
			Stop(store);
			return;
		}
		// A cancel put things back, and that is not a script's write.
		if (Take(store, log) != Last) Retake(store, log);
	}

	bool ScriptEditCapture::Live(CommandLog &log) {
		if (!RecordingIdentifier.empty() && !log.IsRecordingInProgress(RecordingIdentifier)) {
			RecordingIdentifier.clear();
			RecordingDescription.clear();
		}
		return !RecordingIdentifier.empty() || Waypoints;
	}

	std::string ScriptEditCapture::Description() const {
		return RecordingIdentifier.empty() ? std::string(PLUGIN_EDIT) : RecordingDescription;
	}

	void ScriptEditCapture::Flush(Store &store, CommandLog &log) {
		if (Store_ != &store || log.IsReplaying()) return;
		if (!Live(log)) {
			Stop(store);
			return;
		}
		Record(store, log, nullptr);
	}

	void ScriptEditCapture::Retake(Store &store, CommandLog &log) {
		if (Store_ != &store) return;
		Rows.clear();
		ResourceRows.clear();
		EachAuthored(store, [&](Entity instance) { Keep(instance, ReadRow(store, instance)); });
		Last = Take(store, log);
	}

	void ScriptEditCapture::Stop(Store &store) {
		store.OnDestroyingInstance({});
		Release(nullptr);
	}

	void ScriptEditCapture::Release(engine::world::Universe *universe) {
		if (universe != nullptr && Store_ != nullptr && World_.IsValid() && !universe->TickInFlight()) {
			Store *const watched = Store_;
			(void)universe->Enter(World_, [watched](Store &store) {
				if (&store == watched) store.OnDestroyingInstance({});
			});
		}
		Store_ = nullptr;
		World_ = {};
		Log = nullptr;
		RecordingIdentifier.clear();
		RecordingDescription.clear();
		Waypoints = false;
		Rows.clear();
		ResourceRows.clear();
		Last = {};
	}

	void ScriptEditCapture::WindowOpened(Store &store, CommandLog &log) {
		if (Store_ != &store || log.IsReplaying()) return;
		if (!Live(log)) {
			Stop(store);
			return;
		}
		if (Take(store, log) != Last) Retake(store, log);
	}

	void ScriptEditCapture::WindowClosed(Store &store, CommandLog &log) {
		if (Store_ != &store || log.IsReplaying()) return;
		if (!Live(log)) {
			Stop(store);
			return;
		}
		// A recording is short and must miss nothing, so it always compares.
		// Waypoint watching lasts the session and compares only when the
		// fingerprint says something a row reads has moved.
		if (!RecordingIdentifier.empty() || Take(store, log) != Last) Record(store, log, nullptr);
	}

	const ScriptEditCapture::ClassProperties &ScriptEditCapture::PropertiesOf(ClassId klass) {
		const auto found = ClassCache.find(klass.Index);
		if (found != ClassCache.end()) return found->second;

		static const Name PARENT("Parent");
		static const Name NAME("Name");
		ClassProperties properties;
		const auto &descriptors = engine::ecs::Classes::Describe(klass).Properties;
		for (uint32_t index = 0; index < descriptors.size(); ++index) {
			const PropertyDescriptor &property = descriptors[index];
			// The parent is the tree, recorded as a reparent. A computed
			// property projects another one, which already carries the change.
			if (!property.Writable || property.Name == PARENT || property.Type == PropertyType::Opaque ||
				property.Kind == PropertyKind::Computed || IsViewerCameraMode(klass, property))
				continue;
			// A save writes the name as part of the tree rather than as a
			// property, so it is not document-writable and is still the author's.
			if (!property.DocumentWritable && property.Name != NAME) continue;
			properties.Captured.push_back(index);
			if (property.Kind == PropertyKind::Resource) properties.HoldsResources = true;
		}
		return ClassCache.emplace(klass.Index, std::move(properties)).first->second;
	}

	ScriptEditCapture::Row ScriptEditCapture::ReadRow(const Store &store, Entity instance) {
		Row row;
		row.Parent = store.ParentOf(instance);
		row.Class = store.ClassOf(instance);
		const ClassProperties &properties = PropertiesOf(row.Class);
		const auto &descriptors = engine::ecs::Classes::Describe(row.Class).Properties;
		row.Values.resize(properties.Captured.size());
		for (size_t index = 0; index < properties.Captured.size(); ++index) {
			const PropertyDescriptor &property = descriptors[properties.Captured[index]];
			if (!engine::game::ReadProperty(store, instance, property, row.Values[index]))
				row.Values[index] = {};
		}

		for (const Name name : engine::ecs::AttributeNames(store, instance)) {
			engine::ecs::AttributeValue held;
			PropertyValue value;
			if (!engine::ecs::GetAttribute(store, instance, name, held) ||
				!engine::game::AttributeToValue(held, value))
				continue;
			row.Attributes.emplace_back(name, std::move(value));
		}
		std::sort(row.Attributes.begin(), row.Attributes.end(), [](const auto &left, const auto &right) {
			return left.first.Text() < right.first.Text();
		});

		const ComponentId tags = engine::ecs::Components::Of<engine::scene::Tags>();
		for (const ComponentId component : store.ComponentsOf(instance)) {
			if (component != tags && engine::ecs::Schemas::Of(component) == nullptr) continue;
			const engine::ecs::TypeDescriptor &type = engine::ecs::Components::Describe(component);
			if (!type.Serialisable || type.Write == nullptr || type.Size == 0) continue;
			engine::core::ByteWriter writer;
			type.Write(writer, store.GetComponent(instance, component), 1);
			row.Components.emplace_back(component, writer.TakeBytes());
		}
		std::sort(row.Components.begin(), row.Components.end(), [](const auto &left, const auto &right) {
			return left.first.Index < right.first.Index;
		});
		return row;
	}

	void ScriptEditCapture::Keep(Entity instance, Row row) {
		if (PropertiesOf(row.Class).HoldsResources)
			ResourceRows.insert(instance);
		else
			ResourceRows.erase(instance);
		Rows.insert_or_assign(instance, std::move(row));
	}

	void ScriptEditCapture::Forget(Entity instance) {
		Rows.erase(instance);
		ResourceRows.erase(instance);
	}

	ScriptEditCapture::Fingerprint ScriptEditCapture::Take(const Store &store, const CommandLog &log) {
		Fingerprint print;
		print.Store = &store;
		print.Layout = store.LayoutRevision();
		// Every component write through `Set` or `GetMutable` moves its type's
		// version, so the sum moves when any row's component bytes may have.
		const size_t count = engine::ecs::Components::Count();
		for (size_t index = 0; index < count; ++index)
			print.Components += store.ComponentMutationVersion(ComponentId(static_cast<uint32_t>(index)));
		if (const auto *table = store.Resource<engine::ecs::AttributeTable>())
			print.Attributes = table->NextRevision;
		print.History = log.HistoryRevision();
		// A resource property reads a world resource, which moves no version,
		// so the few rows holding one are read here.
		for (const Entity instance : ResourceRows) {
			const auto found = Rows.find(instance);
			if (found == Rows.end() || !store.Alive(instance)) continue;
			const ClassProperties &properties = PropertiesOf(found->second.Class);
			const auto &descriptors = engine::ecs::Classes::Describe(found->second.Class).Properties;
			for (const uint32_t index : properties.Captured) {
				const PropertyDescriptor &property = descriptors[index];
				if (property.Kind != PropertyKind::Resource) continue;
				PropertyValue value;
				if (!engine::game::ReadProperty(store, instance, property, value)) continue;
				print.Resources =
					print.Resources * 31 + std::hash<std::string>{}(engine::game::FormatValue(value));
			}
		}
		return print;
	}

	void
	ScriptEditCapture::Record(Store &store, CommandLog &log, const std::unordered_set<Entity> *valuesOf) {
		std::vector<Entity> order;
		std::unordered_set<Entity> visited;
		EachAuthored(store, [&](Entity instance) {
			order.push_back(instance);
			visited.insert(instance);
		});

		// Creates first, so a reparent into a new instance has its target
		// when redone. Only the root of a new subtree is recorded: its
		// document carries the rest.
		std::unordered_set<Entity> created;
		for (const Entity instance : order) {
			if (Rows.contains(instance)) continue;
			created.insert(instance);
			if (!created.contains(store.ParentOf(instance)))
				log.RecordCreate(store, World_, instance, Description());
		}

		for (const Entity instance : order) {
			const auto found = Rows.find(instance);
			if (found == Rows.end()) continue;
			const Entity parent = store.ParentOf(instance);
			if (parent == found->second.Parent) continue;
			log.RecordReparent(World_, instance, found->second.Parent, parent, Description());
			found->second.Parent = parent;
		}

		// A photographed instance that is gone without the destroy observer
		// hearing of it, or that moved somewhere a save leaves out.
		size_t lost = 0;
		for (auto at = Rows.begin(); at != Rows.end();) {
			if (visited.contains(at->first)) {
				++at;
				continue;
			}
			ResourceRows.erase(at->first);
			at = Rows.erase(at);
			++lost;
		}
		if (lost != 0) ENGINE_WARN("{} script edit(s) left the scene in a way undo cannot restore", lost);

		for (const Entity instance : order) {
			if (created.contains(instance)) {
				Keep(instance, ReadRow(store, instance));
				continue;
			}
			if (valuesOf != nullptr && !valuesOf->contains(instance)) continue;
			Row now = ReadRow(store, instance);
			RecordValues(log, instance, Rows.at(instance), now);
			Keep(instance, std::move(now));
		}
		Last = Take(store, log);
	}

	void
	ScriptEditCapture::RecordValues(CommandLog &log, Entity instance, const Row &before, const Row &after) {
		const ClassProperties &properties = PropertiesOf(after.Class);
		const auto &descriptors = engine::ecs::Classes::Describe(after.Class).Properties;
		for (size_t index = 0; index < properties.Captured.size() && index < before.Values.size(); ++index) {
			const PropertyValue &was = before.Values[index];
			const PropertyValue &now = after.Values[index];
			// An unreadable side has nothing a write could put back.
			if (was.Type == PropertyType::Opaque || now.Type == PropertyType::Opaque) continue;
			if (engine::game::ValuesEqual(was, now)) continue;
			log.RecordProperty(
				World_, instance, descriptors[properties.Captured[index]].Name, was, now, Description()
			);
		}

		// Both lists are sorted by name, so one walk pairs them. A side
		// without the name reads as `Opaque`, the absent attribute.
		const auto byName = [](Name left, Name right) { return left.Text() < right.Text(); };
		const PropertyValue absent;
		auto was = before.Attributes.begin();
		auto now = after.Attributes.begin();
		while (was != before.Attributes.end() || now != after.Attributes.end()) {
			if (now == after.Attributes.end() ||
				(was != before.Attributes.end() && byName(was->first, now->first))) {
				log.RecordAttribute(World_, instance, was->first, was->second, absent, Description());
				++was;
			} else if (was == before.Attributes.end() || byName(now->first, was->first)) {
				log.RecordAttribute(World_, instance, now->first, absent, now->second, Description());
				++now;
			} else {
				log.RecordAttribute(World_, instance, now->first, was->second, now->second, Description());
				++was;
				++now;
			}
		}

		// Empty bytes are an absent component, which `RecordComponent` reads as
		// an attach or a removal.
		auto held = before.Components.begin();
		auto holds = after.Components.begin();
		while (held != before.Components.end() || holds != after.Components.end()) {
			const bool onlyBefore =
				holds == after.Components.end() ||
				(held != before.Components.end() && held->first.Index < holds->first.Index);
			const bool onlyAfter =
				held == before.Components.end() ||
				(holds != after.Components.end() && holds->first.Index < held->first.Index);
			const ComponentId component = onlyBefore ? held->first : holds->first;
			const Name name = engine::ecs::Components::Describe(component).Name;
			if (onlyBefore) {
				log.RecordComponent(World_, instance, name, held->second, {}, Description());
				++held;
			} else if (onlyAfter) {
				log.RecordComponent(World_, instance, name, {}, holds->second, Description());
				++holds;
			} else {
				log.RecordComponent(World_, instance, name, held->second, holds->second, Description());
				++held;
				++holds;
			}
		}
	}

	void ScriptEditCapture::Destroying(Store &store, Entity doomed) {
		if (Store_ != &store || Log == nullptr || Log->IsReplaying() || !Live(*Log)) return;
		// Waypoint watching covers plugin code alone. Outside a window, a
		// destroy is Studio's own, which records itself.
		if (RecordingIdentifier.empty() && WindowDepth == 0) return;
		for (Entity at = doomed; at != NULL_ENTITY; at = store.ParentOf(at))
			if (Excluded(store, at)) return;

		// Everything that happened before the destroy is recorded before it,
		// so an undo reverses them in order: the tree in full, since an
		// instance may have moved into or out of the doomed subtree, and the
		// values of the subtree itself. Values elsewhere wait for the window.
		std::unordered_set<Entity> subtree;
		std::vector<Entity> pending{doomed};
		while (!pending.empty()) {
			const Entity instance = pending.back();
			pending.pop_back();
			subtree.insert(instance);
			store.EachChild(instance, [&](Entity child) { pending.push_back(child); });
		}
		Record(store, *Log, &subtree);
		Log->RecordDestroy(store, World_, doomed, Description());
		for (const Entity instance : subtree)
			Forget(instance);
	}

	ScriptEditWindow::ScriptEditWindow(Editor &editor) : Owner(editor) {
		ScriptEditCapture &capture = Owner.ScriptEdits;
		if (!capture.EnterWindow() || !capture.Armed() || Owner.Universe == nullptr ||
			Owner.Commands == nullptr || Owner.Universe->TickInFlight())
			return;
		CommandLog &log = *Owner.Commands;
		(void)Owner.Universe->Enter(capture.World(), [&](Store &store) { capture.WindowOpened(store, log); });
	}

	ScriptEditWindow::~ScriptEditWindow() {
		ScriptEditCapture &capture = Owner.ScriptEdits;
		if (!capture.LeaveWindow() || !capture.Armed() || Owner.Universe == nullptr ||
			Owner.Commands == nullptr || Owner.Universe->TickInFlight())
			return;
		CommandLog &log = *Owner.Commands;
		// Recording allocates, and a destructor must not throw. The window's
		// writes stay in the scene and the next comparison records them.
		try {
			(void)Owner.Universe->Enter(capture.World(), [&](Store &store) {
				capture.WindowClosed(store, log);
			});
		} catch (const std::exception &error) {
			ENGINE_ERROR("could not record a plugin's edits: {}", error.what());
		}
	}
}
