#include "WalkCharacters.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Accessories.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>
#include <engine/scene/portals/PortalTransfer.hpp>
#include <engine/script/PortalObservation.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <limits>
#include <optional>
#include <set>
#include <vector>

TEST_SUITE_ID("engine.script.portaltransfer")
TEST_DEPENDS("engine.scene.portaltransfer")

namespace {
	// The intent row a carried or applied move wrote, as the step reads it.
	engine::scene::CharacterIntent &IntentOf(engine::ecs::Store &store, engine::ecs::Entity humanoid) {
		REQUIRE(store.Has<engine::scene::CharacterIntent>(humanoid));
		return *store.GetMutable<engine::scene::CharacterIntent>(humanoid);
	}
}

using namespace engine;
using namespace engine::script;

namespace {
	struct Pair {
		world::Universe Worlds;
		world::WorldId Source;
		world::WorldId Destination;
		ecs::Entity Player;
		ecs::Entity Root;
		ecs::Entity Humanoid;
		explicit Pair(
			const world::UniverseSettings &settings = {},
			bool requireAdmission = false,
			PortalTransferDurability durability = PortalTransferDurability::InMemoryOnly
		)
			: Worlds(settings) {
			scene::RegisterSceneClasses();
			RegisterPortalTransferComponents();
			world::WorldSettings source;
			source.Name = core::Name("source");
			source.TickRate = 60;
			world::WorldSettings destination;
			destination.Name = core::Name("destination");
			destination.TickRate = 60;
			Source = Worlds.Create(source);
			Destination = Worlds.Create(destination);
			Worlds.Enter(Source, [&](ecs::Store &store, ecs::Scheduler &scheduler) {
				store.AskHooks(core::HookConsumer::Host, core::HookFamily::Replication);
				scene::InstallServices(store);
				REQUIRE(ConfigurePortalTransfers(store, 101, requireAdmission, durability));
				RegisterTeleportAdmission(scheduler);
				Player = scene::AddPlayer(store, "shared label", false, 71);
				const auto model = scene::LoadCharacter(store, Player);
				const auto rig = *store.Get<scene::Character>(model);
				const auto hat = store.CreateInstance(scene::AccessoryClass(), "hat");
				const auto handle = store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "Handle");
				store.SetParent(handle, hat);
				const auto headPoint = store.CreateInstance(scene::AttachmentClass(), "HatAttachment");
				store.SetParent(headPoint, rig.Root);
				store.Set(headPoint, scene::Attachment{core::CFrame({0, 2, 0}), {}});
				const auto hatPoint = store.CreateInstance(scene::AttachmentClass(), "HatAttachment");
				store.SetParent(hatPoint, handle);
				store.Set(hatPoint, scene::Attachment{core::CFrame({0, .25f, 0}), {}});
				REQUIRE(scene::EquipAccessory(store, model, hat));
				scene::PoseCharacters(store);
				scene::ResolveAttachments(store);

				Root = rig.Root;
				Humanoid = rig.Humanoid;
				store.Set(Root, scene::Motion{{3, 1, -8}, {2, 3, 4}});
				store.GetMutable<scene::Humanoid>(Humanoid)->Health = 23;
			});
			Worlds.Enter(Destination, [&](ecs::Store &store, ecs::Scheduler &scheduler) {
				store.AskHooks(core::HookConsumer::Host, core::HookFamily::Replication);
				scene::InstallServices(store);
				REQUIRE(ConfigurePortalTransfers(store, 202, false, durability));
				RegisterTeleportAdmission(scheduler);
			});
			Tick(3);
		}
		void Tick(int count = 1) {
			for (int index = 0; index < count; ++index)
				Worlds.Tick(1.0f / 60);
		}
		PortalTransferId Begin(const char *destination = "destination") {
			PortalTransferId id;
			Worlds.Enter(Source, [&](ecs::Store &store) {
				std::string failure;
				const bool begun = BeginPortalTransfer(
					store, Player, destination, {core::CFrame({100, 10, 20}), {}, 1}, id, failure
				);
				INFO(failure);
				REQUIRE(begun);
			});
			return id;
		}
	};
}

TEST_CASE(
	"installed portal transfer retires source before admitting one actual destination rig",
	"[script][portal-transfer]"
) {
	Pair pair;
	const auto id = pair.Begin();
	REQUIRE(id.SourceWorld == "source");
	REQUIRE(id.SourceIncarnation == 101);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(store.Alive(pair.Player));
		REQUIRE(store.Has<scene::Motion>(pair.Root));
		REQUIRE(store.Has<scene::Simulated>(pair.Root));
		REQUIRE(store.Get<scene::Humanoid>(pair.Humanoid)->Enabled);
	});
	for (int tick = 0; tick < 8; ++tick) {
		pair.Tick();
		size_t authorities = 0;
		for (const auto world : {pair.Source, pair.Destination})
			pair.Worlds.Enter(world, [&](ecs::Store &store) {
				store.Each<const scene::Character>([&](ecs::Entity, const scene::Character &rig) {
					authorities += store.Has<scene::Simulated>(rig.Root);
				});
			});
		REQUIRE(authorities <= 1);
	}
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE_FALSE(store.Alive(pair.Player));
		const auto receipt = PortalTransferOfPlayer(store, pair.Player);
		REQUIRE(receipt.has_value());
		REQUIRE(receipt->Id == id);
		REQUIRE(receipt->Stage == PortalTransferStage::Committed);
	});
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto player = PortalTransferPlayer(store, id);
		REQUIRE(player != ecs::NULL_ENTITY);
		REQUIRE(scene::PlayerCount(store) == 1);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		REQUIRE(store.Get<scene::Humanoid>(rig.Humanoid)->Health == 23);
		REQUIRE(store.Get<scene::Motion>(rig.Root)->Linear == core::Vector3{3, 1, -8});
		REQUIRE(store.Get<scene::Motion>(rig.Root)->Angular == core::Vector3{2, 3, 4});
		REQUIRE(store.Get<scene::Transform>(rig.Root)->Frame.Position == core::Vector3{100, 12.5f, 20});
	});
}

TEST_CASE(
	"portal seals the final H pose and velocity instead of its offer snapshot", "[script][portal-transfer]"
) {
	Pair pair;
	const auto id = pair.Begin();
	pair.Tick(2);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		store.Set(pair.Root, scene::Transform{core::CFrame({7, 8, 9})});
		store.Set(pair.Root, scene::Motion{{11, 12, 13}, {2, 4, 6}});
	});
	pair.Tick(8);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto player = PortalTransferPlayer(store, id);
		REQUIRE(player != ecs::NULL_ENTITY);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		CHECK(store.Get<scene::Transform>(rig.Root)->Frame.Position == core::Vector3{107, 18, 29});
		CHECK(store.Get<scene::Motion>(rig.Root)->Linear == core::Vector3{11, 12, 13});
		CHECK(store.Get<scene::Motion>(rig.Root)->Angular == core::Vector3{2, 4, 6});
	});
}

TEST_CASE(
	"portal precommit refusal restores exact source motion, humanoid and current movement while budget "
	"refusal never fences",
	"[script][portal-transfer]"
) {
	Pair pair;
	pair.Begin("missing-world");
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, 1}, true));
	});
	pair.Tick(6);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(store.Alive(pair.Player));
		REQUIRE(store.Has<scene::Simulated>(pair.Root));
		REQUIRE(store.Get<scene::Motion>(pair.Root)->Linear == core::Vector3{3, 1, -8});
		REQUIRE(store.Get<scene::Humanoid>(pair.Humanoid)->Enabled);
		REQUIRE(PortalTransferOfPlayer(store, pair.Player)->Stage == PortalTransferStage::Refused);
		// The movement forwarded while it was fenced is restored, not the
		// movement captured at the offer, and forwarding ends with the refusal.
		const auto *intent = &IntentOf(store, pair.Humanoid);
		REQUIRE(intent->MoveDirection == core::Vector3{0, 0, 1});
		REQUIRE(intent->Jump);
		REQUIRE_FALSE(ForwardPortalPlayerMove(store, pair.Player, {}, false));
		store.SetResource(world::BusBudget{0, 0});
		PortalTransferId id;
		std::string failure;
		REQUIRE_FALSE(BeginPortalTransfer(store, pair.Player, "destination", {}, id, failure));
		REQUIRE(store.Has<scene::Simulated>(pair.Root));
		REQUIRE(store.Has<scene::Motion>(pair.Root));
		REQUIRE(store.Get<scene::Humanoid>(pair.Humanoid)->Enabled);
	});
}

TEST_CASE(
	"portal durable decision waits for host journal acknowledgement and replays from either snapshot",
	"[script][portal-transfer]"
) {
	Pair pair({}, false, PortalTransferDurability::RequirePrepareCommit);
	core::ByteWriter beforeCrossing;
	REQUIRE(pair.Worlds.Save(beforeCrossing));
	const auto id = pair.Begin();
	pair.Tick(8);
	core::ByteWriter sealed;
	REQUIRE(pair.Worlds.Save(sealed));
	PortalTransferDecision decision;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(store.Alive(pair.Player));
		const auto pending = PortalTransferPendingDecisions(store);
		REQUIRE(pending.size() == 1);
		decision = pending.front();
		CHECK(decision.Receipt.Id == id);
		CHECK(decision.Receipt.Fence.BaselineId != 0);
		CHECK_FALSE(decision.Receipt.Fence.BaselineHash.IsZero());
		CHECK(decision.Body.Key.IsValid());
		CHECK_FALSE(MarkPortalTransferDurable(store, id, {}));
		REQUIRE(MarkPortalTransferDurable(store, id, decision.Receipt.Fence.BaselineHash));
		CHECK(MarkPortalTransferDurable(store, id, decision.Receipt.Fence.BaselineHash));
		CHECK(PortalTransferPendingDecisions(store).empty());
	});
	pair.Tick(20);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		CHECK_FALSE(store.Alive(pair.Player));
		CHECK(PortalTransferOfPlayer(store, pair.Player)->Stage == PortalTransferStage::Committed);
	});

	const auto restore = [](world::Universe &restored, const core::ByteWriter &snapshot) {
		core::ByteReader reader(snapshot.Bytes());
		REQUIRE(restored.Load(reader));
		for (const auto world : restored.Worlds())
			restored.Enter(world, [](ecs::Store &, ecs::Scheduler &scheduler) {
				RegisterTeleportAdmission(scheduler);
			});
	};

	// A snapshot taken while the decision waited reopens it, and the
	// acknowledgement commits there too.
	world::Universe reopened;
	restore(reopened, sealed);
	const auto reopenedSource = reopened.Find(core::Name("source"));
	reopened.Enter(reopenedSource, [&](ecs::Store &store) {
		const auto pending = PortalTransferPendingDecisions(store);
		REQUIRE(pending.size() == 1);
		REQUIRE(pending.front().Receipt.Id == id);
		REQUIRE(MarkPortalTransferDurable(store, id, pending.front().Receipt.Fence.BaselineHash));
	});
	for (int tick = 0; tick < 20; ++tick)
		reopened.Tick(1.0f / 60);
	reopened.Enter(reopenedSource, [&](ecs::Store &store) {
		const auto receipt = PortalTransferOfPlayer(store, pair.Player);
		REQUIRE(receipt);
		CHECK(receipt->Stage == PortalTransferStage::Committed);
	});

	// The host journal replays the sealed decision into a snapshot from before
	// the crossing, idempotently, and the body arrives once.
	world::Universe replayed;
	restore(replayed, beforeCrossing);
	replayed.Enter(replayed.Find(core::Name("source")), [&](ecs::Store &store) {
		REQUIRE(RestorePortalTransferDecision(store, decision));
		CHECK(RestorePortalTransferDecision(store, decision));
		REQUIRE(MarkPortalTransferDurable(store, id, decision.Receipt.Fence.BaselineHash));
	});
	for (int tick = 0; tick < 24; ++tick)
		replayed.Tick(1.0f / 60);
	replayed.Enter(replayed.Find(core::Name("destination")), [&](ecs::Store &store) {
		CHECK(scene::PlayerCount(store) == 1);
		CHECK(PortalTransferPlayer(store, id) != ecs::NULL_ENTITY);
	});
}

