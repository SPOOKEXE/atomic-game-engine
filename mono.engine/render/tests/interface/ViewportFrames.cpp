#include "../RenderFixture.hpp"
#include "interface/ViewportFrameScene.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/gui/DrawList.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/interface/ViewportFramePolicy.hpp>
#include <engine/render/interface/ViewportFrames.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <numbers>
#include <vector>

TEST_SUITE_ID("engine.render.viewportframes");

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::render::CollectViewportInstances;
using engine::scene::DrawInstance;

TEST_CASE("ViewportFrame cache modes refresh only on their declared schedule", "[render][viewportframe]") {
	using engine::gui::ViewportUpdateMode;
	using engine::render::ViewportFrameCache;
	using engine::render::ViewportFrameTargetOwner;

	ViewportFrameCache cache;
	CHECK(cache.NeedsRender(ViewportUpdateMode::OnChange, 1, 0, 11, 1));
	cache.Commit(11, 1, 0);
	CHECK_FALSE(cache.NeedsRender(ViewportUpdateMode::OnChange, 1, 0, 11, 2));
	CHECK(cache.NeedsRender(ViewportUpdateMode::OnChange, 1, 0, 12, 2));
	CHECK(cache.NeedsRender(ViewportUpdateMode::EveryFrame, 1, 0, 11, 2));
	CHECK_FALSE(cache.NeedsRender(ViewportUpdateMode::FixedRate, 3, 0, 11, 3));
	CHECK(cache.NeedsRender(ViewportUpdateMode::FixedRate, 3, 0, 11, 4));
	CHECK_FALSE(cache.NeedsRender(ViewportUpdateMode::Manual, 1, 0, 11, 100));
	CHECK(cache.NeedsRender(ViewportUpdateMode::Manual, 1, 1, 11, 100));

	ViewportFrameTargetOwner target;
	target.Commit(10, 1);
	CHECK(target.Owns(10));
	target.Commit(20, 2);
	CHECK_FALSE(target.Owns(10));
	CHECK(target.Owns(20));
	CHECK_FALSE(target.Owns(0));
	CHECK((!target.Owns(10) || cache.NeedsRender(ViewportUpdateMode::OnChange, 1, 0, 11, 2)));
}

namespace {
	struct ViewportWorld {
		Store Data{"viewport_frames"};
		Entity Viewport;
		Entity World;

		ViewportWorld() {
			engine::scene::EnsureClassTree();
			engine::gui::RegisterGuiClasses();

			Viewport = Data.CreateInstance(engine::gui::GuiClass("ViewportFrame"), "Preview");
			World = Data.CreateInstance(Classes::Find(Name("WorldModel")), "World");
			REQUIRE(Data.SetParent(World, Viewport));
		}

		Entity Part(std::string_view name, Entity parent) {
			const Entity part = Data.CreateInstance(engine::scene::PartClass(), name);
			REQUIRE(Data.SetParent(part, parent));
			return part;
		}
	};

	bool ContainsSource(const std::vector<DrawInstance> &instances, Entity entity) {
		return std::any_of(instances.begin(), instances.end(), [&](const DrawInstance &instance) {
			return instance.Source == entity.Id;
		});
	}
}

