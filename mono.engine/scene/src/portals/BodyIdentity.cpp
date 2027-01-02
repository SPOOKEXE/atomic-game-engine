#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

namespace engine::scene {
	namespace {
		uint64_t NamespaceOf(const ecs::Store &store) {
			// FNV-1a is only a deterministic namespace derivation for an authority
			// that was not explicitly configured. Sequence supplies uniqueness.
			uint64_t value = 1469598103934665603ull;
			for (const unsigned char character : store.Name()) {
				value ^= character;
				value *= 1099511628211ull;
			}
			return value == 0 ? 1 : value;
		}

		BodyIdentityAuthority *Authority(ecs::Store &store) {
			if (auto *authority = store.ResourceMutable<BodyIdentityAuthority>()) return authority;
			store.SetResource(BodyIdentityAuthority{});
			return store.ResourceMutable<BodyIdentityAuthority>();
		}
	}

	bool ConfigureBodyIdentityAuthority(ecs::Store &store, uint64_t nameSpace, uint64_t nextSequence) {
		if (nameSpace == 0 || nextSequence == 0) return false;
		auto *authority = Authority(store);
		if (authority == nullptr) return false;
		if (authority->Namespace == nameSpace) {
			authority->NextSequence = std::max(authority->NextSequence, nextSequence);
			return true;
		}
		if (authority->Namespace == NamespaceOf(store)) {
			// Nobody has been told of keys in the derived namespace, so the bodies a
			// scene made while it was built move to the one the host names.
			std::vector<std::pair<ecs::Entity, BodyIdentity>> named;
			store.Each<const BodyIdentity>([&](ecs::Entity body, const BodyIdentity &identity) {
				if (identity.Key.High == authority->Namespace) named.emplace_back(body, identity);
			});
			for (auto &[body, identity] : named) {
				identity.Key.High = nameSpace;
				store.Set(body, identity);
			}
			nextSequence = std::max(nextSequence, authority->NextSequence);
		} else if (authority->Namespace != 0 && authority->NextSequence != 1) {
			return false;
		} else {
			// A shard says where its sequence starts before anybody names a space.
			nextSequence = std::max(nextSequence, authority->NextSequence);
		}
		authority->Namespace = nameSpace;
		authority->NextSequence = nextSequence;
		return true;
	}

	BodyIdentity MintBodyIdentity(ecs::Store &store) {
		auto *authority = Authority(store);
		if (authority == nullptr) return {};
		if (authority->Namespace == 0) authority->Namespace = NamespaceOf(store);
		if (authority->NextSequence == 0 || authority->NextSequence == std::numeric_limits<uint64_t>::max())
			return {};
		return BodyIdentity{BodyKey{authority->Namespace, authority->NextSequence++}, 1};
	}

	bool AssignBodyIdentity(ecs::Store &store, ecs::Entity body, const BodyIdentity &identity) {
		if (!store.Alive(body) || !identity.Key.IsValid() || identity.Generation == 0) return false;
		bool collision = false;
		store.Each<const BodyIdentity>([&](ecs::Entity other, const BodyIdentity &live) {
			collision = collision || (other != body && live.Key == identity.Key);
		});
		if (collision) return false;
		store.Set(body, identity);
		return true;
	}

	bool EnsureBodyIdentity(ecs::Store &store, ecs::Entity body, BodyIdentity &out) {
		if (!store.Alive(body) || store.AdoptOnly()) return false;
		if (const BodyIdentity *identity = store.Get<BodyIdentity>(body)) {
			bool collision = !identity->Key.IsValid() || identity->Generation == 0;
			store.Each<const BodyIdentity>([&](ecs::Entity other, const BodyIdentity &live) {
				collision = collision || (other != body && live.Key == identity->Key);
			});
			if (!collision) {
				out = *identity;
				return true;
			}
		}
		out = MintBodyIdentity(store);
		return AssignBodyIdentity(store, body, out);
	}

	void WriteBodyIdentities(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *identities = static_cast<const BodyIdentity *>(source);
		for (size_t index = 0; index < count; ++index) {
			writer.WriteUInt64(identities[index].Key.High);
			writer.WriteUInt64(identities[index].Key.Low);
			writer.WriteUInt64(identities[index].Generation);
		}
	}

	void ReadBodyIdentities(core::ByteReader &reader, void *destination, size_t count) {
		auto *identities = static_cast<BodyIdentity *>(destination);
		for (size_t index = 0; index < count; ++index) {
			identities[index].Key.High = reader.ReadUInt64();
			identities[index].Key.Low = reader.ReadUInt64();
			identities[index].Generation = reader.ReadUInt64();
		}
	}
}
