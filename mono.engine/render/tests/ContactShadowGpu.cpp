// The shade of things too small for a shadow map, found in the picture itself, and what the
// hollows of a material keep of the sun. See `contact-shadow.glsl`.

#include "StageFixture.hpp"
#include "foliage/FoliageShapes.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/RenderFeatures.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.contactshadow")
TEST_DEPENDS("engine.render.suncasters")

namespace {
	// A floor seen from two metres off under a sun low in the west, so shade falls to the east.
	// A blade stands on it that is a fifth of a texel of the near shadow map wide.
	struct GrassStage : Stage {
		static constexpr float HEIGHT = 0.12f;
		enum Thing : size_t { FLOOR, BLADE };

		GrassStage(uint32_t width = 640, uint32_t height = 360) : Stage(width, height) {
			Use(Raster());
			View.CameraFrame = core::CFrame::LookAt({0.0f, 1.2f, 1.6f}, {0.0f, 0.0f, 0.0f});
			View.Camera.FieldOfViewRadians = 0.7f;
			View.Camera.FarPlane = 500.0f;
			View.Lighting.Direct = {0.9f, 0.9f, 0.9f};
			View.Lighting.Direction = core::Vector3{0.8f, -0.6f, 0.0f}.Unit();
			View.Lighting.Ambient = {0.1f, 0.1f, 0.1f};
			View.Lighting.RenderFeatures.Disable |= scene::FeatureBit(scene::RenderFeature::AmbientOcclusion);
			View.Lighting.SunShadows.ContactLength = 0.3f;
			Put({0.0f, -0.5f, 0.0f}, {300.0f, 0.5f, 300.0f});
			Put({0.0f, HEIGHT * 0.5f, 0.0f}, {0.01f, HEIGHT * 0.5f, 0.015f});
		}

		scene::DrawInstance &Put(core::Vector3 at, core::Vector3 half) {
			scene::DrawInstance row;
			row.Source = Rows.size() + 1;
			row.Texture = core::Name("stage.white");
			row.Frame.Position = at;
			row.HalfExtent = half;
			row.Tint = {0.6f, 0.6f, 0.6f};
			row.SpecularFactor = 0.0f;
			return Rows.emplace_back(row);
		}

		HdrImage Shown() {
			for (int frame = 0; frame < 2; ++frame)
				REQUIRE(Draw().Submitted);
			return Capture("image-export");
		}

		// How bright the picture is about a place of the world.
		float Light(const HdrImage &image, core::Vector3 place) const {
			const core::Vector3 seen = View.CameraFrame.PointToObjectSpace(place);
			const float half = std::tan(View.Camera.FieldOfViewRadians * 0.5f) * -seen.Z;
			const float x =
				(seen.X / half * float(image.Height) / float(image.Width) * 0.5f + 0.5f) * float(image.Width);
			const float y = (0.5f - seen.Y / half * 0.5f) * float(image.Height);
			float sum = 0.0f;
			for (int down = -1; down <= 1; ++down)
				for (int across = -1; across <= 1; ++across)
					sum += image.At(uint32_t(int(x) + across), uint32_t(int(y) + down)).g;
			return sum / 9.0f;
		}
	};
}

TEST_CASE("a blade of grass shades the ground behind it and nothing else", "[render][shadow][gpu]") {
	GrassStage stage;
	float &reach = stage.View.Lighting.SunShadows.ContactLength;
	const HdrImage with = stage.Shown();
	with.Save("contact blade");
	reach = 0.0f;
	const HdrImage without = stage.Shown();
	without.Save("contact none");

	const core::Vector3 behind{0.05f, 0.0f, 0.0f}, before{-0.05f, 0.0f, 0.0f}, open{0.0f, 0.0f, 0.4f};
	const float lit = stage.Light(without, open);
	INFO("open ground " << lit << ", behind the blade " << stage.Light(with, behind));
	REQUIRE(lit > 0.2f);
	// The map has no texel for it.
	CHECK(stage.Light(without, behind) > 0.9f * lit);
	CHECK(stage.Light(with, behind) < 0.6f * lit);
	CHECK(stage.Light(with, before) > 0.97f * lit);
	CHECK(stage.Light(with, open) > 0.97f * lit);
	// Never darker than without any sun.
	const core::Color3 sun = stage.View.Lighting.Direct;
	stage.View.Lighting.Direct = {0.0f, 0.0f, 0.0f};
	const HdrImage night = stage.Shown();
	CHECK(stage.Light(with, behind) > 0.9f * stage.Light(night, behind));
	reach = 0.3f;
	CHECK(DisplayError(stage.Shown(), night) < 1.0e-4f);
	stage.View.Lighting.Direct = sun;

	SECTION("the world refuses shadows") {
		stage.View.Lighting.RenderFeatures.Disable |= scene::FeatureBit(scene::RenderFeature::Shadows);
		const HdrImage refused = stage.Shown();
		reach = 0.0f;
		CHECK(DisplayError(refused, stage.Shown()) < 1.0e-4f);
	}
	SECTION("the world is far from its origin") {
		const core::Vector3 off{0.0f, 40.0f, 7000.0f};
		for (scene::DrawInstance &row : stage.Rows)
			row.Frame.Position = row.Frame.Position + off;
		stage.View.CameraFrame.Position = stage.View.CameraFrame.Position + off;
		const HdrImage there = stage.Shown();
		CHECK(stage.Light(there, behind + off) < 0.6f * lit);
		CHECK(stage.Light(there, before + off) > 0.95f * lit);
	}
}

