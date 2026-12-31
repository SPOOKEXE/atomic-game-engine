// The pixel buffer a script paints into, and the three primitives that
// reach it.
//
// **What is pinned here is the storage `client::UpdateEditableImages`
// converts from - that half is L12 and this is what it consumes.** Blending
// is the one piece of arithmetic worth a direct test: a transparent draw
// over an existing pixel must darken it towards the new colour rather than
// replace it outright, which is the whole difference between "painting" and
// "stamping."

#include <engine/core/Base64.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <utility>

TEST_SUITE_ID("engine.scene.editableimage")

TEST_CASE("bounded image replacement keeps space and pixels atomic", "[scene][editableimage][import]") {
	using namespace engine::scene;
	EditableImageClass();
	engine::ecs::Store store("editable-image.import");
	const auto image = store.CreateInstance(EditableImageClass(), "Imported");
	const auto content = EditableImageContentName(store, image);
	const std::array bytes{
		std::byte{128},
		std::byte{64},
		std::byte{32},
		std::byte{127},
		std::byte{255},
		std::byte{0},
		std::byte{0},
		std::byte{255}
	};
	store.Observe<EditableImage>();
	REQUIRE(SetEditableImagePixels(store, image, 2, 1, bytes, EditableImageSpace::SRGB));
	const auto *held = store.Get<EditableImage>(image);
	CHECK(held->Width == 2);
	CHECK(held->Height == 1);
	CHECK(held->Space == EditableImageSpace::SRGB);
	CHECK(EditableImageToBuffer(store, image) == std::vector<std::byte>(bytes.begin(), bytes.end()));
	const auto revision = held->Revision;
	store.ClearChanges();
	REQUIRE(SetEditableImagePixels(store, image, 2, 1, bytes, EditableImageSpace::SRGB));
	CHECK_FALSE(store.Changed<EditableImage>(image));
	CHECK_FALSE(SetEditableImagePixels(store, image, 1921, 1, bytes));
	CHECK_FALSE(SetEditableImagePixels(store, image, 1, 1081, bytes));
	CHECK_FALSE(SetEditableImagePixels(store, image, 0, 1, bytes));
	CHECK_FALSE(SetEditableImagePixels(store, image, 1, 1, bytes));
	CHECK_FALSE(SetEditableImagePixels(store, image, 2, 1, bytes, static_cast<EditableImageSpace>(255)));
	CHECK(held->Revision == revision);
	CHECK(held->Space == EditableImageSpace::SRGB);
	CHECK_FALSE(store.Changed<EditableImage>(image));
	CHECK(EditableImageContentName(store, image) == content);
	store.SetAdoptOnly(true);
	CHECK_FALSE(SetEditableImagePixels(store, image, 2, 1, bytes, EditableImageSpace::Linear));
	CHECK(held->Revision == revision);
	store.SetAdoptOnly(false);
	REQUIRE(SetEditableImagePixels(store, image, 2, 1, bytes, EditableImageSpace::Linear));
	CHECK(held->Revision == revision + 1);
	std::vector<std::byte> maximum(MAXIMUM_EDITABLE_IMAGE_IMPORT_BYTES, std::byte{42});
	REQUIRE(SetEditableImagePixels(store, image, 1920, 1080, maximum));
	CHECK(EditableImageToBuffer(store, image) == maximum);
}

TEST_CASE("drawing into encoded image bytes blends in linear light", "[scene][editableimage][import]") {
	using namespace engine::scene;
	EditableImageClass();
	engine::ecs::Store store("editable-image.space");
	const auto image = store.CreateInstance(EditableImageClass(), "Encoded");
	const std::array bytes{std::byte{128}, std::byte{128}, std::byte{128}, std::byte{255}};
	REQUIRE(SetEditableImagePixels(store, image, 1, 1, bytes, EditableImageSpace::SRGB));
	REQUIRE(DrawRectangle(store, image, {0, 0}, {1, 1}, engine::core::Color3::FromLinear(0, 0, 0), .5f));
	CHECK(store.Get<EditableImage>(image)->Pixels == std::vector<uint8_t>{92, 92, 92, 255});
	REQUIRE(DrawRectangle(store, image, {0, 0}, {1, 1}, engine::core::Color3::FromLinear(.5f, .5f, .5f)));
	CHECK(store.Get<EditableImage>(image)->Pixels == std::vector<uint8_t>{188, 188, 188, 255});
	REQUIRE(ResizeEditableImage(store, image, 1, 1));
	CHECK(store.Get<EditableImage>(image)->Space == EditableImageSpace::Linear);
}

