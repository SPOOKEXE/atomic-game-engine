#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/script/Changes.hpp>
#include <engine/script/DataModel.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>

namespace engine::script {

	namespace {
		using ecs::ComponentId;
		using ecs::Entity;
		using ecs::PropertyDescriptor;
		using ecs::PropertyType;
		using ecs::Store;
	}

	bool ChangeQueue::KeySet::Insert(uint64_t key) {
		if ((Count + 1) * 2 > Slots.size()) Grow();
		const size_t mask = Slots.size() - 1;
		// The entity index (the key's high half) picks the neighbourhood and the
		// low half, a name folded with the generation, is spread over it, so
		// one name recorded across instances in creation order fills
		// neighbouring slots.
		const uint64_t spread = static_cast<uint32_t>(key) * 0x9E3779B1ull;
		for (size_t at = ((key >> 32) + (spread >> 16)) & mask;; at = (at + 1) & mask) {
			Slot &slot = Slots[at];
			if (slot.Stamp != Stamp) {
				slot = Slot{key, Stamp};
				Count++;
				return true;
			}
			if (slot.Key == key) return false;
		}
	}

	void ChangeQueue::KeySet::Clear() {
		Count = 0;
		if (++Stamp != 0) return;
		// The stamp wrapped: every slot written under an old stamp is stale.
		for (Slot &slot : Slots)
			slot.Stamp = 0;
		Stamp = 1;
	}

	void ChangeQueue::KeySet::Grow() {
		std::vector<Slot> old;
		old.swap(Slots);
		Slots.assign(std::max<size_t>(64, old.size() * 2), Slot{});
		const uint32_t live = Stamp;
		Stamp = 1;
		Count = 0;
		for (const Slot &slot : old) {
			if (slot.Stamp == live) Insert(slot.Key);
		}
	}

	uint64_t ChangeQueue::KeyOf(Entity instance, core::Name property) {
		return (instance.Id << 32) ^ (instance.Id >> 32) ^ static_cast<uint64_t>(property.Id());
	}

	std::array<std::byte, ChangeQueue::WatchedValue::BYTES>
	ChangeQueue::WatchedValue::Read(const Store &store) const {
		alignas(std::max_align_t) std::array<std::byte, BYTES> value{};
		if (!store.Alive(Instance) || !Get(store, Instance, value.data())) value = {};
		if (Reference) {
			Entity named;
			std::memcpy(&named, value.data(), sizeof(named));
			if (world::IsArriving(store, named)) value = {};
		}
		return value;
	}

	void ChangeQueue::Await(const Store &store, Entity instance, const PropertyDescriptor &property) {
		if (property.Type != PropertyType::Reference || property.Size != sizeof(Entity) ||
			property.Get == nullptr || Compared(instance, property.Name))
			return;
		Entity named;
		if (!property.Get(store, instance, &named) || !world::IsArriving(store, named)) return;
		const bool held = std::ranges::any_of(Awaited, [&](const AwaitedReference &each) {
			return each.Instance == instance && each.Property == property.Name;
		});
		if (!held) Awaited.push_back({instance, property.Name, property.Get});
	}

	void ChangeQueue::Watch(Store &store, Entity instance, core::Name listened) {
		WatchedInstance &watched = Watched[instance.Id];

		if (listened.IsValid()) {
			for (const PropertyDescriptor &property : store.PropertiesOf(instance)) {
				if (property.Name != listened) continue;
				// A string or a list owns memory, so its bytes say nothing.
				const bool plain = property.Type != PropertyType::String &&
								   property.Type != PropertyType::Opaque &&
								   property.Type != PropertyType::NumberSequence &&
								   property.Type != PropertyType::ColorSequence;
				if (!property.Writable && property.Get != nullptr && plain &&
					property.Size <= WatchedValue::BYTES) {
					const auto reading = property.Settled != nullptr ? property.Settled : property.Get;
					if (Compared(instance, listened)) break;
					WatchedValue value{
						instance, property.Name, reading, property.Type == PropertyType::Reference, {}
					};
					value.Last = value.Read(store);
					Values[instance.Id].push_back(value);
				}
				break;
			}
		}

		const auto listens = [&](const PropertyDescriptor &property) {
			return property.Reads != nullptr && (!listened.IsValid() || property.Name == listened);
		};
		if (!watched.All) {
			watched.All = !listened.IsValid();
			// What a property shares a component with is read too: a write that moved
			// only that one is no news of this one.
			std::vector<ComponentId> heard;
			for (const PropertyDescriptor &property : store.PropertiesOf(instance))
				if (listens(property))
					for (const ComponentId component : property.Reads->Ids())
						if (std::ranges::find(heard, component) == heard.end()) heard.push_back(component);
			for (const PropertyDescriptor &property : store.PropertiesOf(instance)) {
				const bool near = std::ranges::any_of(heard, [&](ComponentId component) {
					return Touches(property, component);
				});
				if (!near) continue;
				auto held = std::ranges::find(watched.Readings, property.Name, &Reading::Property);
				if (held == watched.Readings.end()) {
					Reading reading{property.Name};
					reading.Known = Read(store, instance, property, reading.Value);
					held = watched.Readings.insert(held, reading);
				}
				held->Listened = held->Listened || listens(property);
			}
		}

		for (const PropertyDescriptor &property : store.PropertiesOf(instance)) {
			if (!listens(property)) continue;
			Await(store, instance, property);

			for (const ComponentId component : property.Reads->Ids()) {
				// Once per component for the whole world. The sets overlap
				// heavily - `CFrame`, `Position` and `Orientation` all read
				// `Transform` - so a part's eleven properties buy far fewer
				// than eleven subscriptions.
				if (!Subscribed.insert(component.Index).second) {
					continue;
				}
				Subjects.push_back(component);

				Subscriptions.push_back(store.OnChangedComponent(
					component, [this, component](Store &world, Entity changed, const void *) {
						// Fires for every entity whose component moved,
						// watched or not. The filter is what makes a
						// per-type signal a per-instance one, and it is a
						// hash lookup rather than a walk of the listeners.
						if (Watched.contains(changed.Id)) Fan(world, changed, component);
					}
				));
			}
		}
	}

