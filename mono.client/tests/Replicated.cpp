// Covers the replica presentation seam without a GPU.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Play.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/OwnedStep.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/SnapshotBuffer.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Wire.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <client/Replicated.hpp>
#include <client/Scene.hpp>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("client.replicated")
TEST_DEPENDS("engine.ecs.scheduler")
TEST_DEPENDS("engine.ecs.store")
TEST_DEPENDS("engine.replication.snapshotbuffer")
TEST_DEPENDS("engine.scene.components")
TEST_DEPENDS("engine.scene.drawinstance")
TEST_DEPENDS("engine.scene.attachments")
TEST_DEPENDS("engine.scene.materials")
TEST_DEPENDS("engine.physics.movecharacter")
TEST_DEPENDS("engine.game.charactercontroller")
TEST_TIER("fast")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Phase;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::render::DrawList;
using engine::replication::InterpolationSettings;
using engine::replication::SnapshotBuffer;
using engine::scene::Attachment;
using engine::scene::Bounds;
using engine::scene::SurfaceAppearance;
using engine::scene::Tags;
using engine::scene::Transform;
using engine::scene::Visual;

namespace {
	// The roster row a replica receives for a player possessing `model`.
	engine::scene::PlayerCharacters Possessing(Entity model) {
		engine::scene::PlayerCharacters possessed;
		possessed.Active = model;
		possessed.Roster[0] = model;
		possessed.Count = 1;
		return possessed;
	}

	constexpr double TICK_RATE = 60.0;
	constexpr int FRAMES_PER_TICK = 4;
	constexpr float FRAME_SECONDS = 1.0f / static_cast<float>(TICK_RATE * FRAMES_PER_TICK);

	struct Replica {
		Replica() {
			engine::parallel::Jobs::Start(1);

			InterpolationSettings interpolation;
			interpolation.TickRate = TICK_RATE;
			client::BuildReplicatedWorld(World, Systems, interpolation);
		}

		~Replica() {
			engine::parallel::Jobs::Stop();
		}

		Replica(const Replica &) = delete;
		Replica &operator=(const Replica &) = delete;

		Entity Spawn() {
			return SpawnLooking(Visual{});
		}

		Entity SpawnLooking(const Visual &visual) {
			const Entity entity = World.Create();
			World.Set<Transform>(entity, Transform{});
			World.Set<Bounds>(entity, Bounds{Vector3{0.5f, 0.5f, 0.5f}});
			World.Set<Visual>(entity, visual);
			return entity;
		}

		// Keep the missing-component case separate from the full appearance case.
		Entity SpawnSurfaced(const Visual &visual, const SurfaceAppearance &appearance, uint32_t tags) {
			const Entity entity = SpawnLooking(visual);
			World.Set<SurfaceAppearance>(entity, appearance);
			World.Set<Tags>(entity, Tags{tags});
			return entity;
		}

		const std::vector<engine::scene::DrawInstance> &Instances() const {
			return World.Resource<DrawList>()->Instances;
		}

		// A body the authority is also telling this client the velocity of.
		Entity SpawnMoving(float metresPerSecond) {
			const Entity entity = Spawn();
			World.Set<engine::scene::Motion>(
				entity, engine::scene::Motion{Vector3{metresPerSecond, 0.0f, 0.0f}, Vector3{}}
			);
			return entity;
		}

		// What arriving looks like from this side: the connection wrote the
		// tick's values into the store, and then the tick was recorded.
		void Receive(uint64_t tick, Entity entity, float x) {
			World.GetMutable<Transform>(entity)->Frame = CFrame(Vector3{x, 0.0f, 0.0f});
			client::RecordReplicatedTick(World, tick);
		}

		// A body arriving at a steady speed, so that the pose at a tick and the
		// speed on the row describe the same motion.
		void ReceiveMoving(uint64_t tick, Entity entity, float metresPerSecond) {
			Receive(tick, entity, metresPerSecond * static_cast<float>(tick) / static_cast<float>(TICK_RATE));
		}

		void DrawFrames(int frames) {
			for (int frame = 0; frame < frames; frame++) {
				Draw();
			}
		}

		// One frame: exactly what `World::Present` does.
		void Draw() {
			World.SetFrame(FRAME_SECONDS, 0.0f);
			Systems.RunPhases(World, Phase::PreRender, Phase::PreRender);
		}

		float Drawn(size_t index = 0) const {
			return World.Resource<DrawList>()->Instances[index].Frame.Position.X;
		}

		// The default controller bound for prediction, and a floor whose top is
		// `feet` minus the 5 mm a grounded capsule rests above walkable ground
		// (feet of a root at the origin by default), so `PredictLocalPlayerMove`
		// runs the same Luau `Step` a client does without the snap moving the
		// body. Nothing here is drawn, and no system steps.
		void BindController(float feet = -0.5f * engine::scene::CHARACTER_HEIGHT) {
			const float floorTop = feet - 0.005f;
			if (Controller != nullptr) return;
			engine::scene::InstallServices(World);
			World.SetResource(engine::script::SourceCache{});
			REQUIRE(engine::script::InstallDefaultPlayerScripts(World) != engine::ecs::NULL_ENTITY);
			engine::physics::PreparePhysicsWorld(World);
			const Entity floor = World.Create();
			World.Set(floor, Transform{CFrame(Vector3{0.0f, floorTop - 1.0f, 0.0f})});
			engine::scene::Collider ground;
			ground.Extent = Vector3{1000.0f, 1.0f, 1000.0f};
			World.Set(floor, ground);
			engine::physics::SyncBroadphase(World);
			// The replica's own client VM, which `BuildReplicatedWorld` made the
			// character controller's host: a second VM here would animate the
			// character's first tick and leave its tracks behind.
			Controller = engine::script::CharacterControllerOf(World);
			REQUIRE(Controller != nullptr);
		}

		Entity SpawnLocalCharacter() {
			BindController();
			const Entity player = World.Create();
			const Entity character = World.Create();
			const Entity root = Spawn();
			const Entity humanoid = World.Create();
			engine::scene::Collider capsule;
			capsule.Shape = engine::scene::ShapeKind::Capsule;
			capsule.Extent = Vector3{
				engine::scene::R6_CAPSULE_RADIUS,
				engine::scene::R6_CAPSULE_HALF_SEGMENT,
				engine::scene::R6_CAPSULE_RADIUS
			};
			World.Set(root, capsule);

			engine::scene::Humanoid control;
			control.RootPart = root;
			control.Grounded = true;
			World.Set(player, Possessing(character));
			World.Set(character, engine::scene::Character{root, humanoid});
			World.Set(humanoid, control);
			World.Set(root, engine::scene::Motion{});
			World.SetResource(engine::scene::LocalPlayer{player});
			return root;
		}

		Store World{"client.replica.test"};
		Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Controller;
	};
}

TEST_CASE("a replicated world is built with named, savable presentation resources", "[client][replication]") {
	Replica replica;
	REQUIRE(replica.World.Resource<DrawList>() != nullptr);
	REQUIRE(replica.World.Resource<SnapshotBuffer>() != nullptr);

	// And nothing that simulates. Everything in this world arrived.
	replica.Systems.RunPhases(replica.World, Phase::PreSimulation, Phase::PostSimulation);
	REQUIRE(replica.World.Resource<DrawList>()->Instances.empty());

	// It registers its own types before it uses them. `Components::Of<T>`
	// caches its answer per type per process and marks the name it minted as
	// automatic, so a resource reached for before registering is named the
	// compiler's way and aborts whichever world registers it explicitly next.
	// The explicit name, not the compiler's: a recording carries this string.
	const engine::ecs::ComponentId id = engine::ecs::Components::Of<DrawList>();
	REQUIRE(id.IsValid());
	CHECK(engine::ecs::Components::Describe(id).Name.Text() == "client.DrawList");

	// And so the world can be snapshotted, which is what the studio's Play
	// does and what its Stop restores from. `DrawList` and `SnapshotBuffer`
	// are both resources on every replica the studio holds.
	engine::core::ByteWriter writer;
	CHECK(replica.World.Save(writer));
}

TEST_CASE(
	"a local player is reset from authority and replays only unconfirmed moves",
	"[client][replication][prediction]"
) {
	Replica replica;
	const Entity root = replica.SpawnLocalCharacter();
	replica.World.SetFrame(static_cast<float>(1.0 / TICK_RATE), 0.0f);

	engine::game::MoveInput move;
	move.Direction = Vector3{1.0f, 0.0f, 0.0f};
	move.StepSeconds = GENERATE(0.0, 0.01, 0.03);
	const float replayStep =
		move.StepSeconds > 0 ? static_cast<float>(move.StepSeconds) : 1.0f / static_cast<float>(TICK_RATE);
	std::vector<engine::replication::Input> pending;
	pending.push_back({2, engine::game::EncodeMoveInput(move)});

	client::ReconcileLocalPlayerPrediction(replica.World, 1, pending);
	const auto *prediction = replica.World.Resource<client::LocalPlayerPrediction>();
	REQUIRE(prediction != nullptr);
	CHECK(prediction->Active);
	CHECK(prediction->Root == root);
	CHECK(prediction->Frame.Position.X == Approx(16.0f * replayStep));
	CHECK(replica.World.Resource<SnapshotBuffer>()->Predicted() == root);
	CHECK(replica.World.Get<Transform>(root)->Frame.Position.X == 0.0f);

	// The overlay, rather than a transform write into the authority's replica,
	// is what the draw collector sees.
	replica.Draw();
	CHECK(replica.Drawn() == Approx(16.0f * replayStep));

	// A prediction has already integrated its move. The stalled-snapshot
	// dead-reckoner applies only to ordinary replicated bodies, otherwise a
	// still-present authority velocity would advance this overlay again every
	// rendered frame.
	replica.Receive(1, root, 0.0f);
	replica.World.GetMutable<engine::scene::Motion>(root)->Linear = Vector3{60.0f, 0.0f, 0.0f};
	replica.DrawFrames(120);
	CHECK(replica.Drawn() == Approx(16.0f * replayStep));

	// A new authority tick owns the baseline. With no surviving inputs the old
	// local movement disappears instead of accumulating indefinitely.
	replica.World.GetMutable<Transform>(root)->Frame = CFrame(Vector3{4.0f, 0.0f, 0.0f});
	client::ReconcileLocalPlayerPrediction(replica.World, 2, {});
	prediction = replica.World.Resource<client::LocalPlayerPrediction>();
	REQUIRE(prediction != nullptr);
	CHECK(prediction->Frame.Position.X == 4.0f);

	client::PredictLocalPlayerMove(replica.World, move, static_cast<float>(1.0 / TICK_RATE));
	CHECK(prediction->Frame.Position.X == Approx(4.0f + 16.0f / static_cast<float>(TICK_RATE)));
	CHECK(replica.World.Get<Transform>(root)->Frame.Position.X == 4.0f);
}

TEST_CASE(
	"predicted body and its published drawn root share fractional tick movement",
	"[client][prediction][camera]"
) {
	Replica replica;
	auto &store = replica.World;
	const Entity root = replica.SpawnLocalCharacter();
	const auto player = store.Resource<engine::scene::LocalPlayer>()->Instance;
	const auto model = engine::scene::CharacterOf(store, player);
	const auto rig = *store.Get<engine::scene::Character>(model);
	const auto camera = client::AimReplicaViewer(store, CFrame{}, engine::scene::Camera{});
	const auto limb = replica.Spawn();
	store.Set(limb, engine::scene::CharacterLimb{.Root = root, .Offset = CFrame(Vector3{0, 2, 0})});
	store.Set(limb, Transform{CFrame(Vector3{0, 2, 0})});
	const int selection = GENERATE(0, 1, 2);
	const auto target = selection == 0 ? rig.Humanoid : selection == 1 ? root : limb;
	store.Set(camera, engine::scene::CameraSubject{.Target = target, .Automatic = false});
	client::ReconcileLocalPlayerPrediction(store, 1, {});
	const float tickSeconds = GENERATE(1.0f / 30, 1.0f / 60, 1.0f / 120);
	store.AdvanceTick(tickSeconds);
	auto *prediction = store.ResourceMutable<client::LocalPlayerPrediction>();
	prediction->Linear = {GENERATE(-16.0f, 0.0f, 16.0f), 0, 0};
	const auto baseline = prediction->Frame;
	const auto authority = store.Get<Transform>(root)->Frame;
	store.SetFrame(tickSeconds / 4, .25f);
	replica.Systems.RunPhases(store, Phase::PreRender, Phase::PreRender);
	// What the camera script follows through `GetRenderCFrame`, for every
	// way of naming the body.
	const auto drawnSubject = [&] {
		engine::core::CFrame frame;
		REQUIRE(engine::scene::RenderFrameOf(store, engine::scene::CameraSubjectRoot(store, camera), frame));
		return frame.Position;
	};
	const float bodyQuarter = replica.Drawn();
	const auto eyeQuarter = drawnSubject();
	store.SetFrame(tickSeconds / 2, .75f);
	replica.Systems.RunPhases(store, Phase::PreRender, Phase::PreRender);
	const float expectedStep = prediction->Linear.X * tickSeconds * .5f;
	CHECK(replica.Drawn() - bodyQuarter == Approx(expectedStep).margin(.00001));
	CHECK(drawnSubject().X - eyeQuarter.X == Approx(expectedStep).margin(.00001));
	CHECK(prediction->Frame.Position == baseline.Position);
	CHECK(prediction->AuthorityTick == 1);
	CHECK(store.Get<Transform>(root)->Frame.Position == authority.Position);
}

TEST_CASE("a client's own part in a joined world is read where it is drawn", "[client][replica][camera]") {
	Replica replica;
	auto &store = replica.World;
	const Entity part = replica.Spawn();
	// As `Instance.new("Part")` makes it: with a last tick nobody writes here.
	store.Set(part, engine::scene::PreviousTransform{});
	store.GetMutable<Transform>(part)->Frame = CFrame(Vector3{8, 0, 0});
	// Every world a client joins.
	store.SetAdoptOnly(true);
	for (const float alpha : {0.0f, 0.5f, 1.0f}) {
		INFO("alpha " << alpha);
		store.SetFrame(1.0f / 240.0f, alpha);
		replica.Systems.RunPhases(store, Phase::PreRender, Phase::PreRender);
		CFrame frame;
		REQUIRE(engine::scene::RenderFrameOf(store, part, frame));
		CHECK(frame.Position.X == Approx(replica.Drawn()));
	}
}

TEST_CASE("a character that is carried is not predicted until it is let go", "[client][prediction]") {
	Replica replica;
	auto &store = replica.World;
	const Entity root = replica.SpawnLocalCharacter();
	const auto predicting = [&](uint64_t tick) {
		client::ReconcileLocalPlayerPrediction(store, tick, {});
		return client::PresentedPlayerPrediction(store).has_value();
	};
	REQUIRE(predicting(1));
	store.Set(root, engine::scene::CharacterHold{});
	CHECK_FALSE(predicting(2));
	client::PredictLocalPlayerMove(store, {.Direction = {1, 0, 0}}, 1.0f / 60);
	CHECK_FALSE(client::PresentedPlayerPrediction(store).has_value());
	store.Remove<engine::scene::CharacterHold>(root);
	CHECK(predicting(3));
}

