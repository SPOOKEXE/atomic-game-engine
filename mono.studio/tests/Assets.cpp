// Which properties get a content picker.
//
// **Reachable headlessly because the decision has no imgui in it.** The picker
// is a modal; what can be *wrong* is the table saying `Mesh` names a mesh and
// `Name` does not - and a table that answered `Unknown` for a real content
// property is a text field where a picker should be, which nothing fails on and
// nobody notices until they mistype a mesh name.
//
// This is also the file that will fail when somebody adds a content property and
// forgets this table, which is the whole reason the trade in `Assets.hpp` is
// acceptable: the cost is a missing convenience, and it is pinned rather than
// left to be discovered.

#include "AssetPublication.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <studio/Assets.hpp>

TEST_SUITE_ID("studio.assets")
TEST_DEPENDS("engine.assets.signature")
TEST_DEPENDS("studio.contentsources")

using engine::assets::AssetKind;
using studio::ContentKindOfProperty;

TEST_CASE("asset publication signs with the effective publisher and refuses bad seeds", "[studio][assets]") {
	SECTION("asset publication uses the effective delivery publisher") {
		const std::string developmentSeed =
			"a70e1c9d54338b62f1402ad67718bc0593ee6f214cb80d7a35c2998650fb1348";
		studio::ContentSources content = studio::ContentSources::Default();
		std::string failure = "previous refusal";
		const auto signing = studio::ReadAssetPublishingKey(developmentSeed, content, failure);
		REQUIRE(signing);
		CHECK(signing->Public() == engine::assets::DevelopmentPublisher());
		CHECK(failure.empty());
		CHECK_FALSE(studio::ReadAssetPublishingKey(std::string(64, '1'), content, failure));
		CHECK(failure == "signing key does not match the configured content publisher");
		CHECK(content.PublisherKey == engine::assets::DevelopmentPublisher().ToHex());

		std::array<std::byte, engine::assets::SigningKey::SEED_BYTES> otherSeed{};
		otherSeed.fill(std::byte{0x11});
		const auto otherSigning = engine::assets::SigningKey::FromSeed(otherSeed);
		REQUIRE(otherSigning);
		content.UniversePublisherKey = otherSigning->Public().ToHex();
		CHECK_FALSE(studio::ReadAssetPublishingKey(developmentSeed, content, failure));
		REQUIRE(studio::ReadAssetPublishingKey(std::string(64, '1'), content, failure));
		CHECK(failure.empty());
		CHECK(content.PublisherKey == engine::assets::DevelopmentPublisher().ToHex());
		content.UniversePublisherKey = "invalid publisher";
		CHECK_FALSE(studio::ReadAssetPublishingKey(std::string(64, '1'), content, failure));
		CHECK(failure == "configure a content publisher before publishing");
		content.UniversePublisherKey.clear();
		content.PublisherKey.clear();
		CHECK_FALSE(studio::ReadAssetPublishingKey(developmentSeed, content, failure));
	}

	SECTION("asset publication refuses malformed signing seeds") {
		const studio::ContentSources content = studio::ContentSources::Default();
		std::string failure;
		CHECK_FALSE(studio::ReadAssetPublishingKey({}, content, failure));
		CHECK(failure == "the signing key is 64 hex characters");
		CHECK_FALSE(studio::ReadAssetPublishingKey(std::string(63, '1'), content, failure));
		for (const auto pair : {"+1", " 1", "1g", "g1"}) {
			const std::string seed = std::string(pair) + std::string(62, '1');
			CHECK_FALSE(studio::ReadAssetPublishingKey(seed, content, failure));
			CHECK(failure == "the signing key is not hex");
		}
	}
}

