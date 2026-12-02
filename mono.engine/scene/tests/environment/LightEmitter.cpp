#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/environment/LightEmitter.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <vector>

using engine::core::CFrame;
using engine::core::Color3;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::Attachment;
using engine::scene::Bounds;
using engine::scene::LightEmitter;
using engine::scene::LightEmitterShapeStyle;
using engine::scene::ShaderLens;
using engine::scene::ShaderLensState;
using engine::scene::Transform;

TEST_SUITE_ID("engine.scene.lightemitter")

namespace {
	Entity Create(Store &store, std::string_view className) {
		return store.CreateInstance(engine::ecs::Classes::Find(Name(className)), className);
	}
}

TEST_CASE("a light field takes its place and surface radius from its parent", "[scene][light-emitter]") {
	engine::scene::RegisterSceneClasses();
	Store store("light-emitter.parent");
	const Entity part = Create(store, "Part");
	store.Set(part, Transform{CFrame(Vector3{1.0f, 2.0f, 3.0f})});
	store.Set(part, Bounds{Vector3{4.0f, 2.5f, 6.0f}});
	const Entity glow = Create(store, "LightEmitter");
	REQUIRE(store.SetParent(glow, part));

	LightEmitter emitter{.Colour = Color3{2.0f, 0.5f, -1.0f}, .Brightness = 3.0f, .Range = 1.0f};
	ShaderLensState state;

	SECTION("a volume glow is brightest at the centre") {
		REQUIRE(engine::scene::ResolveLightEmitter(store, glow, emitter, state));
		CHECK(state.Shader == engine::scene::LightFieldShader());
		CHECK(state.Frame.Position == Vector3{1.0f, 2.0f, 3.0f});
		CHECK(state.InnerRadius == 0.0f);
		CHECK(state.Radius == 1.0f);
		CHECK(state.Strength == 3.0f);
		CHECK(state.Colour == Color3{1.0f, 0.5f, 0.0f});
	}

	SECTION("a surface glow sits on the inscribed sphere and reaches past it") {
		emitter.ShapeStyle = LightEmitterShapeStyle::Surface;
		REQUIRE(engine::scene::ResolveLightEmitter(store, glow, emitter, state));
		CHECK(state.InnerRadius == 2.5f);
		CHECK(state.Radius == 2.5f);
	}

	SECTION("an attachment parent is a point") {
		const Entity attachment = Create(store, "Attachment");
		store.Set(attachment, Attachment{CFrame{}, CFrame(Vector3{7.0f, 8.0f, 9.0f})});
		REQUIRE(store.SetParent(glow, attachment));
		emitter.ShapeStyle = LightEmitterShapeStyle::Surface;
		REQUIRE(engine::scene::ResolveLightEmitter(store, glow, emitter, state));
		CHECK(state.Frame.Position == Vector3{7.0f, 8.0f, 9.0f});
		CHECK(state.InnerRadius == 0.0f);
	}

	SECTION("dark, disabled, reachless and unparented fields are not drawn") {
		LightEmitter dark = emitter;
		dark.Brightness = 0.0f;
		CHECK_FALSE(engine::scene::ResolveLightEmitter(store, glow, dark, state));
		LightEmitter off = emitter;
		off.Enabled = false;
		CHECK_FALSE(engine::scene::ResolveLightEmitter(store, glow, off, state));
		LightEmitter reachless = emitter;
		reachless.Range = 0.0f;
		CHECK_FALSE(engine::scene::ResolveLightEmitter(store, glow, reachless, state));
		REQUIRE(store.SetParent(glow, engine::ecs::NULL_ENTITY));
		CHECK_FALSE(engine::scene::ResolveLightEmitter(store, glow, emitter, state));
	}
}

TEST_CASE("light fields compose after every lens and demand their program", "[scene][light-emitter]") {
	engine::scene::RegisterSceneClasses();
	Store store("light-emitter.order");
	const Entity part = Create(store, "Part");
	const Entity glow = Create(store, "LightEmitter");
	REQUIRE(store.SetParent(glow, part));

	const Entity lens = Create(store, "GravitationalLens");
	store.GetMutable<ShaderLens>(lens)->Priority = 50;

	std::array<ShaderLensState, engine::scene::MAX_SCENE_SHADER_LENSES> resolved;
	REQUIRE(engine::scene::ResolveShaderLenses(store, resolved) == 2);
	CHECK(resolved[0].Shader == Name("gravitational-lens"));
	CHECK(resolved[0].Colour == Color3{1.0f, 1.0f, 1.0f});
	CHECK(resolved[1].Shader == engine::scene::LightFieldShader());

	std::vector<Name> demanded;
	REQUIRE(engine::scene::DemandedLensShaders(store, demanded) == 2);
	CHECK(std::find(demanded.begin(), demanded.end(), engine::scene::LightFieldShader()) != demanded.end());
	CHECK(engine::scene::IsBuiltInLensShader("light-field"));

	// A lens alone never brings the glow program with it.
	store.GetMutable<LightEmitter>(glow)->Enabled = false;
	REQUIRE(engine::scene::DemandedLensShaders(store, demanded) == 1);
	CHECK(demanded[0] == Name("gravitational-lens"));
}

TEST_CASE("light emitter properties are scriptable", "[scene][light-emitter]") {
	engine::scene::RegisterSceneClasses();
	Store store("light-emitter.properties");
	const Entity glow = Create(store, "LightEmitter");

	const Name surface("Surface");
	REQUIRE(store.SetProperty(glow, Name("ShapeStyle"), &surface, sizeof(surface)));
	CHECK(store.Get<LightEmitter>(glow)->ShapeStyle == LightEmitterShapeStyle::Surface);
	const Name unknown("Cube");
	CHECK_FALSE(store.SetProperty(glow, Name("ShapeStyle"), &unknown, sizeof(unknown)));

	const float brightness = -4.0f;
	REQUIRE(store.SetProperty(glow, Name("Brightness"), &brightness, sizeof(brightness)));
	CHECK(store.Get<LightEmitter>(glow)->Brightness == 0.0f);

	const Color3 colour{0.25f, 0.5f, 0.75f};
	REQUIRE(store.SetProperty(glow, Name("Color"), &colour, sizeof(colour)));
	CHECK(store.Get<LightEmitter>(glow)->Colour == colour);
}
