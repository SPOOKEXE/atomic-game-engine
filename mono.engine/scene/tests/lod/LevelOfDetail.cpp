// Decision 19, exercised: LOD selection targets quad utilization.
//
// The cases that matter are the ones a distance ladder would get wrong. A large
// object and a small one at the same distance cover different areas of the
// screen and want different levels, and area per triangle is the number that
// says so on a phone and on a workstation alike.

#include <engine/core/Name.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.levelofdetail")

using engine::core::Name;
using engine::scene::DEFAULT_TARGET_QUAD_AREA;
using engine::scene::IMPOSTOR_FADE;
using engine::scene::IMPOSTOR_PIXELS;
using engine::scene::ImpostorDistance;
using engine::scene::ImpostorPixels;
using engine::scene::ImpostorShare;
using engine::scene::LevelMesh;
using engine::scene::LevelOfDetail;
using engine::scene::LevelTriangles;
using engine::scene::LOD_LEVELS;
using engine::scene::LODAuto;
using engine::scene::LODCustom;
using engine::scene::LodStrategy;
using engine::scene::MeshCatalogue;
using engine::scene::ResolveMeshLOD;
using engine::scene::SelectLevel;

namespace {
	const Name &BaseMesh() {
		static const Name name("lod_test.Statue");
		return name;
	}

	MeshCatalogue CatalogueWith(uint32_t triangles) {
		MeshCatalogue catalogue;
		catalogue.Triangles[BaseMesh().Id()] = triangles;
		return catalogue;
	}

	// A decimated ladder over a ten-thousand-triangle base: 10000, 5000, 2500,
	// 1250 triangles.
	LevelOfDetail DecimatedLadder() {
		LevelOfDetail ladder;
		ladder.Strategy = LodStrategy::Decimated;
		ladder.Levels = LOD_LEVELS;
		return ladder;
	}
}

TEST_CASE("ResolveMeshLOD layers custom levels over automatic ones and falls back on nil", "[scene][lod]") {
	LODAuto automatic;
	automatic.Meshes[0] = Name("lod_test.auto-half");
	automatic.Meshes[1] = Name("lod_test.auto-quarter");
	automatic.Meshes[2] = Name("lod_test.auto-eighth");
	automatic.Ratios[0] = 0.45f;
	automatic.Ratios[1] = 0.2f;
	automatic.TargetQuadArea = 8.0f;
	automatic.Billboard = Name("lod_test.auto-impostor");

	LODCustom custom;
	custom.Meshes[0] = Name("lod_test.custom-half");
	custom.Meshes[2] = Name("lod_test.custom-eighth");
	custom.Ratios[0] = 0.4f;
	custom.Ratios[2] = 0.1f;
	custom.TargetQuadArea = 16.0f;

	// A level custom leaves nil falls back to automatic, billboard included.
	LevelOfDetail resolved = ResolveMeshLOD(&automatic, &custom);
	CHECK(resolved.Strategy == LodStrategy::Authored);
	CHECK(resolved.Levels == LOD_LEVELS);
	CHECK(resolved.Meshes[0] == custom.Meshes[0]);
	CHECK(resolved.Meshes[1] == automatic.Meshes[1]);
	CHECK(resolved.Meshes[2] == custom.Meshes[2]);
	CHECK(resolved.Ratios[0] == 0.4f);
	CHECK(resolved.Ratios[1] == 0.2f);
	CHECK(resolved.Ratios[2] == 0.1f);
	CHECK(resolved.TargetQuadArea == 16.0f);
	CHECK(resolved.Billboard == automatic.Billboard);

	custom.Billboard = Name("lod_test.custom-impostor");
	CHECK(ResolveMeshLOD(&automatic, &custom).Billboard == custom.Billboard);

	// Custom alone never reads the absent automatic component.
	LODCustom only;
	only.Meshes[0] = Name("lod_test.custom-only");
	only.Ratios[0] = 0.5f;
	only.Levels = 2;
	resolved = ResolveMeshLOD(nullptr, &only);
	CHECK(resolved.Strategy == LodStrategy::Authored);
	CHECK(resolved.Levels == 2);
	CHECK(resolved.Meshes[0] == only.Meshes[0]);

	// Automatic alone keeps its own strategy and count.
	LODAuto reduced;
	reduced.Meshes[0] = Name("lod_test.auto-half-only");
	reduced.Meshes[1] = Name("lod_test.auto-quarter-only");
	reduced.Levels = 3;
	reduced.Strategy = LodStrategy::Reduced;
	resolved = ResolveMeshLOD(&reduced, nullptr);
	CHECK(resolved.Strategy == LodStrategy::Reduced);
	CHECK(resolved.Levels == 3);
	CHECK(resolved.Meshes[0] == reduced.Meshes[0]);
	CHECK(resolved.Meshes[1] == reduced.Meshes[1]);
	CHECK_FALSE(resolved.Meshes[2].IsValid());

	// A billboard alone supplies the final level.
	LODAuto impostor;
	impostor.Billboard = Name("lod_test.impostor-only");
	resolved = ResolveMeshLOD(&impostor, nullptr);
	CHECK(resolved.Strategy == LodStrategy::Decimated);
	CHECK(resolved.Levels == 2);
	CHECK(resolved.Billboard == impostor.Billboard);

	// Given the base mesh, a blank automatic level resolves to the name of the
	// artifact generated for it.
	LODAuto blank;
	blank.Ratios[0] = 0.5f;
	blank.Ratios[1] = 0.25f;
	blank.Levels = 3;
	LODCustom quarter;
	quarter.Meshes[1] = Name("lod_test.authored-quarter");
	quarter.Ratios[1] = 0.2f;
	quarter.Levels = 3;
	resolved = ResolveMeshLOD(BaseMesh(), &blank, &quarter);
	CHECK(resolved.Levels == 3);
	CHECK(resolved.Meshes[0] == engine::scene::AutoMeshLodArtifactName(BaseMesh(), 1, 0.5f));
	CHECK(resolved.Meshes[1] == quarter.Meshes[1]);
}