TEST_CASE("prediction correction shares one bounded body and drawn root", "[client][prediction][camera]") {
	Replica replica;
	auto &store = replica.World;
	CHECK_FALSE(client::PresentedPlayerPrediction(store));
	const Entity root = replica.SpawnLocalCharacter();
	const auto player = store.Resource<engine::scene::LocalPlayer>()->Instance;
	const auto rig = *store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, player));
	const auto camera = client::AimReplicaViewer(store, CFrame{}, engine::scene::Camera{});
	store.Set(camera, engine::scene::CameraSubject{.Target = rig.Humanoid, .Automatic = false});
	constexpr float step = 1.f / 60;
	client::ReconcileLocalPlayerPrediction(store, 1, {});
	const int initialSteps = GENERATE(1, 6);
	for (int tick = 0; tick < initialSteps; ++tick)
		client::PredictLocalPlayerMove(store, {{1, 0, 0}, false}, step);
	store.SetFrame(step, 0);
	replica.Systems.RunPhases(store, Phase::PreRender, Phase::PreRender);
	const float before = replica.Drawn();
	// The drawn root the camera script follows.
	const auto drawnX = [&] {
		engine::core::CFrame frame;
		REQUIRE(engine::scene::RenderFrameOf(store, engine::scene::CameraSubjectRoot(store, camera), frame));
		return frame.Position.X;
	};
	const float eye = drawnX();
	client::ReconcileLocalPlayerPrediction(store, 2, {});
	CHECK(store.Resource<client::LocalPlayerPrediction>()->Frame.Position.X == Approx(0));
	CHECK(client::PresentedPlayerPrediction(store)->Position.X == Approx(before));
	client::PredictLocalPlayerMove(store, {{1, 0, 0}, false}, step);
	replica.Systems.RunPhases(store, Phase::PreRender, Phase::PreRender);
	const float movement = replica.Drawn() - before;
	CHECK(movement >= 16 * step * .49f);
	CHECK(drawnX() - eye == Approx(movement));
	CHECK(replica.Drawn() == Approx(client::PresentedPlayerPrediction(store)->Position.X));
	CHECK(store.Get<Transform>(root)->Frame.Position.X == Approx(0));

	const float priorCorrection = client::PresentedPlayerPrediction(store)->Position.X;
	store.Set(root, Transform{CFrame(Vector3{-.1f, 0, 0})});
	client::ReconcileLocalPlayerPrediction(store, 3, {});
	CHECK(client::PresentedPlayerPrediction(store)->Position.X == Approx(priorCorrection));
	client::PredictLocalPlayerMove(store, {{}, false}, step);
	store.SetFrame(store.Resource<client::LocalPlayerPrediction>()->CorrectionSeconds * .5f, 0);
	replica.Systems.RunPhases(store, Phase::PreRender, Phase::PreRender);
	const float remaining = store.Resource<client::LocalPlayerPrediction>()->CorrectionSeconds;
	client::ReconcileLocalPlayerPrediction(store, 4, {});
	CHECK(store.Resource<client::LocalPlayerPrediction>()->CorrectionSeconds == remaining);
	store.SetFrame(remaining + .01f, 0);
	replica.Systems.RunPhases(store, Phase::PreRender, Phase::PreRender);
	CHECK(replica.Drawn() == Approx(-.1f));
	CHECK(store.Resource<client::LocalPlayerPrediction>()->CorrectionSeconds == 0);
	CHECK(store.Resource<client::LocalPlayerPrediction>()->PositionCorrection == Vector3::Zero);
	CHECK(store.Resource<client::LocalPlayerPrediction>()->AuthorityTick == 4);
	store.ResourceMutable<client::LocalPlayerPrediction>()->Frame.Position.X = 1000;
	client::ReconcileLocalPlayerPrediction(store, 5, {});
	CHECK(client::PresentedPlayerPrediction(store)->Position.X == Approx(-.1f));
	CHECK(store.Resource<client::LocalPlayerPrediction>()->CorrectionSeconds == 0);
}

TEST_CASE(
	"a correction ends while each published pose is a rounding off", "[client][replication][prediction]"
) {
	Replica replica;
	auto &store = replica.World;
	const Entity root = replica.SpawnLocalCharacter();
	constexpr float step = 1.f / 240;
	constexpr float rounding = engine::scene::WIRE_POSITION_ERROR_METRES * .9f;
	uint64_t tick = 0;
	client::ReconcileLocalPlayerPrediction(store, ++tick, {});

	// A real misprediction is still taken, and drawn as a blend.
	store.Set(root, Transform{CFrame(Vector3{0, 1, 0})});
	client::ReconcileLocalPlayerPrediction(store, ++tick, {});
	const auto *prediction = store.Resource<client::LocalPlayerPrediction>();
	REQUIRE(prediction->Frame.Position.Y == Approx(1));
	REQUIRE(prediction->CorrectionSeconds > 0);

	// The step of each tick lifts the character by what the pose was rounded.
	for (int frame = 0; frame < 120; ++frame) {
		store.ResourceMutable<client::LocalPlayerPrediction>()->Frame.Position.Y = 1 + rounding;
		client::ReconcileLocalPlayerPrediction(store, ++tick, {});
		store.SetFrame(step, 0);
		replica.Systems.RunPhases(store, Phase::PreRender, Phase::PreRender);
	}
	CHECK(prediction->CorrectionSeconds == 0);
	CHECK(prediction->PositionCorrection == Vector3::Zero);
	CHECK(prediction->Frame.Position.Y == Approx(1 + rounding));

	// Past the rounding the published pose is right.
	store.ResourceMutable<client::LocalPlayerPrediction>()->Frame.Position.Y = 1 + rounding * 1.3f;
	client::ReconcileLocalPlayerPrediction(store, ++tick, {});
	CHECK(prediction->Frame.Position.Y == Approx(1));
}

TEST_CASE("replica fallback keeps edited camera settings until a handoff", "[client][camera]") {
	Replica replica;
	auto &store = replica.World;
	const auto *active = store.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	CHECK(Store::IsPredicted(active->Entity));
	CHECK(store.ParentOf(active->Entity) == engine::scene::WorkspaceOf(store));
	const Entity camera = client::AimReplicaViewer(store, CFrame{}, engine::scene::Camera{});
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	CHECK(Store::IsPredicted(camera));
	auto edited = *store.Get<engine::scene::Camera>(camera);
	edited.FieldOfViewRadians = 0.7f;
	edited.ImageWidth = 640;
	store.Set(camera, edited);

	CHECK(client::AimReplicaViewer(store, CFrame(Vector3{2, 3, 4}), {}) == camera);
	CHECK(store.Get<engine::scene::Camera>(camera)->FieldOfViewRadians == 0.7f);
	CHECK(store.Get<engine::scene::Camera>(camera)->ImageWidth == 640);
	CHECK(store.Get<Transform>(camera)->Frame.Position == Vector3{2, 3, 4});

	engine::scene::Camera arrival = edited;
	arrival.ImageWidth = 320;
	CHECK(client::AimReplicaViewer(store, CFrame{}, arrival, true) == camera);
	CHECK(store.Get<engine::scene::Camera>(camera)->ImageWidth == 320);
}

TEST_CASE("replica presentation preserves a cleared current camera", "[client][camera]") {
	Replica replica;
	auto &store = replica.World;
	const auto *active = store.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	const Entity original = active->Entity;
	REQUIRE(store.Alive(original));
	store.SetResource(engine::scene::ActiveCamera{engine::ecs::NULL_ENTITY});
	for (int frame = 0; frame < 2; ++frame) {
		CHECK(client::AimReplicaViewer(store, CFrame{}, engine::scene::Camera{}) == engine::ecs::NULL_ENTITY);
		CHECK(store.Resource<engine::scene::ActiveCamera>()->Entity == engine::ecs::NULL_ENTITY);
	}
	CHECK(store.Alive(original));
	size_t count = 0;
	store.Each<const engine::scene::Camera>([&](Entity, const auto &) { ++count; });
	CHECK(count == 1);
}

TEST_CASE(
	"local prediction publishes the drawn root and leaves the camera to its script",
	"[client][prediction][camera]"
) {
	Replica replica;
	auto &store = replica.World;
	const auto root = replica.SpawnLocalCharacter();
	const auto player = store.Resource<engine::scene::LocalPlayer>()->Instance;
	const auto rig = *store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, player));
	const auto other = replica.Spawn();
	store.Set(other, Transform{CFrame(Vector3{20, 0, 0})});
	const auto camera = client::AimReplicaViewer(store, CFrame(Vector3{10, 15, 25}), engine::scene::Camera{});
	const int selection = GENERATE(0, 1, 2);
	INFO("camera selection " << selection);
	const auto target = selection == 0 ? rig.Humanoid : selection == 2 ? other : engine::ecs::NULL_ENTITY;
	store.Set(camera, engine::scene::CameraSubject{.Target = target, .Automatic = selection == 3});
	client::ReconcileLocalPlayerPrediction(store, 1, {});
	auto *prediction = store.ResourceMutable<client::LocalPlayerPrediction>();
	prediction->Frame = CFrame(Vector3{4, 0, 0});
	prediction->Linear = {16, 0, 0};
	prediction->Active = false;
	store.SetFrame(FRAME_SECONDS, .75f);
	replica.Systems.RunPhases(store, Phase::PreRender, Phase::PreRender);
	const auto expected = store.Get<Transform>(camera)->Frame;
	prediction->Active = true;
	for (int frame = 0; frame < 2; ++frame) {
		engine::scene::Camera fallbackLens;
		fallbackLens.FarPlane = 100;
		CHECK(client::AimReplicaViewer(store, CFrame(Vector3{99, 99, 99}), fallbackLens) == camera);
		CHECK(store.Get<engine::scene::Camera>(camera)->FarPlane == engine::scene::Camera{}.FarPlane);
		replica.Systems.RunPhases(store, Phase::PreRender, Phase::PreRender);
		CHECK(store.Get<Transform>(camera)->Frame.Position == expected.Position);
		CHECK(store.Get<engine::scene::CameraSubject>(camera)->Target == target);
		// What the camera script reads through `GetRenderCFrame`.
		const auto *drawn = store.Resource<engine::scene::RenderPose>();
		REQUIRE(drawn != nullptr);
		CHECK(drawn->Root == root);
		CHECK(drawn->Frame.Position.X > 4.0f);
	}
	CHECK(store.Get<Transform>(root)->Frame.Position.X == 0);
}

TEST_CASE(
	"client prediction follows the selected character and leaves every authority rig untouched",
	"[client][prediction][character]"
) {
	Replica replica;
	auto &store = replica.World;
	const Entity localRoot = replica.SpawnLocalCharacter();
	const Entity localPlayer = store.Resource<engine::scene::LocalPlayer>()->Instance;
	// Use the same complete character shape the authority delivers. A partial
	// synthetic rig would exercise only this test fixture's omissions.
	const Entity remoteRoot = replica.SpawnLocalCharacter();
	const Entity remotePlayer = store.Resource<engine::scene::LocalPlayer>()->Instance;
	store.SetResource(engine::scene::LocalPlayer{localPlayer});
	store.Set(remoteRoot, Transform{CFrame(Vector3{40, 0, 0})});

	engine::game::MoveInput move;
	move.Direction = {1, 0, 0};
	move.StepSeconds = 1.0 / TICK_RATE;
	const std::vector<engine::replication::Input> pending{{2, engine::game::EncodeMoveInput(move)}};
	client::ReconcileLocalPlayerPrediction(store, 1, pending);
	const auto *prediction = store.Resource<client::LocalPlayerPrediction>();
	REQUIRE(prediction != nullptr);
	CHECK(prediction->Active);
	CHECK(prediction->Player == localPlayer);
	CHECK(prediction->Root == localRoot);
	CHECK(prediction->Frame.Position.X > 0.0f);
	CHECK(store.Get<Transform>(localRoot)->Frame.Position == Vector3::Zero);
	CHECK(store.Get<Transform>(remoteRoot)->Frame.Position.X == 40.0f);

	// Ownership changes at the client boundary. Reconciliation must discard the
	// old overlay instead of moving an authority row that now belongs to another player.
	store.SetResource(engine::scene::LocalPlayer{remotePlayer});
	client::ReconcileLocalPlayerPrediction(store, 2, {});
	prediction = store.Resource<client::LocalPlayerPrediction>();
	REQUIRE(prediction != nullptr);
	CHECK(prediction->Active);
	CHECK(prediction->Player == remotePlayer);
	CHECK(prediction->Root == remoteRoot);
	CHECK(prediction->Frame.Position.X == 40.0f);
	CHECK(store.Get<Transform>(localRoot)->Frame.Position == Vector3::Zero);
	CHECK(store.Get<Transform>(remoteRoot)->Frame.Position.X == 40.0f);

	store.SetResource(engine::scene::LocalPlayer{});
	client::ReconcileLocalPlayerPrediction(store, 3, {});
	CHECK_FALSE(store.Resource<client::LocalPlayerPrediction>()->Active);
}

TEST_CASE(
	"client character presentation draws the local overlay without changing remote bodies",
	"[client][prediction][character][presentation]"
) {
	Replica replica;
	auto &store = replica.World;
	const Entity localRoot = replica.SpawnLocalCharacter();
	const Entity remoteRoot = replica.Spawn();
	store.Set(remoteRoot, Transform{CFrame(Vector3{30, 0, 0})});

	engine::game::MoveInput move;
	move.Direction = {1, 0, 0};
	move.StepSeconds = 1.0 / TICK_RATE;
	const std::vector<engine::replication::Input> pending{{2, engine::game::EncodeMoveInput(move)}};
	client::ReconcileLocalPlayerPrediction(store, 1, pending);
	const auto firstPresented = client::PresentedPlayerPrediction(store);
	REQUIRE(firstPresented);
	replica.Draw();
	const auto drawnPosition = [&](Entity entity) {
		const auto &instances = replica.Instances();
		const auto found = std::find_if(instances.begin(), instances.end(), [entity](const auto &instance) {
			return instance.Source == entity.Id;
		});
		REQUIRE(found != instances.end());
		return found->Frame.Position.X;
	};
	CHECK(drawnPosition(localRoot) == Approx(firstPresented->Position.X));
	CHECK(drawnPosition(remoteRoot) == Approx(30.0f));

	client::PredictLocalPlayerMove(store, move, static_cast<float>(move.StepSeconds));
	const auto secondPresented = client::PresentedPlayerPrediction(store);
	REQUIRE(secondPresented);
	CHECK(secondPresented->Position.X > firstPresented->Position.X);
	replica.Draw();
	CHECK(drawnPosition(localRoot) == Approx(secondPresented->Position.X));
	CHECK(drawnPosition(remoteRoot) == Approx(30.0f));
	CHECK(store.Get<Transform>(localRoot)->Frame.Position == Vector3::Zero);
	CHECK(store.Get<Transform>(remoteRoot)->Frame.Position.X == 30.0f);
}

TEST_CASE("what is drawn is interpolated between two received ticks", "[client][replication]") {
	Replica replica;
	const Entity entity = replica.Spawn();

	for (uint64_t tick = 1; tick <= 12; tick++) {
		replica.Receive(tick, entity, static_cast<float>(tick));
		for (int frame = 0; frame < FRAMES_PER_TICK; frame++) {
			replica.Draw();
		}
	}

	// Four frames per tick, and the drawn position moves on every one of them
	// by a quarter of a tick. This is the assertion that the judder is gone.
	float previous = replica.Drawn();
	for (uint64_t tick = 13; tick <= 20; tick++) {
		replica.Receive(tick, entity, static_cast<float>(tick));
		for (int frame = 0; frame < FRAMES_PER_TICK; frame++) {
			replica.Draw();
			const float drawn = replica.Drawn();
			REQUIRE(drawn - previous == Approx(1.0f / FRAMES_PER_TICK).margin(0.01));
			previous = drawn;
		}
	}
}

TEST_CASE("a body this client steps is drawn from its step, with its driver on it", "[client][replication]") {
	Replica replica;
	auto &store = replica.World;
	const Entity root = replica.SpawnLocalCharacter();
	const Entity player = store.Resource<engine::scene::LocalPlayer>()->Instance;
	const Entity humanoid =
		store.Get<engine::scene::Character>(store.Get<engine::scene::PlayerCharacters>(player)->Active)
			->Humanoid;
	const Entity mine = store.CreateInstance(engine::scene::PartClass(), "Car");
	REQUIRE(store.SetParent(mine, engine::scene::WorkspaceOf(store)));
	const Entity theirs = replica.Spawn();
	store.Set(mine, engine::scene::NetworkOwner{player});
	store.SetResource(engine::physics::OwnedStep{.Player = player, .Bodies = {mine}});
	store.Set(theirs, engine::scene::NetworkOwner{store.Create()});
	const auto drawn = [&](Entity entity) {
		const auto &instances = replica.Instances();
		const auto found = std::find_if(instances.begin(), instances.end(), [entity](const auto &instance) {
			return instance.Source == entity.Id;
		});
		REQUIRE(found != instances.end());
		return found->Frame.Position;
	};
	const auto receive = [&](uint64_t tick) {
		for (const Entity body : {mine, theirs})
			store.GetMutable<Transform>(body)->Frame = CFrame(Vector3{static_cast<float>(tick), 0, 0});
		client::RecordReplicatedTick(store, tick);
		replica.DrawFrames(FRAMES_PER_TICK);
	};
	for (uint64_t tick = 1; tick <= 12; tick++)
		receive(tick);
	// Somebody else's body trails by the interpolation delay; this one does not.
	CHECK(drawn(theirs).X < 12.0f);
	CHECK(drawn(mine).X == Approx(12.0f));

	// A driver seated on it goes where the step put the seat, not where the
	// authority last had the character.
	const Entity seat = store.CreateInstance(engine::scene::AttachmentClass(), "Seat");
	store.Set(seat, engine::scene::Attachment{CFrame(Vector3{0, 1, 0}), {}});
	store.Set(seat, engine::scene::Seat{.Occupant = humanoid});
	REQUIRE(store.SetParent(seat, mine));
	store.Set(root, engine::scene::CharacterHold{.By = seat, .Humanoid = humanoid});
	client::ReconcileLocalPlayerPrediction(store, 12, {});
	receive(13);
	const Vector3 sitting = engine::scene::SeatedFrame(store, seat).Position;
	CHECK(sitting.X == Approx(13.0f));
	CHECK((drawn(root) - sitting).Magnitude() < 0.001f);
	const auto *pose = store.Resource<engine::scene::RenderPose>();
	REQUIRE(pose != nullptr);
	CHECK(pose->Root == root);
	CHECK((pose->Frame.Position - sitting).Magnitude() < 0.001f);
}

