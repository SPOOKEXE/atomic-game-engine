#include <engine/ecs/EnumTable.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/RenderingProfile.hpp>
#include <engine/world/World.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.world.renderingprofile")

using engine::core::Name;
using engine::ecs::EnumTable;
using namespace engine::world;

TEST_CASE("rendering profiles are one open set of names", "[world]") {
	RegisterRenderingProfiles();
	const Name set = RenderingProfileEnum();
	CHECK(EnumTable::Has(set, Name("WorldSetting")));
	for (size_t index = 1; index < static_cast<size_t>(RenderingProfile::Count); index++) {
		const Name frame = FrameName(static_cast<RenderingProfile>(index));
		INFO(frame.Text());
		CHECK(EnumTable::Has(set, frame));
		CHECK(MemberOfFrame(frame) == frame);
		CHECK(FrameOfMember(frame) == frame);
		CHECK(FrameNameInFile(frame.Text()) == frame);
	}
	CHECK(FrameName(RenderingProfile::RayTracedQuality) == Name("RayTracedQuality"));

	// No choice is an empty name where it is stored, and a member where somebody picks it.
	CHECK_FALSE(FrameName(RenderingProfile::WorldSetting).IsValid());
	CHECK(MemberOfFrame({}) == Name("WorldSetting"));
	CHECK_FALSE(FrameOfMember(Name("WorldSetting")).IsValid());

	const Name own("RenderingProfileTestFrame");
	CHECK_FALSE(EnumTable::Has(set, own));
	OfferFrame(own);
	OfferFrame({});
	CHECK(EnumTable::Has(set, own));

	CHECK(WorldSettings{}.RenderingProfile == Name("DefaultPBR"));
}

TEST_CASE("files from before the set had names still name the engine's frames", "[world]") {
	CHECK(FrameNameInFile("Default 2D") == FrameName(RenderingProfile::Default2D));
	CHECK(FrameNameInFile("Default Orthographic") == FrameName(RenderingProfile::DefaultOrthographic));
	CHECK(FrameNameInFile("Default PBR") == FrameName(RenderingProfile::DefaultPBR));
	CHECK(FrameNameInFile("Default Pseudo 3D") == FrameName(RenderingProfile::DefaultPseudo3D));
	CHECK(FrameNameInFile("Path Traced") == FrameName(RenderingProfile::PathTraced));
	CHECK(FrameNameInFile("Raster Upscaled") == FrameName(RenderingProfile::RasterUpscaled));
	CHECK(FrameNameInFile("Ray Traced Performance") == FrameName(RenderingProfile::RayTracedPerformance));
	CHECK(FrameNameInFile("Ray Traced Quality") == FrameName(RenderingProfile::RayTracedQuality));
	CHECK(FrameNameInFile("My Frame") == Name("My Frame"));
	CHECK_FALSE(FrameNameInFile("").IsValid());
}