TEST_CASE("SelectLevel picks the finest level whose triangles clear the target area", "[scene][lod]") {
	const MeshCatalogue catalogue = CatalogueWith(10000);
	const LevelOfDetail ladder = DecimatedLadder();

	// Two million pixels over ten thousand triangles is two hundred pixels a
	// triangle, past a quad even at the finest level.
	CHECK(SelectLevel(ladder, catalogue, BaseMesh(), 2000000.0f) == 0);

	// Ten thousand pixels: one pixel a triangle at level zero, two at level
	// one, four at level two, the first that clears the four-pixel quad. Level
	// three clears it too and is not chosen: the finest acceptable level is the
	// most detail worth shading.
	CHECK(SelectLevel(ladder, catalogue, BaseMesh(), 10000.0f) == 2);
	CHECK(SelectLevel(ladder, catalogue, BaseMesh(), 5000.0f) == LOD_LEVELS - 1);

	// Area and not distance: two parts at one distance, one covering a hundred
	// times the other, want different levels from the same ladder.
	CHECK(
		SelectLevel(ladder, catalogue, BaseMesh(), 400000.0f) <
		SelectLevel(ladder, catalogue, BaseMesh(), 4000.0f)
	);

	// A raised target takes a coarser level sooner, which is the dial a game
	// turns to trade sharpness for frame time; zero means the default target,
	// so a ladder nobody tuned still advances.
	LevelOfDetail sharp = DecimatedLadder();
	sharp.TargetQuadArea = 1.0f;
	LevelOfDetail cheap = DecimatedLadder();
	cheap.TargetQuadArea = 64.0f;
	CHECK(
		SelectLevel(cheap, catalogue, BaseMesh(), 20000.0f) >
		SelectLevel(sharp, catalogue, BaseMesh(), 20000.0f)
	);

	LevelOfDetail explicitly = DecimatedLadder();
	explicitly.TargetQuadArea = DEFAULT_TARGET_QUAD_AREA;
	CHECK(
		SelectLevel(ladder, catalogue, BaseMesh(), 30000.0f) ==
		SelectLevel(explicitly, catalogue, BaseMesh(), 30000.0f)
	);
}