TEST_CASE(
	"a replicated portal crossing interpolates in its destination chart", "[client][replication][portal]"
) {
	Replica replica;
	const Entity entity = replica.Spawn();

	// The body has no transit state before its first crossing. The authority
	// creates it while moving the body through a portal one hundred metres away.
	// The two visual endpoints are adjacent after that chart transition, despite
	// their raw world positions not being.
	for (uint64_t tick = 1; tick <= 12; ++tick) {
		replica.Receive(tick, entity, static_cast<float>(tick));
		replica.DrawFrames(FRAMES_PER_TICK);
	}

	replica.World.Set(
		entity, engine::scene::PortalTransit{.Frame = CFrame(Vector3{100.0f, 0.0f, 0.0f}), .Serial = 1}
	);
	const Entity limb = replica.Spawn();
	replica.World.Set(limb, engine::scene::CharacterLimb{.Root = entity, .Offset = CFrame(Vector3{2, 0, 0})});
	replica.Receive(13, entity, 113.0f);

	auto *buffer = replica.World.ResourceMutable<SnapshotBuffer>();
	REQUIRE(buffer != nullptr);
	while (buffer->RenderTick() < 12.5) {
		replica.Draw();
	}

	// A raw blend would put this at about 62.5, visibly racing through the
	// space between mouths. Mapping tick 12 through the new chart keeps it
	// alongside tick 13 at the exit.
	CHECK(replica.Drawn() > 112.0f);
	CHECK(replica.Drawn() < 113.0f);
	const auto &instances = replica.Instances();
	const auto drawnLimb = std::find_if(instances.begin(), instances.end(), [limb](const auto &instance) {
		return instance.Source == limb.Id;
	});
	REQUIRE(drawnLimb != instances.end());
	CHECK(drawnLimb->Frame.Position.X == Approx(replica.Drawn() + 2.0f));
}

TEST_CASE("nothing interpolated reaches the store", "[client][replication]") {
	// **The negative test, and the one that matters.** The interpolated pose
	// exists for exactly as long as it takes to become a `DrawInstance`. A
	// `Transform` carrying it would be a component written at the frame rate in
	// a world whose whole premise is that this process derives nothing.
	Replica replica;
	const Entity entity = replica.Spawn();

	const uint64_t tickBefore = replica.World.Time().Tick;

	for (uint64_t tick = 1; tick <= 16; tick++) {
		replica.Receive(tick, entity, static_cast<float>(tick));
		for (int frame = 0; frame < FRAMES_PER_TICK; frame++) {
			replica.Draw();

			// The row still holds exactly what the server last said, to the
			// bit - not the interpolated value, and not something rounded
			// through it.
			REQUIRE(replica.World.Get<Transform>(entity)->Frame.Position.X == static_cast<float>(tick));
		}
	}

	// And the drawn position is genuinely a different number, or the check
	// above would pass because nothing is interpolating at all.
	REQUIRE(replica.Drawn() != Approx(16.0f));
	REQUIRE(replica.Drawn() < 16.0f);

	// The world's own clock did not move either. `PreRender` sets the frame
	// fields and a tick sets the rest; a presentation pass that advanced the
	// tick would be this process simulating.
	REQUIRE(replica.World.Time().Tick == tickBefore);

	// No `PreviousTransform` was invented on the way, which is the fix the
	// deferred entry exists to rule out: it interpolates between whichever two
	// packets happened to land rather than between two ticks.
	REQUIRE_FALSE(replica.World.Has<engine::scene::PreviousTransform>(entity));
}

TEST_CASE("an entity with no buffered pose is drawn where it is", "[client][replication]") {
	// A row that arrived in a structural message this frame has no history yet,
	// and the honest thing to draw is the only pose there is. The alternative -
	// not drawing it - is a hole in the frame.
	Replica replica;
	const Entity entity = replica.Spawn();
	replica.World.GetMutable<Transform>(entity)->Frame = CFrame(Vector3{42.0f, 0.0f, 0.0f});

	replica.Draw();

	REQUIRE(replica.World.Resource<DrawList>()->Instances.size() == 1);
	REQUIRE(replica.Drawn() == Approx(42.0f));
}

TEST_CASE("nothing is buffered before the join", "[client][replication]") {
	// **Tick zero is not a tick.** It is what `Connector::Applied` reads for
	// every poll before the joining snapshot has landed, and there is no state
	// behind it - the world is empty and the rows it names do not exist yet.
	// Recording it would start the render clock at a tick that never happened,
	// and the first real tick of a server that has been up for a while would
	// then look like a pause of however long that was.
	Replica replica;
	const Entity entity = replica.Spawn();

	auto *buffer = replica.World.ResourceMutable<SnapshotBuffer>();
	REQUIRE(buffer != nullptr);

	for (int poll = 0; poll < 10; poll++) {
		replica.Receive(0, entity, 5.0f);
		replica.Draw();
	}
	REQUIRE(buffer->Stats().Ticks == 0);
	REQUIRE(buffer->Newest() == 0);
	REQUIRE_FALSE(buffer->Holds(0));

	// Drawn all the same, at the pose it holds. A client that showed nothing
	// until it had two ticks would flicker into existence a frame late.
	REQUIRE(replica.Drawn() == Approx(5.0f));

	// The join lands, and from there every poll of that frame finds the same
	// applied tick.
	for (int poll = 0; poll < 10; poll++) {
		replica.Receive(7, entity, 7.0f);
	}
	REQUIRE(buffer->Stats().Ticks == 1);
	REQUIRE(buffer->Newest() == 7);
}

// **A replica draws what a part *looks like*, not only where it is.**
//
// `CollectReplicated` builds a `DrawInstance` field by field, and for three
// releases it copied the first five and stopped - so `Transparency`, `Surface`
// and later `CastShadow` arrived over the wire, sat correctly in the store, and
// were dropped on the way to the renderer. A glass pane replicated as solid and
// a mirror replicated as a plain part, while every property panel and every
// script that inspected them said the values were right.
//
// That is the same class of loss as a serialiser forgetting a field, arriving
// through a different door, and it is why this asserts every field rather than
// the one that was last found missing.
TEST_CASE("a replica draws every field of what it was sent", "[client][replication]") {
	Replica replica;

	Visual sent;
	sent.Tint = engine::core::Color3{0.25f, 0.5f, 0.75f};
	sent.Mesh = engine::core::Name("replicated_test.Mesh");
	sent.Transparency = 0.5f;
	sent.Surface = 1;
	sent.CastShadow = false;

	replica.SpawnLooking(sent);
	// Test the copy itself without surface-camera aiming replacing its slot.
	replica.World.RemoveResource<engine::scene::ActiveCamera>();
	replica.Draw();

	REQUIRE(replica.Instances().size() == 1);
	const engine::scene::DrawInstance &drawn = replica.Instances()[0];

	CHECK(drawn.Tint.R == Approx(sent.Tint.R));
	CHECK(drawn.Tint.G == Approx(sent.Tint.G));
	CHECK(drawn.Tint.B == Approx(sent.Tint.B));
	CHECK(drawn.Mesh == sent.Mesh);
	CHECK(drawn.Transparency == Approx(sent.Transparency));
	CHECK(drawn.Surface == sent.Surface);
	CHECK_FALSE(drawn.CastShadow);

	// **The two v0.9 added, and their defaults are the ones that matter here.**
	// This entity was spawned without either component - which is exactly a
	// server that has not been taught to send them - so the draw instance must
	// come out with an invalid texture and no tags rather than with whatever the
	// last row happened to hold.
	CHECK_FALSE(drawn.Texture.IsValid());
	CHECK(drawn.TagMask == 0);
	CHECK(drawn.Alpha == engine::scene::AlphaMode::Opaque);
}

TEST_CASE("a replica draws the surface appearance and tags it was sent", "[client][replication]") {
	// The other half of the case above: an authority that *does* send them.
	// Without this the imported meshes v0.9 added arrive on a replica with a
	// mesh name and no texture name, which is half a model and reads as a
	// broken texture path rather than as a component nobody sent.
	Replica replica;

	Visual sent;
	sent.Mesh = engine::core::Name("replicated_test.Fox");

	SurfaceAppearance appearance;
	appearance.ColourMap = engine::core::Name("replicated_test.FoxTexture");
	appearance.Mode = engine::scene::AlphaMode::Transparency;
	appearance.AlphaCutoff = 0.4f;

	replica.SpawnSurfaced(sent, appearance, 0b101);
	replica.Draw();

	REQUIRE(replica.Instances().size() == 1);
	const engine::scene::DrawInstance &drawn = replica.Instances()[0];

	CHECK(drawn.Mesh == sent.Mesh);
	CHECK(drawn.Texture == appearance.ColourMap);
	CHECK(drawn.Alpha == engine::scene::AlphaMode::Transparency);

	// **The mask crosses and the names do not.** A `TagTable` is a resource and
	// resources have no wire form, so a replica cannot say what bit one is -
	// but a surface camera's filter and this mask both came from one authority,
	// so comparing them is still meaningful.
	CHECK(drawn.TagMask == 0b101);
}

// `Visible` rides inside `Visual`, so this process genuinely was told, and a
// hidden part must not be drawn. A replica does not use `scene::Rendered`; it
// honours `Visible` here and leaves storage out through `scene::OutsideWorld`
// (the case below).
TEST_CASE("a replica does not draw a part that is invisible or fully transparent", "[client][replication]") {
	Replica replica;

	replica.Spawn();

	Visual hidden;
	hidden.Visible = false;
	replica.SpawnLooking(hidden);

	Visual authored;
	authored.Transparency = 1.0f;
	replica.SpawnLooking(authored);

	const Entity locallyHidden = replica.Spawn();
	replica.World.Set(locallyHidden, engine::scene::LocalTransparency{1.0f});

	replica.Draw();
	CHECK(replica.Instances().size() == 1);
}

// The authority sends shared storage too, and a Roblox game keeps template rigs
// and models in `ReplicatedStorage` and `Lighting`. Only Workspace is drawn.
TEST_CASE("a replica draws only what is under Workspace", "[client][replication]") {
	Replica replica;
	Store &world = replica.World;
	const Entity workspace = engine::scene::InstallServices(world);
	REQUIRE(workspace != engine::ecs::NULL_ENTITY);

	const Entity drawn = engine::scene::MakePart(world, engine::scene::PartDesc{});
	REQUIRE(world.SetParent(drawn, workspace));
	std::vector<Entity> stored;
	for (const char *name : {"ReplicatedStorage", "Lighting"}) {
		const Entity service =
			engine::scene::ServiceOf(world, engine::ecs::Classes::Find(engine::core::Name(name)));
		REQUIRE(service != engine::ecs::NULL_ENTITY);
		const Entity part = engine::scene::MakePart(world, engine::scene::PartDesc{});
		REQUIRE(world.SetParent(part, service));
		stored.push_back(part);
	}

	replica.Draw();
	REQUIRE(replica.Instances().size() == 1);
	CHECK(replica.Instances()[0].Source == drawn.Id);

	// A template parented into Workspace is drawn on the next frame.
	REQUIRE(world.SetParent(stored[0], workspace));
	replica.Draw();
	CHECK(replica.Instances().size() == 2);
}

// --- dead reckoning, D00015(c) -----------------------------------------------

// **`replication` measures the guess and this file decides who gets one.** The
// buffer knows how long it has been unable to interpolate; only a caller with
// components in front of it knows which rows carry a velocity the authority
// sent and which carry a `NetworkOwner` saying somebody else already simulates
// them. Everything below is that decision, asserted as positions.

namespace {
	// A steady one metre per second, which is slow enough that a body's own
	// half-extent never bounds the guess before the horizon does. The fast case
	// has a test of its own.
	constexpr float WALKING_METRES_PER_SECOND = 1.0f;

	// Ticks received before anything is measured, and where the last of them
	// puts a body moving at `WALKING_METRES_PER_SECOND`.
	constexpr uint64_t WARM_TICKS = 12;
	constexpr float WARM_METRES =
		WALKING_METRES_PER_SECOND * static_cast<float>(WARM_TICKS) / static_cast<float>(TICK_RATE);
}

TEST_CASE("a body nobody owns is dead-reckoned toward the authority", "[client][replication]") {
	Replica replica;
	const Entity entity = replica.SpawnMoving(WALKING_METRES_PER_SECOND);

	for (uint64_t tick = 1; tick <= WARM_TICKS; tick++) {
		replica.ReceiveMoving(tick, entity, WALKING_METRES_PER_SECOND);
		replica.DrawFrames(FRAMES_PER_TICK);
	}

	// A second of silence. The authority did not stop moving during it.
	constexpr float SILENT_SECONDS = 1.0f;
	replica.DrawFrames(static_cast<int>(SILENT_SECONDS * TICK_RATE * FRAMES_PER_TICK));

	const float frozen = replica.World.Get<Transform>(entity)->Frame.Position.X;
	const float authority = frozen + WALKING_METRES_PER_SECOND * SILENT_SECONDS;
	const float drawn = replica.Drawn();

	// **The measurement this case exists for.** Frozen is where D00010 leaves
	// it; the guess is a quarter of a second of the velocity the server sent,
	// and a quarter of a second of the right answer is closer than none of it.
	CHECK(frozen == Approx(WARM_METRES));
	CHECK(drawn > frozen);
	CHECK(drawn <= authority);
	CHECK(std::abs(drawn - authority) < std::abs(frozen - authority));

	// And nothing it produced reached a row. The audit hashes what a replica
	// holds, so a guess written back would be reported as disagreeing with the
	// authority on every sweep.
	CHECK(replica.World.Get<Transform>(entity)->Frame.Position.X == Approx(WARM_METRES));
}

TEST_CASE(
	"a body somebody owns, or with no velocity, is frozen rather than guessed at", "[client][replication]"
) {
	// **Extrapolate what nobody owns.** Under v0.13 ownership an owned body is
	// simulated by its owner authoritatively, so there is nothing arriving for a
	// guess to be reconciled against - guessing as well simulates it twice, with
	// the wrong one being whichever the local machine happens not to own. A
	// body with no velocity has no function to evaluate, so the freeze stands.
	Replica replica;
	const Entity owned = replica.SpawnMoving(WALKING_METRES_PER_SECOND);
	const Entity still = replica.Spawn();

	// A `Player` handle is all this needs to be: the rule is the presence of the
	// component, not who it names.
	replica.World.Set<engine::scene::NetworkOwner>(
		owned, engine::scene::NetworkOwner{replica.World.Create()}
	);

	for (uint64_t tick = 1; tick <= WARM_TICKS; tick++) {
		// Both rows are written before the tick is recorded once, as one
		// arriving message would.
		const float x = WALKING_METRES_PER_SECOND * static_cast<float>(tick) / static_cast<float>(TICK_RATE);
		replica.World.GetMutable<Transform>(still)->Frame = CFrame(Vector3{x, 0.0f, 0.0f});
		replica.ReceiveMoving(tick, owned, WALKING_METRES_PER_SECOND);
		replica.DrawFrames(FRAMES_PER_TICK);
	}
	replica.DrawFrames(static_cast<int>(TICK_RATE * FRAMES_PER_TICK));

	// D00010's answer, unchanged, for the set this decision deliberately does
	// not cover.
	CHECK_FALSE(replica.World.Has<engine::scene::Motion>(still));
	CHECK(replica.Drawn(0) == Approx(WARM_METRES));
	CHECK(replica.Drawn(1) == Approx(WARM_METRES));
}