	void ChangeQueue::WatchAttribute(const Store &store, Entity instance, Entity source, core::Name name) {
		std::vector<WatchedAttribute> &held = Attributes[instance.Id];
		if (std::ranges::find(held, name, &WatchedAttribute::Name) != held.end()) return;
		held.push_back({instance, source, name, ScriptAttributeRevision(store, source, name)});
	}

	bool ChangeQueue::Compared(Entity instance, core::Name property) const {
		const auto held = Values.find(instance.Id);
		return held != Values.end() &&
			   std::ranges::find(held->second, property, &WatchedValue::Property) != held->second.end();
	}

	void ChangeQueue::CompareMembers(Store &store) {
		if (Subjects.empty()) return;
		if (!Membership.IsValid()) {
			static std::atomic<uint64_t> queues{0};
			Membership = core::Name("script.ChangeQueue." + std::to_string(++queues));
		}
		if (!ecs::TakeMembership(store, Membership, Subjects, Moved)) {
			for (auto &[id, watched] : Watched)
				Compare(store, Entity{id}, watched);
			return;
		}
		for (const Entity instance : Moved)
			if (const auto held = Watched.find(instance.Id); held != Watched.end())
				Compare(store, instance, held->second);
	}

	void ChangeQueue::Compare(const Store &store, Entity instance, WatchedInstance &watched) {
		if (!store.Alive(instance)) return;
		for (const PropertyDescriptor &property : store.PropertiesOf(instance)) {
			const auto held = std::ranges::find(watched.Readings, property.Name, &Reading::Property);
			uint64_t now = 0;
			if (held == watched.Readings.end() || !held->Known || !Read(store, instance, property, now) ||
				now == held->Value)
				continue;
			held->Value = now;
			held->Moved = Round + 1;
			if (held->Listened) Tell(instance, property.Name);
		}
	}

	void ChangeQueue::Poll(Store &store) {
		CompareMembers(store);
		std::erase_if(Awaited, [&](const AwaitedReference &each) {
			Entity named;
			if (!store.Alive(each.Instance) || !each.Get(store, each.Instance, &named)) return true;
			if (world::IsArriving(store, named)) return false;
			// One that went instead was reported when its reference was cleared.
			if (store.Alive(named)) Record(each.Instance, each.Property);
			return true;
		});
		for (auto &[instance, held] : Values) {
			for (WatchedValue &watched : held) {
				const auto now = watched.Read(store);
				if (now == watched.Last) continue;
				watched.Last = now;
				Record(watched.Instance, watched.Property);
			}
		}
		const auto *table = store.Resource<ecs::AttributeTable>();
		const uint64_t written =
			(table == nullptr ? 0 : table->NextRevision) + DataModelAttributesRevision(store);
		if (written == AttributesPolled && table != nullptr) return;
		AttributesPolled = written;
		for (auto &[instance, held] : Attributes) {
			for (WatchedAttribute &watched : held) {
				const uint64_t revision = ScriptAttributeRevision(store, watched.Source, watched.Name);
				if (revision == watched.Revision) continue;
				watched.Revision = revision;
				Record(watched.Instance, watched.Name);
			}
		}
	}