TEST_CASE(
	"a host that starts again replays decisions about bodies that other worlds named",
	"[script][portal-transfer]"
) {
	Pair pair({}, false, PortalTransferDurability::RequirePrepareCommit);
	const auto id = pair.Begin();
	pair.Tick(8);
	PortalTransferDecision decision;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		const auto pending = PortalTransferPendingDecisions(store);
		REQUIRE(pending.size() == 1);
		decision = pending.front();
	});

	// The scene is built again under a new session, and has named a body of its
	// own before the journal is read.
	const auto restart = [](world::Universe &worlds) {
		for (const char *name : {"source", "destination"}) {
			world::WorldSettings settings;
			settings.Name = core::Name(name);
			settings.TickRate = 60;
			worlds.Enter(worlds.Create(settings), [&](ecs::Store &store, ecs::Scheduler &scheduler) {
				store.AskHooks(core::HookConsumer::Host, core::HookFamily::Replication);
				scene::InstallServices(store);
				REQUIRE(ConfigurePortalTransfers(
					store, 909, false, PortalTransferDurability::RequirePrepareCommit
				));
				RegisterTeleportAdmission(scheduler);
				REQUIRE(scene::MintBodyIdentity(store).Key == scene::BodyKey{909, 1});
			});
		}
	};
	world::Universe several;
	restart(several);
	several.Enter(several.Find(core::Name("source")), [&](ecs::Store &store) {
		PortalTransferDecision other = decision;
		other.Receipt.Id.Sequence++;
		other.Body.Key = {202, 7};
		CHECK(RestorePortalTransferDecision(store, decision));
		CHECK(RestorePortalTransferDecision(store, other));
		CHECK(PortalTransferReceipts(store).size() == 2);
		CHECK(scene::MintBodyIdentity(store).Key == scene::BodyKey{909, 2});
		// A key this session gave is not given again.
		PortalTransferDecision own = decision;
		own.Receipt.Id.Sequence += 2;
		own.Body.Key = {909, 40};
		CHECK(RestorePortalTransferDecision(store, own));
		CHECK(scene::MintBodyIdentity(store).Key == scene::BodyKey{909, 41});
	});

	world::Universe again;
	restart(again);
	again.Enter(again.Find(core::Name("source")), [&](ecs::Store &store) {
		REQUIRE(RestorePortalTransferDecision(store, decision));
		REQUIRE(MarkPortalTransferDurable(store, id, decision.Receipt.Fence.BaselineHash));
	});
	for (int tick = 0; tick < 24; ++tick)
		again.Tick(1.0f / 60);
	again.Enter(again.Find(core::Name("destination")), [&](ecs::Store &store) {
		CHECK(scene::PlayerCount(store) == 1);
		CHECK(PortalTransferPlayer(store, id) != ecs::NULL_ENTITY);
	});
}

TEST_CASE(
	"a world brought back on another host ends its old transfers and starts under a new incarnation",
	"[script][portal-transfer]"
) {
	Pair pair({}, false, PortalTransferDurability::RequirePrepareCommit);
	const auto id = pair.Begin();
	const auto stage = [&] {
		auto found = PortalTransferStage::Refused;
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			found = PortalTransferOfPlayer(store, pair.Player)->Stage;
		});
		return found;
	};
	const auto saved = [&] {
		core::ByteWriter writer;
		REQUIRE(pair.Worlds.Save(writer));
		return writer;
	};
	// Brings the source back as a new host would, and says whether the player
	// is still in it.
	const auto bringBack = [&](const core::ByteWriter &snapshot) {
		world::Universe restored;
		core::ByteReader reader(snapshot.Bytes());
		REQUIRE(restored.Load(reader));
		bool alive = false;
		restored.Enter(restored.Find(core::Name("source")), [&](ecs::Store &store) {
			CHECK_FALSE(ConfigurePortalTransfers(store, 303, true));
			AbandonPortalTransfers(store);
			CHECK(ConfigurePortalTransfers(store, 303, true));
			CHECK(PortalTransferReceipts(store).empty());
			alive = store.Alive(pair.Player);
			if (!alive) return;
			CHECK(store.Has<scene::Simulated>(pair.Root));
			CHECK(store.Get<scene::Motion>(pair.Root)->Linear == core::Vector3{3, 1, -8});
			CHECK(store.Get<scene::Humanoid>(pair.Humanoid)->Enabled);
		});
		return alive;
	};

	// Sealed and waiting for the journal: nobody has been told to take it.
	pair.Tick(8);
	REQUIRE(stage() == PortalTransferStage::Prepared);
	CHECK(bringBack(saved()));

	// Committing: the other world has been told to take it.
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		const auto pending = PortalTransferPendingDecisions(store);
		REQUIRE(pending.size() == 1);
		REQUIRE(MarkPortalTransferDurable(store, id, pending.front().Receipt.Fence.BaselineHash));
	});
	for (int tick = 0; tick < 8 && stage() == PortalTransferStage::Prepared; ++tick)
		pair.Tick();
	REQUIRE(stage() == PortalTransferStage::Committing);
	CHECK_FALSE(bringBack(saved()));
}

TEST_CASE(
	"player portal return trip keeps one live body through both committed handoffs",
	"[script][portal-transfer][portal-return]"
) {
	Pair pair;
	const auto outward = pair.Begin();
	pair.Tick(8);
	ecs::Entity destinationPlayer;
	core::Vector3 destinationPosition;
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		destinationPlayer = PortalTransferPlayer(store, outward);
		REQUIRE(destinationPlayer != ecs::NULL_ENTITY);
		REQUIRE(scene::PlayerCount(store) == 1);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, destinationPlayer));
		destinationPosition = store.Get<scene::Transform>(rig.Root)->Frame.Position;
	});
	const scene::PortalTransform returnThrough{core::CFrame({-20, 4, 7}), {}, 2};
	PortalTransferId returnId;
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		std::string failure;
		REQUIRE(BeginPortalTransfer(store, destinationPlayer, "source", returnThrough, returnId, failure));
	});
	for (int tick = 0; tick < 6; ++tick) {
		pair.Tick();
		size_t authorities = 0;
		for (const auto world : {pair.Source, pair.Destination})
			pair.Worlds.Enter(world, [&](ecs::Store &store) {
				store.Each<const scene::Character>([&](ecs::Entity, const scene::Character &rig) {
					authorities += store.Has<scene::Simulated>(rig.Root);
				});
			});
		CHECK(authorities <= 1);
	}
	pair.Tick(2);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		CHECK_FALSE(store.Alive(destinationPlayer));
		CHECK(scene::PlayerCount(store) == 0);
	});
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		const auto returned = PortalTransferPlayer(store, returnId);
		REQUIRE(returned != ecs::NULL_ENTITY);
		CHECK(scene::PlayerCount(store) == 1);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, returned));
		CHECK(
			store.Get<scene::Transform>(rig.Root)->Frame.Position == returnThrough.Point(destinationPosition)
		);
		CHECK(store.Get<scene::Humanoid>(rig.Humanoid)->Health == 23);
	});
}

TEST_CASE(
	"duplicate portal commit cannot admit a second body and snapshot replay resumes each handoff phase",
	"[script][portal-transfer]"
) {
	for (int phase = 0; phase < 4; ++phase) {
		Pair pair;
		const auto id = pair.Begin();
		pair.Tick(phase);
		core::ByteWriter snapshot;
		REQUIRE(pair.Worlds.Save(snapshot));
		world::Universe restored;
		core::ByteReader reader(snapshot.Bytes());
		REQUIRE(restored.Load(reader));
		for (auto world : restored.Worlds())
			restored.Enter(world, [](ecs::Store &, ecs::Scheduler &scheduler) {
				RegisterTeleportAdmission(scheduler);
			});
		for (int tick = 0; tick < 7; ++tick) {
			pair.Tick();
			restored.Tick(1.0f / 60);
		}
		core::ByteWriter expected, actual;
		REQUIRE(pair.Worlds.Save(expected));
		REQUIRE(restored.Save(actual));
		INFO(phase);

		REQUIRE(std::ranges::equal(expected.Bytes(), actual.Bytes()));
		restored.Enter(restored.Find(core::Name("destination")), [&](ecs::Store &store) {
			REQUIRE(scene::PlayerCount(store) == 1);
			REQUIRE(PortalTransferPlayer(store, id) != ecs::NULL_ENTITY);
		});
	}
	Pair pair;
	const auto id = pair.Begin();
	pair.Tick(6);
	world::Envelope commit;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		auto *outbox = store.ResourceMutable<world::Outbox>();
		REQUIRE(outbox != nullptr);
		REQUIRE_FALSE(outbox->Pending.empty());
		commit = outbox->Pending.back();
		auto repeated = commit;
		repeated.Sequence = outbox->NextSequence++;
		outbox->Pending.push_back(repeated);
	});
	pair.Tick(4);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		REQUIRE(scene::PlayerCount(store) == 1);
		REQUIRE(PortalTransferPlayer(store, id) != ecs::NULL_ENTITY);
	});
}

TEST_CASE(
	"portal retries lost ready and done without duplicating or restoring committed authority",
	"[script][portal-transfer]"
) {
	Pair pair;
	const auto id = pair.Begin();
	SECTION("ready lost before commitment") {
		pair.Tick();
		pair.Worlds.Enter(pair.Destination, [](ecs::Store &store) {
			store.ResourceMutable<world::Outbox>()->Pending.clear();
		});
	}
	SECTION("done lost after destination admission") {
		pair.Tick(6);
		pair.Worlds.Enter(pair.Destination, [](ecs::Store &store) {
			store.ResourceMutable<world::Outbox>()->Pending.clear();
		});
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE_FALSE(store.Alive(pair.Player));
			REQUIRE(PortalTransferOfPlayer(store, pair.Player)->Stage == PortalTransferStage::Committing);
		});
	}
	pair.Tick(25);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE_FALSE(store.Alive(pair.Player));
		REQUIRE(PortalTransferOfPlayer(store, pair.Player)->Stage == PortalTransferStage::Committed);
	});
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		REQUIRE(scene::PlayerCount(store) == 1);
		REQUIRE(PortalTransferPlayer(store, id) != ecs::NULL_ENTITY);
	});
}