TEST_CASE("the wire's horizon stops the guess", "[client][replication]") {
	// Past a quarter of a second the integrated error exceeds the error in the
	// pose it was integrated from, so the guess stops growing and the world
	// holds where the guess left it.
	Replica replica;
	const Entity entity = replica.SpawnMoving(WALKING_METRES_PER_SECOND);

	for (uint64_t tick = 1; tick <= WARM_TICKS; tick++) {
		replica.ReceiveMoving(tick, entity, WALKING_METRES_PER_SECOND);
		replica.DrawFrames(FRAMES_PER_TICK);
	}

	replica.DrawFrames(static_cast<int>(TICK_RATE * FRAMES_PER_TICK));
	const float atOneSecond = replica.Drawn();

	// Four more seconds of silence buy nothing.
	replica.DrawFrames(static_cast<int>(4.0 * TICK_RATE * FRAMES_PER_TICK));
	const float atFiveSeconds = replica.Drawn();

	const float horizonMetres =
		WALKING_METRES_PER_SECOND * static_cast<float>(InterpolationSettings{}.ExtrapolateSeconds);
	CHECK(atOneSecond == Approx(WARM_METRES + horizonMetres).margin(0.01));
	CHECK(atFiveSeconds == Approx(atOneSecond).margin(1e-5));

	// **Rule 6.** The horizon is the wire's number and not this module's:
	// `replication` links no simulation module and may not see the grid it is
	// derived from, so the number is stated in two places and this is the
	// check the build cannot make.
	CHECK(
		InterpolationSettings{}.ExtrapolateSeconds ==
		static_cast<double>(engine::scene::WIRE_DEAD_RECKON_SECONDS)
	);
}

TEST_CASE("a body is never carried further than its own size", "[client][replication]") {
	// **The bound that stands in for the collision nothing here runs.** At a
	// body length the worst an unrun contact can cost is an overlap with
	// something it was already touching; unbounded it is a crate metres inside a
	// wall, which is worse than the freeze it replaced.
	//
	// Twenty metres a second against a half-metre half-extent: the horizon
	// would carry it five metres and this stops it at a half.
	constexpr float FAST_METRES_PER_SECOND = 20.0f;
	Replica replica;
	const Entity entity = replica.SpawnMoving(FAST_METRES_PER_SECOND);

	for (uint64_t tick = 1; tick <= WARM_TICKS; tick++) {
		replica.ReceiveMoving(tick, entity, FAST_METRES_PER_SECOND);
		replica.DrawFrames(FRAMES_PER_TICK);
	}
	replica.DrawFrames(static_cast<int>(TICK_RATE * FRAMES_PER_TICK));

	const float frozen = replica.World.Get<Transform>(entity)->Frame.Position.X;
	const float halfExtent = replica.World.Get<Bounds>(entity)->HalfExtent.X;

	CHECK(replica.Drawn() > frozen);
	CHECK(replica.Drawn() == Approx(frozen + halfExtent).margin(1e-4));
}

TEST_CASE("the guess is unwound rather than snapped away", "[client][replication]") {
	// **The correction decision, asserted as the artefact it exists to avoid.**
	// A guess dropped in one frame is a body that moves backwards by however far
	// it had been carried, which is the one thing more visible than the snap.
	// Unwinding at half real time means it keeps moving forward the whole time.
	Replica replica;
	const Entity entity = replica.SpawnMoving(WALKING_METRES_PER_SECOND);

	for (uint64_t tick = 1; tick <= WARM_TICKS; tick++) {
		replica.ReceiveMoving(tick, entity, WALKING_METRES_PER_SECOND);
		replica.DrawFrames(FRAMES_PER_TICK);
	}

	// Five ticks lost - past the two-tick budget and well inside the resync
	// threshold, so what is measured below is the correction and not the jump
	// D00010 already decided for a pause.
	constexpr uint64_t LOST_TICKS = 5;
	replica.DrawFrames(static_cast<int>(LOST_TICKS) * FRAMES_PER_TICK);
	CHECK(replica.Drawn() > WARM_METRES);

	// The stream returns, at the tick the authority actually reached.
	float previous = replica.Drawn();
	float worstStepBack = 0.0f;
	float largestStep = 0.0f;

	for (uint64_t tick = WARM_TICKS + LOST_TICKS; tick <= WARM_TICKS + LOST_TICKS + 40; tick++) {
		replica.ReceiveMoving(tick, entity, WALKING_METRES_PER_SECOND);
		for (int frame = 0; frame < FRAMES_PER_TICK; frame++) {
			replica.Draw();
			const float drawn = replica.Drawn();
			worstStepBack = std::min(worstStepBack, drawn - previous);
			largestStep = std::max(largestStep, drawn - previous);
			previous = drawn;
		}
	}

	// Never backwards, and never faster than the body's own speed - the guess
	// is given back out of the motion rather than on top of it.
	const float steadyStep = WALKING_METRES_PER_SECOND * FRAME_SECONDS;
	CHECK(worstStepBack >= -1e-5f);
	CHECK(largestStep <= steadyStep * 1.2f);

	// And it is genuinely finished, rather than merely small.
	CHECK(replica.World.Resource<SnapshotBuffer>()->DeadReckonSeconds() == 0.0);
}

// --- the derived halves a replica has to derive for itself -------------------

TEST_CASE("a replica resolves the attachments that arrived", "[client][replication]") {
	// **A replica ticks no simulation, so it has to resolve where a host would
	// have.** Until v0.19 `resolve-attachments` was registered by the scripted
	// and presented paths only, and a replica ran neither - so every
	// `Attachment::WorldFrame` in a joined world stayed at the identity for the
	// whole session and `engine::render::CollectLights`, which reads that field to place
	// a lamp parented to an attachment, lit the world origin.
	Replica replica;

	// **Instances rather than bare entities**, because an attachment resolves
	// against the part it is *parented* to and a bare entity has no place in the
	// tree. That is also what arrives: a snapshot carries instances.
	engine::scene::RegisterSceneClasses();

	const Entity post = replica.World.CreateInstance(engine::scene::PartClass(), "Post");
	REQUIRE(post != engine::ecs::NULL_ENTITY);
	replica.World.GetMutable<Transform>(post)->Frame = CFrame(Vector3{7.0f, 0.0f, 0.0f});
	// In Workspace, as anything lit or drawn is; storage does not resolve.
	REQUIRE(replica.World.SetParent(post, engine::scene::WorkspaceOf(replica.World)));

	const Entity point = replica.World.CreateInstance(engine::scene::AttachmentClass(), "Top");
	REQUIRE(replica.World.SetParent(point, post));
	replica.World.GetMutable<Attachment>(point)->Frame = CFrame(Vector3{0.0f, 2.0f, 0.0f});

	replica.Draw();

	const Attachment *resolved = replica.World.Get<Attachment>(point);
	REQUIRE(resolved != nullptr);
	CHECK(resolved->WorldFrame.Position.X == Approx(7.0f));
	CHECK(resolved->WorldFrame.Position.Y == Approx(2.0f));
}

TEST_CASE("a replica steps and draws the cloth that arrived", "[client][replication][deform]") {
	// The authority steps cloth for its own queries and publishes no mesh, so
	// the lattice a replica receives has no vertices until the replica steps
	// it as presenting. A lattice six by six, anchored to a pole at Y 11.
	Replica replica;
	engine::scene::RegisterSceneClasses();
	const Entity workspace = engine::scene::WorkspaceOf(replica.World);
	const Entity group = replica.World.CreateInstance(engine::scene::ClothGroupClass(), "Flag");
	REQUIRE(replica.World.SetParent(group, workspace));
	replica.World.GetMutable<engine::scene::ClothGroup>(group)->CollideWithParts = false;
	const Entity lattice = replica.World.CreateInstance(engine::scene::ClothLatticeClass(), "Sheet");
	REQUIRE(replica.World.SetParent(lattice, group));
	auto &sheet = *replica.World.GetMutable<engine::scene::ClothLattice>(lattice);
	sheet.Columns = sheet.Rows = 6;
	sheet.Width = sheet.Height = 2;
	sheet.Origin = CFrame(Vector3{0.0f, 10.0f, 0.0f});
	const Entity pole = replica.World.CreateInstance(engine::scene::PartClass(), "Pole");
	REQUIRE(replica.World.SetParent(pole, workspace));
	replica.World.GetMutable<Transform>(pole)->Frame = CFrame(Vector3{0.0f, 11.0f, 0.0f});
	const Entity anchor = replica.World.CreateInstance(engine::scene::ClothAnchorClass(), "Top");
	REQUIRE(replica.World.SetParent(anchor, lattice));
	replica.World.GetMutable<engine::scene::ClothAnchor>(anchor)->Target = pole;
	REQUIRE(replica.World.Get<engine::scene::EditableMesh>(lattice)->Positions.empty());

	for (int tick = 0; tick < 60; ++tick)
		replica.Systems.Tick(replica.World, FRAME_SECONDS);

	CHECK(replica.World.Get<engine::scene::EditableMesh>(lattice)->Positions.size() == 72);
	// Hanging from its anchor, below the pole.
	CHECK(replica.World.Get<Transform>(lattice)->Frame.Position.Y < 11.0f);
	const auto &drawn = replica.Instances();
	CHECK(std::ranges::any_of(drawn, [&](const engine::scene::DrawInstance &instance) {
		return instance.Mesh == replica.World.Get<Visual>(lattice)->Mesh;
	}));
}

TEST_CASE(
	"prediction replays unconfirmed input from a younger client clock", "[client][replication][prediction]"
) {
	Replica replica;
	const Entity root = replica.SpawnLocalCharacter();
	engine::game::MoveInput move;
	move.Direction = Vector3{1, 0, 0};
	const std::vector<engine::replication::Input> pending{{2, engine::game::EncodeMoveInput(move)}};
	client::ReconcileLocalPlayerPrediction(replica.World, 900, pending);
	const auto *prediction = replica.World.Resource<client::LocalPlayerPrediction>();
	REQUIRE(prediction != nullptr);
	CHECK(prediction->Root == root);
	CHECK(prediction->Frame.Position.X == Approx(16.0f / static_cast<float>(TICK_RATE)));
}

TEST_CASE(
	"a client that sends one move for several ticks predicts them all", "[client][replication][prediction]"
) {
	Replica replica;
	auto &store = replica.World;
	(void)replica.SpawnLocalCharacter();
	constexpr float STEP = 1.0f / static_cast<float>(TICK_RATE);
	engine::game::MoveInput move;
	move.Direction = Vector3{1, 0, 0};
	move.StepSeconds = STEP;
	client::ReconcileLocalPlayerPrediction(store, 1, {});
	const auto *prediction = store.Resource<client::LocalPlayerPrediction>();
	REQUIRE(prediction != nullptr);

	// Three ticks a frame. The first move is heard on its last tick, and the
	// authority goes on with it until the next, so four steps of the six are walked.
	client::PredictLocalPlayerMove(store, move, STEP, 3);
	CHECK(prediction->Frame.Position.X == Approx(16.0f * STEP));
	client::PredictLocalPlayerMove(store, move, STEP, 3);
	CHECK(prediction->Frame.Position.X == Approx(16.0f * STEP * 4));

	// The replay of the same two moves lands in the same place, with no correction.
	const std::vector<engine::replication::Input> pending{
		{3, engine::game::EncodeMoveInput(move)}, {6, engine::game::EncodeMoveInput(move)}
	};
	client::ReconcileLocalPlayerPrediction(store, 2, pending);
	CHECK(prediction->Frame.Position.X == Approx(16.0f * STEP * 4));
	CHECK(prediction->Totals.Corrections == 0);

	// Predicted before the tick it stands for, it is drawn at the time of the frame
	// whether that ran no tick or two.
	const uint64_t now = store.Time().Tick;
	store.SetFrame(STEP, 0.25f);
	client::StandPredictionAt(store, now + 1);
	const float early = client::PresentedPlayerPrediction(store)->Position.X;
	store.AdvanceTick(STEP);
	store.AdvanceTick(STEP);
	store.SetFrame(STEP, 0.25f);
	const float late = client::PresentedPlayerPrediction(store)->Position.X;
	CHECK(late - early == Approx(prediction->Linear.X * STEP * 2));
}

TEST_CASE(
	"retained character prediction advances across unrelated authority updates",
	"[client][replication][prediction][camera-hold]"
) {
	namespace scene = engine::scene;
	Replica replica;
	auto &store = replica.World;
	replica.BindController(0.0f);
	const auto player = scene::AddPlayer(store, "viewer", false, 91);
	const auto model = scene::LoadCharacter(store, player);
	const auto rig = *store.Get<scene::Character>(model);
	// Standing, as the authority's first step would have committed.
	store.GetMutable<scene::Humanoid>(rig.Humanoid)->Grounded = true;
	const auto camera = store.CreatePredictedInstance(scene::CameraClass(), "local camera");
	store.Set(camera, scene::CameraSubject{.Target = rig.Humanoid, .Automatic = false});
	store.SetResource(scene::ActiveCamera{camera});
	store.SetResource(scene::LocalPlayer{player});
	store.SetAdoptOnly(true);
	client::ReconcileLocalPlayerPrediction(store, 100, {});
	auto prediction = *store.Resource<client::LocalPlayerPrediction>();
	REQUIRE(prediction.Active);
	REQUIRE(scene::PrepareCameraCharacterHold(store, player, prediction.Frame));
	store.DestroyInstance(rig.Root);
	REQUIRE(scene::ActivateCameraCharacterHold(store));
	const auto held = *store.Resource<scene::CameraCharacterHold>();
	prediction.Player = held.Player;
	prediction.Root = held.Root;
	store.SetResource(prediction);
	const float start = prediction.Frame.Position.X;
	engine::game::MoveInput move;
	move.Direction = Vector3{1, 0, 0};
	for (uint64_t tick = 101; tick < 111; ++tick) {
		client::PredictLocalPlayerMove(store, move, 1.0f / 60.0f);
		client::ReconcileLocalPlayerPrediction(store, tick, {});
		const auto &current = *store.Resource<client::LocalPlayerPrediction>();
		CHECK(current.Active);
		CHECK(current.Root == held.Root);
		CHECK(
			current.Frame.Position.X == Approx(start + (tick - 100) * prediction.Humanoid.WalkSpeed / 60.0f)
		);
		CHECK(store.Get<Transform>(held.Root)->Frame.Position.X == start);
	}
	scene::ReleaseCameraCharacterHold(store);
	client::ReconcileLocalPlayerPrediction(store, 111, {});
	CHECK_FALSE(store.Resource<client::LocalPlayerPrediction>()->Active);
}

TEST_CASE(
	"portal adoption seeds a missing motion from the applied destination snapshot",
	"[client][prediction][portal-adoption]"
) {
	namespace scene = engine::scene;
	Replica destination;
	auto &store = destination.World;
	scene::InstallServices(store);
	const auto player = scene::AddPlayer(store, "arrived", false, 92);
	const auto model = scene::LoadCharacter(store, player);
	REQUIRE(model != engine::ecs::NULL_ENTITY);
	const auto rig = *store.Get<scene::Character>(model);
	store.SetResource(scene::LocalPlayer{player});
	store.SetAdoptOnly(true);
	store.AdvanceTick(1.0f / 60.0f);

	CHECK_FALSE(client::SeedPortalAdoptionPrediction(store, player, 0, {}, 7));
	CHECK_FALSE(store.HasResource<client::LocalPlayerPrediction>());
	CHECK_FALSE(client::SeedPortalAdoptionPrediction(store, engine::ecs::NULL_ENTITY, 39, {}, 7));
	CHECK_FALSE(store.HasResource<client::LocalPlayerPrediction>());
	CHECK_FALSE(client::SeedPortalAdoptionPrediction(store, player, 39, {}, 0));
	CHECK_FALSE(store.HasResource<client::LocalPlayerPrediction>());
	REQUIRE(client::SeedPortalAdoptionPrediction(store, player, 39, {}, 7));
	const auto *prediction = store.Resource<client::LocalPlayerPrediction>();
	REQUIRE(prediction);
	CHECK(prediction->Active);
	CHECK(prediction->Player == player);
	CHECK(prediction->Root == rig.Root);
	CHECK(prediction->AuthorityTick == 39);
	CHECK(prediction->Frame.Position == store.Get<scene::Transform>(rig.Root)->Frame.Position);
	const auto *native = store.Resource<client::NativePlayerPrediction>();
	REQUIRE(native);
	CHECK(native->Incarnation == 7);
	CHECK(native->AppliedPoseTick == 0);
	CHECK_FALSE(native->Sample);
}

