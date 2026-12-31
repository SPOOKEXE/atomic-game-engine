#pragma once

// One component write, every property name that observes it.
//
// **This is the half of `.Changed` the projection model creates, and it is the
// half nothing had written down.** `ecs::ChangeChannel` answers "did this
// entity's `Transform` change" - per *component*, which is what storage knows.
// A script asks a different question: "did this part's `Position` change". The
// two are not the same, because a property is a projection and one component
// write lands under several names:
//
//     Transform  ->  CFrame, Position, Orientation
//     Bounds     ->  Size
//     Visual     ->  Color, Visible, Mesh, Transparency
//
// So a queue keeps what each of those names last read, and tells the ones that
// read something else: a part that is painted says `Color`, and not that its
// `Transparency` moved too.
//
// A script told that `Transform` moved would have to learn the component layout
// to make sense of it, which is exactly the coupling `PropertyDescriptor` exists
// to prevent. `PropertyDescriptor::Reads` is the map the fan-out needs, and it
// was declared at v0.5 rather than left for a conversion to know privately for
// this reason. Nothing in this file names a property or a component.
//
// ## When it fires, and why not sooner
//
// Roblox fires `.Changed` at the moment of assignment. That is not available
// here and the reason is worth stating: a script write would re-enter the VM
// from inside `Store::SetProperty`, so a handler could destroy the instance
// whose property was half-written.
//
// So the chain is the one `ecs::Store` already built for exactly this:
//
//   1. a script writes a property during the `Simulation` phase,
//   2. `World::Tick` calls `FlushSignals` after the phases - the barrier -
//      and the listeners here fan the component out to property names and
//      **queue** them,
//   3. the next `Heartbeat` drains the queue and calls the script.
//
// **One tick of latency, and it buys determinism.** `docs/retired/SCRIPT_CONCURRENCY.md`
// §1 permits a resume from a tick boundary and nothing else that is not a
// barrier delivery; step 3 is that boundary. Firing at step 2 instead would put
// the handler's own writes on the far side of the next `ClearChanges` - which
// runs at the *start* of a tick - so a `.Changed` handler that moved something
// would signal nothing, once, silently.
//
// **The cost is bounded by what somebody connected to.** The roadmap's
// objection to `OnChanged<T>` was that filtering a whole-world signal per
// connection walks every change for every listener. It is subscribed once per
// component instead, and the entity filter is a hash lookup.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>

