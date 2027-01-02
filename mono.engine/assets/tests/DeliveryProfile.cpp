#include <engine/assets/AssetKind.hpp>
#include <engine/assets/DeliveryProfile.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.assets.delivery-profile");

using namespace engine::assets;

TEST_CASE("a variant name says its profile and its asset", "[assets][variant]") {
	for (const DeliveryProfile profile : VariantProfiles()) {
		const std::string name = VariantName(profile, "models/crate.atex");
		const VariantParts parts = SplitVariant(name);
		CHECK(parts.Profile == profile);
		CHECK(parts.Name == "models/crate.atex");
		CHECK(DeliveryProfileOf(Describe(profile)) == profile);
	}
	CHECK(VariantName(DeliveryProfile::Base, "a.atex") == "a.atex");
	CHECK(DeliveryProfileOf("base") == DeliveryProfile::Base);
	CHECK_FALSE(DeliveryProfileOf("console").has_value());

	const std::string level = "models/crate.amesh.auto-lod-1.reduced-1056964608";
	CHECK(KindOfName(level) == AssetKind::Mesh);
	CHECK(KindOfName(VariantName(DeliveryProfile::Mobile, level)) == AssetKind::Mesh);
	CHECK(IsGeneratedLevel(level));
	CHECK_FALSE(IsAuthored(level));
	CHECK_FALSE(IsAuthored("@mobile/a.atex"));
	CHECK(IsAuthored("models/crate.amesh"));

	// Names an author may already have are base assets, not broken variants.
	for (const std::string_view plain : {"", "@", "@mobile", "@mobile/", "@console/a.atex", "a/@mobile/b"}) {
		const VariantParts parts = SplitVariant(plain);
		CHECK(parts.Profile == DeliveryProfile::Base);
		CHECK(parts.Name == plain);
	}
}