TEST_CASE(
	"an image space that is written marks it and the one it has stays quiet", "[scene][editableimage][import]"
) {
	using namespace engine::scene;
	EditableImageClass();
	engine::ecs::Store store("editable-image.space.property");
	const auto image = store.CreateInstance(EditableImageClass(), "Space");
	store.Observe<EditableImage>();
	const engine::core::Name linear("linear"), srgb("srgb"), bad("unknown");
	engine::core::Name actual;
	REQUIRE(store.GetProperty(image, engine::core::Name("ColorSpace"), &actual, sizeof(actual)));
	CHECK(actual == linear);
	store.ClearChanges();
	REQUIRE(SetEditableImageSpace(store, image, EditableImageSpace::Linear));
	CHECK_FALSE(store.Changed<EditableImage>(image));
	REQUIRE(store.SetProperty(image, engine::core::Name("ColorSpace"), &linear, sizeof(linear)));
	CHECK_FALSE(store.Changed<EditableImage>(image));
	CHECK(store.Get<EditableImage>(image)->Revision == 0);
	store.ClearChanges();
	CHECK_FALSE(store.SetProperty(image, engine::core::Name("ColorSpace"), &bad, sizeof(bad)));
	CHECK_FALSE(store.Changed<EditableImage>(image));
	REQUIRE(store.SetProperty(image, engine::core::Name("ColorSpace"), &srgb, sizeof(srgb)));
	CHECK(store.Changed<EditableImage>(image));
	CHECK(store.Get<EditableImage>(image)->Space == EditableImageSpace::SRGB);
	CHECK(store.Get<EditableImage>(image)->Revision == 1);
	store.SetAdoptOnly(true);
	CHECK_FALSE(SetEditableImageSpace(store, image, EditableImageSpace::Linear));
	CHECK(store.Get<EditableImage>(image)->Space == EditableImageSpace::SRGB);
}

using Catch::Approx;
using engine::core::Color3;
using engine::core::Name;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::DrawCircle;
using engine::scene::DrawLine;
using engine::scene::DrawRectangle;
using engine::scene::EditableImage;
using engine::scene::EditableImageClass;
using engine::scene::EditableImageContentName;
using engine::scene::EditableImageFromBuffer;
using engine::scene::EditableImageToBuffer;
using engine::scene::ResizeEditableImage;

namespace {
	Entity MakeEditableImage(Store &store) {
		return store.CreateInstance(EditableImageClass(), "Image");
	}

	// The four bytes at one pixel, or all-zero for one out of range.
	std::array<uint8_t, 4> PixelAt(const EditableImage &image, uint32_t x, uint32_t y) {
		if (x >= image.Width || y >= image.Height) {
			return {0, 0, 0, 0};
		}
		const size_t offset = (static_cast<size_t>(y) * image.Width + x) * 4;
		return {
			image.Pixels[offset], image.Pixels[offset + 1], image.Pixels[offset + 2], image.Pixels[offset + 3]
		};
	}
}

TEST_CASE("a fresh EditableImage is the default size and fully transparent", "[scene][editableimage]") {
	Store store("editableimage.fresh");
	const Entity image = MakeEditableImage(store);

	const EditableImage *held = store.Get<EditableImage>(image);
	REQUIRE(held != nullptr);
	CHECK(held->Width == engine::scene::DEFAULT_EDITABLE_IMAGE_SIZE);
	CHECK(held->Height == engine::scene::DEFAULT_EDITABLE_IMAGE_SIZE);
	CHECK(held->Pixels.size() == static_cast<size_t>(held->Width) * held->Height * 4);
	for (const uint8_t byte : held->Pixels) {
		CHECK(byte == 0);
	}
}