TEST_CASE(
	"portal replay retains submitted durations and maps through a scaled seam",
	"[client][prediction][portal-input-history]"
) {
	namespace scene = engine::scene;
	Replica replica;
	auto &store = replica.World;
	scene::InstallServices(store);
	const auto player = scene::AddPlayer(store, "viewer", false, 91);
	const auto model = scene::LoadCharacter(store, player);
	const auto rig = *store.Get<scene::Character>(model);
	const auto camera = store.CreatePredictedInstance(scene::CameraClass(), "camera");
	store.Set(camera, scene::CameraSubject{.Target = rig.Humanoid, .Automatic = false});
	store.SetResource(scene::ActiveCamera{camera});
	store.SetResource(scene::LocalPlayer{player});
	store.SetAdoptOnly(true);
	client::ReconcileLocalPlayerPrediction(store, 100, {});
	auto prediction = *store.Resource<client::LocalPlayerPrediction>();
	REQUIRE(scene::PrepareCameraCharacterHold(store, player, prediction.Frame));
	store.DestroyInstance(rig.Root);
	REQUIRE(scene::ActivateCameraCharacterHold(store));
	const auto held = *store.Resource<scene::CameraCharacterHold>();
	prediction.Player = held.Player;
	prediction.Root = held.Root;
	store.SetResource(prediction);
	engine::game::PortalResume claim;
	claim.Transfer = {"source", 1, 1};
	claim.Destination = "destination";
	claim.DestinationIncarnation = 2;
	claim.SourceSession = 3;
	claim.Capability.fill(std::byte{42});
	const scene::PortalTransform through{
		CFrame(Vector3{10, 20, 30}) * CFrame::Angles(0, .7f, 0), {2, 3, 4}, 2
	};
	REQUIRE(client::BeginPortalInputHistory(store, claim, through, 100));
	REQUIRE(client::RecordPortalPredictionInput(store, 101, {{1, 0, 0}, true}, .01f));
	REQUIRE(client::RecordPortalPredictionInput(store, 102, {{0, 0, -1}, false}, .03f));
	CHECK_FALSE(client::RecordPortalPredictionInput(store, 102, {{}, true}, .1f));
	client::ReconcileLocalPlayerPrediction(store, 40000, {});
	CHECK(store.Resource<client::PortalInputHistory>()->Count == 2);
	engine::script::PortalTransferMotion motion;
	motion.DestinationIncarnation = 2;
	motion.DestinationTick = 50;
	motion.InputTick = 100;
	motion.Frame = through.Place(prediction.Frame);
	motion.WalkSpeed = 32;
	motion.JumpSpeed = 14;
	motion.Grounded = true;
	motion.Linear = {8, 2, -4};
	REQUIRE(client::ReconcilePortalInputHistory(store, claim, motion));
	const auto &replayed = *store.Resource<client::LocalPlayerPrediction>();
	// Replayed in the destination's coordinates over the source's geometry,
	// so the controller is not run: the pose carries on at the acknowledged
	// velocity for the two inputs' submitted durations.
	const auto expected = motion.Frame.Position + motion.Linear * .04f;
	const auto mapped = through.Place(replayed.Frame);
	CHECK(mapped.Position.X == Approx(expected.X));
	CHECK(mapped.Position.Y == Approx(expected.Y));
	CHECK(mapped.Position.Z == Approx(expected.Z));
	CHECK(replayed.Humanoid.WalkSpeed == Approx(16));
	CHECK(replayed.Humanoid.JumpSpeed == Approx(7));
	CHECK(replayed.Humanoid.MoveDirection.X == Approx(0).margin(.00001));
	CHECK(replayed.Humanoid.MoveDirection.Z == Approx(-1));
	CHECK(replayed.Humanoid.Grounded);
	CHECK(store.Get<Transform>(held.Root)->Frame.Position == prediction.Frame.Position);
	CHECK_FALSE(client::ReconcilePortalInputHistory(store, claim, motion));
	CHECK(store.Resource<client::PortalInputHistory>()->Count == 2);
	const auto carried = client::CapturePortalPrediction(store, claim);
	REQUIRE(carried);
	REQUIRE(carried->Inputs.size() == 2);
	CHECK(carried->CoveredThrough == motion.InputTick);
	const auto correction = through.Carry(replayed.PositionCorrection);
	CHECK(carried->PositionCorrection.X == Approx(correction.X));
	CHECK(carried->PositionCorrection.Y == Approx(correction.Y));
	CHECK(carried->PositionCorrection.Z == Approx(correction.Z));
	CHECK(carried->CorrectionSeconds == replayed.CorrectionSeconds);
	for (size_t index = 0; index < carried->Inputs.size(); ++index) {
		const auto *history = store.Resource<client::PortalInputHistory>();
		const auto &source = history->Inputs[(history->Begin + index) % client::PortalInputHistory::CAPACITY];
		engine::game::MoveInput decoded;
		REQUIRE(engine::game::DecodeMoveInput(carried->Inputs[index].Bytes, decoded));
		CHECK(carried->Inputs[index].Tick == source.Tick);
		CHECK(decoded.StepSeconds == source.Delta);
		CHECK(decoded.Jump == source.Move.Jump);
		const auto mappedMove = through.Rotate(source.Move.Direction);
		CHECK(decoded.Direction.X == Approx(mappedMove.X));
		CHECK(decoded.Direction.Z == Approx(mappedMove.Z));
	}

	motion.DestinationTick = 51;
	motion.InputTick = 102;
	motion.Frame = mapped;
	motion.Grounded = false;
	REQUIRE(client::ReconcilePortalInputHistory(store, claim, motion));
	CHECK(
		store.Resource<client::LocalPlayerPrediction>()->Humanoid.MoveDirection.X == Approx(0).margin(.00001)
	);
	CHECK(store.Resource<client::LocalPlayerPrediction>()->Humanoid.MoveDirection.Z == Approx(-1));
	CHECK(store.Resource<client::PortalInputHistory>()->Count == 0);
	bool recorded = true;
	const float sourceAlpha = .75f;
	const auto continuation = client::CapturePortalPrediction(store, claim, sourceAlpha);
	REQUIRE(continuation);
	CHECK(continuation->Motion.Frame.Position.X == Approx(mapped.Position.X));
	CHECK(continuation->Motion.WalkSpeed == Approx(32));
	CHECK(continuation->MoveDirection.X == Approx(through.Rotate({0, 0, -1}).X));
	Replica destination;
	auto &arrived = destination.World;
	destination.BindController();
	const auto arrivedPlayer = scene::AddPlayer(arrived, "arrived", false, 92);
	const auto arrivedModel = scene::LoadCharacter(arrived, arrivedPlayer);
	const auto arrivedRig = *arrived.Get<scene::Character>(arrivedModel);
	const auto authorityFrame = arrived.Get<Transform>(arrivedRig.Root)->Frame;
	arrived.SetResource(scene::LocalPlayer{arrivedPlayer});
	arrived.SetAdoptOnly(true);
	arrived.AdvanceTick(.02f);
	const float destinationAlpha = .25f;
	REQUIRE(client::AdoptPortalPrediction(arrived, arrivedPlayer, *continuation, destinationAlpha));
	const double phaseOffset = sourceAlpha * static_cast<double>(store.Time().Delta) -
							   destinationAlpha * static_cast<double>(arrived.Time().Delta);
	CHECK(
		arrived.Resource<client::LocalPlayerPrediction>()->PresentationOffsetSeconds == Approx(phaseOffset)
	);

	const auto &adopted = *arrived.Resource<client::LocalPlayerPrediction>();
	CHECK(adopted.Player == arrivedPlayer);
	CHECK(adopted.Root == arrivedRig.Root);
	CHECK(adopted.Humanoid.RootPart == arrived.Get<scene::Humanoid>(arrivedRig.Humanoid)->RootPart);
	CHECK(adopted.Frame.Position.X == Approx(mapped.Position.X));
	const auto drawnRoot = [](Replica &replica, Entity root, float alpha) {
		replica.World.Set(root, Bounds{Vector3{.5f, .5f, .5f}});
		replica.World.Set(root, Visual{});
		// The held stand-in and an unspawned character sit outside Workspace.
		// Only Workspace is drawn, so probe their presented frame from there.
		(void)engine::scene::SyncWorldMembership(replica.World);
		if (replica.World.Has<engine::scene::OutsideWorld>(root))
			REQUIRE(replica.World.SetParent(replica.World.ParentOf(root), scene::WorkspaceOf(replica.World)));
		replica.World.SetFrame(0, alpha);
		replica.Systems.RunPhases(replica.World, Phase::PreRender, Phase::PreRender);
		const auto &instances = replica.Instances();
		const auto found = std::find_if(instances.begin(), instances.end(), [root](const auto &instance) {
			return instance.Source == root.Id;
		});
		REQUIRE(found != instances.end());
		return found->Frame;
	};
	const auto sourcePresented = through.Place(drawnRoot(replica, held.Root, sourceAlpha));
	const auto arrivedPresented = drawnRoot(destination, arrivedRig.Root, destinationAlpha);
	CHECK(arrivedPresented.Position.X == Approx(sourcePresented.Position.X).margin(.00001));
	CHECK(arrivedPresented.Position.Y == Approx(sourcePresented.Position.Y).margin(.00001));
	CHECK(arrivedPresented.Position.Z == Approx(sourcePresented.Position.Z).margin(.00001));

	CHECK(arrived.Get<Transform>(arrivedRig.Root)->Frame.Position == authorityFrame.Position);
	client::ReconcileLocalPlayerPrediction(arrived, 50, {});
	CHECK(arrived.Resource<client::LocalPlayerPrediction>()->Frame.Position.X == Approx(mapped.Position.X));
	client::ReconcileLocalPlayerPrediction(arrived, 52, {});
	CHECK(arrived.Resource<client::LocalPlayerPrediction>()->Frame.Position == authorityFrame.Position);
	CHECK_FALSE(client::AdoptPortalPrediction(arrived, engine::ecs::NULL_ENTITY, *continuation));
	engine::game::PlayerMotion native{arrivedPlayer, arrivedRig.Root, continuation->Motion};
	native.Motion.DestinationTick = 53;
	native.Motion.InputTick = 2;
	// Standing on the destination's floor, so the controller walks at once.
	native.Motion.Frame = CFrame(Vector3{40, 0, 10});
	native.Motion.Grounded = true;
	native.Motion.WalkSpeed = 16;
	CHECK_FALSE(client::AcceptNativePlayerMotion(arrived, native, 1));
	REQUIRE(client::AcceptNativePlayerMotion(arrived, native, 3));
	const double inputStep = GENERATE(0.0, 0.01, 0.03);
	const float replayStep = inputStep > 0 ? static_cast<float>(inputStep) : arrived.Time().Delta;
	const std::array<engine::replication::Input, 2> pending{
		{{2, engine::game::EncodeMoveInput({{0, 0, -1}, false, inputStep})},
		 {3, engine::game::EncodeMoveInput({{1, 0, 0}, false, inputStep})}}
	};
	CHECK_FALSE(client::ReconcileNativePlayerPrediction(arrived, pending, 3));
	const auto acknowledged = client::ReconcileNativePlayerPrediction(arrived, pending, 2);
	REQUIRE(acknowledged);
	CHECK(*acknowledged == 2);
	CHECK(
		arrived.Resource<client::LocalPlayerPrediction>()->PresentationOffsetSeconds == Approx(phaseOffset)
	);
	CHECK(
		arrived.Resource<client::LocalPlayerPrediction>()->Frame.Position.X == Approx(40 + 16 * replayStep)
	);
	CHECK(arrived.Resource<client::LocalPlayerPrediction>()->Frame.Position.Z == Approx(10));
	CHECK(arrived.Get<Transform>(arrivedRig.Root)->Frame.Position == authorityFrame.Position);
	CHECK_FALSE(client::AcceptNativePlayerMotion(arrived, native, 3));
	CHECK_FALSE(client::ReconcileNativePlayerPrediction(arrived, pending, 2));
	native.Motion.DestinationTick++;
	native.Motion.InputTick = 1;
	CHECK_FALSE(client::AcceptNativePlayerMotion(arrived, native, 3));
	native.Motion.InputTick = 3;
	native.Motion.DestinationIncarnation++;
	CHECK_FALSE(client::AcceptNativePlayerMotion(arrived, native, 3));
	--native.Motion.DestinationIncarnation;
	arrived.Remove<Transform>(arrivedRig.Root);
	REQUIRE(client::AcceptNativePlayerMotion(arrived, native, 3));
	CHECK_FALSE(client::ReconcileNativePlayerPrediction(arrived, pending, 2));
	CHECK(arrived.Resource<client::NativePlayerPrediction>()->AppliedPoseTick == 53);
	arrived.Set(arrivedRig.Root, Transform{authorityFrame});
	CHECK(client::ReconcileNativePlayerPrediction(arrived, pending, 2) == 3);
	native.Motion.DestinationTick++;
	// Airborne, so the controller keeps the rising speed and the replay
	// overflows; a grounded body's vertical speed is the controller's to drop.
	native.Motion.Frame.Position.Y = std::numeric_limits<float>::max();
	native.Motion.Linear.Y = std::numeric_limits<float>::max();
	native.Motion.Grounded = false;
	REQUIRE(client::AcceptNativePlayerMotion(arrived, native, 4));
	const std::array<engine::replication::Input, 1> overflowInput{
		{{4, engine::game::EncodeMoveInput({{1, 0, 0}, false})}}
	};
	CHECK_FALSE(client::ReconcileNativePlayerPrediction(arrived, overflowInput, 3));
	CHECK(arrived.Resource<client::NativePlayerPrediction>()->AppliedPoseTick == 54);
	CHECK(std::isfinite(arrived.Resource<client::LocalPlayerPrediction>()->Frame.Position.Y));
	++native.Motion.DestinationTick;
	native.Motion.Frame.Position.Y = 0;
	native.Motion.Linear.Y = 0;
	REQUIRE(client::AcceptNativePlayerMotion(arrived, native, 4));
	// A step no client has counts as the longest one an input may state.
	const float longestStep = static_cast<float>(engine::script::MAXIMUM_PLAYER_INPUT_STEP);
	const std::array<engine::replication::Input, 1> endlessDuration{
		{{4, engine::game::EncodeMoveInput({{1, 0, 0}, false, std::numeric_limits<double>::max()})}}
	};
	CHECK(client::ReconcileNativePlayerPrediction(arrived, endlessDuration, 3));
	CHECK(arrived.Resource<client::NativePlayerPrediction>()->AppliedPoseTick == 56);
	CHECK(
		arrived.Resource<client::LocalPlayerPrediction>()->Frame.Position.X -
			native.Motion.Frame.Position.X <=
		16 * (longestStep + phaseOffset) + .01f
	);
	for (uint64_t tick = 103; tick <= 1127; ++tick)
		recorded &= client::RecordPortalPredictionInput(store, tick, {{1, 0, 0}, false}, .01f);
	REQUIRE(recorded);
	const auto *history = store.Resource<client::PortalInputHistory>();
	CHECK(history->Count == client::PortalInputHistory::CAPACITY);
	CHECK(history->DiscardedInputs == 1);
	CHECK(history->CoveredThrough == 103);
	motion.DestinationTick = 52;
	CHECK_FALSE(client::ReconcilePortalInputHistory(store, claim, motion));
	motion.InputTick = 1127;
	auto wrong = claim;
	wrong.Capability[0] ^= std::byte{1};
	CHECK_FALSE(client::ReconcilePortalInputHistory(store, wrong, motion));
	REQUIRE(client::ReconcilePortalInputHistory(store, claim, motion));
	CHECK(store.Resource<client::PortalInputHistory>()->Count == 0);
	Store authority{"portal-history-authority"};
	scene::InstallServices(authority);
	engine::core::ByteWriter replacement;
	REQUIRE(authority.Save(replacement));
	engine::core::ByteReader replacing(replacement.Bytes());
	REQUIRE(store.Apply(replacing, engine::ecs::ApplyMode::Authoritative));
	REQUIRE(store.Resource<client::PortalInputHistory>());
	CHECK(store.Resource<client::PortalInputHistory>()->Claim == claim);
	CHECK(store.Resource<client::PortalInputHistory>()->LastRecordedTick == 1127);
	engine::core::ByteWriter saved;
	REQUIRE(store.Save(saved));
	Store restored{"portal-history-restored"};
	engine::core::ByteReader reader(saved.Bytes());
	REQUIRE(restored.Apply(reader, engine::ecs::ApplyMode::Authoritative));
	REQUIRE(restored.Resource<client::PortalInputHistory>());
	CHECK(restored.Resource<client::PortalInputHistory>()->Claim.Destination.empty());
	CHECK(restored.Resource<client::PortalInputHistory>()->LastRecordedTick == 0);
	CHECK_FALSE(client::RecordPortalPredictionInput(restored, 1, {{1, 0, 0}, false}, .01f));
}