TEST_CASE(
	"portal transfer preserves a sleeping root through duplicate delivery and wakes it only on demand",
	"[script][portal-transfer]"
) {
	Pair pair;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		physics::PreparePhysicsWorld(store);
		// A character's own root is kinematic and never sleeps; a dynamic root
		// is the body this case is about.
		store.GetMutable<scene::RigidBody>(pair.Root)->Kind = scene::BodyKind::Dynamic;
		store.Remove<scene::CharacterRoot>(pair.Root);
		REQUIRE(physics::SetSleeping(store, pair.Root, true));
		REQUIRE(physics::Sleeping(store, pair.Root));
		REQUIRE_FALSE(store.Has<scene::Motion>(pair.Root));
	});
	pair.Worlds.Enter(pair.Destination, [](ecs::Store &store) { physics::PreparePhysicsWorld(store); });
	const auto id = pair.Begin();
	pair.Tick(2);
	pair.Worlds.Enter(pair.Source, [](ecs::Store &store) {
		auto *outbox = store.ResourceMutable<world::Outbox>();
		REQUIRE(outbox != nullptr);
		REQUIRE_FALSE(outbox->Pending.empty());
		auto repeated = outbox->Pending.back();
		repeated.Sequence = outbox->NextSequence++;
		outbox->Pending.push_back(std::move(repeated));
	});
	pair.Tick(30);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto player = PortalTransferPlayer(store, id);
		REQUIRE(player != ecs::NULL_ENTITY);
		REQUIRE(scene::PlayerCount(store) == 1);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		REQUIRE(physics::Sleeping(store, rig.Root));
		REQUIRE_FALSE(store.Has<scene::Motion>(rig.Root));
		REQUIRE(physics::SetSleeping(store, rig.Root, false));
		CHECK_FALSE(physics::Sleeping(store, rig.Root));
		REQUIRE(store.Has<scene::Motion>(rig.Root));
	});
}

TEST_CASE(
	"portal source ignores a forged responder and a late refusal after commit", "[script][portal-transfer]"
) {
	Pair pair;
	pair.Begin();
	pair.Tick();
	world::Envelope ready;
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		auto &pending = store.ResourceMutable<world::Outbox>()->Pending;
		REQUIRE_FALSE(pending.empty());
		ready = pending.back();
		pending.clear();
	});
	world::Delivery forged;
	forged.Bus = world::BusKind::Channel;
	forged.Key = core::Name("engine.portal.transfer");
	forged.From = core::Name("unrelated-world");
	forged.Payload = ready.Payload;
	REQUIRE(pair.Worlds.Deliver(core::Name("source"), forged));
	pair.Tick();
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(store.Alive(pair.Player));
		REQUIRE(PortalTransferOfPlayer(store, pair.Player)->Stage == PortalTransferStage::Preparing);
	});
	forged.From = core::Name("destination");
	REQUIRE(pair.Worlds.Deliver(core::Name("source"), forged));
	pair.Tick(6);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) { REQUIRE_FALSE(store.Alive(pair.Player)); });
	forged.Payload[4] = std::byte{4}; // The wire discriminator is Refuse.
	REQUIRE(pair.Worlds.Deliver(core::Name("source"), forged));
	pair.Tick(4);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE_FALSE(store.Alive(pair.Player));
		REQUIRE(PortalTransferOfPlayer(store, pair.Player)->Stage == PortalTransferStage::Committed);
	});
}

TEST_CASE(
	"portal physical ownership is byte-identical across joined worker lanes and inline worlds",
	"[script][portal-transfer]"
) {
	struct Workers {
		Workers() {
			parallel::Jobs::Start(2);
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	} workers;
	world::UniverseSettings settings;
	settings.WorldParallelFloorMilliseconds = 0;
	// Two universes made at different instants anchor to different dates.
	settings.WallClockEpoch = 0.0;
	Pair parallel(settings);
	settings.Mode = world::ExecutionMode::WorldSerial;
	Pair serial(settings);
	const auto first = parallel.Begin();
	const auto second = serial.Begin();
	REQUIRE(first == second);
	for (int tick = 0; tick < 8; ++tick) {
		parallel.Tick();
		serial.Tick();
	}
	parallel.Worlds.SetMode(world::ExecutionMode::WorldSerial);
	core::ByteWriter expected, actual;
	REQUIRE(serial.Worlds.Save(expected));
	REQUIRE(parallel.Worlds.Save(actual));
	REQUIRE(std::ranges::equal(expected.Bytes(), actual.Bytes()));
}

TEST_CASE(
	"ordinary portal object transaction preserves motion and shape across a scaled round trip",
	"[script][portal-transfer][portal-object]"
) {
	Pair pair;
	ecs::Entity object;
	PortalTransferId outward, inward;
	const scene::PortalTransform through{core::CFrame::LookAt({40, 20, 10}, {41, 20, 10}), {}, 2};
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		object = store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "shared label");
		store.SetParent(object, scene::WorkspaceOf(store));
		store.Set(object, scene::Transform{core::CFrame({1, 2, 3})});
		store.Set(object, scene::Motion{{3, 4, 5}, {1, 2, 3}});
		store.Set(object, scene::Simulated{});
		scene::Collider shape;
		shape.Shape = scene::ShapeKind::Sphere;
		shape.Extent = {2, 0, 0};
		store.Set(object, shape);
		std::string failure;
		const bool begun = BeginPortalObjectTransfer(store, object, "destination", through, outward, failure);
		INFO(failure);
		REQUIRE(begun);
		REQUIRE(store.Has<scene::Motion>(object));
		REQUIRE_FALSE(PortalTransferOfPlayer(store, object));
		REQUIRE(PortalTransferOfObject(store, object)->Kind == scene::PortalBodyKind::Object);
	});
	pair.Tick(8);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE_FALSE(store.Alive(object));
		REQUIRE(store.Alive(pair.Player));
		REQUIRE(PortalTransferOfObject(store, object)->Stage == PortalTransferStage::Committed);
	});
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto arrived = PortalTransferObject(store, outward);
		REQUIRE(arrived != ecs::NULL_ENTITY);
		REQUIRE(PortalTransferPlayer(store, outward) == ecs::NULL_ENTITY);
		REQUIRE(scene::PlayerCount(store) == 0);
		REQUIRE(store.Get<scene::Collider>(arrived)->Extent.X == Catch::Approx(4));
		REQUIRE((store.Get<scene::Motion>(arrived)->Linear - through.Carry({3, 4, 5})).Magnitude() < 1e-5f);
		REQUIRE((store.Get<scene::Motion>(arrived)->Angular - through.Rotate({1, 2, 3})).Magnitude() < 1e-5f);
		const scene::PortalTransform reverse{through.Frame.Inverse(), through.Point(through.Origin), .5f};
		std::string failure;
		REQUIRE(BeginPortalObjectTransfer(store, arrived, "source", reverse, inward, failure));
	});
	pair.Tick(8);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		const auto returned = PortalTransferObject(store, inward);
		REQUIRE(returned != ecs::NULL_ENTITY);
		REQUIRE(returned != object);
		REQUIRE(
			(store.Get<scene::Transform>(returned)->Frame.Position - core::Vector3{1, 2, 3}).Magnitude() <
			1e-4f
		);
		REQUIRE((store.Get<scene::Motion>(returned)->Linear - core::Vector3{3, 4, 5}).Magnitude() < 1e-4f);
		REQUIRE((store.Get<scene::Motion>(returned)->Angular - core::Vector3{1, 2, 3}).Magnitude() < 1e-4f);
		REQUIRE(store.Get<scene::Collider>(returned)->Extent.X == Catch::Approx(2));
	});
}

TEST_CASE(
	"ordinary portal object rejects external ownership before fencing and replays pending admission",
	"[script][portal-transfer][portal-object]"
) {
	for (int phase = 0; phase < 4; ++phase) {
		Pair pair;
		PortalTransferId id;
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			const auto object = store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "cargo");
			store.SetParent(object, scene::WorkspaceOf(store));
			store.Set(object, scene::Motion{{1, 2, 3}, {3, 2, 1}});
			store.Set(object, scene::Simulated{});
			store.Set(object, scene::NetworkOwner{pair.Player});
			std::string failure;
			REQUIRE_FALSE(BeginPortalObjectTransfer(store, object, "destination", {}, id, failure));
			REQUIRE(failure.find("scene.NetworkOwner") != std::string::npos);
			REQUIRE(store.Has<scene::Motion>(object));
			REQUIRE(store.Has<scene::Simulated>(object));
			store.Remove<scene::NetworkOwner>(object);
			REQUIRE(BeginPortalObjectTransfer(store, object, "destination", {}, id, failure));
		});
		pair.Tick(phase);
		core::ByteWriter snapshot;
		REQUIRE(pair.Worlds.Save(snapshot));
		world::Universe restored;
		core::ByteReader reader(snapshot.Bytes());
		REQUIRE(restored.Load(reader));
		for (auto world : restored.Worlds())
			restored.Enter(world, [](ecs::Store &, ecs::Scheduler &scheduler) {
				RegisterTeleportAdmission(scheduler);
			});
		for (int tick = 0; tick < 7; ++tick) {
			pair.Tick();
			restored.Tick(1.0f / 60);
		}
		core::ByteWriter expected, actual;
		REQUIRE(pair.Worlds.Save(expected));
		REQUIRE(restored.Save(actual));
		INFO(phase);
		REQUIRE(std::ranges::equal(expected.Bytes(), actual.Bytes()));
		restored.Enter(restored.Find(core::Name("destination")), [&](ecs::Store &store) {
			REQUIRE(PortalTransferObject(store, id) != ecs::NULL_ENTITY);
			REQUIRE(scene::PlayerCount(store) == 0);
		});
	}
}

