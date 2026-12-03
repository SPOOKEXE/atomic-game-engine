#pragma once

// Where a surface camera stands, worked out from the face it is parented to.
//
// **The reflection used to be the script's arithmetic and is now the engine's,
// and that is the whole point of this file.** `Mirrors-1-world.luau` computed
// its own reflected position - mirror the eye through the plane, look back at
// the pane, push the near plane out to the glass - which is correct and is also
// thirty lines of vector maths every author would have to get right again. Worse,
// it has to be recomputed whenever *either* the eye or the pane moves, so a
// mirror authored that way is only correct for the frame it was written for: the
// example pinned its viewer in place precisely because a moving eye made the
// reflection wrong, and that limitation was mistaken for a broken mirror more
// than once.
//
// A `SurfaceCamera` parented to a `BasePart` with a `Face` is placed here
// instead, every frame, from wherever the viewer actually is.
//
// ## What planar reflection is, in four steps
//
// The face gives a plane: its outward normal rotated into the world, and a point
// on it at the part's half-extent along that axis. Then
//
//   1. the eye is mirrored through the plane - same distance behind, opposite
//      side;
//   2. the camera looks back along the face normal, square on to the pane rather
//      than at its centre - see below, because the difference is not decorative;
//   3. the near plane is skewed onto the pane's own plane - a real oblique
//      clip, so everything between the reflected camera and the pane (the
//      frame, the back of the pane, whatever the viewer stands behind) is
//      dropped at any angle rather than approximately;
//   4. an off-axis frustum is fitted to the pane's four corners, because no
//      constant one covers it - the camera stands as far behind the glass as
//      the viewer stands in front, so the pane subtends the same angle from the
//      camera as from the viewer, and that grows without bound as somebody
//      walks up to a mirror;
//   5. the part is told which surface it shows, so a mirror is a camera parented
//      to a part and nothing else.
//
// **Steps 2 and 4 are one bug, and it is worth naming because a still frame does
// not show it.** The reflection is projected back onto the pane per fragment and
// `opaque.frag` tests the projected coordinate against the texture's 0..1
// rectangle, falling through to the plain lit pane outside it. So a frustum that
// does not cover the pane does not produce a smaller or a softer image - it
// produces a hard-edged rectangle of reflection floating on a grey wall, which
// moves and resizes as the viewer walks. That reads as a mirror aimed at the
// wrong thing, and it is what a fixed 70 degree field of view did from anywhere
// closer than a few pane-widths.
//
// Aiming along the normal is what makes the fit possible at all. An aim at the
// pane's centre tilts the view axis by however far the viewer stands to one
// side, and once the viewer is close *and* off-centre the nearest corner of the
// pane falls behind the camera - which no frustum covers. Looking along the
// normal puts every point of the pane at one depth, so the corners are always in
// front and the fit is always finite. **Leaning is the frustum's job**, which is
// exactly what an off-axis one is for: the four edges move independently, so a
// viewer off to one side gets the pane and not twice its width. It costs nothing
// in correctness - the image is read back through this camera's own matrix, so
// its orientation decides which texels the pane lands on and never which part of
// the world it shows. The position is what makes it a reflection.
//
// **Step 5 is what makes this an instance rather than a configuration.** Setting
// `Visual::Surface` by hand as well as parenting the camera is one fact recorded
// twice, and the failure mode is a mirror that renders perfectly into a texture
// nothing samples - which looks exactly like a mirror that does not work.
//
// ## What it is not
//
// The projection is **planar**: right for a flat face, wrong for anything
// curved. A general reflection needs a cube map or a screen-space trace and
// neither belongs in a pipeline this size.
//
// **Two approximations that used to be here are gone, and what replaced them is
// worth naming because the old text described them as permanent.** The clip was
// a near plane pushed out *parallel* to the face, which over-clipped at a
// grazing angle; it is a real skew onto the plane now. And the fit was **symmetric about the face normal**,
// so a viewer off to one side paid for the far edge of the pane on both sides and the mirror was drawn at
// half the resolution it could be; it is off-axis now. Correctness was never what the second one traded - the
// coverage was exact either way - only texels.
//
// **What no frustum escapes** is the geometry rather than the parameterisation.
// A pane subtends half a turn from a point on its own surface, so walking into
// the glass asks for something no projection covers. For a mirror
// `EDGE_ON_MARGIN` is what turns that into a surface that stops drawing rather
// than a matrix full of infinities. An off-axis frustum has exactly the same
// limit; it simply no longer has to clamp on the way there, which is what used
// to make the fit a step function and read as the mirror flashing.
//
// **A camera with no `BasePart` parent is left exactly where it was put.** That
// is the script-authored arrangement `Mirrors-1-world.luau` used and it still
// works - this adds a way to place a surface camera, it does not take one away.
//
// @tier L7 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// Places every surface camera that is parented to a part, and points its
	// part at it.
	//
	// Runs in `PreRender`, beside `SyncRendered`, and for the same reason: it is
	// presentation state derived from the tree, and a world can present without
	// ticking - the studio suspends a world and edits it, so a mirror maintained
	// by the simulation would stop tracking the moment somebody pressed Stop.
	//
	// **Reads the live camera and writes the surface one**, so the order within
	// the phase does not matter: the viewer is never a surface camera, because a
	// surface camera renders into a texture and `ActiveCamera` is what the screen
	// is drawn from. A world that named a surface camera as its active one would
	// be drawing the screen from inside the mirror, which is a scene mistake
	// rather than something to guard here.
	//
	// **One aim per world, so a host showing one world from several places has
	// to aim between the draws**, and it has to keep the textures apart as well.
	// The aim is world state and is only correct for the eye `ActiveCamera` named
	// when this ran; the *texture* that eye produced outlives the frame, so a
	// caller drawing the world twice out of one set of surface textures gets the
	// last panel's reflection in every panel. `render::Renderer::Render` takes a
	// viewport slot and keeps a surface set per slot for exactly that reason -
	// see its `targetSlot` - and `mono.studio` draws one panel per frame, aiming
	// immediately before each. Nothing here can enforce that: this pass has no
	// idea how many places its answer is about to be drawn from.
	//
	// **A *mirror* the viewer is level with draws nothing at all**, which is a
	// statement about what a surface view means rather than about arithmetic.
	// Which way along its normal a reflected camera looks depends on which side
	// of the plane the viewer is, both answers are right, and no continuous path
	// joins them - so crossing the plane turned the camera 180 degrees between
	// two frames, once per orbit, which is what a mirror flashing is. A pane seen
	// edge-on covers no pixels, so the honest answer is that there is nothing to
	// show; its camera is left where it was and its pane is taken off its slot.
	// `EDGE_ON_MARGIN` in the source carries the width and its limits.
	//
	// @param store The world.
	// @return How many surface cameras produced a reflection. Zero is the
	//         ordinary case in a scene with no mirror in it, and is not a
	//         failure. A pane that was visited and blanked for being edge-on is
	//         not counted, because the caller is asking whether there is a
	//         reflection rather than whether there is a mirror.
	size_t AimSurfaceCameras(ecs::Store &store);

	// One mirror pane, as a rectangle in the world.
	//
	// **Gathered rather than read off a component**: a pane is a `SurfaceCamera`, plus the part it is
	// parented to, plus the face named on it - so a pass that wanted one would otherwise walk the tree and
	// re-derive `ReachOf` and the face's two axes for itself. This file already
	// paid for that mistake one level down, where a marker drawn on a face the
	// camera was not projecting off is a debugging aid that lies.
	//
	// @since v0.15
	struct SurfacePane {
		// The pane's plane: the middle of the face, and the face's own unit
		// normal.
		//
		// **The face's normal, not "the one pointing at the viewer".** Which
		// side is outward is a question about the viewer - a pane can be looked
		// at from either side and both answers are right. `ReflectCamera` takes the side from the
		// viewer it is handed, which is what lets one pane answer differently at
		// two levels of a recursion.
		//@{
		core::Vector3 Centre;
		core::Vector3 Normal;
		//@}

		// The pane's half-axes in the world, so `Centre ± First ± Second` is the
		// rectangle. Vectors rather than extents, because that is the form the
		// fit and the clip both want.
		//@{
		core::Vector3 First;
		core::Vector3 Second;
		//@}

		// The part the face is on, and the surface camera that projects off it.
		//
		// **Both ends, because the pairing is written from one number.** The
		// camera carries the slot it renders into and the part carries the slot
		// it samples; a pass holding one of them could set only half of that,
		// and half of it is a camera rendering perfectly into a texture nothing
		// samples.
		//@{
		ecs::Entity Part = ecs::NULL_ENTITY;
		ecs::Entity Camera = ecs::NULL_ENTITY;
		//@}

		// Which surface slot the pane samples, from `SurfaceCamera::Surface`.
		// What lets a caller name one mirror out of several.
		int16_t Surface = 0;

		// Which tags an instance must carry to appear in this pane, or zero for
		// all of them, from `SurfaceCamera::TagFilter`.
		//
		// **Carried on the pane** because a recursive pass has
		// no surface camera in its hand at the levels below the first - it has
		// the pane it is descending into - so a filter authored on the camera
		// would be silently dropped for exactly the mirrors the recursion is
		// there to draw.
		uint32_t TagFilter = 0;

		// The lens the author gave the camera. `ReflectCamera` measures its
		// extents at `NearPlane` and hands both back untouched.
		//
		// **The author's and not the engine's, which is a v0.14 change this must
		// not quietly undo.** The near plane used to be shoved out to the glass
		// as a poor man's oblique clip, so a script that set it had it taken back
		// on the next frame; there is a real clip now and these are read rather
		// than written.
		//@{
		float NearPlane = 0.1f;
		float FarPlane = 500.0f;
		//@}

		// `SurfaceCamera::DoubleSided`: false makes `ReflectCamera` refuse a
		// viewer behind the face.
		bool DoubleSided = true;
	};

	// The camera one mirror pane must be rendered from, for one viewer.
	//
	// @since v0.15
	struct MirrorEye {
		// Where it stands and which way it looks, ready for a `Transform`.
		core::CFrame Frame;

		// The frustum fitted to the pane, the oblique clip on the pane's own
		// plane, and the identity map a mirror samples through - ready for a
		// `SurfaceLens`.
		SurfaceLens Lens;

		// Whether there is a reflection to draw at all.
		//
		// **False when the viewer is inside the edge-on band**, where there is
		// no continuous orientation to aim for: which way along the normal a
		// reflected camera looks depends on which side of the plane the viewer
		// is, both answers are right, and no path joins them - so a viewer
		// crossing turns the camera half a turn between two frames, which is
		// what a mirror flashing is. A pane seen edge-on covers no pixels, so
		// the honest answer is that there is nothing to show.
		//
		// Carries the same meaning `AimSurfaceCameras`' own aim does: the frame
		// and the lens are left at their defaults and a caller that renders
		// anyway is drawing from a camera nothing placed.
		bool Renders = false;
	};

	// The four corner directions of an ordinary perspective camera's frustum, in
	// world space.
	//
	// **What the fit is intersected with, and the whole of a close pane's
	// sharpness.** A surface has to cover the part of its pane *the viewer can
	// see*, and up against the glass those are wildly different things: a pane
	// subtends nearly half a turn from a point on its own surface and a screen
	// subtends seventy degrees, so fitting the whole pane there spends almost
	// every texel outside the frame and the image goes blocky exactly when it is
	// largest.
	//
	// **One unit deep, which is a convention the two overloads share and must.**
	// The fit divides each direction by its own depth along the view axis, so a
	// corner's length cancels everywhere except against the floor that keeps a
	// corner swinging past the camera's plane finite - and two overloads
	// disagreeing about scale would disagree only there, which is the one place
	// nobody would look.
	//
	// **A little wider than the screen exactly needs**, for the same reason the
	// fit itself is: the edge of a frustum is not a safe place to sample, and a
	// clamp landing exactly on the screen edge puts the pane's visible boundary
	// on the texture's boundary.
	//
	// @param frame               The viewer's placement.
	// @param fieldOfViewRadians  Its vertical field of view.
	// @param aspect              Width over height of what it draws into. Zero
	//                            or less is taken as square, which is what a
	//                            minimised window reports.
	// @param out                 The four directions.
	// @return How many were written, which is four. A count so a caller can hand
	//         it straight to `ReflectCamera` as a span, and so a viewer with no
	//         frustum to speak of is expressible as zero.
	// @since v0.15
	size_t FrustumCorners(
		const core::CFrame &frame, float fieldOfViewRadians, float aspect, core::Vector3 (&out)[4]
	);

	// The same, for a camera whose frustum is an already-fitted off-axis lens.
	//
	// **Which is what every level of a mirror recursion past the first has.** A
	// reflected camera has no field of view - its extents were fitted to a pane
	// and possibly skewed - so the perspective overload has nothing to be handed,
	// and a recursion that fell back to "no corners" would drop the clamp at
	// precisely the levels where the pane is nearest and the texels scarcest.
	//
	// **The lens' own margin is not applied again.** These extents already
	// carry the widening the fit put on them, and widening a widened frustum
	// compounds once per level of the recursion.
	//
	// @param frame The camera's placement.
	// @param lens  Its fitted extents, measured at `SurfaceLens::NearPlane`.
	// @param out   The four directions, one unit deep as above.
	// @return Four.
	// @since v0.15
	size_t FrustumCorners(const core::CFrame &frame, const SurfaceLens &lens, core::Vector3 (&out)[4]);

	// Where a mirror pane's camera stands when the pane is looked at from
	// `viewer`, and what it sees through.
	//
	// **A function of the pane and the viewer and nothing else, which is the
	// whole point.** A mirror seen *inside* another mirror is looked at from
	// that mirror's camera rather than from the eye, so the rule has to compose
	// - and it can only compose if it is a function, rather than a walk over the
	// world's one active camera. While it was the latter, a pane appearing in
	// another pane's picture was placed and sampled from the eye at every depth,
	// which is `ROADMAP.md` v0.15's "mirror-in-mirror-in-mirror draws the inner
	// panes as flat tint": the coordinate leaves 0..1 and `opaque.frag` falls
	// back to the plain lit pane.
	//
	// **One statement of what a mirror does to a camera.** `AimSurfaceCameras` calls this for its own
	// mirrors, so a second derivation cannot drift from it by a sign.
	//
	// The four steps are the ones this file's header describes: the viewer is
	// mirrored through the pane's plane, the camera looks back along the face
	// normal rather than at the pane's centre, an off-axis frustum is fitted to
	// the pane's four corners, and the near plane is skewed onto the pane's own
	// plane.
	//
	// @param pane          The rectangle and the lens to fit.
	// @param viewer        Where the pane is being looked at from. Only its
	//                      position decides the reflection - a mirror does not
	//                      care which way the viewer faces - but the whole frame
	//                      is taken because `viewerCorners` is measured in it
	//                      and a caller holding one holds the other.
	// @param viewerCorners The viewer's own frustum, as four world-space
	//                      directions from `FrustumCorners`. Empty leaves the
	//                      fit unclamped, which is the right answer for a viewer
	//                      that has no frustum and the wrong one for a viewer
	//                      that has one and did not pass it - the image is
	//                      correct either way and a close pane is drawn at a
	//                      fraction of the resolution it could be. Anything
	//                      other than four is treated as none, because a partial
	//                      frustum is not a frustum.
	// @return Where to put the camera and what to render it with, or an answer
	//         with `Renders` false in the edge-on band.
	// @since v0.15
	MirrorEye ReflectCamera(
		const SurfacePane &pane, const core::CFrame &viewer, std::span<const core::Vector3> viewerCorners
	);

	// How far beyond a mirror's plane its capture clips, in studs. Geometry
	// lying on the plane itself, such as a coplanar mirror cell beside this one,
	// would otherwise rasterise or not by rounding and draw slivers along the
	// shared edges of the picture.
	inline constexpr float MIRROR_CLIP_BIAS = 0.002f;

	// Every mirror pane in the world: a `SurfaceCamera` parented to a `BasePart`.
	//
	// **Walk order, which is archetype order, and deliberately not sorted.**
	// `SurfacePane::Surface` is what names a pane, and it is stable across a
	// frame where the position in this list is not. Sorting here would be a
	// second ordering to keep in step with the one `AimSurfaceCameras` hands the
	// slots out in.
	//
	// @param store The world.
	// @param panes Cleared, then filled.
	// @return How many there are. Zero in every scene with no mirror in it.
	// @since v0.15
	size_t GatherSurfacePanes(ecs::Store &store, std::vector<SurfacePane> &panes);

	// Local presentation indices, independent of the active camera. Disabled
	// and edge-on cameras retain their position; overflow receives -1.
	struct SurfaceSlot {
		// Surface camera entity assigned this presentation slot.
		ecs::Entity Camera{};
		// Part that owns the surface camera.
		ecs::Entity Part{};
		// Stable local slot index, or -1 when the slot overflowed.
		int16_t Index = -1;
		// Explicit storage padding omitted from serialized presentation data.
		std::array<std::byte, 6> Padding{};
	};

	// Enumerates valid part-parented cameras in entity order without ECS writes.
	size_t GatherSurfaceSlots(ecs::Store &store, std::vector<SurfaceSlot> &slots);

	// What a world says when it would rather the frame worked the depth out
	// for itself.
	//
	// **The ordinary answer, and it is not two.** Every scene in the engine
	// resolved exactly two levels from v0.15 until this, whatever it was built
	// from: a room with one mirror in it paid for a level that could never show
	// anything, and the corridor of facing panes mirrors exist for was cut off
	// one level into the effect. No constant is right for both, and picking one
	// is not a thing most authors should have to think about - so nobody picks
	// and the frame measures. `NextSurfaceBounces` is the rule.
	//
	// @since v0.15
	inline constexpr int32_t AUTOMATIC_SURFACE_BOUNCES = 0;

	// How many levels a chain with no pane rectangle iterates instead.
	//
	// **What the automatic rule falls back to, because that path has nothing to
	// measure.** A surface camera parented to the world and a cross-world pane
	// both resolve their chain by running the whole pass again rather than by
	// descending - nothing can reflect a camera through a pane it was never told
	// about - so how deep the chain goes is not a function of anything the frame
	// can see. Two is what that path has always iterated, kept rather than
	// re-derived from a measurement that does not exist for it.
	//
	// @since v0.15
	inline constexpr uint32_t DEFAULT_SURFACE_BOUNCES = 2;

	// How deep a chain of mirrors this world resolves.
	//
	// **A resource, because the cost is a fact about the scene and not about the
	// process.** `Renderer::SetSurfaceBounces` and `--surface-bounces` are one
	// number for every world a session opens, which is the wrong grain for a
	// decision whose whole content is what the world was built out of: a level
	// descends into every *other* pane it can see, so the passes go as
	// `panes × (panes - 1) ^ (levels - 1)` where the old iteration went as
	// `panes × levels`. That is a cost a scene author is in a position to judge
	// and a session is not.
	//
	// `scene::Gravity` and `Sun` are the same shape and carry the rest of the
	// argument: authored, one per world, and absent in a world that never had an
	// opinion.
	//
	// **A script reaches it as `workspace.SurfaceBounces`**, which is
	// `workspace.CurrentCamera`'s arrangement - the resource is the storage and
	// the property is the only way in, so there is no second place the number
	// lives.
	//
	// @since v0.15
	struct SurfaceBounces {
		// Levels of mirror-in-mirror to resolve, or `AUTOMATIC_SURFACE_BOUNCES`.
		//
		// **Clamped by whoever draws rather than here**, because the ceiling is
		// `render::MAX_SURFACE_DEPTH` and this module sits five tiers below the
		// renderer. A world may state a number the device will not give it, and
		// the frame is drawn at what it can rather than refused.
		int32_t Levels = AUTOMATIC_SURFACE_BOUNCES;
	};

	// How many surface panes a world draws at once when it says nothing.
	//
	// **Thirty-two, and it is a budget rather than a ceiling.** A hall of mirrors is
	// the scene this number exists for and it does not have a natural size; what
	// it has is a frame time, and a pane costs a whole render of the world into
	// a texture. Thirty-two bounds the close-up case where retained panes grow
	// toward the viewport size while still covering the visible face of the
	// stress mirror ball.
	//
	// **It was sixteen and it was not a setting**, which is the thing that
	// changed at v0.17: `MAX_SURFACES` was a compile-time constant and a world
	// with seventeen mirrors in it simply lost one, with a line in a log nobody
	// reads. The count is authored now and the constant is a bound on an
	// allocation.
	//
	// @since v0.17
	inline constexpr int32_t DEFAULT_SURFACE_LIMIT = 32;

	// How many surface panes this world draws at once.
	//
	// **A resource, for `SurfaceBounces`' reason exactly**: the number is a fact
	// about what the scene is made of rather than about the process drawing it.
	// A corridor of facing panes and a room with one mirror in it want different
	// answers, and which of those a world *is* is not something a session picks.
	//
	// **It is a budget and the frame keeps the best of them.** When more panes
	// are visible than the limit allows, the ones kept are the ones covering the
	// most of the screen - see `client::CollectSurfaceViews`. That is a
	// deliberate choice of failure: a mirror across the room going flat is a
	// thing a player does not look at, and refusing to draw the seventeenth pane
	// in scene order is a mirror that works or not depending on what order the
	// level was built in.
	//
	// **Zero means no surfaces at all**, which is a legitimate thing to ask for
	// - a low-detail mode, or a headless host that renders nothing - and is not
	// the same as the automatic that `SurfaceBounces` has. There is nothing to
	// measure here: the count is what the scene has, not what the frame found.
	//
	// **A script reaches it as `workspace.MaxSurfaces`**, which is
	// `workspace.SurfaceBounces`' arrangement: the resource is the storage and
	// the property is the only way in, so there is no second place the number
	// lives.
	//
	// @since v0.17
	struct SurfaceLimit {
		// Panes drawn at once, from zero upward.
		//
		// **Clamped by whoever draws rather than here**, matching
		// `SurfaceBounces::Levels`: the ceiling is how many slots the renderer
		// has storage for, and this module sits five tiers below it. A world may
		// state a number the device will not give it, and the frame is drawn at
		// what it can rather than refused.
		int32_t Panes = DEFAULT_SURFACE_LIMIT;
	};

	// The world's authored pane budget, or `DEFAULT_SURFACE_LIMIT`.
	//
	// **A free function rather than the resource at each call site**, for
	// `SurfaceBouncesOf`'s reason: "no resource" and "the default" have to be
	// one answer, and a caller that forgot the null check would draw no mirrors
	// at all in every world that never set it.
	//
	// @param store The world.
	// @return What it asked for, never below zero.
	// @since v0.17
	int32_t SurfaceLimitOf(const ecs::Store &store);

	// The world's authored depth, or `AUTOMATIC_SURFACE_BOUNCES`.
	//
	// **A free function rather than the resource at each call site**, for
	// `SunOf`'s reason: "no resource" and "the automatic default" have to be one
	// answer, and a caller that forgot the null check would resolve nothing.
	//
	// @param store The world.
	// @return What it asked for, which is zero unless something set it.
	// @since v0.15
	int32_t SurfaceBouncesOf(const ecs::Store &store);

	// What one frame's mirror recursion measured about its own depth.
	//
	// **A render measurement and never simulation state**, which is the whole of
	// why it is a plain struct a caller keeps rather than a resource on the
	// world. Next frame's depth is derived from last frame's, and a fact that
	// crosses a tick boundary inside the world would be `AGENTS.md` rule 5 with
	// a picture attached - a recorded run replaying on a machine that culled one
	// pane differently would diverge. Nothing here reaches an `ecs::Store`.
	//
	// @since v0.15
	struct SurfaceBounceProbe {
		// The deepest level that actually drew a pane, counting the surface pass
		// itself as one. Zero for a frame that drew no surface at all.
		uint32_t Resolved = 0;

		// Whether one more level would have drawn something.
		//
		// **Exactly that, and not "a pane was visible at the bottom".** The two
		// differ for a pane seen edge-on, which is visible and renders nothing -
		// and reporting it would ask for a level that comes back empty, which
		// measures as one shallower next frame and one deeper the frame after.
		// The rule is only free of oscillation because this answers the same
		// question the next frame's descent will.
		bool Deeper = false;
	};

	// How many levels to resolve next frame, given what this one measured.
	//
	// **Grows by one and stops, which is what keeps a multiplying cost from
	// running away.** Adding a level multiplies the passes rather than adding
	// one, so the automatic depth never asks for a level it has not just watched
	// something ask for: a frame that resolved `n` and still had somewhere to go
	// draws `n + 1`, a frame that resolved `n` and had nowhere left draws `n`,
	// and a frame that reached only `k` of the `n` it was given comes back to
	// `k`. A corridor of facing panes therefore deepens itself one level a frame
	// until the ceiling, and a room with one mirror in it settles at one and
	// stays there.
	//
	// **The ceiling is the caller's**, because it is `render::MAX_SURFACE_DEPTH`
	// and this module may not name it.
	//
	// @param measured What the frame just drawn reported.
	// @param ceiling  The most the renderer will allocate for. Clamped up to one,
	//                 because zero levels is no surface pass at all and has a
	//                 clearer spelling.
	// @return The depth to draw next frame, between one and `ceiling`.
	// @since v0.15
	uint32_t NextSurfaceBounces(const SurfaceBounceProbe &measured, uint32_t ceiling);

	// How far a point is from a rectangle `centre ± first ± second`, as a solid
	// rather than as a plane: the closest point is found by clamping the
	// projection onto each half-axis into `-1..1`.
	//
	// @return The distance, never negative.
	float RectangleDistance(
		const core::Vector3 &centre,
		const core::Vector3 &first,
		const core::Vector3 &second,
		const core::Vector3 &at
	);

	// Nominal near plane for a coplanar-eye fallback.
	constexpr float PORTAL_NEAR_MIN = 0.003f;

	// The near plane to draw with when a pane the renderer recurses through is
	// `nearestPane` away: half that distance, never more than `authored`.
	// Infinity, or a non-positive `authored`, returns `authored` unchanged.
	float PortalNearPlane(float authored, float nearestPane);

	// How far a pane's oblique clip plane is moved back towards its camera, so
	// geometry meeting the pane is not lost to rounding. Half the distance,
	// capped by the edge-on margin; zero at infinity.
	float PortalClipBias(float nearestPane);

	// Appends a thin translucent bar lying on each face a surface camera
	// projects off.
	//
	// **Because "which face" is the one thing about a mirror you cannot see.**
	// Everything else this file computes shows up in the image: a camera aimed
	// wrongly reflects the wrong thing, a near plane set wrongly clips. `Face`
	// is different - the wrong one gives a pane that reflects what is *behind*
	// it, which looks exactly like a pane that reflects nothing, and the only
	// way to tell those apart was to read the script. The bar marks the side the
	// projection comes off, so the answer is in the frame.
	//
	// **A draw instance rather than an entity**, and that is what keeps it a
	// marker instead of content. Nothing is added to the world: it does not
	// serialise, it cannot be selected in an explorer, a script cannot find it,
	// and it disappears the moment the caller stops asking. An entity per mirror
	// would be a part every author has to know to ignore, and one somebody would
	// eventually save into a game file.
	//
	// Translucent and un-shadowed for the same reason: it must not change what
	// it is there to show you. **The translucency also keeps it out of the
	// mirrors**, which is load-bearing rather than incidental: the surface pass
	// draws `ScenePlan::Reflected` - the opaque head - so a blended instance
	// never reaches a surface texture, and a bar drawn opaque would appear
	// across the glass in the reflection of every other mirror in the scene.
	//
	// @param store The world.
	// @param out   The draw list to append to. Nothing already in it is touched.
	// @return How many markers were appended, which is one per surface camera
	//         that is parented to a part.
	size_t AppendSurfaceFaceMarkers(ecs::Store &store, std::vector<DrawInstance> &out);
}
