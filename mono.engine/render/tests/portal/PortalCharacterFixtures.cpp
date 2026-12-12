// Character fixtures: surface face markers on a walked world, and first-person
// body exclusion keeping its shadow.
#include "../RenderFixture.hpp"
#include "RenderTypes.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/render/portal/PortalImageImport.hpp>
#include <engine/render/portal/PortalImageQueue.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/resources/ResourceImage.hpp>
#include <engine/render/resources/ResourceImageQueue.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <array>
#include <cmath>
#include <iostream>
#include <sstream>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.portalcharacterfixtures")
TEST_DEPENDS("engine.scene.cameracontinuation")
TEST_DEPENDS("engine.scene.surfacecameras")
TEST_DEPENDS("engine.physics.movecharacter")
TEST_DEPENDS("engine.render.worldpresentation")

namespace {
	using namespace engine;
	using namespace engine::render::test;
	using core::CFrame;
	using core::Vector3;
	constexpr uint32_t WIDTH = 129, HEIGHT = 97;
	constexpr float STEP = 1.0f / 60;
	constexpr float PI = 3.14159265359f;
	const core::Name PIPELINE("character.fixture.pbr");
	const core::Name CUBE("character.fixture.cube");
	const core::Name WHITE("character.fixture.white");

	// A stand-in for the bound Luau controller, which a render suite does not
	// run: the walk at the intent times `WalkSpeed`, gravity while airborne,
	// through `physics::MoveCharacter`, committed as the step commits.
	void WalkCharacters(ecs::Store &store) {
		std::vector<std::pair<ecs::Entity, ecs::Entity>> walkers;
		store.Each<const scene::Humanoid>([&](ecs::Entity row, const scene::Humanoid &humanoid) {
			const ecs::Entity root = humanoid.RootPart == ecs::NULL_ENTITY ? row : humanoid.RootPart;
			if (store.Has<scene::CharacterRoot>(root) && store.Has<scene::Simulated>(root))
				walkers.emplace_back(row, root);
		});
		const float delta = static_cast<float>(store.Time().Delta);
		for (const auto &[row, root] : walkers) {
			scene::Humanoid humanoid = *store.Get<scene::Humanoid>(row);
			const scene::IntentCommand intent = scene::CommandOf(store, row);
			Vector3 velocity = intent.Move * humanoid.WalkSpeed;
			const scene::Motion *motion = store.Get<scene::Motion>(root);
			velocity.Y = humanoid.Grounded ? 0.0f : (motion ? motion->Linear.Y : 0.0f) - 9.81f * delta;
			physics::CharacterMoveParams params;
			params.GroundEntity = humanoid.Grounded ? humanoid.GroundEntity : ecs::NULL_ENTITY;
			const physics::CharacterMoveResult moved = physics::MoveCharacter(
				store,
				root,
				*store.Get<scene::Collider>(root),
				store.Get<scene::Transform>(root)->Frame,
				velocity,
				delta,
				params
			);
			store.GetMutable<scene::Transform>(root)->Frame = moved.Frame;
			store.Set(root, scene::Motion{moved.Velocity, {}});
			humanoid.Grounded = moved.Grounded;
			humanoid.GroundEntity = moved.GroundEntity;
			humanoid.MoveDirection = intent.Move;
			store.Set(row, humanoid);
		}
	}

	struct Walk {
		ecs::Store World{"character.fixture"};
		ecs::Scheduler Scheduler;
		ecs::Entity Eye, Root, Humanoid, Entrance, Exit;
		// How far behind the head `PlaceEye` puts the eye; zero is first person.
		float Distance = 6;
		Vector3 NearCentre{0, 4, 0}, FarCentre{100, 4, 0};
		CFrame Rotation;
		float Scale;
		bool FirstPerson;
		bool FrontFace;