TEST_CASE("Resize reallocates and clears, and refuses an absurd size", "[scene][editableimage]") {
	Store store("editableimage.resize");
	const Entity image = MakeEditableImage(store);

	REQUIRE(DrawRectangle(store, image, Vector2{0, 0}, Vector2{10, 10}, Color3{1.0f, 1.0f, 1.0f}));
	REQUIRE(ResizeEditableImage(store, image, 8, 4));

	const EditableImage *held = store.Get<EditableImage>(image);
	CHECK(held->Width == 8);
	CHECK(held->Height == 4);
	CHECK(held->Pixels.size() == 8 * 4 * 4);
	CHECK(PixelAt(*held, 0, 0)[3] == 0); // The old rectangle did not survive.

	CHECK_FALSE(ResizeEditableImage(store, image, 1u << 20, 1u << 20));

	// Each side is capped as well as the area. One row of sixteen million pixels
	// has the area of a legal sheet and is a texture no device can create.
	constexpr uint32_t CAP = engine::core::MAXIMUM_GAME_IMAGE_SIDE;
	CHECK_FALSE(ResizeEditableImage(store, image, CAP * CAP, 1));
	CHECK_FALSE(ResizeEditableImage(store, image, 1, CAP + 1));
	CHECK(store.Get<EditableImage>(image)->Width == 8);
	CHECK(ResizeEditableImage(store, image, CAP, 1));
	CHECK(ResizeEditableImage(store, image, 1, CAP));
}

TEST_CASE(
	"EditableImage buffers copy tightly packed RGBA pixels without aliasing", "[scene][editableimage]"
) {
	Store store("editableimage.buffer");
	const Entity image = MakeEditableImage(store);
	REQUIRE(ResizeEditableImage(store, image, 2, 2));

	std::vector<std::byte> pixels{
		std::byte{1},
		std::byte{2},
		std::byte{3},
		std::byte{0},
		std::byte{5},
		std::byte{6},
		std::byte{7},
		std::byte{8},
		std::byte{9},
		std::byte{10},
		std::byte{11},
		std::byte{12},
		std::byte{13},
		std::byte{14},
		std::byte{15},
		std::byte{16},
	};
	const std::vector<std::byte> expected = pixels;
	REQUIRE(EditableImageFromBuffer(store, image, pixels));
	const EditableImage *held = store.Get<EditableImage>(image);
	REQUIRE(held != nullptr);
	CHECK(PixelAt(*held, 0, 0) == std::array<uint8_t, 4>{1, 2, 3, 0});
	CHECK(PixelAt(*held, 0, 1) == std::array<uint8_t, 4>{9, 10, 11, 12});

	pixels[0] = std::byte{99};
	CHECK(PixelAt(*held, 0, 0)[0] == 1);
	std::vector<std::byte> copy = EditableImageToBuffer(store, image);
	REQUIRE(copy.size() == 16);
	CHECK(copy == expected);
	copy[3] = std::byte{99};
	CHECK(PixelAt(*held, 0, 0)[3] == 0);
}

TEST_CASE(
	"EditableImage rejects malformed buffers without changing pixels or revision", "[scene][editableimage]"
) {
	Store store("editableimage.buffer-refusal");
	const Entity image = MakeEditableImage(store);
	REQUIRE(ResizeEditableImage(store, image, 2, 1));
	const std::vector<std::byte> valid(8, std::byte{7});
	REQUIRE(EditableImageFromBuffer(store, image, valid));
	const EditableImage *held = store.Get<EditableImage>(image);
	REQUIRE(held != nullptr);
	const std::vector<uint8_t> before = held->Pixels;
	const uint32_t revision = held->Revision;

	CHECK_FALSE(EditableImageFromBuffer(store, image, std::vector<std::byte>(7)));
	CHECK_FALSE(EditableImageFromBuffer(store, image, std::vector<std::byte>(9)));
	CHECK(held->Pixels == before);
	CHECK(held->Revision == revision);
	CHECK(EditableImageFromBuffer(store, image, valid));
	CHECK(held->Revision == revision);

	const Entity notAnImage = store.Create();
	CHECK(EditableImageToBuffer(store, notAnImage).empty());
	CHECK_FALSE(EditableImageFromBuffer(store, notAnImage, valid));

	EditableImage *malformed = store.GetMutable<EditableImage>(image);
	REQUIRE(malformed != nullptr);
	malformed->Pixels.pop_back();
	const uint32_t malformedRevision = malformed->Revision;
	CHECK(EditableImageToBuffer(store, image).empty());
	CHECK_FALSE(EditableImageFromBuffer(store, image, valid));
	CHECK(malformed->Revision == malformedRevision);

	const std::vector<std::byte> empty;
	for (const auto &[width, height] : std::array{
			 std::pair{0u, 1u},
			 std::pair{1u, 0u},
			 std::pair{UINT32_MAX, UINT32_MAX},
		 }) {
		const Entity corrupt = MakeEditableImage(store);
		EditableImage *corruptImage = store.GetMutable<EditableImage>(corrupt);
		REQUIRE(corruptImage != nullptr);
		corruptImage->Width = width;
		corruptImage->Height = height;
		const bool zeroDimension = width == 0 || height == 0;
		corruptImage->Pixels = zeroDimension ? std::vector<uint8_t>{} : std::vector<uint8_t>{1, 2, 3, 4};
		const std::vector<uint8_t> corruptBefore = corruptImage->Pixels;
		const uint32_t corruptRevision = corruptImage->Revision;
		const std::vector<std::byte> &input = zeroDimension ? empty : valid;

		CHECK(EditableImageToBuffer(store, corrupt).empty());
		CHECK_FALSE(EditableImageFromBuffer(store, corrupt, input));
		CHECK(corruptImage->Pixels == corruptBefore);
		CHECK(corruptImage->Revision == corruptRevision);
	}
}

