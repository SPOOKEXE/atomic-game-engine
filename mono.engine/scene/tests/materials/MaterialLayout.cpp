#include <engine/scene/Components.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>

TEST_SUITE_ID("engine.scene.materiallayout")

using namespace engine;
using namespace engine::scene;

TEST_CASE("a layout packs parameters without crossing a group of four", "[scene][material]") {
	const auto layout = ParseMaterialLayout(
		"#pragma parameter vec3 a = 1, 2, 3\n#pragma parameter float b\n#pragma parameter vec2 c\n"
		"#pragma parameter vec3 d\n#pragma texture t\n"
	);
	REQUIRE(layout.Error.empty());
	CHECK(layout.Find("a")->Offset == 0);
	CHECK(layout.Find("b")->Offset == 3);
	CHECK(layout.Find("c")->Offset == 4);
	CHECK(layout.Find("d")->Offset == 8);
	CHECK(layout.Find("a")->Default[2] == 3.0f);
	CHECK(layout.FindTexture("t") == 0);
	CHECK(layout.FindTexture("a") == -1);
	CHECK_FALSE(ParseMaterialLayout(
					"#pragma parameter vec4 a\n#pragma parameter vec4 b\n"
					"#pragma parameter vec4 c\n#pragma parameter vec4 d\n"
					"#pragma parameter float e\n"
	)
					.Error.empty());
	CHECK_FALSE(ParseMaterialLayout("#pragma parameter float a\n#pragma texture a\n").Error.empty());
}

TEST_CASE("material values survive their text and malformed text changes nothing", "[scene][material]") {
	const auto layout = ParseMaterialLayout("#pragma parameter vec2 a\n#pragma parameter float b\n");
	SurfaceAppearance appearance;
	const float pair[]{0.1f, -2.5e-7f};
	REQUIRE(SetMaterialParameter(appearance, *layout.Find("a"), pair, 2));
	CHECK_FALSE(SetMaterialParameter(appearance, *layout.Find("a"), pair, 1));
	const std::string text = FormatMaterialParameters(appearance);
	SurfaceAppearance loaded;
	REQUIRE(ParseMaterialParameters(text, loaded));
	CHECK(loaded.MaterialParameterMask == 3);
	CHECK(loaded.MaterialParameters[0] == pair[0]);
	CHECK(loaded.MaterialParameters[1] == pair[1]);
	for (const char *bad : {"16=1", "0=nan", "0=inf", "a=1", "0", "0=1;;x"}) {
		INFO(bad);
		CHECK_FALSE(ParseMaterialParameters(bad, loaded));
		CHECK(loaded.MaterialParameterMask == 3);
	}
	REQUIRE(SetMaterialParameter(loaded, *layout.Find("a"), nullptr, 0));
	CHECK(FormatMaterialParameters(loaded).empty());
	REQUIRE(ParseMaterialParameters("", appearance));
	CHECK(appearance.MaterialParameterMask == 0);
}

TEST_CASE("a texture array declares its layers and a layer set names them", "[scene][material]") {
	const auto layout = ParseMaterialLayout("#pragma texture details[4]\n#pragma texture mask\n");
	REQUIRE(layout.Error.empty());
	CHECK(layout.Textures == std::vector<std::string>{"details", "mask"});
	CHECK(layout.TextureLayers == std::vector<uint32_t>{4, 0});
	CHECK_FALSE(ParseMaterialLayout("#pragma texture details[0]\n").Error.empty());
	CHECK_FALSE(ParseMaterialLayout("#pragma texture details[17]\n").Error.empty());
	CHECK_FALSE(ParseMaterialLayout("#pragma texture details[2\n").Error.empty());

	const std::array names{core::Name("a.atex"), core::Name("b.atex")};
	const std::string set = ComposeLayerSet(names);
	CHECK(set == "layers:a.atex|b.atex");
	CHECK(IsLayerSet(set));
	CHECK(ExpandLayerSet(set) == std::vector<core::Name>(names.begin(), names.end()));
	CHECK(ExpandLayerSet("a.atex").empty());
	const std::array bad{core::Name("a|b")};
	CHECK(ComposeLayerSet(bad).empty());
}

TEST_CASE("a shelled surface says how many layers and which values are its height", "[scene][material]") {
	const auto layout = ParseMaterialLayout(
		"#pragma shells 24 height size\n#pragma parameter vec3 tint\n"
		"#pragma parameter float height = 0.5\n#pragma parameter float size = 3\n"
	);
	REQUIRE(layout.Error.empty());
	CHECK(layout.Shells.Count == 24);
	SurfaceAppearance appearance;
	const auto height = [&] {
		return layout.Shells.Height(appearance.MaterialParameters, appearance.MaterialParameterMask);
	};
	CHECK(height() == 1.5f);
	const float own = 0.25f, inward = -1.0f;
	REQUIRE(SetMaterialParameter(appearance, *layout.Find("height"), &own, 1));
	CHECK(height() == 0.75f);
	// A coat never grows into the body.
	REQUIRE(SetMaterialParameter(appearance, *layout.Find("size"), &inward, 1));
	CHECK(height() == 0.0f);

	// Its plants are found ahead, on the mesh or on the world.
	const auto grown = ParseMaterialLayout(
		"#pragma shells 8 size\n#pragma points size world\n"
		"#pragma parameter float size = 2\n#pragma parameter float world = 0\n"
	);
	REQUIRE(grown.Error.empty());
	CHECK(grown.Shells.Points);
	CHECK_FALSE(layout.Shells.Points);
	CHECK(layout.Shells.PointSize(appearance.MaterialParameters, appearance.MaterialParameterMask) == 0.0f);
	SurfaceAppearance field;
	const auto metres = [&] {
		return grown.Shells.PointSize(field.MaterialParameters, field.MaterialParameterMask);
	};
	CHECK(metres() == 2.0f);
	const float on = 1.0f;
	REQUIRE(SetMaterialParameter(field, *grown.Find("size"), &own, 1));
	CHECK(metres() == 0.25f);
	const auto onWorld = [&] {
		return grown.Shells.PointsOnWorld(field.MaterialParameters, field.MaterialParameterMask);
	};
	CHECK_FALSE(onWorld());
	REQUIRE(SetMaterialParameter(field, *grown.Find("world"), &on, 1));
	CHECK(onWorld());
	CHECK(metres() == 0.25f);

	CHECK(ParseMaterialLayout("#pragma parameter float a\n").Shells.Count == 0);
	for (const char *bad :
		 {"#pragma shells 24\n",
		  "#pragma shells 1 a\n",
		  "#pragma shells 65 a\n",
		  "#pragma shells a 24\n",
		  "#pragma shells 24 missing\n",
		  "#pragma shells 24 wide\n",
		  "#pragma shells 24 a a a\n",
		  "#pragma shells 24 a, a\n",
		  "#pragma points a a\n",
		  "#pragma shells 24 a\n#pragma points a\n",
		  "#pragma shells 24 a\n#pragma points a wide\n",
		  "#pragma shells 24 a\n#pragma points a a\n#pragma points a a\n",
		  "#pragma shells 24 a\n#pragma shells 8 a\n"}) {
		INFO(bad);
		const auto refused = ParseMaterialLayout(
			"#pragma parameter float a = 1\n#pragma parameter vec2 wide\n" + std::string(bad)
		);
		CHECK_FALSE(refused.Error.empty());
	}
}
