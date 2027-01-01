// The `wormholes` node: per-mouth environment cubes and the lens pass.
//
// One node does both halves, because the cubes are renderer-owned storage
// that only this pass reads, like the surface slots the mirror pass reads.
// Per frame it plans which pairs this view draws (`PlanWormholes`), adds
// pairs off screen whose light may fall in a drawn mouth's cube, uploads
// any sphere lens table whose background bake finished, refreshes the cubes
// that are due, then composes: a copy draw of the lit frame, every mouth's
// ambient light added over it, then per mouth, nearest last, a lens draw
// scissored to its lens bounds.
// A marched mouth's lens draw first marches its rays at half resolution into
// its own exit texture (`WormholeExits`), closing the output pass around it,
// and the full-resolution draw blends those exits wherever they agree. The
// exits are geometry alone (camera, mouth, shape), so a still camera on a
// still mouth keeps last frame's and skips the march.
//
// A cube is six 90 degree faces of the world in the mouth's local axes, seen
// from where the view's rays leave a ball (`CubeStands`), in
// one 2D strip texture, drawn with the surface-capture machinery (one scene
// pass, a viewport per face, `CullCaptureSlots` per face). It holds the opaque
// and transparent world, cleared to alpha 0 so the lens shows the world's
// environment (the sky pass's image) wherever a face saw nothing. The balls of
// planned pairs are drawn into level 0 last; no doorway is. Throat riders are left out of every cube:
// the main pass draws a rider once, at its apparent place (`PlaceWormholeRiders`:
// shrunk toward the centre of the mouth on its side), so no view shows it
// twice, and the lens leaves pixels inside a rider's sphere to the main pass.
//
// A cross-world pair's stand-in mouth is not captured here: its surroundings
// are another world's. Its six faces are requested from that world's renderer
// through the portal image runtime (`View::WormholeFaces`, demanded by the
// client like a portal pane, with the same readiness, budget and retention),
// and copied into the strip as they land. Until all six have landed once the
// strip is black; after that, a face that has not been refreshed keeps its
// last import. Each face's linear depth lands beside it in a distance strip,
// so the near world's light coming back out of the far mouth lights the far
// ground in the faces copied that frame, as for a local cube.
//
// A cube captured here keeps its depth, which the lens reads for a one-step
// parallax correction of what it saw within WORMHOLE_PARALLAX_REACH lens radii,
// and its colour mips, whose lowest levels light scene geometry within
// WORMHOLE_AMBIENT_REACH lens radii of the other mouth (each mouth's ambient
// draw is scissored to that sphere; where two overlap their light adds up).
// Level 0 of each cube captured here then takes the same mouth light, face
// by face (`LightCube`), so the ground beside a mouth, seen through another
// mouth or its own partner, is lit as the view lights it. The mips keep the
// raw capture, so no cube's light feeds back into itself.
//
// The far side may lie outside the view's near map of the sun, where a texel is wider than
// what the picture shows. The nearest mouth that shows such a place gets a map of the sun
// about its partner, as fine as that near one (`WormholeSun`). Its cube, body layer or far world is drawn
// with that map in the near one's place (`BorrowedSun`). It is drawn in the frames that draw one of those, so
// a view without such a doorway pays nothing.
//
// Cube captures are timed as their own pass, `wormholes.cubes`, so a profile
// separates cube updates from the lens pass, what the eye sees through a mouth as
// `wormholes.far`, and that map as `wormholes.sun`.
//
// When the camera is itself a rider (`WorldLighting::WormholeEye`), its pair
// is drawn as one full-screen march from the eye's surface point instead of
// per mouth, so an eye walking through a throat never switches route.
//
// A cube no lens shows, that of a flat doorway or of a pair off screen, only lights the ground
// with its lowest mips. It is refreshed one face a frame, and level 0 is never lit.
//
// A flat doorway (`IsFlatDoorway`) bends nothing, so it is drawn as a hole: the
// world past its partner is drawn again from the eye into a layer of the view's
// size (`ViewThroughDoorway`), lit by the mouths as a cube is, and
// wormhole-doorway.frag shows it inside the opening, with the eye riding the
// throat too. One to another world shows that world's `DoorwayPicture`, drawn
// before this view, or stands closed in the fog's colour while there is none.
// Balls that stand there are drawn over that layer with their own cubes
// (`drawBalls`); no doorway is seen through another.
// Nothing else it shows comes from a cube, which would lack every side the mouth's
// centre cannot see; its cubes stay at the smallest face and only light the
// ground. What follows is for a doorway that does bend rays.
//
// A doorway's cube also leaves out the bodies standing in it
// (`MarkDoorwayBodies`): seen from the cube's centre a body a stud away covers
// most of the cube and hides what stands behind it. Each drawn doorway mouth
// whose partner has such bodies gets a view-resolution layer of them, drawn
// from the eye through the opening (`ThroughDoorway`), which the lens shows in
// front of the cube wherever a ray went through. A part halfway through a
// doorway is such a body at both mouths: it and its twin
// (`AppendDoorwayTwins`).
//
// World-space signs, `SurfaceGui` and `BillboardGui`, are in every cube, layer and far world too. In a
// cube a billboard faces the cube's eye (`InterfaceAround`). The cubes of a ball have none: the lens
// moves what a cube shows by its depth and tears letters that hang in the air, so billboards beyond a
// ball are drawn from the eye into a layer of the view's size, each where the lens puts its middle
// (`SignThroughBall`). One over a body goes where that body goes. Those of the view itself that stand
// before a mouth have no depth to keep the lens off them, so they are drawn after it
// (`ViewRecording::SignsBeforeMouths`).