TEST_CASE(
	"portal replay keeps simulation time through coalesced input and adoption",
	"[client][prediction][portal-input-history]"
) {
	namespace scene = engine::scene;
	Replica replica;
	auto &store = replica.World;
	scene::InstallServices(store);
	const auto player = scene::AddPlayer(store, "viewer", false, 91);
	const auto model = scene::LoadCharacter(store, player);
	const auto rig = *store.Get<scene::Character>(model);
	const auto camera = store.CreatePredictedInstance(scene::CameraClass(), "camera");
	store.Set(camera, scene::CameraSubject{.Target = rig.Humanoid, .Automatic = false});
	store.SetResource(scene::ActiveCamera{camera});
	store.SetResource(scene::LocalPlayer{player});
	store.SetAdoptOnly(true);
	client::ReconcileLocalPlayerPrediction(store, 100, {});
	auto prediction = *store.Resource<client::LocalPlayerPrediction>();
	REQUIRE(scene::PrepareCameraCharacterHold(store, player, prediction.Frame));
	store.DestroyInstance(rig.Root);
	REQUIRE(scene::ActivateCameraCharacterHold(store));
	const auto held = *store.Resource<scene::CameraCharacterHold>();
	prediction.Player = held.Player;
	prediction.Root = held.Root;
	store.SetResource(prediction);
	engine::game::PortalResume claim;
	claim.Transfer = {"source", 1, 1};
	claim.Destination = "destination";
	claim.DestinationIncarnation = 2;
	claim.SourceSession = 3;
	claim.Capability.fill(std::byte{42});
	REQUIRE(client::BeginPortalInputHistory(store, claim, {}, 100));
	constexpr float inputStep = 1.0f / 60;
	const engine::game::MoveInput move{{1, 0, 0}, false, inputStep};
	for (uint64_t tick = 101; tick <= 104; ++tick)
		REQUIRE(client::RecordPortalPredictionInput(store, tick, move, inputStep));
	engine::script::PortalTransferMotion motion;
	motion.DestinationIncarnation = 2;
	motion.DestinationTick = 50;
	motion.InputTick = 100;
	motion.Linear = {16, 0, 0};
	motion.WalkSpeed = 16;
	motion.JumpSpeed = 7;
	motion.Grounded = true;
	motion.SimulationSeconds = 1;
	REQUIRE(client::ReconcilePortalInputHistory(store, claim, motion));
	const float before = store.Resource<client::LocalPlayerPrediction>()->Frame.Position.X;
	CHECK(before == Approx(16 * inputStep * 4));
	REQUIRE(client::RecordPortalPredictionInput(store, 105, move, inputStep));
	motion.DestinationTick++;
	motion.InputTick = 103;
	motion.SimulationSeconds += inputStep * 2;
	motion.Frame.Position.X = 16 * inputStep * 2;
	REQUIRE(client::ReconcilePortalInputHistory(store, claim, motion));
	const float after = store.Resource<client::LocalPlayerPrediction>()->Frame.Position.X;
	CHECK(after - before == Approx(16 * inputStep));
	CHECK(store.Resource<client::PortalInputHistory>()->CoveredThrough == 103);
	CHECK(store.Resource<client::PortalInputHistory>()->Clock.InputLeadSeconds == Approx(inputStep));

	const auto continuation = client::CapturePortalPrediction(store, claim);
	REQUIRE(continuation);
	Replica destination;
	auto &arrived = destination.World;
	// The adopted world binds its own controller: the replay after adoption
	// is the destination's `Step` over its floor.
	destination.BindController();
	const auto arrivedPlayer = scene::AddPlayer(arrived, "arrived", false, 92);
	const auto arrivedModel = scene::LoadCharacter(arrived, arrivedPlayer);
	const auto arrivedRig = *arrived.Get<scene::Character>(arrivedModel);
	arrived.SetResource(scene::LocalPlayer{arrivedPlayer});
	arrived.SetAdoptOnly(true);
	REQUIRE(client::AdoptPortalPrediction(arrived, arrivedPlayer, *continuation));
	CHECK(
		arrived.Resource<client::LocalPlayerPrediction>()->PositionCorrection ==
		continuation->PositionCorrection
	);
	CHECK(
		arrived.Resource<client::LocalPlayerPrediction>()->CorrectionSeconds ==
		continuation->CorrectionSeconds
	);
	engine::game::PlayerMotion native{arrivedPlayer, arrivedRig.Root, motion};
	native.Motion.DestinationTick++;
	native.Motion.InputTick = 105;
	native.Motion.SimulationSeconds += inputStep * 2;
	native.Motion.Frame.Position.X += 16 * inputStep * 2;
	auto inputs = continuation->Inputs;
	inputs.push_back({106, engine::game::EncodeMoveInput(move)});
	REQUIRE(client::AcceptNativePlayerMotion(arrived, native, 106));
	REQUIRE(client::ReconcileNativePlayerPrediction(arrived, inputs, 103) == 105);
	CHECK(
		arrived.Resource<client::LocalPlayerPrediction>()->Frame.Position.X - after == Approx(16 * inputStep)
	);

	SECTION("completed time overtakes input acknowledgement") {
		native.Motion.DestinationTick += 2;
		native.Motion.SimulationSeconds += inputStep * 4;
		native.Motion.Frame.Position.X += 16 * inputStep * 4;
		REQUIRE(client::AcceptNativePlayerMotion(arrived, native, 106));
		for (uint64_t tick = 107; tick <= 109; ++tick) {
			auto pendingMove = move;
			pendingMove.Jump = tick == 107;
			inputs.push_back({tick, engine::game::EncodeMoveInput(pendingMove)});
		}
		REQUIRE(client::ReconcileNativePlayerPrediction(arrived, inputs, 105) == 105);
		CHECK_FALSE(arrived.Resource<client::LocalPlayerPrediction>()->Humanoid.Grounded);
		CHECK(arrived.Resource<client::LocalPlayerPrediction>()->Frame.Position.Y == Approx(7 * inputStep));
		CHECK(
			arrived.Resource<client::LocalPlayerPrediction>()->Frame.Position.X == Approx(16 * inputStep * 9)
		);
	}
	SECTION("slow client accepts authority beyond its entire input horizon") {
		for (uint64_t tick = 106; tick <= 108; ++tick) {
			native.Motion.DestinationTick += 4;
			native.Motion.SimulationSeconds += inputStep * 4;
			native.Motion.InputTick = tick;
			native.Motion.Frame.Position.X += 16 * inputStep * 4;
			auto pendingMove = move;
			pendingMove.Jump = true;
			inputs.push_back({tick + 1, engine::game::EncodeMoveInput(pendingMove)});
			REQUIRE(client::AcceptNativePlayerMotion(arrived, native, tick + 1));
			REQUIRE(client::ReconcileNativePlayerPrediction(arrived, inputs, tick - 1) == tick);
			const auto *replayed = arrived.Resource<client::LocalPlayerPrediction>();
			CHECK(replayed->Frame.Position == native.Motion.Frame.Position);
			CHECK_FALSE(replayed->Humanoid.Grounded);
			CHECK(replayed->Linear.Y == Approx(7));
			const auto *applied = arrived.Resource<client::NativePlayerPrediction>();
			CHECK(applied->AppliedPoseTick == native.Motion.DestinationTick);
			CHECK(applied->Clock.InputLeadSeconds == Approx(-inputStep));
		}
	}
	SECTION("held authority advances beyond the recorded input horizon") {
		motion.DestinationTick += 4;
		motion.SimulationSeconds += inputStep * 4;
		motion.InputTick = 105;
		motion.Frame.Position.X += 16 * inputStep * 4;
		REQUIRE(client::ReconcilePortalInputHistory(store, claim, motion));
		CHECK(store.Resource<client::LocalPlayerPrediction>()->Frame.Position == motion.Frame.Position);
		CHECK(store.Resource<client::PortalInputHistory>()->CoveredThrough == 105);
		CHECK(store.Resource<client::PortalInputHistory>()->Clock.InputLeadSeconds == Approx(0));
	}
	SECTION("stale simulation clock does not replace prediction") {
		native.Motion.DestinationTick++;
		REQUIRE(client::AcceptNativePlayerMotion(arrived, native, 106));
		const auto previous = arrived.Resource<client::LocalPlayerPrediction>()->Frame;
		CHECK_FALSE(client::ReconcileNativePlayerPrediction(arrived, inputs, 105));
		CHECK(arrived.Resource<client::LocalPlayerPrediction>()->Frame.Position == previous.Position);
	}
}

TEST_CASE(
	"replica presentation resolves material shader demand before collection",
	"[client][replication][replica-materials]"
) {
	Replica replica;
	const auto part = replica.World.CreateInstance(engine::scene::PartClass(), "Floor");
	REQUIRE(replica.World.SetParent(part, engine::scene::InstallServices(replica.World)));
	const auto material = replica.World.CreateInstance(engine::scene::MaterialClass(), "Material");
	REQUIRE(replica.World.SetParent(material, part));
	const engine::core::Name shader("RoomShader");
	replica.World.GetMutable<engine::scene::MaterialRef>(material)->Shader = shader;
	replica.World.SetAdoptOnly(true);
	replica.Draw();
	REQUIRE(replica.Instances().size() == 1);
	CHECK(replica.Instances()[0].Shader == shader);
	replica.World.GetMutable<engine::scene::MaterialRef>(material)->Shader = {};
	replica.Draw();
	REQUIRE(replica.Instances().size() == 1);
	CHECK_FALSE(replica.Instances()[0].Shader.IsValid());
}

TEST_CASE(
	"paused replica publication refreshes draw pose without advancing simulation tick",
	"[client][replication]"
) {
	Replica replica;
	const Entity part = replica.Spawn();
	replica.World.Set(part, engine::scene::Collider{});
	replica.World.Set(part, Transform{CFrame(Vector3{1, 0, 0})});
	client::RecordReplicatedTick(replica.World, 10, 1);
	replica.DrawFrames(16);
	REQUIRE(replica.Instances().size() == 1);
	CHECK(replica.Drawn() == Approx(1));
	REQUIRE(engine::physics::Raycast(replica.World, {{1, 3, 0}, {0, -1, 0}}, 5));
	auto *buffer = replica.World.ResourceMutable<SnapshotBuffer>();
	const double renderTick = buffer->RenderTick();
	replica.World.Set(part, Transform{CFrame(Vector3{7, 0, 0})});
	client::RecordReplicatedTick(replica.World, 10, 2);
	CHECK(buffer->RenderTick() == renderTick);
	CHECK(buffer->Newest() == 10);
	REQUIRE(engine::physics::Raycast(replica.World, {{7, 3, 0}, {0, -1, 0}}, 5));
	CHECK_FALSE(engine::physics::Raycast(replica.World, {{1, 3, 0}, {0, -1, 0}}, 5));
	replica.Draw();
	CHECK(replica.Drawn() == Approx(7));
	replica.World.Set(part, Transform{CFrame(Vector3{99, 0, 0})});
	client::RecordReplicatedTick(replica.World, 10, 2);
	replica.Draw();
	CHECK(replica.Drawn() == Approx(7));
}

TEST_CASE(
	"tick-zero replica draws current paused ECS pose before interpolation starts", "[client][replication]"
) {
	Replica replica;
	const Entity part = replica.Spawn();
	for (float x : {1.0f, 7.0f}) {
		replica.World.Set(part, Transform{CFrame(Vector3{x, 0, 0})});
		client::RecordReplicatedTick(replica.World, 0, 1);
		replica.Draw();
		REQUIRE(replica.Instances().size() == 1);
		CHECK(replica.Drawn() == Approx(x));
	}
}

