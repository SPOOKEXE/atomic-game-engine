#include "ShardPiles.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPiles.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/TickExchange.hpp>

#include <algorithm>
#include <map>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::game {
	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;

		constexpr std::string_view CHANNEL = "game.piles";
		constexpr uint8_t PILES_VERSION = 1;
		// Touches told to one shard in a tick. The rest have their turn in the next.
		constexpr uint32_t TOUCHES = 256;
		// Ticks a guest stays after it last touched something here, and before a part of a
		// pile that just came may go on to another shard.
		constexpr uint64_t LET_GO = 60;
		constexpr uint64_t SETTLE_IN = 15;

		struct Touch {
			// The streamed root here, and the body of the other shard it touches.
			Entity Mine;
			Entity Theirs;
			uint32_t Size = 0;
		};

		// Where a pile would go: to the largest part it touches.
		struct Offer {
			uint32_t Size = 0;
			uint32_t To = 0;
		};

		// Resource: what touches what in this tick. Never saved.
		struct ShardPiles {
			// Every streamed root of this shard's own that touches another moving one, and
			// the first of its pile.
			std::unordered_map<uint64_t, uint32_t> Index;
			std::vector<Entity> Roots;
			std::vector<uint32_t> Pile;
			std::vector<uint32_t> Size;
			// By pile: whether something in it moves.
			std::vector<uint8_t> Awake;
			// By the shard that has the other body.
			std::map<uint32_t, std::vector<Touch>> Touches;
			// By pile.
			std::map<uint32_t, Offer> Offers;
		};

		uint32_t Find(std::vector<uint32_t> &pile, uint32_t at) {
			while (pile[at] != at)
				at = pile[at] = pile[pile[at]];
			return at;
		}

		// Finds the piles among the touching pairs of the last step.
		ShardPiles PilesOf(const ecs::Store &store) {
			ShardPiles out;
			const auto *world = store.Resource<physics::PhysicsWorld>();
			if (world == nullptr) return out;
			const auto indexOf = [&](Entity body) -> std::optional<uint32_t> {
				if (!store.Alive(body) || !store.Has<scene::Simulated>(body)) return std::nullopt;
				const Entity root = scene::StreamedRootOf(store, body);
				if (root == NULL_ENTITY) return std::nullopt;
				const auto [known, isNew] =
					out.Index.try_emplace(root.Id, static_cast<uint32_t>(out.Roots.size()));
				if (isNew) {
					out.Roots.push_back(root);
					out.Pile.push_back(known->second);
					out.Awake.push_back(0);
				}
				if (store.Has<scene::Motion>(body)) out.Awake[known->second] = 1;
				return known->second;
			};
			std::map<uint32_t, std::vector<std::pair<uint32_t, Entity>>> touches;
			const auto touch = [&](Entity a, Entity b) {
				const auto *ghostA = store.Get<scene::ShardGhost>(a);
				const auto *ghostB = store.Get<scene::ShardGhost>(b);
				if (ghostA != nullptr && ghostB != nullptr) return;
				if (ghostA != nullptr) {
					std::swap(a, b);
					std::swap(ghostA, ghostB);
				}
				if (ghostB == nullptr) {
					const auto left = indexOf(a);
					const auto right = left ? indexOf(b) : std::nullopt;
					if (!left || !right) return;
					// The first one leads, so the order of the pairs does not matter.
					const uint32_t one = Find(out.Pile, *left), two = Find(out.Pile, *right);
					out.Pile[std::max(one, two)] = std::min(one, two);
					return;
				}
				// What never moves pushes nobody.
				if (ghostB->Moves == 0) return;
				if (const auto mine = indexOf(a)) touches[ghostB->Owner].emplace_back(*mine, b);
			};
			for (const physics::ContactManifold &manifold : world->Manifolds())
				if (!manifold.Trigger && manifold.PointCount > 0) touch(manifold.A, manifold.B);
			if (world->RestingPairs() != 0)
				for (const physics::CandidatePair &pair : world->PairsAtRest())
					touch(pair.A, pair.B);
			out.Size.assign(out.Pile.size(), 0);
			for (uint32_t at = 0; at < out.Pile.size(); at++)
				out.Size[Find(out.Pile, at)]++;
			for (uint32_t at = 0; at < out.Pile.size(); at++)
				out.Awake[Find(out.Pile, at)] |= out.Awake[at];
			for (const auto &[owner, pairs] : touches) {
				std::vector<Touch> &told = out.Touches[owner];
				for (const auto &[mine, theirs] : pairs) {
					const uint32_t pile = Find(out.Pile, mine);
					// Two that both sleep hold each other as they are. The one that moves asks.
					if (out.Awake[pile] == 0) continue;
					told.push_back({out.Roots[pile], theirs, out.Size[pile]});
				}
				std::sort(told.begin(), told.end(), [](const Touch &left, const Touch &right) {
					return std::pair(left.Mine.Id, left.Theirs.Id) <
						   std::pair(right.Mine.Id, right.Theirs.Id);
				});
				told.erase(
					std::unique(
						told.begin(),
						told.end(),
						[](const Touch &left, const Touch &right) {
							return left.Mine == right.Mine && left.Theirs == right.Theirs;
						}
					),
					told.end()
				);
				if (told.size() > TOUCHES) told.resize(TOUCHES);
			}
			return out;
		}

		// Sleeping bodies are in no set that leaves a shard, so what has to go wakes first.
		void WakeTree(ecs::Store &store, Entity root) {
			auto *world = store.ResourceMutable<physics::PhysicsWorld>();
			std::vector<Entity> asleep;
			const auto look = [&](Entity row) {
				if (store.Has<scene::Simulated>(row) && !store.Has<scene::Motion>(row)) asleep.push_back(row);
			};
			look(root);
			store.EachDescendant(root, look);
			for (const Entity row : asleep) {
				if (world != nullptr) (void)world->Wake(row);
				store.Set(row, scene::Motion{});
			}
		}

		// Sends guests home that have let go of everything of this shard's.
		void ReleaseGuests(ecs::Store &store, ShardPiles &piles) {
			std::vector<std::pair<Entity, scene::ShardGuest>> guests;
			store.Each<const scene::ShardGuest>([&](Entity root, const scene::ShardGuest &guest) {
				if (!store.Has<scene::ShardGhost>(root)) guests.emplace_back(root, guest);
			});
			if (guests.empty()) return;
			// The piles that have something in them which is no guest.
			std::vector<uint8_t> held(piles.Pile.size(), 0);
			for (uint32_t at = 0; at < piles.Pile.size(); at++)
				if (!store.Has<scene::ShardGuest>(piles.Roots[at])) held[Find(piles.Pile, at)] = 1;
			const uint64_t tick = std::max<uint64_t>(store.Time().Tick, 1);
			for (auto [root, guest] : guests) {
				if (guest.Since == 0) guest.Since = guest.Touched = tick;
				const auto known = piles.Index.find(root.Id);
				if (known != piles.Index.end() && held[Find(piles.Pile, known->second)] != 0)
					guest.Touched = tick;
				if (tick > std::max(guest.Touched + LET_GO, guest.Since + guest.Holds)) {
					WakeTree(store, root);
					store.Remove<scene::ShardGuest>(root);
				} else if (!(*store.Get<scene::ShardGuest>(root) == guest)) {
					store.Set(root, guest);
				}
			}
		}

		// Whether the part of a pile with `mine` subtrees goes to the shard that has `theirs`.
		bool Goes(const scene::WorldShard &shard, uint32_t mine, uint32_t other, uint32_t theirs) {
			if (mine != theirs) return mine < theirs;
			return shard.Table.NameOf(other).Text() < shard.Table.NameOf(shard.Shard).Text();
		}

		void
		Consider(const ecs::Store &store, ShardPiles &piles, uint32_t pile, uint32_t other, uint32_t theirs) {
			const auto *shard = store.Resource<scene::WorldShard>();
			if (!Goes(*shard, piles.Size[pile], other, theirs)) return;
			const auto [offer, isNew] = piles.Offers.try_emplace(pile, Offer{theirs, other});
			if (isNew) return;
			Offer &best = offer->second;
			if (theirs > best.Size || (theirs == best.Size && shard->Table.NameOf(other).Text() <
																  shard->Table.NameOf(best.To).Text()))
				best = {theirs, other};
		}

		void Collect(ecs::Store &store, std::vector<world::TickExchangeRequest> &out) {
			const auto *shard = store.Resource<scene::WorldShard>();
			if (shard == nullptr) return;
			ENGINE_PROFILE_CAT("game.ShardPiles", core::ProfileCategory::Physics);
			ENGINE_DELTA("game.shards.piles.exchange");
			ShardPiles piles = PilesOf(store);
			ReleaseGuests(store, piles);
			for (const auto &[other, touches] : piles.Touches) {
				if (touches.empty() || other >= shard->Table.ShardCount() || other == shard->Shard) continue;
				core::ByteWriter writer;
				writer.WriteUInt8(PILES_VERSION);
				writer.WriteUInt32(static_cast<uint32_t>(touches.size()));
				for (const Touch &touch : touches) {
					writer.WriteUInt64(touch.Theirs.Id);
					writer.WriteUInt32(touch.Size);
				}
				world::TickExchangeRequest request;
				request.Stamp.DestinationWorld = shard->Table.NameOf(other).Text();
				request.Payload = writer.TakeBytes();
				out.push_back(std::move(request));
			}
			store.SetResource(std::move(piles));
		}

		world::TickExchangeStatus
		Serve(ecs::Store &store, const world::TickExchangeRequest &request, std::vector<std::byte> &payload) {
			using world::TickExchangeStatus;
			const auto *shard = store.Resource<scene::WorldShard>();
			auto *piles = store.ResourceMutable<ShardPiles>();
			if (shard == nullptr || piles == nullptr) return TickExchangeStatus::Refused;
			const auto from = shard->Table.ShardNamed(request.Stamp.SourceWorld);
			if (!from || *from == shard->Shard) return TickExchangeStatus::Refused;
			core::ByteReader reader(request.Payload);
			const uint8_t version = reader.ReadUInt8();
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || version != PILES_VERSION || count == 0 || count > TOUCHES ||
				reader.Remaining() != count * (sizeof(uint64_t) + sizeof(uint32_t)))
				return TickExchangeStatus::Refused;
			core::ByteWriter writer;
			writer.WriteUInt32(count);
			for (uint32_t index = 0; index < count; index++) {
				const Entity body{reader.ReadUInt64()};
				const uint32_t theirs = reader.ReadUInt32();
				// Zero for what is not this shard's to give or to hold on to.
				uint32_t mine = 0;
				if (store.Alive(body) && store.ClassOf(body).IsValid() && store.Has<scene::Simulated>(body) &&
					!store.Has<scene::ShardGhost>(body) && theirs > 0) {
					const Entity root = scene::StreamedRootOf(store, body);
					if (root != NULL_ENTITY) {
						const auto [known, isNew] =
							piles->Index.try_emplace(root.Id, static_cast<uint32_t>(piles->Roots.size()));
						if (isNew) {
							piles->Roots.push_back(root);
							piles->Pile.push_back(known->second);
							piles->Size.push_back(1);
							piles->Awake.push_back(0);
						}
						const uint32_t pile = Find(piles->Pile, known->second);
						mine = piles->Size[pile];
						Consider(store, *piles, pile, *from, theirs);
					}
				}
				writer.WriteUInt32(mine);
			}
			payload = writer.TakeBytes();
			return TickExchangeStatus::Complete;
		}

		void Apply(ecs::Store &store, std::span<const world::TickExchangeReply> replies) {
			const auto *shard = store.Resource<scene::WorldShard>();
			auto *held = store.ResourceMutable<ShardPiles>();
			if (shard == nullptr || held == nullptr) return;
			for (const world::TickExchangeReply &reply : replies) {
				const auto other = shard->Table.ShardNamed(reply.Stamp.DestinationWorld);
				if (!other || reply.Status != world::TickExchangeStatus::Complete) continue;
				const auto told = held->Touches.find(*other);
				core::ByteReader reader(reply.Payload);
				const uint32_t count = reader.ReadUInt32();
				if (reader.Failed() || told == held->Touches.end() || count != told->second.size() ||
					reader.Remaining() != count * sizeof(uint32_t))
					continue;
				for (const Touch &touch : told->second) {
					const uint32_t theirs = reader.ReadUInt32();
					if (theirs == 0) continue;
					Consider(store, *held, Find(held->Pile, held->Index.at(touch.Mine.Id)), *other, theirs);
				}
			}
			ShardPiles piles = std::move(*held);
			store.RemoveResource<ShardPiles>();
			const uint64_t tick = store.Time().Tick;
			for (const auto &[pile, offer] : piles.Offers) {
				std::vector<Entity> roots;
				bool settled = true;
				for (uint32_t at = 0; at < piles.Pile.size(); at++) {
					if (Find(piles.Pile, at) != pile) continue;
					const auto *guest = store.Get<scene::ShardGuest>(piles.Roots[at]);
					settled = settled && (guest == nullptr || tick >= guest->Since + SETTLE_IN);
					roots.push_back(piles.Roots[at]);
				}
				if (!settled) continue;
				core::Metrics::Count("shard.piles.offered", 1.0);
				for (const Entity root : roots)
					WakeTree(store, root);
				scene::OfferPile(store, std::move(roots), offer.To);
			}
		}
	}

	void RegisterShardPiles() {
		ecs::Components::Register<ShardPiles>(
			"game.ShardPiles",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<ShardPiles *>(destination);
				for (size_t row = 0; row < count; row++)
					rows[row] = {};
			}
		);
	}

	bool OpenShardPiles(ecs::Store &store) {
		// What is touched is told again in every tick.
		const world::TickExchangeChannel channel{std::string(CHANNEL), Collect, Serve, Apply, true};
		return world::RegisterTickExchangeChannel(channel) && world::OpenTickExchange(store, CHANNEL, 1);
	}
}