		Vector3 ToFar(Vector3 point) const {
			return FarCentre + Rotation.VectorToWorldSpace((point - NearCentre) * Scale);
		}
		CFrame ToNear(CFrame frame) const {
			return CFrame(
				NearCentre + Rotation.VectorToObjectSpace(frame.Position - FarCentre) / Scale,
				(Rotation.Inverse() * CFrame(Vector3{}, frame.Rotation())).Rotation()
			);
		}
		ecs::Entity Box(CFrame frame, Vector3 size, core::Color3 tint) {
			scene::PartDesc part;
			part.Frame = frame;
			part.Size = size;
			const auto entity = scene::MakePart(World, part);
			World.SetParent(entity, scene::WorkspaceOf(World));
			World.GetMutable<scene::Visual>(entity)->Tint = tint;
			return entity;
		}
		Walk(bool firstPerson, bool rolled, bool frontFace = false)
			: Rotation(CFrame::Angles(0, 0, rolled ? .63f : 0)), Scale(rolled ? 1.5f : 1),
			  FirstPerson(firstPerson), FrontFace(frontFace) {
			scene::RegisterSceneClasses();
			scene::InstallServices(World);
			render::RegisterPresentationComponents();
			World.SetResource(render::DrawList{});
			physics::PreparePhysicsWorld(World);
			scene::PrepareGravity(World);
			physics::RegisterPhysicsSystems(Scheduler);
			physics::RegisterCharacterSystems(Scheduler);
			Scheduler.Add(
				"test.walk",
				ecs::Phase::PreSimulation,
				WalkCharacters,
				ecs::SystemOrder{{}, {}, {}, {"character.link"}}
			);
			scene::RegisterGravitySystem(Scheduler);
			Scheduler.Add("capture-previous", ecs::Phase::PreSimulation, scene::CapturePreviousTransforms);
			Box(CFrame(Vector3{0, -.5f, 8}), {32, 1, 16}, {.3f, .3f, .3f});
			Box(CFrame(ToFar({0, -.5f, -8}), Rotation.Rotation()),
				Vector3{32, 1, 16} * Scale,
				{.3f, .3f, .3f});
			for (float side : {-1.0f, 1.0f})
				Box(CFrame(ToFar({side * 8, 5, -10}), Rotation.Rotation()),
					Vector3{16, 20, .1f} * Scale,
					side < 0 ? core::Color3{.1f, .3f, .8f} : core::Color3{.1f, .8f, .3f});
			Entrance = Box(
				CFrame(NearCentre + Vector3{0, 0, frontFace ? -.05f : .05f}), {10, 8, .1f}, {.2f, .2f, .2f}
			);
			const CFrame exitRotation = Rotation * CFrame::Angles(0, PI, 0);
			Exit = Box(
				CFrame(
					FarCentre + exitRotation.VectorToWorldSpace({0, 0, (frontFace ? -.05f : .05f) * Scale}),
					exitRotation.Rotation()
				),
				Vector3{10, 8, .1f} * Scale,
				{.2f, .2f, .2f}
			);
			for (const auto &pair : {std::pair{Entrance, Exit}, std::pair{Exit, Entrance}}) {
				const auto camera =
					World.CreateInstance(ecs::Classes::Find(core::Name("SurfaceCamera")), "Mouth");
				World.SetParent(camera, pair.first);
				scene::SurfaceCamera surface;
				surface.Face = frontFace ? scene::NormalId::Back : scene::NormalId::Front;
				World.Set(camera, surface);
			}
			const auto player = scene::AddPlayer(World, "Walker", true);
			const auto model = scene::LoadCharacter(World, player, CFrame(Vector3{0, 0, 2.1f}));
			REQUIRE(model != ecs::NULL_ENTITY);
			const auto rig = *World.Get<scene::Character>(model);
			Root = rig.Root;
			Humanoid = rig.Humanoid;
			World.Each<scene::CharacterLimb, scene::Visual>(
				[](ecs::Entity, const scene::CharacterLimb &, scene::Visual &visual) {
					visual.Tint = {.8f, .1f, .1f};
				}
			);
			Eye = World.CreateInstance(scene::CameraClass(), "PlayerEye");
			auto &lens = *World.GetMutable<scene::Camera>(Eye);
			lens.FieldOfViewRadians = 1.0471975512f;
			lens.NearPlane = .05f;
			lens.FarPlane = 64;
			World.SetResource(scene::ActiveCamera{Eye, static_cast<float>(WIDTH) / HEIGHT});
			Distance = firstPerson ? 0 : 6;
			World.SetResource(scene::InputState{});
			// What the camera script's automatic subject does for a local player.
			REQUIRE(World.SetProperty(Eye, core::Name("CameraSubject"), &Humanoid, sizeof(Humanoid)));
			PlaceEye();
			ecs::Entity selected;
			REQUIRE(World.GetProperty(Eye, core::Name("CameraSubject"), &selected, sizeof(selected)));
			REQUIRE(selected == Humanoid);
			REQUIRE_FALSE(World.Has<scene::Transform>(Humanoid));
			REQUIRE(scene::CameraSubjectRoot(World, Eye) == Root);
		}
		// The eye the default camera script places: on the head in first person,
		// `Distance` behind it otherwise, turned with the body so it follows the
		// root through a portal, rolled slightly so a mapped basis shows.
		void PlaceEye() {
			const CFrame root = World.Get<scene::Transform>(Root)->Frame;
			const CFrame orientation = CFrame(Vector3{}, root.Rotation()) * CFrame::Angles(0, 0, .17f);
			const Vector3 head = root.Position + root.UpVector() * 1.5f;
			World.Set(
				Eye,
				scene::Transform{CFrame(head - orientation.LookVector() * Distance, orientation.Rotation())}
			);
		}
		void Present() {
			World.SetFrame(STEP, 1);
			PlaceEye();
			(void)scene::PoseCharacters(World);
			(void)scene::AimSurfaceCameras(World);
			(void)scene::SyncRendered(World);
			render::CollectInstances(World);
		}
		void Tick(bool moving) {
			// What `Player:Move(forward, true)` records for the local player.
			REQUIRE(scene::SetLocalMove(World, Vector3{0, 0, moving ? -1.0f : 0.0f}, true));
			(void)scene::ApplyLocalIntent(World);
			Scheduler.Tick(World, STEP);
			Present();
		}
	};

