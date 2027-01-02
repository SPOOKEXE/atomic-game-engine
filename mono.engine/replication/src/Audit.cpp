#include <engine/assets/HashTree.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Audit.hpp>

#include <utility>
#include <vector>

namespace engine::replication {

	namespace {
		// The value a replica holds for one component, in its wire form.
		//
		// **The authority's own value goes round the wire trip first, and that
		// is the line this whole layer stands on.** A quantised value is not
		// the value the far side holds; the value the far side holds is what a
		// decode of the encoding produced. Writing that back out gives both
		// ends `encode(decode(encode(v)))` from one input, which is one
		// expression over one buffer rather than an assumption that the
		// quantiser is idempotent - and `replication/AGENTS.md` is explicit
		// that a hash with a tolerance is not a hash.
		void WriteHeldValue(
			core::ByteWriter &into,
			const ecs::TypeDescriptor &descriptor,
			const void *value,
			AuditSide side,
			bool exact,
			core::ByteWriter &crossing,
			std::vector<std::byte> &decoded
		) {
			if (!descriptor.Wire.Present()) {
				descriptor.Write(into, value, 1);
				return;
			}

			if (side == AuditSide::Replica) {
				descriptor.Wire.Write(into, value, 1);
				return;
			}

			crossing.Clear();
			(exact ? descriptor.Wire.WriteExact : descriptor.Wire.Write)(crossing, value, 1);

			core::ByteReader reader(crossing.Bytes());
			decoded.assign(descriptor.Size, std::byte{0});
			descriptor.DefaultConstruct(decoded.data(), 1);
			descriptor.Wire.Read(reader, decoded.data(), 1);
			descriptor.Wire.Write(into, decoded.data(), 1);
			descriptor.Destruct(decoded.data(), 1);
		}
	}

	uint64_t AuditLeaves::SeatOf(const Key &key) {
		const uint64_t place = (uint64_t{key.Component} << 32) | key.Ordinal;
		const uint64_t mixed = (key.Entity ^ (place * 0x9e3779b97f4a7c15ull)) * 0xbf58476d1ce4e5b9ull;
		return mixed ^ (mixed >> 31);
	}

	const assets::ContentHash *AuditLeaves::Find(const Key &key) const {
		const auto found = Leaves.find(SeatOf(key));
		return found != Leaves.end() && found->second.first == key ? &found->second.second : nullptr;
	}

	void AuditLeaves::Keep(const Key &key, const assets::ContentHash &leaf) {
		if (Leaves.size() >= MAXIMUM_LEAVES) Leaves.clear();
		Leaves.insert_or_assign(SeatOf(key), std::pair{key, leaf});
	}

	assets::ContentHash AuditDigest(
		const ecs::Store &store,
		std::span<const ecs::ComponentId> components,
		std::span<const ecs::Entity> entities,
		AuditSide side,
		const std::function<bool(ecs::ComponentId, ecs::Entity)> &exact,
		AuditLeaves *known
	) {
		ENGINE_PROFILE_CAT("replication.audit", core::ProfileCategory::Network);

		// **Once per component, not once per (entity, component).**
		// `Components::Describe` takes the component registry's process-wide
		// mutex, and this is a nested loop over a group of entities - so a
		// sweep of two groups of sixteen took that lock thirty-two times per
		// component to read a descriptor whose address never moves. The
		// authority calls this from inside its per-client loop.
		std::vector<const ecs::TypeDescriptor *> descriptors;
		descriptors.reserve(components.size());
		for (const ecs::ComponentId component : components) {
			descriptors.push_back(component.IsValid() ? &ecs::Components::Describe(component) : nullptr);
		}

		std::vector<assets::ContentHash> leaves;
		leaves.reserve(entities.size());

		core::ByteWriter leaf;
		core::ByteWriter body;
		core::ByteWriter crossing;
		std::vector<std::byte> decoded;

		for (const ecs::Entity entity : entities) {
			if (!store.Alive(entity)) {
				continue;
			}

			for (size_t ordinal = 0; ordinal < components.size(); ordinal++) {
				const ecs::ComponentId component = components[ordinal];
				if (!component.IsValid()) {
					continue;
				}

				const void *value = store.GetComponent(entity, component);
				if (value == nullptr) {
					continue;
				}

				const ecs::TypeDescriptor &descriptor = *descriptors[ordinal];
				if (descriptor.Size > 0 && !descriptor.Serialisable) {
					continue;
				}

				// A wire form can depend on more than the value, so its leaves are
				// never kept.
				const bool keeps =
					known != nullptr && descriptor.ContentRevision != nullptr && !descriptor.Wire.Present();
				AuditLeaves::Key key;
				if (keeps) {
					key = {
						.Entity = entity.Id,
						.Store = store.Identity(),
						.Revision = descriptor.ContentRevision(value),
						.Component = component.Index,
						.Ordinal = static_cast<uint32_t>(ordinal),
					};
					if (const assets::ContentHash *held = known->Find(key)) {
						leaves.push_back(*held);
						continue;
					}
				}

				// **The ordinal rather than the name, because the far side was
				// handed the same list in the same order.** A name in the leaf
				// would be the same fact spelled twice, and two spellings of
				// one fact is how the two ends come to disagree about a
				// component neither of them changed.
				leaf.Clear();
				leaf.WriteUInt64(entity.Id);
				leaf.WriteUInt32(static_cast<uint32_t>(ordinal));

				body.Clear();
				if (descriptor.Size > 0) {
					const bool whole = side == AuditSide::Authority && descriptor.Wire.Present() && exact &&
									   exact(component, entity);
					WriteHeldValue(body, descriptor, value, side, whole, crossing, decoded);
				}
				leaf.WriteUInt32(static_cast<uint32_t>(body.Bytes().size()));
				leaf.WriteRaw(body.Bytes().data(), body.Bytes().size());

				leaves.push_back(assets::Hasher::Of(leaf.Bytes()));
				if (keeps) known->Keep(key, leaves.back());
			}
		}

		return assets::HashTree::RootOf(leaves);
	}
}
