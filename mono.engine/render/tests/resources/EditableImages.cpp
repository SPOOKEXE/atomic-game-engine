// Host conversion and device upload checks for editable resource ownership.

#include "../RenderFixture.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/render/compute/ImageGraph.hpp>
#include <engine/render/resources/EditableImages.hpp>
#include <engine/render/resources/TextureStreaming.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.editableimages")
TEST_DEPENDS("engine.scene.editableimage")

using engine::scene::EditableImage;

TEST_CASE("editable image uploads follow store and owner lifetimes", "[render][gpu][editable-owner][.]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	ecs::Store first("editable.first"), second("editable.second");
	const auto firstImage = first.CreateInstance(scene::EditableImageClass(), "image");
	const auto secondImage = second.CreateInstance(scene::EditableImageClass(), "image");
	REQUIRE(firstImage == secondImage);
	EditableImage small, large;
	small.Width = small.Height = 2;
	small.Pixels.assign(16, 255);
	large.Width = large.Height = 4;
	large.Pixels.assign(64, 127);
	first.Set(firstImage, small);
	second.Set(secondImage, large);
	const core::Name firstOwner("editable:first"), secondOwner("editable:second");
	const auto name = scene::EditableImageContentName(first, firstImage);
	CHECK(name == scene::EditableImageContentName(second, secondImage));
	render::EditableImageUploader uploader;
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
	CHECK(uploader.Refresh(second, fixture.Render, secondOwner) == 1);
	const auto secondHandle = fixture.Render.TextureHandle(name, secondOwner);
	REQUIRE(secondHandle != nullptr);
	CHECK(fixture.Render.TextureHandle(name, firstOwner) != secondHandle);
	CHECK_FALSE(fixture.Render.TextureSamplesSRGB(name, firstOwner));
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 0);
	CHECK(uploader.Refresh(second, fixture.Render, secondOwner) == 0);
	auto *colourImage = first.GetMutable<scene::EditableImage>(firstImage);
	REQUIRE(colourImage != nullptr);
	colourImage->Space = scene::EditableImageSpace::SRGB;
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
	CHECK(fixture.Render.TextureSamplesSRGB(name, firstOwner));
	CHECK_FALSE(fixture.Render.TextureSamplesSRGB(name, secondOwner));
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 0);
	auto *unsupported = first.GetMutable<scene::EditableImage>(firstImage);
	REQUIRE(unsupported != nullptr);
	unsupported->Packing.Attributes = static_cast<uint8_t>(scene::EditablePackingAttribute::Colour);
	unsupported->Packing.Format = scene::EditablePackingFormat::Unsigned4;
	unsupported->Packing.Revision++;
	void *const beforeRefusal = fixture.Render.TextureHandle(name, firstOwner);
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 0);
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 0);
	CHECK(fixture.Render.TextureHandle(name, firstOwner) == beforeRefusal);
	const uint32_t unsupportedRevision = unsupported->Packing.Revision;
	unsupported->Packing = {};
	unsupported->Packing.Revision = unsupportedRevision + 1;
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
	uint32_t width = 0, height = 0;
	REQUIRE(fixture.Render.TextureSize(name, width, height, firstOwner));
	CHECK(width == 2);
	REQUIRE(fixture.Render.TextureSize(name, width, height, secondOwner));
	CHECK(width == 4);
	CHECK(fixture.Render.TextureHandle(name) == nullptr);
	REQUIRE(scene::ResizeEditableImage(first, firstImage, 8, 8));
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
	CHECK(fixture.Render.TextureHandle(name, secondOwner) == secondHandle);
	uploader.ForgetWorld(first.Identity());
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
	CHECK(uploader.Refresh(second, fixture.Render, secondOwner) == 0);
	fixture.Render.DropContentOwner(firstOwner);
	uploader.ForgetOwner(firstOwner);
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 1);
	CHECK(uploader.Refresh(second, fixture.Render, secondOwner) == 0);
	// A store can also move to a new residency owner without changing its pixels.
	CHECK(uploader.Refresh(first, fixture.Render, core::Name("editable:rebound")) == 1);
	CHECK(uploader.Refresh(first, fixture.Render, firstOwner) == 0);
}