TEST_CASE(
	"portal preparation leaves animation playing, and a refusal and a replay carry it on",
	"[script][portal-transfer][portal-animation]"
) {
	Pair pair;
	ecs::Entity animator, track;
	scene::AnimationTrack playing;
	playing.TimePosition = 2.25f;
	playing.Speed = -.75f;
	playing.Weight = .4f;
	playing.WeightTarget = .8f;
	playing.FadeTime = .3f;
	playing.Playing = true;
	playing.Looped = true;
	playing.Reserved[0] = 7;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		// The character's own R6 rig and animator.
		animator = scene::AnimatorFor(store, pair.Root);
		REQUIRE(animator != ecs::NULL_ENTITY);
		scene::Animator driver = *store.Get<scene::Animator>(animator);
		driver.Reserved[0] = 9;
		store.Set(animator, driver);
		track = store.CreateInstance(ecs::Classes::Find(core::Name("AnimationTrack")), "playing");
		store.SetParent(track, animator);
		store.Set(track, playing);
	});
	pair.Begin("missing-world");
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(store.Has<scene::Animator>(animator));
		REQUIRE(store.Has<scene::AnimationTrack>(track));
		REQUIRE(scene::AdvanceAnimationTracks(store) != 0);
		// Nothing was sealed, so what it played since the offer is not undone.
		const auto advanced = *store.Get<scene::AnimationTrack>(track);
		REQUIRE(advanced.TimePosition != playing.TimePosition);
		playing = advanced;
	});
	core::ByteWriter saved;
	REQUIRE(pair.Worlds.Save(saved));
	world::Universe restored;
	core::ByteReader reader(saved.Bytes());
	REQUIRE(restored.Load(reader));
	for (auto world : restored.Worlds())
		restored.Enter(world, [](ecs::Store &, ecs::Scheduler &scheduler) {
			RegisterTeleportAdmission(scheduler);
		});
	for (int step = 0; step < 2; ++step) {
		pair.Tick();
		restored.Tick(1.0f / 60);
	}
	core::ByteWriter original, replay;
	REQUIRE(pair.Worlds.Save(original));
	REQUIRE(restored.Save(replay));
	REQUIRE(std::ranges::equal(original.Bytes(), replay.Bytes()));
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(store.Get<scene::Animator>(animator)->Rig == pair.Root);
		CHECK(store.Get<scene::Animator>(animator)->Reserved[0] == 9);
		const auto *actual = store.Get<scene::AnimationTrack>(track);
		REQUIRE(actual != nullptr);
		CHECK(actual->TimePosition == playing.TimePosition);
		CHECK(actual->Speed == playing.Speed);
		CHECK(actual->Weight == playing.Weight);
		CHECK(actual->WeightTarget == playing.WeightTarget);
		CHECK(actual->FadeTime == playing.FadeTime);
		CHECK(actual->Reserved[0] == 7);
		CHECK(actual->Playing == playing.Playing);
		CHECK(actual->Looped == playing.Looped);
	});
}

TEST_CASE(
	"portal accessory dangling reference refuses before fencing and missing world restores exact rig",
	"[script][portal-transfer][accessory]"
) {
	Pair pair;
	SECTION("dangling reference") {
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			const auto hat = store.FindFirstChild(scene::CharacterOf(store, pair.Player), "hat");
			const auto point = store.Get<scene::Accessory>(hat)->CharacterAttachment;
			store.DestroyInstance(point);
			core::ByteWriter before, after;
			REQUIRE(store.Save(before));
			PortalTransferId id;
			std::string failure;
			REQUIRE_FALSE(BeginPortalTransfer(store, pair.Player, "destination", {}, id, failure));
			REQUIRE(store.Save(after));
			REQUIRE(std::ranges::equal(before.Bytes(), after.Bytes()));
			REQUIRE(store.Has<scene::Motion>(pair.Root));
		});
	}
	SECTION("precommit refusal") {
		core::ByteWriter before;
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			scene::PortalBodyCopy body;
			std::string failure;
			REQUIRE(scene::CapturePortalBody(store, pair.Player, body, failure));
			REQUIRE(scene::WritePortalBody(before, body));
		});
		pair.Begin("missing");
		pair.Tick(5);
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			scene::PortalBodyCopy body;
			std::string failure;
			core::ByteWriter after;
			REQUIRE(scene::CapturePortalBody(store, pair.Player, body, failure));
			REQUIRE(scene::WritePortalBody(after, body));
			REQUIRE(std::ranges::equal(before.Bytes(), after.Bytes()));
		});
	}
}

TEST_CASE(
	"player transfer waits for admission to the exact destination incarnation",
	"[script][portal-transfer][player-admission]"
) {
	for (const uint64_t admission : {uint64_t(0), uint64_t(202), uint64_t(203)}) {
		CAPTURE(admission);
		Pair pair({}, true);
		const auto id = pair.Begin();
		pair.Tick(40);
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(store.Alive(pair.Player));
			REQUIRE_FALSE(store.Get<scene::Humanoid>(pair.Humanoid)->Enabled);
			REQUIRE(PortalTransferOfPlayer(store, pair.Player)->Stage == PortalTransferStage::Prepared);
			CHECK_FALSE(AdmitPortalPlayerTransfer(store, id, 0));
			if (admission != 0) {
				REQUIRE(AdmitPortalPlayerTransfer(store, id, admission));
				CHECK(AdmitPortalPlayerTransfer(store, id, admission));
				CHECK_FALSE(AdmitPortalPlayerTransfer(store, id, admission + 1));
			}
		});
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			CHECK(scene::PlayerCount(store) == 0);
			CHECK(PortalTransferPlayer(store, id) == ecs::NULL_ENTITY);
		});
		core::ByteWriter saved;
		REQUIRE(pair.Worlds.Save(saved));
		world::Universe restored;
		core::ByteReader reader(saved.Bytes());
		REQUIRE(restored.Load(reader));
		for (const auto world : restored.Worlds())
			restored.Enter(world, [](ecs::Store &, ecs::Scheduler &scheduler) {
				RegisterTeleportAdmission(scheduler);
			});
		for (int tick = 0; tick < 20; tick++) {
			pair.Tick();
			restored.Tick(1.0f / 60);
		}
		core::ByteWriter expected, actual;
		REQUIRE(pair.Worlds.Save(expected));
		REQUIRE(restored.Save(actual));
		CHECK(std::ranges::equal(expected.Bytes(), actual.Bytes()));
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			CHECK(store.Alive(pair.Player) == (admission != 202));
			CHECK_FALSE(AdmitPortalPlayerTransfer(store, id, 0));
		});
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			CHECK(scene::PlayerCount(store) == (admission == 202 ? 1 : 0));
		});
	}
}

TEST_CASE(
	"cancelled player transfer waits for acknowledgement and replays lost replies",
	"[script][portal-transfer][portal-cancellation]"
) {
	for (const int phase : {0, 4}) {
		CAPTURE(phase);
		Pair pair({}, true);
		const auto id = pair.Begin();
		pair.Tick(phase);
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(CancelPortalPlayerTransfer(store, id, "lease refused"));
			CHECK(CancelPortalPlayerTransfer(store, id, "duplicate cancellation"));
			CHECK_FALSE(AdmitPortalPlayerTransfer(store, id, 202));
			CHECK(store.Alive(pair.Player));
			CHECK(store.Get<scene::Humanoid>(pair.Humanoid)->Enabled == (phase == 0));
		});
		bool discard = true;
		size_t dropped = 0;
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &, ecs::Scheduler &scheduler) {
			scheduler.Add(
				"test.discard-cancel-replies",
				ecs::Phase::PreSimulation,
				[&](ecs::Store &store) {
					if (!discard) return;
					auto *inbox = store.ResourceMutable<world::Inbox>();
					if (!inbox) return;
					dropped += std::erase_if(inbox->Arrived, [](const auto &delivery) {
						return delivery.Key.Text() == "engine.portal.transfer" && !delivery.Reply.Expected();
					});
				},
				ecs::SystemOrder{{"portal.transfer.pump"}, {}}
			);
		});
		pair.Tick(40);
		REQUIRE(dropped >= 2);
		discard = false;
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(PortalTransferOfPlayer(store, pair.Player)->Stage == PortalTransferStage::Cancelling);
			CHECK(store.Get<scene::Humanoid>(pair.Humanoid)->Enabled == (phase == 0));
		});
		core::ByteWriter saved;
		REQUIRE(pair.Worlds.Save(saved));
		world::Universe restored;
		core::ByteReader reader(saved.Bytes());
		REQUIRE(restored.Load(reader));
		for (const auto world : restored.Worlds())
			restored.Enter(world, [](ecs::Store &, ecs::Scheduler &scheduler) {
				RegisterTeleportAdmission(scheduler);
			});
		for (int tick = 0; tick < 20; tick++) {
			pair.Tick();
			restored.Tick(1.0f / 60);
		}
		core::ByteWriter expected, actual;
		REQUIRE(pair.Worlds.Save(expected));
		REQUIRE(restored.Save(actual));
		CHECK(std::ranges::equal(expected.Bytes(), actual.Bytes()));
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(store.Alive(pair.Player));
			CHECK(store.Get<scene::Humanoid>(pair.Humanoid)->Enabled);
			CHECK(store.Get<scene::Humanoid>(pair.Humanoid)->Health == 23);
			CHECK(store.Get<scene::Motion>(pair.Root)->Linear == core::Vector3(3, 1, -8));
			const auto receipt = PortalTransferOfPlayer(store, pair.Player);
			REQUIRE(receipt.has_value());
			CHECK(receipt->Stage == PortalTransferStage::Refused);
			CHECK(receipt->Diagnostic == "lease refused");
			CHECK_FALSE(CancelPortalPlayerTransfer(store, id, "already cancelled"));
		});
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			CHECK(scene::PlayerCount(store) == 0);
			CHECK(PortalTransferPlayer(store, id) == ecs::NULL_ENTITY);
		});
	}
}

TEST_CASE(
	"cancelled reservations release capacity and reject late offers",
	"[script][portal-transfer][portal-cancellation]"
) {
	Pair pair({}, true);
	std::optional<world::Delivery> late;
	bool dropOffer = false;
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &, ecs::Scheduler &scheduler) {
		scheduler.Add(
			"test.capture-offer",
			ecs::Phase::PreSimulation,
			[&](ecs::Store &store) {
				if (late) return;
				auto *inbox = store.ResourceMutable<world::Inbox>();
				if (!inbox) return;
				for (auto entry = inbox->Arrived.begin(); entry != inbox->Arrived.end(); ++entry) {
					if (entry->Key.Text() != "engine.portal.transfer" || entry->Reply.Expected()) continue;
					late = *entry;
					if (dropOffer) inbox->Arrived.erase(entry);
					return;
				}
			},
			ecs::SystemOrder{{"portal.transfer.pump"}, {}}
		);
	});

	for (int attempt = 0; attempt < 70; attempt++) {
		dropOffer = attempt == 0;
		late.reset();
		const auto id = pair.Begin();
		pair.Tick(4);
		REQUIRE(late.has_value());
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(CancelPortalPlayerTransfer(store, id, "lease expired"));
		});
		pair.Tick(4);
		REQUIRE(pair.Worlds.Deliver(core::Name("destination"), *late));
		pair.Tick(3);
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(PortalTransferOfPlayer(store, pair.Player)->Stage == PortalTransferStage::Refused);
			REQUIRE(store.Get<scene::Humanoid>(pair.Humanoid)->Enabled);
		});
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			CHECK(scene::PlayerCount(store) == 0);
		});
	}
	const auto accepted = pair.Begin();
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(AdmitPortalPlayerTransfer(store, accepted, 202));
	});
	pair.Tick(8);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		CHECK(scene::PlayerCount(store) == 1);
		CHECK(PortalTransferPlayer(store, accepted) != ecs::NULL_ENTITY);
	});
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		CHECK_FALSE(CancelPortalPlayerTransfer(store, accepted, "too late"));
		CHECK_FALSE(store.Alive(pair.Player));
	});
}