	graph::PipelineDocument Install(render::Renderer &renderer) {
		auto document = graph::DefaultPbrDocument();
		const core::Name observer("character-fixture-capture");
		graph::NodeKindSpec spec;
		spec.Kind = observer;
		spec.Scope = graph::NodeScope::Frame;
		spec.Queue = graph::ExecutionQueue::Cpu;
		spec.Category = graph::NodeCategory::Output;
		spec.Inputs.push_back({.Name = core::Name("tonemapped"), .Kind = graph::ResourceKind::Texture});
		REQUIRE(graph::RegisterNodeKind(std::move(spec)));
		REQUIRE(renderer.InstallNodeHandler(observer, [](const graph::RunContext &) { return true; }));
		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = observer,
			 .NodeKind = observer,
			 .Scope = graph::NodeScope::Frame}
		);
		document.Record(
			{.Kind = graph::EditKind::Reads,
			 .Target = core::Name("tonemapped"),
			 .Key = core::Name("tonemapped")}
		);
		graph::RenderGraph graph;
		core::Name offender;
		REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(PIPELINE, graph));
		REQUIRE(renderer.AddMesh(CUBE, assets::MakeBuiltin(assets::BuiltinMesh::Cube)));
		assets::TextureData white;
		white.Width = white.Height = 1;
		white.Format = assets::TextureFormat::RGBA8;
		white.Pixels.assign(4, std::byte{255});
		REQUIRE(renderer.AddTexture(WHITE, white));
		return document;
	}
}

TEST_CASE(
	"player collection leaves surface face markers to explicit inspection",
	"[render][presentation][portal-markers]"
) {
	Walk walk(true, false);
	for (unsigned frame = 0; frame < 3; frame++) {
		if (frame == 2)
			walk.Tick(true);
		else
			walk.Present();
		const auto &draw = *walk.World.Resource<render::DrawList>();
		CHECK(std::count_if(draw.Instances.begin(), draw.Instances.end(), [&](const auto &row) {
				  return row.Source == walk.Entrance.Id || row.Source == walk.Exit.Id;
			  }) == 2);
		CHECK(std::none_of(draw.Instances.begin(), draw.Instances.end(), [&](const auto &row) {
			return walk.World.Has<scene::SurfaceCamera>(ecs::Entity{row.Source});
		}));
	}
	std::vector<scene::DrawInstance> inspection;
	REQUIRE(scene::AppendSurfaceFaceMarkers(walk.World, inspection) == 2);
	CHECK(inspection.size() == 2);
}

