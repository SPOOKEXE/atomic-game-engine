// What a `RenderCamera` asks for, read without a device.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/CameraGround.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scene.rendercameras")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::PassStage;
using engine::scene::RenderCamera;
using engine::scene::RenderPass;

namespace {
	Store Fresh(const char *name) {
		engine::scene::RegisterSceneComponents();
		return Store(name);
	}

	Entity AddPass(Store &store, Entity parent, const char *shader, int32_t order) {
		const Entity pass = store.CreateInstance(engine::scene::RenderPassClass(), shader);
		REQUIRE(store.SetParent(pass, parent));
		auto *held = store.GetMutable<RenderPass>(pass);
		REQUIRE(held != nullptr);
		held->Shader = Name(shader);
		held->Order = order;
		return pass;
	}
}

TEST_CASE("a render camera is a Camera with a stable picture name", "[scene][render-camera]") {
	Store store = Fresh("render-camera");
	const Entity camera = store.CreateInstance(engine::scene::RenderCameraClass(), "Monitor");
	CHECK(engine::ecs::Classes::IsA(store.ClassOf(camera), engine::ecs::Classes::Find(Name("Camera"))));
	REQUIRE(store.Get<engine::scene::Camera>(camera) != nullptr);
	REQUIRE(store.Get<engine::scene::Transform>(camera) != nullptr);

	const Name content = engine::scene::RenderCameraContentName(store, camera);
	CHECK(content.Text() == "render-camera://" + std::to_string(camera.Id));
	CHECK(engine::scene::IsRenderCameraContent(content.Text()));
	Name read;
	REQUIRE(store.GetProperty(camera, Name("ContentId"), &read, sizeof(read)));
	CHECK(read == content);

	const uint32_t before = store.Get<RenderCamera>(camera)->Requests;
	CHECK(engine::scene::RequestCameraRender(store, camera));
	CHECK(store.Get<RenderCamera>(camera)->Requests == before + 1);

	const Entity plain = store.CreateInstance(engine::ecs::Classes::Find(Name("Camera")), "Plain");
	CHECK_FALSE(engine::scene::RequestCameraRender(store, plain));
	CHECK_FALSE(engine::scene::RenderCameraContentName(store, plain).IsValid());
}

TEST_CASE("a render camera runs its own passes after the world's", "[scene][render-camera]") {
	Store store = Fresh("render-camera-passes");
	const Entity camera = store.CreateInstance(engine::scene::RenderCameraClass(), "Monitor");
	AddPass(store, camera, "second", 2);
	AddPass(store, camera, "first", 1);

	engine::scene::WorldLighting world;
	world.Passes[0].Shader = Name("world");
	world.PassCount = 1;

	auto lighting = world;
	engine::scene::ResolveCameraPasses(store, camera, lighting);
	REQUIRE(lighting.PassCount == 3);
	CHECK(lighting.Passes[0].Shader == Name("world"));
	CHECK(lighting.Passes[1].Shader == Name("first"));
	CHECK(lighting.Passes[2].Shader == Name("second"));

	store.GetMutable<RenderCamera>(camera)->WorldPasses = false;
	lighting = world;
	engine::scene::ResolveCameraPasses(store, camera, lighting);
	REQUIRE(lighting.PassCount == 2);
	CHECK(lighting.Passes[0].Shader == Name("first"));

	store.GetMutable<RenderCamera>(camera)->WorldPasses = true;
	lighting = world;
	lighting.PassCount = lighting.Passes.size();
	engine::scene::ResolveCameraPasses(store, camera, lighting);
	CHECK(lighting.PassCount == engine::scene::MAX_RENDER_PASSES);
}

TEST_CASE("a snapshot keeps every field of a render pass", "[scene][render-camera][snapshot]") {
	Store store = Fresh("render-pass-snapshot");
	const Entity pass = store.CreateInstance(engine::scene::RenderPassClass(), "Pass");
	auto *held = store.GetMutable<RenderPass>(pass);
	held->Shader = Name("grain");
	held->Output = Name("mask");
	held->Stage = PassStage::Transparent;
	held->ScreenFixed = true;
	held->Scale = 0.5f;
	held->Order = 7;
	held->Parameters[3] = 2.5f;
	held->ParameterMask = 8;

	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	Store loaded = Fresh("render-pass-snapshot-loaded");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(loaded.Load(reader));
	const auto *back = loaded.Get<RenderPass>(pass);
	REQUIRE(back != nullptr);
	CHECK(back->Shader == Name("grain"));
	CHECK(back->Output == Name("mask"));
	CHECK(back->Stage == PassStage::Transparent);
	CHECK(back->ScreenFixed);
	CHECK(back->Scale == 0.5f);
	CHECK(back->Order == 7);
	CHECK(back->Parameters[3] == 2.5f);
	CHECK(back->ParameterMask == 8);
}

TEST_CASE("a camera tells how much smooth ground its last picture has", "[scene][render-camera]") {
	Store store = Fresh("camera-ground");
	const Entity camera = store.CreateInstance(engine::scene::RenderCameraClass(), "Scout");
	const auto read = [&] {
		engine::scene::CameraGround ground;
		REQUIRE(store.GetProperty(camera, Name("GroundReady"), &ground.Whole, sizeof(bool)));
		REQUIRE(store.GetProperty(camera, Name("GroundFineWithin"), &ground.FineWithin, sizeof(float)));
		REQUIRE(store.GetProperty(camera, Name("GroundChunks"), &ground.Chunks, sizeof(int32_t)));
		REQUIRE(store.GetProperty(camera, Name("GroundChunksWaiting"), &ground.Waiting, sizeof(int32_t)));
		return ground;
	};
	// Nothing drew it yet.
	CHECK(read() == engine::scene::CameraGround{});

	engine::scene::CameraGround shown;
	shown.Chunks = 312, shown.Waiting = 40, shown.FineWithin = 200.0f;
	engine::scene::NoteCameraGround(store, camera, shown);
	CHECK(read() == shown);
	shown.Waiting = 0, shown.Whole = true;
	engine::scene::NoteCameraGround(store, camera, shown);
	CHECK(read() == shown);

	// Only a host says so.
	const bool wanted = false;
	CHECK_FALSE(store.SetProperty(camera, Name("GroundReady"), &wanted, sizeof(wanted)));
	// Others than cameras have none, and a camera that is gone is left alone.
	const Entity pass = AddPass(store, camera, "Grade", 1);
	engine::scene::NoteCameraGround(store, pass, shown);
	CHECK_FALSE(store.Has<engine::scene::CameraGround>(pass));
	store.Destroy(camera);
	engine::scene::NoteCameraGround(store, camera, shown);
	CHECK_FALSE(store.Has<engine::scene::CameraGround>(camera));
}