TEST_CASE(
	"portal movement survives retirement and yields to native input", "[script][portal-transfer][portal-move]"
) {
	Pair pair;
	const scene::PortalTransform through{core::CFrame::LookAt({40, 20, 10}, {41, 20, 10}), {}, 2};
	PortalTransferId id;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE_FALSE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, false));
		std::string failure;
		REQUIRE(BeginPortalTransfer(store, pair.Player, "destination", through, id, failure));
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, -1}, true, 9000));
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, false, 9001));
	});
	pair.Tick(9);
	ecs::Entity humanoid;
	ecs::Entity player;
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		player = PortalTransferPlayer(store, id);
		REQUIRE(player != ecs::NULL_ENTITY);
		humanoid = store.Get<scene::Character>(scene::CharacterOf(store, player))->Humanoid;
		auto *state = &IntentOf(store, humanoid);
		REQUIRE(state->MoveDirection == through.Rotate({1, 0, 0}));
		REQUIRE(state->MoveDirection.Magnitude() == Catch::Approx(1));
		REQUIRE(store.Get<scene::Humanoid>(humanoid)->WalkSpeed == Catch::Approx(32));
		REQUIRE(state->Jump);
		state->Jump = false;
	});
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE_FALSE(store.Alive(pair.Player));
		REQUIRE(PortalTransferOfPlayer(store, pair.Player)->AcknowledgedInputTick == 9001);
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {}, false, 9002));
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, true, 9001));
		REQUIRE_FALSE(ForwardPortalPlayerMove(store, pair.Player, {2, 0, 0}, false));
		REQUIRE_FALSE(ForwardPortalPlayerMove(store, ecs::NULL_ENTITY, {}, false));
	});
	pair.Tick(8);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		auto *state = &IntentOf(store, humanoid);
		REQUIRE(state->MoveDirection == core::Vector3{});
		REQUIRE_FALSE(state->Jump);
		ClosePortalPlayerMoveForwarding(store, player);
		state->MoveDirection = {0, 0, 1};
	});
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, true));
	});
	pair.Tick(8);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto *state = &IntentOf(store, humanoid);
		REQUIRE(state->MoveDirection == core::Vector3{0, 0, 1});
		REQUIRE_FALSE(state->Jump);
	});
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE_FALSE(ForwardPortalPlayerMove(store, pair.Player, {}, false));
	});
}

TEST_CASE(
	"native portal input catches up when the authenticated client is ahead of forwarded input",
	"[script][portal-transfer][portal-move][portal-native-catchup]"
) {
	Pair pair;
	const auto id = pair.Begin();
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, -1}, false, 40, 1.0 / 60));
	});
	pair.Tick(9);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto player = PortalTransferPlayer(store, id);
		REQUIRE(player != ecs::NULL_ENTITY);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		REQUIRE(IntentOf(store, rig.Humanoid).MoveDirection == core::Vector3{0, 0, -1});
		CHECK(
			SchedulePortalPlayerMove(store, player, {0, 0, 1}, false, 119, 1.0 / 30) ==
			PortalInputDisposition::Refused
		);
		CHECK(
			SchedulePortalPlayerMove(store, player, {0, 0, 1}, false, 119, 1.0 / 60) ==
			PortalInputDisposition::Queued
		);
		// No server falls this far behind at once, so it is no honest clock.
		CHECK(
			SchedulePortalPlayerMove(store, player, {-1, 0, 0}, false, 5000, 1.0 / 60) ==
			PortalInputDisposition::Refused
		);
		// One that is a few seconds ahead gets no future to wait in: its move is next.
		CHECK(
			SchedulePortalPlayerMove(store, player, {1, 0, 0}, false, 400, 1.0 / 60) ==
			PortalInputDisposition::Queued
		);
	});
	pair.Tick();
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto player = PortalTransferPlayer(store, id);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		CHECK(IntentOf(store, rig.Humanoid).MoveDirection == core::Vector3{1, 0, 0});
	});
}

TEST_CASE(
	"a player who came through a door keeps control of its body however far its server falls behind",
	"[script][portal-transfer][portal-move]"
) {
	Pair pair;
	const auto id = pair.Begin();
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, -1}, false, 40, 1.0 / 60));
	});
	pair.Tick(9);

	uint64_t input = 40;
	// The client sends one move, all of them a different way.
	const auto way = [](uint64_t at) {
		const float turn = static_cast<float>(at) * 0.01f;
		return core::Vector3{std::cos(turn), 0, std::sin(turn)};
	};
	const auto send = [&](int moves) {
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			const auto player = PortalTransferPlayer(store, id);
			for (int move = 0; move < moves; ++move) {
				++input;
				REQUIRE(
					SchedulePortalPlayerMove(store, player, way(input), false, input, 1.0 / 60) ==
					PortalInputDisposition::Queued
				);
			}
		});
	};
	// How many moves ago the client sent the one the body now walks by.
	const auto late = [&] {
		uint64_t applied = 0;
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			const auto player = PortalTransferPlayer(store, id);
			applied = AppliedPortalPlayerInput(store, player).value_or(0);
			const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
			CHECK(IntentOf(store, rig.Humanoid).MoveDirection == way(applied));
		});
		return input - applied;
	};

	// Two minutes on a machine that loses one tick in forty: three seconds in all.
	uint64_t latest = 0;
	for (int tick = 0; tick < 7200; ++tick) {
		send(1);
		if (tick % 40 == 0) continue;
		pair.Tick();
		latest = std::max(latest, late());
	}
	// A tenth of a second may be added, and a second more passes before it is seen.
	CHECK(latest <= 14);

	// The machine stops for two seconds, and what the client sent comes all at once.
	send(120);
	pair.Tick();
	for (int tick = 0; tick < 360; ++tick) {
		send(1);
		pair.Tick();
	}
	CHECK(late() <= 4);

	// Moves that come in clumps still play one a tick.
	std::set<uint64_t> played;
	for (int clump = 0; clump < 60; ++clump) {
		send(3);
		for (int tick = 0; tick < 3; ++tick) {
			pair.Tick();
			played.insert(input - late());
		}
	}
	CHECK(played.size() >= 170);
}

TEST_CASE(
	"portal movement and acknowledgements replay across snapshots", "[script][portal-transfer][portal-move]"
) {
	for (int snapshotTick = 0; snapshotTick < 12; ++snapshotTick) {
		Pair pair;
		const auto id = pair.Begin();
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, true, 9100, 1.0 / 120));
		});
		pair.Tick(std::min(snapshotTick, 7));
		if (snapshotTick >= 7) {
			pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
				ClosePortalPlayerMoveForwarding(store, PortalTransferPlayer(store, id));
			});
			pair.Tick(snapshotTick - 7);
		}
		core::ByteWriter saved;
		REQUIRE(pair.Worlds.Save(saved));
		world::Universe restored;
		core::ByteReader reader(saved.Bytes());
		REQUIRE(restored.Load(reader));
		for (const auto world : restored.Worlds())
			restored.Enter(world, [](ecs::Store &, ecs::Scheduler &scheduler) {
				RegisterTeleportAdmission(scheduler);
			});
		for (int tick = snapshotTick; tick < 12; ++tick) {
			pair.Tick();
			restored.Tick(1.0f / 60);
		}
		core::ByteWriter expected;
		core::ByteWriter actual;
		REQUIRE(pair.Worlds.Save(expected));
		REQUIRE(restored.Save(actual));
		REQUIRE(std::ranges::equal(expected.Bytes(), actual.Bytes()));
	}
}

TEST_CASE(
	"portal movement retries preserve one jump and stop after acknowledgement",
	"[script][portal-transfer][portal-move]"
) {
	Pair pair;
	const auto id = pair.Begin();
	pair.Tick(8);
	world::Envelope firstMove;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE_FALSE(ForwardPortalPlayerMove(
			store, pair.Player, {std::numeric_limits<float>::quiet_NaN(), 0, 0}, false
		));
		REQUIRE_FALSE(
			ForwardPortalPlayerMove(store, pair.Player, {0, std::numeric_limits<float>::infinity(), 0}, false)
		);
		for (double step :
			 {-1.0,
			  -std::numeric_limits<double>::infinity(),
			  std::numeric_limits<double>::infinity(),
			  std::numeric_limits<double>::quiet_NaN()})
			REQUIRE_FALSE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, true, 12000, step));
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, true, 12000, 1.0 / 120));
		PumpPortalTransfers(store);
		auto &pending = store.ResourceMutable<world::Outbox>()->Pending;
		REQUIRE_FALSE(pending.empty());
		firstMove = pending.back();
		REQUIRE(firstMove.Payload[4] == std::byte{7});
		pending.clear();
	});
	// Drop acknowledgements until the source has sent the same state repeatedly.
	ecs::Entity humanoid;
	bool sawJump = false;
	for (int tick = 0; tick < 8; ++tick) {
		pair.Tick();
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			const auto player = PortalTransferPlayer(store, id);
			humanoid = store.Get<scene::Character>(scene::CharacterOf(store, player))->Humanoid;
			auto *state = &IntentOf(store, humanoid);
			if (sawJump) REQUIRE_FALSE(state->Jump);
			if (state->Jump) sawJump = true;
			state->Jump = false;
			store.ResourceMutable<world::Outbox>()->Pending.clear();
		});
	}
	REQUIRE(sawJump);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {}, false, 12001));
	});
	pair.Tick(8);
	world::Delivery delayed;
	delayed.Bus = world::BusKind::Channel;
	delayed.Key = core::Name("engine.portal.transfer");
	delayed.From = core::Name("source");
	delayed.Payload = firstMove.Payload;
	REQUIRE(pair.Worlds.Deliver(core::Name("destination"), delayed));
	pair.Tick(4);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto *state = &IntentOf(store, humanoid);
		REQUIRE(state->MoveDirection == core::Vector3{});
		REQUIRE_FALSE(state->Jump);
	});
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		auto &pending = store.ResourceMutable<world::Outbox>()->Pending;
		pending.clear();
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {}, false));
		PumpPortalTransfers(store);
		REQUIRE(pending.empty());
		CHECK(PortalTransferOfPlayer(store, pair.Player)->AcknowledgedInputTick == 12001);
	});
}