TEST_CASE("DrawRectangle fills exactly its own footprint, clipped to the image", "[scene][editableimage]") {
	Store store("editableimage.rectangle");
	const Entity image = MakeEditableImage(store);
	REQUIRE(ResizeEditableImage(store, image, 16, 16));

	REQUIRE(DrawRectangle(store, image, Vector2{4, 4}, Vector2{4, 4}, Color3{1.0f, 0.0f, 0.0f}));

	const EditableImage *held = store.Get<EditableImage>(image);
	CHECK(PixelAt(*held, 4, 4)[0] == 255);
	CHECK(PixelAt(*held, 7, 7)[0] == 255);
	CHECK(PixelAt(*held, 8, 8)[3] == 0); // Just outside the rectangle.
	CHECK(PixelAt(*held, 3, 4)[3] == 0); // Just outside the other edge.

	// Clipped rather than refused: a rectangle that runs off the image draws
	// what fits.
	REQUIRE(DrawRectangle(store, image, Vector2{14, 14}, Vector2{10, 10}, Color3{0.0f, 1.0f, 0.0f}));
	CHECK(PixelAt(*held, 15, 15)[1] == 255);
}

TEST_CASE(
	"an opaque DrawRectangle writes what a pixel-by-pixel fill writes, whatever was under it",
	"[scene][editableimage]"
) {
	Store store("editableimage.opaque-fill");
	const Entity whole = MakeEditableImage(store);
	const Entity single = MakeEditableImage(store);
	const Color3 under{0.2f, 0.9f, 0.4f};
	const Color3 over{0.7f, 0.1f, 0.35f};

	for (const bool colourSpace : {false, true}) {
		for (const Entity image : {whole, single}) {
			REQUIRE(ResizeEditableImage(store, image, 8, 6));
			EditableImage *prepared = store.GetMutable<EditableImage>(image);
			REQUIRE(prepared != nullptr);
			if (colourSpace) {
				prepared->Space = engine::scene::EditableImageSpace::SRGB;
			}
			// A half-covered background, uneven across the rectangle, so a
			// fill that read its destination would show it.
			REQUIRE(DrawRectangle(store, image, Vector2{0, 0}, Vector2{5, 3}, under, 0.5f));
		}

		// Off two edges, so the copied rows are the clipped ones.
		REQUIRE(DrawRectangle(store, whole, Vector2{-2, 1}, Vector2{6, 9}, over));
		for (int y = 1; y < 6; y++) {
			for (int x = 0; x < 4; x++) {
				REQUIRE(DrawRectangle(
					store, single, Vector2{static_cast<float>(x), static_cast<float>(y)}, Vector2{1, 1}, over
				));
			}
		}

		CHECK(store.Get<EditableImage>(whole)->Pixels == store.Get<EditableImage>(single)->Pixels);
	}
}

TEST_CASE(
	"a transparent draw blends towards the new colour rather than replacing it", "[scene][editableimage]"
) {
	Store store("editableimage.blend");
	const Entity image = MakeEditableImage(store);
	REQUIRE(ResizeEditableImage(store, image, 4, 4));

	REQUIRE(DrawRectangle(store, image, Vector2{0, 0}, Vector2{4, 4}, Color3{1.0f, 1.0f, 1.0f}));
	REQUIRE(DrawRectangle(store, image, Vector2{0, 0}, Vector2{4, 4}, Color3{0.0f, 0.0f, 0.0f}, 0.5f));

	const EditableImage *held = store.Get<EditableImage>(image);
	const auto pixel = PixelAt(*held, 1, 1);
	// Half white blended with half black lands at half grey, not at black -
	// a `transparency` of 1 would draw nothing at all, and 0.5 draws half
	// as much of the new colour as it would at full strength.
	CHECK(static_cast<int>(pixel[0]) == Approx(127).margin(2));
	CHECK(static_cast<int>(pixel[3]) == 255); // Coverage is still full.
}