TEST_CASE("SelectLevel stays at level zero rather than guess", "[scene][lod]") {
	const MeshCatalogue catalogue = CatalogueWith(10000);

	// A strategy of none never leaves level zero.
	LevelOfDetail off;
	off.Levels = LOD_LEVELS;
	CHECK(SelectLevel(off, catalogue, BaseMesh(), 1.0f) == 0);

	// `MeshCatalogue`'s zero means "not known here", not "empty": choosing from
	// it would drop every mesh to its lowest detail while content arrives.
	const MeshCatalogue empty;
	CHECK(SelectLevel(DecimatedLadder(), empty, BaseMesh(), 4.0f) == 0);

	// A NaN or negative area selects level zero, not the coarsest, which would
	// turn a part into a blob on whichever machine produced the NaN.
	const float nothing = 0.0f;
	CHECK(SelectLevel(DecimatedLadder(), catalogue, BaseMesh(), nothing / nothing) == 0);
	CHECK(SelectLevel(DecimatedLadder(), catalogue, BaseMesh(), -5.0f) == 0);

	// `Levels` arrives from a file somebody else wrote and every loop indexes
	// `Meshes` with it, so it is clamped rather than trusted.
	LevelOfDetail broken = DecimatedLadder();
	broken.Levels = 200;
	CHECK(SelectLevel(broken, catalogue, BaseMesh(), 10000.0f) < LOD_LEVELS);
	broken.Levels = 0;
	CHECK(SelectLevel(broken, catalogue, BaseMesh(), 10000.0f) == 0);
}

TEST_CASE("a level's mesh and triangles come from the base, the ratio or the catalogue", "[scene][lod]") {
	// Level zero is the base mesh and is not stored twice: repointing `MeshId`
	// would leave a second copy behind. A level naming nothing falls back to
	// the base rather than an invalid name, which would draw the default cube.
	LevelOfDetail authored;
	authored.Strategy = LodStrategy::Authored;
	authored.Levels = LOD_LEVELS;
	CHECK(LevelMesh(authored, BaseMesh(), 0) == BaseMesh());
	CHECK(LevelMesh(authored, BaseMesh(), 2) == BaseMesh());

	// A published coarse mesh has a real count, and the ratio answers only
	// until it has arrived; the two need not agree.
	const Name coarse("lod_test.StatueLow");
	MeshCatalogue catalogue = CatalogueWith(10000);
	authored.Levels = 2;
	authored.Meshes[0] = coarse;
	authored.Ratios[0] = 0.5f;
	CHECK(LevelTriangles(authored, catalogue, BaseMesh(), 1) == 5000);
	catalogue.Triangles[coarse.Id()] = 900;
	CHECK(LevelTriangles(authored, catalogue, BaseMesh(), 1) == 900);
	CHECK(LevelMesh(authored, BaseMesh(), 1) == coarse);

	// A decimated artifact is read the same way.
	const Name decimated("lod_test.StatueDecimated");
	catalogue.Triangles[decimated.Id()] = 1400;
	LevelOfDetail ladder = DecimatedLadder();
	ladder.Meshes[0] = decimated;
	ladder.Ratios[0] = 0.5f;
	CHECK(LevelMesh(ladder, BaseMesh(), 1) == decimated);
	CHECK(LevelTriangles(ladder, catalogue, BaseMesh(), 1) == 1400);
}

TEST_CASE("an impostor takes over where the coarsest mesh's triangles are too small to see", "[scene][lod]") {
	// Four pixels a triangle: a mesh of a hundred is twenty pixels across there.
	CHECK(ImpostorPixels(100, 4.0f) == Catch::Approx(20.0f));
	// Never wider than a picture looks right at, and never nothing.
	CHECK(IMPOSTOR_PIXELS == 48.0f);
	CHECK(ImpostorPixels(1'000'000, 4.0f) == IMPOSTOR_PIXELS);
	CHECK(ImpostorPixels(0, 4.0f) == 1.0f);

	const float gone = ImpostorDistance(3.0f, 20.0f, 1000.0f);
	// Where the two begin to mix the mesh is as wide as was asked.
	const float begins = gone * (1.0f - IMPOSTOR_FADE);
	CHECK(2.0f * 3.0f * 1000.0f / begins == Catch::Approx(20.0f));
	CHECK(ImpostorShare(begins, gone) == Catch::Approx(0.0f).margin(1e-4));
	CHECK(ImpostorShare((begins + gone) * 0.5f, gone) == Catch::Approx(0.5f).margin(1e-3));
	CHECK(ImpostorShare(gone, gone) == 1.0f);
	CHECK(ImpostorShare(gone * 0.5f, gone) == 0.0f);
	// Twice the size is twice as far.
	CHECK(ImpostorDistance(6.0f, 20.0f, 1000.0f) == Catch::Approx(2.0f * gone));
}