TEST_CASE(
	"portal move segments reject gaps and deduplicate a jump", "[script][portal-transfer][portal-move]"
) {
	Pair pair;
	const auto id = pair.Begin();
	pair.Tick(8);
	world::Envelope segment;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, false, 210));
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, 1}, true, 211));
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {}, false, 212));
		PumpPortalTransfers(store);
		auto &pending = store.ResourceMutable<world::Outbox>()->Pending;
		REQUIRE_FALSE(pending.empty());
		segment = pending.back();
		pending.clear();
	});
	// The Move body ends with u32 count followed by fixed 44-byte move rows.
	auto skipped = segment;
	const size_t rowBytes = 44;
	const size_t countOffset = skipped.Payload.size() - 4 - 3 * rowBytes;
	skipped.Payload[countOffset] = std::byte{2};
	skipped.Payload.erase(
		skipped.Payload.begin() + static_cast<std::ptrdiff_t>(countOffset + 4),
		skipped.Payload.begin() + static_cast<std::ptrdiff_t>(countOffset + 4 + rowBytes)
	);
	world::Delivery delivery;
	delivery.Bus = world::BusKind::Channel;
	delivery.Key = core::Name("engine.portal.transfer");
	delivery.From = core::Name("source");
	delivery.Payload = skipped.Payload;
	REQUIRE(pair.Worlds.Deliver(core::Name("destination"), delivery));
	pair.Tick();
	bool jumped = false;
	std::vector<core::Vector3> directions;
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto player = PortalTransferPlayer(store, id);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		const auto *humanoid = &IntentOf(store, rig.Humanoid);
		CHECK(humanoid->MoveDirection == core::Vector3{});
		CHECK_FALSE(humanoid->Jump);
	});
	delivery.Payload = segment.Payload;
	REQUIRE(pair.Worlds.Deliver(core::Name("destination"), delivery));
	for (int tick = 0; tick < 3; ++tick) {
		pair.Tick();
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			const auto player = PortalTransferPlayer(store, id);
			auto *humanoid =
				&IntentOf(store, store.Get<scene::Character>(scene::CharacterOf(store, player))->Humanoid);
			directions.push_back(humanoid->MoveDirection);
			jumped |= humanoid->Jump;
			humanoid->Jump = false;
		});
	}
	CHECK(directions == std::vector<core::Vector3>{{1, 0, 0}, {0, 0, 1}, {}});
	CHECK(jumped);
	// Replaying the full segment cannot recreate its discrete jump.
	REQUIRE(pair.Worlds.Deliver(core::Name("destination"), delivery));
	pair.Tick();
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto player = PortalTransferPlayer(store, id);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		CHECK_FALSE(IntentOf(store, rig.Humanoid).Jump);
	});
}

TEST_CASE(
	"active player input routes survive transfer receipt pressure", "[script][portal-transfer][portal-move]"
) {
	Pair pair;
	pair.Worlds.Enter(pair.Destination, [](ecs::Store &store) {
		store.GetMutable<scene::PlayersServiceComponent>(scene::PlayersOf(store))->MaxPlayers = 128;
	});
	const auto first = pair.Begin();
	pair.Tick(8);
	for (int index = 1; index < 64; ++index) {
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			const auto player = scene::AddPlayer(store, "walker", false, 100 + index);
			REQUIRE(scene::LoadCharacter(store, player) != ecs::NULL_ENTITY);
			PortalTransferId id;
			std::string failure;
			REQUIRE(BeginPortalTransfer(store, player, "destination", {}, id, failure));
		});
		pair.Tick(8);
	}
	ecs::Entity nextPlayer;
	world::Delivery delayed;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		nextPlayer = scene::AddPlayer(store, "next", false, 200);
		REQUIRE(scene::LoadCharacter(store, nextPlayer) != ecs::NULL_ENTITY);
		PortalTransferId id;
		std::string failure;
		REQUIRE_FALSE(BeginPortalTransfer(store, nextPlayer, "destination", {}, id, failure));
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, false));
		PumpPortalTransfers(store);
		delayed.Bus = world::BusKind::Channel;
		delayed.Key = core::Name("engine.portal.transfer");
		delayed.From = core::Name("source");
		delayed.Payload = store.Resource<world::Outbox>()->Pending.back().Payload;
	});
	pair.Tick(8);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto player = PortalTransferPlayer(store, first);
		REQUIRE(player != ecs::NULL_ENTITY);
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
		REQUIRE(IntentOf(store, rig->Humanoid).MoveDirection == core::Vector3{1, 0, 0});
		ClosePortalPlayerMoveForwarding(store, player);
	});
	pair.Tick(4);
	PortalTransferId next;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		std::string failure;
		REQUIRE(BeginPortalTransfer(store, nextPlayer, "destination", {}, next, failure));
	});
	pair.Tick(8);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		REQUIRE(PortalTransferPlayer(store, next) != ecs::NULL_ENTITY);
		REQUIRE(scene::PlayerCount(store) == 65);
	});
	REQUIRE(pair.Worlds.Deliver(core::Name("destination"), delayed));
	pair.Tick();
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto &pending = store.Resource<world::Outbox>()->Pending;
		REQUIRE_FALSE(pending.empty());
		REQUIRE(pending.back().Payload[4] == std::byte{8});
		REQUIRE(pending.back().Payload[pending.back().Payload.size() - 2] == std::byte{1});
		REQUIRE(pending.back().Payload.back() == std::byte{0});
	});
}

TEST_CASE(
	"unchanged forwarded movement acknowledges each newer client stamp",
	"[script][portal-transfer][portal-move][portal-input-stamp]"
) {
	Pair pair;
	pair.Begin();
	for (uint64_t inputTick : {uint64_t{2}, uint64_t{9000}, uint64_t{9001}}) {
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, false, inputTick));
		});
		pair.Tick(8);
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(PortalTransferOfPlayer(store, pair.Player)->AcknowledgedInputTick == inputTick);
			auto &pending = store.ResourceMutable<world::Outbox>()->Pending;
			pending.clear();
			REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, 1}, true, inputTick));
			PumpPortalTransfers(store);
			CHECK(pending.empty());
		});
	}
}

TEST_CASE(
	"portal motion acknowledges a completed physics pose with its originating input",
	"[script][portal-transfer][portal-completed-motion]"
) {
	struct Completed {
		uint64_t Tick;
		double Seconds;
		scene::Transform Root;
		scene::Motion Velocity;
		scene::Humanoid Humanoid;
	};
	std::vector<Completed> completed;
	Pair pair;
	const auto id = pair.Begin();
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store, ecs::Scheduler &scheduler) {
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(scheduler);
		scheduler.Add("test.walk", ecs::Phase::PreSimulation, script_test::WalkCharacters);
		scheduler.Add(
			"test.completed-pose",
			ecs::Phase::Replication,
			[&](ecs::Store &world) {
				const auto player = PortalTransferPlayer(world, id);
				const auto *rig = world.Get<scene::Character>(scene::CharacterOf(world, player));
				if (rig)
					completed.push_back(
						{world.Time().Tick,
						 world.Time().Elapsed,
						 *world.Get<scene::Transform>(rig->Root),
						 *world.Get<scene::Motion>(rig->Root),
						 *world.Get<scene::Humanoid>(rig->Humanoid)}
					);
			},
			ecs::SystemOrder{{}, {"portal.transfer.motion"}}
		);
	});
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, false, 9000));
	});
	pair.Tick(12);
	REQUIRE(completed.size() > 2);
	CHECK((completed.back().Root.Frame.Position - completed.front().Root.Frame.Position).Magnitude() > .01f);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		const auto receipt = PortalTransferOfPlayer(store, pair.Player);
		REQUIRE(receipt);
		REQUIRE(receipt->Motion);
		const auto &motion = *receipt->Motion;
		CHECK(motion.DestinationIncarnation == 202);
		CHECK(motion.InputTick == 9000);
		CHECK(motion.DestinationTick != motion.InputTick);
		const auto found = std::find_if(completed.begin(), completed.end(), [&](const auto &entry) {
			return entry.Tick == motion.DestinationTick;
		});
		REQUIRE(found != completed.end());
		CHECK(motion.SimulationSeconds == found->Seconds);
		CHECK(motion.Frame.Position == found->Root.Frame.Position);
		CHECK(motion.Frame.Rotation() == found->Root.Frame.Rotation());
		CHECK(motion.WalkSpeed == Catch::Approx(16));
		CHECK(motion.JumpSpeed > 0);
		CHECK(motion.Linear == found->Velocity.Linear);
		CHECK(motion.Angular == found->Velocity.Angular);
		CHECK(motion.Grounded == found->Humanoid.Grounded);
		CHECK(motion.WalkSpeed == found->Humanoid.WalkSpeed);
		CHECK(motion.JumpSpeed == found->Humanoid.JumpSpeed);
	});
}

TEST_CASE(
	"invalid completed portal poses cannot acknowledge input or replace the receipt",
	"[script][portal-transfer][portal-completed-motion]"
) {
	for (int fault = 0; fault < 5; ++fault) {
		CAPTURE(fault);
		Pair pair;
		pair.Begin();
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, false, 9000));
		});
		std::vector<std::byte> acknowledgement;
		for (int tick = 0; tick < 12 && acknowledgement.empty(); ++tick) {
			pair.Tick();
			pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
				auto &pending = store.ResourceMutable<world::Outbox>()->Pending;
				for (const auto &message : pending) {
					if (message.Payload.size() > 103 && message.Payload[4] == std::byte{8})
						acknowledgement = message.Payload;
				}
				std::erase_if(pending, [](const auto &message) {
					return message.Payload.size() > 4 && message.Payload[4] == std::byte{8};
				});
			});
		}
		REQUIRE_FALSE(acknowledgement.empty());
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE_FALSE(PortalTransferOfPlayer(store, pair.Player)->Motion);
			REQUIRE(PortalTransferOfPlayer(store, pair.Player)->AcknowledgedInputTick == 0);
		});
		const auto good = acknowledgement;
		// MoveAck ends with 3 u64, 15 floats, one bool and simulation seconds.
		const size_t sample = acknowledgement.size() - 93;
		if (fault == 0) acknowledgement[sample + 84] = std::byte{2};
		if (fault == 1) acknowledgement[sample] ^= std::byte{1};
		if (fault == 2) std::fill_n(acknowledgement.begin() + sample + 16, 8, std::byte{255});
		if (fault == 3) std::fill_n(acknowledgement.begin() + sample + 36, 16, std::byte{0});
		if (fault == 4) std::fill_n(acknowledgement.end() - 8, 8, std::byte{255});
		world::Delivery delivery;
		delivery.Bus = world::BusKind::Channel;
		delivery.Key = core::Name("engine.portal.transfer");
		delivery.From = core::Name("destination");
		delivery.Payload = acknowledgement;
		REQUIRE(pair.Worlds.Deliver(core::Name("source"), delivery));
		pair.Tick();
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE_FALSE(PortalTransferOfPlayer(store, pair.Player)->Motion);
			REQUIRE(PortalTransferOfPlayer(store, pair.Player)->AcknowledgedInputTick == 0);
		});
		delivery.Payload = good;
		REQUIRE(pair.Worlds.Deliver(core::Name("source"), delivery));
		pair.Tick();
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			REQUIRE(PortalTransferOfPlayer(store, pair.Player)->Motion);
			REQUIRE(PortalTransferOfPlayer(store, pair.Player)->Motion->InputTick == 9000);
		});
	}
}