// First-person body exclusion retains its shadow on the world.
static void CheckBodyShadowRetained(FixtureDevice &fixture, bool imported) {
	CAPTURE(imported);
	const std::array<uint32_t, 1> hiddenRows{0};
	(void)Install(fixture.Render);
	std::array<scene::DrawInstance, 3> rows{};
	for (size_t index = 0; index < rows.size(); ++index) {
		rows[index].Source = index + 1;
		rows[index].Mesh = CUBE;
		rows[index].Texture = WHITE;
	}
	rows[0].Rig = imported ? 0 : 7;
	if (imported) rows[0].SourceWorld = core::Name("foreign.body");
	rows[0].Frame.Position = {0, 1, -6};
	rows[0].HalfExtent = {.75f, 1, .5f};
	rows[0].Tint = {0, 0, 1};
	// A second caster keeps the negative control from reading a skipped pass's stale map.
	rows[1].Frame.Position = {0, -.1f, -6};
	rows[1].HalfExtent = {8, .1f, 8};
	rows[1].Tint = {1, 1, 1};
	rows[2].Frame.Position = {0, 1, -12};
	rows[2].HalfExtent = {8, 4, .1f};
	rows[2].Tint = {1, 0, 0};
	rows[2].CastShadow = false;
	render::SceneTarget target{WIDTH, HEIGHT};
	render::View view;
	view.World = 1901;
	view.WorldName = core::Name("eye-body.shadow");
	view.Pipeline = PIPELINE;
	view.Target = &target;
	view.Instances = rows;
	view.CameraFrame = CFrame::LookAt({0, 3, 3}, {0, 1, -6});
	view.OverrideLighting = true;
	view.Lighting.Direction = Vector3{.4f, -1, .2f}.Unit();
	view.Lighting.Ambient = {.1f, .1f, .1f};
	view.Lighting.OutdoorAmbient = view.Lighting.Ambient;
	view.Lighting.Direct = {.8f, .8f, .8f};
	std::vector<std::byte> initialDepth, previousColour;
	for (int phase = 0; phase < 3; ++phase) {
		CAPTURE(phase);
		view.EyeRig = phase != 0 && !imported ? 7 : 0;
		view.EyeHiddenRows = phase != 0 && imported ? std::span(hiddenRows) : std::span<const uint32_t>{};
		rows[0].CastShadow = phase != 2;
		render::OverlayImage overlay;
		fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto depth = CaptureResource(
			fixture.Render,
			core::Name("shadow"),
			0,
			render::SHADOW_RESOLUTION,
			render::SHADOW_RESOLUTION,
			ImageFormat::R32Float
		);
		size_t written = 0;
		for (size_t index = 0; index < depth.Bytes.size(); index += sizeof(float)) {
			float value = 0;
			std::memcpy(&value, depth.Bytes.data() + index, sizeof(value));
			written += std::isfinite(value) && value >= 0 && value < 1;
		}
		REQUIRE(written > 1000);
		if (phase == 0)
			initialDepth = depth.Bytes;
		else {
			const bool same = depth.Bytes == initialDepth;
			CHECK(same == (phase == 1));
		}
		const auto colour = CaptureResource(
			fixture.Render, core::Name("composed-image"), 0, WIDTH, HEIGHT, ImageFormat::Bgra8Unorm
		);
		const std::array phaseNames{"visible", "hidden", "unshadowed"};
		WriteImagePreview(
			core::Paths::Base() / (std::string("eye-body-shadow-") + phaseNames[phase] + ".ppm"),
			colour.View()
		);
		if (phase > 0) {
			size_t changed = 0;
			for (uint32_t y = 0; y < HEIGHT; ++y)
				for (uint32_t x = 0; x < WIDTH; ++x) {
					const size_t at = y * colour.RowStrideBytes + x * 4;
					changed += std::memcmp(colour.Bytes.data() + at, previousColour.data() + at, 3) != 0;
				}
			CAPTURE(changed);
			CHECK(changed > 10);
		}
		previousColour = colour.Bytes;
	}
}

TEST_CASE(
	"first-person body exclusion retains its shadow on the world",
	"[render][gpu][portal-character][eye-body][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	for (const bool imported : {false, true})
		CheckBodyShadowRetained(fixture, imported);
}
