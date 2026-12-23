#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/script/Changes.hpp>
#include <engine/script/DataModel.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <cstring>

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
		Watched.insert(instance.Id);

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

		for (const PropertyDescriptor &property : store.PropertiesOf(instance)) {
			if (property.Reads == nullptr) {
				continue;
			}
			Await(store, instance, property);

			for (const ComponentId component : property.Reads->Ids()) {
				// Once per component for the whole world. The sets overlap
				// heavily - `CFrame`, `Position` and `Orientation` all read
				// `Transform` - so a part's eleven properties buy far fewer
				// than eleven subscriptions.
				if (!Subscribed.insert(component.Index).second) {
					continue;
				}

				Subscriptions.push_back(store.OnChangedComponent(
					component, [this, component](Store &world, Entity changed, const void *) {
						// Fires for every entity whose component moved,
						// watched or not. The filter is what makes a
						// per-type signal a per-instance one, and it is a
						// hash lookup rather than a walk of the listeners.
						if (Watched.find(changed.Id) != Watched.end()) {
							Fan(world, changed, component);
						}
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

	void ChangeQueue::Poll(const Store &store) {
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

	void ChangeQueue::Fan(const Store &store, Entity instance, ComponentId component) {
		for (const PropertyDescriptor &property : store.PropertiesOf(instance)) {
			if (property.Reads == nullptr || !property.Reads->Contains(component)) {
				continue;
			}

			// **Any component in the set, not all of them**, and that is the
			// correct direction to be imprecise in. `Position` and `Orientation`
			// both read the whole `Transform`, so a pure rotation reports
			// `Position` as well. A spurious call a script can ignore beats a
			// missed one it can never recover from.
			// One compared by value is reported by `Poll`, and only when it moved.
			if (!Compared(instance, property.Name) && Queued.Insert(KeyOf(instance, property.Name))) {
				Pending.push_back(Change{instance, property.Name});
			}
			Await(store, instance, property);
		}
	}

	void ChangeQueue::Record(Entity instance, core::Name name) {
		// The same dedup `Fan` uses, so an attribute written three times in one
		// tick signals once with the value it ended at.
		if (Queued.Insert(KeyOf(instance, name))) {
			Pending.push_back(Change{instance, name});
		}
	}

	void ChangeQueue::Drain(const std::function<void(Entity, core::Name)> &body) {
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
		Watched.clear();
		Values.clear();
		Attributes.clear();
		Awaited.clear();
		Queued.Clear();
		Pending.clear();
	}
}
