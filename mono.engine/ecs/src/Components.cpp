#include <engine/core/Log.hpp>
#include <engine/ecs/Components.hpp>

#include <atomic>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace engine::ecs {

	namespace {
		// What a name resolves to, and which C++ type claimed it.
		//
		// The owner is the address of that type's slot, which is a distinct
		// static per type - so comparing it is an exact answer to "is this the
		// same type", where comparing size and alignment is only a guess.
		//
		// The case that made this necessary: two types declared in anonymous
		// namespaces in different translation units both spell as
		// `{anonymous}::Label`, so the second silently adopted the first's
		// descriptor. Every lifetime hook then belonged to the wrong type, and
		// the only symptom was a leak count that did not add up.
		struct TypeEntry {
			ComponentId Id;
			const void *Owner = nullptr;
			bool Automatic = false;
		};

		struct StoredDescriptor {
			TypeDescriptor Descriptor;
			// Only typed registrations can prove the generated constructor cannot throw.
			bool NoThrow = false;
		};

		struct TypeRegistry {
			std::mutex Guard;

			// A deque rather than a vector because Describe hands back a
			// reference and registration continues afterwards. A vector would
			// reallocate and turn every descriptor anyone was holding into a
			// dangling pointer, at a moment - startup - when nothing is looking
			// for that kind of bug.
			std::deque<StoredDescriptor> Descriptors;
			std::unordered_map<uint32_t, TypeEntry> ByName;
			// Documentation by interned name id, independent of registration.
			std::unordered_map<uint32_t, ComponentDoc> Docs;
			bool Closed = false;
			// Written under the guard and read without it.
			std::atomic<uint64_t> Revision{1};
		};

		// Never destroyed, deliberately.
		//
		// A `Column` reaches its descriptor to destroy its rows, and a store held
		// in a static outlives this registry under reverse destruction order -
		// the registry is built on the first *registration*, which happens after
		// whatever static owns the store was constructed. The result is a
		// destructor reading a freed `std::deque` and calling whatever the bytes
		// there look like: it showed up as a benchmark binary that printed its
		// whole report and then segfaulted, and it depends on which static was
		// touched first, so it appears and disappears with unrelated changes.
		// The process reclaims the memory.
		TypeRegistry &Types() {
			static TypeRegistry *registry = new TypeRegistry();
			return *registry;
		}

		// Returned for an id nobody registered, so that a caller reading a
		// corrupt snapshot gets an empty descriptor rather than a bad index.
		const TypeDescriptor &MissingDescriptor() {
			static const TypeDescriptor missing;
			return missing;
		}
	}

	ComponentId Components::Adopt(
		core::Name name,
		const TypeDescriptor &descriptor,
		ComponentId &slot,
		bool automatic,
		bool noThrow,
		bool described
	) {
		auto &registry = Types();
		std::lock_guard lock(registry.Guard);

		// The per-type check comes first, because the name table cannot make
		// it: one type registered under two names would take two ids there, and
		// an archetype built from one would silently not match a query built
		// from the other.
		if (slot.IsValid()) {
			const core::Name registered = registry.Descriptors[slot.Index].Descriptor.Name;
			if (automatic || registered == name) {
				return slot;
			}
			const auto previous = registry.ByName.find(registered.Id());
			const auto requested = registry.ByName.find(name.Id());
			if (previous != registry.ByName.end() && previous->second.Owner == &slot &&
				previous->second.Automatic && requested == registry.ByName.end()) {
				// An automatic name is a fallback, so the module that owns the type
				// may still give it its stable serialized name after an early read.
				// Keep the id because archetypes may already carry it. The descriptor
				// itself still has to become the explicit one, or a custom serializer
				// or wire form would be lost behind the automatic raw descriptor.
				registry.Descriptors[slot.Index] = {descriptor, noThrow};
				registry.ByName.erase(previous);
				registry.ByName.emplace(name.Id(), TypeEntry{slot, &slot, false});
				registry.Revision.fetch_add(1, std::memory_order_release);
				return slot;
			}

			ENGINE_ERROR(
				"component '{}' is already registered as '{}'. A type has one name; "
				"register it explicitly before anything uses it.",
				name.Text(),
				registered.Text()
			);
			std::abort();
		}

		const auto found = registry.ByName.find(name.Id());
		if (found != registry.ByName.end()) {
			// Two different types under one name. Aborting rather than
			// tolerating it, because the alternative is that one of them runs
			// with the other's constructor, destructor and serialiser - which
			// presents as a leak, a double free, or a snapshot whose columns
			// line up by name and hold something else.
			//
			// The realistic cause is two anonymous-namespace types in different
			// files sharing a spelling. The fix is a `Register<T>` with a name
			// somebody chose, which is what the header recommends anyway.
			if (found->second.Owner != &slot) {
				ENGINE_ERROR(
					"component '{}' is already registered by a different type. Two "
					"types cannot share a name - register at least one of them "
					"explicitly, under a name of its own.",
					name.Text()
				);
				std::abort();
			}

			slot = found->second.Id;
			return slot;
		}

		if (registry.Closed && !described) {
			// A type first seen after sealing would take an id decided by
			// whichever world happened to run first. Every archetype built from
			// it, and therefore every iteration order downstream, would depend
			// on thread scheduling.
			ENGINE_ERROR(
				"component '{}' was registered after the table was sealed. Every "
				"component type must be registered during startup, because "
				"registration order fixes iteration order.",
				name.Text()
			);
			std::abort();
		}

		const ComponentId id{static_cast<uint32_t>(registry.Descriptors.size())};
		registry.Descriptors.push_back({descriptor, noThrow});
		registry.ByName.emplace(name.Id(), TypeEntry{id, &slot, automatic});
		registry.Revision.fetch_add(1, std::memory_order_release);
		slot = id;

		return id;
	}

	const TypeDescriptor &Components::Describe(ComponentId id) {
		auto &registry = Types();
		std::lock_guard lock(registry.Guard);

		if (!id.IsValid() || id.Index >= registry.Descriptors.size()) {
			return MissingDescriptor();
		}
		return registry.Descriptors[id.Index].Descriptor;
	}

	TypeDescriptor Components::CopyForRead(ComponentId id, bool &noThrow) {
		auto &registry = Types();
		std::lock_guard lock(registry.Guard);
		if (!id.IsValid() || id.Index >= registry.Descriptors.size()) {
			noThrow = false;
			return MissingDescriptor();
		}
		const auto &entry = registry.Descriptors[id.Index];
		noThrow = entry.NoThrow;
		return entry.Descriptor;
	}

	ComponentId Components::Find(core::Name name) {
		auto &registry = Types();
		std::lock_guard lock(registry.Guard);

		const auto found = registry.ByName.find(name.Id());
		return found == registry.ByName.end() ? ComponentId{} : found->second.Id;
	}

	void Components::Document(std::span<const ComponentDoc> docs) {
		// Interned before the table's lock, so the name registry's lock is
		// never taken while this one is held.
		std::vector<uint32_t> keys;
		keys.reserve(docs.size());
		for (const ComponentDoc &doc : docs) {
			keys.push_back(core::Name(doc.Name).Id());
		}

		auto &registry = Types();
		std::lock_guard lock(registry.Guard);
		for (size_t index = 0; index < docs.size(); index++) {
			registry.Docs[keys[index]] = docs[index];
		}
	}

	namespace {
		// The documentation behind an id, or null. The caller holds the lock.
		const ComponentDoc *DocOf(const TypeRegistry &registry, ComponentId id) {
			if (!id.IsValid() || id.Index >= registry.Descriptors.size()) {
				return nullptr;
			}
			const auto found = registry.Docs.find(registry.Descriptors[id.Index].Descriptor.Name.Id());
			return found == registry.Docs.end() ? nullptr : &found->second;
		}
	}

	std::string_view Components::Description(ComponentId id) {
		auto &registry = Types();
		std::lock_guard lock(registry.Guard);
		const ComponentDoc *doc = DocOf(registry, id);
		return doc == nullptr ? std::string_view{} : doc->Description;
	}

	bool Components::Hidden(ComponentId id) {
		auto &registry = Types();
		std::lock_guard lock(registry.Guard);
		const ComponentDoc *doc = DocOf(registry, id);
		return doc != nullptr && doc->Hidden;
	}

	size_t Components::Count() {
		auto &registry = Types();
		std::lock_guard lock(registry.Guard);
		return registry.Descriptors.size();
	}

	uint64_t Components::Revision() {
		return Types().Revision.load(std::memory_order_acquire);
	}

	void Components::Seal() {
		auto &registry = Types();
		std::lock_guard lock(registry.Guard);
		registry.Closed = true;
	}

	void Components::Unseal() {
		auto &registry = Types();
		std::lock_guard lock(registry.Guard);
		registry.Closed = false;
	}

	bool Components::Sealed() {
		auto &registry = Types();
		std::lock_guard lock(registry.Guard);
		return registry.Closed;
	}
}