TEST_CASE(
	"streaming paces editable image uploads and serves the deferred first",
	"[render][gpu][editable-pacing][.]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	// 16x16 RGBA8 is 1 KiB, so a 2 KiB budget takes two images a call.
	render::SetTextureStreaming(fixture.Render, 64 * 1024 * 1024, 2048);
	ecs::Store store("editable.paced");
	EditableImage image;
	image.Width = image.Height = 16;
	image.Pixels.assign(16 * 16 * 4, 200);
	std::vector<ecs::Entity> entities;
	for (int index = 0; index < 5; ++index) {
		entities.push_back(store.CreateInstance(scene::EditableImageClass(), "image"));
		store.Set(entities.back(), image);
	}
	const core::Name owner("editable:paced");
	const auto resident = [&] {
		size_t count = 0;
		for (const auto entity : entities)
			count += fixture.Render.TextureHandle(scene::EditableImageContentName(store, entity), owner) !=
					 nullptr;
		return count;
	};
	render::EditableImageUploader uploader;
	CHECK(uploader.Refresh(store, fixture.Render, owner) == 2);
	CHECK(resident() == 2);
	// An image edited every call does not hold back the three still waiting.
	const auto editAndRefresh = [&] {
		auto *edited = store.GetMutable<scene::EditableImage>(entities.front());
		REQUIRE(edited != nullptr);
		edited->Revision++;
		return uploader.Refresh(store, fixture.Render, owner);
	};
	CHECK(editAndRefresh() == 2);
	CHECK(editAndRefresh() == 2);
	CHECK(resident() == 5);
	CHECK(uploader.Refresh(store, fixture.Render, owner) == 0);
	// An image larger than the whole budget still goes, alone.
	REQUIRE(scene::ResizeEditableImage(store, entities.back(), 64, 64));
	CHECK(uploader.Refresh(store, fixture.Render, owner) == 1);
}

TEST_CASE("an EditableImage converts to TextureData with its bytes unchanged", "[render][editableimages]") {
	const EditableImage fresh;
	const engine::assets::TextureData converted = engine::render::BuildTextureData(fresh);
	CHECK(converted.Width == fresh.Width);
	CHECK(converted.Height == fresh.Height);
	CHECK(converted.Format == engine::assets::TextureFormat::RGBA8_LINEAR);
	REQUIRE(converted.Pixels.size() == fresh.Pixels.size());
	CHECK(converted.IsValid());

	// Either colour space keeps the bytes and only picks the format.
	for (const auto space :
		 {engine::scene::EditableImageSpace::Linear, engine::scene::EditableImageSpace::SRGB}) {
		EditableImage image;
		image.Space = space;
		image.Width = 2;
		image.Height = 1;
		image.Pixels.assign(2 * 1 * 4, 0);
		image.Pixels[0] = 200; // R of the first pixel
		image.Pixels[7] = 77;  // A of the second pixel
		const engine::assets::TextureData built = engine::render::BuildTextureData(image);
		CHECK(
			built.Format == (space == engine::scene::EditableImageSpace::SRGB
								 ? engine::assets::TextureFormat::RGBA8
								 : engine::assets::TextureFormat::RGBA8_LINEAR)
		);
		REQUIRE(built.Pixels.size() == image.Pixels.size());
		CHECK(static_cast<uint8_t>(built.Pixels[0]) == 200);
		CHECK(static_cast<uint8_t>(built.Pixels[7]) == 77);
	}
}

TEST_CASE("compact image policies report unsupported storage before upload", "[render][editableimages]") {
	EditableImage image;
	image.Packing.Attributes = static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Colour);
	image.Packing.Format = engine::scene::EditablePackingFormat::Unsigned4;
	CHECK(
		engine::render::EditableImagePackingSupportOf(image) ==
		engine::render::EditableImagePackingSupport::UnsupportedFormat
	);
	image.Packing.Attributes = static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Position);
	CHECK(
		engine::render::EditableImagePackingSupportOf(image) ==
		engine::render::EditableImagePackingSupport::UnsupportedAttributes
	);
	image.Packing.Attributes = 0;
	CHECK(
		engine::render::EditableImagePackingSupportOf(image) ==
		engine::render::EditableImagePackingSupport::UnsupportedAttributes
	);
	image.Packing = {};
	CHECK(
		engine::render::EditableImagePackingSupportOf(image) ==
		engine::render::EditableImagePackingSupport::NativeRGBA8
	);
}