#include <array>
#include <cstddef>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine::script {

	// What changed since the last barrier, as property names.
	//
	// One per VM. Holds no VM types: what it produces is an entity and a name,
	// and each binding turns those into a call.
	//
	// @since v0.6
	class ChangeQueue {
	  public:
		ChangeQueue() = default;
		~ChangeQueue() = default;

		ChangeQueue(const ChangeQueue &) = delete;
		ChangeQueue &operator=(const ChangeQueue &) = delete;
		ChangeQueue(ChangeQueue &&) = delete;
		ChangeQueue &operator=(ChangeQueue &&) = delete;

		// Starts reporting changes for one instance.
		//
		// Subscribes to every component a property listened to reads, once per
		// component for the whole world rather than once per instance -
		// `Store::OnChangedComponent` fires for every entity, and the filter is
		// what makes it per instance.
		//
		// Observing a component moves rows into an archetype with somewhere to
		// put the dirty bits, so this is a structural change. It happens at
		// connect time deliberately: a script setting up its listeners is a
		// better moment for that than the middle of a tick.
		//
		// A read-only property is compared by value at each poll as well. The
		// engine works those out, and some of them - a laid out size, a camera's
		// viewport - after the barrier and before the next tick clears what it
		// marked, so no component write would ever be heard.
		//
		// @param store    The world.
		// @param instance The instance to watch.
		// @param property The one property listened to, or the null name for all.
		void Watch(ecs::Store &store, ecs::Entity instance, core::Name property = {});

		// Stops reporting changes for one instance.
		//
		// The component subscriptions stay. Dropping the last watcher of a
		// component would not un-observe it - `Store` has no such call, because
		// un-observing means another archetype move - so tearing the listener
		// down would buy a hash lookup per change and cost a second structural
		// pass if anything ever watched again.
		//
		// @param instance The instance to stop watching.
		void Unwatch(ecs::Entity instance);

		// Queues one notification directly, without a component write behind it.
		//
		// **For attributes, which are the one authored value that is not a
		// component.** Everything else here arrives through
		// `Store::OnChangedComponent` and is fanned out to the property names
		// reading that component; an attribute has no component and no property
		// descriptor, so there is nothing to fan from and the writer says what
		// changed itself.
		//
		// **It goes through the same queue rather than firing on the spot**, and
		// that is the whole reason this is a method here instead of a call to
		// `FireSignal` at the write. The queue dedups - a value written three
		// times in one tick signals once, with what it ended at - and it defers to
		// the barrier, so a listener cannot mutate the world in the middle of a
		// loop over it. An attribute that fired immediately would have neither
		// property and would be the one signal in the engine that behaves
		// differently from every other.
		//
		// Watching is not required: an attribute has no component to subscribe to,
		// so the filter `Watch` exists for does not apply and a recorded change is
		// always delivered.
		//
		// @param instance The instance the value is on.
		// @param name     What changed.
		void Record(ecs::Entity instance, core::Name name);

		// Starts reporting changes to one attribute that arrive without a script
		// write: a replicated value lands in the attribute table directly, so
		// nothing on this VM calls `Record` for it. `GetAttributeChangedSignal`
		// registers here; `Poll` notices the revision move.
		//
		// @param store    The world.
		// @param instance The instance listeners connected on; notifications name it.
		// @param source   The instance whose attribute value is read, which differs
		//                 from `instance` for a projected copy.
		// @param name     The attribute.
		void
		WatchAttribute(const ecs::Store &store, ecs::Entity instance, ecs::Entity source, core::Name name);

		// Queues every watched attribute whose revision moved, and every watched
		// read-only property whose value did, since the last poll. Each pump
		// calls it before draining; a value this VM wrote itself was already
		// recorded and the queue's dedup keeps it to one call.
		//
		// On a client it also queues each watched reference that read as nil while
		// what it names was arriving, once that is there. No component is written
		// then, and a script waiting for the value would never wake.
		//
		// A property may show that a component is there, as `Anchored` does, and
		// taking a component away writes nothing. So each watched instance that
		// gained or lost one since the last poll is compared too.
		//
		// @param store The world.
		void Poll(ecs::Store &store);

		// Hands over everything the last barrier recorded and empties the queue.
		//
		// @param body Called as `body(instance, propertyName)`, in queue order.
		void Drain(const std::function<void(ecs::Entity, core::Name)> &body);

		// Reports whether anything is queued.
		//
		// @return `true` when `Drain` would call `body` at least once.
		bool Empty() const {
			return Pending.empty();
		}

		// Drops every subscription. Called before the store outlives the VM.
		//
		// @param store The world the subscriptions are on.
		void Detach(ecs::Store &store);

	  private:
		// A queued notification.
		struct Change {
			ecs::Entity Instance;
			core::Name Property;
		};

		// One entity and one property name, packed to key the dedup set.
		//
		// A property written three times in one tick signals once, which is the
		// rule `Store::FlushSignals` already states for components - a script
		// seeing three calls with two values nobody will ever observe is worse
		// than one call with the value it ended at.
		static uint64_t KeyOf(ecs::Entity instance, core::Name property);

		// What one property last read, for the instances watched.
		struct Reading {
			core::Name Property;
			// Of the value's bytes. Two values that share one are not told apart, once in 2^64.
			uint64_t Value = 0;
			// The round it last moved in. The one after for a move `Poll` told, which
			// the barrier has yet to report the write of, if there was one.
			uint64_t Moved = 0;
			bool Listened = false;
			// Whether `Value` answers: an opaque value has no bytes to compare.
			bool Known = false;
		};
		struct WatchedInstance {
			// `.Changed` rather than one property's signal.
			bool All = false;
			// Each property that shares a component with one listened to.
			std::vector<Reading> Readings;
		};

		// Fans one component write out to the property names listened to that read
		// it, and of those to the ones whose value moved. One whose value cannot
		// be compared is told each time. When no value moved, all of them are: a
		// script may have set one and set it back, or the engine a field that no
		// property shows. Not a structural one, which shows that a component is there.
		void Fan(const ecs::Store &store, ecs::Entity instance, ecs::ComponentId component);

		// Compares the watched instances that gained or lost a component read here.
		void CompareMembers(ecs::Store &store);

		// Tells what of one instance reads other than it last did.
		void Compare(const ecs::Store &store, ecs::Entity instance, WatchedInstance &watched);

		// Queues one that `Poll` does not compare by itself.
		void Tell(ecs::Entity instance, core::Name property);

		// The keys queued since the last drain. Open addressed over a power of
		// two and emptied by advancing a stamp, so a tick of records allocates
		// nothing once the table has grown to the tick's size.
		class KeySet {
		  public:
			// Adds `key`. Returns false when it was already present.
			bool Insert(uint64_t key);

			// Empties the set without touching its slots.
			void Clear();

		  private:
			struct Slot {
				uint64_t Key = 0;
				uint32_t Stamp = 0;
			};

			void Grow();

			std::vector<Slot> Slots;
			uint32_t Stamp = 1;
			size_t Count = 0;
		};

		static bool Read(
			const ecs::Store &store,
			ecs::Entity instance,
			const ecs::PropertyDescriptor &property,
			uint64_t &value
		);

		// Whether a write of `property` or a read of it reaches the component.
		static bool Touches(const ecs::PropertyDescriptor &property, ecs::ComponentId component);

		std::unordered_map<uint64_t, WatchedInstance> Watched;
		// Counts the drains, so that what one barrier told is known by its number.
		uint64_t Round = 1;
		KeySet Queued;
		std::vector<Change> Pending;
		// The last drain's storage, handed back to `Pending` by the next one.
		std::vector<Change> Spare;

		// One per component, not one per watched instance.
		std::vector<ecs::Store::Connection> Subscriptions;
		std::unordered_set<uint32_t> Subscribed;
		// The same components as a list, and the name their gains and losses are
		// kept under: two runtimes of one world each read all of them.
		std::vector<ecs::ComponentId> Subjects;
		core::Name Membership;
		std::vector<ecs::Entity> Moved;

		// Attributes a script listens to, with the revision last seen. By
		// instance, because a destroy forgets one instance among thousands.
		struct WatchedAttribute {
			ecs::Entity Instance;
			ecs::Entity Source;
			core::Name Name;
			uint64_t Revision = 0;
		};
		std::unordered_map<uint64_t, std::vector<WatchedAttribute>> Attributes;
		// `AttributeTable::NextRevision` at the last poll. The same number now
		// means that no attribute in the world was written since.
		uint64_t AttributesPolled = 0;

		// Read-only properties a script listens to, with the value last seen.
		// By instance.
		struct WatchedValue {
			// Wide enough for a `CFrame`; a wider type is left to its components.
			static constexpr size_t BYTES = 64;

			ecs::Entity Instance;
			core::Name Property;
			bool (*Get)(const ecs::Store &, ecs::Entity, void *) = nullptr;
			// Whether it names an instance, which reads as nil while that arrives.
			bool Reference = false;
			std::array<std::byte, BYTES> Last{};

			// The value now, all zero when the instance cannot answer.
			std::array<std::byte, BYTES> Read(const ecs::Store &store) const;
		};
		std::unordered_map<uint64_t, std::vector<WatchedValue>> Values;

		// Watched references to an instance that is still arriving. See `Poll`.
		struct AwaitedReference {
			ecs::Entity Instance;
			core::Name Property;
			bool (*Get)(const ecs::Store &, ecs::Entity, void *) = nullptr;
		};
		std::vector<AwaitedReference> Awaited;

		// Adds `property` of `instance` to those when it is one.
		void Await(const ecs::Store &store, ecs::Entity instance, const ecs::PropertyDescriptor &property);

		// Whether `property` of `instance` is one `Poll` compares.
		bool Compared(ecs::Entity instance, core::Name property) const;
	};
}