// Grass is left out of the sun's maps, so this is the only shade it throws.
TEST_CASE("a plant that casts nothing into the sun's maps still shades its foot", "[render][shadow][gpu]") {
	GrassStage stage;
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Rows.pop_back();
	FoliageShape blade;
	blade.Box({-0.01f, 0.0f, -0.015f}, {0.01f, GrassStage::HEIGHT, 0.015f}, {1.0f, 1.0f, 1.0f});
	blade.Mesh.ComputeBounds();
	const core::Name mesh("contact.blade");
	REQUIRE(stage.Fixture.Render.AddMesh(mesh, blade.Mesh));

	scene::RegisterSceneClasses();
	ecs::Store store("contact-plants");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Blade");
	REQUIRE(store.SetParent(species, field));
	{
		auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
		look.Meshes[0] = mesh;
		look.WindStrength = look.WindFlutter = look.Translucency = look.AlphaCutoff = 0.0f;
		look.ImpostorDistance = -1.0f;
		look.CastShadow = false;
	}
	const std::vector<scene::FoliageInstance> plants{scene::MakeFoliageInstance(core::CFrame{}, 1.0f)};
	REQUIRE(scene::AddFoliage(store, field, core::Name("Blade"), plants));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);
	stage.View.Foliage = fields;

	float &reach = stage.View.Lighting.SunShadows.ContactLength;
	const HdrImage with = stage.Shown();
	with.Save("contact plant");
	reach = 0.0f;
	const HdrImage without = stage.Shown();
	const core::Vector3 behind{0.05f, 0.0f, 0.0f}, before{-0.05f, 0.0f, 0.0f}, open{0.0f, 0.0f, 0.4f};
	const float lit = stage.Light(without, open);
	const core::Vector3 stem{0.0f, GrassStage::HEIGHT * 0.6f, 0.0f};
	INFO("open ground " << lit << ", behind the plant " << stage.Light(with, behind));
	REQUIRE(lit > 0.2f);
	// The plant is in the picture, so it is a plant that shades here.
	REQUIRE(std::abs(stage.Light(without, stem) - lit) > 0.05f * lit);
	CHECK(stage.Light(without, behind) > 0.9f * lit);
	CHECK(stage.Light(with, behind) < 0.6f * lit);
	CHECK(stage.Light(with, before) > 0.97f * lit);
	CHECK(stage.Light(with, open) > 0.97f * lit);
}

// What is behind a thing in the picture may be metres behind it, and nobody sees how thick it is.
TEST_CASE("a thing far before the ground throws no shade on it", "[render][shadow][gpu]") {
	GrassStage stage;
	stage.Rows.pop_back();
	// Held before the lens, above the ground the camera looks at.
	const core::Vector3 towards = stage.View.CameraFrame.LookVector();
	const core::Vector3 held = stage.View.CameraFrame.Position + towards * 0.8f;
	stage.Put(held, {0.01f, 0.05f, 0.01f}).CastShadow = false;
	const HdrImage with = stage.Shown();
	with.Save("contact held");
	stage.View.Lighting.SunShadows.ContactLength = 0.0f;
	const HdrImage without = stage.Shown();
	// The thing has shade on itself, and beside it the picture is the same.
	const float half = 0.02f / (0.8f * std::tan(0.35f)) * float(without.Height) * 0.5f;
	const auto beside = [&](uint32_t x, uint32_t) {
		return std::abs(float(x) - float(without.Width) * 0.5f) > half;
	};
	CHECK(DisplayError(with, without, beside) < 2.0e-3f);
}

TEST_CASE("hollows of a material lose a low sun and keep a high one", "[render][shadow][gpu]") {
	GrassStage stage;
	stage.Rows.pop_back();
	assets::TextureData open;
	open.Width = open.Height = 1;
	open.Format = assets::TextureFormat::RGBA8;
	open.Pixels.assign(4, std::byte{64});
	REQUIRE(stage.Fixture.Render.AddTexture(core::Name("contact.hollow"), open));
	scene::DrawInstance &floor = stage.Rows[GrassStage::FLOOR];
	stage.View.Lighting.Ambient = {0.0f, 0.0f, 0.0f};
	float &strength = stage.View.Lighting.SunShadows.MicroShadows;
	const core::Vector3 middle{0.0f, 0.0f, 0.0f};
	// What a strength leaves of the light there is without.
	const auto left = [&](float asked) {
		strength = 0.0f;
		const float whole = stage.Light(stage.Shown(), middle);
		strength = asked;
		const float now = stage.Light(stage.Shown(), middle);
		REQUIRE(whole > 0.01f);
		return now / whole;
	};
	stage.View.Lighting.Direction = core::Vector3{0.95f, -0.3f, 0.0f}.Unit();
	CHECK(left(1.0f) > 0.99f);
	floor.OcclusionMap = core::Name("contact.hollow");
	// A quarter of the sky is seen through a cone whose edge has a cosine of sqrt(3/4).
	const float facing = 0.3f / std::hypot(0.95f, 0.3f), edge = std::sqrt(1.0f - 64.0f / 255.0f);
	const float share = facing * facing / (edge * edge);
	CHECK(std::abs(left(1.0f) - share) < 0.03f);
	CHECK(std::abs(left(0.5f) - (1.0f + share) * 0.5f) < 0.03f);
	stage.View.Lighting.Direction = core::Vector3{0.1f, -1.0f, 0.0f}.Unit();
	CHECK(left(1.0f) > 0.99f);
}
