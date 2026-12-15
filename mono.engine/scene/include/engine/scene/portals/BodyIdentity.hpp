#pragma once

// Persistent body identity: the key a body keeps while it is transferred
// between worlds through a wormhole.
//
// @tier L7 · shared

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Persistent two-part key for a body crossing world boundaries.
	struct BodyKey {
		// High half of the persistent key.
		uint64_t High = 0;
		// Low half of the persistent key.
		uint64_t Low = 0;

		// Reports whether either key half is nonzero.
		constexpr bool IsValid() const {
			return High != 0 || Low != 0;
		}
		// Compares both persistent key halves.
		constexpr bool operator==(const BodyKey &) const = default;
	};

	// Persistent body key plus its incarnation generation.
	struct BodyIdentity {
		// Stable key allocated by the authority.
		BodyKey Key;
		// Incarnation that rejects recycled identities.
		uint64_t Generation = 1;
	};

	// Optional caller-chosen id stamped on observation records about this body,
	// such as `script::PortalObservationLog` rows. It travels with the body
	// through a wormhole, so one id follows a player across worlds and processes.
	struct ObservationTrace {
		// Zero means untraced.
		uint64_t Id = 0;
	};

	// One authority owns one monotonically assigned key space. This is a world
	// resource so a save, replay, or transferred host continues the sequence
	// instead of minting a process-local replacement identity.
	struct BodyIdentityAuthority {
		// Stable authority namespace for minted body keys.
		uint64_t Namespace = 0;
		// Next sequence in this authority's key space.
		uint64_t NextSequence = 1;
	};

	// Sets the stable authority namespace. Bodies that were given keys in the
	// namespace derived from the world's name, which is what a scene script's
	// characters get before the world listens, move to this one. A zero namespace
	// is refused, and so is a second one once a first has allocated keys.
	bool ConfigureBodyIdentityAuthority(ecs::Store &store, uint64_t nameSpace, uint64_t nextSequence = 1);
	// Mints the next persistent identity from the world's authority.
	BodyIdentity MintBodyIdentity(ecs::Store &store);
	// Assigns a persistent identity to one local body.
	bool AssignBodyIdentity(ecs::Store &store, ecs::Entity body, const BodyIdentity &identity);
	// Returns the body's identity, minting one when absent.
	bool EnsureBodyIdentity(ecs::Store &store, ecs::Entity body, BodyIdentity &out);
	// Encodes a contiguous array of persistent body identities.
	void WriteBodyIdentities(core::ByteWriter &writer, const void *source, size_t count);
	// Decodes a contiguous array of persistent body identities.
	void ReadBodyIdentities(core::ByteReader &reader, void *destination, size_t count);
}
