#pragma once

// arch-waiver public-header: forward renderer API. Interface hosts exchange
// this complete mesh construction contract.

// A compiled interface, as triangles.
//
// **The half of the interface pass that has logic in it, and the half a device
// is not needed for.** `gui::DrawList` says what to draw in canvas pixels;
// `Renderer`'s interface hook needs vertices, indices and the ranges between
// scissor changes. Everything between those two is arithmetic - quad
// generation, corner rounding, nine-slice, text layout against a `GlyphAtlas` -
// and arithmetic is testable headlessly, which is why it is a type of its own
// rather than a loop inside a Vulkan recording function.
//
// **The second backend is a new consumer of `gui::DrawList`, not a second
// compile.** That is what makes the client's interface a renderer rather than a
// feature: `ui::PaintGui` and this build from the same list, so neither can
// drift from the other about where an element is. What they do differ on is
// only what they hand the bytes to - an `ImDrawList` there, a vertex buffer
// here.
//
// @tier L12 · client

#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Rect.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/gui/DrawList.hpp>
#include <engine/gui/ShapeGeometry.hpp>
#include <engine/render/interface/GlyphAtlas.hpp>
#include <engine/render/interface/ShapedGlyphAtlas.hpp>
#include <engine/render/resources/Flipbook.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace engine::render {

	// One interface vertex.
	//
	// **Packed colour rather than four floats**, because a full-screen interface
	// is tens of thousands of vertices and the colour is the one attribute that
	// loses nothing to eight bits - it is multiplied into a sampled texel or
	// used flat, and neither wants more precision than a display has.
	//
	// @since v0.8
	struct InterfaceVertex {
		// Position in canvas pixels. The pass turns these into clip space with
		// one multiply, so nothing here has to know the target's size.
		//@{
		float X = 0.0f;
		float Y = 0.0f;
		//@}

		// Where to sample. For an untextured quad this is the atlas's white
		// texel, so a filled rectangle and a glyph go through one pipeline.
		//@{
		float U = 0.0f;
		float V = 0.0f;
		//@}

		// RGBA, non-premultiplied, in that byte order.
		//@{
		uint8_t R = 255;
		uint8_t G = 255;
		uint8_t B = 255;
		uint8_t A = 255;
		//@}

		// How far inside a softened edge this is, in canvas pixels, negative
		// outside. The shader divides it by how much of the canvas a fragment
		// spans, so an edge fades over one device pixel at any density or
		// distance. The default is well inside.
		float Inside = 1.0f;

		// The command's clip in canvas pixels, which `interface.frag` tests per
		// fragment. Carried per vertex so engine-shaded commands with different
		// clips share one draw; the default clips nothing.
		//@{
		float ClipMinX = -UNCLIPPED;
		float ClipMinY = -UNCLIPPED;
		float ClipMaxX = UNCLIPPED;
		float ClipMaxY = UNCLIPPED;
		//@}

		static constexpr float UNCLIPPED = 1.0e30f;
	};

	// A run of indices sharing one texture, shader and mask state.
	//
	// **Not split by clip for the engine's own shader**, because each vertex
	// carries its command's clip and `interface.frag` tests it. A node canvas
	// whose elements each clip to themselves was a draw per element. An authored
	// shader reads only the batch's clip, so its runs still split on clip.
	//
	// @since v0.8
	// A batch's clip rectangle, in the target attachment's device pixels.
	//
	// @client
	// @since v0.18
	struct InterfaceScissor {
		// The top-left corner, in device pixels. Never negative.
		//@{
		int32_t X = 0;
		int32_t Y = 0;
		//@}

		// How far it reaches, in device pixels. Zero on either axis means the
		// batch covers nothing - see `Empty`.
		//@{
		int32_t Width = 0;
		int32_t Height = 0;
		//@}

		// Whether this covers no pixels, and therefore whether the batch can be
		// skipped rather than drawn with a degenerate scissor - which is a
		// validation error on some backends and silently ignored on others.
		bool Empty() const {
			return Width <= 0 || Height <= 0;
		}
	};

	// One rounded ancestor clip carried by an interface batch. `gui::Compiled`
	// refuses a ninth nesting level, so the renderer can use a fixed array and
	// keep the fragment contract bounded.
	struct InterfaceMask {
		core::Rect Bounds;		   // Canvas-space mask bounds.
		float CornerRadius = 0.0f; // Rounded-corner radius.
	};

	// Maximum active rounded masks per interface batch.
	inline constexpr size_t MAXIMUM_INTERFACE_MASKS = 8;

	// Converts a canvas-space clip into the target's device pixels.
	//
	// **The two are the same number only when the caller laid the interface out
	// against the attachment's real size, and one caller deliberately does
	// not.** The studio lays a viewport's game interface out against the panel's
	// *logical* size, because that is the space imgui reports the pointer in and
	// a canvas disagreeing with the pointer hit-tests one place and draws
	// another - while the panel's texture is allocated at the display's pixel
	// density. A scissor taken straight from the clip therefore cut the whole
	// interface down to the top-left `1/density` of the panel, with the vertex
	// shader still stretching it across the whole panel.
	//
	// Rounded outwards, so a clip landing between two pixels keeps the fragment
	// the shader is going to test rather than cutting it: the scissor is an
	// early-out and `interface.frag` is the clip.
	//
	// @param clip The batch's clip, in canvas units.
	// @param canvas The size the interface was laid out against. Zero or below
	//        on either axis means the ratio cannot be formed and the clip is
	//        taken as pixels.
	// @param targetPixels The attachment's real size, in device pixels. Zero or
	//        below is treated the same way.
	// @return The clip in device pixels, never with a negative origin.
	// @client
	// @since v0.18
	InterfaceScissor
	ScissorFor(const core::Rect &clip, const core::Vector2 &canvas, const core::Vector2 &targetPixels);

	// One run of indices that can be drawn with a single state setup.
	//
	// A batch ends where the texture or the clip changes, which is what makes
	// the interface one draw call per state rather than one per element.
	struct InterfaceBatch {
		// Where this run starts in the index buffer, and how long it is.
		//@{
		uint32_t FirstIndex = 0;
		uint32_t IndexCount = 0;

		// The first draw-list command contributing indices to this batch. Ordered
		// collector ranges use it to select exactly one retained paint island.
		size_t FirstCommand = 0;
		//@}

		// The clip in canvas pixels: the command's own for an authored shader,
		// and the union of its commands' clips otherwise. The scissor is drawn
		// from it, so it is only an early-out for the per-vertex test.
		core::Rect Clip;

		// Which content name to sample, or an invalid name for the atlas.
		//
		// **A `core::Name` rather than a texture handle**, because resolving one
		// is the caller's - `gui::DrawCommand::Image` is a content name for
		// exactly that reason, and this type is no better placed to resolve it
		// than the list it came from. A backend maps the name to whatever it can
		// sample and draws the batch.
		core::Name Image;

		// The element providing a dynamic viewport texture, or null for every
		// other batch.
		ecs::Entity Viewport;

		// The emitter whose particles go here, or null for every other batch.
		//
		// Such a batch has no indices of its own. The particles move every frame
		// and this mesh does not, so whoever draws it brings theirs.
		//
		// @since v0.28
		ecs::Entity Particles;

		// What the particles' colours are multiplied by. White and opaque for
		// every other batch, whose vertices hold theirs already.
		//
		// @since v0.28
		//@{
		core::Color3 Tint{1.0f, 1.0f, 1.0f};
		float Opacity = 1.0f;
		//@}

		// The canvas this batch belongs to. A backend uses this to keep screen
		// pixels out of a world-space collector and vice versa.
		ecs::Entity Collector;

		// Which fragment shader draws this run, or invalid for the pass's
		// own - from `gui::DrawCommand::Shader`.
		//
		// **Split for the identical reason a texture change is**: a pipeline
		// is bound per batch, not per quad, so two quads wanting different
		// fragment shaders cannot be one draw call whatever else they share.
		//
		// @since v0.18
		core::Name Shader;

		// How this run's texels are filtered.
		//
		// **Split on for a sampler change, exactly as a texture change is**: a
		// sampler is bound per draw and not per quad, so two images wanting
		// different filtering cannot be one call however alike they are.
		//
		// @since v0.18
		gui::ResampleMode Resample = gui::ResampleMode::Default;

		// A coverage page produced from `DrawCommand::Shaping`, or `UINT16_MAX`
		// for the long-lived editor atlas and ordinary images. Pages are separate
		// textures, so page identity has to take part in batching.
		uint16_t ShapedPage = UINT16_MAX;

		// The active rounded `UIMask` ancestors at this paint position. A batch
		// splits on this state because it is fragment state, not vertex data.
		std::array<InterfaceMask, MAXIMUM_INTERFACE_MASKS> Masks{};
		uint8_t MaskCount = 0; // Active entries in Masks.
	};

	// The source-pixel extent of an image after selecting its animation cell.
	//
	// A stretch needs no dimensions, but fit, crop, tile and nine-slice all do.
	// The texture handle stays in `InterfacePass`; this arithmetic layer needs
	// only the size and remains device-free.
	struct InterfaceImageInfo {
		// The source's extent in pixels, after the cell below has been chosen.
		core::Vector2 Size;

		// Which frame of an animated sheet is being drawn.
		FlipbookCell Cell;

		// The upper texture coordinate of the used region, so an atlas entry
		// covers its own rectangle rather than the whole page.
		core::Vector2 UVMax{1.0f, 1.0f};
	};

	// Finds the commands that leave no trace: see-through, clipped away, in a group that shows
	// nothing, or behind a plain rectangle of the same collector. A list keeps them, since a
	// pointer still meets them.
	//
	// @param density Target pixels to a canvas unit, or less than there are to find fewer.
	// @param unseen  Filled with one entry for each command, not zero for one that is unseen.
	// @since v0.28
	void FindUnseenCommands(const gui::DrawList &list, float density, std::vector<uint8_t> &unseen);

	// Vertices, indices and the batches between them.
	//
	// Long-lived: built once per frame into buffers that keep their capacity, so
	// a steady interface stops allocating after the frame that reached its high
	// -water mark. That is `gui::Compiled`'s arrangement and `core::ByteWriter`'s
	// before it.
	//
	// @since v0.8
	class InterfaceMesh {
	  public:
		// Rebuilds from a compiled list.
		//
		// **The atlas is what makes text possible and is optional anyway.** A
		// mesh built without one draws every rectangle and image and no glyph,
		// which is what a client whose fonts failed to stage should show - the
		// interface is still usable and the missing text is visible as missing.
		//
		// @param list  The compiled list, in paint order.
		// @param atlas The glyphs, or an unbuilt atlas for no text.
		// @param images Resolves a content name to something samplable, and to
		//        its cell within a sheet. Absent draws every image as the
		//        atlas's white texel, which is a plain tinted rectangle.
		// @param viewports The same for an element showing a live viewport,
		//        which is resolved by entity rather than by name because the
		//        texture belongs to the element and not to any content.
		// @param shapedAtlas Optional atlas used to resolve shaped glyphs.
		// @param fonts       Font package used to rasterise shaped glyphs.
		// @param shapedUse   Use marker passed to the shaped atlas for cache aging.
		// @param density     Target pixels per canvas pixel. Text is rasterised at
		//        the target's own pixels. At one, rounded shapes go onto whole
		//        pixels as the square ones beside them do.
		void Build(
			const gui::DrawList &list,
			const GlyphAtlas &atlas,
			const std::function<InterfaceImageInfo(const core::Name &)> &images = {},
			const std::function<InterfaceImageInfo(ecs::Entity)> &viewports = {},
			ShapedGlyphAtlas *shapedAtlas = nullptr,
			const gui::FontPackage *fonts = nullptr,
			uint64_t shapedUse = 0,
			float density = 1.0f
		);

		// The vertices, valid until the next `Build`.
		const std::vector<InterfaceVertex> &Vertices() const {
			return VertexData;
		}

		// The indices, valid until the next `Build`.
		const std::vector<uint32_t> &Indices() const {
			return IndexData;
		}

		// The batches, in submission order.
		const std::vector<InterfaceBatch> &Batches() const {
			return BatchData;
		}

	  private:
		// What `FindUnseenCommands` found of the list being built.
		std::vector<uint8_t> Unseen;

		// One element's rotation, resolved once per command.
		//
		// **Sine and cosine computed once rather than per corner**, and the
		// pivot is the *element's* centre rather than each quad's - a glyph
		// inside a rotated label turns with the label, and a per-quad pivot
		// would spin every letter on the spot while leaving the run in a
		// straight line.
		struct Rotation {
			core::Vector2 Pivot;
			float Sine = 0.0f;
			float Cosine = 1.0f;
		};

		// The rotation one command asks for, resolved once.
		static Rotation TurnOf(const gui::DrawCommand &command);

		void Push(const core::Rect &bounds, const core::Rect &uv, uint32_t colour, const Rotation &turn);

		// Draws every mark of a `gui::DrawKind::Marks` command as a flat square.
		void PushMarks(const gui::DrawCommand &command, const core::Vector2 &white, uint32_t colour);

		// Draws a rounded fill or an outline from `gui::ResolveShapeEdges`.
		//
		// @param shape  The shape, in canvas pixels.
		// @param bounds What the UVs are measured against.
		// @param uv     The rectangle to map across `bounds`.
		// @param colour The flat colour.
		// @param turn   The command's rotation.
		// @param fades  Whether the fragment shader fades a softened edge. An
		//        authored one does not, so its shape stops at the edge instead.
		void PushShape(
			const gui::ShapeRequest &shape,
			const core::Rect &bounds,
			const core::Rect &uv,
			uint32_t colour,
			const Rotation &turn,
			bool fades
		);

		// --- the gradient -----------------------------------------------------
		//
		// **A ramp active for the current command rather than an argument
		// threaded through six push functions.** Every one of them already takes
		// a flat colour and turns it into four or eighty vertices; the gradient
		// changes only what colour each of those vertices gets, so the ramp is
		// set once per command and read where the vertex is written. Threading
		// it instead would touch every call site to say "no ramp" in the case
		// that is almost all of them.

		// The ramp for the command being built, or null.
		const gui::DrawGradient *Ramp = nullptr;

		// The clip of the command being built, written into each of its vertices.
		core::Rect VertexClip;

		// The colour a point takes, with the active ramp applied.
		//
		// **The point is the *unrotated* one**, because a `DrawGradient` is
		// resolved against `DrawCommand::Bounds` and those are unrotated too - so
		// a rotated label's gradient turns with the label rather than staying
		// pinned to the screen, which is what an author who set both expects.
		//
		// @param colour The flat colour the command asked for.
		// @param point  Where the vertex is, before this command's own rotation.
		// @return The ramped colour, packed the same way.
		uint32_t Shade(uint32_t colour, const core::Vector2 &point) const;

		// Emits a convex polygon, split across the ramp's keypoints.
		//
		// **Split, because a ramp is piecewise linear and a triangle is not.**
		// Interpolating vertex colours across a triangle is exact for one linear
		// segment and wrong for a shape spanning two, so the polygon is clipped
		// into one piece per segment and each piece is exact. A two-stop ramp -
		// which is most of them - clips to one piece and costs nothing.
		//
		// @param polygon The shape, convex, wound either way, unrotated.
		// @param bounds  What the UVs are measured against.
		// @param uv      The rectangle to map across `bounds`.
		// @param colour  The flat colour to ramp.
		// @param turn    The command's rotation.
		void PushShaded(
			std::span<const gui::ShapeVertex> polygon,
			const core::Rect &bounds,
			const core::Rect &uv,
			uint32_t colour,
			const Rotation &turn
		);

		// One vertex, with the ramp and the rotation applied.
		void PushVertex(
			const gui::ShapeVertex &point,
			const core::Rect &bounds,
			const core::Rect &uv,
			uint32_t colour,
			const Rotation &turn
		);

		std::vector<InterfaceVertex> VertexData;
		std::vector<uint32_t> IndexData;
		std::vector<InterfaceBatch> BatchData;

		// Scratch for one shape and for its pieces along a ramp, kept so a frame
		// of either allocates once.
		gui::ShapeTriangles Shape;
		gui::ShapeTriangles Pieces;
	};

	// Adds two triangles' worth of corners, four to a quad, for each particle of an
	// emitter's batch. A backend draws them with the indices 0 1 2 0 2 3 of each quad.
	//
	// @param side  Cells across and down the texture. At 1 the texture's own cell is
	//              used, so that an animated picture plays as it does anywhere else.
	// @param cell  The texture's own cell, see `InterfaceImage::Cell`.
	// @param uvMax See `InterfaceImage::UVMax`.
	// @param square Whether these are plain squares. Each is made a pixel larger on every
	//               side, past 0 and 1 of its uv, for its edge to fade in.
	// @param batch The clip, the tint and the opacity.
	// @since v0.28
	void AppendParticleQuads(
		std::span<const effects::InterfaceParticle> particles,
		uint32_t side,
		const FlipbookCell &cell,
		const core::Vector2 &uvMax,
		bool square,
		const InterfaceBatch &batch,
		std::vector<InterfaceVertex> &out
	);
}