TEST_CASE(
	"an image leaves the device with its entity, unless something names it", "[render][gpu][editable-owner]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	ecs::Store store("editable.gone");
	const core::Name owner("editable:gone");
	EditableImage image;
	image.Width = image.Height = 4;
	image.Pixels.assign(64, 90);
	const auto made = [&] {
		const ecs::Entity entity = store.CreateInstance(scene::EditableImageClass(), "image");
		store.Set(entity, image);
		return entity;
	};
	const auto name = [&](ecs::Entity entity) { return scene::EditableImageContentName(store, entity); };
	const auto there = [&](core::Name content) {
		return fixture.Render.TextureHandle(content, owner) != nullptr;
	};
	render::EditableImageUploader uploader;
	const auto refresh = [&](uint32_t times) {
		for (uint32_t time = 0; time < times; ++time)
			(void)uploader.Refresh(store, fixture.Render, owner);
	};
	constexpr uint32_t LONG = render::EditableImageUploader::NAMES_EVERY + 2;

	const ecs::Entity plain = made(), worn = made(), layer = made(), taken = made(), kept = made();
	// Nobody shows it and a script still has it: it has no parent, and it is not gone.
	store.SetParent(kept, ecs::NULL_ENTITY);
	const core::Name plainName = name(plain), wornName = name(worn), layerName = name(layer),
					 takenName = name(taken), keptName = name(kept);
	const ecs::Entity look = store.CreateInstance(ecs::Classes::Find(core::Name("Material")), "look");
	const auto wear = [&](const char *slot, core::Name content) {
		return store.SetProperty(look, core::Name(slot), &content, sizeof(content));
	};
	const ecs::Entity graph = store.CreateInstance(scene::ImageGraphClass(), "graph");
	REQUIRE(wear("ColorMap", wornName));
	const core::Name layers(scene::ComposeLayerSet(std::vector{keptName, layerName}));
	REQUIRE(layers.IsValid());
	REQUIRE(wear("MaterialTexture0", layers));
	scene::ImageGraphInput input;
	input.Name = core::Name("picture");
	input.Kind = scene::ImageGraphInputKind::String;
	input.String = std::string(takenName.Text());
	REQUIRE(scene::SetImageGraphInput(store, graph, input));
	refresh(LONG);
	CHECK(there(plainName));
	for (const ecs::Entity entity : {plain, worn, layer, taken})
		store.DestroyInstance(entity);
	// A frame's view may be collected before its images are sent, so not at once.
	refresh(1);
	CHECK(there(plainName));
	refresh(1);
	CHECK_FALSE(there(plainName));
	refresh(LONG);
	for (const core::Name content : {wornName, layerName, takenName, keptName})
		CHECK(there(content));
	REQUIRE(wear("ColorMap", core::Name()));
	REQUIRE(wear("MaterialTexture0", core::Name()));
	REQUIRE(scene::ResetImageGraphInput(store, graph, input.Name));
	refresh(LONG);
	for (const core::Name content : {wornName, layerName, takenName})
		CHECK_FALSE(there(content));
	CHECK(there(keptName));

	// One new image a frame, as a film would be shown: they do not pile up.
	std::vector<core::Name> shown;
	ecs::Entity last = made();
	for (uint32_t frame = 0; frame < 4 * LONG; ++frame) {
		refresh(1);
		shown.push_back(name(last));
		store.DestroyInstance(last);
		last = made();
	}
	size_t resident = 0;
	for (const core::Name content : shown)
		resident += there(content);
	INFO(resident << " of " << shown.size() << " images are still on the device");
	CHECK(resident <= LONG);
}