TEST_CASE("a ViewportFrame collects only its own WorldModel's drawable parts", "[render][viewportframe]") {
	using namespace engine;
	{
		// Direct and nested parts of its WorldModel draw; another WorldModel's do not, and a
		// nested ViewportFrame's world is not merged in.
		ViewportWorld world;
		const Entity direct = world.Part("Direct", world.World);
		const Entity folder = world.Data.CreateInstance(Classes::Find(Name("Instance")), "Group");
		REQUIRE(world.Data.SetParent(folder, world.World));
		const Entity nested = world.Part("Nested", folder);
		const Entity otherWorld = world.Data.CreateInstance(Classes::Find(Name("WorldModel")), "OtherWorld");
		const Entity unrelated = world.Part("Unrelated", otherWorld);
		const Entity inner = world.Data.CreateInstance(gui::GuiClass("ViewportFrame"), "Inner");
		REQUIRE(world.Data.SetParent(inner, world.World));
		const Entity innerWorld = world.Data.CreateInstance(Classes::Find(Name("WorldModel")), "InnerWorld");
		REQUIRE(world.Data.SetParent(innerWorld, inner));
		const Entity innerPart = world.Part("InnerPart", innerWorld);

		std::vector<DrawInstance> instances;
		CollectViewportInstances(world.Data, world.Viewport, instances);
		REQUIRE(instances.size() == 2);
		CHECK(ContainsSource(instances, direct));
		CHECK(ContainsSource(instances, nested));
		CHECK_FALSE(ContainsSource(instances, unrelated));
		CHECK_FALSE(ContainsSource(instances, innerPart));
	}
	{
		// Non-drawable descendants stay out of the scene.
		ViewportWorld world;
		const Entity folder = world.Data.CreateInstance(Classes::Find(Name("Instance")), "Group");
		REQUIRE(world.Data.SetParent(folder, world.World));
		const Entity hidden = world.Part("Hidden", world.World);
		world.Data.GetMutable<scene::Visual>(hidden)->Visible = false;
		std::vector<DrawInstance> instances;
		CollectViewportInstances(world.Data, world.Viewport, instances);
		CHECK(instances.empty());
	}
	{
		// A local transparency override belongs to the main camera, not the frame. LOD (custom
		// over automatic per level) and effect state are copied.
		ViewportWorld world;
		const Entity part = world.Part("Detailed", world.World);
		world.Data.Set(part, scene::LocalTransparency{1.0f});
		scene::LODAuto automatic;
		automatic.Meshes[0] = Name("viewport.auto-half");
		automatic.Meshes[1] = Name("viewport.auto-quarter");
		automatic.Levels = 3;
		world.Data.Set(part, automatic);
		scene::LODCustom custom;
		custom.Meshes[0] = Name("viewport.custom-half");
		custom.Levels = 3;
		world.Data.Set(part, custom);
		scene::LODSettings settings;
		settings.MinimumDistances[0] = 12.0f;
		world.Data.Set(part, settings);
		scene::RenderEffects effects;
		effects.Attachments[0].Node = Name("viewport-outline");
		effects.Attachments[0].Enabled = true;
		effects.Count = 1;
		world.Data.Set(part, effects);

		std::vector<DrawInstance> instances;
		CollectViewportInstances(world.Data, world.Viewport, instances);
		REQUIRE(instances.size() == 1);
		CHECK(instances[0].Transparency == 0.0f);
		CHECK(instances[0].LodMeshes[0] == Name("viewport.custom-half"));
		CHECK(instances[0].LodMeshes[1] == Name("viewport.auto-quarter"));
		CHECK(instances[0].LodMinimumDistances[0] == 12.0f);
		CHECK(instances[0].Effects.Count == 1);
		CHECK(instances[0].Effects.Attachments[0].Node == Name("viewport-outline"));
	}
}

namespace {
	// Renders the frame until it presents an image other than `previous`. Waiting for the
	// device to idle after each attempt lets the next attempt pick up the completed frame, so
	// the attempt count bounds the loop instead of a wall-clock deadline.
	bool RenderNewFrame(
		engine::render::test::FixtureDevice &fixture,
		engine::render::ViewportFrames &frames,
		Store &store,
		const engine::gui::DrawList &commands,
		Entity viewport,
		Name owner
	) {
		auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
		void *const previous = frames.Resolve(viewport).Texture;
		for (int attempt = 0; attempt < 16; attempt++) {
			const bool rendered = frames.Render(fixture.Render, store, commands, 1, owner) == 1;
			const void *texture = frames.Resolve(viewport).Texture;
			if (rendered && texture != nullptr && texture != previous) return true;
			REQUIRE(SDL_WaitForGPUIdle(device));
		}
		return false;
	}
}