TEST_CASE(
	"portal observations follow one traced transfer across both worlds",
	"[script][portal-transfer][portal-observation]"
) {
	Pair pair;
	constexpr uint64_t TRACE = 0xabc;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		store.Set(pair.Root, scene::ObservationTrace{TRACE});
	});
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) { SetPortalObservationTrace(store, 7); });
	const auto id = pair.Begin();
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		// The source body is live until H, so 9000 is already in the baseline.
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, -1}, false, 9000, 1.0 / 60));
		NotePortalPlayerInputApplied(store, pair.Player, 9000);
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {1, 0, 0}, false, 9001, 1.0 / 60));
	});
	pair.Tick(12);

	pair.Worlds.Enter(pair.Source, [&](const ecs::Store &store) {
		const auto observed = CopyPortalObservations(store);
		std::vector<PortalHandoffEvent> events;
		for (const auto &record : observed.Handoffs) {
			CHECK(record.Stamp.Trace == TRACE);
			CHECK(record.Transfer == id.Sequence);
			CHECK(record.Peer.View() == "destination");
			if (record.Event == PortalHandoffEvent::Sealed) CHECK(record.InputTick == 9000);
			events.push_back(record.Event);
		}
		REQUIRE(events.size() >= 3);
		CHECK(events[0] == PortalHandoffEvent::Offered);
		CHECK(events[1] == PortalHandoffEvent::Sealed);
		CHECK(events[2] == PortalHandoffEvent::Committing);
		for (size_t index = 1; index < observed.Handoffs.size(); ++index)
			CHECK(observed.Handoffs[index].Stamp.Sequence > observed.Handoffs[index - 1].Stamp.Sequence);
	});
	pair.Worlds.Enter(pair.Destination, [&](const ecs::Store &store) {
		const auto observed = CopyPortalObservations(store);
		CHECK(observed.Overwritten == 0);
		REQUIRE(observed.Arrivals.size() == 1);
		CHECK(observed.Arrivals[0].Stamp.Trace == TRACE);
		CHECK(observed.Arrivals[0].Transfer == id.Sequence);
		CHECK(observed.Arrivals[0].BaselineInputTick == 9000);
		CHECK(observed.Arrivals[0].Source.View() == "source");
		REQUIRE_FALSE(observed.Handoffs.empty());
		CHECK(observed.Handoffs[0].Event == PortalHandoffEvent::Committed);
		std::vector<std::pair<PortalInputRoute, uint64_t>> inputs;
		for (const auto &record : observed.Inputs) {
			CHECK(record.Stamp.Trace == TRACE);
			inputs.emplace_back(record.Route, record.InputTick);
		}
		CHECK(
			inputs == std::vector<std::pair<PortalInputRoute, uint64_t>>{
						  {PortalInputRoute::Included, 9000}, {PortalInputRoute::Forwarded, 9001}
					  }
		);
	});
}

namespace {
	// A free-motion case needs an intangible hat, like the built-in limbs. A solid
	// handle overlaps the root and correctly blocks the catch-up sweep.
	void LetHatThrough(Pair &pair) {
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			const auto hat = store.FindFirstChild(scene::CharacterOf(store, pair.Player), "hat");
			const auto handle = store.FindFirstChild(hat, "Handle");
			REQUIRE(store.Has<scene::Collider>(handle));
			auto collider = *store.Get<scene::Collider>(handle);
			collider.Layer = spatial::LayerMask::None();
			collider.Mask = spatial::LayerMask::None();
			store.Set(handle, collider);
		});
	}
}

TEST_CASE(
	"a committed body catches up with input forwarded while its source was frozen",
	"[script][portal-transfer][portal-observation][portal-catch-up]"
) {
	Pair pair;
	LetHatThrough(pair);
	pair.Worlds.Enter(pair.Destination, [](ecs::Store &store) { physics::PreparePhysicsWorld(store); });
	const auto id = pair.Begin();
	pair.Tick(9);
	ecs::Entity player, root;
	core::Vector3 before;
	float walkSpeed = 0;
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		player = PortalTransferPlayer(store, id);
		REQUIRE(player != ecs::NULL_ENTITY);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		root = rig.Root;
		before = store.Get<scene::Transform>(root)->Frame.Position;
		walkSpeed = store.Get<scene::Humanoid>(rig.Humanoid)->WalkSpeed;
	});
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		// Twelve rows of one client step each reach the destination together, as
		// the rows for a sealed source's frozen window do.
		for (uint64_t tick = 9100; tick < 9112; ++tick)
			REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, -1}, false, tick, 1.0 / 60));
	});
	pair.Tick(2);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto after = store.Get<scene::Transform>(root)->Frame.Position;
		// All but the newest step's worth move at once, along the rotated direction.
		const auto moved = after - before;
		CHECK(moved.Z == Catch::Approx(-11 * walkSpeed / 60).margin(.01f));
		CHECK(std::abs(moved.X) < .01f);
		CHECK(AppliedPortalPlayerInput(store, player) == 9111);
		std::vector<std::pair<PortalInputRoute, uint64_t>> inputs;
		for (const auto &record : CopyPortalObservations(store).Inputs)
			if (record.InputTick >= 9100) inputs.emplace_back(record.Route, record.InputTick);
		REQUIRE(inputs.size() == 12);
		for (uint64_t index = 0; index < 11; ++index)
			CHECK(inputs[index] == std::pair{PortalInputRoute::CaughtUp, 9100 + index});
		CHECK(inputs[11] == std::pair{PortalInputRoute::Forwarded, uint64_t{9111}});
	});
}

TEST_CASE(
	"a client's claimed step cannot carry its body past a handoff",
	"[script][portal-transfer][portal-move][portal-catch-up]"
) {
	Pair pair;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		const auto hat = store.FindFirstChild(scene::CharacterOf(store, pair.Player), "hat");
		store.DestroyInstance(hat);
	});
	pair.Worlds.Enter(pair.Destination, [](ecs::Store &store) { physics::PreparePhysicsWorld(store); });
	const auto id = pair.Begin();
	pair.Tick(9);
	ecs::Entity root;
	core::Vector3 before;
	float walkSpeed = 0;
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto player = PortalTransferPlayer(store, id);
		REQUIRE(player != ecs::NULL_ENTITY);
		const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		root = rig.Root;
		before = store.Get<scene::Transform>(root)->Frame.Position;
		walkSpeed = store.Get<scene::Humanoid>(rig.Humanoid)->WalkSpeed;
	});
	// One row claiming an hour, then an ordinary one behind it.
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, -1}, false, 9100, 3600.0));
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, -1}, false, 9101, 1.0 / 60));
	});
	pair.Tick(4);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto after = store.Get<scene::Transform>(root)->Frame.Position;
		CHECK((after - before).Magnitude() <= walkSpeed);
	});
}

TEST_CASE(
	"late forwarded input is moved through a crowded place in parts and never only counted",
	"[script][portal-transfer][portal-move][portal-catch-up]"
) {
	// One sweep takes 256 colliders. The crowd ahead is more than that along the
	// whole move and fewer along a part of it; the crowd around is too many for
	// any move until the body is somewhere else.
	enum class Crowd { Ahead, Around, Staying };
	const auto crowd = GENERATE(Crowd::Ahead, Crowd::Around, Crowd::Staying);
	CAPTURE(static_cast<int>(crowd));
	Pair pair;
	LetHatThrough(pair);
	pair.Worlds.Enter(pair.Destination, [](ecs::Store &store) { physics::PreparePhysicsWorld(store); });
	const auto id = pair.Begin();
	pair.Tick(9);
	constexpr uint64_t FIRST = 9100;
	constexpr uint64_t ROWS = 12;
	ecs::Entity player;
	scene::Character rig;
	core::Vector3 before;
	float walkSpeed = 0;
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		player = PortalTransferPlayer(store, id);
		REQUIRE(player != ecs::NULL_ENTITY);
		rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		before = store.Get<scene::Transform>(rig.Root)->Frame.Position;
		walkSpeed = store.Get<scene::Humanoid>(rig.Humanoid)->WalkSpeed;
		const float reach = ROWS * walkSpeed / 60;
		for (int index = 0; index < 300; ++index) {
			scene::PartDesc desc;
			const float along = crowd == Crowd::Ahead ? -.7f - (reach - .3f) * index / 300 : 0;
			desc.Frame = core::CFrame{before + core::Vector3{0, 0, along}};
			desc.Size = {.05f, .05f, .05f};
			const auto part = scene::MakePart(store, desc);
			store.SetParent(part, scene::WorkspaceOf(store));
			store.GetMutable<scene::Collider>(part)->Trigger = true;
		}
		IntentOf(store, rig.Humanoid).MoveDirection = {1, 0, 0};
		IntentOf(store, rig.Humanoid).Jump = false;
		ClosePortalPlayerMoveForwarding(store, player, FIRST + ROWS);
	});
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		// Sent to the source before the client's first native tick, one with a jump,
		// and one that is native control's already.
		for (uint64_t row = 0; row <= ROWS; ++row)
			REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, -1}, row == 1, FIRST + row, 1.0 / 60));
	});
	const auto applied = [&] {
		std::vector<uint64_t> ticks;
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			for (const auto &record : CopyPortalObservations(store).Inputs)
				if (record.InputTick >= FIRST && record.Route == PortalInputRoute::CaughtUp)
					ticks.push_back(record.InputTick);
		});
		return ticks;
	};
	const auto closed = [&]() -> std::optional<uint64_t> {
		std::optional<uint64_t> tick;
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			for (const auto &record : CopyPortalObservations(store).Handoffs)
				if (record.Event == PortalHandoffEvent::InputClosed) tick = record.InputTick;
		});
		return tick;
	};
	pair.Tick(10);
	if (crowd != Crowd::Ahead) {
		CHECK(applied().empty());
		CHECK_FALSE(closed());
	}
	if (crowd == Crowd::Staying) {
		// It ends all the same, and says which input it got to.
		pair.Tick(60);
		CHECK(applied().empty());
		REQUIRE(closed());
		CHECK(*closed() < FIRST);
		return;
	}
	if (crowd == Crowd::Around) {
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			before = before + core::Vector3{0, 50, 0};
			store.Set(rig.Root, scene::Transform{core::CFrame{before}});
		});
		pair.Tick(3);
	}
	std::vector<uint64_t> every;
	for (uint64_t row = 0; row < ROWS; ++row)
		every.push_back(FIRST + row);
	CHECK(applied() == every);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const auto moved = store.Get<scene::Transform>(rig.Root)->Frame.Position - before;
		CHECK(moved.Z == Catch::Approx(-static_cast<float>(ROWS) * walkSpeed / 60).margin(.01f));
		CHECK(std::abs(moved.X) < .01f);
		// Native control keeps the direction. The jump is the player's all the same.
		CHECK(IntentOf(store, rig.Humanoid).MoveDirection == core::Vector3{1, 0, 0});
		CHECK(IntentOf(store, rig.Humanoid).Jump);
	});
	pair.Tick(60);
	CHECK(closed());
	CHECK(applied() == every);
}