TEST_CASE("a picture made while the engine runs is averaged from afar", "[render][gpu][editable-levels]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	// Twice as wide as high, where a chain counted from the long side has a level nothing fills.
	constexpr uint32_t WIDTH = 64, HEIGHT = 32;
	constexpr size_t CHAIN = 4 * (64 * 32 + 32 * 16 + 16 * 8 + 8 * 4 + 4 * 2 + 2 * 1);
	const core::Name owner("editable:levels");

	auto *const device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
	// One level of a picture, at the size it has.
	const auto level = [&](core::Name name, uint32_t index) {
		const uint32_t width = WIDTH >> index, height = HEIGHT >> index;
		SDL_GPUTextureCreateInfo info{};
		info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = info.num_levels = 1;
		SDL_GPUTexture *const copy = SDL_CreateGPUTexture(device, &info);
		REQUIRE(copy != nullptr);
		SDL_GPUBlitInfo blit{};
		blit.source.texture = static_cast<SDL_GPUTexture *>(renderer.TextureHandle(name, owner));
		blit.source.mip_level = index;
		blit.source.w = blit.destination.w = width;
		blit.source.h = blit.destination.h = height;
		blit.destination.texture = copy;
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		SDL_BlitGPUTexture(command, &blit);
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		auto image = render::test::CaptureTexture(
			renderer, copy, name, width, height, render::test::ImageFormat::Rgba8Unorm
		);
		SDL_ReleaseGPUTexture(device, copy);
		return image;
	};
	// The largest step between a level and the mean of what it covers in the picture.
	const auto worst = [&](core::Name name, uint32_t index) {
		const auto whole = level(name, 0), small = level(name, index);
		const uint32_t side = 1u << index;
		double step = 0;
		for (uint32_t y = 0; y < HEIGHT >> index; ++y)
			for (uint32_t x = 0; x < WIDTH >> index; ++x)
				for (uint32_t channel = 0; channel < 4; ++channel) {
					double sum = 0;
					for (uint32_t row = y * side; row < (y + 1) * side; ++row)
						for (uint32_t column = x * side; column < (x + 1) * side; ++column)
							sum += std::to_integer<int>(
								whole.Bytes[row * whole.RowStrideBytes + column * 4 + channel]
							);
					const int seen =
						std::to_integer<int>(small.Bytes[y * small.RowStrideBytes + x * 4 + channel]);
					step = std::max(step, std::abs(sum / (side * side) - seen));
				}
		return step;
	};
	const auto steady = [&](core::Name name) {
		// Each level may round by half a step. The last one is where the short side is one pixel.
		CHECK(worst(name, 3) <= 3.0);
		CHECK(worst(name, 5) <= 3.0);
	};
	// Pixels that share nothing with their neighbours.
	const auto noise = [](uint32_t seed, uint8_t least) {
		std::vector<uint8_t> pixels(size_t{WIDTH} * HEIGHT * 4);
		for (uint8_t &value : pixels) {
			seed = seed * 1664525u + 1013904223u;
			value = static_cast<uint8_t>(least + (seed >> 24) % 128);
		}
		return pixels;
	};

	{
		INFO("an EditableImage, and the same one drawn anew");
		ecs::Store store("editable.levels");
		const ecs::Entity entity = store.CreateInstance(scene::EditableImageClass(), "image");
		EditableImage image;
		image.Width = WIDTH;
		image.Height = HEIGHT;
		image.Pixels = noise(1, 0);
		store.Set(entity, image);
		const core::Name name = scene::EditableImageContentName(store, entity);
		render::EditableImageUploader uploader;
		const size_t before = render::TextureBytes(renderer);
		REQUIRE(uploader.Refresh(store, renderer, owner) == 1);
		CHECK(render::TextureBytes(renderer) - before == CHAIN);
		steady(name);
		void *const handle = renderer.TextureHandle(name, owner);
		auto *edited = store.GetMutable<EditableImage>(entity);
		REQUIRE(edited != nullptr);
		edited->Pixels = noise(2, 127);
		edited->Revision++;
		REQUIRE(uploader.Refresh(store, renderer, owner) == 1);
		CHECK(render::TextureBytes(renderer) - before == CHAIN);
		CHECK(renderer.TextureHandle(name, owner) == handle);
		steady(name);
	}
	{
		INFO("a picture that is refilled in place, such as a video");
		const core::Name name("levels.refill");
		assets::TextureData shape;
		shape.Width = WIDTH;
		shape.Height = HEIGHT;
		shape.Format = assets::TextureFormat::RGBA8_LINEAR;
		REQUIRE(
			renderer.RefillTexture(name, shape, std::as_bytes(std::span<const uint8_t>(noise(3, 0))), owner)
		);
		void *const handle = renderer.TextureHandle(name, owner);
		steady(name);
		REQUIRE(
			renderer.RefillTexture(name, shape, std::as_bytes(std::span<const uint8_t>(noise(4, 127))), owner)
		);
		CHECK(renderer.TextureHandle(name, owner) == handle);
		steady(name);
	}
	{
		INFO("an ImageGraph output that keeps one channel, and one that keeps four");
		const imagegraph::Node grey{
			"grey", imagegraph::Noise{WIDTH, HEIGHT, imagegraph::NoiseType::Value, 24, 1, 2, 0.5, 9}, {}, {}
		};
		const imagegraph::Node other{
			"other", imagegraph::Noise{WIDTH, HEIGHT, imagegraph::NoiseType::Value, 19, 1, 2, 0.5, 4}, {}, {}
		};
		const imagegraph::Node mixed{
			"mixed", imagegraph::Channels{{{{0, 0}, {1, 0}, {-1, 0}, {-2, 0}}}}, {"grey", "other"}, {}
		};
		const std::array documents{
			imagegraph::Document{
				.Nodes = {grey},
				.Outputs = {{"main", "grey", imagegraph::OutputSpace::Linear}},
				.Parameters = {},
				.Bindings = {}
			},
			imagegraph::Document{
				.Nodes = {grey, other, mixed},
				.Outputs = {{"main", "mixed", imagegraph::OutputSpace::Linear}},
				.Parameters = {},
				.Bindings = {}
			}
		};
		for (const auto &document : documents) {
			const core::Name graph(document.Outputs[0].Node), name("levels." + document.Outputs[0].Node);
			INFO("output " << name.Text());
			imagegraph::Diagnostic diagnostic;
			REQUIRE(render::SetImageGraph(renderer, owner, graph, document, {}, diagnostic));
			REQUIRE(
				render::EvaluateImageGraph(renderer, owner, graph, "main", name, diagnostic) ==
				render::ImageGraphEvaluation::Updated
			);
			steady(name);
		}
	}
}
