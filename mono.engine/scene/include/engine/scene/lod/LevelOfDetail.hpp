#pragma once

// Which version of a mesh a frame should draw, and what decides.
//
// **Decision 19 is the whole design, not an influence on it.** "LOD selection
// targets quad utilization. No virtualized geometry" - so the number a level is
// chosen against is *pixels of projected area per triangle*, and never a
// distance. That matters because the two disagree exactly where it costs: a
// hundred-metre tower and a coffee cup at the same distance cover wildly
// different areas of the screen, and a distance ladder either over-tessellates
// the cup or under-tessellates the tower, per camera, per field of view, per
// resolution. Area per triangle is the same number on a phone and on a
// workstation.
//
// A quad is the 2x2 pixel block a rasteriser shades as a unit, so a triangle
// smaller than one still costs four shaded samples. `DEFAULT_TARGET_QUAD_AREA`
// is that threshold expressed in pixels, and it is what the component stores.
//
// **How the levels came to exist is a separate question from which one to
// draw**, and `LODAuto` plus `LODCustom` describe the first while
// `SelectLevel` describes the second.
// `ROADMAP.md`'s bullet names three ways to produce them - four authored meshes,
// auto-decimation, and triangle reduction driven by surface area - and a
// component has to be able to say "none of the above", which is what every part
// in every scene today is.
//
// **Nothing here stores which level was chosen.** That is derived, it changes
// per view, and a mirror looks at the same part from somewhere else in the same
// frame. `KeepLoaded` is the precedent: a rule deciding what reaches a draw call
// lives here as a function so that a test can exercise it, and the renderer
// calls it rather than reimplementing it.
//
// arch-waiver public-header: forward API. `SelectLevel` is decision 19 stated once
// and the draw-list build is what will call it; `docs/FUTURE_COMPONENTS.md`
// says why that pass is not `engine::render::CollectInstances`. Decision 16.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::scene {

	struct MeshCatalogue;

	// How many levels a part may have, counting the one on `Visual::Mesh`.
	//
	// `ROADMAP.md`'s "4 different meshes version". Four is a ceiling rather than
	// a target: a part with two levels leaves the rest empty.
	inline constexpr size_t LOD_LEVELS = 4;

	// Pixels of projected area a triangle should cover before the next level is
	// taken.
	//
	// **Four, because a quad is 2x2.** A triangle covering less than one quad is
	// shading four samples for less than one pixel of result, which is the
	// utilisation decision 19 names. It is the default rather than the rule: a
	// game trading sharpness for frame time raises it, and one that cannot
	// tolerate popping lowers it.
	inline constexpr float DEFAULT_TARGET_QUAD_AREA = 4.0f;

	// Where a part's coarser levels come from.
	//
	// The numbers are the format: `LevelOfDetail` reaches a save file, so
	// reordering this is a format change. `NormalId` records the same decision.
	//
	// @since v0.19
	enum class LodStrategy : uint8_t {
		// The part is always drawn at `Visual::Mesh`. What every part in every
		// scene is today, and what a part with geometry too simple to reduce
		// should stay.
		None = 0,

		// An author supplied a mesh per level. `LevelOfDetail::Meshes` names
		// them, and level zero is `Visual::Mesh` itself.
		Authored = 1,

		// The bake step produced each level by decimating the one above it to
		// `LevelOfDetail::Ratios`. `LODAuto::Meshes` records the published
		// artifact names, so selection can use their real triangle counts.
		Decimated = 2,

		// The bake step produced each level by collapsing edges in order of how
		// little surface area they carry, which is the roadmap's "smart triangle
		// reduction". Uses the same ratios and differs in what it removes: a
		// silhouette edge survives a reduction and does not survive a
		// decimation.
		Reduced = 3,
	};

	// Automatically produced coarse mesh artifacts and the options that produced them.
	//
	// The bake path owns `Meshes`. Keeping the published names beside its inputs makes
	// a save self-contained and lets a renderer use the artifacts without recreating
	// geometry during a frame. A missing artifact ends the mesh ladder unless a
	// custom component supplies that level or a final billboard is authored.
	//
	// @since v0.25
	struct LODAuto {
		// Published coarse artifacts for levels one through three.
		core::Name Meshes[LOD_LEVELS - 1];
		// Retained triangle fractions used to generate each coarse artifact.
		float Ratios[LOD_LEVELS - 1] = {0.5f, 0.25f, 0.125f};
		// Per-level projected-pixels-per-triangle target; zero uses the default.
		float TargetQuadArea = 0.0f;
		// Texture drawn on a camera-facing quad at the last resolved LOD level.
		core::Name Billboard;
		// Bake algorithm that produced the coarse artifacts.
		LodStrategy Strategy = LodStrategy::Decimated;
		// Number of valid levels including the base Visual mesh.
		uint8_t Levels = LOD_LEVELS;
		// Explicit padding retained for the serialized component layout.
		uint8_t Reserved[2] = {};
	};

	// Per-level authored overrides for an automatic mesh ladder.
	//
	// Each valid mesh replaces the automatic artifact at the same level. An
	// invalid name is an intentional nil and falls back to `LODAuto` for that
	// level. Zero ratios and target area inherit the automatic option, or the
	// engine default when no automatic component exists.
	//
	// @since v0.25
	struct LODCustom {
		// Authored artifact overrides for levels one through three.
		core::Name Meshes[LOD_LEVELS - 1];
		// Per-level retained triangle fractions; zero inherits automatic settings.
		float Ratios[LOD_LEVELS - 1] = {};
		// Projected-pixels-per-triangle target; zero inherits automatic settings.
		float TargetQuadArea = 0.0f;
		// Authored billboard override. An invalid name inherits `LODAuto::Billboard`.
		core::Name Billboard;
		// Number of valid levels including the base Visual mesh.
		uint8_t Levels = LOD_LEVELS;
		// Explicit padding retained for the serialized component layout.
		uint8_t Reserved[3] = {};
	};

	// Per-item distance floors for the LOD selector.
	//
	// A zero in every slot inherits the renderer's default mesh LOD distances.
	// Partial overrides are refused at resolution time, so a malformed saved row
	// cannot make one threshold apply with the other two guessed.
	//
	// @since v0.25
	struct LODSettings {
		// Distances that force levels one, two, and three, in world units.
		float MinimumDistances[LOD_LEVELS - 1] = {};
	};

	// A distance past which an item is not drawn at all, instead of coarsened.
	//
	// Measured from each view's eye to the item's centre, the same distance the
	// LOD floors in `LODSettings` use. On a container it applies to every
	// drawable descendant unless a nearer one carries its own row;
	// `ResolveInheritedLod` is the one place that decides.
	//
	// @since v0.26
	struct LODHider {
		// World units. Zero or below never hides.
		float Distance = 0.0f;
	};

	// Where an item's coarsest mesh hands over to an impostor, a picture of it.
	//
	// Without a row the distance is worked out, for every item whose `LODAuto`
	// policy is on. On a container it applies to every drawable descendant unless
	// a nearer one carries its own row.
	//
	// @since v0.28
	struct LODImpostor {
		// Metres from the eye. Below zero keeps the mesh at any distance.
		float Distance = 0.0f;
	};

	// A resolved automatic/custom ladder copied into a draw snapshot.
	//
	// This is not registered as ECS storage. `LODAuto` and `LODCustom`
	// own authored state; `ResolveMeshLOD` produces this flat value once while a
	// draw list is built, before each camera selects a level on the GPU.
	//
	// @since v0.19
	struct LevelOfDetail {
		// The mesh for levels one, two and three.
		//
		// **Three names for four levels, because level zero is `Visual::Mesh`.**
		// Storing it here as well would be the second copy of a fact the part
		// already carries, and repointing `MeshId` would leave it behind - the
		// failure `Visual::Fitted` exists to make impossible one file along. An
		// invalid name ends the mesh ladder; an authored billboard may fill the
		// final slot without a coarse mesh.
		core::Name Meshes[LOD_LEVELS - 1];

		// What fraction of the base mesh's triangles each level keeps.
		//
		// **Read for every strategy, not only the generated ones**, because it is
		// what `SelectLevel` needs and the catalogue may not have been told about
		// a coarse mesh yet - a client selecting before its content pump has run
		// would otherwise fall back to level zero on exactly the frames that most
		// need a coarse one. An authored ladder that never records its ratios
		// still works; it simply cannot be chosen between until the meshes land.
		float Ratios[LOD_LEVELS - 1] = {0.5f, 0.25f, 0.125f};

		// Pixels of projected area a triangle should cover before the next level
		// is taken.
		//
		// Zero means `DEFAULT_TARGET_QUAD_AREA`, so a component an author never
		// touched still selects rather than never advancing past level zero.
		float TargetQuadArea = 0.0f;

		// The texture for the coarsest level. The renderer substitutes it for
		// that level's mesh when the texture is resident.
		core::Name Billboard;

		// Where the coarser levels came from.
		LodStrategy Strategy = LodStrategy::None;

		// How many levels this ladder actually has, one to `LOD_LEVELS`.
		//
		// **Stored rather than counted from the first invalid name**, because
		// generated levels may be named after baking and would otherwise be
		// mistaken for an empty ladder before their artifacts arrive.
		uint8_t Levels = 1;

		// Explicit padding, for the reason `Components.hpp` opens with. This
		// component is registered with a hand-written pair because it holds
		// names, so these bytes do not reach a file - they are here so that
		// adding a field is a decision about the layout rather than a silent
		// change to it, which is `InputState::Reserved`'s rule.
		uint8_t Reserved[2] = {};
	};

	// Resolves the two authored components into the flat ladder consumed by a
	// draw snapshot. Custom meshes win per level; nil custom entries use the
	// corresponding automatic artifact. A blank automatic name derives the
	// artifact the content intake generated for `base` and its ratio.
	//
	// @param base      The source mesh the automatic artifacts came from.
	// @param automatic Generated artifacts and generation options, or null.
	// @param custom    Authored per-level overrides, or null.
	// @return A contiguous ladder. Strategy is `None` without a coarse mesh or billboard.
	LevelOfDetail ResolveMeshLOD(const core::Name &base, const LODAuto *automatic, const LODCustom *custom);

	// Resolves explicitly named artifacts when a caller has no base mesh.
	//
	// Kept for tools and tests that operate on stored component values alone.
	LevelOfDetail ResolveMeshLOD(const LODAuto *automatic, const LODCustom *custom);

	// The deterministic name of an automatic mesh artifact.
	//
	// The ratio is part of the name because two parts may ask for different
	// ladders over the same base mesh. A published artifact is then shared by
	// every part with the same inputs.
	core::Name AutoMeshLodArtifactName(
		const core::Name &base, uint8_t level, float ratio, LodStrategy strategy = LodStrategy::Decimated
	);

	// Which level a part should be drawn at.
	//
	// **The single statement of decision 19**, and a free function for
	// `KeepLoaded`'s reason: a renderer is the one module a test cannot exercise,
	// so the rule that decides what reaches a draw call is the last place that
	// should live.
	//
	// The comparison is pixels of projected area per triangle. A level is
	// acceptable when its triangle count would still leave each triangle covering
	// at least `TargetQuadArea` pixels, and the **finest** acceptable level is
	// chosen: a coarser level always has more pixels per triangle, so asking for
	// the coarsest acceptable one would answer "the coarsest" for everything and
	// the target would do nothing. What decision 19 wants is the most detail that
	// is still worth shading. A part filling the screen therefore stays at level
	// zero, and one covering a few pixels falls to the bottom of its ladder.
	//
	// **A part too far away for any level to clear the target takes the coarsest
	// one**, which is the honest answer rather than the finest.
	//
	// **A base mesh the catalogue has never heard of selects level zero.** Zero
	// triangles is `MeshCatalogue`'s "this world has not been told", and choosing
	// a coarse level from a count of zero would drop every mesh part to its
	// lowest detail for the whole time content was arriving.
	//
	// @param lod           The ladder.
	// @param catalogue     Where triangle counts per mesh name come from.
	// @param base          `Visual::Mesh`, which is level zero.
	// @param projectedArea How many pixels of the frame the part covers.
	// @return The level index, from zero to `lod.Levels - 1`.
	uint8_t SelectLevel(
		const LevelOfDetail &lod, const MeshCatalogue &catalogue, const core::Name &base, float projectedArea
	);

	// The mesh a level names.
	//
	// Level zero is the base mesh; the rest come from `Meshes`. A generated
	// ladder names nothing above zero, so this answers the base for those and the
	// publisher's naming convention decides the rest when `bake` grows one.
	//
	// @param lod   The ladder.
	// @param base  `Visual::Mesh`.
	// @param level The level index.
	// @return The mesh to draw, or `base` when the level names none.
	core::Name LevelMesh(const LevelOfDetail &lod, const core::Name &base, uint8_t level);

	// How many triangles a level has.
	//
	// **An authored level's count comes from the catalogue and a generated one's
	// from its ratio**, which is the one place those two strategies differ to a
	// caller. Both answer zero when the base mesh is unknown, which is what makes
	// `SelectLevel` refuse to advance.
	//
	// @param lod       The ladder.
	// @param catalogue Where triangle counts per mesh name come from.
	// @param base      `Visual::Mesh`.
	// @param level     The level index.
	// @return The triangle count, or zero when it cannot be known.
	uint32_t LevelTriangles(
		const LevelOfDetail &lod, const MeshCatalogue &catalogue, const core::Name &base, uint8_t level
	);

	// Where a far mesh hands over to its impostor, a picture of it, for plants and
	// parts alike.
	//@{
	// The most pixels an impostor is shown across. It has 64 texels, but a crown
	// of leaves that wide shows that its light and dark are softer than the mesh's.
	inline constexpr float IMPOSTOR_PIXELS = 48.0f;
	// The share of the distance the two are mixed over.
	inline constexpr float IMPOSTOR_FADE = 0.12f;

	// How many pixels across a mesh is when a picture does as well: once its
	// triangles are smaller than `quadArea` pixels, and never more than
	// `IMPOSTOR_PIXELS`.
	//
	// @param triangles Of the coarsest mesh there is.
	// @param quadArea  As `LODAuto::TargetQuadArea`.
	float ImpostorPixels(uint32_t triangles, float quadArea);

	// The distance the mesh is gone at.
	//
	// @param radius Of the sphere the mesh fits in.
	// @param pixels As `ImpostorPixels` answers.
	// @param focal  Pixels one metre covers at a distance of one.
	float ImpostorDistance(float radius, float pixels, float focal);

	// How much of the impostor is shown, from nought to one where the mesh is gone.
	float ImpostorShare(float distance, float gone);
	//@}
}