TEST_CASE("DrawLine reaches both endpoints", "[scene][editableimage]") {
	Store store("editableimage.line");
	const Entity image = MakeEditableImage(store);
	REQUIRE(ResizeEditableImage(store, image, 10, 10));

	REQUIRE(DrawLine(store, image, Vector2{0, 0}, Vector2{9, 9}, Color3{1.0f, 1.0f, 1.0f}));

	const EditableImage *held = store.Get<EditableImage>(image);
	CHECK(PixelAt(*held, 0, 0)[3] == 255);
	CHECK(PixelAt(*held, 9, 9)[3] == 255);
	// A 45-degree line over a square canvas passes through the middle.
	CHECK(PixelAt(*held, 5, 5)[3] == 255);
}

TEST_CASE("DrawCircle fills the disc and leaves the corners of its box untouched", "[scene][editableimage]") {
	Store store("editableimage.circle");
	const Entity image = MakeEditableImage(store);
	REQUIRE(ResizeEditableImage(store, image, 20, 20));

	REQUIRE(DrawCircle(store, image, Vector2{10, 10}, 5.0f, Color3{1.0f, 0.5f, 0.0f}));

	const EditableImage *held = store.Get<EditableImage>(image);
	CHECK(PixelAt(*held, 10, 10)[3] == 255); // The centre.
	CHECK(PixelAt(*held, 10, 5)[3] == 255);	 // On the radius, straight up.
	CHECK(PixelAt(*held, 0, 0)[3] == 0);	 // Corner of the bounding box, outside the disc.
}

TEST_CASE("every door refuses an instance that is not an EditableImage", "[scene][editableimage]") {
	// The registration first, for the reason `EditableMesh.cpp`'s matching case
	// carries in full: this is the one case here that never makes an image, so
	// it is the one that would mint `engine::scene::EditableImage` under the
	// compiler's spelling and abort whichever case the shuffle ran next.
	engine::scene::RegisterSceneComponents();

	Store store("editableimage.wrongtype");
	const Entity notAnImage = store.Create();

	CHECK_FALSE(ResizeEditableImage(store, notAnImage, 8, 8));
	CHECK_FALSE(DrawRectangle(store, notAnImage, Vector2{}, Vector2{1, 1}, Color3{}));
	CHECK_FALSE(DrawLine(store, notAnImage, Vector2{}, Vector2{1, 1}, Color3{}));
	CHECK_FALSE(DrawCircle(store, notAnImage, Vector2{}, 1.0f, Color3{}));
	CHECK_FALSE(EditableImageContentName(store, notAnImage).IsValid());
	CHECK_FALSE(EditableImageContentName(store, NULL_ENTITY).IsValid());
}

TEST_CASE("the content name is stable and distinct per instance", "[scene][editableimage]") {
	Store store("editableimage.contentname");
	const Entity a = MakeEditableImage(store);
	const Entity b = MakeEditableImage(store);

	const Name nameA = EditableImageContentName(store, a);
	const Name nameB = EditableImageContentName(store, b);
	REQUIRE(nameA.IsValid());
	REQUIRE(nameB.IsValid());
	CHECK(nameA != nameB);
	CHECK(EditableImageContentName(store, a) == nameA);
}

TEST_CASE("editable image packing authoring validates attributes and revisions", "[scene][editableimage]") {
	engine::scene::RegisterSceneComponents();
	Store store("editableimage.packing");
	const Entity image = MakeEditableImage(store);
	engine::scene::EditablePacking policy;
	policy.Attributes = static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Colour);
	policy.Format = engine::scene::EditablePackingFormat::Unsigned4;
	REQUIRE(engine::scene::SetEditableImagePacking(store, image, policy));
	const auto *changed = store.Get<engine::scene::EditableImage>(image);
	REQUIRE(changed != nullptr);
	CHECK(changed->Revision == 1);
	CHECK(changed->Packing.Revision == 1);
	policy.Attributes = static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Position);
	CHECK_FALSE(engine::scene::SetEditableImagePacking(store, image, policy));
}

