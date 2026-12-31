#pragma once

// Device-free planning for the wormhole pass: the snapshot-to-library shape
// conversion, the environment cube's face convention, the per-view capture
// budget and the per-mouth constants the lens shader reads.
//
// The cube face convention here and `CubeStripSample` in `wormhole.frag` are
// one contract; `tests/portal/WormholeLens.cpp` pins this half. Nothing here
// names a device type, so the budget is testable without a GPU.

#include "SceneDepth.hpp"

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/render/interface/FrameOverlayHook.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/wormhole/LensTable.hpp>
#include <engine/wormhole/Shape.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::render {

	// Pairs that may hold live cubes in one view. Each costs two cubes and a
	// per-pixel march over its lens, so farther pairs past this are not drawn.
	inline constexpr size_t MAX_LIVE_WORMHOLE_PAIRS = 4;
	// Face side bounds. A doorway shows its cube at one screen pixel per
	// screen-pixel angle, so a face matches the view at about twice the view's
	// pixels per radian: 770 at 540p with a 70 degree field of view. 512 is
	// the cap the cube update cost allows.
	inline constexpr uint32_t MIN_WORMHOLE_FACE = 16;
	inline constexpr uint32_t MAX_WORMHOLE_FACE = 512;
	// The largest face of a pair the eye is inside. Its cubes fill the whole view then, where a
	// palm at the end of a beach is a few texels at 512. An eye is in one pair at a time, so that
	// one is left out of WORMHOLE_PIXEL_BUDGET, and its mouths take turns to be drawn.
	inline constexpr uint32_t INSIDE_WORMHOLE_FACE = 2 * MAX_WORMHOLE_FACE;
	// Cube texels live in one view across every pair: one pair at the full
	// face, or four at half of it, 3.1 Mpx. Past it the largest faces halve,
	// farthest first, so mouths at one distance share it evenly.
	inline constexpr uint64_t WORMHOLE_PIXEL_BUDGET = 2ull * 6 * MAX_WORMHOLE_FACE * MAX_WORMHOLE_FACE;
	// Lens table resolution per axis. The library measures a 0.024 degree mean
	// exit error at 256 against the reference march (0.15 at 128).
	inline constexpr int WORMHOLE_LENS_SAMPLES = 256;

	// The six faces of a mouth's environment cube, in strip order. A cube is
	// one 2D texture six faces wide, so it renders in one pass with a viewport
	// per face and needs no cube-array support.
	enum class CubeFace : uint8_t { PositiveX, NegativeX, PositiveY, NegativeY, PositiveZ, NegativeZ };
	inline constexpr size_t CUBE_FACES = 6;

	// A face camera's axes in the mouth's local frame: it looks along Forward
	// with Right and Up spanning the face, and Right x Up = -Forward, so the
	// camera is a proper rotation and winding is unchanged.
	struct CubeFaceBasis {
		glm::vec3 Forward;
		glm::vec3 Right;
		glm::vec3 Up;
	};
	CubeFaceBasis FaceBasis(CubeFace face);

	// Where a mouth-local direction lands in a strip: the face, and its texel
	// coordinate in that face in [0, 1] with v = 0 the top row. The shader
	// computes the same thing.
	struct CubeStripCoordinate {
		CubeFace Face = CubeFace::PositiveX;
		glm::vec2 Uv{0.5f};
	};
	CubeStripCoordinate StripCoordinate(glm::vec3 direction);

	// The world view-projection of one face of a cube at `mouth`, 90 degrees
	// square, in the engine's clip convention.
	glm::mat4
	CubeFaceViewProjection(const core::CFrame &mouth, CubeFace face, float nearPlane, float farPlane);

	// The snapshot's shape in the reference library's terms, lengths floored.
	wormhole::WormholeShape LibraryShape(const scene::WormholeState &pair);
	// The authored lens radius through `wormhole::LensBound`: three bounding
	// radii when zero or non-finite, otherwise within [1.25, 64] bounding radii.
	double EffectiveLensRadius(const scene::WormholeState &pair, const wormhole::WormholeShape &shape);

	// A screen rectangle in pixels, top-left origin.
	struct PixelRect {
		int32_t X = 0;
		int32_t Y = 0;
		int32_t Width = 0;
		int32_t Height = 0;
	};

	// One mouth's sphere seen from the view.
	struct MouthFootprint {
		// The rectangle its lens sphere covers, the whole image when the eye is
		// inside it or the sphere crosses the eye plane.
		PixelRect Rect;
		// The larger side of Rect in pixels.
		uint32_t Extent = 0;
		bool Visible = false;
		bool EyeInside = false;
		// Eye to mouth centre over the lens radius.
		float Distance = 0.0f;
	};
	MouthFootprint FootprintOf(
		const core::CFrame &mouth,
		float lensRadius,
		const glm::mat4 &viewProjection,
		const core::Vector3 &eye,
		uint32_t width,
		uint32_t height
	);

	// One pair the view draws this frame.
	struct WormholePairPlan {
		// Index into the snapshot.
		size_t Pair = 0;
		// A and B, in that order.
		std::array<MouthFootprint, 2> Mouths{};
		// Face side of both cubes.
		uint32_t Face = MIN_WORMHOLE_FACE;
		// Frames between cube refreshes: 1 near, 2 at middle distance, 4 far.
		uint32_t RefreshInterval = 1;
	};

	struct WormholePlanRequest {
		std::span<const scene::WormholeState> Pairs;
		glm::mat4 ViewProjection{1.0f};
		core::Vector3 Eye;
		uint32_t Width = 0;
		uint32_t Height = 0;
		// The face each pair held last frame, by snapshot index; zero for none.
		std::span<const uint32_t> Held;
	};

	// Picks the pairs this view draws and sizes their cubes. A pair is drawn
	// when either mouth's lens is on screen; the nearest MAX_LIVE_WORMHOLE_PAIRS
	// win. A face asks for twice the view's pixels per radian (what a doorway
	// needs to look as sharp as the scene around it), at most the larger
	// mouth's screen extent, in powers of two with `MirrorCaptureExtent`'s
	// hysteresis. Then the largest faces halve, farthest pair first, until
	// the texels fit WORMHOLE_PIXEL_BUDGET; a pair at the floor is dropped. A pair
	// the eye is inside may take INSIDE_WORMHOLE_FACE, outside that budget. A
	// flat doorway (`IsFlatDoorway`) is never seen in its cubes, only lit by
	// their lowest mips, so its faces stay at the floor.
	//
	// @return How many leading entries of `out` were written, nearest first.
	size_t PlanWormholes(const WormholePlanRequest &request, std::span<WormholePairPlan> out);

	// Frames between refreshes for a pair whose nearer mouth is `distance`
	// lens radii from the eye.
	uint32_t RefreshIntervalFor(float distance);

	// The eye on the sphere lens profile, for an eye inside the flat radius.
	// The shader starts every pixel's table lookup from here instead of from
	// the flat edge.
	struct EyeOnProfile {
		bool Inside = false;
		float L = 0.0f;
		float Radius = 0.0f;
		// The radial component of the unit profile tangent at L.
		float Along = 0.0f;
	};
	EyeOnProfile EyeProfile(
		const wormhole::LensProfile &profile,
		const wormhole::WormholeShape &shape,
		wormhole::MouthSide side,
		glm::dvec3 localEye
	);

	// The fragment block `wormhole.frag` reads. std140; every member is a vec4
	// or mat4, so the C++ layout is the GLSL one.
	struct WormholeUniforms {
		PassUnclip InverseViewProjection;
		glm::vec4 Eye{0.0f};
		glm::vec4 CameraDepth{0.0f};
		// World to the drawn mouth's local frame.
		glm::mat4 WorldToMouth{1.0f};
		// x shape kind, y start side (-1 A, +1 B), z mode (0 copy, 1 table,
		// 2 march), w 1 to write the encoded exit instead of colour, 2 the
		// march step count, 3 the half-resolution exit pass.
		glm::vec4 Mode{0.0f};
		// xyz size (floored), w depth (floored).
		glm::vec4 Size{1.0f};
		// x squash, y softness, z lens radius, w feature length.
		glm::vec4 Throat{0.0f};
		// x minimum step, y maximum step, z step scale, w step cap.
		glm::vec4 Steps{0.0f};
		// x bounding radius, y flat radius, z flat length, w waist radius.
		glm::vec4 Bounds{0.0f};
		// x eye l, y eye rho, z eye along, w 1 when the eye is inside the flat radius.
		glm::vec4 EyeLens{0.0f};
		// x length samples, y angle samples; z 1 when sampler 4 holds the
		// half-resolution exits instead of the table, whose first texel is
		// then texel xy of the image's half-resolution grid.
		glm::vec4 Table{0.0f};
		// Mode 3: the eye's surface point in the pair's library coordinates.
		glm::vec4 EyeState{0.0f};
		// Mode 3: world ray direction to a surface tangent at EyeState (the
		// rider axes times the entry chart's world-to-local rotation).
		glm::mat4 RayToSurface{1.0f};
		// Up to MAX_WORMHOLE_RIDER_SPHERES riders' apparent bounding spheres
		// (xyz world centre, w radius); a scene pixel inside one is the rider
		// drawn by the main pass, so the lens leaves it in front.
		glm::vec4 Riders[8]{};
		// x how many Riders are set; y 1 when the lens draw has a doorway body
		// layer bound (sampler 8), 2 when a ball has a layer of signs there, and their depth in 9.
		glm::vec4 RiderCount{0.0f};
		// The drawn mouth's and the other mouth's cube axes to the world
		// (`CubeToWorld`): the rotation for the environment where a cube saw
		// only sky, the whole transform for a point it saw.
		glm::mat4 OwnToWorld{1.0f};
		glm::mat4 OtherToWorld{1.0f};
		// x 1 when the environment image is bound.
		glm::vec4 Sky{0.0f};
		// x, y 1 when the drawn and the other mouth's cubes have depth; z, w
		// the cube near and far planes.
		glm::vec4 Parallax{0.0f};
		// x the mouth ambient gain (0 off), y its reach in lens radii, z the
		// cube face index plus one when the ambient draw lights a cube face
		// (0 for the view, -1 for a doorway's layer), w the parallax reach in lens radii.
		glm::vec4 Ambient{0.0f};
		// xy one pixel in UV;
		// z the sign side B's chart reflection (`wormhole::ChartReflection`)
		// puts on X and Y; Z is always reflected.
		glm::vec4 Texel{0.0f};
		// Spheres (xyz world centre, w radius) around other mouths' pixels
		// this draw skips: the sphere mouths drawn after it.
		glm::vec4 Covers[MAX_LIVE_WORMHOLE_PAIRS * 2]{};
		// x how many Covers are set.
		glm::vec4 CoverCount{0.0f};
		// What a flat doorway's sampler 1 holds, in x: 0 the far world drawn at
		// this view's size, 1 a doorway picture taken through this view's eye,
		// 2 one taken through another, 3 nothing, the doorway is closed, 4 nothing
		// and samplers 3 to 6 hold what rays saw through it.
		glm::vec4 Picture{0.0f};
		// Picture 1: UV scale and offset. Picture 3: the closed door's colour. Picture 4: x scene
		// pixels a traced side, y how far behind a parallel view's middle its rays start, zw the
		// fog's range.
		glm::vec4 PictureRect{1.0f, 1.0f, 0.0f, 0.0f};
		// Picture 2: world to the picture's clip space.
		glm::mat4 PictureFromWorld{1.0f};
		// xy `LensMiddle` of the view.
		glm::vec4 Lens{0.0f};
		// Picture 4: the fog's colour.
		glm::vec4 TracedFog{0.0f};
		// xyz: where the drawn and the other mouth's cubes were seen from, in their mouths' axes
		// (`CubeStands`).
		glm::vec4 OwnStand{0.0f};
		glm::vec4 OtherStand{0.0f};
	};

	// Light the far world lets through a mouth onto nearby geometry: the gain
	// on the far cube's lowest mips, and how many lens radii it reaches.
	inline constexpr float WORMHOLE_AMBIENT_GAIN = 1.0f;
	inline constexpr float WORMHOLE_AMBIENT_REACH = 4.0f;
	// A pair with no mouth on screen keeps small cubes for its light while one
	// of its mouths is within this many of its lens radii of a drawn mouth.
	inline constexpr float WORMHOLE_LIGHT_REACH = 64.0f;
	// Parallax correction applies to what a cube saw within this many lens
	// radii (eight times as many with the eye inside the lens or a throat:
	// `PARALLAX_REACH_INSIDE` in wormhole.frag).
	inline constexpr float WORMHOLE_PARALLAX_REACH = 6.0f;

	// Rider spheres the lens pass reads (`WormholeUniforms::Riders`).
	inline constexpr size_t MAX_WORMHOLE_RIDER_SPHERES = 8;

	// Whether a draw row is part of the body of the throat rider `rider`: the
	// rider's own row, a limb whose rig root is the rider (a character's root
	// part is invisible and has no row of its own), or a limb sharing `riderRig`,
	// the rig of the rider's own row (zero when it has none).
	inline bool InRiderBody(const scene::DrawInstance &row, uint64_t rider, uint64_t riderRig) {
		if (rider == 0) return false;
		return row.Source == rider || (row.Rig != 0 && (row.Rig == rider || row.Rig == riderRig));
	}

	// Moves each throat rider's rows (and the rows of its body, a character's
	// limbs, by `InRiderBody`) to their apparent place: scaled by
	// `wormhole::ApparentScale` about the centre of the mouth on the rider's
	// side, position and half extent both. Writes each moved row's bounding
	// sphere to `spheres`, so the lens pass can leave the rider in front.
	//
	// @return How many leading entries of `spheres` were written.
	size_t PlaceWormholeRiders(
		std::span<scene::DrawInstance> instances,
		std::span<const scene::WormholeState> pairs,
		std::span<const scene::WormholeRiderState> riders,
		std::span<glm::vec4> spheres
	);

	// World to a mouth's library chart: mouth A's frame inverted, mouth B's
	// inverted and reflected by `wormhole::ChartReflection` (see
	// `scene::WormholeRider`).
	glm::mat4 WorldToChart(const core::CFrame &mouth, bool sideB, wormhole::ShapeKind kind);

	// Mouth `side`'s (0 A, 1 B) cube axes to the world. A stand-in for a
	// mouth in another world has w 0 in its last column: what its cube saw is
	// not in this world, so the lens never looks for it in the view's frame.
	glm::mat4 CubeToWorld(const scene::WormholeState &pair, size_t side);

	// Tells `eye`, which rides a throat, from the chart of the side it is on by now, if that is not the
	// one it came in by. The camera's row stands at the other mouth from the middle on and keeps the
	// rotation it came in with until it leaves. Turned by what this gives, it looks where the picture
	// does, so the scene drawn from it is the one the throat shows on that side. Every ray of the turned
	// camera starts as the same ray did before.
	//
	// @return What to turn the camera's rotation by in the world, or empty where it is right, or where
	//         the other mouth stands for one in another world.
	std::optional<glm::quat> TurnToOwnSide(const scene::WormholeState &pair, scene::WormholeEyeState &eye);

	// Who looks through a ball, for `CubeStands`.
	struct CubeStandRequest {
		const scene::WormholeState *Pair = nullptr;
		const wormhole::LensTable *Table = nullptr;
		core::CFrame Camera;
		// The tangents of half the view's angles across and up.
		glm::vec2 Half{1.0f};
		// An eye in the throat of this pair, else null.
		const scene::WormholeEyeState *Throat = nullptr;
	};

	// Where to see the cubes of mouth A and mouth B of a ball from, in the axes of each mouth: where
	// the lines come nearest to one another on which the view's rays leave there. A cube seen from
	// beside those lines has never seen what stands behind a trunk, and the lens then shows trees in
	// pieces. On the eye's own side it is the eye, and far from both mouths it is their middles.
	std::array<glm::vec3, 2> CubeStands(const CubeStandRequest &request);

	// Fills the shape and march members of `uniforms` for one mouth.
	void FillShapeUniforms(
		WormholeUniforms &uniforms, const wormhole::WormholeShape &shape, double lensRadius, bool sideB
	);

	// Where an eye looking into one mouth of a doorway pair sees what stands
	// beside the other mouth: a point beside mouth `from` (0 A, 1 B) appears at
	// `ThroughDoorway(pair, from) * point` beside its partner. A doorway carries
	// a ray straight across its opening (side B's chart reflection cancels on
	// the way through), so this is the partner's frame times `from`'s inverse.
	glm::mat4 ThroughDoorway(const scene::WormholeState &pair, size_t from);

	// Whether a pair is a doorway too thin, too short and too hard at its rims
	// to bend a ray over more than a twentieth of its opening.
	bool IsFlatOpening(const scene::WormholeState &pair);

	// A flat opening between two places of one world. It is drawn as a hole: the
	// world beyond it is drawn again from the eye (`ViewThroughDoorway`) instead
	// of read from the other mouth's cube, and nothing is marched. A pair with a
	// far world shows a `DoorwayPicture` there instead.
	bool IsFlatDoorway(const scene::WormholeState &pair);

	// A mouth as what may stand in the way of a sign: the sphere it bends light in, and for a thin
	// one which way it faces.
	struct MouthInWay {
		core::Vector3 Centre;
		core::Vector3 Axis;
		float Radius = 0.0f;
		bool Thin = false;
		// A ball, which hides all that is in its sphere.
		bool Ball = false;
		// Which mouth of which pair of the snapshot it is.
		size_t Pair = 0, Side = 0;
	};
	std::vector<MouthInWay> MouthsInWay(std::span<const scene::WormholeState> pairs);
	// Where a sign, a sphere about its middle, comes among mouths that are drawn in the order of
	// `mouths`, the farthest first. A lens is drawn over all that has no depth, so a sign that covers
	// part of a mouth for `eye` and stands before it is drawn after it, and before the next mouth that
	// it covers and is behind.
	//
	// @return The mouth it is drawn before, or how many there are for one behind none of them. None for
	//         one that stands before no mouth, which is drawn with the scene.
	std::optional<size_t> PlaceAmongMouths(
		std::span<const MouthInWay> mouths, const core::Vector3 &eye, const core::Vector3 &middle, float reach
	);
	// Whether a ball hides what is at `middle` from `eye`: it is behind where the way there enters the
	// sphere. None for a way that misses the sphere, or a mouth that is no ball.
	std::optional<bool>
	HiddenByBall(const MouthInWay &mouth, const core::Vector3 &eye, const core::Vector3 &middle);
	// How far from a part of a body the sign over it may be, in metres.
	inline constexpr float SIGN_OVER_BODY = 4.0f;
	// Whether a sign at `middle` is over a body whose parts are at `parts`.
	bool SignOver(std::span<const core::Vector3> parts, const core::Vector3 &middle);

	// Who looks into which mouth of a ball, for the signs seen in it. A cube of the other mouth cannot
	// show them: the lens moves what a cube has by its depth, and never finds a thing as small as a
	// letter that hangs in the air. So a sign is drawn whole, once, where the lens puts its middle.
	struct BallLook {
		const wormhole::LensTable *Table = nullptr;
		// The eye in the axes of the mouth's chart, those axes and the mouth's place in the world.
		glm::dvec3 Eye{0.0};
		double Away = 0.0;
		glm::dmat3 ChartToWorld{1.0};
		glm::dvec3 Centre{0.0};
		glm::dmat4 FarToChart{1.0};
		bool SideB = false;
		// Where on the ball's surface the rays start, and the widest angle at which one goes through.
		double Length = 0.0;
		double Radius = 0.0;
		double Slope = 1.0;
		bool Inside = false;
		double Widest = 0.0;
		// Pixels of the view a radian.
		double Pixels = 0.0;
	};
	BallLook LookIntoBall(
		const scene::WormholeState &pair,
		size_t mouth,
		const wormhole::LensTable &table,
		const core::Vector3 &eye,
		float pixelsPerRadian
	);
	// Where to draw a sign that stands at `sign` and reaches `reach` from there, as it is seen through
	// the ball: along the ray that comes to it, as far from the eye as the eye and it are from the two
	// mouths together. Its depth is 1 / (1 + metres from the other mouth), as wormhole.frag reads it. None
	// for one that would not be a pixel large, or that no ray comes to.
	std::optional<BillboardImage>
	SignThroughBall(const BallLook &look, const core::Vector3 &sign, float reach);

	// The view's camera carried through one mouth of a flat doorway.
	struct DoorwayView {
		// The opening's pixels in the view; empty when none of it is on screen.
		PixelRect Rect;
		// The view's own projection from the carried camera, so what it draws
		// lands on the pixel that looks at it through the opening.
		glm::mat4 ViewProjection{1.0f};
		// The same with its near plane on the partner's plane, so nothing on the
		// eye's side of the partner hides what is beyond it. Left unclipped when
		// the eye is within DOORWAY_CLIP_SEPARATION of the plane, where the
		// skewed depth would have no precision left.
		glm::mat4 Clipped{1.0f};
		// `Clipped` narrowed to Rect, to cull what the opening does not show.
		glm::mat4 Opening{1.0f};
		// The projection alone of `Clipped`, for a view of its own.
		glm::mat4 Projection{1.0f};
		// The carried camera.
		core::CFrame Camera;
		// The carried camera's place and look direction.
		glm::vec3 Eye{0.0f};
		glm::vec3 Forward{0.0f, 0.0f, -1.0f};
		// The partner's plane, its normal pointing away from the eye's side.
		glm::vec4 Plane{0.0f};
	};
	inline constexpr float DOORWAY_CLIP_SEPARATION = 0.02f;
	// Whether a mouth at `centre` can be seen by an eye carried through a doorway
	// whose far plane is `plane` (`DoorwayView::Plane`, or zero for an eye that
	// went through none). The far mouth itself, and any door beside it in one
	// wall, cannot.
	bool StandsPast(const glm::vec4 &plane, const core::Vector3 &centre);
	// `rect` of a `width` by `height` image stretched over the whole of it, to
	// put before that image's projection.
	glm::mat4 NarrowTo(const PixelRect &rect, uint32_t width, uint32_t height);
	DoorwayView ViewThroughDoorway(
		const scene::WormholeState &pair,
		size_t mouth,
		const core::CFrame &camera,
		const glm::mat4 &projection,
		uint32_t width,
		uint32_t height
	);

	// Whether a row stands in mouth `side` of a doorway pair: it pokes out of
	// both faces of the opening and its cross-section fits through, however long
	// it is. A frame post beside the opening, a film lying in it and a wall
	// around it do not.
	bool StandsInDoorway(const scene::DrawInstance &row, const scene::WormholeState &pair, size_t side);

	// Appends to `twins` a copy, at the partner mouth, of every row that
	// `StandsInDoorway`, so what went in at one mouth is drawn coming out of the
	// other. Characters, riders, skinned rows and mirrors get none, and neither
	// does a pair with a far world. Call it before culling, so every pass sees
	// the twins as ordinary rows; a twin's `Variant` is never zero.
	void AppendDoorwayTwins(
		std::span<const scene::DrawInstance> rows,
		std::span<const scene::WormholeState> pairs,
		std::span<const scene::WormholeRiderState> riders,
		std::vector<scene::DrawInstance> &twins
	);

	// The scene slot runs `MarkDoorwayBodies` looks in: the opaque rows a
	// layer can draw (the order's head up to its mirrors), and the blended run.
	struct DoorwaySlots {
		uint32_t Opaque = 0;
		uint32_t FirstBlended = 0;
		uint32_t Blended = 0;
	};

	// Marks (sets to 1) the scene slots beside mouth `side` of a doorway pair
	// (`wormhole::IsThinShape`) that its cube must leave out, for the lens to
	// take from a layer drawn through the doorway instead (`ThroughDoorway`):
	//
	// - every row, opaque or blended, of a rig (a character) one of whose
	//   rows reaches within the lens radius of the mouth and is no bigger
	//   than the doorway (the shape's bounding radius). Seen from the cube's
	//   centre such a body covers most of the cube and hides what stands
	//   behind it.
	// - every blended row (glass, a semi-transparent part) that reaches within
	//   the lens radius, whatever its size. In the layer it blends over the
	//   bodies in their depth order, and over the cube where none stands; in
	//   the cube too it would be blended twice. It writes no depth, so the
	//   cube's parallax loses nothing.
	//
	// - every row that `StandsInDoorway`, a part halfway through or its twin
	//   (`AppendDoorwayTwins`). The cube's centre is inside it.
	//
	// Every other opaque row that is no rig's (floors, walls, props) stays in the cube:
	// the cube's parallax needs the scenery behind and around them, and a
	// wall split between cube and layer left holes in the cube it then
	// showed. `marked` is sized to cover both runs first and only ever set,
	// never cleared.
	//
	// @return How many slots it newly marked; zero for a pair that is not a doorway.
	size_t MarkDoorwayBodies(
		std::span<const scene::DrawInstance> instances,
		std::span<const uint32_t> order,
		const DoorwaySlots &slots,
		const scene::WormholeState &pair,
		size_t side,
		std::vector<uint8_t> &marked
	);

	// Keeps in `marked` (what `MarkDoorwayBodies` marked) only the limbs of a
	// character on its way out of a doorway that are still behind `plane`
	// (`DoorwayView::Plane`): they belong to a rig that reaches past the plane,
	// and they trail it on the eye's side, where the clipped view draws nothing.
	// Parts have a twin at the other mouth for that half; a rig has none.
	//
	// @return How many slots are left marked.
	size_t KeepTrailingLimbs(
		std::span<const scene::DrawInstance> instances,
		std::span<const uint32_t> order,
		const glm::vec4 &plane,
		std::vector<uint8_t> &marked
	);
}