TEST_CASE("a picker is offered exactly on the properties that name content", "[studio][assets]") {
	SECTION("the properties that name content are the ones that get a picker") {
		CHECK(ContentKindOfProperty("MeshId") == AssetKind::Mesh);
		CHECK(ContentKindOfProperty("ColorMap") == AssetKind::Texture);
		CHECK(ContentKindOfProperty("NormalMap") == AssetKind::Texture);
		CHECK(ContentKindOfProperty("RoughnessMap") == AssetKind::Texture);
		CHECK(ContentKindOfProperty("MetalnessMap") == AssetKind::Texture);

		CHECK(ContentKindOfProperty("Mesh") == AssetKind::Unknown);

		// **One row covers `ParticleEmitter`, `Beam` and `Trail`**, which is the
		// point of keying on the property rather than the class: three classes,
		// one spelling, one answer.
		CHECK(ContentKindOfProperty("Texture") == AssetKind::Texture);

		CHECK(ContentKindOfProperty("SoundId") == AssetKind::Audio);
		CHECK(ContentKindOfProperty("Video") == AssetKind::Video);
		CHECK(ContentKindOfProperty("Image") == AssetKind::Texture);

		// The `Material` instance's one property. **`MaterialId` and not
		// `Material`**, which is the row below's other half: the class is called
		// `Material` and a property of the same name would read as a
		// self-reference, so this tree spells an asset name `<Thing>Id` - `MeshId`,
		// `SoundId`.
		CHECK(ContentKindOfProperty("MaterialId") == AssetKind::Material);
	}

	SECTION("an ordinary property gets no picker") {
		// **Most `Name` properties are labels, and a modal over one would be a
		// dialog in the way.** `Name` itself is the case that would be worst: every
		// instance in the tree has one.
		CHECK(ContentKindOfProperty("Name") == AssetKind::Unknown);

		// **`Material` is still not a content property, and now for a second
		// reason.** It was an enum on `BasePart` and is not a property at all any
		// more: `Surface::Material` is the only thing left spelled that way, and it
		// names a `SurfaceTable` row rather than an asset.
		CHECK(ContentKindOfProperty("Material") == AssetKind::Unknown);
		CHECK(ContentKindOfProperty("Anchored") == AssetKind::Unknown);
		CHECK(ContentKindOfProperty("") == AssetKind::Unknown);
	}

	SECTION("the match is exact and not a prefix") {
		// **`Beam.TextureSpeed` and `Beam.TextureLength` are numbers**, and a
		// prefix match would have put a texture picker on both - which would be a
		// modal that cannot write the property it was opened for.
		CHECK(ContentKindOfProperty("TextureSpeed") == AssetKind::Unknown);
		CHECK(ContentKindOfProperty("TextureLength") == AssetKind::Unknown);
		CHECK(ContentKindOfProperty("ImageColor3") == AssetKind::Unknown);
		CHECK(ContentKindOfProperty("ImageTransparency") == AssetKind::Unknown);
		CHECK(ContentKindOfProperty("ImageRectSize") == AssetKind::Unknown);

		// And it is case-sensitive, matching how `PropertyDescriptor::Spelling`
		// stores it - a lookup that lowercased would match a property nobody
		// declared.
		CHECK(ContentKindOfProperty("mesh") == AssetKind::Unknown);
	}

	SECTION("a Material's Shader is content and a lens's is another kind of program") {
		engine::scene::RegisterSceneClasses();
		const auto material = engine::ecs::Classes::Find(engine::core::Name("Material"));
		const auto lens = engine::ecs::Classes::Find(engine::core::Name("ShaderLens"));
		REQUIRE(material.IsValid());
		REQUIRE(lens.IsValid());
		CHECK(ContentKindOfProperty(material, "Shader") == AssetKind::Shader);
		CHECK(ContentKindOfProperty(lens, "Shader") == AssetKind::Unknown);
	}

	SECTION("an emitter's meshes are content and a soft body's is a part") {
		engine::scene::RegisterSceneClasses();
		engine::effects::RegisterEffectClasses();
		const auto emitter = engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter"));
		const auto body = engine::ecs::Classes::Find(engine::core::Name("SoftBody"));
		REQUIRE(emitter.IsValid());
		REQUIRE(body.IsValid());
		CHECK(ContentKindOfProperty(emitter, "Mesh") == AssetKind::Mesh);
		CHECK(ContentKindOfProperty(emitter, "FarMesh") == AssetKind::Mesh);
		CHECK(ContentKindOfProperty(body, "Mesh") == AssetKind::Unknown);
	}

	SECTION("image slots include GUI states, scrolling bars and typed sky faces") {
		engine::scene::RegisterSceneClasses();
		for (const std::string_view property :
			 {"HoverImage", "PressedImage", "TopImage", "MidImage", "BottomImage", "PackedPbrMap"})
			CHECK(ContentKindOfProperty(property) == AssetKind::Texture);
		const auto sky = engine::ecs::Classes::Find(engine::core::Name("SkyboxTextures"));
		const auto part = engine::ecs::Classes::Find(engine::core::Name("Part"));
		REQUIRE(sky.IsValid());
		REQUIRE(part.IsValid());
		for (const std::string_view face : {"Front", "Back", "Left", "Right", "Up", "Down"}) {
			CHECK(ContentKindOfProperty(sky, face) == AssetKind::Texture);
			CHECK(ContentKindOfProperty(part, face) == AssetKind::Unknown);
			CHECK(ContentKindOfProperty(face) == AssetKind::Unknown);
		}
	}
}