#include "../RendererTestHooks.hpp"
#include "ContentHash.hpp"
#include "capture/ViewRecording.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/PartImpostors.hpp"
#include "nodes/EyeTint.hpp"
#include "nodes/SunCasters.hpp"
#include "pipeline/RenderCounters.hpp"
#include "portal/SurfaceCapturePlan.hpp"
#include "portal/WormholeLens.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "presentation/IdentityForwarding.hpp"
#include "resources/GpuHeap.hpp"
#include "sky/PictureFrom.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/wormhole/LensTable.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {

	// The inputs a sphere's lens table depends on. Outside the anonymous
	// namespace because `WormholeTable`, which has external linkage, holds one
	// (a unity build rejects that under -Wsubobject-linkage).
	struct WormholeLensKey {
		double Radius = 0.0;
		double Depth = 0.0;
		double Squash = 0.0;
		double Softness = 0.0;
		double Lens = 0.0;
		bool operator==(const WormholeLensKey &) const = default;
	};

	namespace {
		// A cube or table not used for this many frames is released.
		constexpr uint64_t IDLE_FRAMES = 120;
		// Cube near plane, in studs. Nothing is drawn inside the mouth itself.
		constexpr float CUBE_NEAR = 0.05f;
		// Metres the place a cube is seen from has to move before it does.
		constexpr float CUBE_STEP = 0.01f;

		// Cube captures are timed apart from the lens pass, under this name.
		const core::Name CUBE_PASS("wormholes.cubes");
		// What is drawn past a mouth from the eye, at the view's own size.
		const core::Name FAR_PASS("wormholes.far");
		// And the sun's map about a far side under this one.
		const core::Name SUN_PASS("wormholes.sun");

		WormholeLensKey KeyOf(const wormhole::WormholeShape &shape, double lens) {
			return {shape.Size.X, shape.Depth, shape.Squash, shape.Softness, lens};
		}
	}

	// One mouth's cube strip for one viewport.
	struct WormholeCube {
		size_t Viewport = 0;
		uint64_t Entity = 0;
		uint32_t Face = 0;
		SDL_GPUTexture *Colour = nullptr;
		SDL_GPUTexture *Depth = nullptr;
		// The mouth it belongs to, and where it was seen from, in that mouth's axes.
		core::CFrame Mouth;
		glm::vec3 Stand{0.0f};
		// The two together: its six cameras.
		core::CFrame Frame;
		uint64_t UsedFrame = 0;
		bool Captured = false;
		// Captured here, so Depth holds what each texel saw; a far world's
		// faces arrive without it.
		bool HasDepth = false;
		// Only its light falls anywhere: no lens shows it. Its level 0 then stays as it was
		// drawn, and it is refreshed a face at a time.
		bool LightOnly = false;
		// A far world's faces only: each texel's distance along its face
		// camera's forward axis (0 where it saw nothing), copied from the
		// faces' linear depth as they land, for the mouth light.
		SDL_GPUTexture *Distance = nullptr;
	};

	// What a drawn doorway shows of its partner's surroundings, at view size:
	// the bodies beside the partner, or a flat doorway's whole far world.
	struct WormholeLayer {
		SDL_GPUTexture *Colour = nullptr;
		SDL_GPUTexture *Depth = nullptr;
		// A copy of Colour for the mouth light, which writes Colour as it reads
		// it. Made only for a far world a mouth lights.
		SDL_GPUTexture *Unlit = nullptr;
		// A copy of Depth for water, which mirrors what stands there as it writes Depth. Made only
		// for a far world with water in sight, and `Unlit` with it.
		SDL_GPUTexture *Stood = nullptr;
		uint32_t Width = 0;
		uint32_t Height = 0;
	};

	// One marched mouth's half-resolution exits in one viewport: the texels of
	// the image's half-resolution grid its lens covers, from `Texels.x`,
	// `Texels.y` on. The exit pass reads nothing but its uniforms (and the
	// scene depth, only where a sphere mouth drawn later covers it), so while
	// those and the texels match `Key`, what it would write is already here.
	struct WormholeExits {
		size_t Viewport = 0;
		uint64_t Entity = 0;
		SDL_GPUTexture *Texture = nullptr;
		uint32_t Width = 0;
		uint32_t Height = 0;
		SDL_Rect Texels{};
		uint32_t GridWidth = 0;
		uint32_t GridHeight = 0;
		WormholeUniforms Key;
		// False until written, and after a write that read the scene depth.
		bool Reusable = false;
		uint64_t UsedFrame = 0;
	};

	// One sphere lens table: baked on a worker, uploaded once, then sampled.
	struct WormholeTable {
		WormholeLensKey Key;
		// Empty once the table has been taken from it.
		std::optional<parallel::Arrival<std::optional<wormhole::LensTable>>> Bake;
		std::optional<wormhole::LensTable> Table;
		SDL_GPUTexture *Texture = nullptr;
		uint64_t UsedFrame = 0;
		bool Failed = false;
	};

	// What the sun's map about a far side is made of. One view's is used up before the
	// next view draws its own.
	struct WormholeSun {
		RendererAccess::Impl::ShadowMaps Maps;
		SunCasters Casters;
		uint64_t UsedFrame = 0;
	};

	struct WormholeResources {
		SDL_GPUDevice *Device = nullptr;
		SDL_GPUSampler *Nearest = nullptr;
		std::vector<WormholeCube> Cubes;
		std::vector<WormholeTable> Tables;
		// Each marched mouth's half-resolution encoded exits, per viewport.
		std::vector<WormholeExits> Exits;
		// Body layers by compose order, redrawn each frame they are used.
		std::vector<WormholeLayer> Bodies;
		// The far world of the flat doorway being drawn. One is enough: each
		// doorway's is drawn, then composed, before the next.
		WormholeLayer FarWorld;
		// The frame with the mouths drawn so far, for the ball the eye is in.
		WormholeLayer Drawn;
		// The face of a cube that only lights being drawn, before it is copied into its strip.
		WormholeLayer LightFace;
		WormholeSun Sun;
		// Copies of a cube strip's level 0, by face side, which the mouth
		// light draws read while they write the strip.
		std::vector<std::pair<uint32_t, SDL_GPUTexture *>> LightSources;
		parallel::TaskScope Bakes{
			"render.wormhole", parallel::TaskLane::Background, core::ProfileCategory::Render
		};

		~WormholeResources() {
			// Now, so a running bake has stopped by the time the scope drains.
			Bakes.Cancel();
			for (WormholeExits &exits : Exits)
				if (exits.Texture) gpu::ReleaseTexture(Device, exits.Texture);
			for (WormholeLayer &layer : Bodies)
				Release(layer);
			Release(FarWorld);
			Release(Drawn);
			Release(LightFace);
			Sun.Maps.Release(Device);
			for (auto &[face, texture] : LightSources)
				gpu::ReleaseTexture(Device, texture);
			for (WormholeCube &cube : Cubes)
				Release(cube);
			for (WormholeTable &table : Tables) {
				if (table.Texture) gpu::ReleaseTexture(Device, table.Texture);
			}
			if (Nearest) SDL_ReleaseGPUSampler(Device, Nearest);
		}

		void Release(WormholeCube &cube) const {
			if (cube.Colour) gpu::ReleaseTexture(Device, cube.Colour);
			if (cube.Depth) gpu::ReleaseTexture(Device, cube.Depth);
			if (cube.Distance) gpu::ReleaseTexture(Device, cube.Distance);
			cube.Colour = nullptr;
			cube.Depth = nullptr;
			cube.Distance = nullptr;
		}

		void Release(WormholeLayer &layer) const {
			if (layer.Colour) gpu::ReleaseTexture(Device, layer.Colour);
			if (layer.Depth) gpu::ReleaseTexture(Device, layer.Depth);
			if (layer.Unlit) gpu::ReleaseTexture(Device, layer.Unlit);
			if (layer.Stood) gpu::ReleaseTexture(Device, layer.Stood);
			layer = {};
		}

		WormholeCube *Find(size_t viewport, uint64_t entity) {
			for (WormholeCube &cube : Cubes)
				if (cube.Viewport == viewport && cube.Entity == entity) return &cube;
			return nullptr;
		}

		// Releases what went unused for IDLE_FRAMES. A table still baking is
		// kept until its bake lands.
		void Evict(uint64_t frame) {
			Bakes.Poll();
			if (Sun.UsedFrame + IDLE_FRAMES < frame) Sun.Maps.Release(Device);
			std::erase_if(Cubes, [&](WormholeCube &cube) {
				if (cube.UsedFrame + IDLE_FRAMES >= frame) return false;
				Release(cube);
				return true;
			});
			std::erase_if(Exits, [&](WormholeExits &exits) {
				if (exits.UsedFrame + IDLE_FRAMES >= frame) return false;
				if (exits.Texture) gpu::ReleaseTexture(Device, exits.Texture);
				return true;
			});
			std::erase_if(Tables, [&](WormholeTable &table) {
				if (table.UsedFrame + IDLE_FRAMES >= frame) return false;
				if (table.Bake && !table.Bake->Ready()) return false;
				if (table.Texture) gpu::ReleaseTexture(Device, table.Texture);
				return true;
			});
		}
	};

	namespace {
		bool EnsureCube(
			WormholeResources &resources, WormholeCube &cube, uint32_t face, SDL_GPUTextureFormat depthFormat
		) {
			if (cube.Colour && cube.Face == face) return true;
			resources.Release(cube);
			cube.Captured = false;
			cube.Face = 0;
			SDL_GPUTextureCreateInfo colour{};
			colour.type = SDL_GPU_TEXTURETYPE_2D;
			colour.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			colour.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			colour.width = face * uint32_t(CUBE_FACES);
			colour.height = face;
			colour.layer_count_or_depth = 1;
			// Down to one texel per face, which the mouth's ambient light reads.
			colour.num_levels = uint32_t(std::bit_width(face));
			colour.sample_count = SDL_GPU_SAMPLECOUNT_1;
			cube.Colour = gpu::CreateTexture(resources.Device, &colour);
			SDL_GPUTextureCreateInfo depth = colour;
			depth.format = depthFormat;
			depth.num_levels = 1;
			// Sampled by the lens pass for parallax.
			depth.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			cube.Depth = gpu::CreateTexture(resources.Device, &depth);
			if (!cube.Colour || !cube.Depth) {
				ENGINE_ERROR("wormhole cube {}x{}: {}", colour.width, colour.height, SDL_GetError());
				resources.Release(cube);
				return false;
			}
			cube.Face = face;
			return true;
		}

		// The distance strip of a far world's cube, the size of its colour strip.
		bool EnsureDistance(WormholeResources &resources, WormholeCube &cube) {
			if (cube.Distance) return true;
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
			info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = cube.Face * uint32_t(CUBE_FACES);
			info.height = cube.Face;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			cube.Distance = gpu::CreateTexture(resources.Device, &info);
			if (!cube.Distance)
				ENGINE_ERROR("wormhole cube distance {}x{}: {}", info.width, info.height, SDL_GetError());
			return cube.Distance != nullptr;
		}

		// A mouth's exit entry in a viewport, its texture holding at least
		// `width` by `height` texels. Sizes round up to EXIT_ROUNDING, so a
		// lens that grows or shrinks a little as the camera moves keeps its
		// texture; one under half its texture each way gets a smaller one.
		WormholeExits *EnsureExits(
			WormholeResources &resources, size_t viewport, uint64_t entity, uint32_t width, uint32_t height
		) {
			constexpr uint32_t EXIT_ROUNDING = 64;
			auto found = std::find_if(resources.Exits.begin(), resources.Exits.end(), [&](const auto &exits) {
				return exits.Viewport == viewport && exits.Entity == entity;
			});
			if (found == resources.Exits.end()) {
				WormholeExits fresh;
				fresh.Viewport = viewport;
				fresh.Entity = entity;
				resources.Exits.push_back(fresh);
				found = std::prev(resources.Exits.end());
			}
			WormholeExits &exits = *found;
			const bool fits = exits.Texture && exits.Width >= width && exits.Height >= height &&
							  exits.Width <= 2 * width + EXIT_ROUNDING &&
							  exits.Height <= 2 * height + EXIT_ROUNDING;
			if (fits) return &exits;
			if (exits.Texture) gpu::ReleaseTexture(resources.Device, exits.Texture);
			exits.Texture = nullptr;
			exits.Reusable = false;
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = (std::max(width, 1u) + EXIT_ROUNDING - 1) / EXIT_ROUNDING * EXIT_ROUNDING;
			info.height = (std::max(height, 1u) + EXIT_ROUNDING - 1) / EXIT_ROUNDING * EXIT_ROUNDING;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			exits.Texture = gpu::CreateTexture(resources.Device, &info);
			if (!exits.Texture) {
				ENGINE_ERROR("wormhole exits {}x{}: {}", info.width, info.height, SDL_GetError());
				return nullptr;
			}
			exits.Width = info.width;
			exits.Height = info.height;
			return &exits;
		}

		// A layer the size of the view, colour and depth.
		bool EnsureLayer(
			WormholeResources &resources,
			WormholeLayer &layer,
			uint32_t width,
			uint32_t height,
			SDL_GPUTextureFormat depthFormat
		) {
			if (layer.Colour && layer.Width == width && layer.Height == height) return true;
			resources.Release(layer);
			SDL_GPUTextureCreateInfo colour{};
			colour.type = SDL_GPU_TEXTURETYPE_2D;
			colour.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			colour.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			colour.width = width;
			colour.height = height;
			colour.layer_count_or_depth = 1;
			colour.num_levels = 1;
			colour.sample_count = SDL_GPU_SAMPLECOUNT_1;
			layer.Colour = gpu::CreateTexture(resources.Device, &colour);
			SDL_GPUTextureCreateInfo depth = colour;
			depth.format = depthFormat;
			// Sampled by the mouth light.
			depth.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			layer.Depth = gpu::CreateTexture(resources.Device, &depth);
			if (!layer.Colour || !layer.Depth) {
				ENGINE_ERROR("wormhole layer {}x{}: {}", width, height, SDL_GetError());
				resources.Release(layer);
				return false;
			}
			layer.Width = width;
			layer.Height = height;
			return true;
		}

		// Starts or finishes the bake for a sphere shape; the table once ready.
		WormholeTable *TableFor(
			WormholeResources &resources, const wormhole::WormholeShape &shape, double lens, uint64_t frame
		) {
			const WormholeLensKey key = KeyOf(shape, lens);
			auto found =
				std::find_if(resources.Tables.begin(), resources.Tables.end(), [&](const auto &table) {
					return table.Key == key;
				});
			if (found == resources.Tables.end()) {
				WormholeTable table;
				table.Key = key;
				const auto bake = [shape, lens, cancel = &resources.Bakes.CancelFlag()] {
					return wormhole::BakeLensTable(
						shape, lens, WORMHOLE_LENS_SAMPLES, WORMHOLE_LENS_SAMPLES, cancel
					);
				};
				if (test_support::WormholeSynchronousBake.Armed()) {
					table.Table = bake();
					table.Failed = !table.Table;
				} else {
					// A bake is a few hundred milliseconds in release; the march
					// draws the mouth until it lands.
					table.Bake = resources.Bakes.Start("render.wormhole.bake", bake);
				}
				resources.Tables.push_back(std::move(table));
				found = std::prev(resources.Tables.end());
			}
			found->UsedFrame = frame;
			if (found->Bake && found->Bake->Ready()) {
				found->Table = found->Bake->Take();
				found->Bake.reset();
				found->Failed = !found->Table;
			}
			return found->Table && !found->Failed ? &*found : nullptr;
		}

		// Uploads a finished table as RG32F: side and exit angle. 32-bit,
		// because the stored angles are unwrapped and reach four turns (25
		// radians), where a half's spacing is 0.016 radians, about 0.9 degrees.
		bool UploadTable(WormholeResources &resources, WormholeTable &table, SDL_GPUCommandBuffer *command) {
			const wormhole::LensTable &lens = *table.Table;
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = uint32_t(lens.LengthSamples);
			info.height = uint32_t(lens.AngleSamples);
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			table.Texture = gpu::CreateTexture(resources.Device, &info);
			if (!table.Texture) {
				table.Failed = true;
				return false;
			}
			const uint32_t bytes = info.width * info.height * 2 * sizeof(float);
			SDL_GPUTransferBufferCreateInfo transferInfo{};
			transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transferInfo.size = bytes;
			SDL_GPUTransferBuffer *transfer = gpu::CreateTransferBuffer(resources.Device, &transferInfo);
			if (!transfer) {
				table.Failed = true;
				return false;
			}
			auto *mapped = static_cast<float *>(SDL_MapGPUTransferBuffer(resources.Device, transfer, false));
			if (!mapped) {
				gpu::ReleaseTransferBuffer(resources.Device, transfer);
				table.Failed = true;
				return false;
			}
			for (size_t index = 0; index < lens.Samples.size(); ++index) {
				mapped[2 * index] = float(lens.Samples[index].Side);
				mapped[2 * index + 1] = float(lens.Samples[index].DirectionAngle);
			}
			SDL_UnmapGPUTransferBuffer(resources.Device, transfer);
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			SDL_GPUTextureTransferInfo source{};
			source.transfer_buffer = transfer;
			source.pixels_per_row = info.width;
			source.rows_per_layer = info.height;
			SDL_GPUTextureRegion destination{};
			destination.texture = table.Texture;
			destination.w = info.width;
			destination.h = info.height;
			destination.d = 1;
			gpu::UploadTexture(copy, &source, &destination, false, bytes, "wormhole lens table");
			SDL_EndGPUCopyPass(copy);
			// Released after the submission that reads it, which SDL defers.
			gpu::ReleaseTransferBuffer(resources.Device, transfer);
			Count(RenderCounter::WormholeTableUploadBytes, bytes);
			return true;
		}

		// Clears a strip that has never held a whole far cube, so the lens never
		// samples undefined texels while the far world's faces are in flight.
		void ClearCube(SDL_GPUCommandBuffer *command, const WormholeCube &cube) {
			SDL_GPUColorTargetInfo target{};
			target.texture = cube.Colour;
			target.load_op = SDL_GPU_LOADOP_CLEAR;
			target.store_op = SDL_GPU_STOREOP_STORE;
			target.clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
			if (pass) SDL_EndGPURenderPass(pass);
		}

		// A mouth whose light reaches the scene beside it: its frame and
		// shape, and the other mouth's cube, whose lowest mips are the light.
		struct MouthLight {
			uint64_t Entity = 0;
			// Of the snapshot's pairs.
			size_t Pair = 0;
			core::CFrame Frame;
			wormhole::WormholeShape Shape;
			double Lens = 0.0;
			bool SideB = false;
			const WormholeCube *Other = nullptr;
		};

		// The level 0 copy of a strip of `face` texel faces.
		SDL_GPUTexture *LightSourceFor(WormholeResources &resources, uint32_t face) {
			for (const auto &[side, texture] : resources.LightSources)
				if (side == face) return texture;
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = face * uint32_t(CUBE_FACES);
			info.height = face;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			SDL_GPUTexture *texture = gpu::CreateTexture(resources.Device, &info);
			if (!texture) {
				ENGINE_ERROR("wormhole light source {}x{}: {}", info.width, info.height, SDL_GetError());
				return nullptr;
			}
			resources.LightSources.emplace_back(face, texture);
			return texture;
		}

		// Level 0 of a cube in an image that can be read while the cube is drawn into, or null.
		SDL_GPUTexture *
		CopyCube(SDL_GPUCommandBuffer *command, WormholeResources &resources, const WormholeCube &cube) {
			SDL_GPUTexture *source = LightSourceFor(resources, cube.Face);
			if (!source) return nullptr;
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			if (!copy) return nullptr;
			SDL_GPUTextureLocation from{};
			from.texture = cube.Colour;
			SDL_GPUTextureLocation to{};
			to.texture = source;
			SDL_CopyGPUTextureToTexture(
				copy, &from, &to, cube.Face * uint32_t(CUBE_FACES), cube.Face, 1, false
			);
			SDL_EndGPUCopyPass(copy);
			return source;
		}

		// One camera's picture that mouths light: the view, a cube's face, or the
		// layer of the world through a flat doorway.
		struct LitPicture {
			glm::mat4 ViewProjection{1.0f};
			glm::vec3 Eye{0.0f};
			glm::vec3 Forward{0.0f, 0.0f, -1.0f};
			// Its pixels in the target, and the part of them to light.
			PixelRect Viewport;
			PixelRect Lit;
			// Its colour before the light and its depth, as
			// wormhole-ambient.frag's samplers 0 and 1.
			SDL_GPUTexture *Unlit = nullptr;
			SDL_GPUTexture *Depth = nullptr;
			// `Ambient.zw` of that shader: what kind of picture it is.
			float Kind = 0.0f;
			float LinearDepth = 0.0f;
		};

		// Adds each of `lights` that reaches the picture in an open pass over it,
		// the ambient pipeline bound. `keeps` says which lights fall on it.
		template <class Keeps>
		void LightPicture(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const WormholeResources &resources,
			SDL_GPUSampler *linear,
			const LitPicture &picture,
			std::span<const MouthLight> lights,
			const Keeps &keeps
		) {
			WormholeUniforms uniforms;
			uniforms.InverseViewProjection = PassUnclip::OfScene(picture.ViewProjection);
			uniforms.Lens = glm::vec4(LensMiddle(picture.ViewProjection), 0.0f, 0.0f);
			uniforms.Eye = glm::vec4(picture.Eye, 1.0f);
			uniforms.CameraDepth = glm::vec4(picture.Forward, -glm::dot(picture.Forward, picture.Eye));
			const PixelRect &whole = picture.Viewport;
			const SDL_GPUViewport viewport{
				float(whole.X), float(whole.Y), float(whole.Width), float(whole.Height), 0, 1
			};
			SDL_SetGPUViewport(pass, &viewport);
			for (const MouthLight &light : lights) {
				if (!light.Other || !light.Other->Captured || !keeps(light)) continue;
				const MouthFootprint reach = FootprintOf(
					light.Frame,
					float(light.Lens) * WORMHOLE_AMBIENT_REACH,
					picture.ViewProjection,
					{picture.Eye.x, picture.Eye.y, picture.Eye.z},
					uint32_t(whole.Width),
					uint32_t(whole.Height)
				);
				if (!reach.Visible) continue;
				const SDL_Rect reached{
					whole.X + reach.Rect.X, whole.Y + reach.Rect.Y, reach.Rect.Width, reach.Rect.Height
				};
				const SDL_Rect wanted{picture.Lit.X, picture.Lit.Y, picture.Lit.Width, picture.Lit.Height};
				SDL_Rect scissor{};
				if (!SDL_GetRectIntersection(&reached, &wanted, &scissor)) continue;
				SDL_SetGPUScissor(pass, &scissor);
				FillShapeUniforms(uniforms, light.Shape, light.Lens, light.SideB);
				uniforms.WorldToMouth = WorldToChart(light.Frame, light.SideB, light.Shape.Kind);
				uniforms.Texel =
					glm::vec4(0.0f, 0.0f, float(wormhole::ChartReflection(light.Shape.Kind).X), 0.0f);
				uniforms.Ambient = glm::vec4(
					WORMHOLE_AMBIENT_GAIN, WORMHOLE_AMBIENT_REACH, picture.Kind, picture.LinearDepth
				);
				const std::array bindings{
					SDL_GPUTextureSamplerBinding{picture.Unlit, resources.Nearest},
					SDL_GPUTextureSamplerBinding{picture.Depth, resources.Nearest},
					SDL_GPUTextureSamplerBinding{light.Other->Colour, linear},
				};
				SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), uint32_t(bindings.size()));
				SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));
				SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
			}
		}

		// Lights level 0 of a cube captured this frame with every mouth light
		// whose reach a face sees: the view's ambient draw, run per face with
		// the face camera, so a view through one mouth shows the light another
		// mouth (or this one) lets onto the ground beside it. The mips keep the
		// raw capture, so a cube's light never feeds back into the cube it
		// came from. A light whose source is this cube is left out.
		//
		// A far world's cube (one without depth) is lit only on the faces in
		// `faces` (a bit per face, the ones copied in this frame), from their
		// distance strip, and only by its own mouth's light: that is the near
		// world's light coming back out of the far mouth. Every other mouth
		// stands in this world, not in the one its faces show.
		bool LightCube(
			SDL_GPUCommandBuffer *command,
			TargetPipelines &pipelines,
			const TargetPipeline &pipeline,
			WormholeResources &resources,
			SDL_GPUSampler *linear,
			const WormholeCube &cube,
			uint32_t faces,
			std::span<const MouthLight> lights,
			float farPlane
		) {
			const bool far = !cube.HasDepth;
			if (far && !cube.Distance) return true;
			SDL_GPUTexture *source = CopyCube(command, resources, cube);
			if (!source) return false;

			SDL_GPUColorTargetInfo target{};
			target.texture = cube.Colour;
			target.load_op = SDL_GPU_LOADOP_LOAD;
			target.store_op = SDL_GPU_STOREOP_STORE;
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
			if (!pass) return false;
			pipelines.Bind(pass, pipeline, pipeline.Formats);
			const core::Vector3 &eye = cube.Frame.Position;
			const glm::mat3 axes = glm::mat3_cast(cube.Frame.Rotation());
			const auto side = int32_t(cube.Face);
			for (size_t face = 0; face < CUBE_FACES; ++face) {
				if ((faces & (1u << face)) == 0) continue;
				const PixelRect pixels{int32_t(face) * side, 0, side, side};
				const LitPicture picture{
					.ViewProjection = CubeFaceViewProjection(cube.Frame, CubeFace(face), CUBE_NEAR, farPlane),
					.Eye = {eye.X, eye.Y, eye.Z},
					.Forward = axes * FaceBasis(CubeFace(face)).Forward,
					.Viewport = pixels,
					.Lit = pixels,
					.Unlit = source,
					.Depth = far ? cube.Distance : cube.Depth,
					.Kind = float(face + 1),
					.LinearDepth = far ? 1.0f : 0.0f,
				};
				LightPicture(command, pass, resources, linear, picture, lights, [&](const MouthLight &light) {
					return light.Other != &cube && (!far || light.Entity == cube.Entity);
				});
			}
			SDL_EndGPURenderPass(pass);
			return true;
		}

		// Copies the pixels in `rect` of an image of `layer` to `kept`, which is made for it where it is
		// null, to read while the layer is drawn into.
		bool KeepPixels(
			SDL_GPUCommandBuffer *command,
			const WormholeResources &resources,
			const WormholeLayer &layer,
			const PixelRect &rect,
			SDL_GPUTexture *image,
			SDL_GPUTextureFormat format,
			SDL_GPUTexture *&kept
		) {
			if (!kept) {
				SDL_GPUTextureCreateInfo info{};
				info.type = SDL_GPU_TEXTURETYPE_2D;
				info.format = format;
				info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
				info.width = layer.Width;
				info.height = layer.Height;
				info.layer_count_or_depth = 1;
				info.num_levels = 1;
				info.sample_count = SDL_GPU_SAMPLECOUNT_1;
				kept = gpu::CreateTexture(resources.Device, &info);
				if (!kept) {
					ENGINE_ERROR("wormhole layer copy {}x{}: {}", info.width, info.height, SDL_GetError());
					return false;
				}
			}
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			if (!copy) return false;
			SDL_GPUTextureLocation from{};
			from.texture = image;
			from.x = uint32_t(rect.X);
			from.y = uint32_t(rect.Y);
			SDL_GPUTextureLocation to = from;
			to.texture = kept;
			SDL_CopyGPUTextureToTexture(
				copy, &from, &to, uint32_t(rect.Width), uint32_t(rect.Height), 1, false
			);
			SDL_EndGPUCopyPass(copy);
			return true;
		}

		// The same of its colour, to its `Unlit`.
		bool KeepUnlit(
			SDL_GPUCommandBuffer *command,
			const WormholeResources &resources,
			WormholeLayer &layer,
			const PixelRect &rect
		) {
			return KeepPixels(
				command,
				resources,
				layer,
				rect,
				layer.Colour,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
				layer.Unlit
			);
		}

		// A picture of the world that balls are drawn into: what a flat doorway shows, or one face of a cube.
		struct BallPicture {
			glm::mat4 ViewProjection{1.0f};
			// The same with the near plane its depth was drawn with.
			glm::mat4 Clipped{1.0f};
			glm::vec3 Eye{0.0f};
			glm::vec3 Forward{0.0f, 0.0f, -1.0f};
			// Its pixels in the target, and of them those to draw.
			PixelRect Viewport;
			PixelRect Shown;
			// What lies before it does not show, see `StandsPast`.
			glm::vec4 Plane{0.0f};
			// `Ambient.z` of wormhole.frag.
			float Kind = 0.0f;
		};

		// A mouth of a ball in one of them.
		struct BallDraw {
			size_t Picture = 0, Plan = 0, Mouth = 0;
			SDL_Rect Pixels{};
			float Distance = 0.0f;
		};

		// Whether the lens of a ball at mouth `side` of `pair` shows in `picture`, and where.
		std::optional<BallDraw>
		BallIn(const BallPicture &picture, const scene::WormholeState &pair, size_t side) {
			if (pair.Shape != scene::WormholeShape::Sphere || pair.RemoteSide != scene::WORMHOLE_LOCAL_PAIR)
				return std::nullopt;
			const core::CFrame &mouth = side == 0 ? pair.FrameA : pair.FrameB;
			const MouthFootprint place = FootprintOf(
				mouth,
				float(EffectiveLensRadius(pair, LibraryShape(pair))),
				picture.ViewProjection,
				{picture.Eye.x, picture.Eye.y, picture.Eye.z},
				uint32_t(picture.Viewport.Width),
				uint32_t(picture.Viewport.Height)
			);
			if (!place.Visible || !StandsPast(picture.Plane, mouth.Position)) return std::nullopt;
			BallDraw ball{.Mouth = side, .Distance = place.Distance};
			const SDL_Rect lens{
				picture.Viewport.X + place.Rect.X,
				picture.Viewport.Y + place.Rect.Y,
				place.Rect.Width,
				place.Rect.Height
			};
			const SDL_Rect shown{picture.Shown.X, picture.Shown.Y, picture.Shown.Width, picture.Shown.Height};
			if (!SDL_GetRectIntersection(&lens, &shown, &ball.Pixels)) return std::nullopt;
			return ball;
		}

		// The picture a flat doorway shows, an image of the view's size.
		BallPicture PictureOf(const DoorwayView &view, uint32_t width, uint32_t height) {
			return {
				.ViewProjection = view.ViewProjection,
				.Clipped = view.Clipped,
				.Eye = view.Eye,
				.Forward = view.Forward,
				.Viewport = {0, 0, int32_t(width), int32_t(height)},
				.Shown = view.Rect,
				.Plane = view.Plane,
				.Kind = -1.0f,
			};
		}

		// Lights the layer of a flat doorway's far world, over the opening's pixels,
		// as LightCube lights a cube: what stands beside the far mouth shows the
		// near world's light coming out of it.
		bool LightFarWorld(
			SDL_GPUCommandBuffer *command,
			TargetPipelines &pipelines,
			const TargetPipeline &pipeline,
			const WormholeResources &resources,
			SDL_GPUSampler *linear,
			WormholeLayer &layer,
			const DoorwayView &view,
			std::span<const MouthLight> lights
		) {
			if (!KeepUnlit(command, resources, layer, view.Rect)) return false;

			SDL_GPUColorTargetInfo target{};
			target.texture = layer.Colour;
			target.load_op = SDL_GPU_LOADOP_LOAD;
			target.store_op = SDL_GPU_STOREOP_STORE;
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
			if (!pass) return false;
			pipelines.Bind(pass, pipeline, pipeline.Formats);
			const LitPicture picture{
				.ViewProjection = view.Clipped,
				.Eye = view.Eye,
				.Forward = view.Forward,
				.Viewport = {0, 0, int32_t(layer.Width), int32_t(layer.Height)},
				.Lit = view.Rect,
				.Unlit = layer.Unlit,
				.Depth = layer.Depth,
				.Kind = -1.0f,
			};
			LightPicture(command, pass, resources, linear, picture, lights, [](const MouthLight &) {
				return true;
			});
			SDL_EndGPURenderPass(pass);
			return true;
		}

		// A mouth drawn this frame, in compose order.
		struct MouthDraw {
			const WormholePairPlan *Plan = nullptr;
			size_t Mouth = 0;
			float Distance = 0.0f;
		};
	}

	namespace {
		// The far side that has a map of the sun of its own this frame.
		struct FarSun {
			size_t Plan = MAX_LIVE_WORMHOLE_PAIRS, Mouth = 0;
			float Distance = 0.0f;
			bool Tried = false;
			SDL_GPUTexture *Map = nullptr;
			glm::mat4 Light{1.0f};
		};

		// Whether a place lies outside the camera's near map of the sun, and in the map it
		// gets instead a texel is at least twice as wide as a pixel that shows the place.
		//
		// @param away  Metres from the eye to the mouth that shows it.
		// @param height Of the picture, in pixels.
		bool LacksFineSun(
			const PreparedView &view, const core::Vector3 &at, float away, bool parallel, uint32_t height
		) {
			if (!view.HaveShadow || !view.SunCascade) return false;
			const auto holds = [&](const glm::mat4 &light) {
				const glm::vec4 seen = light * glm::vec4(at.X, at.Y, at.Z, 1.0f);
				// Not in the band where the next map begins to show, nor close to it.
				return std::max({std::abs(seen.x), std::abs(seen.y), std::abs(2.0f * seen.z - 1.0f)}) < 0.8f;
			};
			if (holds(view.LightViewProjection)) return false;
			const glm::mat4 &wide =
				view.SunMiddle && holds(view.MiddleLightViewProjection) ? view.MiddleLightViewProjection
				: view.SunOuter && holds(view.OuterLightViewProjection) ? view.OuterLightViewProjection
																		: view.FarLightViewProjection;
			const glm::mat4 &lens = view.Matrices.ViewProjection;
			const float across = glm::length(glm::vec3(lens[0][1], lens[1][1], lens[2][1])) * float(height);
			const float pixel = 2.0f * (parallel ? 1.0f : away) / across;
			const float finest = std::max(pixel, SunTexel(view.LightViewProjection, SHADOW_RESOLUTION));
			return SunTexel(wide, SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION) > 2.0f * finest;
		}

		// While it lives, every picture is shaded by a far side's map in place of the near
		// one. The wide maps go on beyond its edge. Nothing changes without a far side.
		class BorrowedSun {
		  public:
			BorrowedSun(RendererAccess::Impl &state, const glm::mat4 *&light, const FarSun *sun)
				: State(state), Light(light), Map(state.ShadowTexture), Before(light) {
				if (sun == nullptr) return;
				State.ShadowTexture = sun->Map;
				Light = &sun->Light;
			}
			BorrowedSun(const BorrowedSun &) = delete;
			BorrowedSun &operator=(const BorrowedSun &) = delete;
			~BorrowedSun() {
				State.ShadowTexture = Map;
				Light = Before;
			}

		  private:
			RendererAccess::Impl &State;
			const glm::mat4 *&Light;
			SDL_GPUTexture *Map;
			const glm::mat4 *Before;
		};
	}

	void ViewRecording::RegisterWormholeNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("wormholes"), &ViewRecording::RecordNodeWormholes);
	}

	std::function<std::optional<size_t>(const core::Vector3 &middle, float reach)>
	ViewRecording::SignsBeforeMouths() {
		const auto &lighting = Prepared.CurrentLighting;
		if (!Prepared.DrawInterface || Input.GameInterfaceHook == nullptr || Input.Source == nullptr ||
			!Input.GameInterfaceHook->AffectsScene() || !GraphEnabled(core::Name("wormholes")) ||
			lighting.WormholeCount == 0 || lighting.WormholeEye.Inside ||
			Input.Source->SpatialSnapshotSequence != 0 || State->WormholePipeline == nullptr)
			return nullptr;
		const core::Vector3 eye{
			Prepared.LensPassData.Eye.x, Prepared.LensPassData.Eye.y, Prepared.LensPassData.Eye.z
		};
		if (!Live.SignsAtMouths) {
			auto &signs = Live.SignsAtMouths.emplace();
			signs.Mouths = MouthsInWay(
				std::span(lighting.Wormholes)
					.first(std::min(lighting.WormholeCount, lighting.Wormholes.size()))
			);
			const graph::Frustum shown = graph::Frustum::FromViewProjection(Prepared.Matrices.ViewProjection);
			std::erase_if(signs.Mouths, [&](const MouthInWay &mouth) {
				return !shown.Intersects(mouth.Centre, mouth.Radius);
			});
			// As `RecordNodeWormholes` sorts them.
			std::ranges::stable_sort(signs.Mouths, std::greater{}, [&](const MouthInWay &mouth) {
				return (mouth.Centre - eye).Magnitude() / mouth.Radius;
			});
			signs.Waiting.assign(signs.Mouths.size() + 1, 0);
			if (!signs.Mouths.empty()) signs.Riders = RiderParts();
		}
		if (Live.SignsAtMouths->Mouths.empty()) return nullptr;
		return [eye, &signs = *Live.SignsAtMouths](const core::Vector3 &middle, float reach) {
			return SignOver(signs.Riders, middle) ? std::optional(signs.Mouths.size())
												  : PlaceAmongMouths(signs.Mouths, eye, middle, reach);
		};
	}

	std::vector<core::Vector3> ViewRecording::RiderParts() const {
		std::vector<core::Vector3> parts;
		const auto &lighting = Prepared.CurrentLighting;
		const auto riders = std::span(lighting.WormholeRiders)
								.first(std::min(lighting.WormholeRiderCount, lighting.WormholeRiders.size()));
		for (const scene::WormholeRiderState &rider : riders) {
			uint64_t rig = 0;
			for (const scene::DrawInstance &row : State->SceneInstances)
				if (row.Source != 0 && row.Source == rider.Entity) rig = row.Rig;
			for (const scene::DrawInstance &row : State->SceneInstances)
				if (InRiderBody(row, rider.Entity, rig)) parts.push_back(row.Frame.Position);
		}
		return parts;
	}

	bool ViewRecording::RecordNodeWormholes(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (!node || (context.Reads.size() != 2 && context.Reads.size() != 3) || context.Writes.size() != 1)
			return false;
		const auto port = [&](core::Name name) {
			const auto found = std::find(node->ReadPorts.begin(), node->ReadPorts.end(), name);
			const size_t index = size_t(found - node->ReadPorts.begin());
			return found == node->ReadPorts.end() ? Impl::NamedTexture{}
												  : GraphTexture(context.Reads[index], context, false);
		};
		const auto input = port(core::Name("colour"));
		const auto depth = port(core::Name("depth"));
		const auto environment = port(core::Name("environment"));
		const auto sourceId = detail::IdentityPort(*node, false);
		const auto targetId = detail::IdentityPort(*node, true);

		const size_t pairCount =
			std::min(Prepared.CurrentLighting.WormholeCount, Prepared.CurrentLighting.Wormholes.size());
		const std::span<const scene::WormholeState> pairs(
			Prepared.CurrentLighting.Wormholes.data(), pairCount
		);
		if (pairCount == 0 || State->WormholePipeline == nullptr) {
			Live.Activity.Wormholes = false;
			return PublishIdentity(context, sourceId, targetId);
		}
		const auto output = GraphTexture(context.Writes.front(), context, true);
		if (!input.IsValid() || !depth.IsValid() || !output.IsValid() || !HoldsLight(input.Format) ||
			!HoldsDistance(depth.Format) || !HoldsLight(output.Format) || input.Texture == output.Texture)
			return false;

		ENGINE_PROFILE_CAT("wormholes", core::ProfileCategory::Portals);
		if (!State->WormholeCache) {
			State->WormholeCache = std::make_shared<WormholeResources>();
			State->WormholeCache->Device = State->Device;
			SDL_GPUSamplerCreateInfo nearest{};
			nearest.min_filter = SDL_GPU_FILTER_NEAREST;
			nearest.mag_filter = SDL_GPU_FILTER_NEAREST;
			nearest.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
			nearest.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
			nearest.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
			nearest.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
			State->WormholeCache->Nearest = SDL_CreateGPUSampler(State->Device, &nearest);
		}
		WormholeResources &resources = *State->WormholeCache;
		if (!resources.Nearest || !State->EnsureSurfaceSampler()) return false;
		const uint64_t frame = State->FrameCounter;

		std::array<uint32_t, scene::MAX_SCENE_WORMHOLES> held{};
		for (size_t index = 0; index < pairCount; ++index) {
			if (const WormholeCube *cube = resources.Find(Input.TargetSlot, pairs[index].EntityA))
				held[index] = cube->Face;
		}
		const core::Vector3 eye{
			Prepared.LensPassData.Eye.x, Prepared.LensPassData.Eye.y, Prepared.LensPassData.Eye.z
		};
		std::array<WormholePairPlan, MAX_LIVE_WORMHOLE_PAIRS> plans{};
		const size_t live = PlanWormholes(
			{.Pairs = pairs,
			 .ViewProjection = Prepared.Matrices.ViewProjection,
			 .Eye = eye,
			 .Width = output.Width,
			 .Height = output.Height,
			 .Held = std::span<const uint32_t>(held.data(), pairCount)},
			plans
		);
		resources.Evict(frame);
		Live.Activity.Wormholes = live != 0;
		// Signs that `transparent` left to this pass are drawn with no mouth as well.
		const auto placeOfSign = SignsBeforeMouths();
		const bool waiting = placeOfSign && std::ranges::count(Live.SignsAtMouths->Waiting, uint8_t(1)) != 0;
		Live.MouthsDrawn = true;
		if (live == 0 && !waiting) return PublishIdentity(context, sourceId, targetId);
		// Pairs with no mouth on screen whose light may still fall where a drawn
		// mouth's cube looks, in the free plan slots at the smallest face. They
		// are never drawn; their cubes only light the ground beside their mouths
		// in the drawn cubes, so a view through one mouth shows that light too.
		size_t planned = live;
		// Balls that a flat doorway on screen shows beyond it, drawn into its picture as the view draws
		// its own, or they stand there only from the frame on in which the eye is through.
		// Most are some dozen pixels wide, where what moves in their cubes is not made out, and two cubes
		// cost as much as the rest of the doorway.
		constexpr uint32_t SMALL_FACE = 128, SMALL_INTERVAL = 8;
		std::array<bool, MAX_LIVE_WORMHOLE_PAIRS> beyondDoorway{};
		for (size_t index = 0; index < live; ++index) {
			const scene::WormholeState &door = pairs[plans[index].Pair];
			if (!IsFlatOpening(door) || door.RemoteSide != scene::WORMHOLE_LOCAL_PAIR) continue;
			for (size_t mouth = 0; mouth < 2; ++mouth) {
				if (!plans[index].Mouths[mouth].Visible) continue;
				const DoorwayView view = ViewThroughDoorway(
					door, mouth, Input.CameraFrame, Prepared.Matrices.Projection, output.Width, output.Height
				);
				if (view.Rect.Width <= 0) continue;
				const BallPicture beyond = PictureOf(view, output.Width, output.Height);
				std::array<WormholePairPlan, MAX_LIVE_WORMHOLE_PAIRS> seen{};
				const size_t count = PlanWormholes(
					{.Pairs = pairs,
					 .ViewProjection = view.ViewProjection,
					 .Eye = {view.Eye.x, view.Eye.y, view.Eye.z},
					 .Width = output.Width,
					 .Height = output.Height,
					 .Held = std::span<const uint32_t>(held.data(), pairCount)},
					seen
				);
				for (const WormholePairPlan &plan : std::span(seen).first(count)) {
					const scene::WormholeState &pair = pairs[plan.Pair];
					if (!BallIn(beyond, pair, 0) && !BallIn(beyond, pair, 1)) continue;
					const auto drawn = std::span(plans).first(planned);
					const auto same = std::ranges::find(drawn, plan.Pair, &WormholePairPlan::Pair);
					if (same != drawn.end()) {
						same->Face = std::max(same->Face, plan.Face);
					} else if (planned < plans.size()) {
						beyondDoorway[planned] = true;
						plans[planned++] = {
							.Pair = plan.Pair,
							.Face = plan.Face,
							.RefreshInterval = plan.Face <= SMALL_FACE ? SMALL_INTERVAL : plan.RefreshInterval
						};
					}
				}
			}
		}
		for (size_t candidate = 0; candidate < pairCount && planned < plans.size(); ++candidate) {
			const auto planOf = [&](const WormholePairPlan &plan) { return plan.Pair == candidate; };
			if (std::any_of(plans.begin(), plans.begin() + planned, planOf)) continue;
			const scene::WormholeState &pair = pairs[candidate];
			const float reach = float(EffectiveLensRadius(pair, LibraryShape(pair))) * WORMHOLE_LIGHT_REACH;
			bool near = false;
			for (size_t index = 0; index < live && !near; ++index) {
				const scene::WormholeState &drawn = pairs[plans[index].Pair];
				for (const core::Vector3 &seen : {drawn.FrameA.Position, drawn.FrameB.Position})
					for (const core::Vector3 &lit : {pair.FrameA.Position, pair.FrameB.Position})
						near = near || (seen - lit).Magnitude() <= reach;
			}
			if (near) plans[planned++] = {.Pair = candidate, .Face = MIN_WORMHOLE_FACE, .RefreshInterval = 4};
		}

		// Flat doorways are drawn as holes. The exit and step outputs report the
		// march, so they keep it for every mouth.
		const bool exitOutput = test_support::WormholeExitOutput.Armed();
		const bool stepOutput = test_support::WormholeStepOutput.Armed();
		std::array<bool, MAX_LIVE_WORMHOLE_PAIRS> flat{};
		// One to another world whose cube faces are being sent keeps its cube.
		const auto sentFaces = [&](const scene::WormholeState &pair) {
			if (pair.RemoteSide == scene::WORMHOLE_LOCAL_PAIR || Input.Source == nullptr) return false;
			const uint64_t standIn = pair.RemoteSide == 0 ? pair.EntityA : pair.EntityB;
			const auto &faces = Input.Source->WormholeFaces;
			return std::any_of(faces.begin(), faces.end(), [&](const WormholeImportedFace &face) {
				return face.Mouth == standIn && face.Image != 0;
			});
		};
		// The picture of the world behind mouth `mouth` of a cross-world pair.
		const auto pictureOf = [&](const scene::WormholeState &pair, size_t mouth) -> const DoorwayPicture * {
			if (Input.Source == nullptr || pair.RemoteSide != 1 - mouth) return nullptr;
			const uint64_t entity = mouth == 0 ? pair.EntityA : pair.EntityB;
			for (const DoorwayPicture &picture : Input.Source->DoorwayPictures)
				if (picture.Mouth == entity) return &picture;
			return nullptr;
		};
		// A flat doorway to another world shows that world's picture and no
		// cube, and with nothing of that world here it lights nothing either.
		std::array<bool, MAX_LIVE_WORMHOLE_PAIRS> pictured{};
		for (size_t index = 0; index < planned; ++index) {
			const scene::WormholeState &pair = pairs[plans[index].Pair];
			const bool opens =
				State->WormholeDoorwayPipeline && !exitOutput && !stepOutput && IsFlatOpening(pair);
			pictured[index] = opens && pair.RemoteSide != scene::WORMHOLE_LOCAL_PAIR &&
							  (pictureOf(pair, pair.RemoteSide == 0 ? 1 : 0) != nullptr || !sentFaces(pair));
			flat[index] =
				index < live && opens && (pictured[index] || pair.RemoteSide == scene::WORMHOLE_LOCAL_PAIR);
		}

		// The nearest mouth on screen whose far side the view's sun maps show too coarsely.
		// A plan also holds mouths behind an eye that is close to them, which show nothing.
		FarSun farSun;
		const graph::Frustum shown = graph::Frustum::FromViewProjection(Prepared.Matrices.ViewProjection);
		for (size_t index = 0; index < live; ++index) {
			const scene::WormholeState &pair = pairs[plans[index].Pair];
			if (pair.RemoteSide != scene::WORMHOLE_LOCAL_PAIR) continue;
			const wormhole::WormholeShape shape = LibraryShape(pair);
			const float reach =
				float(flat[index] ? wormhole::BoundingRadius(shape) : EffectiveLensRadius(pair, shape));
			for (size_t mouth = 0; mouth < 2; ++mouth) {
				if (!plans[index].Mouths[mouth].Visible ||
					!shown.Intersects((mouth == 0 ? pair.FrameA : pair.FrameB).Position, reach))
					continue;
				const core::CFrame &here = mouth == 0 ? pair.FrameA : pair.FrameB;
				const core::CFrame &there = mouth == 0 ? pair.FrameB : pair.FrameA;
				const float away = (here.Position - eye).Magnitude();
				if ((farSun.Plan == MAX_LIVE_WORMHOLE_PAIRS || away < farSun.Distance) &&
					LacksFineSun(Prepared, there.Position, away, Input.Viewer.Back > 0.0f, output.Height))
					farSun = {.Plan = index, .Mouth = 1 - mouth, .Distance = away};
			}
		}
		const float farPlane = std::max(Prepared.DrawCamera.FarPlane, 1.0f);
		// Its map, drawn when the first picture of that place asks. Null for every other
		// place, which keeps the view's maps. Between passes, before the picture's plants
		// and ground are prepared. What is timed after it needs its own name again.
		const auto sunAbout = [&](size_t index, size_t mouth) -> const FarSun * {
			if (index != farSun.Plan || mouth != farSun.Mouth) return nullptr;
			if (!std::exchange(farSun.Tried, true)) {
				const scene::WormholeState &pair = pairs[plans[index].Pair];
				const core::Vector3 &at = (mouth == 0 ? pair.FrameA : pair.FrameB).Position;
				farSun.Light = graph::FitDirectionalLight(
					graph::DirectionalShadowDomain(Prepared.DirectionalShadowBounds, at),
					{State->Sun.x, State->Sun.y, State->Sun.z},
					SHADOW_RESOLUTION
				);
				resources.Sun.UsedFrame = frame;
				const Impl::NamedTexture map = resources.Sun.Maps.Ensure(
					State->Device, State->ShadowFormat, SHADOW_RESOLUTION, SHADOW_RESOLUTION, frame
				);
				// Plants cast what the picture draws of them, so they end where it ends them: seen
				// from the eye's place beyond a doorway, and from a round mouth itself.
				const core::CFrame &placed = mouth == 0 ? pair.FrameA : pair.FrameB;
				const glm::vec4 beyond =
					ThroughDoorway(pair, 1 - mouth) * glm::vec4(eye.X, eye.Y, eye.Z, 1.0f);
				const FoliageLook seen =
					flat[index] ? FoliagePictureLook(
									  Prepared.Matrices.ViewProjection,
									  {beyond.x, beyond.y, beyond.z},
									  Prepared.Matrices.Projection[1][1],
									  output.Height
								  )
								: FoliagePictureLook(
									  CubeFaceViewProjection(placed, CubeFace(0), CUBE_NEAR, farPlane),
									  at,
									  1.0f,
									  plans[index].Face
								  );
				EnterNamedPass(SUN_PASS);
				if (map.IsValid() &&
					RecordPlaceSunMap(map.Texture, farSun.Light, seen, resources.Sun.Casters))
					farSun.Map = map.Texture;
				if (farSun.Map != nullptr)
					Count(RenderCounter::WormholeSunMaps, 1);
				else
					ENGINE_ERROR("wormholes: no map of the sun beyond a doorway: {}", SDL_GetError());
			}
			return farSun.Map != nullptr ? &farSun : nullptr;
		};

		// Sphere tables first: the upload is a copy pass, so it has to land
		// before any render pass opens.
		std::array<WormholeTable *, MAX_LIVE_WORMHOLE_PAIRS> tables{};
		// Reserved, so the pointers kept in `tables` survive the tables that `TableFor` adds.
		resources.Tables.reserve(resources.Tables.size() + planned);
		for (size_t index = 0; index < planned; ++index) {
			const scene::WormholeState &pair = pairs[plans[index].Pair];
			if (pair.Shape != scene::WormholeShape::Sphere || (index >= live && !beyondDoorway[index]))
				continue;
			const wormhole::WormholeShape shape = LibraryShape(pair);
			WormholeTable *table = TableFor(resources, shape, EffectiveLensRadius(pair, shape), frame);
			if (table && !table->Texture && !UploadTable(resources, *table, Live.Command)) table = nullptr;
			tables[index] = table && table->Texture ? table : nullptr;
		}

		// Far cubes arrive as imported images; their uploads are copy passes too.
		const bool remote =
			std::any_of(plans.begin(), plans.begin() + planned, [&](const WormholePairPlan &plan) {
				return pairs[plan.Pair].RemoteSide != scene::WORMHOLE_LOCAL_PAIR;
			});
		if (remote && Input.Source != nullptr)
			State->RecordPortalImports(Live.Command, *Input.Source, Input.TargetSlot);

		// The water every cube and doorway below draws, uploaded here likewise.
		PrepareWaterPictures();

		// Cubes: one scene pass per stale cube, a viewport per face.
		static thread_local CaptureSlotBounds worldBounds;
		static thread_local std::vector<uint8_t> worldMask;
		// Bounded by the first picture that is drawn: a still doorway keeps its own.
		auto cullWorld = [&, built = std::optional<bool>()]() mutable {
			if (!built)
				built = worldBounds.Build(State->SceneInstances, State->SceneOrder, Prepared.SceneReflected);
			return *built;
		};
		// Riders are drawn once, by the main pass: never into a mouth's cube,
		// where a body parked at the mouth centre would fill the whole capture.
		static thread_local std::vector<uint8_t> riderFree;
		riderFree.clear();
		const size_t riderCount = std::min(
			Prepared.CurrentLighting.WormholeRiderCount, Prepared.CurrentLighting.WormholeRiders.size()
		);
		if (riderCount != 0) {
			// Each rider's own row's rig, zero when it has no row (a character's
			// invisible root): its limbs name the root itself (`InRiderBody`).
			std::array<uint64_t, scene::MAX_SCENE_WORMHOLE_RIDERS> rigs{};
			for (const scene::DrawInstance &instance : State->SceneInstances)
				for (size_t index = 0; index < riderCount; ++index)
					if (instance.Source != 0 &&
						instance.Source == Prepared.CurrentLighting.WormholeRiders[index].Entity)
						rigs[index] = instance.Rig;
			riderFree.assign(Prepared.SceneReflected, 1);
			for (uint32_t slot = 0; slot < Prepared.SceneReflected && slot < State->SceneOrder.size();
				 ++slot) {
				const uint32_t row = State->SceneOrder[slot];
				if (row >= State->SceneInstances.size()) continue;
				const scene::DrawInstance &instance = State->SceneInstances[row];
				for (size_t index = 0; index < riderCount; ++index)
					if (InRiderBody(
							instance, Prepared.CurrentLighting.WormholeRiders[index].Entity, rigs[index]
						))
						riderFree[slot] = 0;
			}
		}
		// Each mouth's doorway bodies and the blended rows beside it, left out
		// of its cube and drawn through its partner instead. Marked on first
		// use: only a cube captured this frame and a drawn mouth's partner
		// read them, and marking walks every row.
		static thread_local std::array<std::array<std::vector<uint8_t>, 2>, MAX_LIVE_WORMHOLE_PAIRS> doorway;
		std::array<std::array<bool, 2>, MAX_LIVE_WORMHOLE_PAIRS> hasDoorway{};
		std::array<std::array<bool, 2>, MAX_LIVE_WORMHOLE_PAIRS> doorwayMarked{};
		const DoorwaySlots doorwaySlots{
			Prepared.SceneReflected, uint32_t(Prepared.SceneOpaque), Prepared.SceneTransparent
		};
		// Whether mouth `mouth` of live pair `index` has doorway rows, marked
		// in `doorway[index][mouth]`.
		const auto doorwayRowsOf = [&](size_t index, size_t mouth) {
			if (doorwayMarked[index][mouth]) return hasDoorway[index][mouth];
			ENGINE_PROFILE_CAT("wormhole.doorway-bodies", core::ProfileCategory::Portals);
			doorwayMarked[index][mouth] = true;
			doorway[index][mouth].assign(Prepared.SceneOpaque + Prepared.SceneTransparent, 0);
			hasDoorway[index][mouth] = pairs[plans[index].Pair].RemoteSide == scene::WORMHOLE_LOCAL_PAIR &&
									   MarkDoorwayBodies(
										   State->SceneInstances,
										   State->SceneOrder,
										   doorwaySlots,
										   pairs[plans[index].Pair],
										   mouth,
										   doorway[index][mouth]
									   ) != 0;
			return hasDoorway[index][mouth];
		};
		static thread_local std::vector<uint8_t> cubeFree;
		// What `drawBlended` draws, and what all faces of a cube choose from.
		static thread_local std::vector<CaptureBlendSlot> blendOrder, blends;
		const auto colours = [&](const CaptureBlendSlot &slot) {
			return EyeTint::Colours(*State, slot.Slot, slot.Source);
		};
		// Draws the particles, beams and trails as `eye` sees them in an open picture.
		const auto drawFloating =
			[&](SDL_GPURenderPass *pass, const glm::mat4 &viewProjection, const core::Vector3 &eye) {
				// Quads turn to the picture's own right and up, which no clip plane moves.
				const glm::mat4 rows = glm::transpose(viewProjection);
				const glm::vec3 right = glm::normalize(glm::vec3(rows[0]));
				const glm::vec3 up = glm::normalize(glm::vec3(rows[1]));
				const core::CFrame frame =
					core::CFrame::FromMatrix(eye, {right.x, right.y, right.z}, {up.x, up.y, up.z});
				scene::Viewer seen = Input.VisibilityViewer;
				seen.Position = eye;
				if (Prepared.ParticleCount > 0)
					Result.DrawCalls += State->DrawParticles(
						Live.Command,
						pass,
						viewProjection,
						frame,
						seen,
						Result.Triangles,
						Result.ParticlesDrawn,
						Result.Culled,
						Prepared.SceneLights,
						WorldColourTarget::Hdr
					);
				if (Prepared.RibbonCount > 0)
					Result.DrawCalls += State->DrawRibbons(
						Live.Command,
						pass,
						viewProjection,
						frame,
						seen,
						Input.RibbonRuns,
						Input.Source->RibbonFaces,
						Result.Triangles,
						WorldColourTarget::Hdr
					);
			};
		// Draws the world's signs into an open picture, those on top of all or the others, and leaves
		// the pass ready for scene rows. `area` is what later draws are kept in.
		const bool signs = Prepared.DrawInterface && Input.GameInterfaceHook != nullptr &&
						   Input.GameInterfaceHook->AffectsScene();
		struct SignPicture {
			core::CFrame Camera;
			SDL_Rect Whole;
			SDL_Rect Area;
			std::optional<InterfaceAround> Around;
			std::function<bool(const core::Vector3 &, float)> Takes;
			bool OnlySurfaces = false;
			std::function<std::optional<BillboardImage>(const core::Vector3 &, float)> Images = {};
		};
		const auto drawSigns = [&](SDL_GPURenderPass *pass,
								   const glm::mat4 &viewProjection,
								   const SignPicture &picture,
								   TargetFormats formats,
								   bool onTop) {
			Result.DrawCalls += Input.GameInterfaceHook->RecordWorld(
				WorldInterfaceCapture{
					Live.Command,
					pass,
					viewProjection,
					picture.Camera,
					core::Color3{State->Ambient.x, State->Ambient.y, State->Ambient.z},
					core::Vector3{State->Sun.x, State->Sun.y, State->Sun.z},
					uint32_t(picture.Whole.w),
					uint32_t(picture.Whole.h),
					uint32_t(picture.Whole.x),
					uint32_t(picture.Whole.y),
					formats,
					picture.Around,
					picture.Takes,
					picture.OnlySurfaces,
					picture.Images
				},
				onTop,
				WorldColourTarget::Hdr
			);
			SDL_SetGPUScissor(pass, &picture.Area);
			State->ActivePipeline = {};
			PrimeScenePass(pass, Prepared.SceneLights, WorldColourTarget::Hdr, formats);
		};
		const std::vector<core::Vector3> riderParts = signs ? RiderParts() : std::vector<core::Vector3>{};
		// The parts of the bodies in the doorway of mouth `mouth`, over which signs go with them.
		const auto doorwayParts = [&](size_t index, size_t mouth) {
			std::vector<core::Vector3> parts;
			const std::vector<uint8_t> &marked = doorway[index][mouth];
			for (size_t slot = 0; slot < marked.size() && slot < State->SceneOrder.size(); ++slot)
				if (const uint32_t row = State->SceneOrder[slot]; marked[slot] != 0 &&
																  row < State->SceneInstances.size() &&
																  State->SceneInstances[row].Rig != 0)
					parts.push_back(State->SceneInstances[row].Frame.Position);
			return parts;
		};
		// Draws the rows left in `blendOrder`, in that order, as `eye` sees them in an open picture
		// of `size` pixels. None for one that lies over another, which has the sky. `shown` is how
		// signs are seen in it, or null for a picture without them.
		const auto drawBlended = [&](SDL_GPURenderPass *pass,
									 const FrameUniforms &camera,
									 const LightingUniforms &lighting,
									 const glm::mat4 &viewProjection,
									 const core::Vector3 &eye,
									 const glm::uvec2 &size,
									 const SignPicture *shown) {
			if (!signs) shown = nullptr;
			// A picture over another has these from the one below it.
			const bool floating = size.x > 0 && (Prepared.ParticleCount > 0 || Prepared.RibbonCount > 0);
			if (blendOrder.empty() && !floating && shown == nullptr) return;
			ENGINE_PROFILE_CAT("picture.blended", core::ProfileCategory::Portals);
			// The lens puts the sky where a picture has nothing, and would know nothing of the
			// glass, or of the particles and the signs, before it.
			if (floating || (size.x > 0 && shown != nullptr) ||
				(size.x > 0 && std::ranges::any_of(blendOrder, colours))) {
				DrawCaptureSky(pass, environment, viewProjection, eye, size.x, size.y);
				PrimeScenePass(pass, Prepared.SceneLights, WorldColourTarget::Hdr, State->ActiveFormats);
			}
			const TargetFormats formats = State->ActiveFormats;
			if (shown != nullptr) drawSigns(pass, viewProjection, *shown, formats, false);
			const auto shadow = ShadowBindings();
			State->BindPipeline(
				pass,
				State->HdrTransparentPipeline,
				Impl::PipelineFamily::HdrTransparent,
				State->ActiveFormats
			);
			for (size_t order = 0; order < blendOrder.size();) {
				uint32_t count = 1;
				while (order + count < blendOrder.size() &&
					   blendOrder[order + count].Slot == blendOrder[order].Slot + count &&
					   !colours(blendOrder[order + count]))
					++count;
				TintBehind(pass, blendOrder[order], viewProjection, eye);
				SDL_PushGPUVertexUniformData(Live.Command, 0, &camera, sizeof(camera));
				Result.DrawCalls += State->DrawSlots(
					Live.Command,
					pass,
					blendOrder[order].Slot,
					count,
					&lighting,
					shadow.Texture,
					shadow.Sampler,
					nullptr,
					State->SurfaceSampler,
					0,
					Result.Triangles,
					nullptr,
					Impl::SlotSelection::All,
					Impl::VisibilityPass::Secondary,
					Prepared.Pipeline->Name
				);
				order += count;
			}
			if (floating) drawFloating(pass, viewProjection, eye);
			if (shown != nullptr) drawSigns(pass, viewProjection, *shown, formats, true);
		};
		// Whether the billboards a pair shows are drawn from the eye and not in its cubes. An eye in
		// its throat sees them in those.
		const auto signsInBall = [&](size_t index) {
			const scene::WormholeEyeState &throat = Prepared.CurrentLighting.WormholeEye;
			return signs && index < live && tables[index] != nullptr &&
				   Prepared.Matrices.Projection[3][3] == 0.0f &&
				   !(throat.Inside && throat.Pair == plans[index].Pair);
		};
		// Where the cubes of a pair are to be seen from now.
		const auto standsOf = [&](size_t index) -> std::array<glm::vec3, 2> {
			const glm::mat4 &projection = Prepared.Matrices.Projection;
			const bool parallelRays = projection[3][3] != 0.0f;
			if (index >= live || tables[index] == nullptr || parallelRays) return {};
			const scene::WormholeEyeState &throat = Prepared.CurrentLighting.WormholeEye;
			return CubeStands(
				{.Pair = &pairs[plans[index].Pair],
				 .Table = &*tables[index]->Table,
				 .Camera = Input.CameraFrame,
				 .Half = {1.0f / std::abs(projection[0][0]), 1.0f / std::abs(projection[1][1])},
				 .Throat = throat.Inside && throat.Pair == plans[index].Pair ? &throat : nullptr}
			);
		};
		uint64_t capturedTexels = 0;
		std::array<std::array<WormholeCube *, 2>, MAX_LIVE_WORMHOLE_PAIRS> cubes{};
		std::array<WormholeCube *, MAX_LIVE_WORMHOLE_PAIRS * 2> captured{};
		// The faces of each that took a new picture this frame, a bit per face.
		std::array<uint32_t, MAX_LIVE_WORMHOLE_PAIRS * 2> capturedFaces{};
		size_t capturedCount = 0;
		// Reserved, so the pointers kept in `cubes` survive the appends below.
		resources.Cubes.reserve(resources.Cubes.size() + 2 * planned);
		for (size_t index = 0; index < planned; ++index) {
			if (pictured[index]) continue;
			const WormholePairPlan &plan = plans[index];
			const scene::WormholeState &pair = pairs[plan.Pair];
			const std::array<glm::vec3, 2> stands = standsOf(index);
			for (size_t mouth = 0; mouth < 2; ++mouth) {
				const uint64_t entity = mouth == 0 ? pair.EntityA : pair.EntityB;
				const core::CFrame &mouthFrame = mouth == 0 ? pair.FrameA : pair.FrameB;
				WormholeCube *cube = resources.Find(Input.TargetSlot, entity);
				if (!cube) {
					WormholeCube fresh;
					fresh.Viewport = Input.TargetSlot;
					fresh.Entity = entity;
					resources.Cubes.push_back(fresh);
					cube = &resources.Cubes.back();
				}
				cube->UsedFrame = frame;
				if (!EnsureCube(resources, *cube, plan.Face, State->DepthFormat)) return false;
				if (pair.RemoteSide == mouth) {
					// The far world's faces, copied in as they land, with their
					// distances where the far renderer sent them.
					if (!cube->Captured) ClearCube(Live.Command, *cube);
					size_t landed = 0;
					uint32_t distances = 0;
					const std::span<const WormholeImportedFace> faces =
						Input.Source != nullptr ? Input.Source->WormholeFaces
												: std::span<const WormholeImportedFace>{};
					for (const WormholeImportedFace &face : faces) {
						if (face.Mouth != entity || face.Image == 0 || face.Face >= CUBE_FACES) continue;
						for (const auto &image : State->ImportedPortals) {
							const auto &owner = image.Binding;
							if (image.Handle != face.Image || owner.Portal != face.Key ||
								owner.ViewSlot != Input.TargetSlot || owner.World != Input.Source->World ||
								image.Texture == nullptr ||
								(!image.Ready && image.Recorded != GpuCommandIdentity(Live.Command)))
								continue;
							SDL_GPUBlitInfo blit{};
							blit.source.texture = image.Texture;
							blit.source.w = image.Width;
							blit.source.h = image.Height;
							blit.destination.texture = cube->Colour;
							blit.destination.x = face.Face * cube->Face;
							blit.destination.w = cube->Face;
							blit.destination.h = cube->Face;
							blit.load_op = SDL_GPU_LOADOP_LOAD;
							blit.filter = SDL_GPU_FILTER_LINEAR;
							SDL_BlitGPUTexture(Live.Command, &blit);
							++landed;
							if (image.DepthTexture != nullptr && EnsureDistance(resources, *cube)) {
								blit.source.texture = image.DepthTexture;
								blit.destination.texture = cube->Distance;
								// Distances are not filtered: a blend of a near
								// and a far texel is a point nowhere.
								blit.filter = SDL_GPU_FILTER_NEAREST;
								SDL_BlitGPUTexture(Live.Command, &blit);
								distances |= 1u << face.Face;
							}
							break;
						}
					}
					cube->Mouth = cube->Frame = mouthFrame;
					cube->Stand = glm::vec3(0.0f);
					cube->Captured = cube->Captured || landed == CUBE_FACES;
					cube->HasDepth = false;
					if (landed != 0) SDL_GenerateMipmapsForGPUTexture(Live.Command, cube->Colour);
					if (cube->Captured && distances != 0) {
						capturedFaces[capturedCount] = distances;
						captured[capturedCount++] = cube;
					}
					Count(RenderCounter::WormholeFarFaces, landed);
					continue;
				}
				const bool lightOnly = (index >= live && !beyondDoorway[index]) || flat[index];
				const bool whole = !cube->Captured || cube->LightOnly != lightOnly ||
								   std::memcmp(&cube->Mouth, &mouthFrame, sizeof(core::CFrame)) != 0;
				// The two mouths of a pair take turns, so that no frame draws both for nothing.
				const uint64_t turn = frame + index + mouth * (plan.RefreshInterval / 2);
				if (!whole && !lightOnly && turn % plan.RefreshInterval != 0) continue;
				ENGINE_PROFILE_CAT("wormhole.cube", core::ProfileCategory::Portals);
				cube->Mouth = mouthFrame;
				cube->LightOnly = lightOnly;
				if (glm::distance(cube->Stand, stands[mouth]) > CUBE_STEP || stands[mouth] == glm::vec3(0.0f))
					cube->Stand = stands[mouth];
				cube->Frame = mouthFrame * core::CFrame({cube->Stand.x, cube->Stand.y, cube->Stand.z});
				const core::CFrame &seenFrom = cube->Frame;
				// The faces to draw, and where: into the strip, or one of them alone, which is
				// then copied there, for a pass clears all it draws into.
				const bool alone = lightOnly && !whole;
				const size_t firstFace = alone ? size_t(frame + index + mouth * 3) % CUBE_FACES : 0;
				const size_t faceCount = alone ? 1 : CUBE_FACES;
				if (alone &&
					!EnsureLayer(resources, resources.LightFace, cube->Face, cube->Face, State->DepthFormat))
					return false;
				SDL_GPUTexture *const colour = alone ? resources.LightFace.Colour : cube->Colour;
				SDL_GPUTexture *const faceDepth = alone ? resources.LightFace.Depth : cube->Depth;
				const uint32_t width = cube->Face * uint32_t(faceCount);
				std::array<glm::mat4, CUBE_FACES> cameras;
				for (size_t place = 0; place < faceCount; ++place)
					cameras[place] =
						CubeFaceViewProjection(seenFrom, CubeFace(firstFace + place), CUBE_NEAR, farPlane);
				const uint64_t whose =
					PictureOwner(CUBE_PASS, ContentHash().Add(entity).Add(alone ? firstFace + 1 : 0).Value());
				const BorrowedSun sun(*State, FarSideSun, sunAbout(index, mouth));
				const PictureFrom from(*State, Prepared.CurrentLighting, seenFrom.Position);
				// Riders and this mouth's doorway rows are left out.
				cubeFree = riderFree;
				const bool doorwayRows = index < live && doorwayRowsOf(index, mouth);
				if (doorwayRows) {
					if (cubeFree.empty()) cubeFree.assign(Prepared.SceneReflected, 1);
					for (size_t slot = 0; slot < cubeFree.size(); ++slot)
						if (doorway[index][mouth][slot] != 0) cubeFree[slot] = 0;
				}
				// Transparent rows, far to near from the mouth centre, riders left out.
				if (!OrderCaptureTransparency(
						State->SceneInstances,
						State->SceneOrder,
						uint32_t(Prepared.SceneOpaque),
						Prepared.SceneTransparent,
						seenFrom.Position,
						blends
					))
					return false;
				std::erase_if(blends, [&](const CaptureBlendSlot &slot) {
					return (slot.Slot < cubeFree.size() && cubeFree[slot.Slot] == 0) ||
						   (doorwayRows && doorway[index][mouth][slot.Slot] != 0);
				});
				// What the pictures cull and send belongs to them.
				EnterNamedPass(CUBE_PASS);
				{
					std::array<PartPictureLook, CUBE_FACES> looks;
					for (size_t place = 0; place < faceCount; ++place)
						looks[place] =
							PartPictureLookOf(cameras[place], seenFrom.Position, 1.0f, cube->Face, cubeFree);
					PreparePartPictures(std::span(looks).first(faceCount));
				}
				if (!Input.Source->Foliage.empty()) {
					std::array<FoliageLook, CUBE_FACES> looks;
					for (size_t place = 0; place < faceCount; ++place)
						looks[place] =
							FoliagePictureLook(cameras[place], seenFrom.Position, 1.0f, cube->Face);
					PrepareFoliagePictures(whose, std::span(looks).first(faceCount));
				}
				if (Input.Source->Terrain != nullptr) {
					std::array<TerrainLook, CUBE_FACES> looks;
					for (size_t place = 0; place < faceCount; ++place)
						looks[place] =
							TerrainPictureLook(cameras[place], seenFrom.Position, 1.0f, cube->Face);
					PrepareTerrainPictures(whose, std::span(looks).first(faceCount));
				}
				const SDL_GPUViewport all{0, 0, float(width), float(cube->Face), 0, 1};
				// Alpha 0 where nothing was drawn: the lens shows the sky there.
				const SDL_FColor clear{State->FogColour.r, State->FogColour.g, State->FogColour.b, 0.0f};
				SDL_GPURenderPass *pass = OpenScenePass(
					colour,
					faceDepth,
					PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, State->DepthFormat),
					false,
					&all,
					Prepared.SceneLights,
					&clear,
					WorldColourTarget::Hdr,
					true
				);
				if (!pass) return false;
				const LightingUniforms lighting = LightingAt({.Position = seenFrom.Position}, 0, 1);
				// A sign in the cube stands upright for who looks into the partner, or into this mouth
				// when that is the one on screen. One over a body that is not in the cube is not either.
				SignPicture sign;
				sign.OnlySurfaces = signsInBall(index);
				if (signs && !lightOnly) {
					const bool through = plan.Mouths[1 - mouth].Visible;
					const core::Vector3 up = Input.VisibilityCameraFrame.UpVector();
					const glm::vec3 turned =
						through
							? glm::vec3(ThroughDoorway(pair, 1 - mouth) * glm::vec4(up.X, up.Y, up.Z, 0.0f))
							: glm::vec3(up.X, up.Y, up.Z);
					const core::CFrame &looked = through == (mouth == 0) ? pair.FrameB : pair.FrameA;
					sign.Around = InterfaceAround{
						.Up = {turned.x, turned.y, turned.z},
						.Zoom = Prepared.Matrices.Projection[1][1],
						.Before = (looked.Position - eye).Magnitude()
					};
					if (doorwayRows || !riderParts.empty())
						sign.Takes = [&riderParts,
									  bodies = doorwayRows ? doorwayParts(index, mouth)
														   : std::vector<core::Vector3>{}](
										 const core::Vector3 &middle, float
									 ) { return !SignOver(riderParts, middle) && !SignOver(bodies, middle); };
				}
				for (size_t place = 0; place < faceCount; ++place) {
					const glm::mat4 &viewProjection = cameras[place];
					const SDL_GPUViewport viewportRect{
						float(place * cube->Face), 0, float(cube->Face), float(cube->Face), 0, 1
					};
					const SDL_Rect scissor{int(place * cube->Face), 0, int(cube->Face), int(cube->Face)};
					SDL_SetGPUViewport(pass, &viewportRect);
					SDL_SetGPUScissor(pass, &scissor);
					const CaptureSight sight = CaptureSight::Of(viewProjection, cube->Face, cube->Face);
					const auto faceFrame = FrameUniforms::OfScene(viewProjection, PictureSun());
					SDL_PushGPUVertexUniformData(Live.Command, 0, &faceFrame, sizeof(faceFrame));
					if (cullWorld()) {
						CullCaptureSlots(worldBounds, sight, worldMask);
						for (size_t slot = 0; slot < cubeFree.size() && slot < worldMask.size(); ++slot)
							worldMask[slot] &= cubeFree[slot];
					} else {
						worldMask = cubeFree;
					}
					HidePartPicture(place, worldMask);
					State->SecondarySlotMask = worldMask;
					DrawWorldInto(pass, lighting, 0);
					State->SecondarySlotMask = {};
					DrawTerrainPicture(pass, place, lighting, faceFrame, viewProjection);
					DrawFoliagePicture(pass, place, lighting, faceFrame, viewProjection);
					DrawPartPicture(pass, place, lighting, faceFrame, viewProjection);
					const ForwardPicture picture{
						.Rows =
							{.Depth = {faceDepth, width, cube->Face, State->DepthFormat},
							 .Area = scissor,
							 .ViewProjection = viewProjection,
							 .GroundLook = place},
						.Colour = {colour, width, cube->Face, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT},
						.Viewer = {.Position = seenFrom.Position}
					};
					std::optional<PictureBefore> before;
					if (!PaintCaptureDecals(picture, lighting, pass) ||
						!KeepBeforeWater(picture, pass, before))
						return false;
					DrawWaterPicture(
						pass,
						faceFrame,
						viewProjection,
						lighting,
						environment,
						cube->Face,
						place,
						before ? &*before : nullptr
					);
					blendOrder = blends;
					KeepSeen(State->SceneInstances, sight, blendOrder);
					sign.Camera = WormholeCubeFaceFrame(seenFrom, uint8_t(firstFace + place));
					sign.Whole = sign.Area = scissor;
					drawBlended(
						pass,
						faceFrame,
						lighting,
						viewProjection,
						seenFrom.Position,
						glm::uvec2(cube->Face),
						lightOnly ? nullptr : &sign
					);
					// The next face's opaque rows are drawn with what the pass was opened with.
					if (place + 1 < faceCount)
						PrimeScenePass(
							pass, Prepared.SceneLights, WorldColourTarget::Hdr, State->ActiveFormats
						);
				}
				SDL_EndGPURenderPass(pass);
				State->ActivePipeline = {};
				if (alone) {
					SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(Live.Command);
					if (copy == nullptr) return false;
					SDL_GPUTextureLocation lit{}, to{};
					lit.texture = colour;
					to.texture = cube->Colour;
					to.x = uint32_t(firstFace) * cube->Face;
					SDL_CopyGPUTextureToTexture(copy, &lit, &to, cube->Face, cube->Face, 1, false);
					SDL_EndGPUCopyPass(copy);
				}
				SDL_GenerateMipmapsForGPUTexture(Live.Command, cube->Colour);
				cube->Captured = true;
				cube->HasDepth = true;
				if (!lightOnly) {
					capturedFaces[capturedCount] = (1u << CUBE_FACES) - 1;
					captured[capturedCount++] = cube;
				}
				capturedTexels += uint64_t(cube->Face) * width;
			}
			cubes[index] = {
				resources.Find(Input.TargetSlot, pair.EntityA), resources.Find(Input.TargetSlot, pair.EntityB)
			};
		}
		Count(RenderCounter::WormholeCubeTexels, capturedTexels);

		const auto standOf = [](const WormholeCube *cube) {
			return cube != nullptr ? glm::vec4(cube->Stand, 0.0f) : glm::vec4(0.0f);
		};
		// Fills what `into` says of one mouth, looked at from `from`.
		const auto aimLens = [&](WormholeUniforms &into,
								 size_t planIndex,
								 size_t mouth,
								 const core::Vector3 &from) {
			const scene::WormholeState &pair = pairs[plans[planIndex].Pair];
			const wormhole::WormholeShape shape = LibraryShape(pair);
			const bool sideB = mouth == 1;
			FillShapeUniforms(into, shape, EffectiveLensRadius(pair, shape), sideB);
			into.WorldToMouth = WorldToChart(sideB ? pair.FrameB : pair.FrameA, sideB, shape.Kind);
			into.Texel.z = float(wormhole::ChartReflection(shape.Kind).X);
			into.Mode.z = 2.0f;
			into.Bounds = glm::vec4(into.Bounds.x, 0.0f, 0.0f, 0.0f);
			into.EyeLens = glm::vec4(0.0f);
			into.Table = glm::vec4(0.0f);
			if (const WormholeTable *table = tables[planIndex]) {
				const wormhole::LensProfile &profile = table->Table->Profile;
				const glm::vec4 local = into.WorldToMouth * glm::vec4(from.X, from.Y, from.Z, 1.0f);
				const EyeOnProfile eyeProfile = EyeProfile(
					profile, shape, sideB ? wormhole::MouthSide::B : wormhole::MouthSide::A, glm::dvec3(local)
				);
				into.Mode.z = 1.0f;
				into.Bounds.y = float(wormhole::ProfilePoint(profile, profile.FlatLength).X);
				into.Bounds.z = float(profile.FlatLength);
				into.Bounds.w = float(profile.WaistRadius);
				into.EyeLens = glm::vec4(
					eyeProfile.L, eyeProfile.Radius, eyeProfile.Along, eyeProfile.Inside ? 1.0f : 0.0f
				);
				into.Table =
					glm::vec4(float(table->Table->LengthSamples), float(table->Table->AngleSamples), 0, 0);
			}
			into.OwnToWorld = CubeToWorld(pair, mouth);
			into.OtherToWorld = CubeToWorld(pair, 1 - mouth);
			const WormholeCube *own = cubes[planIndex][mouth];
			const WormholeCube *other = cubes[planIndex][1 - mouth];
			into.OwnStand = standOf(own);
			into.OtherStand = standOf(other);
			into.Parallax = glm::vec4(
				own && own->HasDepth ? 1.0f : 0.0f,
				other && other->HasDepth ? 1.0f : 0.0f,
				CUBE_NEAR,
				farPlane
			);
		};
		// Sampler 2, 3, 4, 6 and 7 of one mouth: both its cubes, their depth and its table.
		using LensImages = std::array<SDL_GPUTextureSamplerBinding, 10>;
		const auto showCubes = [&](LensImages &images, size_t planIndex, size_t mouth) {
			const WormholeCube *own = cubes[planIndex][mouth];
			const WormholeCube *other = cubes[planIndex][1 - mouth];
			const WormholeTable *table = tables[planIndex];
			SDL_GPUTexture *const none = State->FallbackTexture;
			images[2].texture = own ? own->Colour : none;
			images[3].texture = other ? other->Colour : none;
			images[4].texture = table ? table->Texture : none;
			images[6].texture = own && own->HasDepth ? own->Depth : none;
			images[7].texture = other && other->HasDepth ? other->Depth : none;
		};
		const bool parallax = !test_support::WormholeParallaxOff.Armed();
		const auto lensImages = [&](SDL_GPUTexture *scene, SDL_GPUTexture *distance) {
			SDL_GPUTexture *const none = State->FallbackTexture;
			return LensImages{
				SDL_GPUTextureSamplerBinding{scene, State->SurfaceSampler},
				SDL_GPUTextureSamplerBinding{distance, resources.Nearest},
				SDL_GPUTextureSamplerBinding{none, State->SurfaceSampler},
				SDL_GPUTextureSamplerBinding{none, State->SurfaceSampler},
				SDL_GPUTextureSamplerBinding{none, resources.Nearest},
				SDL_GPUTextureSamplerBinding{
					environment.IsValid() ? environment.Texture : none, State->SurfaceSampler
				},
				SDL_GPUTextureSamplerBinding{none, resources.Nearest},
				SDL_GPUTextureSamplerBinding{none, resources.Nearest},
				SDL_GPUTextureSamplerBinding{none, resources.Nearest},
				SDL_GPUTextureSamplerBinding{none, resources.Nearest},
			};
		};
		// Draws the balls that stand in `pictures`, all of them parts of `target`, far to near. Between
		// passes. `copy` makes the image of `target` to read meanwhile, and is not asked without a ball.
		// `itself` is the cube that `target` is, if one: its own mouth is not in it.
		const auto drawBalls = [&](SDL_GPUTexture *target,
								   SDL_GPUTexture *distance,
								   std::span<const BallPicture> pictures,
								   const WormholeCube *itself,
								   const auto &copy) {
			std::vector<BallDraw> balls;
			for (size_t picture = 0; picture < pictures.size(); ++picture)
				for (size_t plan = 0; plan < planned; ++plan) {
					if (tables[plan] == nullptr) continue;
					const scene::WormholeState &pair = pairs[plans[plan].Pair];
					for (size_t side = 0; side < 2; ++side) {
						if (itself && itself->Entity == (side == 0 ? pair.EntityA : pair.EntityB)) continue;
						auto ball = BallIn(pictures[picture], pair, side);
						// Two mouths whose lenses overlap would show each other without end.
						if (!ball || (itself && ball->Distance < 1.0f)) continue;
						ball->Picture = picture;
						ball->Plan = plan;
						balls.push_back(*ball);
					}
				}
			if (balls.empty()) return true;
			std::ranges::sort(balls, std::greater{}, &BallDraw::Distance);
			SDL_GPUTexture *const before = copy();
			if (!before) return false;
			SDL_GPUColorTargetInfo over{};
			over.texture = target;
			over.load_op = SDL_GPU_LOADOP_LOAD;
			over.store_op = SDL_GPU_STOREOP_STORE;
			SDL_GPURenderPass *into = SDL_BeginGPURenderPass(Live.Command, &over, 1, nullptr);
			if (!into) return false;
			State->Graphics.Bind(
				into, State->WormholePipeline, PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT)
			);
			LensImages images = lensImages(before, distance);
			for (const BallDraw &ball : balls) {
				const BallPicture &picture = pictures[ball.Picture];
				const PixelRect &all = picture.Viewport;
				WormholeUniforms lensed;
				lensed.InverseViewProjection = PassUnclip::OfScene(picture.Clipped);
				lensed.Eye = glm::vec4(picture.Eye, 1.0f);
				lensed.CameraDepth = glm::vec4(picture.Forward, -glm::dot(picture.Forward, picture.Eye));
				lensed.Lens = glm::vec4(LensMiddle(picture.Clipped), 0.0f, 0.0f);
				lensed.Texel = glm::vec4(1.0f / float(all.Width), 1.0f / float(all.Height), 0.0f, 0.0f);
				lensed.Sky = glm::vec4(environment.IsValid() ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
				lensed.Ambient = glm::vec4(
					WORMHOLE_AMBIENT_GAIN,
					WORMHOLE_AMBIENT_REACH,
					picture.Kind,
					parallax ? WORMHOLE_PARALLAX_REACH : 0.0f
				);
				aimLens(lensed, ball.Plan, ball.Mouth, {picture.Eye.x, picture.Eye.y, picture.Eye.z});
				showCubes(images, ball.Plan, ball.Mouth);
				for (const size_t cube : {size_t(2), size_t(3)})
					if (images[cube].texture == target) images[cube].texture = before;
				const SDL_GPUViewport viewport{
					float(all.X), float(all.Y), float(all.Width), float(all.Height), 0, 1
				};
				SDL_SetGPUViewport(into, &viewport);
				SDL_SetGPUScissor(into, &ball.Pixels);
				SDL_BindGPUFragmentSamplers(into, 0, images.data(), uint32_t(images.size()));
				SDL_PushGPUFragmentUniformData(Live.Command, 0, &lensed, sizeof(lensed));
				SDL_DrawGPUPrimitives(into, 3, 1, 0, 0);
			}
			SDL_EndGPURenderPass(into);
			State->ActivePipeline = {};
			return true;
		};

		// Every planned mouth's light, for the cubes captured this frame, once
		// every cube is in, and for what flat doorways show.
		std::array<MouthLight, MAX_LIVE_WORMHOLE_PAIRS * 2> lights{};
		size_t lightCount = 0;
		if (State->WormholeAmbientPipeline) {
			ENGINE_PROFILE_CAT("wormhole.cube-light", core::ProfileCategory::Portals);
			for (size_t index = 0; index < planned; ++index) {
				if (pictured[index]) continue;
				const scene::WormholeState &pair = pairs[plans[index].Pair];
				const wormhole::WormholeShape shape = LibraryShape(pair);
				const double lens = EffectiveLensRadius(pair, shape);
				for (size_t mouth = 0; mouth < 2; ++mouth)
					lights[lightCount++] = {
						mouth == 0 ? pair.EntityA : pair.EntityB,
						plans[index].Pair,
						mouth == 0 ? pair.FrameA : pair.FrameB,
						shape,
						lens,
						mouth == 1,
						cubes[index][1 - mouth]
					};
			}
			if (capturedCount != 0) EnterNamedPass(CUBE_PASS);
			for (size_t index = 0; index < capturedCount; ++index)
				if (!LightCube(
						Live.Command,
						State->Graphics,
						State->WormholeAmbientPipeline,
						resources,
						State->SurfaceSampler,
						*captured[index],
						capturedFaces[index],
						std::span<const MouthLight>(lights.data(), lightCount),
						farPlane
					))
					return false;
		}
		// Then the balls beside each, or an eye in a throat sees them only from the frame on in which
		// it is out. They stay out of the mips, which are light.
		for (size_t index = 0; index < capturedCount; ++index) {
			WormholeCube &cube = *captured[index];
			if (cube.LightOnly || !cube.HasDepth || exitOutput || stepOutput) continue;
			EnterNamedPass(CUBE_PASS);
			const core::Vector3 &from = cube.Frame.Position;
			const auto side = int32_t(cube.Face);
			std::array<BallPicture, CUBE_FACES> faces;
			for (size_t face = 0; face < CUBE_FACES; ++face) {
				const PixelRect pixels{int32_t(face) * side, 0, side, side};
				const glm::mat4 camera =
					CubeFaceViewProjection(cube.Frame, CubeFace(face), CUBE_NEAR, farPlane);
				faces[face] = {
					.ViewProjection = camera,
					.Clipped = camera,
					.Eye = {from.X, from.Y, from.Z},
					.Forward = glm::mat3_cast(cube.Frame.Rotation()) * FaceBasis(CubeFace(face)).Forward,
					.Viewport = pixels,
					.Shown = pixels,
					.Kind = float(face + 1),
				};
			}
			if (!drawBalls(cube.Colour, cube.Depth, faces, &cube, [&] {
					return CopyCube(Live.Command, resources, cube);
				}))
				return false;
		}

		// The eye's own throat, when it is a rider: that pair draws once, full
		// screen, marching from the eye's surface point.
		const scene::WormholeEyeState &eyeState = Prepared.CurrentLighting.WormholeEye;
		// A flat doorway is a hole from inside its throat as well.
		const bool eyeRiding = eyeState.Inside && eyeState.Pair < pairCount && [&] {
			for (size_t index = 0; index < live; ++index)
				if (plans[index].Pair == eyeState.Pair) return !flat[index];
			return true;
		}();

		const bool ridesBall = eyeRiding && !exitOutput && !stepOutput &&
							   pairs[eyeState.Pair].Shape == scene::WormholeShape::Sphere;
		// Farthest mouth first, so a nearer mouth's draw lands on top.
		std::array<MouthDraw, MAX_LIVE_WORMHOLE_PAIRS * 2> draws{};
		size_t drawCount = 0;
		const glm::vec4 lookedOut = Input.Source ? Input.Source->DoorwayPlane : glm::vec4(0.0f);
		for (size_t index = 0; index < live; ++index) {
			const scene::WormholeState &pair = pairs[plans[index].Pair];
			for (size_t mouth = 0; mouth < 2; ++mouth) {
				const MouthFootprint &footprint = plans[index].Mouths[mouth];
				const core::CFrame &placed = mouth == 0 ? pair.FrameA : pair.FrameB;
				// A stand-in is a place in another world: nothing opens there here.
				if (pictured[index] && pair.RemoteSide == mouth) continue;
				// The mouth the eye is riding out of is drawn for itself.
				if (ridesBall && plans[index].Pair == eyeState.Pair && footprint.EyeInside) continue;
				if (footprint.Visible && StandsPast(lookedOut, placed.Position))
					draws[drawCount++] = {&plans[index], mouth, footprint.Distance};
			}
		}
		std::sort(
			draws.begin(),
			draws.begin() + std::min(drawCount, draws.size()),
			[](const MouthDraw &left, const MouthDraw &right) { return left.Distance > right.Distance; }
		);

		// The bodies beside each drawn mouth's partner, from the eye through
		// the doorway, lit where they stand and seen from the eye's place
		// beyond the partner; then the blended rows beside it, far to near
		// from that place, over them. The layer is premultiplied with its
		// coverage in alpha, so the lens shows the cube behind what is not
		// opaque.
		std::array<SDL_GPUTexture *, MAX_LIVE_WORMHOLE_PAIRS * 2> bodyLayers{};
		if (resources.Bodies.size() < drawCount) resources.Bodies.resize(drawCount);
		for (size_t index = 0; index < drawCount; ++index) {
			const MouthDraw &draw = draws[index];
			const size_t planIndex = size_t(draw.Plan - plans.data());
			const size_t partner = 1 - draw.Mouth;
			if (flat[planIndex] || !doorwayRowsOf(planIndex, partner)) continue;
			ENGINE_PROFILE_CAT("wormhole.body-layer", core::ProfileCategory::Portals);
			WormholeLayer &layer = resources.Bodies[index];
			if (!EnsureLayer(resources, layer, output.Width, output.Height, State->DepthFormat)) return false;
			const scene::WormholeState &pair = pairs[draw.Plan->Pair];
			const glm::vec4 beyond = ThroughDoorway(pair, draw.Mouth) * glm::vec4(eye.X, eye.Y, eye.Z, 1.0f);
			const BorrowedSun sun(*State, FarSideSun, sunAbout(planIndex, partner));
			EnterNamedPass(FAR_PASS);
			const PictureFrom from(
				*State, Prepared.CurrentLighting, (partner == 0 ? pair.FrameA : pair.FrameB).Position
			);
			const SDL_GPUViewport whole{0, 0, float(output.Width), float(output.Height), 0, 1};
			const SDL_FColor clear{0.0f, 0.0f, 0.0f, 0.0f};
			SDL_GPURenderPass *pass = OpenScenePass(
				layer.Colour,
				layer.Depth,
				PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, State->DepthFormat),
				true,
				&whole,
				Prepared.SceneLights,
				&clear,
				WorldColourTarget::Hdr,
				false
			);
			if (!pass) return false;
			const glm::mat4 view = Prepared.Matrices.ViewProjection * ThroughDoorway(pair, partner);
			const auto through = FrameUniforms::OfScene(view, PictureSun());
			SDL_PushGPUVertexUniformData(Live.Command, 0, &through, sizeof(through));
			const std::vector<uint8_t> &marked = doorway[planIndex][partner];
			const LightingUniforms lighting = LightingAt({.Position = {beyond.x, beyond.y, beyond.z}}, 0, 1);
			State->SecondarySlotMask = marked;
			DrawWorldInto(pass, lighting, 0);
			State->SecondarySlotMask = {};
			if (!OrderCaptureTransparency(
					State->SceneInstances,
					State->SceneOrder,
					uint32_t(Prepared.SceneOpaque),
					Prepared.SceneTransparent,
					{beyond.x, beyond.y, beyond.z},
					blendOrder
				))
				return false;
			// A ray out of the partner leaves on the side away from the eye's
			// place, so a blended row wholly on the eye's side is never seen.
			const core::CFrame &partnerFrame = partner == 0 ? pair.FrameA : pair.FrameB;
			const glm::vec3 partnerCentre{
				partnerFrame.Position.X, partnerFrame.Position.Y, partnerFrame.Position.Z
			};
			const glm::vec3 partnerAxis =
				glm::mat3_cast(partnerFrame.Rotation()) * glm::vec3(0.0f, 0.0f, 1.0f);
			const float eyeSide =
				glm::dot(glm::vec3(beyond) - partnerCentre, partnerAxis) < 0.0f ? -1.0f : 1.0f;
			std::erase_if(blendOrder, [&](const CaptureBlendSlot &slot) {
				if (slot.Slot >= marked.size() || marked[slot.Slot] == 0) return true;
				const scene::DrawInstance &row = State->SceneInstances[slot.Source];
				const glm::vec3 centre{row.Frame.Position.X, row.Frame.Position.Y, row.Frame.Position.Z};
				const float radius =
					glm::length(glm::vec3(row.HalfExtent.X, row.HalfExtent.Y, row.HalfExtent.Z));
				return eyeSide * glm::dot(centre - partnerCentre, partnerAxis) > radius;
			});
			KeepSeen(State->SceneInstances, CaptureSight::Of(view, output.Width, output.Height), blendOrder);
			SignPicture sign;
			const core::CFrame &looked = draw.Mouth == 0 ? pair.FrameA : pair.FrameB;
			sign.Camera =
				(partner == 0 ? pair.FrameA : pair.FrameB) * (looked.Inverse() * Input.VisibilityCameraFrame);
			sign.Whole = sign.Area = {0, 0, int(output.Width), int(output.Height)};
			if (signs)
				sign.Takes = [bodies = doorwayParts(planIndex, partner)](const core::Vector3 &middle, float) {
					return SignOver(bodies, middle);
				};
			drawBlended(pass, through, lighting, view, {beyond.x, beyond.y, beyond.z}, glm::uvec2(0), &sign);
			SDL_EndGPURenderPass(pass);
			State->ActivePipeline = {};
			bodyLayers[index] = layer.Colour;
		}

		// The billboards seen through each drawn ball, where the lens puts them.
		std::array<bool, MAX_LIVE_WORMHOLE_PAIRS * 2> signLayers{};
		for (size_t index = 0; index < drawCount; ++index) {
			const MouthDraw &draw = draws[index];
			const size_t planIndex = size_t(draw.Plan - plans.data());
			if (!signsInBall(planIndex)) continue;
			ENGINE_PROFILE_CAT("wormhole.signs", core::ProfileCategory::Portals);
			const scene::WormholeState &pair = pairs[draw.Plan->Pair];
			const BallLook look = LookIntoBall(
				pair,
				draw.Mouth,
				*tables[planIndex]->Table,
				eye,
				float(output.Height) * 0.5f * Prepared.Matrices.Projection[1][1]
			);
			const PixelRect &lens = draw.Plan->Mouths[draw.Mouth].Rect;
			SignPicture sign{
				Input.VisibilityCameraFrame,
				{0, 0, int(output.Width), int(output.Height)},
				{lens.X, lens.Y, lens.Width, lens.Height},
				InterfaceAround{
					.Up = Input.VisibilityCameraFrame.UpVector(), .Zoom = Prepared.Matrices.Projection[1][1]
				},
				{}
			};
			// The far side's own balls are in the cube without their depth, so those before a sign there
			// are looked for here.
			std::vector<MouthInWay> beside = MouthsInWay(pairs);
			std::erase_if(beside, [&](const MouthInWay &mouth) {
				return !mouth.Ball || (mouth.Pair == draw.Plan->Pair && mouth.Side != draw.Mouth);
			});
			const core::Vector3 &far = (draw.Mouth == 0 ? pair.FrameB : pair.FrameA).Position;
			bool any = false;
			sign.Images = [&](const core::Vector3 &at, float reach) -> std::optional<BillboardImage> {
				if (SignOver(riderParts, at)) return std::nullopt;
				if (std::ranges::any_of(beside, [&](const MouthInWay &ball) {
						return HiddenByBall(ball, far, at).value_or(false);
					}))
					return std::nullopt;
				const std::optional<BillboardImage> image = SignThroughBall(look, at, reach);
				any |= image.has_value();
				return image;
			};
			WormholeLayer &layer = resources.Bodies[index];
			if (!EnsureLayer(resources, layer, output.Width, output.Height, State->DepthFormat)) return false;
			EnterNamedPass(FAR_PASS);
			const SDL_GPUViewport whole{0, 0, float(output.Width), float(output.Height), 0, 1};
			const SDL_FColor clear{0.0f, 0.0f, 0.0f, 0.0f};
			SDL_GPURenderPass *pass = OpenScenePass(
				layer.Colour,
				layer.Depth,
				PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, State->DepthFormat),
				true,
				&whole,
				Prepared.SceneLights,
				&clear,
				WorldColourTarget::Hdr,
				true
			);
			if (!pass) return false;
			const TargetFormats formats = State->ActiveFormats;
			for (const bool onTop : {false, true})
				drawSigns(pass, Prepared.Matrices.ViewProjection, sign, formats, onTop);
			SDL_EndGPURenderPass(pass);
			State->ActivePipeline = {};
			bodyLayers[index] = layer.Colour;
			signLayers[index] = any;
		}

		WormholeUniforms uniforms;
		uniforms.InverseViewProjection = Prepared.LensPassData.InverseViewProjection;
		uniforms.Eye = Prepared.LensPassData.Eye;
		uniforms.CameraDepth = Prepared.LensPassData.CameraDepth;
		uniforms.Lens = glm::vec4(LensMiddle(Prepared.OutputMatrices.ViewProjection), 0.0f, 0.0f);
		uniforms.Mode = glm::vec4(0.0f, 0.0f, 0.0f, exitOutput ? 1.0f : (stepOutput ? 2.0f : 0.0f));
		uniforms.Texel = glm::vec4(1.0f / float(output.Width), 1.0f / float(output.Height), 0.0f, 0.0f);
		static_assert(std::tuple_size_v<decltype(State->WormholeRiderSpheres)> == MAX_WORMHOLE_RIDER_SPHERES);
		const size_t sphereCount = std::min(State->WormholeRiderSphereCount, MAX_WORMHOLE_RIDER_SPHERES);
		for (size_t index = 0; index < sphereCount; ++index)
			uniforms.Riders[index] = State->WormholeRiderSpheres[index];
		uniforms.RiderCount = glm::vec4(float(sphereCount), 0.0f, 0.0f, 0.0f);
		// Draws the world past a flat doorway's partner into `layer`, from the
		// eye, over the opening's pixels: everything beyond the partner's
		// plane, far blended rows first, lit by the mouths. Then, over it, the
		// limbs of a character on its way out that are still behind the plane.
		//
		// Where rays saw that world `rays` draws what they found, which takes its place. They go
		// by those limbs and by what floats there, so those are drawn over it. `drawn` is false
		// when there are none, and the layer holds nothing.
		const auto drawFarWorld = [&](size_t planIndex,
									  size_t mouth,
									  const DoorwayView &view,
									  const std::function<void(SDL_GPURenderPass *)> &rays,
									  bool &drawn) {
			ENGINE_PROFILE_CAT("wormhole.far-world", core::ProfileCategory::Portals);
			WormholeLayer &layer = resources.FarWorld;
			if (!EnsureLayer(resources, layer, output.Width, output.Height, State->DepthFormat)) return false;
			const BorrowedSun sun(*State, FarSideSun, sunAbout(planIndex, 1 - mouth));
			EnterNamedPass(FAR_PASS);
			const scene::WormholeState &joined = pairs[plans[planIndex].Pair];
			const PictureFrom from(
				*State, Prepared.CurrentLighting, (mouth == 0 ? joined.FrameB : joined.FrameA).Position
			);
			const uint64_t whose =
				PictureOwner(core::Name("wormholes.far"), mouth == 0 ? joined.EntityB : joined.EntityA);
			static thread_local std::vector<uint8_t> trailing;
			const bool partnerRows = doorwayRowsOf(planIndex, 1 - mouth);
			trailing = doorway[planIndex][1 - mouth];
			const bool trails =
				partnerRows &&
				KeepTrailingLimbs(State->SceneInstances, State->SceneOrder, view.Plane, trailing) != 0;
			// Rays go by signs as they do by particles.
			const InterfaceSight signSight{view.Clipped, view.Camera, output.Height};
			const bool floating = Prepared.ParticleCount > 0 || Prepared.RibbonCount > 0 ||
								  (rays && signs && Input.GameInterfaceHook->WorldContent(&signSight) != 0);
			drawn = !rays || trails || floating;
			if (!drawn) return true;

			// What is small is so in the whole picture, of which the opening is a part.
			CaptureSight sight = CaptureSight::Of(view.ViewProjection, output.Width, output.Height);
			sight.Frustum = graph::Frustum::FromViewProjection(view.Opening);
			sight.Frustum.Planes[graph::Frustum::Near] = {
				.Normal = {view.Plane.x, view.Plane.y, view.Plane.z}, .Distance = view.Plane.w
			};
			if (cullWorld())
				CullCaptureSlots(worldBounds, sight, worldMask);
			else
				worldMask.assign(Prepared.SceneReflected, 1);
			if (trails)
				for (size_t slot = 0; slot < worldMask.size() && slot < trailing.size(); ++slot)
					if (trailing[slot] != 0) worldMask[slot] = 0;

			const core::Vector3 beyond{view.Eye.x, view.Eye.y, view.Eye.z};
			const LightingUniforms lighting = LightingAt({.Position = beyond}, 0, 1);
			const SDL_GPUViewport whole{0, 0, float(output.Width), float(output.Height), 0, 1};
			const SDL_Rect opening{view.Rect.X, view.Rect.Y, view.Rect.Width, view.Rect.Height};
			SignPicture sign;
			sign.Camera = view.Camera;
			sign.Whole = {0, 0, int(output.Width), int(output.Height)};
			sign.Area = opening;
			if (!riderParts.empty())
				sign.Takes = [&](const core::Vector3 &middle, float) {
					return !SignOver(riderParts, middle);
				};
			// One pass over the layer: the opaque slots in `mask`, which loses those
			// an impostor stands for, then the blended rows `blends` keeps, far to near.
			const auto draw = [&](const glm::mat4 &viewProjection,
								  std::vector<uint8_t> &mask,
								  bool over,
								  const auto &blends) {
				if (!OrderCaptureTransparency(
						State->SceneInstances,
						State->SceneOrder,
						uint32_t(Prepared.SceneOpaque),
						Prepared.SceneTransparent,
						beyond,
						blendOrder
					))
					return false;
				std::erase_if(blendOrder, [&](const CaptureBlendSlot &slot) { return !blends(slot); });
				// Alpha 0 where nothing is drawn: the sky shows there.
				const SDL_FColor clear{0.0f, 0.0f, 0.0f, 0.0f};
				if (!over) {
					const PartPictureLook look = PartPictureLookOf(
						viewProjection, beyond, Prepared.Matrices.Projection[1][1], output.Height, mask
					);
					PreparePartPictures(std::span(&look, 1));
					HidePartPicture(0, mask);
				}
				if (!over && !Input.Source->Foliage.empty()) {
					const FoliageLook look = FoliagePictureLook(
						viewProjection, beyond, Prepared.Matrices.Projection[1][1], output.Height
					);
					PrepareFoliagePictures(whose, std::span(&look, 1));
				}
				if (!over && Input.Source->Terrain != nullptr) {
					const TerrainLook look = TerrainPictureLook(
						viewProjection, beyond, Prepared.Matrices.Projection[1][1], output.Height
					);
					PrepareTerrainPictures(whose, std::span(&look, 1));
				}
				const auto camera = FrameUniforms::OfScene(viewProjection, PictureSun());
				const auto open = [&](bool keepColour, bool keepDepth) {
					SDL_GPURenderPass *const opened = OpenScenePass(
						layer.Colour,
						layer.Depth,
						PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, State->DepthFormat),
						false,
						&whole,
						Prepared.SceneLights,
						&clear,
						WorldColourTarget::Hdr,
						!over,
						keepColour,
						keepDepth
					);
					if (!opened) return opened;
					SDL_SetGPUScissor(opened, &opening);
					SDL_PushGPUVertexUniformData(Live.Command, 0, &camera, sizeof(camera));
					return opened;
				};
				SDL_GPURenderPass *pass = open(over, false);
				if (!pass) return false;
				State->SecondarySlotMask = mask;
				DrawWorldInto(pass, lighting, 0);
				State->SecondarySlotMask = {};
				if (!over) {
					DrawTerrainPicture(pass, 0, lighting, camera, viewProjection);
					DrawFoliagePicture(pass, 0, lighting, camera, viewProjection);
					DrawPartPicture(pass, 0, lighting, camera, viewProjection);
					// Water mirrors what stands before it, as it does once the eye is through.
					PictureBefore before;
					const bool mirrors = MirrorsInWaterPicture(viewProjection, beyond);
					if (mirrors) {
						SDL_EndGPURenderPass(pass);
						if (!KeepUnlit(Live.Command, resources, layer, view.Rect) || !KeepPixels(
																						 Live.Command,
																						 resources,
																						 layer,
																						 view.Rect,
																						 layer.Depth,
																						 State->DepthFormat,
																						 layer.Stood
																					 ))
							return false;
						const glm::vec2 layerSize(layer.Width, layer.Height), low(view.Rect.X, view.Rect.Y);
						before = {
							layer.Unlit,
							layer.Stood,
							{(low + 0.5f) / layerSize,
							 (low + glm::vec2(view.Rect.Width, view.Rect.Height) - 0.5f) / layerSize}
						};
						pass = open(true, true);
						if (!pass) return false;
					}
					DrawWaterPicture(
						pass,
						camera,
						viewProjection,
						lighting,
						environment,
						output.Height,
						0,
						mirrors ? &before : nullptr
					);
				}
				const glm::uvec2 size = over ? glm::uvec2(0) : glm::uvec2(output.Width, output.Height);
				drawBlended(pass, camera, lighting, viewProjection, beyond, size, over ? nullptr : &sign);
				SDL_EndGPURenderPass(pass);
				State->ActivePipeline = {};
				return true;
			};
			const auto trailsIn = [&](const CaptureBlendSlot &slot) {
				return trails && slot.Slot < trailing.size() && trailing[slot.Slot] != 0;
			};
			// What floats there needs the depth of what stands there.
			if ((!rays || floating) &&
				!draw(view.Clipped, worldMask, false, [&](const CaptureBlendSlot &slot) {
					return !trailsIn(slot) && sight.Sees(State->SceneInstances[slot.Source]);
				}))
				return false;
			if (rays) {
				SDL_GPUColorTargetInfo over{};
				over.texture = layer.Colour;
				over.load_op = floating ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR;
				over.store_op = SDL_GPU_STOREOP_STORE;
				SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &over, 1, nullptr);
				if (!pass) return false;
				SDL_SetGPUViewport(pass, &whole);
				rays(pass);
				SDL_EndGPURenderPass(pass);
				State->ActivePipeline = {};
			}
			if (rays && floating) {
				SDL_GPURenderPass *pass = OpenScenePass(
					layer.Colour,
					layer.Depth,
					PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, State->DepthFormat),
					false,
					&whole,
					Prepared.SceneLights,
					nullptr,
					WorldColourTarget::Hdr,
					false,
					true,
					true
				);
				if (!pass) return false;
				SDL_SetGPUScissor(pass, &opening);
				const TargetFormats formats = State->ActiveFormats;
				if (signs) drawSigns(pass, view.Clipped, sign, formats, false);
				drawFloating(pass, view.Clipped, beyond);
				if (signs) drawSigns(pass, view.Clipped, sign, formats, true);
				SDL_EndGPURenderPass(pass);
				State->ActivePipeline = {};
			}
			if (!rays && lightCount != 0 &&
				!LightFarWorld(
					Live.Command,
					State->Graphics,
					State->WormholeAmbientPipeline,
					resources,
					State->SurfaceSampler,
					layer,
					view,
					std::span<const MouthLight>(lights.data(), lightCount)
				))
				return false;
			return !trails || draw(view.ViewProjection, trailing, true, trailsIn);
		};

		EnterNamedPass(context.Name);
		ENGINE_PROFILE_CAT("wormhole.lens", core::ProfileCategory::Portals);
		SDL_GPUColorTargetInfo colour{};
		colour.texture = output.Texture;
		colour.load_op = SDL_GPU_LOADOP_DONT_CARE;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		colour.cycle = true;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
		if (!pass) return false;
		State->Graphics.Bind(pass, State->WormholePipeline, PackTargetFormats(output.Format));
		const SDL_GPUViewport viewportRect{0, 0, float(output.Width), float(output.Height), 0, 1};
		SDL_SetGPUViewport(pass, &viewportRect);
		const SDL_Rect whole{0, 0, int(output.Width), int(output.Height)};
		SDL_SetGPUScissor(pass, &whole);
		SDL_GPUTexture *fallback = State->FallbackTexture;
		// Rays that lit this picture know of glass before a mouth, which the depth leaves out,
		// and have brought the light that mouths let through.
		const bool traced = Live.LightTraced && Prepared.Temporal != nullptr;
		SDL_GPUTexture *const nearest = traced && Prepared.Temporal->GlassDepth != nullptr
											? Prepared.Temporal->GlassDepth
											: depth.Texture;
		const uint32_t doorsLit = traced ? Prepared.Temporal->DoorsLit : 0;
		const auto doorways = traced ? Prepared.Temporal->Doorways : TemporalView::TracedDoorways{};
		const auto seen = [&](SDL_GPUTexture *image) { return image != nullptr ? image : fallback; };
		LensImages bindings = lensImages(input.Texture, nearest);
		uniforms.Sky = glm::vec4(environment.IsValid() ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
		uniforms.Ambient = glm::vec4(
			WORMHOLE_AMBIENT_GAIN, WORMHOLE_AMBIENT_REACH, 0.0f, parallax ? WORMHOLE_PARALLAX_REACH : 0.0f
		);
		SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), uint32_t(bindings.size()));
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		// A marched draw: the exit pass over `lens` (the lens sphere's pixels)
		// at half resolution into the mouth's exit texture, unless the exits it
		// holds are the ones the pass would write, then the full-resolution
		// draw over it reading the exits. The output pass closes around the
		// exit pass and reopens keeping what is drawn. Without an exit texture
		// every pixel marches.
		const uint32_t gridWidth = (output.Width + 1) / 2;
		const uint32_t gridHeight = (output.Height + 1) / 2;
		const auto drawMarched = [&](const SDL_Rect &lens, uint64_t entity) {
			uniforms.Table = glm::vec4(0.0f);
			bindings[4].texture = fallback;
			// Every texel a full-resolution pixel of `lens` blends from.
			const int left = std::max(lens.x / 2 - 1, 0);
			const int top = std::max(lens.y / 2 - 1, 0);
			const int right = std::min((lens.x + lens.w + 1) / 2 + 1, int(gridWidth));
			const int bottom = std::min((lens.y + lens.h + 1) / 2 + 1, int(gridHeight));
			const SDL_Rect texels{left, top, std::max(right - left, 0), std::max(bottom - top, 0)};
			WormholeExits *exits =
				texels.w > 0 && texels.h > 0
					? EnsureExits(resources, Input.TargetSlot, entity, uint32_t(texels.w), uint32_t(texels.h))
					: nullptr;
			if (exits) {
				exits->UsedFrame = frame;
				// The exit pass's uniforms. Riders are read by the
				// full-resolution draw only, and change as bodies ride.
				WormholeUniforms key = uniforms;
				key.Mode.w = 3.0f;
				std::fill(std::begin(key.Riders), std::end(key.Riders), glm::vec4(0.0f));
				key.RiderCount = glm::vec4(0.0f);
				// Nor does it read a cube.
				key.OwnStand = key.OtherStand = glm::vec4(0.0f);
				const bool kept = exits->Reusable && exits->GridWidth == gridWidth &&
								  exits->GridHeight == gridHeight &&
								  SDL_RectsEqual(&exits->Texels, &texels) &&
								  std::memcmp(&exits->Key, &key, sizeof(key)) == 0;
				if (kept) {
					Count(RenderCounter::WormholeExitsKept, 1);
				} else {
					SDL_EndGPURenderPass(pass);
					SDL_GPUColorTargetInfo exitTarget{};
					exitTarget.texture = exits->Texture;
					exitTarget.load_op = SDL_GPU_LOADOP_DONT_CARE;
					exitTarget.store_op = SDL_GPU_STOREOP_STORE;
					pass = SDL_BeginGPURenderPass(Live.Command, &exitTarget, 1, nullptr);
					if (!pass) return false;
					State->Graphics.Bind(pass, State->WormholePipeline, State->WormholePipeline.Formats);
					// The whole grid's viewport, moved so its texel `texels.x`,
					// `texels.y` lands on the texture's first.
					const SDL_GPUViewport grid{
						-float(texels.x), -float(texels.y), float(gridWidth), float(gridHeight), 0, 1
					};
					SDL_SetGPUViewport(pass, &grid);
					const SDL_Rect written{0, 0, texels.w, texels.h};
					SDL_SetGPUScissor(pass, &written);
					SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), uint32_t(bindings.size()));
					SDL_PushGPUFragmentUniformData(Live.Command, 0, &key, sizeof(key));
					SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
					SDL_EndGPURenderPass(pass);
					exits->Key = key;
					exits->Texels = texels;
					exits->GridWidth = gridWidth;
					exits->GridHeight = gridHeight;
					// A cover makes the pass read the scene depth, which moves
					// with anything in the scene.
					exits->Reusable = key.CoverCount.x < 0.5f;

					colour.load_op = SDL_GPU_LOADOP_LOAD;
					colour.cycle = false;
					pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
					if (!pass) return false;
					State->Graphics.Bind(pass, State->WormholePipeline, PackTargetFormats(output.Format));
					SDL_SetGPUViewport(pass, &viewportRect);
				}
				uniforms.Table = glm::vec4(float(texels.x), float(texels.y), 1.0f, 0.0f);
				bindings[4].texture = exits->Texture;
			}
			SDL_SetGPUScissor(pass, &lens);
			SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), uint32_t(bindings.size()));
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
			SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
			return true;
		};
		// Closes the pass, and lets the draws after it read what is drawn by now in the lit frame's
		// place: an eye inside a ball sees the other mouths and their light where it sees the frame.
		const auto readDrawn = [&] {
			SDL_EndGPURenderPass(pass);
			WormholeLayer &layer = resources.Drawn;
			if (!EnsureLayer(resources, layer, output.Width, output.Height, State->DepthFormat)) return false;
			SDL_GPUBlitInfo blit{};
			blit.source.texture = output.Texture;
			blit.source.w = blit.destination.w = output.Width;
			blit.source.h = blit.destination.h = output.Height;
			blit.destination.texture = layer.Colour;
			blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
			blit.filter = SDL_GPU_FILTER_NEAREST;
			SDL_BlitGPUTexture(Live.Command, &blit);
			bindings[0].texture = layer.Colour;
			colour.load_op = SDL_GPU_LOADOP_LOAD;
			colour.cycle = false;
			pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
			if (!pass) return false;
			State->Graphics.Bind(pass, State->WormholePipeline, PackTargetFormats(output.Format));
			SDL_SetGPUViewport(pass, &viewportRect);
			return true;
		};
		// Draws the signs that wait for a mouth and come before the place `end` among the mouths, and
		// were not drawn yet. Between passes.
		size_t signsDrawn = 0;
		const auto signsWait = [&](size_t end) {
			const std::vector<uint8_t> &places = Live.SignsAtMouths->Waiting;
			return std::ranges::count(std::span(places).subspan(signsDrawn, end - signsDrawn), uint8_t(1)) !=
				   0;
		};
		const auto drawWaiting = [&](size_t end) {
			if (end <= signsDrawn || !signsWait(end)) return true;
			EnterNamedPass(context.Name);
			colour.load_op = SDL_GPU_LOADOP_LOAD;
			colour.cycle = false;
			const Impl::NamedTexture &sceneDepth =
				Prepared.Offscreen ? State->SlotAt(Input.TargetSlot).Depth : State->WindowDepth;
			SDL_GPUDepthStencilTargetInfo hidden = Live.DepthTarget;
			hidden.load_op = SDL_GPU_LOADOP_LOAD;
			hidden.store_op = SDL_GPU_STOREOP_STORE;
			hidden.cycle = false;
			SDL_GPUTextureFormat depthFormat = Live.DepthFormat;
			// The scene's depth is made in steps of size and may be of a smaller scene than this picture,
			// and what a pass draws into has to be of one size.
			if (sceneDepth.Width != output.Width || sceneDepth.Height != output.Height ||
				Prepared.SceneWidth != output.Width || Prepared.SceneHeight != output.Height) {
				if (!State->EnsureDepthFit(State->DepthFormat) ||
					!EnsureLayer(
						resources, resources.FarWorld, output.Width, output.Height, State->DepthFormat
					))
					return false;
				const SDL_GPUTextureSamplerBinding scene{sceneDepth.Texture, resources.Nearest};
				hidden.texture = resources.FarWorld.Depth;
				hidden.load_op = SDL_GPU_LOADOP_DONT_CARE;
				SDL_GPURenderPass *fit = SDL_BeginGPURenderPass(Live.Command, nullptr, 0, &hidden);
				if (!fit) return false;
				State->Graphics.Bind(fit, State->DepthFitPipeline, PackDepthFormat(State->DepthFormat));
				SDL_SetGPUViewport(fit, &viewportRect);
				SDL_BindGPUFragmentSamplers(fit, 0, &scene, 1);
				const glm::vec4 step(
					float(Prepared.SceneWidth) / float(output.Width),
					float(Prepared.SceneHeight) / float(output.Height),
					0.0f,
					0.0f
				);
				SDL_PushGPUFragmentUniformData(Live.Command, 0, &step, sizeof(step));
				SDL_DrawGPUPrimitives(fit, 3, 1, 0, 0);
				SDL_EndGPURenderPass(fit);
				hidden.load_op = SDL_GPU_LOADOP_LOAD;
				depthFormat = State->DepthFormat;
			}
			SDL_GPURenderPass *over = SDL_BeginGPURenderPass(Live.Command, &colour, 1, &hidden);
			if (!over) return false;
			SDL_SetGPUViewport(over, &viewportRect);
			SignPicture sign{
				Input.VisibilityCameraFrame, whole, whole, {}, [&](const core::Vector3 &middle, float reach) {
					const std::optional<size_t> place = placeOfSign(middle, reach);
					return place && *place >= signsDrawn && *place < end;
				}
			};
			const TargetFormats formats = PackTargetFormats(output.Format, depthFormat);
			for (const bool onTop : {false, true})
				drawSigns(over, Prepared.Matrices.ViewProjection, sign, formats, onTop);
			SDL_EndGPURenderPass(over);
			State->ActivePipeline = {};
			signsDrawn = end;
			return true;
		};
		uint64_t lensPixels = 0;
		const auto eyeIn = [](const MouthDraw &draw) { return draw.Plan->Mouths[draw.Mouth].EyeInside; };
		// The lens spheres (xyz world centre, w radius) of the sphere mouths
		// drawn from `first` on into Covers: each writes its whole lens, so a
		// draw before it skips those pixels. A marched mouth or a flat doorway
		// leaves some of its rays to what is already drawn.
		const auto setCovers = [&](size_t first) {
			size_t covers = 0;
			for (size_t other = first; other < drawCount; ++other) {
				const scene::WormholeState &otherPair = pairs[draws[other].Plan->Pair];
				if (otherPair.Shape != scene::WormholeShape::Sphere) continue;
				// One the eye is in reads the frame with the mouths drawn before it. Of two such, the nearest
				// is all there is.
				if (eyeIn(draws[other]) && !eyeIn(draws[first - 1])) continue;
				const double radius = EffectiveLensRadius(otherPair, LibraryShape(otherPair));
				const core::Vector3 &centre =
					(draws[other].Mouth == 1 ? otherPair.FrameB : otherPair.FrameA).Position;
				uniforms.Covers[covers++] = glm::vec4(centre.X, centre.Y, centre.Z, float(radius));
			}
			uniforms.CoverCount = glm::vec4(float(covers), 0.0f, 0.0f, 0.0f);
		};
		// With the eye in a throat its full-screen draw covers every other
		// mouth. Out of a ball it reads the frame with them, out of another shape only that draw runs.
		if (eyeRiding && !ridesBall) drawCount = 0;
		// Every mouth's light on the scene, before any mouth is drawn over it: a
		// mouth then replaces the pixels it shows the far world on and leaves the
		// lit scene at the others, so no edge shows where one mouth's reach or
		// bounds end on ground another lights.
		if ((drawCount != 0 || ridesBall) && lightCount != 0 && !exitOutput && !stepOutput) {
			const PixelRect all{0, 0, int32_t(output.Width), int32_t(output.Height)};
			const LitPicture picture{
				.ViewProjection = Prepared.Matrices.ViewProjection,
				.Eye = {eye.X, eye.Y, eye.Z},
				.Forward = glm::vec3(uniforms.CameraDepth),
				.Viewport = all,
				.Lit = all,
				.Unlit = input.Texture,
				.Depth = depth.Texture,
			};
			State->Graphics.Bind(pass, State->WormholeAmbientPipeline, PackTargetFormats(output.Format));
			LightPicture(
				Live.Command,
				pass,
				resources,
				State->SurfaceSampler,
				picture,
				std::span<const MouthLight>(lights.data(), lightCount),
				[&](const MouthLight &light) { return (doorsLit >> light.Pair & 1u) == 0; }
			);
			State->Graphics.Bind(pass, State->WormholePipeline, PackTargetFormats(output.Format));
		}
		for (size_t index = 0; index < drawCount; ++index) {
			const MouthDraw &draw = draws[index];
			const size_t planIndex = size_t(draw.Plan - plans.data());
			const scene::WormholeState &pair = pairs[draw.Plan->Pair];
			if (waiting) {
				const std::vector<MouthInWay> &order = Live.SignsAtMouths->Mouths;
				const auto here = std::ranges::find_if(order, [&](const MouthInWay &mouth) {
					return mouth.Pair == draw.Plan->Pair && mouth.Side == draw.Mouth;
				});
				const size_t end = here == order.end() ? 0 : size_t(here - order.begin()) + 1;
				if (end > signsDrawn && signsWait(end)) {
					SDL_EndGPURenderPass(pass);
					if (!drawWaiting(end)) return false;
					pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
					if (!pass) return false;
					State->Graphics.Bind(pass, State->WormholePipeline, PackTargetFormats(output.Format));
					SDL_SetGPUViewport(pass, &viewportRect);
				}
			}
			const bool sideB = draw.Mouth == 1;
			const WormholeTable *table = tables[planIndex];
			aimLens(uniforms, planIndex, draw.Mouth, eye);
			showCubes(bindings, planIndex, draw.Mouth);
			bindings[8].texture = bodyLayers[index] ? bodyLayers[index] : fallback;
			bindings[9].texture = signLayers[index] ? resources.Bodies[index].Depth : fallback;
			uniforms.RiderCount.y = signLayers[index] ? 2.0f : (bodyLayers[index] ? 1.0f : 0.0f);
			const PixelRect &lensRect = draw.Plan->Mouths[draw.Mouth].Rect;
			const SDL_Rect lensScissor{lensRect.X, lensRect.Y, lensRect.Width, lensRect.Height};
			// The sphere mouths drawn after this one replace what their lenses cover.
			setCovers(index + 1);
			if (flat[planIndex]) {
				const DoorwayView view = ViewThroughDoorway(
					pair,
					draw.Mouth,
					Input.CameraFrame,
					Prepared.Matrices.Projection,
					output.Width,
					output.Height
				);
				if (view.Rect.Width <= 0) continue;
				// Draws the opening into a picture of the view's size.
				const auto drawOpening = [&](SDL_GPURenderPass *into,
											 SDL_GPUTextureFormat format,
											 SDL_GPUTexture *shown,
											 SDL_GPUSampler *sampler) {
					const SDL_Rect opening{view.Rect.X, view.Rect.Y, view.Rect.Width, view.Rect.Height};
					SDL_SetGPUScissor(into, &opening);
					State->Graphics.Bind(into, State->WormholeDoorwayPipeline, PackTargetFormats(format));
					const std::array images{
						bindings[1],
						SDL_GPUTextureSamplerBinding{shown, sampler},
						bindings[5],
						SDL_GPUTextureSamplerBinding{seen(doorways.Light), resources.Nearest},
						SDL_GPUTextureSamplerBinding{seen(doorways.Guide), resources.Nearest},
						SDL_GPUTextureSamplerBinding{seen(doorways.Plain), resources.Nearest},
						SDL_GPUTextureSamplerBinding{seen(doorways.Moments), resources.Nearest},
					};
					SDL_BindGPUFragmentSamplers(into, 0, images.data(), uint32_t(images.size()));
					SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
					SDL_DrawGPUPrimitives(into, 3, 1, 0, 0);
				};
				// Looking into another world: its picture, or a closed door. The
				// stand-in looks back into this one, which is here to draw.
				SDL_GPUTexture *farWorld = nullptr;
				SDL_GPUSampler *farSampler = State->SurfaceSampler;
				if (pair.RemoteSide == 1 - draw.Mouth) {
					const DoorwayPicture *picture = pictureOf(pair, draw.Mouth);
					farWorld = picture ? State->DoorwayTexture(picture->Image) : nullptr;
					if (!farWorld) {
						uniforms.Picture.x = 3.0f;
						uniforms.PictureRect =
							glm::vec4(State->FogColour.r, State->FogColour.g, State->FogColour.b, 0.0f);
						farWorld = fallback;
						Count(RenderCounter::WormholeClosedDoors, 1);
					} else if (picture->EyeSlot == Input.TargetSlot) {
						uniforms.Picture.x = 1.0f;
						uniforms.PictureRect = glm::vec4(picture->Scale, picture->Offset);
					} else {
						uniforms.Picture.x = 2.0f;
						uniforms.PictureFromWorld = picture->FromWorld;
					}
				} else {
					// Rays that lit the picture went through this doorway too, and what they saw has
					// all the light there is, not only what falls on things straight.
					const bool rays = doorways.Scale != 0 && (doorways.Pairs >> draw.Plan->Pair & 1u) != 0;
					if (rays) {
						const glm::vec4 &fog = Prepared.Uniforms.Fog;
						uniforms.Picture.x = 4.0f;
						uniforms.PictureRect =
							glm::vec4(float(doorways.Scale), Input.Source->SeenFrom().Back, fog.x, fog.y);
						uniforms.TracedFog = Prepared.Uniforms.FogColour;
					}
					const auto lay = [&](SDL_GPURenderPass *over) {
						drawOpening(over, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, fallback, farSampler);
					};
					bool drawn = false;
					// The output pass closes around the layer's, as for an exit pass.
					SDL_EndGPURenderPass(pass);
					if (!drawFarWorld(
							planIndex,
							draw.Mouth,
							view,
							rays ? std::function<void(SDL_GPURenderPass *)>(lay) : nullptr,
							drawn
						))
						return false;
					// Rays have seen the balls themselves.
					if (drawn && !rays) {
						WormholeLayer &layer = resources.FarWorld;
						const BallPicture beyond = PictureOf(view, output.Width, output.Height);
						const auto copy = [&]() -> SDL_GPUTexture * {
							return KeepUnlit(Live.Command, resources, layer, view.Rect) ? layer.Unlit
																						: nullptr;
						};
						if (!drawBalls(layer.Colour, layer.Depth, std::span(&beyond, 1), nullptr, copy))
							return false;
					}
					EnterNamedPass(context.Name);
					colour.load_op = SDL_GPU_LOADOP_LOAD;
					colour.cycle = false;
					pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
					if (!pass) return false;
					SDL_SetGPUViewport(pass, &viewportRect);
					farWorld = drawn ? resources.FarWorld.Colour : fallback;
					farSampler = resources.Nearest;
					if (drawn) uniforms.Picture.x = 0.0f;
				}
				drawOpening(pass, output.Format, farWorld, farSampler);
				uniforms.Picture = uniforms.TracedFog = glm::vec4(0.0f);
				State->Graphics.Bind(pass, State->WormholePipeline, PackTargetFormats(output.Format));
				lensPixels += uint64_t(view.Rect.Width) * uint64_t(view.Rect.Height);
				continue;
			}
			if (table) {
				if (eyeIn(draw) && !readDrawn()) return false;
				SDL_SetGPUScissor(pass, &lensScissor);
				SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), uint32_t(bindings.size()));
				SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
				SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
			} else if (!drawMarched(lensScissor, sideB ? pair.EntityB : pair.EntityA)) {
				return false;
			}
			lensPixels += uint64_t(lensRect.Width) * uint64_t(lensRect.Height);
		}
		if (ridesBall && !readDrawn()) return false;
		if (eyeRiding) {
			for (size_t planIndex = 0; planIndex < live; ++planIndex) {
				if (plans[planIndex].Pair != eyeState.Pair) continue;
				const scene::WormholeState &pair = pairs[eyeState.Pair];
				const wormhole::WormholeShape shape = LibraryShape(pair);
				FillShapeUniforms(uniforms, shape, EffectiveLensRadius(pair, shape), false);
				uniforms.Mode.z = 3.0f;
				uniforms.RiderCount.y = 0.0f;
				bindings[8].texture = bindings[9].texture = fallback;
				uniforms.CoverCount = glm::vec4(0.0f);
				uniforms.Bounds = glm::vec4(uniforms.Bounds.x, 0.0f, 0.0f, 0.0f);
				uniforms.EyeState = glm::vec4(
					eyeState.Position[0], eyeState.Position[1], eyeState.Position[2], eyeState.Position[3]
				);
				// World ray -> entry chart -> the rider axes on the surface.
				const bool entryB = eyeState.EntrySide == 1;
				glm::mat4 toChart(
					glm::mat3(WorldToChart(entryB ? pair.FrameB : pair.FrameA, entryB, shape.Kind))
				);
				uniforms.Texel.z = float(wormhole::ChartReflection(shape.Kind).X);
				toChart[3][3] = 0.0f;
				glm::mat4 axes(0.0f);
				for (int axis = 0; axis < 3; ++axis)
					axes[axis] = glm::vec4(
						eyeState.Axes[4 * axis],
						eyeState.Axes[4 * axis + 1],
						eyeState.Axes[4 * axis + 2],
						eyeState.Axes[4 * axis + 3]
					);
				uniforms.RayToSurface = axes * toChart;
				uniforms.OwnToWorld = CubeToWorld(pair, 0);
				uniforms.OtherToWorld = CubeToWorld(pair, 1);
				const WormholeCube *cubeA = cubes[planIndex][0];
				const WormholeCube *cubeB = cubes[planIndex][1];
				uniforms.OwnStand = standOf(cubeA);
				uniforms.OtherStand = standOf(cubeB);
				bindings[2].texture = cubeA ? cubeA->Colour : fallback;
				bindings[3].texture = cubeB ? cubeB->Colour : fallback;
				bindings[4].texture = fallback;
				bindings[6].texture = cubeA && cubeA->HasDepth ? cubeA->Depth : fallback;
				bindings[7].texture = cubeB && cubeB->HasDepth ? cubeB->Depth : fallback;
				uniforms.Parallax = glm::vec4(
					cubeA && cubeA->HasDepth ? 1.0f : 0.0f,
					cubeB && cubeB->HasDepth ? 1.0f : 0.0f,
					CUBE_NEAR,
					farPlane
				);
				if (!drawMarched(whole, pair.EntityA)) return false;
				++drawCount;
				lensPixels += uint64_t(output.Width) * uint64_t(output.Height);
			}
		}
		SDL_EndGPURenderPass(pass);
		if (!drawWaiting(waiting ? Live.SignsAtMouths->Mouths.size() + 1 : 0)) return false;
		Result.DrawCalls += static_cast<uint32_t>(1 + drawCount);

		Count(RenderCounter::WormholeMouths, drawCount);
		Count(RenderCounter::WormholeLensPixels, lensPixels);
		StageHistoryWrites(context, Live.Command);
		// An atlas that only a mouth or a doorway wants was asked for after the impostors'
		// own node, and has to be worked on in the frame that asks. It works once a frame.
		if (State->Impostors != nullptr && GraphEnabled(core::Name("impostors"))) {
			State->Impostors->Step(*State, Live.Command);
			State->ActivePipeline = {};
		}
		return true;
	}
}