TEST_CASE(
	"viewport frames resolve textures in their world owner and draw parts added later",
	"[render][gpu][viewportframe][viewport-owner][.]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	render::test::FixtureDevice fixture;
	fixture.Initialise();

	const auto capture = [&](render::ViewportFrames &frames,
							 ecs::Store &store,
							 const gui::DrawList &commands,
							 Entity viewport,
							 Name owner) {
		INFO("viewport frame did not present a new image");
		REQUIRE(RenderNewFrame(fixture, frames, store, commands, viewport, owner));
		return render::test::CapturePresentationResource(fixture.Render, Name("composed-image"), 1, 64, 64);
	};
	const auto commandsFor = [](Entity viewport) {
		gui::DrawList commands;
		gui::DrawCommand command;
		command.Kind = gui::DrawKind::Viewport;
		command.Source = viewport;
		command.Bounds = command.Clip = {{0, 0}, {64, 64}};
		commands.Commands.push_back(command);
		return commands;
	};

	{
		// One texture name held by two owners: each owner's frame samples its own image, and
		// the unowned reference images match them.
		ecs::Store store("viewport.owner");
		const auto viewport = store.CreateInstance(gui::GuiClass("ViewportFrame"), "Preview");
		const auto camera = store.CreateInstance(Classes::Find(Name("Camera")), "Camera");
		gui::Viewport settings;
		settings.CurrentCamera = camera;
		store.Set(viewport, settings);
		scene::PartDesc part;
		part.Frame.Position = {0, 0, -4};
		part.Size = {4, 4, .1f};
		part.Simulated = false;
		const auto wall = scene::MakePart(store, part);
		REQUIRE(store.SetParent(wall, viewport));
		const Name texture("viewport:same-name"), firstOwner("viewport:first"),
			secondOwner("viewport:second");
		store.GetMutable<scene::SurfaceAppearance>(wall)->ColourMap = texture;
		assets::TextureData image;
		image.Width = image.Height = 1;
		image.Format = assets::TextureFormat::RGBA8;
		image.Pixels = {std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
		REQUIRE(fixture.Render.AddTexture(texture, image, firstOwner));
		const Name redReference("viewport:red-reference"), blueReference("viewport:blue-reference");
		REQUIRE(fixture.Render.AddTexture(redReference, image));
		image.Pixels = {std::byte{0}, std::byte{0}, std::byte{255}, std::byte{255}};
		REQUIRE(fixture.Render.AddTexture(texture, image, secondOwner));
		REQUIRE(fixture.Render.AddTexture(blueReference, image));
		const gui::DrawList commands = commandsFor(viewport);
		render::ViewportFrames frames;

		const auto red = capture(frames, store, commands, viewport, firstOwner);
		const auto blue = capture(frames, store, commands, viewport, secondOwner);
		const size_t center = 32 * red.RowStrideBytes + 32 * 4;
		CHECK(std::to_integer<int>(red.Bytes[center]) > 200);
		CHECK(std::to_integer<int>(blue.Bytes[center + 2]) > 200);
		CHECK(red.Bytes != blue.Bytes);
		store.GetMutable<scene::SurfaceAppearance>(wall)->ColourMap = redReference;
		CHECK(capture(frames, store, commands, viewport, {}).Bytes == red.Bytes);
		store.GetMutable<scene::SurfaceAppearance>(wall)->ColourMap = blueReference;
		CHECK(capture(frames, store, commands, viewport, {}).Bytes == blue.Bytes);
	}

	{
		// A part made after the frame first drew, then parented into its WorldModel, draws on
		// the next frame and moves when moved. The frame's camera looks at the origin, where
		// the part is a red card filling the middle.
		ecs::Store store("viewport.late");
		const auto viewport = store.CreateInstance(gui::GuiClass("ViewportFrame"), "Preview");
		const auto world = store.CreateInstance(Classes::Find(Name("WorldModel")), "World");
		REQUIRE(store.SetParent(world, viewport));
		const auto camera = store.CreateInstance(Classes::Find(Name("Camera")), "Camera");
		REQUIRE(store.SetParent(camera, world));
		store.Set(camera, scene::Transform{core::CFrame::LookAt({0, 0, 6}, {0, 0, 0})});
		gui::Viewport settings;
		settings.CurrentCamera = camera;
		settings.UpdateMode = gui::ViewportUpdateMode::EveryFrame;
		store.Set(viewport, settings);
		const gui::DrawList commands = commandsFor(viewport);
		render::ViewportFrames frames;
		const auto centre = [&]() {
			const auto image = capture(frames, store, commands, viewport, {});
			const size_t at = 32 * image.RowStrideBytes + 32 * 4;
			return std::array<int, 4>{
				std::to_integer<int>(image.Bytes[at]),
				std::to_integer<int>(image.Bytes[at + 1]),
				std::to_integer<int>(image.Bytes[at + 2]),
				std::to_integer<int>(image.Bytes[at + 3])
			};
		};
		// Nothing covers the pixel, so what is behind the frame shows through.
		CHECK(centre() == std::array<int, 4>{0, 0, 0, 0});

		scene::PartDesc desc;
		desc.Size = {3, 3, 0.1f};
		desc.Simulated = false;
		const auto card = scene::MakePart(store, desc);
		store.GetMutable<scene::Visual>(card)->Tint = {1.0f, 0.0f, 0.0f};
		REQUIRE(store.SetParent(card, world));
		const auto drawn = centre();
		CAPTURE(drawn[0], drawn[1], drawn[2]);
		CHECK(drawn[0] > 150);
		CHECK(drawn[1] < 80);
		CHECK(drawn[3] == 255);

		store.Set(card, scene::Transform{core::CFrame{core::Vector3{20, 0, 0}}});
		CHECK(centre()[0] < 200);
	}

	{
		// A frame leaves projected decals out, its own and those of the world around it,
		// and one inside a frame does not paint that world either.
		effects::RegisterEffectClasses();
		ecs::Store store("viewport.decals");
		const auto workspace = scene::InstallServices(store);
		const auto viewport = store.CreateInstance(gui::GuiClass("ViewportFrame"), "Preview");
		const auto camera = store.CreateInstance(Classes::Find(Name("Camera")), "Camera");
		REQUIRE(store.SetParent(camera, viewport));
		store.Set(camera, scene::Transform{core::CFrame::LookAt({0, 0, 6}, {0, 0, 0})});
		gui::Viewport settings;
		settings.CurrentCamera = camera;
		settings.UpdateMode = gui::ViewportUpdateMode::EveryFrame;
		store.Set(viewport, settings);
		// Two equal cards at one place, one in the frame and one in the world.
		const auto card = [&](Entity parent) {
			scene::PartDesc desc;
			desc.Size = {3, 3, 0.1f};
			desc.Simulated = false;
			const auto made = scene::MakePart(store, desc);
			store.GetMutable<scene::Visual>(made)->Tint = {0.0f, 1.0f, 0.0f};
			REQUIRE(store.SetParent(made, parent));
			return made;
		};
		const auto mark = [&](Entity part) {
			const auto decal = store.CreateInstance(Classes::Find(Name("ProjectedDecal")), "Mark");
			REQUIRE(store.SetParent(decal, part));
			store.GetMutable<scene::Attachment>(decal)->Frame =
				core::CFrame::Angles(0.0f, std::numbers::pi_v<float>, 0.0f);
			auto *look = store.GetMutable<effects::ProjectedDecal>(decal);
			look->Size = {3, 3, 1};
			look->Colour = {1, 0, 0};
			return decal;
		};
		const auto inside = card(viewport), outside = card(workspace);
		const gui::DrawList commands = commandsFor(viewport);
		render::ViewportFrames frames;
		const auto bare = capture(frames, store, commands, viewport, {});
		const size_t centre = 32 * bare.RowStrideBytes + 32 * 4;
		CHECK(std::to_integer<int>(bare.Bytes[centre + 1]) > 150);

		(void)mark(inside);
		const auto world = mark(outside);
		(void)scene::SyncWorldMembership(store);
		effects::DecalFrame collected;
		effects::CollectDecals(store, collected);
		REQUIRE(collected.Instances.size() == 1);
		CHECK(collected.Instances.front().Id == world.Id);
		CHECK(capture(frames, store, commands, viewport, {}).Bytes == bare.Bytes);
	}

	{
		// Several frames on one screen: each shows its own model, as a shop's shelf does.
		ecs::Store store("viewport.shelf");
		gui::DrawList commands;
		constexpr std::array<core::Vector2, 3> SIZES{{{111, 73}, {111, 73}, {160, 90}}};
		for (const core::Vector2 &size : SIZES) {
			const auto viewport = store.CreateInstance(gui::GuiClass("ViewportFrame"), "Preview");
			const auto camera = store.CreateInstance(Classes::Find(Name("Camera")), "Camera");
			REQUIRE(store.SetParent(camera, viewport));
			store.Set(camera, scene::Transform{core::CFrame::LookAt({0, 0, 6}, {0, 0, 0})});
			gui::Viewport settings;
			settings.CurrentCamera = camera;
			store.Set(viewport, settings);
			scene::PartDesc desc;
			desc.Size = {3, 3, 0.1f};
			desc.Simulated = false;
			const auto card = scene::MakePart(store, desc);
			store.GetMutable<scene::Visual>(card)->Tint = {1.0f, 0.0f, 0.0f};
			REQUIRE(store.SetParent(card, viewport));
			gui::DrawCommand command = commandsFor(viewport).Commands.front();
			command.Bounds = core::Rect{{0, 0}, size};
			commands.Commands.push_back(command);
		}
		render::ViewportFrames frames;
		// A published picture is one its own submission has finished.
		for (int frame = 0; frame < 2; frame++) {
			(void)frames.Render(fixture.Render, store, commands, 1);
			REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)));
		}
		for (size_t index = 0; index < SIZES.size(); index++) {
			INFO("frame " << index);
			const auto width = static_cast<uint32_t>(SIZES[index].X);
			const auto height = static_cast<uint32_t>(SIZES[index].Y);
			const auto image = render::test::CaptureSlot(fixture.Render, 1 + index, width, height);
			const size_t centre = height / 2 * image.RowStrideBytes + width / 2 * 4;
			CHECK(std::to_integer<int>(image.Bytes[centre]) > 150);
			CHECK(std::to_integer<int>(image.Bytes[centre + 3]) == 255);
			CHECK(std::to_integer<int>(image.Bytes[3]) == 0);
		}
	}

	{
		// A full bag fills over a few frames, and scrolling it draws nothing again.
		ecs::Store store("viewport.bag");
		gui::DrawList commands;
		for (int tile = 0; tile < 40; tile++) {
			const auto viewport = store.CreateInstance(gui::GuiClass("ViewportFrame"), "Tile");
			const auto camera = store.CreateInstance(Classes::Find(Name("Camera")), "Camera");
			REQUIRE(store.SetParent(camera, viewport));
			gui::Viewport settings;
			settings.CurrentCamera = camera;
			store.Set(viewport, settings);
			commands.Commands.push_back(commandsFor(viewport).Commands.front());
		}
		render::ViewportFrames frames;
		const auto render = [&] {
			CHECK(frames.Render(fixture.Render, store, commands, 1) == 40);
			REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)));
		};
		const auto pictures = [&] {
			std::vector<void *> textures;
			for (const gui::DrawCommand &command : commands.Commands) {
				textures.push_back(frames.Resolve(command.Source).Texture);
				CHECK(textures.back() != nullptr);
			}
			return textures;
		};
		for (int frame = 0; frame < 5; frame++)
			render();
		std::vector<void *> settled = pictures();
		for (int scroll = 0; scroll < 2; scroll++) {
			commands.Commands.erase(commands.Commands.begin());
			settled.erase(settled.begin());
			render();
			CHECK(pictures() == settled);
		}
		// Behind a panel none is drawn, and each still has its picture once that has gone.
		gui::DrawList covered = commands;
		gui::DrawCommand panel;
		panel.Bounds = panel.Clip = {{-20, -20}, {100, 100}};
		covered.Commands.push_back(panel);
		covered.CollectorRanges = {{.Collector = {}, .First = 0, .Count = covered.Commands.size()}};
		CHECK(frames.Render(fixture.Render, store, covered, 1) == 0);
		covered.Commands.back().Transparency = 0.5f;
		CHECK(frames.Render(fixture.Render, store, covered, 1) == 40);
		CHECK(pictures() == settled);
	}
}
