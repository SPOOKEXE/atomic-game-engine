// Host conversion and device upload checks for editable resource ownership.

#include "../RenderFixture.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/resources/EditableImages.hpp>
#include <engine/render/resources/TextureStreaming.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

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