TEST_CASE(
	"a frozen source body reports the input it holds",
	"[script][portal-transfer][portal-move][portal-catch-up]"
) {
	Pair pair;
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		CHECK_FALSE(FrozenPortalPlayerInput(store, pair.Player));
	});
	(void)pair.Begin();
	pair.Tick(9);
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		// Sealed and committed: later input is forwarded, never applied here.
		const auto frozen = FrozenPortalPlayerInput(store, pair.Player);
		REQUIRE(frozen);
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, -1}, false, *frozen + 5, 1.0 / 60));
		CHECK(FrozenPortalPlayerInput(store, pair.Player) == frozen);
	});
}

TEST_CASE(
	"forwarded steps move a body no further than the time that passed allows",
	"[script][portal-transfer][portal-move][portal-catch-up]"
) {
	// One row that states three seconds, or ten seconds of ordinary rows, against
	// two honest clients after two seconds without a link: one that steps evenly,
	// and one whose steps are long and uneven. Each before native control starts
	// and after.
	enum class Rows { Long, Many, Outage, Uneven };
	const auto rows = GENERATE(Rows::Long, Rows::Many, Rows::Outage, Rows::Uneven);
	const bool honest = rows == Rows::Outage || rows == Rows::Uneven;
	const bool native = GENERATE(false, true);
	CAPTURE(static_cast<int>(rows), native);
	Pair pair;
	LetHatThrough(pair);
	pair.Worlds.Enter(pair.Destination, [](ecs::Store &store) { physics::PreparePhysicsWorld(store); });
	const auto id = pair.Begin();
	pair.Tick(9);
	const int waited = honest ? 120 : 0;
	pair.Tick(waited);
	constexpr uint64_t FIRST = 9100;
	const uint64_t count = rows == Rows::Long ? 1 : rows == Rows::Many ? 600 : rows == Rows::Outage ? 120 : 8;
	const auto stepOf = [&](uint64_t row) {
		constexpr double UNEVEN[]{.5, .02, .3, .18};
		return rows == Rows::Long ? 3 : rows == Rows::Uneven ? UNEVEN[row % 4] : 1.0 / 60;
	};
	ecs::Entity player;
	scene::Character rig;
	core::Vector3 before;
	float walkSpeed = 0;
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		player = PortalTransferPlayer(store, id);
		REQUIRE(player != ecs::NULL_ENTITY);
		rig = *store.Get<scene::Character>(scene::CharacterOf(store, player));
		before = store.Get<scene::Transform>(rig.Root)->Frame.Position;
		walkSpeed = store.Get<scene::Humanoid>(rig.Humanoid)->WalkSpeed;
		if (native) ClosePortalPlayerMoveForwarding(store, player, FIRST + count + 1);
	});
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		for (uint64_t row = 0; row < count; ++row)
			REQUIRE(ForwardPortalPlayerMove(
				store, pair.Player, {0, 0, -1}, row + 1 == count, FIRST + row, stepOf(row)
			));
		// An ordinary row behind them, so that every one of them is overdue.
		REQUIRE(ForwardPortalPlayerMove(store, pair.Player, {0, 0, -1}, false, FIRST + count, 1.0 / 60));
	});
	// This world steps nothing by itself: it has no physics system, so what the
	// body moves is what the rows moved it.
	bool jumped = false;
	uint64_t acknowledged = 0;
	for (int tick = 0; tick < 30; ++tick) {
		pair.Tick();
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			auto &intent = IntentOf(store, rig.Humanoid);
			jumped |= intent.Jump;
			intent.Jump = false;
		});
	}
	pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
		acknowledged = PortalTransferOfPlayer(store, pair.Player)->AcknowledgedInputTick;
	});
	// Every row counts and its jump is made, whatever it may move.
	CHECK(acknowledged == FIRST + count);
	CHECK(jumped);
	pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
		const float seconds =
			(before.Z - store.Get<scene::Transform>(rig.Root)->Frame.Position.Z) / walkSpeed;
		// Without native control the newest row of each message is not moved through:
		// it steers the world's next step, and nothing steps here. The rows come in two.
		if (honest)
			CHECK(seconds == Catch::Approx(2.0 + 1.0 / 60).margin(native ? .001 : .051));
		else
			CHECK(seconds <= 1.0 + 9.0 / 60 + .001);
	});
}

namespace {
	// Brings the destination back on a new host the way a server does with a
	// checkpoint: its world is as it was, and what it knew of handoffs is gone.
	void RestartDestination(Pair &pair, uint64_t incarnation) {
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			AbandonPortalTransfers(store);
			REQUIRE(ConfigurePortalTransfers(store, incarnation));
		});
	}
	// The players in one world whose character has a root.
	int Bodies(Pair &pair, world::WorldId world) {
		int bodies = 0;
		pair.Worlds.Enter(world, [&](ecs::Store &store) {
			store.Each<const scene::Character>([&](ecs::Entity, const scene::Character &rig) {
				if (store.Alive(rig.Root)) ++bodies;
			});
		});
		return bodies;
	}
}

TEST_CASE(
	"a destination that restarts during a handoff leaves the body in exactly one world",
	"[script][portal-transfer][portal-restart]"
) {
	enum class Restart {
		// While the source still has the body.
		Prepared,
		// The commit is on its way and the source has let go of the body.
		Committing,
		// As above, and the new process has no room for a while.
		Full,
		// The body arrived, the answer was lost, and the checkpoint is older.
		ForgotBody,
		// The body arrived, the answer was lost, and the checkpoint has the body.
		KeptBody
	};
	const auto restart = GENERATE(
		Restart::Prepared, Restart::Committing, Restart::Full, Restart::ForgotBody, Restart::KeptBody
	);
	CAPTURE(static_cast<int>(restart));
	Pair pair;
	const auto id = pair.Begin();
	const auto stage = [&] {
		PortalTransferStage now{};
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			for (const auto &receipt : PortalTransferReceipts(store))
				if (receipt.Id == id) now = receipt.Stage;
		});
		return now;
	};
	const auto wanted =
		restart == Restart::Prepared ? PortalTransferStage::Prepared : PortalTransferStage::Committing;
	for (int tick = 0; tick < 20 && stage() != wanted; ++tick)
		pair.Tick();
	REQUIRE(stage() == wanted);
	const auto room = [&](int players) {
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			store.GetMutable<scene::PlayersServiceComponent>(scene::PlayersOf(store))->MaxPlayers = players;
		});
	};
	if (restart == Restart::ForgotBody || restart == Restart::KeptBody) {
		for (int tick = 0; tick < 20 && Bodies(pair, pair.Destination) == 0; ++tick) {
			pair.Tick();
			pair.Worlds.Enter(pair.Destination, [](ecs::Store &store) {
				store.ResourceMutable<world::Outbox>()->Pending.clear();
			});
		}
		REQUIRE(Bodies(pair, pair.Destination) == 1);
		REQUIRE(stage() == PortalTransferStage::Committing);
	}
	if (restart == Restart::ForgotBody)
		pair.Worlds.Enter(pair.Destination, [&](ecs::Store &store) {
			const auto player = PortalTransferPlayer(store, id);
			REQUIRE(scene::RemoveCharacter(store, player));
			store.DestroyInstance(player);
		});
	if (restart == Restart::Full) room(0);
	RestartDestination(pair, 303);
	pair.Tick(60);
	if (restart == Restart::Full) {
		CHECK(stage() == PortalTransferStage::Committing);
		CHECK(Bodies(pair, pair.Destination) == 0);
		room(8);
		pair.Tick(60);
	}
	if (restart == Restart::Prepared) {
		// It goes on where it is, moves, and may cross again.
		CHECK(stage() == PortalTransferStage::Refused);
		CHECK(Bodies(pair, pair.Source) == 1);
		CHECK(Bodies(pair, pair.Destination) == 0);
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			CHECK(store.Has<scene::Motion>(pair.Root));
			CHECK(store.Get<scene::Humanoid>(pair.Humanoid)->Enabled);
		});
		(void)pair.Begin();
		pair.Tick(12);
	} else {
		CHECK(stage() == PortalTransferStage::Committed);
	}
	CHECK(Bodies(pair, pair.Source) == 0);
	CHECK(Bodies(pair, pair.Destination) == 1);
	// Every later crossing out of this world is still open.
	pair.Tick(60);
	CHECK(Bodies(pair, pair.Source) + Bodies(pair, pair.Destination) == 1);
}

TEST_CASE(
	"a world keeps taking bodies after more restarts and more peers than it remembers",
	"[script][portal-transfer][portal-restart]"
) {
	Pair pair;
	const auto send = [&](world::WorldId world) {
		pair.Worlds.Enter(world, [&](ecs::Store &store) {
			const auto part = scene::MakePart(store, scene::PartDesc{});
			store.SetParent(part, scene::WorkspaceOf(store));
			store.Set(part, scene::Motion{});
			store.Set(part, scene::Simulated{});
			PortalTransferId id;
			std::string failure;
			const bool begun = BeginPortalObjectTransfer(store, part, "destination", {}, id, failure);
			INFO(failure);
			REQUIRE(begun);
		});
		pair.Tick(9);
		pair.Worlds.Enter(world, [&](ecs::Store &store) {
			REQUIRE(PortalTransferReceipts(store).back().Stage == PortalTransferStage::Committed);
		});
	};
	const bool peers = GENERATE(false, true);
	CAPTURE(peers);
	for (int index = 0; index < 70; ++index) {
		CAPTURE(index);
		if (peers) {
			world::WorldSettings settings;
			settings.Name = core::Name("peer." + std::to_string(index));
			settings.TickRate = 60;
			const auto peer = pair.Worlds.Create(settings);
			pair.Worlds.Enter(peer, [&](ecs::Store &store, ecs::Scheduler &scheduler) {
				store.AskHooks(core::HookConsumer::Host, core::HookFamily::Replication);
				scene::InstallServices(store);
				REQUIRE(ConfigurePortalTransfers(store, 5000 + static_cast<uint64_t>(index)));
				RegisterTeleportAdmission(scheduler);
			});
			pair.Tick(3);
			send(peer);
			pair.Worlds.Destroy(peer);
			pair.Tick();
			continue;
		}
		pair.Worlds.Enter(pair.Source, [&](ecs::Store &store) {
			AbandonPortalTransfers(store);
			REQUIRE(ConfigurePortalTransfers(store, 7000 + static_cast<uint64_t>(index)));
		});
		pair.Tick(3);
		send(pair.Source);
	}
}