TEST_CASE(
	"a replica collides with a mesh made at run time as its triangles, not its box", "[client][replication]"
) {
	// A floor at zero and one spike to 50: the box round both is 50 high.
	// Plain, and over the size that collides through cells.
	const uint32_t squares = GENERATE(4u, 5'000u);
	CAPTURE(squares);
	Replica replica;
	Store &store = replica.World;
	engine::scene::EditableMesh mesh;
	mesh.Revision = 1;
	const auto triangle = [&mesh](Vector3 a, Vector3 b, Vector3 c) {
		for (const Vector3 corner : {a, b, c}) {
			mesh.Indices.push_back(static_cast<uint32_t>(mesh.Positions.size()));
			mesh.Positions.push_back(corner);
		}
	};
	for (uint32_t square = 0; square < squares; ++square) {
		const float x = static_cast<float>(square % 100), z = static_cast<float>(square / 100);
		triangle({x, 0, z}, {x, 0, z + 1}, {x + 1, 0, z});
		triangle({x + 1, 0, z}, {x, 0, z + 1}, {x + 1, 0, z + 1});
	}
	triangle({90, 0, 0}, {90, 50, 0}, {91, 0, 0});
	const Entity source = store.CreatePredicted();
	store.Set(source, mesh);
	const Entity ground = store.CreatePredicted();
	store.Set(ground, Transform{});
	engine::scene::Collider collider;
	collider.Shape = engine::scene::ShapeKind::Mesh;
	collider.Geometry = engine::scene::EditableMeshContentName(store, source);
	collider.Extent = Vector3{100, 50, 100};
	store.Set(ground, collider);

	client::RecordReplicatedTick(store, 10, 1);
	const auto hit = engine::physics::Raycast(store, {{1.25f, 60, 0.25f}, {0, -1, 0}}, 100);
	REQUIRE(hit);
	CHECK(hit->Owner == ground);
	CHECK(hit->Distance == Approx(60));
}

namespace {
	// A floor, a four stud platform over it whose -Z edge is ten studs from
	// the origin, and a character at the origin on top of it. Built the same
	// way in the authority and in the replica, which indexes it for its camera.
	Entity BuildLedge(Store &store) {
		engine::scene::RegisterSceneClasses();
		engine::scene::InstallServices(store);
		const auto place = [&](Vector3 size, Vector3 centre) {
			engine::scene::PartDesc part;
			part.Size = size;
			part.Frame = CFrame(centre);
			part.Simulated = false;
			store.SetParent(engine::scene::MakePart(store, part), engine::scene::WorkspaceOf(store));
		};
		place({200, 4, 200}, {0, -2, 0});
		place({20, 4, 20}, {0, 2, 0});
		engine::scene::CharacterDesc desc;
		desc.Frame = CFrame(Vector3{0, 4, 0});
		const Entity model = engine::scene::MakeCharacter(store, desc);
		engine::physics::SyncBroadphase(store);
		engine::physics::BroadPhase(store);
		return model;
	}
}

namespace {
	// The snapshot of one authority tick that a character's prediction starts over.
	struct CharacterSample {
		CFrame Frame;
		std::optional<engine::scene::Motion> Motion;
		engine::scene::Humanoid Humanoid;
		engine::scene::CharacterState State;
		engine::scene::RigidBody Body;
		std::optional<engine::scene::CharacterHold> Hold;
	};

	// How far the prediction was from the authority at worst, and when.
	struct RoundTrip {
		std::vector<CharacterSample> States;
		float Worst = 0.0f;
		int WorstTick = 0;
	};

	// Plays `moves`, one a tick from 1, through the full character pipeline of an
	// authority on `BuildLedge`, then replays them on `replica`, whose snapshots
	// are twelve ticks behind what it has sent.
	RoundTrip PlayRoundTrip(
		Replica &replica,
		const engine::scene::Gravity &gravity,
		const std::vector<engine::game::MoveInput> &moves
	) {
		constexpr float STEP = 1.0f / static_cast<float>(TICK_RATE);
		constexpr size_t LATENCY = 12;
		const size_t ticks = moves.size() - 1;
		RoundTrip trip;

		Store authority{"client.prediction.authority"};
		Scheduler systems;
		engine::physics::PreparePhysicsWorld(authority);
		authority.SetResource(gravity);
		engine::scene::RegisterGravitySystem(systems);
		engine::physics::RegisterPhysicsSystems(systems);
		engine::physics::RegisterCharacterSystems(systems);
		const auto authorityRig = *authority.Get<engine::scene::Character>(BuildLedge(authority));
		authority.SetResource(engine::script::SourceCache{});
		REQUIRE(engine::script::InstallDefaultPlayerScripts(authority) != engine::ecs::NULL_ENTITY);
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfServer();
		std::string error;
		const auto scripts = engine::game::StartWorldScripts(authority, systems, limits, error);
		INFO(error);
		REQUIRE(scripts != nullptr);

		const auto sample = [&] {
			CharacterSample now;
			now.Frame = authority.Get<Transform>(authorityRig.Root)->Frame;
			// A body at rest has its `Motion` taken away.
			if (const auto *motion = authority.Get<engine::scene::Motion>(authorityRig.Root))
				now.Motion = *motion;
			now.Humanoid = *authority.Get<engine::scene::Humanoid>(authorityRig.Humanoid);
			now.State = *authority.Get<engine::scene::CharacterState>(authorityRig.Humanoid);
			now.Body = *authority.Get<engine::scene::RigidBody>(authorityRig.Root);
			if (const auto *hold = authority.Get<engine::scene::CharacterHold>(authorityRig.Root))
				now.Hold = *hold;
			trip.States.push_back(now);
		};
		for (int settle = 0; settle < 30; ++settle)
			systems.Tick(authority, STEP);
		sample();
		for (size_t tick = 1; tick <= ticks; ++tick) {
			const auto &move = moves[tick];
			const uint32_t lease = engine::scene::ImplicitScriptDriver(authority, authorityRig.Humanoid);
			REQUIRE(
				engine::scene::WriteIntent(authority, authorityRig.Humanoid, lease, move.Direction, move.Jump)
			);
			if (move.EditsHipHeight)
				authority.GetMutable<engine::scene::Humanoid>(authorityRig.Humanoid)->HipHeight =
					move.HipHeight;
			if (move.EditsPlatformStand)
				REQUIRE(
					engine::scene::SetPlatformStand(authority, authorityRig.Humanoid, move.PlatformStand)
				);
			systems.Tick(authority, STEP);
			sample();
		}

		// The client: its answer for the newest move has to be where the authority
		// will put the body on that tick.
		replica.BindController();
		Store &world = replica.World;
		const Entity model = BuildLedge(world);
		const auto rig = *world.Get<engine::scene::Character>(model);
		const Entity player = world.Create();
		world.Set(player, Possessing(model));
		world.SetResource(engine::scene::LocalPlayer{player});
		world.SetFrame(STEP, 0.0f);
		world.AdvanceTick(STEP);
		// What replication delivers: the authority's gravity resource.
		world.SetResource(gravity);
		for (size_t snapshot = 0; snapshot + LATENCY <= ticks; ++snapshot) {
			const CharacterSample &received = trip.States[snapshot];
			world.Set(rig.Root, Transform{received.Frame});
			world.Set(rig.Root, received.Body);
			if (received.Motion)
				world.Set(rig.Root, *received.Motion);
			else if (world.Has<engine::scene::Motion>(rig.Root))
				world.Remove<engine::scene::Motion>(rig.Root);
			if (received.Hold) {
				engine::scene::CharacterHold hold = *received.Hold;
				hold.By = hold.Humanoid = rig.Humanoid;
				world.Set(rig.Root, hold);
			} else if (world.Has<engine::scene::CharacterHold>(rig.Root)) {
				world.Remove<engine::scene::CharacterHold>(rig.Root);
			}
			engine::scene::Humanoid humanoid = received.Humanoid;
			humanoid.RootPart = rig.Root;
			world.Set(rig.Humanoid, humanoid);
			world.Set(rig.Humanoid, received.State);

			std::vector<engine::replication::Input> pending;
			for (size_t tick = snapshot + 1; tick <= snapshot + LATENCY; ++tick)
				pending.push_back({tick, engine::game::EncodeMoveInput(moves[tick])});
			client::ReconcileLocalPlayerPrediction(world, snapshot + 1, pending);
			const auto *prediction = world.Resource<client::LocalPlayerPrediction>();
			REQUIRE(prediction != nullptr);
			REQUIRE(prediction->Active);
			const CharacterSample &there = trip.States[snapshot + LATENCY];
			CHECK(prediction->State.Name == there.State.Name);
			const float off = (prediction->Frame.Position - there.Frame.Position).Magnitude();
			if (off > trip.Worst) {
				trip.Worst = off;
				trip.WorstTick = static_cast<int>(snapshot + LATENCY);
			}
		}
		return trip;
	}
}

TEST_CASE(
	"a predicted character walks off a ledge, falls and lands with the authority a round trip ahead",
	"[client][replication][prediction]"
) {
	// The replica first, because it starts the job system the authority's
	// physics runs on.
	Replica replica;
	const float down = GENERATE(9.81f, 20.0f);
	CAPTURE(down);

	// A walk off the edge, a fall, a landing, and a jump from the floor.
	constexpr size_t JUMP_TICK = 140;
	std::vector<engine::game::MoveInput> moves(201);
	for (size_t tick = 1; tick < moves.size(); ++tick) {
		moves[tick].Direction = tick < 60 ? Vector3{0, 0, -1} : Vector3{};
		moves[tick].Jump = tick == JUMP_TICK;
		moves[tick].StepSeconds = 1.0f / static_cast<float>(TICK_RATE);
	}
	const RoundTrip trip = PlayRoundTrip(replica, {Vector3{0.0f, -down, 0.0f}}, moves);
	const auto &states = trip.States;
	REQUIRE(states[JUMP_TICK - 1].Frame.Position.Y < states[0].Frame.Position.Y - 3.9f);
	// And the jump left the floor, whatever the gravity.
	REQUIRE(states[JUMP_TICK + 5].Frame.Position.Y > states[JUMP_TICK - 1].Frame.Position.Y + 0.3f);

	// The two run the same `Step` over the same geometry, so the replay lands
	// where the authority did.
	INFO("worst prediction error " << trip.Worst << " on tick " << trip.WorstTick);
	CHECK(trip.Worst < 0.1f);
}

TEST_CASE(
	"a player's own HipHeight and PlatformStand are predicted where the authority takes them",
	"[client][replication][prediction]"
) {
	Replica replica;
	// Raised while it walks, let go as it walks off the edge, dropped to the
	// floor, stood up again, walked on and lowered.
	constexpr size_t RAISE = 10, LOOSE = 35, UP = 330, LOWER = 370;
	std::vector<engine::game::MoveInput> moves(421);
	for (size_t tick = 1; tick < moves.size(); ++tick) {
		auto &move = moves[tick];
		move.Direction = tick < 60 || tick > 340 ? Vector3{0, 0, -1} : Vector3{};
		move.StepSeconds = 1.0f / static_cast<float>(TICK_RATE);
		move.EditsHipHeight = tick >= RAISE;
		move.HipHeight = tick < LOWER ? 2.0f : 0.5f;
		move.EditsPlatformStand = tick >= LOOSE;
		move.PlatformStand = tick < UP;
	}
	const RoundTrip trip = PlayRoundTrip(replica, {}, moves);
	const auto height = [&](size_t tick) { return trip.States[tick].Frame.Position.Y; };
	CHECK(height(RAISE + 2) == Approx(height(0) + 2.0f).margin(0.05f));
	CHECK(trip.States[LOOSE + 20].State.Name == engine::core::Name("PlatformStanding"));
	CHECK(height(UP - 1) < height(0) - 4.0f);
	CHECK(height(LOWER - 1) == Approx(height(0) - 2.0f).margin(0.05f));
	CHECK(height(LOWER + 5) == Approx(height(0) - 3.5f).margin(0.05f));
	INFO("worst prediction error " << trip.Worst << " on tick " << trip.WorstTick);
	CHECK(trip.Worst < 0.1f);
}

namespace {
	// A replica whose own character walks forward under prediction. Inputs go
	// out every tick and come back acknowledged `LATENCY` ticks later; each
	// acknowledgement lands the authority's pose half a stud off the
	// prediction, so every one is a correction and a replay, and the
	// authority's own walk row crosses the footsteps this client already
	// heard.
	//
	// Construct, add any other rows the replica must hold, then `Begin` (which
	// makes the store adopt-only) and `Tick` once per tick from 1.
	struct PredictedWalk {
		static constexpr float STEP = 1.0f / static_cast<float>(TICK_RATE);
		static constexpr int LATENCY = 12;

		explicit PredictedWalk(Replica &replica) : World(replica.World), Systems(replica.Systems) {
			replica.BindController();
			// The default clips in ReplicatedStorage, where a join delivers them.
			const bool built = replica.Controller->Run(R"(
local PlayerModule = game:GetService('StarterPlayer'):FindFirstChild('StarterPlayerScripts'):FindFirstChild('PlayerModule')
require(PlayerModule:FindFirstChild('Animations')).Get()
)");
			INFO(replica.Controller->LastError());
			REQUIRE(built);
			Storage = engine::scene::ServiceOf(
				World, engine::ecs::Classes::Find(engine::core::Name("ReplicatedStorage"))
			);
			Walk = Clip("Walk");
			REQUIRE(Walk != engine::ecs::NULL_ENTITY);

			// This client's character, idle as the authority last saw it.
			engine::scene::CharacterDesc desc;
			desc.Frame = CFrame(Vector3{0.0f, -0.5f * engine::scene::CHARACTER_HEIGHT, 0.0f});
			Own = engine::scene::MakeCharacter(World, desc);
			OwnAnimator = AnimatorOf(Own);
			OwnWalk = AuthorityTrack(OwnAnimator, false, 0.0f);
			Rig = *World.Get<engine::scene::Character>(Own);
			// Standing on the floor at a walk pace, so the blend plays the walk alone.
			auto *standing = World.GetMutable<engine::scene::Humanoid>(Rig.Humanoid);
			standing->WalkSpeed = 6.0f;
			standing->Grounded = true;
			standing->GroundNormal = Vector3{0.0f, 1.0f, 0.0f};
			const Entity player = World.Create();
			World.Set(player, Possessing(Own));
			World.SetResource(engine::scene::LocalPlayer{player});

			Move.Direction = Vector3{0.0f, 0.0f, -1.0f};
			Move.StepSeconds = STEP;
		}

		void Begin() {
			engine::physics::SyncBroadphase(World);
			World.SetAdoptOnly(true);
			client::ReconcileLocalPlayerPrediction(World, 1, {});
		}

		// A default clip's `Animation` by name.
		Entity Clip(std::string_view name) const {
			return World.FindFirstChild(World.FindFirstChild(Storage, "DefaultAnimations"), name);
		}

		Entity AnimatorOf(Entity model) const {
			const auto &rig = *World.Get<engine::scene::Character>(model);
			return World.FindFirstChildWhichIsA(rig.Humanoid, engine::scene::AnimatorClass(), false);
		}

		// An authority's walk row under `animator`, as a snapshot delivers it.
		Entity AuthorityTrack(Entity animator, bool playing, float time) {
			const Entity track = World.CreateInstance(
				engine::ecs::Classes::Find(engine::core::Name("AnimationTrack")), "Walk"
			);
			REQUIRE(World.SetParent(track, animator));
			engine::scene::AnimationTrack row;
			row.Clip = Walk;
			row.Looped = true;
			row.Playing = playing;
			row.Weight = playing ? 1.0f : 0.0f;
			row.TimePosition = time;
			World.Set(track, row);
			return track;
		}

		// This client's own track of `clip`, once `Animate` has loaded it.
		Entity LocalTrack(Entity clip) const {
			Entity found = engine::ecs::NULL_ENTITY;
			World.EachChild(OwnAnimator, [&](Entity child) {
				const auto *track = World.Get<engine::scene::AnimationTrack>(child);
				if (track != nullptr && track->Clip == clip &&
					engine::scene::LocalAnimationTrack(World, child))
					found = child;
			});
			return found;
		}

		// One tick: predict, acknowledge once past the latency, run the
		// replica's systems. Returns the animation events of the tick.
		std::vector<engine::scene::AnimationEvent> Tick(int tick) {
			World.AdvanceTick(STEP);
			World.SetFrame(STEP, 0.0f);
			Sent.push_back({static_cast<uint64_t>(tick), engine::game::EncodeMoveInput(Move)});
			client::PredictLocalPlayerMove(World, Move, STEP);
			if (tick > LATENCY) {
				const auto *prediction = World.Resource<client::LocalPlayerPrediction>();
				REQUIRE(prediction != nullptr);
				CFrame behind = prediction->Frame;
				behind.Position = behind.Position + Vector3{0.5f, 0.0f, 6.0f * STEP * LATENCY};
				World.GetMutable<Transform>(Rig.Root)->Frame = behind;
				auto *authority = World.GetMutable<engine::scene::AnimationTrack>(OwnWalk);
				authority->Playing = true;
				authority->Weight = 1.0f;
				authority->TimePosition = static_cast<float>(tick - LATENCY) * STEP * 0.75f;
				std::vector<engine::replication::Input> pending(Sent.end() - LATENCY, Sent.end());
				client::ReconcileLocalPlayerPrediction(World, static_cast<uint64_t>(tick + 1), pending);
			}
			Systems.RunPhases(World, Phase::PreSimulation, Phase::PostSimulation);
			return engine::scene::TakeAnimationEvents(World, Cursor);
		}

		// Marker crossings a looped track's head has made, for markers at
		// `marks` seconds into the clip.
		int Crossings(Entity track, std::initializer_list<float> marks) const {
			const auto &row = *World.Get<engine::scene::AnimationTrack>(track);
			int crossed = static_cast<int>(row.LoopCount) * static_cast<int>(marks.size());
			for (const float mark : marks)
				if (row.TimePosition >= mark) crossed++;
			return crossed;
		}

		Store &World;
		Scheduler &Systems;
		Entity Storage = engine::ecs::NULL_ENTITY;
		Entity Walk = engine::ecs::NULL_ENTITY;
		Entity Own = engine::ecs::NULL_ENTITY;
		Entity OwnAnimator = engine::ecs::NULL_ENTITY;
		Entity OwnWalk = engine::ecs::NULL_ENTITY;
		engine::scene::Character Rig;
		engine::game::MoveInput Move;
		std::vector<engine::replication::Input> Sent;
		uint64_t Cursor = 0;
	};
}

TEST_CASE(
	"a predicting client walks its own tracks a round trip ahead and hears each footstep once",
	"[client][replication][prediction][animation]"
) {
	Replica replica;
	PredictedWalk walk(replica);
	Store &store = replica.World;

	// Another player's character, walking as the authority sent it.
	engine::scene::CharacterDesc desc;
	desc.Frame = CFrame(Vector3{20.0f, -0.5f * engine::scene::CHARACTER_HEIGHT, 0.0f});
	desc.Name = "Other";
	const Entity other = engine::scene::MakeCharacter(store, desc);
	const Entity otherAnimator = walk.AnimatorOf(other);
	const Entity otherWalk = walk.AuthorityTrack(otherAnimator, true, 0.3f);
	const engine::scene::AnimationTrack otherBefore = *store.Get<engine::scene::AnimationTrack>(otherWalk);
	walk.Begin();

	constexpr int TICKS = 150;
	int footsteps = 0;
	int authorityEvents = 0;
	float previousWeight = 0.0f;
	float weightAtAck = 0.0f;
	for (int tick = 1; tick <= TICKS; ++tick) {
		for (const auto &event : walk.Tick(tick)) {
			if (!engine::scene::LocalAnimationTrack(store, event.Track))
				authorityEvents++;
			else if (event.Track == walk.LocalTrack(walk.Walk) &&
					 event.Kind == engine::scene::AnimationEventKind::MarkerReached)
				footsteps++;
		}

		const Entity mine = walk.LocalTrack(walk.Walk);
		REQUIRE(mine != engine::ecs::NULL_ENTITY);
		if (tick <= PredictedWalk::LATENCY) {
			// Before any acknowledgement the client's walk is already fading
			// in, while the authority's row still says idle.
			const float weight = store.Get<engine::scene::AnimationTrack>(mine)->Weight;
			CHECK(weight >= previousWeight);
			previousWeight = weight;
			weightAtAck = weight;
			CHECK(store.Get<engine::scene::AnimationTrack>(walk.OwnWalk)->Weight == 0.0f);
		}
	}
	CHECK(weightAtAck > 0.5f);

	// Each footstep the local head crossed fired once, corrections and the
	// authority's late crossings included: two markers a cycle, at a quarter
	// and three quarters.
	const Entity mine = walk.LocalTrack(walk.Walk);
	const auto &row = *store.Get<engine::scene::AnimationTrack>(mine);
	const float cycles = static_cast<float>(row.LoopCount) + row.TimePosition;
	CAPTURE(cycles);
	CHECK(cycles > 1.5f);
	CHECK(footsteps == walk.Crossings(mine, {0.25f, 0.75f}));
	CHECK(authorityEvents == 0);

	// Another player's replicated track is exactly what was sent, and nothing
	// of this client's sits under their animator.
	const auto &otherAfter = *store.Get<engine::scene::AnimationTrack>(otherWalk);
	CHECK(otherAfter.TimePosition == otherBefore.TimePosition);
	CHECK(otherAfter.Weight == otherBefore.Weight);
	CHECK(otherAfter.Playing == otherBefore.Playing);
	bool foreign = false;
	store.EachChild(otherAnimator, [&](Entity child) { foreign = foreign || Store::IsPredicted(child); });
	CHECK_FALSE(foreign);
}

TEST_CASE(
	"a graph and clip the authority swaps reach the predicting client's own tracks",
	"[client][replication][prediction][animation]"
) {
	Replica replica;
	PredictedWalk walk(replica);
	Store &store = replica.World;

	// A graph module in ReplicatedStorage, where both sides can require it:
	// one Move state on the "Walk" clip, matched to 6 studs a second where the
	// default graph matches the walk to 8.
	engine::script::SourceCache cache = *store.Resource<engine::script::SourceCache>();
	cache.Set(engine::core::Name("WalkGraph.luau"), R"(
local PlayerModule = game:GetService('StarterPlayer'):FindFirstChild('StarterPlayerScripts'):FindFirstChild('PlayerModule')
local G = require(PlayerModule:FindFirstChild('AnimationGraph'))
return G.Output({
	G.StateMachine({
		Initial = 'Idle',
		States = {
			Idle = G.Clip('Idle', { Looped = true }),
			Move = G.Clip('Walk', { Looped = true, SpeedParameter = 'Speed', ReferenceSpeed = 6 }),
		},
		Transitions = {
			{ From = '*', To = 'Move', When = { Parameter = 'Speed', Above = 0.5 }, Duration = 0.1 },
			{ From = '*', To = 'Idle', When = { Parameter = 'Speed', Below = 0.5 }, Duration = 0.1 },
		},
	}),
})
)");
	store.SetResource(cache);
	const Entity module = engine::script::MakeModule(store, "WalkGraph.luau", "WalkGraph");
	REQUIRE(module != engine::ecs::NULL_ENTITY);
	REQUIRE(store.SetParent(module, walk.Storage));

	// The authority's VM. It shares this store only so its writes need no
	// transport: they are made in one call with minting allowed for that call,
	// which is how one snapshot delivers them (client.replica.arrival carries
	// the same writes over a real connection).
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfServer();
	const auto authority = engine::script::MakeRuntime(store, engine::script::Language::Luau, limits);
	REQUIRE(authority != nullptr);
	walk.Begin();

	Entity stride = engine::ecs::NULL_ENTITY;
	constexpr int SWAP = 40;
	constexpr int TICKS = 160;
	int footsteps = 0;
	int staleEvents = 0;
	for (int tick = 1; tick <= TICKS; ++tick) {
		if (tick == SWAP) {
			// Walk becomes a new Animation (the Run buffer, with its
			// footsteps, under a fresh unparented Animation) and the graph
			// becomes the module, on the authority only. The client calls
			// nothing.
			store.SetAdoptOnly(false);
			const bool swapped = authority->Run(R"(
local PlayerModule = game:GetService('StarterPlayer'):FindFirstChild('StarterPlayerScripts'):FindFirstChild('PlayerModule')
local Animate = require(PlayerModule:FindFirstChild('CharacterController'):FindFirstChild('Animate'))
local clips = require(PlayerModule:FindFirstChild('Animations')).Get()
local stride = Instance.new('Animation')
stride.Name = 'Stride'
stride.RigId = 'R6'
stride.AnimationBuffer = clips.Run.AnimationBuffer
Animate.SetClip('Walk', stride)
Animate.SetGraph(game:GetService('ReplicatedStorage'):FindFirstChild('WalkGraph'))
)");
			store.SetAdoptOnly(true);
			INFO(authority->LastError());
			REQUIRE(swapped);
			const Entity published = store.FindFirstChild(walk.Storage, "AnimateGraph");
			REQUIRE(published != engine::ecs::NULL_ENTITY);
			stride = store.FindFirstChild(
				store.FindFirstChild(store.FindFirstChild(published, "Clips"), "Walk"), "Stride"
			);
			REQUIRE(stride != engine::ecs::NULL_ENTITY);
		}
		for (const auto &event : walk.Tick(tick)) {
			if (event.Kind != engine::scene::AnimationEventKind::MarkerReached) continue;
			if (tick >= SWAP && event.Track == walk.LocalTrack(stride))
				footsteps++;
			else if (tick >= SWAP)
				staleEvents++;
		}
		if (tick < SWAP) {
			CHECK(walk.LocalTrack(walk.Walk) != engine::ecs::NULL_ENTITY);
		} else if (tick >= SWAP + 2) {
			// The old walk is gone and the swapped clip plays in its place.
			CHECK(walk.LocalTrack(walk.Walk) == engine::ecs::NULL_ENTITY);
			REQUIRE(walk.LocalTrack(stride) != engine::ecs::NULL_ENTITY);
		}
	}

	// The module's graph drives the track: at 6 studs a second its reference
	// speed plays the clip at rate 1, where the default graph would play 0.75.
	const Entity mine = walk.LocalTrack(stride);
	const auto &row = *store.Get<engine::scene::AnimationTrack>(mine);
	CHECK(row.Speed == Approx(1.0f).margin(0.05f));
	CHECK(row.Weight > 0.9f);

	// Each footstep of the swapped clip fired once (the Run buffer's markers
	// are at a quarter and three quarters of 0.7 s), and nothing else fired
	// after it.
	const float cycles = static_cast<float>(row.LoopCount) + row.TimePosition / 0.7f;
	CAPTURE(cycles);
	CHECK(cycles > 1.5f);
	CHECK(footsteps == walk.Crossings(mine, {0.175f, 0.525f}));
	CHECK(staleEvents == 0);
}

namespace {
	// Every drawn row by its entity, as a value that takes in all its fields.
	std::map<uint64_t, uint64_t> SignedRows(const Replica &replica) {
		std::map<uint64_t, uint64_t> rows;
		for (const engine::scene::DrawInstance &row : replica.Instances())
			REQUIRE(rows.emplace(row.Source, engine::scene::SignatureOf(std::span(&row, 1))).second);
		return rows;
	}
}

TEST_CASE("a picture that keeps its rows shows what a full build shows", "[client][replication]") {
	const uint32_t seed = GENERATE(1u, 2u, 3u, 4u);
	CAPTURE(seed);
	std::mt19937 random(seed);
	const auto below = [&](uint32_t limit) { return static_cast<uint32_t>(random() % limit); };

	Replica replica;
	Store &world = replica.World;
	const Entity root = replica.SpawnMoving(3.0f);
	const Entity body = replica.SpawnMoving(9.0f);
	std::vector<Entity> parts;
	for (int index = 0; index < 160; index++)
		parts.push_back(replica.Spawn());
	for (int index = 0; index < 4; index++) {
		engine::scene::CharacterLimb limb;
		limb.Root = root;
		limb.Offset = CFrame(Vector3{static_cast<float>(index), 1.0f, 0.0f});
		world.Set(parts[static_cast<size_t>(index)], limb);
	}

	uint64_t tick = 0;
	for (int step = 0; step < 400; step++) {
		CAPTURE(step);
		// A link that stalls now and then, so bodies are carried past their last pose.
		if (step % 4 == 0 && step % 90 < 70) {
			tick++;
			world.ClearChanges();
			for (const Entity moving : {root, body})
				world.GetMutable<Transform>(moving)->Frame =
					CFrame(Vector3{static_cast<float>(tick) * 0.1f, 0.0f, 0.0f});
			if (below(3) == 0) {
				const Entity moved = parts[below(static_cast<uint32_t>(parts.size()))];
				world.Set(moved, Transform{CFrame(Vector3{static_cast<float>(below(50)), 2.0f, 0.0f})});
			}
			client::RecordReplicatedTick(world, tick);
		}
		if (below(3) == 0) {
			const size_t at = below(static_cast<uint32_t>(parts.size()));
			const Entity part = parts[at];
			switch (below(12)) {
			case 0:
				world.GetMutable<Visual>(part)->Visible ^= true;
				break;
			case 1:
				world.GetMutable<Visual>(part)->Tint.R = static_cast<float>(below(100)) / 100.0f;
				break;
			case 2:
				world.Set(part, engine::scene::LocalTransparency{static_cast<float>(below(5)) * 0.25f});
				break;
			case 3:
				world.Set(part, Tags{below(8)});
				break;
			case 4:
				world.Set(part, Bounds{Vector3{1.0f, static_cast<float>(1 + below(4)), 1.0f}});
				break;
			case 5:
				world.Set(part, engine::scene::OutsideWorld{});
				break;
			case 6:
				world.Remove<engine::scene::OutsideWorld>(part);
				break;
			case 7:
				world.Set(part, engine::scene::Motion{Vector3{2.0f, 0.0f, 0.0f}, Vector3{}});
				break;
			case 8:
				world.Set(part, engine::scene::PlacementCut{below(100)});
				break;
			case 9:
				world.Destroy(part);
				client::ForgetReplicatedRows(world, std::span(&part, 1));
				parts[at] = replica.Spawn();
				break;
			case 10:
				world.Set(part, engine::scene::LocalReveal{static_cast<float>(below(2))});
				break;
			default:
				world.Set(part, engine::scene::NetworkOwner{});
				break;
			}
		}

		replica.Draw();
		const std::map<uint64_t, uint64_t> kept = SignedRows(replica);
		const uint64_t revision = world.Resource<DrawList>()->RowsRevision;
		client::RebuildReplicatedRows(world);
		world.SetFrame(0.0f, 0.0f);
		replica.Systems.RunPhases(world, Phase::PreRender, Phase::PreRender);
		CHECK(world.Resource<DrawList>()->RowsRevision != revision);
		REQUIRE(kept == SignedRows(replica));
	}
}

TEST_CASE("a replica makes again only the rows that changed", "[client][replication]") {
	Replica replica;
	Store &world = replica.World;
	std::vector<Entity> parts;
	for (int index = 0; index < 200; index++)
		parts.push_back(replica.Spawn());
	client::RecordReplicatedTick(world, 1);
	replica.DrawFrames(3 * FRAMES_PER_TICK);
	// The marks of rows that have just arrived, which name every one of them.
	world.ClearChanges();
	replica.Draw();

	const DrawList &list = *world.Resource<DrawList>();
	const uint64_t still = list.RowsRevision;
	uint64_t made = list.RowsMade;
	replica.DrawFrames(8);
	CHECK(list.RowsRevision == still);
	CHECK(list.RowsMade == made);

	// One part moves: it is made for each picture of its glide, and nothing else is.
	world.ClearChanges();
	replica.Receive(2, parts[7], 1.0f);
	replica.DrawFrames(6 * FRAMES_PER_TICK);
	CHECK(list.RowsRevision != still);
	CHECK(list.RowsMade > made);
	CHECK(list.RowsMade - made <= 6 * FRAMES_PER_TICK);
	CHECK(replica.Drawn(7) == Approx(1.0f));

	made = list.RowsMade;
	const uint64_t rested = list.RowsRevision;
	replica.DrawFrames(8);
	CHECK(list.RowsMade == made);
	CHECK(list.RowsRevision == rested);
}

TEST_CASE(
	"a tick that records only what changed is drawn as one that records it all", "[client][replication]"
) {
	// Every row drawn on every frame, by the entity it stands for.
	const auto play = [](bool everything) {
		std::vector<std::vector<std::pair<uint64_t, float>>> frames;
		Replica replica;
		Store &world = replica.World;
		std::vector<Entity> parts;
		for (int index = 0; index < 60; index++)
			parts.push_back(replica.Spawn());
		for (uint64_t tick = 1; tick <= 60; tick++) {
			world.ClearChanges();
			// Moves, rests longer than the history is kept, and moves again.
			if (tick < 10 || tick > 40)
				world.GetMutable<Transform>(parts[3])->Frame =
					CFrame(Vector3{static_cast<float>(tick), 0, 0});
			if (tick == 12) world.Destroy(parts[10]);
			if (tick == 15) parts.push_back(replica.Spawn());
			if (tick == 20) world.GetMutable<Transform>(parts.back())->Frame = CFrame(Vector3{5, 0, 0});
			auto &buffer = *world.ResourceMutable<SnapshotBuffer>();
			if (everything) {
				// Letting go of a predicted body makes the next tick a whole one.
				buffer.Predict(parts[0]);
				buffer.Predict(engine::ecs::NULL_ENTITY);
			}
			client::RecordReplicatedTick(world, tick);
			CHECK(world.Resource<SnapshotBuffer>()->KeepsStanding());
			for (int frame = 0; frame < FRAMES_PER_TICK; frame++) {
				replica.Draw();
				auto &rows = frames.emplace_back();
				for (const auto &instance : replica.Instances())
					rows.emplace_back(instance.Source, instance.Frame.Position.X);
				std::ranges::sort(rows);
			}
		}
		return frames;
	};
	const auto whole = play(true);
	const auto changed = play(false);
	REQUIRE(whole.size() == changed.size());
	for (size_t frame = 0; frame < whole.size(); frame++) {
		INFO("frame " << frame);
		REQUIRE(changed[frame] == whole[frame]);
	}
}

TEST_CASE("a prediction the authority bears out walks no move again", "[client][replication][prediction]") {
	constexpr float STEP = 1.0f / static_cast<float>(TICK_RATE);
	constexpr size_t LATENCY = 6;
	Replica replica;
	Store &world = replica.World;
	const Entity root = replica.SpawnLocalCharacter();
	const Entity humanoid =
		world
			.Get<engine::scene::Character>(
				engine::scene::CharacterOf(world, world.Resource<engine::scene::LocalPlayer>()->Instance)
			)
			->Humanoid;
	world.SetFrame(STEP, 0.0f);
	world.AdvanceTick(STEP);
	client::RecordReplicatedTick(world, 1);
	client::ReconcileLocalPlayerPrediction(world, 1, {});
	const auto predicted = [&world]() -> const client::LocalPlayerPrediction & {
		const auto *held = world.Resource<client::LocalPlayerPrediction>();
		REQUIRE(held != nullptr);
		REQUIRE(held->Active);
		return *held;
	};

	engine::game::MoveInput move;
	move.Direction = Vector3{1, 0, 0};
	move.StepSeconds = STEP;
	std::vector<client::LocalPlayerPrediction> walked;
	std::vector<engine::replication::Input> sent;
	uint64_t tick = 1;
	// One tick each way: the client walks, and hears where the authority was
	// `LATENCY` moves ago, `off` from what was predicted for then.
	const auto step = [&](const Vector3 &off = {}) {
		world.ClearChanges();
		client::PredictLocalPlayerMove(world, move, STEP);
		walked.push_back(predicted());
		sent.push_back({walked.size(), engine::game::EncodeMoveInput(move)});
		if (walked.size() <= LATENCY) return;
		const client::LocalPlayerPrediction there = walked[walked.size() - 1 - LATENCY];
		CFrame frame = there.Frame;
		frame.Position = frame.Position + off;
		world.Set(root, Transform{frame});
		world.Set(root, engine::scene::Motion{there.Linear, there.Angular});
		world.Set(humanoid, there.Humanoid);
		world.Set(humanoid, there.State);
		client::RecordReplicatedTick(world, ++tick);
		client::ReconcileLocalPlayerPrediction(
			world, tick, std::vector<engine::replication::Input>(sent.end() - LATENCY, sent.end())
		);
	};
	for (int index = 0; index < 20; index++)
		step();
	uint64_t confirmed = predicted().Confirmed;
	uint64_t reconciles = predicted().Totals.Reconciles;
	const float from = predicted().Frame.Position.X;
	for (int index = 0; index < 20; index++)
		step();
	CHECK(predicted().Confirmed == confirmed + 20);
	CHECK(predicted().Totals.Reconciles == reconciles + 20);
	CHECK(predicted().Totals.Corrections == 0);
	CHECK(predicted().Frame.Position.X == Approx(from + 16.0f * STEP * 20).margin(0.01));
	CHECK(predicted().AuthorityTick == tick);

	// Less than the rounding of a published pose is no news, and more is.
	confirmed = predicted().Confirmed;
	step(Vector3{0.02f, 0, 0});
	CHECK(predicted().Confirmed == confirmed + 1);
	const float ahead = predicted().Frame.Position.X;
	step(Vector3{0.5f, 0, 0});
	CHECK(predicted().Confirmed == confirmed + 1);
	CHECK(predicted().Frame.Position.X == Approx(ahead + 0.5f + 16.0f * STEP).margin(0.05));

	// What the walk was not told of may not hide behind it: a body put in the way is
	// met by the moves still pending, and one far off is not looked at.
	walked.clear();
	sent.clear();
	for (int index = 0; index < 20; index++)
		step();
	const auto place = [&world](const Vector3 &at) {
		const Entity wall = world.Create();
		world.Set(wall, Transform{CFrame(at)});
		engine::scene::Collider solid;
		solid.Extent = Vector3{0.5f, 10.0f, 10.0f};
		world.Set(wall, solid);
		return wall;
	};
	confirmed = predicted().Confirmed;
	const Vector3 here = predicted().Frame.Position;
	(void)place(here + Vector3{500.0f, 0, 0});
	step();
	CHECK(predicted().Confirmed == confirmed + 1);
	(void)place(here + Vector3{4.0f, 0, 0});
	step();
	CHECK(predicted().Confirmed == confirmed + 1);
}
