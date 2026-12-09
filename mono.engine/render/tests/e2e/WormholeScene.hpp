#pragma once

// What the wormhole end-to-end suites share on the CPU: a shipped demo loaded
// with physics and wormhole traversal as a host would, and a bare world with
// one mouth pair whose crossings are counted from `scene::WormholeCrossingLog`.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/Runtime.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>

namespace engine::render::test {

	// Points the asset root at the staged tree for one test, as a program does.
	struct StagedAssets {
		std::filesystem::path Previous = core::Paths::Assets();
		StagedAssets() {
			core::Paths::SetAssetsOverride(core::Paths::Base().parent_path() / "assets");
		}
		~StagedAssets() {
			core::Paths::SetAssetsOverride(Previous);
		}
	};

	// A shipped demo loaded with physics, wormhole traversal and a script
	// runtime that is both client and server, ticked at `Rate` a second.
	struct WormholeDemo {
		ecs::Store Store;
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		int Rate;

		WormholeDemo(const char *scene, int rate, const char *name = "wormhole.demo", bool gravity = false)
			: Store(name), Rate(rate) {
			physics::PreparePhysicsWorld(Store);
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterWormholeSystems(Systems);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfBoth();
			std::string error;
			const bool loaded =
				examples::LoadScene(Store, Systems, examples::ExamplePath(scene), error, &Runtime, &limits);
			INFO(scene << ": " << error);
			REQUIRE(loaded);
			REQUIRE(Runtime);
			if (!gravity) REQUIRE(Runtime->Run("workspace.Gravity = 0"));
		}

		void Run(double seconds) {
			for (int tick = 0; tick < int(std::lround(seconds * Rate)); ++tick)
				Systems.Tick(Store, 1.0f / float(Rate));
		}

		size_t Pairs() {
			std::array<scene::WormholeState, scene::MAX_SCENE_WORMHOLES> pairs{};
			return scene::ResolveWormholes(Store, pairs);
		}

		// A sphere `MeshPart` named `name` at `at`, moving at `velocity`,
		// spawned by script the way a demo spawns one.
		ecs::Entity Ball(
			const char *name,
			core::Vector3 at,
			core::Vector3 velocity,
			bool collide = false,
			float size = 0.3f
		) {
			const auto number = [](float value) { return std::to_string(value); };
			const std::string spawn =
				std::string("local ball = Instance.new('MeshPart') ball.Name = '") + name +
				"' ball.MeshId = 'engine.Sphere' ball.CollisionShape = Enum.ShapeKind.Sphere "
				"ball.Anchored = false ball.CanCollide = " +
				(collide ? "true" : "false") + " ball.Size = Vector3.new(" + number(size) + "," +
				number(size) + "," + number(size) + ") ball.Position = Vector3.new(" + number(at.X) + "," +
				number(at.Y) + "," + number(at.Z) +
				") ball.Parent = workspace ball:SetLinearVelocity(Vector3.new(" + number(velocity.X) + "," +
				number(velocity.Y) + "," + number(velocity.Z) + "))";
			INFO(Runtime->LastError());
			REQUIRE(Runtime->Run(spawn));
			const ecs::Entity ball = Store.FindFirstChild(scene::WorkspaceOf(Store), name);
			REQUIRE(ball != ecs::NULL_ENTITY);
			return ball;
		}

		core::Vector3 At(ecs::Entity entity) const {
			return Store.Get<scene::Transform>(entity)->Frame.Position;
		}
	};

	// One mouth pair in a bare world: A at the origin facing +Z, B 100 studs
	// along X with the same frame, so a straight pass leaves B as it entered A.
	// Physics and the wormhole systems run with no gravity at `Rate` a second.
	struct Throat {
		ecs::Store World{"wormhole.throat"};
		ecs::Scheduler Ticks;
		ecs::Entity A;
		ecs::Entity B;
		int Rate;
		float Step;

		Throat(
			scene::WormholeShape shape,
			core::Vector3 size,
			int rate,
			float depth = 0.15f,
			float softness = 0.05f,
			float squash = 1.0f
		)
			: Rate(rate), Step(1.0f / float(rate)) {
			scene::RegisterSceneClasses();
			scene::InstallServices(World);
			physics::PreparePhysicsWorld(World);
			A = Mouth({0.0f, 0.0f, 0.0f});
			B = Mouth({100.0f, 0.0f, 0.0f});
			REQUIRE(World.SetProperty(A, core::Name("Destination"), &B, sizeof(B)));
			auto &mouth = *World.GetMutable<scene::Wormhole>(A);
			mouth.Shape = shape;
			mouth.Size = size;
			mouth.Depth = depth;
			mouth.Softness = softness;
			mouth.Squash = squash;
			Ticks.Add("test.previous", ecs::Phase::PreSimulation, scene::CapturePreviousTransforms);
			physics::RegisterPhysicsSystems(Ticks);
			physics::RegisterWormholeSystems(Ticks);
		}

		ecs::Entity Mouth(core::Vector3 at) {
			const ecs::Entity mouth =
				World.CreateInstance(ecs::Classes::Find(core::Name("Wormhole")), "Mouth");
			World.Set(mouth, scene::Transform{core::CFrame{at}});
			REQUIRE(World.SetParent(mouth, scene::WorkspaceOf(World)));
			return mouth;
		}

		// A simulated ball of `radius`, moving at `velocity`.
		ecs::Entity Ball(core::Vector3 at, core::Vector3 velocity, float radius = 0.1f) {
			scene::PartDesc desc;
			desc.Frame = core::CFrame{at};
			desc.Size = core::Vector3{2 * radius, 2 * radius, 2 * radius};
			desc.Shape = scene::ShapeKind::Sphere;
			desc.Simulated = true;
			const ecs::Entity ball = scene::MakePart(World, desc);
			REQUIRE(World.SetParent(ball, scene::WorkspaceOf(World)));
			World.Set(ball, scene::Motion{velocity, {}});
			return ball;
		}

		void Tick() {
			Ticks.Tick(World, Step);
		}

		// Ticks covering `seconds`, at least one.
		int TicksIn(double seconds) const {
			return std::max(1, int(std::lround(seconds * Rate)));
		}

		void Run(double seconds) {
			for (int tick = 0; tick < TicksIn(seconds); ++tick)
				Tick();
		}

		size_t Count(scene::WormholeCrossingKind kind) const {
			const auto *log = World.Resource<scene::WormholeCrossingLog>();
			if (log == nullptr) return 0;
			return size_t(std::count_if(log->Events.begin(), log->Events.end(), [&](const auto &event) {
				return event.Kind == kind;
			}));
		}

		size_t Crossings() const {
			const auto *log = World.Resource<scene::WormholeCrossingLog>();
			return log == nullptr ? 0 : size_t(log->Total);
		}

		core::Vector3 At(ecs::Entity entity) const {
			return World.Get<scene::Transform>(entity)->Frame.Position;
		}
	};

	// The frame rates every traversal runs at, so a crossing that holds at 60
	// and breaks at 30 or 240 shows a dependence on the frame rate.
	inline constexpr std::array<int, 4> RATES{30, 60, 144, 240};
}
