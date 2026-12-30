#include "presentation/WorldLights.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/environment/LocalLight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <tuple>
#include <vector>

TEST_SUITE_ID("engine.render.worldlights")
TEST_DEPENDS("engine.render.worldview")
TEST_TIER("fast")

using namespace engine;

// Kept lamps have to be what a look at all of them gives, after every kind of change that moves
// or lights one, and a picture of a world that stands may look at none.
TEST_CASE("kept lamps follow every kind of change", "[render][world-lights]") {
	scene::RegisterSceneClasses();
	effects::RegisterEffectClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("kept-lamps");
	const auto workspace = scene::InstallServices(store);
	const auto under = [&](const char *className, ecs::Entity parent) {
		const auto child = store.CreateInstance(ecs::Classes::Find(core::Name(className)), className);
		REQUIRE(store.SetParent(child, parent));
		return child;
	};
	std::vector<ecs::Entity> parts, sockets, lamps;
	for (size_t index = 0; index < 300; index++) {
		scene::PartDesc desc;
		desc.Frame.Position = {float(index % 20) * 6.0f, float(index % 3), float(index) * 0.7f};
		parts.push_back(scene::MakePart(store, desc));
		REQUIRE(store.SetParent(parts.back(), workspace));
		// Every third hangs from an attachment, and every ninth from one on that.
		ecs::Entity holder = parts.back();
		sockets.push_back(ecs::NULL_ENTITY);
		if (index % 3 == 0) {
			holder = sockets.back() = under("Attachment", holder);
			store.GetMutable<scene::Attachment>(holder)->Frame.Position = {0.0f, 1.0f, 0.0f};
			if (index % 9 == 0) holder = under("Attachment", holder);
		}
		lamps.push_back(under(index % 2 == 0 ? "PointLight" : "SpotLight", holder));
		store.GetMutable<scene::Light>(lamps.back())->Range = 4.0f + float(index) * 0.01f;
	}
	(void)scene::SyncRendered(store);
	const auto turned = [](core::Vector3 at) {
		return core::CFrame(at) * core::CFrame::Angles(0.3f, 0.8f, 0.1f);
	};

	using Shown = std::tuple<float, float, float, float, float, float, float, float>;
	const auto shownOf = [](const render::SceneLight &light) {
		return Shown{
			light.Range,
			light.Position.X,
			light.Position.Y,
			light.Position.Z,
			light.Direction.X,
			light.Direction.Y,
			light.Direction.Z,
			light.Colour.R
		};
	};
	const auto check = [&](size_t mostLooks) {
		std::vector<Shown> expected, found;
		const auto *effects = store.Resource<effects::EffectRuns>();
		store.Each<const scene::Light>([&](ecs::Entity entity, const scene::Light &authored) {
			scene::Light bulb = authored;
			if (const float level = effects::EffectLevel(effects, entity); level > 0.0f && !bulb.Enabled) {
				bulb.Enabled = true;
				bulb.Brightness *= level;
			}
			scene::ResolvedLocalLight at;
			if (scene::ResolveLocalLight(store, entity, bulb, at, scene::LightPlace::AsDrawn) ==
				scene::LocalLightRejection::None)
				expected.push_back(shownOf({at.Position, at.Range, at.Colour, at.Direction}));
		});
		std::vector<render::SceneLight> lights, rest;
		(void)render::CollectLights(store, {}, {}, lights, &rest);
		for (const auto *list : {&lights, &rest})
			for (const render::SceneLight &light : *list)
				found.push_back(shownOf(light));
		std::ranges::sort(expected);
		std::ranges::sort(found);
		CHECK(found == expected);
		CHECK(store.Resource<render::WorldLamps>()->Looked <= mostLooks);
	};

	check(300);
	// Those on an attachment on an attachment are always looked at, as only two things that a lamp
	// hangs from are known.
	constexpr size_t ALWAYS = 34;
	check(ALWAYS);

	const auto light = [&](size_t at) { return store.GetMutable<scene::Light>(lamps[at]); };
	SECTION("writes") {
		light(5)->Brightness = 3.0f;
		check(ALWAYS + 1);
		// A row stays in the list of written ones until the tick clears it.
		light(6)->Enabled = false;
		check(ALWAYS + 2);
		light(6)->Enabled = true;
		light(7)->Range = 0.0f;
		check(ALWAYS + 3);
		store.GetMutable<scene::Transform>(parts[8])->Frame = turned({1.0f, 2.0f, 3.0f});
		store.GetMutable<scene::Transform>(parts[12])->Frame = turned({4.0f, 2.0f, 3.0f});
		check(ALWAYS + 4);
		store.GetMutable<scene::Attachment>(sockets[3])->Frame = turned({0.0f, 0.0f, 2.0f});
		store.GetMutable<scene::Attachment>(sockets[9])->Frame = turned({0.0f, 0.0f, 2.0f});
		check(ALWAYS + 5);
		// What a tick clears before anybody looked is not lost.
		light(10)->Brightness = 7.0f;
		store.GetMutable<scene::Transform>(parts[11])->Frame = turned({9.0f, 2.0f, 3.0f});
		store.ClearChanges();
		light(13)->Brightness = 7.0f;
		check(300);
		store.ClearChanges();
		check(300);
		// The three parts that were moved are on their way until a tick finds them at rest.
		check(ALWAYS + 3);
		// So many writes are looked at together.
		for (size_t index = 0; index < lamps.size(); index++)
			light(index)->Brightness = float(index);
		check(300);
	}
	SECTION("between two ticks, and what comes to rest") {
		const core::CFrame before = store.Get<scene::Transform>(parts[4])->Frame;
		store.AdvanceTick(1.0f / 60.0f);
		store.Set(parts[4], scene::PreviousTransform{before});
		store.Set(parts[4], scene::Transform{turned({0.0f, 9.0f, 0.0f})});
		for (const float alpha : {0.0f, 0.4f, 0.9f}) {
			store.SetFrame(1.0f / 240.0f, alpha);
			check(300);
		}
		check(ALWAYS + 2);
		store.ClearChanges();
		store.AdvanceTick(1.0f / 60.0f);
		scene::CapturePreviousTransforms(store);
		check(300);
		check(ALWAYS + 1);
		// A picture of the tick itself moves nothing by a write either.
		{
			const scene::PictureAtTick still(store);
			check(ALWAYS + 1);
		}
	}
	SECTION("a pose and a predicted root") {
		scene::CharacterLimb limb;
		limb.Root = parts[19];
		store.Set(parts[20], limb);
		check(300);
		// As `character.pose` writes it.
		store.Each<const scene::CharacterLimb, scene::Transform>(
			[&](ecs::Entity, const scene::CharacterLimb &, scene::Transform &placed) {
				placed.Frame = turned({7.0f, 7.0f, 7.0f});
			}
		);
		check(ALWAYS + 2);
		store.SetResource(
			scene::RenderPose{.Root = parts[19], .Frame = turned({1.0f, 1.0f, 8.0f}), .TransitFrame = {}}
		);
		check(300);
		store.ResourceMutable<scene::RenderPose>()->Frame = turned({2.0f, 1.0f, 8.0f});
		check(ALWAYS + 3);
		store.ResourceMutable<scene::RenderPose>()->Root = ecs::NULL_ENTITY;
		check(300);
	}
	SECTION("effects light and scale what is off") {
		light(30)->Enabled = false;
		check(ALWAYS + 1);
		store.SetResource(effects::EffectRuns{});
		auto &levels = store.ResourceMutable<effects::EffectRuns>()->Levels;
		levels[lamps[30].Id] = 0.5f;
		check(300);
		store.ResourceMutable<effects::EffectRuns>()->Levels[lamps[30].Id] = 0.25f;
		check(ALWAYS + 2);
		store.ResourceMutable<effects::EffectRuns>()->Levels.clear();
		check(ALWAYS + 2);
		check(ALWAYS);
	}
	SECTION("the tree, the rows and a load") {
		REQUIRE(store.SetParent(lamps[40], parts[41]));
		check(300);
		store.GetMutable<scene::Transform>(parts[41])->Frame = turned({5.0f, 5.0f, 5.0f});
		check(ALWAYS + 2);
		REQUIRE(store.SetParent(parts[50], ecs::NULL_ENTITY));
		store.DestroyInstance(parts[51]);
		(void)scene::SyncRendered(store);
		check(300);
		lamps.push_back(under("PointLight", parts[60]));
		check(lamps.size());
		store.Remove<scene::Rendered>(parts[61]);
		check(lamps.size());

		core::ByteWriter saved;
		REQUIRE(store.Save(saved));
		core::ByteReader reader(saved.Bytes());
		REQUIRE(store.Load(reader));
		(void)scene::SyncRendered(store);
		check(lamps.size());
		store.GetMutable<scene::Light>(lamps[70])->Brightness = 5.0f;
		check(lamps.size());
	}
	SECTION("a world that loses most of them, and gets them back") {
		std::vector<ecs::Entity> gone(parts.begin() + 100, parts.end());
		for (const auto part : gone)
			store.DestroyInstance(part);
		light(1)->Brightness = 9.0f;
		std::vector<render::SceneLight> lights, rest;
		REQUIRE(render::CollectLights(store, {}, {}, lights, &rest) + rest.size() == 100);
		for (size_t index = 0; index < 200; index++)
			(void)under("PointLight", parts[index % 100]);
		check(300);
	}
}