TEST_CASE("replica image edits require predicted local ownership", "[scene][editableimage]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	ecs::Store store("local-images");
	const auto authority = store.CreateInstance(scene::EditableImageClass(), "Authority");
	const auto local = store.CreatePredictedInstance(scene::EditableImageClass(), "Local");
	const auto camera = store.CreatePredictedInstance(ecs::Classes::Find(core::Name("Camera")), "Camera");
	const auto child = store.CreatePredictedInstance(scene::EditableImageClass(), "CameraImage");
	REQUIRE(store.SetParent(child, camera));
	store.Set(authority, ecs::ClientLocal{});
	store.SetAdoptOnly(true);
	const std::array pixels{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{255}};
	CHECK_FALSE(scene::SetEditableImagePixels(store, authority, 1, 1, pixels));
	CHECK_FALSE(scene::SetEditableImagePixels(store, local, 1, 1, pixels));
	CHECK_FALSE(scene::ResizeEditableImage(store, authority, 1, 1));
	CHECK_FALSE(scene::DrawRectangle(store, authority, {}, {1, 1}, {1, 0, 0}));
	store.Set(local, ecs::ClientLocal{});
	REQUIRE(scene::SetEditableImagePixels(store, local, 1, 1, pixels));
	REQUIRE(scene::SetEditableImageSpace(store, local, scene::EditableImageSpace::SRGB));
	REQUIRE(scene::EditableImageFromBuffer(store, local, pixels));
	CHECK(scene::EditableImageToBuffer(store, local) == std::vector<std::byte>(pixels.begin(), pixels.end()));
	REQUIRE(scene::SetEditableImagePixels(store, child, 1, 1, pixels));
	CHECK(store.Get<scene::EditableImage>(authority)->Revision == 0);
}

TEST_CASE(
	"saved pixels load the raw form and refuse a corrupt or oversized packed one", "[scene][editableimage]"
) {
	Store store("editableimage.saved-forms");
	const Entity image = MakeEditableImage(store);
	REQUIRE(ResizeEditableImage(store, image, 2, 1));
	std::string saved;
	REQUIRE(store.GetProperty(image, Name("Pixels"), &saved, sizeof(saved)));
	CHECK(saved.starts_with("atomic-image-2:"));

	// The raw form files written before the packed one still carry: width,
	// height, colour space and the RGBA8 rows.
	engine::core::ByteWriter raw;
	raw.WriteUInt32(2);
	raw.WriteUInt32(1);
	raw.WriteUInt8(static_cast<uint8_t>(engine::scene::EditableImageSpace::SRGB));
	for (const uint8_t byte : {10, 20, 30, 255, 40, 50, 60, 128})
		raw.WriteUInt8(byte);
	const Entity old = MakeEditableImage(store);
	std::string text = "atomic-image-1:" + engine::core::EncodeBase64(raw.Bytes());
	REQUIRE(store.SetProperty(old, Name("Pixels"), &text, sizeof(text)));
	const EditableImage *loaded = store.Get<EditableImage>(old);
	REQUIRE(loaded != nullptr);
	CHECK(loaded->Width == 2);
	CHECK(loaded->Height == 1);
	CHECK(loaded->Space == engine::scene::EditableImageSpace::SRGB);
	CHECK(loaded->Pixels == std::vector<uint8_t>{10, 20, 30, 255, 40, 50, 60, 128});

	// Every refusal leaves the image it was written to as it was.
	const auto refused = [&](std::string hostile) {
		CHECK_FALSE(store.SetProperty(image, Name("Pixels"), &hostile, sizeof(hostile)));
		CHECK(store.Get<EditableImage>(image)->Width == 2);
	};
	refused("atomic-image-2:not base64!");
	refused("atomic-image-2:" + engine::core::EncodeBase64(raw.Bytes()));
	// A zstd frame header declaring a terabyte, refused before it is allocated.
	engine::core::ByteWriter huge;
	huge.WriteUInt32(0xFD2FB528u);
	huge.WriteUInt8(0xE0);
	huge.WriteUInt64(uint64_t(1) << 40);
	refused("atomic-image-2:" + engine::core::EncodeBase64(huge.Bytes()));
}