	void ChangeQueue::Unwatch(Entity instance) {
		Watched.erase(instance.Id);
		Attributes.erase(instance.Id);
		Values.erase(instance.Id);
		std::erase_if(Awaited, [&](const AwaitedReference &each) { return each.Instance == instance; });

		// Anything already queued for it is dropped too. A script that
		// disconnected its last listener and then received the call it had just
		// cancelled would be right to call that a bug.
		const size_t before = Pending.size();
		std::erase_if(Pending, [&](const Change &change) { return change.Instance == instance; });
		if (Pending.size() != before) {
			Queued.Clear();
			for (const Change &change : Pending)
				Queued.Insert(KeyOf(change.Instance, change.Property));
		}
	}

	bool ChangeQueue::Touches(const PropertyDescriptor &property, ComponentId component) {
		return (property.Reads != nullptr && property.Reads->Contains(component)) ||
			   (property.Writes != nullptr && property.Writes->Contains(component));
	}

	bool ChangeQueue::Read(
		const Store &store, Entity instance, const PropertyDescriptor &property, uint64_t &value
	) {
		if (property.Get == nullptr) return false;
		if (property.Type == PropertyType::String) {
			// Text that is worked out may be a whole painting or graph.
			if (property.Kind != ecs::PropertyKind::Field) return false;
			std::string text;
			value = property.Get(store, instance, &text) ? std::hash<std::string_view>{}(text) : 0;
			return true;
		}
		// Wide enough for a `ColorSequence`.
		alignas(std::max_align_t) std::array<std::byte, 1024> bytes;
		if (property.Type == PropertyType::Opaque || property.Size > bytes.size()) return false;
		std::memset(bytes.data(), 0, property.Size);
		value =
			property.Get(store, instance, bytes.data())
				? std::hash<std::string_view>{}({reinterpret_cast<const char *>(bytes.data()), property.Size})
				: 0;
		return true;
	}

	void ChangeQueue::Fan(const Store &store, Entity instance, ComponentId component) {
		WatchedInstance &watched = Watched.find(instance.Id)->second;
		const auto reads = [&](const PropertyDescriptor &property) {
			return property.Reads != nullptr && property.Reads->Contains(component);
		};

		bool moved = false;
		for (const PropertyDescriptor &property : store.PropertiesOf(instance)) {
			if (!Touches(property, component)) continue;
			const auto held = std::ranges::find(watched.Readings, property.Name, &Reading::Property);
			if (held == watched.Readings.end()) continue;
			uint64_t now = 0;
			const bool same = held->Known && Read(store, instance, property, now) && now == held->Value;
			if (!same) {
				held->Value = now;
				if (held->Known) held->Moved = Round;
				if (held->Listened && reads(property)) Tell(instance, property.Name);
			}
			// One that moved with another component of it explains this one as well.
			moved = moved || held->Moved >= Round;
			if (held->Listened && reads(property)) Await(store, instance, property);
		}
		if (moved) return;
		// Somebody wrote it, and may have written back what it had, so its readers are told. Not one
		// that asks whether the component is there and shows no value of it: `Kinematic` reads
		// `Motion`, which each step of a moving body writes.
		for (const PropertyDescriptor &property : store.PropertiesOf(instance)) {
			if (!reads(property) || property.Kind == ecs::PropertyKind::Structural) continue;
			const auto held = std::ranges::find(watched.Readings, property.Name, &Reading::Property);
			if (held != watched.Readings.end() && held->Listened) Tell(instance, property.Name);
		}
	}

	void ChangeQueue::Tell(Entity instance, core::Name property) {
		// One compared by value is reported by `Poll`, and only when it moved.
		if (!Compared(instance, property)) Record(instance, property);
	}

	void ChangeQueue::Record(Entity instance, core::Name name) {
		// The same dedup `Fan` uses, so an attribute written three times in one
		// tick signals once with the value it ended at.
		if (Queued.Insert(KeyOf(instance, name))) {
			Pending.push_back(Change{instance, name});
		}
	}

	void ChangeQueue::Drain(const std::function<void(Entity, core::Name)> &body) {
		Round++;
		if (Pending.empty()) {
			return;
		}

		// Moved out before anything runs. A handler may write a property, and
		// that write belongs to the *next* barrier - appending to the vector
		// being walked would fire it in this one and, for a handler that writes
		// what it listens to, would never stop.
		std::vector<Change> draining;
		draining.swap(Pending);
		Pending.swap(Spare);
		Queued.Clear();

		for (const Change &change : draining) {
			body(change.Instance, change.Property);
		}

		// Kept for the drain after next, unless a nested drain left one.
		draining.clear();
		if (Spare.capacity() < draining.capacity()) Spare.swap(draining);
	}

	void ChangeQueue::Detach(Store &store) {
		for (const Store::Connection connection : Subscriptions) {
			store.Disconnect(connection);
		}

		Subscriptions.clear();
		Subscribed.clear();
		Subjects.clear();
		if (Membership.IsValid()) ecs::DropMembership(store, Membership);
		Watched.clear();
		Values.clear();
		Attributes.clear();
		Awaited.clear();
		Queued.Clear();
		Pending.clear();
	}
}
