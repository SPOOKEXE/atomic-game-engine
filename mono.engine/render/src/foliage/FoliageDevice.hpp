#pragma once

// The plants of every `FoliageField` a renderer shows, on the device.
//
// Plants live in one buffer, a run a batch, and stay there while some view shows
// their batch. So do the tables over them: each view keeps the rows of its batches and
// of its species on the device. A field has a place of its own in every one of them and
// stays there, so one that arrives, changes or goes has its own rows sent and nobody
// else's. Each frame the device alone looks for what an eye sees:
//
//   cull       files the plants by species and level
//   arguments  gives each draw the count of its bucket
//   draw       one indirect draw a material run, in the foliage and shadow nodes
//
// A view's own eyes are the camera and the sun's maps. The pictures inside the view,
// mirrors and doorways, are eyes too: their node asks for them just before it draws them.
//
// **Room is made on the CPU, for wherever the eye looks.** An eye's buckets are sized from
// the levels a batch's box can reach by its distance, some metres more than it is, so the
// device never runs out and never reads a count back. That walk over the batches is made a
// field at a time, side by side, and again only for a field whose plants are others or whose
// levels the eye may have left. Turning about changes no table: a frame only asks which
// fields are in sight, for the draws they need.
// The sun's two wide maps are kept while nothing in them changes, which only the batches
// in their sight can tell, so for them the walk is exact and their plants are filed once.

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "SceneDepth.hpp"
#include "capture/PictureLighting.hpp"
#include "foliage/CrownFrame.hpp"
#include "foliage/FoliagePipelines.hpp"
#include "foliage/TrampleWindow.hpp"
#include "impostor/ImpostorLibrary.hpp"

#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <numbers>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::render {
	// The most plants on the device at once, 256 MiB of them.
	inline constexpr uint32_t MAXIMUM_RESIDENT_PLANTS = 1u << 23;
	// The most plants one frame uploads, 4 MiB of them. The rest follow in the next frames,
	// the nearest first, so a forest that appears whole costs several frames a little and none
	// a lot.
	inline constexpr uint32_t MAXIMUM_PLANTS_UPLOADED = 1u << 17;
	// How far from the eye plants cast into the sun's maps and widen its fit, in metres,
	// where rays shade what is further. Elsewhere `Lighting.ShadowDistance` says it.
	inline constexpr float FOLIAGE_SHADOW_REACH = 512.0f;
	// The smallest crown the map of crowns shows, as a radius in texels.
	inline constexpr float CROWN_LEAST = 0.5f;
	// Texels of the map one of the first copied level is across.
	inline constexpr uint32_t CROWN_ROWS_SKIP = 2;
	// Plants one group of `foliage-cull.comp` looks at.
	inline constexpr uint32_t FOLIAGE_CHUNK = 64;

	// Rows of `foliage-common.glsl`.
	//@{
	struct FoliageBatchRow {
		glm::vec4 Position{0.0f};
		glm::vec4 Rotation{0.0f, 0.0f, 0.0f, 1.0f};
		// First plant, count, species, and `Run::Serial`, which no shader reads.
		std::array<uint32_t, 4> Range{};
		// The box round the origins of its plants in the field's frame, with the scales of the
		// smallest and the largest.
		glm::vec4 Low{0.0f}, High{0.0f};
	};
	static_assert(sizeof(FoliageBatchRow) == 80);

	struct FoliageSpeciesRow {
		glm::vec4 Centre{0.0f};
		glm::vec4 Starts{0.0f};
		glm::vec4 Shape{0.0f};
		glm::vec4 Wind{0.0f};
		std::array<uint32_t, 4> Levels{};
		glm::vec4 Crown{0.0f};
		glm::vec4 Shrink{1.0f, 1.0f, 1.0f, 0.0f};
	};
	static_assert(sizeof(FoliageSpeciesRow) == 112);
	//@}

	// The ball a plant's leaves fill.
	struct FoliageCrown {
		glm::vec3 Centre{0.0f};
		glm::vec3 Half{1.0f};
		// How fast light fades in it, for a metre at scale one.
		float Density = 0.0f;
		// `FoliageCoversOf`.
		std::array<glm::vec2, 2> Covers{};
	};

	struct GeometryMesh;

	// Whether a mesh's leaves are flat: nearly all of its area stores the normals of its own
	// triangles, so what is seen from behind is lit from behind. A leaf modelled with both
	// windings over the same corners is not, and neither is a crown with bent normals.
	bool FoliageLiesFlat(std::span<const assets::MeshVertex> vertices, std::span<const uint32_t> indices);

	// The ball that has the middle and the spread of a mesh's triangles, wood and leaves,
	// and how fast light fades in it.
	//
	// @param solid The share of each material run that is no hole, or all of it for a
	//              run past the end.
	FoliageCrown FoliageCrownOf(const GeometryMesh &mesh, std::span<const float> solid);

	// The disc a crown shades on level ground, straight down and on a slant: its radius, and
	// how thick a ball of that radius has to be to stop as much light as the triangles do.
	// Leaves in clumps leave gaps, so this is less than their area says.
	//
	// @param triangles Which of the mesh's count, each leaf once.
	// @param middle    What the discs lie round.
	std::array<glm::vec2, 2> FoliageCoversOf(
		const GeometryMesh &mesh,
		std::span<const uint32_t> triangles,
		std::span<const float> solid,
		const glm::vec3 &middle
	);

	// What `crown-sky.glsl` reads: how much light crowns stop, from above.
	struct CrownMap {
		SDL_GPUTexture *Image = nullptr;
		SDL_GPUSampler *Sampler = nullptr;
		// Its coarser levels, for a shader that has no sampler left.
		SDL_GPUBuffer *Rows = nullptr;
		// How it lies in the world.
		CrownFrame Frame;
	};

	// The world whose plants a view shows.
	std::pair<uint64_t, core::Name> FoliageWorldOf(const View &view);
	// Who has a mesh of a plant, and a picture that mesh wears. What a script made is in the
	// world the plants are from, which for a player's panel is not the world of its parts.
	core::Name FoliageMeshOwner(const RendererAccess::Impl &state, const View &view, const core::Name &name);
	core::Name FoliageTextureOwner(
		const RendererAccess::Impl &state, const View &view, const core::Name &name, const core::Name &mesh
	);
	uint64_t FoliageFieldKey(uint64_t world, const core::Name &name, ecs::Entity source);
	inline glm::vec3 FoliageVector(const core::Vector3 &v) {
		return {v.X, v.Y, v.Z};
	}

	// Who looks at the plants for the view itself. An index of its eyes.
	enum class FoliageEye : uint8_t {
		Camera,
		SunNear,
		SunMiddle,
		SunOuter,
		SunFar,
		Count,
	};

	// How one eye looks.
	struct FoliageLook {
		bool Used = false;
		glm::mat4 ViewProjection{1.0f};
		// Levels are chosen by the distance from here, times the lens: one for a
		// vertical field of view of 70 degrees at the view's own height.
		core::Vector3 Eye;
		float Lens = 1.0f;
		// With parallel rays, how far away every plant counts as, wherever the camera
		// stands: only its size on the screen matters. Zero with a vanishing point.
		float Away = 0.0f;
		// Whether it draws a shadow, which plants may opt out of.
		bool Casts = false;
		// Metres from the eye past which it draws no plant. Zero is no end, and with
		// parallel rays there is none.
		float Reach = 0.0f;
		// Metres from which on plants thin out up to `Reach`, for a sun map that follows its
		// eye in steps. Zero has them whole up to the end.
		float Thins = 0.0f;
		// Metres across which a plant has to be for it to be drawn: a texel of a sun map, where
		// it stands far off. Zero draws all.
		float Least = 0.0f;
		// Whether the near and far planes cut. A sun map clamps depth instead.
		bool Ends = true;
		// Mesh levels coarser than the camera would draw. `scene::FOLIAGE_LODS`
		// takes the impostor of everything that has one.
		uint32_t Skip = 0;
		// Whether plants fade between levels.
		bool Fades = true;
		// Whether what it sees is drawn into a map that is kept until something in it
		// changes, see `FoliageDevice::Content`.
		bool Kept = false;
	};

	// How much nearer coarser levels start in a picture of fewer lines than their
	// distances are meant for. More lines keep those, so 4K draws no more triangles. Half the
	// distance is the least: a small picture is cheap, and with less a bush right before
	// the camera takes its coarsest mesh.
	//
	// @param shown Lines of the finished picture.
	// @param scale The share of them the profile draws. The finished picture is built up
	//        from several frames and shows more than one, so the lines that count lie
	//        between the two.
	inline float FoliageDetail(uint32_t shown, float scale) {
		constexpr float MEANT_FOR = 1440.0f, LEAST = 0.5f;
		const float lines = float(shown) * std::sqrt(std::clamp(scale, 0.0f, 1.0f));
		return std::clamp(lines / MEANT_FOR, LEAST, 1.0f);
	}

	// `WindGust` of `wind-sway.glsl` has a gust travel by `0.5 + 0.9 * speed` radians a second since
	// the clock's zero, so a new speed would put every gust elsewhere at once. This is what keeps
	// them where they are.
	//
	// @param gone What this gave for the frame before, in radians.
	// @param before The speed of that frame's wind over 10 m/s, and `now` this one's.
	inline double CarryGusts(double gone, double seconds, float before, float now) {
		constexpr double FASTER_BY_SPEED = 0.9;
		return std::fmod(
			gone + seconds * FASTER_BY_SPEED * (double(before) - double(now)), 2.0 * std::numbers::pi
		);
	}

	// Seconds of shaking in a second of a wind of `speed` over 10 m/s, as `WindShakePace` of
	// `wind-sway.glsl` has it.
	inline double ShakePace(float speed) {
		return 0.35 + 0.65 * std::min(double(speed), 1.0);
	}

	// As `CarryGusts` for the leaves' own shake, in seconds of it.
	inline double CarryShake(double gone, double seconds, float before, float now) {
		return gone + seconds * (ShakePace(before) - ShakePace(now));
	}

	// Everything a frame's foliage is prepared from.
	struct FoliageFrame {
		std::array<FoliageLook, size_t(FoliageEye::Count)> Looks;
		// Metres a second.
		core::Vector3 Wind;
		// A unit vector to the sun.
		core::Vector3 ToSun{0.0f, 1.0f, 0.0f};
		// The way up where the camera is.
		core::Vector3 Up{0.0f, 1.0f, 0.0f};
		// The ball it is at, its middle told as `Looks` are, or null in a flat world.
		const scene::PlanetSet::Body *Ball = nullptr;
		double Seconds = 0.0;
		// Whether far plants may be impostors, which takes the `impostors` node.
		bool Impostors = false;
		// What every mesh level's distance is multiplied by, and that of an impostor whose
		// species leaves it to the engine. They are meant for a picture 1440 lines high.
		float Detail = 1.0f;
		// As `QualityScales` has them. `Scaled` is the part of `Detail` that is the player's, which an
		// impostor distance of the author's is multiplied by too.
		float Scaled = 1.0f, Cover = 1.0f, Thinned = 0.0f;
	};

	// What the last prepared view asked of the device, for panels and tests.
	struct FoliageCounts {
		uint32_t Fields = 0;
		uint32_t Batches = 0;
		uint32_t ResidentPlants = 0;
		// Plants of the fields an eye sees that are near enough to be drawn, for each eye.
		std::array<uint32_t, size_t(FoliageEye::Count)> Candidates{};
		std::array<uint32_t, size_t(FoliageEye::Count)> Draws{};
		// Species whose far plants are impostors.
		uint32_t Impostors = 0;
		// Species that are never shown as one, and cast its shade far away.
		uint32_t ImpostorShades = 0;
		// The same for all of its pictures together, and how many saw a plant.
		uint32_t Pictures = 0;
		uint32_t PictureCandidates = 0;
		uint32_t PictureDraws = 0;
		// Species whose far plants are impostors in them.
		uint32_t PictureImpostors = 0;
		// Draws and plants of the map of crowns, in a frame that drew it again.
		uint32_t CrownDraws = 0;
		uint32_t Crowns = 0;
		// Whether what the sun's wide maps draw was still known from a frame before.
		bool WideFiled = false;
		// Fields an eye of the view looked through again, for all of its eyes together.
		uint32_t Walked = 0;
	};

	// What bends the plants in one frame, as `foliage-plant.glsl` has it.
	struct FoliageBreeze {
		// As `WindSway` of `wind-sway.glsl` takes it.
		glm::vec4 Wind{0.0f};
		glm::vec4 Clock{0.0f};
		// `Eye` of `foliage-cull.comp`, which the camera and the sun maps share.
		glm::vec4 Eye{0.0f};
		std::array<glm::vec4, 3 * MAXIMUM_FOLIAGE_TREADS> Treads{};
		std::array<glm::vec4, MAXIMUM_FOLIAGE_TREADS / 4> Shakes{};
		glm::vec4 Trail{0.0f};
		// Its last is the shake's own clock.
		glm::vec4 TrailFrom{0.0f};
		// Turns the world into the frame `Treads` and trails are in, a quaternion. In a flat world
		// they are the same.
		glm::vec4 TrailTurn{0.0f, 0.0f, 0.0f, 1.0f};
	};

	// How the wind lies round a ball, `Ball` and on of `foliage-plant.glsl`. Every place is told from the
	// eye, since a float cannot hold one from the middle of a planet, and what is told of a plant does
	// not hang on where the eye is.
	struct FoliageRound {
		// Metres after which the gusts of `WindGust` are the same again, down the wind and across it.
		static constexpr double AHEAD = 400.0 * std::numbers::pi, ACROSS = 2000.0 * std::numbers::pi;

		// The eye, and the radius the gusts are laid by. Zero is a flat world.
		glm::vec4 Eye{0.0f};
		// The axis the wind turns about, and how far along it the eye is from the middle.
		glm::vec4 Axis{0.0f, 1.0f, 0.0f, 0.0f};
		// The way from the axis out to the eye, and how far it is.
		glm::vec4 Out{0.0f};
		// Where the eye is in the field of gusts, down the wind and across it, then the wind's
		// direction over X and Z as a flat world has it.
		glm::vec4 At{0.0f, 0.0f, 1.0f, 0.0f};

		// @param along Of length one, over X and Z.
		static FoliageRound
		Of(const scene::PlanetSet::Body &ball, const core::Vector3 &eye, const glm::vec2 &along);
	};

	// How the plants' own motion is drawn for the `velocity` node.
	struct FoliageMotion {
		// What the depth was drawn with, jitter and all.
		glm::mat4 Drawn{1.0f};
		// This frame's camera and the last one's, neither jittered.
		glm::mat4 Current{1.0f}, Previous{1.0f};
		// Last frame's.
		FoliageBreeze Before;
		// Pixels one metre covers at a distance of one.
		float Focal = 1.0f;
	};

	// Hands out runs of a long table that stay where they are until they are given back.
	class RunSpace {
	  public:
		// The first gap that is long enough, or the end while the table stays below `most`.
		bool Take(uint32_t count, uint32_t most, uint32_t &first);
		void Give(uint32_t first, uint32_t count);
		void Clear();
		// Past the last run in use.
		uint32_t End() const {
			return Past;
		}
		// Rows in runs that are in use.
		uint32_t Used() const {
			return Taken;
		}

	  private:
		uint32_t Past = 0, Taken = 0;
		// Gaps by where they start.
		std::map<uint32_t, uint32_t> Gaps;
	};

	// Lists the runs of `now` that differ from what was sent, as an offset and a length in
	// bytes. Runs that lie close go as one, and past half of the table all of it goes, which
	// is one entry of its whole length. `sent` is brought up to date.
	void ListChanges(
		std::vector<std::byte> &sent,
		std::span<const std::byte> now,
		std::vector<std::pair<uint32_t, uint32_t>> &changes
	);

	class FoliageDevice : FoliagePipelines {
	  public:
		// Brings the view's plants to the device and culls them for every used eye,
		// outside any pass.
		void Prepare(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const View &view,
			const FoliageFrame &frame
		);

		// Culls the plants `Prepare` brought for some pictures inside the view,
		// outside any pass. Replaces the pictures asked for before, whose draws must
		// be recorded by then.
		//
		// @param whose Tells these pictures from others of the frame, see `PictureOwner`. Each
		//              keeps its tables on the device, so one that sees the same sends nothing.
		void PreparePictures(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const View &view,
			uint64_t whose,
			std::span<const FoliageLook> looks
		);

		// Whether the map of the crowns round an eye has to be drawn again. Call it once
		// after `Prepare`, and `RecordCrowns` when it says so.
		//
		// @param body   The round body the eye is over, or null in a flat world.
		// @param wanted Whether this view reads the map at all.
		// @param shades Whether it is what the light of the sky goes by. Off, only `CrownRows`
		//               has it.
		bool
		CrownsDue(const core::Vector3 &eye, const scene::PlanetSet::Body *body, bool wanted, bool shades);

		// Draws the map, outside any pass.
		void RecordCrowns(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		// The map of the last prepared view, for the light of the sky.
		const CrownMap &Crowned() const {
			static constexpr CrownMap NONE;
			return Now != nullptr && Now->CrownShades ? Now->Shade : NONE;
		}
		// Its coarser levels for whoever asks where trees stand, or null for a view without.
		SDL_GPUBuffer *CrownRows() const {
			return Now != nullptr && Now->Shade.Frame.Window.z > 0.0f ? Now->Shade.Rows : nullptr;
		}

		// Whether an eye has anything to draw.
		bool Draws(FoliageEye eye) const {
			return Now != nullptr && !Now->Own.Eyes.empty() && !Now->Own.Eyes[size_t(eye)].Draws.empty();
		}

		// Whether any map of the sun has plants to draw.
		bool Casts() const {
			return Draws(FoliageEye::SunNear) || Draws(FoliageEye::SunMiddle) ||
				   Draws(FoliageEye::SunOuter) || Draws(FoliageEye::SunFar);
		}

		// Tells what one of the sun's wide maps gets drawn from another, or zero without
		// any. Plants stand still in those maps, so wind and feet do not count.
		uint64_t Content(FoliageEye eye) const {
			return Draws(eye) ? Now->Own.Eyes[size_t(eye)].Content : 0;
		}
		// Sends every table again, for a command buffer that never ran.
		void ForgetSent();

		// Whether a picture has.
		bool DrawsPicture(size_t picture) const {
			return Now != nullptr && picture < Now->Inner.Eyes.size() &&
				   !Now->Inner.Eyes[picture].Draws.empty();
		}

		// Draws an eye's plants in the open pass.
		//
		// @return How many draw calls that took.
		uint32_t Draw(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			FoliageEye eye,
			const glm::mat4 &viewProjection,
			TargetFormats formats
		);

		// Draws how far the wind moved the camera's plants since the last frame,
		// over the depth they were drawn into. Plants too far off to move a pixel's
		// twentieth are left out.
		//
		// @return How many draw calls that took.
		uint32_t DrawMotion(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const FoliageMotion &motion,
			TargetFormats formats
		);

		// What bends the last prepared view's plants.
		const FoliageBreeze &Breeze() const {
			return Bent;
		}

		// Draws the plants of one picture, lit, in the open pass. Leaves the pass's
		// pipeline, buffers and uniforms to be set again.
		//
		// @param picture An index of the looks last given to `PreparePictures`.
		// @return How many draw calls that took.
		uint32_t DrawPicture(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			size_t picture,
			const PictureLighting &light,
			TargetFormats formats
		);

		// Draws the plants of one picture that is a map of depth alone, such as the
		// sun's. Leaves the pass's pipeline, buffers and uniforms to be set again.
		uint32_t DrawPictureDepth(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			size_t picture,
			TargetFormats formats
		);

		// Whether plants were asked for that wait for what draws them, or for their crowns.
		bool Awaited() const {
			return (Making != nullptr && !Making->Build.Tried()) || !CrownsComing.empty();
		}
		// Batches whose plants are still on their way to the device.
		size_t Waiting() const {
			return Arriving.size();
		}
		// Whether a map of crowns waits for its turn to be drawn again.
		bool CrownsOwed() const {
			// A view that is shown no more owes nothing.
			constexpr uint64_t SHOWN = 8;
			return std::ranges::any_of(Scenes, [&](const std::unique_ptr<Scene> &scene) {
				return scene->CrownOwed && scene->Seen + SHOWN >= Serial;
			});
		}

		// Whether the wind or a character moved a plant in the frame last recorded.
		bool Moving(uint64_t frame) const {
			return MovedFrame != 0 && MovedFrame + 1 >= frame;
		}

		// The draws the device wrote for an eye of the last prepared view, as
		// `SDL_GPUIndexedIndirectDrawCommand`, and how many. For tests.
		std::pair<SDL_GPUBuffer *, uint32_t> DrawsOf(FoliageEye eye) const {
			if (!Draws(eye)) return {nullptr, 0};
			const Eye &own = Now->Own.Eyes[size_t(eye)];
			return {own.Arguments.Handle, uint32_t(own.Draws.size())};
		}
		// The same for one of the pictures last prepared.
		std::pair<SDL_GPUBuffer *, uint32_t> DrawsOfPicture(size_t picture) const {
			if (!DrawsPicture(picture)) return {nullptr, 0};
			const Eye &inner = Now->Inner.Eyes[picture];
			return {inner.Arguments.Handle, uint32_t(inner.Draws.size())};
		}
		const FoliageCounts &Counts() const {
			return Last;
		}

		// The plants, their number and the frame's tables, for a pass that builds
		// its own structure over them. Null before the first plant arrives.
		SDL_GPUBuffer *Plants() const {
			return Arena.Handle;
		}

		// Drops what one world's fields hold.
		void Forget(SDL_GPUDevice *device, uint64_t world, const core::Name &name);
		void Release(SDL_GPUDevice *device);

	  private:
		struct Buffer {
			SDL_GPUBuffer *Handle = nullptr;
			uint32_t Bytes = 0;
		};

		// A table the device keeps, of which only what changed is sent.
		struct Table {
			Buffer Held;
			// What the device has. Empty when nobody can say.
			std::vector<std::byte> Sent;
			// The version that is, where the rows have one.
			uint64_t Version = 0;
		};

		// Where one batch's plants are.
		struct Run {
			uint32_t First = 0;
			uint32_t Count = 0;
			uint32_t References = 0;
			// Another for every run, since the next one may lie in the same place.
			uint32_t Serial = 0;
			// Held until they are uploaded.
			std::shared_ptr<const std::vector<scene::FoliageInstance>> Waiting;
		};

		struct Held {
			// `FoliageFieldKey`.
			uint64_t Key = 0;
			uint64_t World = 0;
			core::Name Name;
			// Of `FoliageFieldView::BatchesKey`.
			uint64_t Batches = 0;
			uint64_t Seen = 0;
			// By batch, null where the device had no room.
			std::vector<Run *> Runs;
			std::vector<uint64_t> Keys;
			// Whether a batch of it found no room.
			bool Short = false;
			// Its batches whose plants are not on the device yet, and a number that is another
			// whenever some arrived or it holds others.
			uint32_t Waits = 0;
			uint64_t Version = 0;
			// What it held before, which is shown until all of the new is there, so a field that
			// is packed anew does not blink. `Stands` is the `Version` that was, or zero, and
			// `Since` the frame the wait began in.
			std::vector<Run *> OldRuns;
			std::vector<uint64_t> OldKeys;
			uint64_t Stands = 0, Since = 0;
		};

		// A species as this frame draws it.
		struct Ladder {
			// Of `FoliageFieldView::SpeciesKeys`.
			uint64_t Key = 0;
			std::array<const MeshEntry *, scene::FOLIAGE_LODS> Meshes{};
			// Levels that are meshes, and with the impostor after them.
			uint32_t MeshCount = 0;
			uint32_t Count = 0;
			const ImpostorAtlas *Impostor = nullptr;
			// Tells its impostor from others, or zero when it may have none.
			uint64_t ImpostorKey = 0;
			// Where the impostor takes over.
			float ImpostorStart = 0.0f;
			// The world that asked, for its textures.
			core::Name ContentOwner;
			FoliageSpeciesRow Row;
			// Of its finest mesh, where its species has a shade.
			FoliageCrown Crown;
			scene::FoliageSpecies Look;
			// Whether every level lies flat, so that no switch between them turns a leaf.
			bool Flat = false;
			// What of it a walk over its batches goes by, and what of it shows in a map that is
			// kept.
			uint64_t Content = 0, Shade = 0;
			// How far its middle is from its root, and how far it reaches from there, wind and
			// feet and all, at scale one.
			float Middle = 0.0f, Reach = 0.0f;
			// Whether `Impostor` is drawn for the camera too, and not only cast.
			bool Shown = false;
		};

		struct DrawCall {
			SDL_GPUTexture *Texture = nullptr;
			// Set for an impostor, which has no texture of its own.
			const ImpostorAtlas *Impostor = nullptr;
			glm::vec4 Colour{1.0f};
			glm::vec4 Surface{0.0f};
			// How far its nearest plant is, over that plant's scale.
			float Nearest = 0.0f;
			// How far it leans and shakes at scale one, and how far its top goes when
			// a character pushes it over.
			glm::vec3 Sway{0.0f};
			// `FoliageSpecies::TrailSeconds`.
			float Trail = 0.0f;
			// `ContentHash` of its shape and its holes. For the sun's maps alone.
			uint64_t Content = 0;
			// Whether nothing of it is in the picture, or its texture is still on its way.
			bool Hidden = false;
		};

		// A species some field of the view has. Its number is its row on the device and stays
		// while it is used.
		struct Kind {
			uint64_t Key = 0;
			uint32_t Uses = 0;
			scene::FoliageSpecies Look;
		};

		// One field among the rows of a view.
		struct Plot {
			// Of its `Held`, or zero for one that is free.
			uint64_t Key = 0;
			uint64_t Seen = 0;
			// What its rows were made from.
			uint64_t Revision = 0, Plants = 0;
			glm::vec3 At{0.0f};
			glm::quat Turn{1.0f, 0.0f, 0.0f, 0.0f};
			// Its rows, one for each of its batches. One whose plants are on their way has none.
			uint32_t First = 0, Count = 0;
			// The kind of each of the field's species.
			std::vector<uint32_t> Kinds;
			// `Version` is another when its rows are, and `Placed` when it stands elsewhere too.
			uint64_t Version = 0, Placed = 0;
			// How far it went in all.
			double Gone = 0.0;
			// Batches that are there to draw.
			uint32_t Batches = 0;
		};

		// The rows of a view's batches, whoever looks at them.
		struct Stock {
			Table Batches;
			std::vector<FoliageBatchRow> Rows;
			RunSpace Room;
			std::vector<Plot> Plots;
			std::vector<uint32_t> FreePlots;
			std::unordered_map<uint64_t, uint32_t> PlotOf;
			// By field of the view.
			std::vector<uint32_t> Places;
			std::vector<Kind> Kinds;
			std::vector<uint32_t> FreeKinds;
			std::unordered_map<uint64_t, uint32_t> KindOf;
			// Another when a kind came or went, and when any row is another.
			uint64_t KindsVersion = 0, Content = 0;
			// How far fields went in all.
			double Gone = 0.0;
			uint32_t Batched = 0;
		};

		// What an eye wants of a species.
		struct Use {
			// No plant is nearer than this, over its scale, wherever the eye goes before it
			// looks again. For the camera and the pictures alone.
			float Nearest = 1e12f;
			// Plants past where its impostor takes over.
			uint64_t Beyond = 0;
			// Plants a map draws that takes nothing but impostors.
			uint64_t Shading = 0;
		};

		// The same of one field.
		struct FieldUse {
			uint32_t Kind = 0;
			// As in `Use` for an eye that stands where the field was walked for, and below zero
			// where that is within a plant.
			float Nearest = 1e12f;
			// The scale of the smallest of its batches' largest plants.
			float Scale = 1e12f;
			uint64_t Beyond = 0, Shading = 0;
			// Plants that may be filed at each level.
			std::array<uint32_t, scene::FOLIAGE_LODS + 1> Levels{};
		};

		// What an eye found of one field.
		struct Found {
			// `Plot::Version`, or `Plot::Placed` for a map that is kept, and the ladders of its
			// kinds. Zero is a field that was not looked through.
			uint64_t Plot = 0, Ladders = 0;
			// Where the eye stood, how far the field had gone, and how far from there the eye may
			// go and still find the same.
			glm::vec3 From{0.0f};
			double Gone = 0.0;
			float Same = 0.0f;
			// Its plants near enough, and the ball round them, from where the field stands.
			uint32_t Plants = 0;
			glm::vec4 Ball{0.0f};
			// Its run of the eye's chunks.
			uint32_t First = 0, Count = 0;
			std::vector<FieldUse> Uses;
			// What its batches add to a map that is kept.
			uint64_t Content = 0;
		};

		struct Eye {
			// `Rooms` is what `Buckets` starts each frame from.
			Table Chunks, Rooms, Calls;
			Buffer Buckets, Visible, Arguments;
			// A batch and its first plant to look at. Gaps between the runs of the fields are
			// `FOLIAGE_GAP`.
			std::vector<std::array<uint32_t, 2>> ChunkRows;
			RunSpace ChunkRoom;
			std::vector<std::array<uint32_t, 4>> BucketRows;
			std::vector<std::array<uint32_t, 4>> TableRows;
			std::vector<DrawCall> Draws;
			// Those that are not hidden.
			uint32_t Drawn = 0;
			uint32_t Capacity = 0;
			// By kind, and the kinds with the nearest first.
			std::vector<Use> Uses;
			std::vector<uint32_t> Order;
			// By plot of the view.
			std::vector<Found> Fields;
			// A bit for each bucket the fields in sight may be filed in.
			std::vector<uint64_t> Shown;
			// Plants of the fields in sight.
			uint32_t Candidates = 0;
			glm::mat4 ViewProjection{1.0f};

			// What all fields were last looked through for, and the look it was.
			uint64_t Aimed = 0;
			FoliageLook Aim;
			// Where it stood when `Uses` and the buckets were put together.
			glm::vec3 Merged{0.0f};
			double Gone = 0.0;
			// What the fields were last held against, and for which sight.
			glm::vec3 Checked{0.0f};
			uint64_t Stocked = 0, Laddered = 0;
			glm::mat4 Sighted{0.0f};
			uint32_t InSight = 0;
			// See `FoliageDevice::Content`, and the part of it that its batches are.
			uint64_t Content = 0, BatchContent = 0;
			// Another when any chunk row is, and when any bucket is as well.
			uint64_t ChunksVersion = 0, Layout = 0;
			// Everything its plants were filed from, or zero where they have to be filed again.
			uint64_t Filed = 0;
		};

		// What some eyes that are drawn together share.
		struct Tables {
			Table Species;
			std::vector<FoliageSpeciesRow> SpeciesRows;
			// By kind of the view. A free one has no levels.
			std::vector<Ladder> Ladders;
			// Never fewer than were asked for, so their buffers are kept.
			std::vector<Eye> Eyes;
			// What the ladders were read from, and another number when one of them is another.
			uint64_t Read = 0, Content = 0;
			uint32_t Impostors = 0, Shades = 0;
		};

		// The eyes of pictures that are not being drawn now, with their tables.
		struct Parked {
			uint64_t Whose = 0, Seen = 0;
			std::vector<Eye> Eyes;
		};

		// One batch in the map of crowns.
		struct CrownCall {
			glm::vec4 Position{0.0f}, Rotation{0.0f}, Crown{0.0f}, Discs{0.0f};
			// The first plant, how many, and `Run::Serial`.
			std::array<uint32_t, 4> Range{};
		};

		// What is kept for one picture of one world. Two panels that take turns each keep
		// their own.
		struct Scene {
			uint64_t World = 0;
			core::Name Name;
			const void *Target = nullptr;
			uint64_t Seen = 0;
			// Its fields, as the view has them, and the frame its rows were last brought up to
			// date in.
			std::vector<Held *> Holds;
			uint64_t Listed = 0;
			Stock Plants;
			// Those of the view itself, and of the pictures inside it.
			Tables Own, Inner;
			// Whose eyes `Inner` has, the eyes of the others, and the buffers the device fills
			// again for every picture. Those go round by the place of an eye.
			uint64_t InnerOf = 0;
			std::vector<Parked> Others;
			std::vector<std::array<Buffer, 3>> Files;
			// The map of crowns, where it lies and what it was made from.
			CrownMap Shade;
			CrownStand CrownStands;
			CrownFrame CrownDrawn;
			uint64_t CrownKey = 0;
			// The rows, the ladders and the window that was last found to be the same map.
			uint64_t CrownFrom = 0;
			// How often it may still be drawn again at once, and the frame that was counted in.
			uint32_t CrownTurns = 0;
			uint64_t CrownTurned = 0;
			// Whether the map is not what it should be yet.
			bool CrownOwed = false;
			// Whether the light of the view goes by it.
			bool CrownShades = false;
			// The speed of the last frame's wind over 10 m/s, and by how many radians its gusts are
			// further on than that speed has them. See `CarryGusts`.
			float Blew = 0.0f;
			double GustsGone = 0.0;
			// The same for the shake, in seconds of it, and what its clock says. See `CarryShake`.
			double ShakeGone = 0.0;
			// Round a ball, by how much the field of gusts was moved so that it stayed at the eye
			// when the wind turned, and which way that blew.
			glm::dvec2 GustsMoved{0.0};
			glm::vec2 BlewAlong{1.0f, 0.0f};
			float Shaken = 0.0f;
			// The ways trodden round its eye.
			TrampleWindow Trampled;
			scene::TrampleChart TrampleGround;
			Buffer Ways;
		};

		// One character's or thing's way through the plants.
		struct Tread {
			ecs::Entity Source;
			glm::vec3 Feet{0.0f};
			// Follows the feet, so what they left rises again in its own time.
			glm::vec3 End{0.0f};
			float Reach = 0.0f;
			// Of `FoliageBender`.
			glm::vec3 Axis{0.0f};
			float Side = 0.0f, Tall = 0.0f;
			// Runs to one while it is there and to zero after.
			float Force = 0.0f;
			// The same while it moves, for what it shakes.
			float Shake = 0.0f;
			bool Here = false;
			// Whether the feet moved at the trail's `Seconds`.
			bool Walks = false;
		};
		// Those of one world. It is the picture's alone: the world never hears of it.
		struct Trail {
			uint64_t World = 0;
			core::Name Name;
			std::vector<Tread> Treads;
			double Seconds = 0.0;
			world::WorldOrigin Origin;
			uint64_t Seen = 0;
			// Whether anything of them changed at `Seconds`.
			bool Moved = false;
		};

		struct Upload {
			SDL_GPUBuffer *To = nullptr;
			uint32_t Offset = 0;
			const void *From = nullptr;
			uint32_t Bytes = 0;
			// Whether the buffer is written whole and may be swapped for a free one.
			bool Whole = true;
			// Its row in the panel of traffic.
			std::string_view Label = "foliage tables";
		};

		// Follows a view's characters and picks the ones that bend its plants.
		//
		// @return Whether a plant may stand elsewhere than last frame for them.
		bool FollowCharacters(const View &view, const core::Vector3 &eye, double seconds);
		// Lays the wind of `Bent` round a ball, or over a flat world for null.
		void LayWind(const scene::PlanetSet::Body *ball, const core::Vector3 &eye);
		// Turns `Treads` into the frame of the ground round the eye.
		void LayTreads(const core::Vector3 &up);
		// Brings the ways trodden round the eye to the device.
		bool SendTrampled(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const View &view,
			const core::Vector3 &eye
		);
		// Metres the top of a call's plants may go in so many seconds for the trail they stand in.
		float TrailMoves(const DrawCall &call, float seconds) const;
		bool Load(RendererAccess::Impl &state);
		bool LoadCrowns(RendererAccess::Impl &state);
		bool LoadCrownMap(SDL_GPUDevice *device, CrownMap &map);
		void ReleaseCrowns(SDL_GPUDevice *device);
		// Lists the batches whose crowns the window of a map shows.
		void ListCrowns(const CrownFrame &frame);
		static void ReleaseCrownMap(SDL_GPUDevice *device, CrownMap &map);
		bool Reserve(SDL_GPUDevice *device, Buffer &buffer, uint64_t bytes, SDL_GPUBufferUsageFlags usage);
		// Brings a table to the device, as far as it is another there.
		//
		// @param version Another whenever the rows are, or zero to compare them.
		bool Keep(
			SDL_GPUDevice *device,
			Table &table,
			std::span<const std::byte> rows,
			SDL_GPUBufferUsageFlags usage,
			std::string_view label,
			uint64_t version = 0
		);
		// Finds the runs of all fields of a view, and takes those of new ones, the nearest first.
		void HoldFields(const View &view, uint64_t world, const core::Name &name, const core::Vector3 &eye);
		// Finds or makes the runs of a field's batches.
		void Hold(const FoliageFieldView &field, Held &held);
		// Sends the plants that are due.
		//
		// @return False when the device had no room for them or did not take them.
		bool SendArrivals(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);
		Run *Take(const scene::FoliageBatch &batch);
		void Drop(uint64_t key);
		void DropRuns(std::span<Run *const> runs, std::span<const uint64_t> keys);
		// Hands `Inner`, with `count` eyes or more, to the pictures of `whose` and parks the eyes
		// it had.
		void TurnTo(SDL_GPUDevice *device, uint64_t whose, size_t count);
		// Calls `each` with every eye of a scene.
		static void EachEye(Scene &scene, const std::function<void(Eye &)> &each);
		// Lets go what a field held before.
		void DropOld(Held &held);
		void DropField(const Held &held);
		bool LiesFlat(const MeshTable &meshes, const MeshEntry &mesh);
		// Completes the ladders `ReadLadder` made, before anything is gathered with them.
		//
		// @param before What `tables` held. A crown that is read behind the frames looks as it did
		//               there until it has come.
		void ReadPlants(
			RendererAccess::Impl &state, const View &view, Tables &tables, std::span<const Ladder> before
		);
		// Takes the crowns that were read behind the frames.
		void TakeCrowns();
		void ReadLadder(RendererAccess::Impl &state, const View &view, uint32_t kind, Tables &tables);
		// The one a view's plants are kept in, made when it has none.
		Scene &SceneOf(const View &view, uint64_t world, const core::Name &name);
		void Drop(SDL_GPUDevice *device, Scene &scene);
		// Brings the ladders of a view's species up to date.
		void ReadLadders(RendererAccess::Impl &state, const View &view, Tables &tables);
		// Lists the rows of a view's batches, of the fields that are others or stand elsewhere.
		void ListBatches(const View &view);
		// Takes a kind for each of a field's species, and gives back those it had.
		void TakeKinds(const FoliageFieldView &field, Plot &plot);
		void GiveKinds(std::span<const uint32_t> kinds);
		void FillPlot(const FoliageFieldView &field, const Held &held, Plot &plot);
		// Moves the rows of all fields together once most of the table is gaps.
		void PackPlots();
		// Brings what an eye knows of the fields up to date: which batches are near enough, and
		// the room their plants need at each level.
		void Walk(const FoliageLook &look, bool picture, const Tables &tables, Eye &eye);
		// Looks through one field.
		//
		// @param look   What the eye was last aimed with, where it stands now.
		// @param planes Its planes, with their room.
		// @param chunks Gets a row for each group of plants near enough.
		void WalkField(
			const FoliageLook &look,
			const std::array<glm::vec4, 6> &planes,
			bool picture,
			const Tables &tables,
			const Plot &plot,
			Found &found,
			std::vector<std::array<uint32_t, 2>> &chunks
		) const;
		// Puts the chunks of a field in their place in the eye's list.
		void PlaceChunks(Eye &eye, Found &found, std::span<const std::array<uint32_t, 2>> chunks);
		// Moves the chunks of all fields together once most of the list is gaps.
		void PackChunks(Eye &eye);
		// Puts what an eye found of its fields together.
		void Merge(const FoliageLook &look, const Tables &tables, Eye &eye);
		// How many metres a field may still go before what all of them were last looked through for
		// covers a look no more. Below zero it does not cover it now.
		float AimRoom(const FoliageLook &look, uint64_t aimed, const Eye &eye) const;
		// Finds the fields in sight, and what is drawn of them.
		void Sight(const FoliageLook &look, Eye &eye) const;
		// Lists a draw for each material run of the buckets in use.
		void ListDraws(
			RendererAccess::Impl &state,
			const View &view,
			const FoliageLook &look,
			const Tables &tables,
			Eye &eye
		);
		// Asks for the impostors the far plants of the camera, or of the pictures, would use.
		void WantImpostors(RendererAccess::Impl &state, const View &view, const Tables &tables);
		// Draws the calls `counts` picks of an eye. Meshes and impostors take turns,
		// and `turn` binds a pipeline and its buffers at each, told whether
		// impostors are next.
		//
		// @param viewProjection The matrix `clip` was made of.
		// @param picture Whether they are lit where they are drawn, so that the light has
		//                the first blocks, and seen past a near plane that stands anywhere.
		uint32_t DrawCalls(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const Eye &eye,
			const glm::mat4 &viewProjection,
			const PassClip &clip,
			const std::function<void(bool)> &turn,
			const std::function<bool(const DrawCall &)> &counts,
			bool picture = false
		);
		bool Send(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);
		// Files an eye's plants.
		bool Cull(SDL_GPUCommandBuffer *command, const FoliageLook &look, const Tables &tables, Eye &eye);
		// Everything after the ladders: the walks, the draws, the tables that changed and the
		// cull.
		//
		// @param pictures Whether the looks are of pictures inside the view.
		bool Finish(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const View &view,
			std::span<const FoliageLook> looks,
			Tables &tables,
			bool pictures
		);
		// Binds what the vertex stage of every plant pass reads.
		void BindPlants(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const Tables &tables,
			const Eye &eye,
			const PassClip &clip,
			const PassAnchor &anchor,
			bool impostors,
			bool still = false
		);
		// Null before the first plant is asked for, and once all of it was taken.
		std::shared_ptr<FoliageBuild> Making;
		bool Tried = false, Ready = false;
		SDL_GPUComputePipeline *CullPipeline = nullptr;
		SDL_GPUComputePipeline *ArgumentsPipeline = nullptr;
		// The six vertices of an impostor's square, counted off.
		Buffer Square;
		bool SquareSent = false;

		Buffer Arena;
		RunSpace ArenaRoom;
		std::unordered_map<uint64_t, Run> Runs;
		std::vector<Run *> Arriving;
		std::unordered_map<uint64_t, Held> Fields;
		// By mesh revision.
		std::unordered_map<uint64_t, glm::vec2> Sways;
		// `FoliageLiesFlat`, by the same.
		std::unordered_map<uint64_t, bool> Flats;
		// By mesh revision and what `Solid` held for it.
		std::unordered_map<uint64_t, FoliageCrown> Crowns;
		struct CrownWork;
		std::vector<std::shared_ptr<CrownWork>> CrownsComing;
		// How many came from behind the frames.
		uint64_t CrownsCome = 0;
		// `ReadPlants`'s own: the share of each run that is not a hole.
		std::vector<float> Solid;
		bool Full = false;

		// What the maps of crowns share.
		SDL_GPUTexture *Thick = nullptr;
		SDL_GPUSampler *CrownSampler = nullptr;
		SDL_GPUComputePipeline *CrownCopy = nullptr;
		bool CrownsTried = false, CrownsReady = false;

		std::vector<std::unique_ptr<Scene>> Scenes;
		// The last prepared view's, or null when it shows no plant.
		Scene *Now = nullptr;
		uint32_t RunsTaken = 0;
		// The last number given out for a version of anything here.
		uint64_t Versions = 0;
		// The rows `WalkField` gave for each field looked through, `Keep`'s changes, and the
		// batches of the map of crowns, kept for their room.
		std::vector<std::vector<std::array<uint32_t, 2>>> Gathered;
		std::vector<std::pair<uint32_t, uint32_t>> Changes;
		std::vector<CrownCall> CrownCalls;
		std::vector<Upload> Uploads;
		SDL_GPUTransferBuffer *Staging = nullptr;
		uint32_t StagingBytes = 0;
		glm::vec4 Sun{0.0f, 1.0f, 0.0f, 0.0f};
		FoliageBreeze Bent;
		FoliageRound Round;
		// Of `Bent.Treads`, in the world.
		std::array<glm::vec3, MAXIMUM_FOLIAGE_TREADS> Axes{};
		// What `FollowCharacters` answered.
		bool Trodden = false;
		std::vector<Trail> Trails;
		// By `TrailSeconds`, whether a plant of the last prepared view goes down into a trail and
		// whether one rises.
		std::map<float, std::pair<bool, bool>> Moves;
		bool Impostors = false;
		// As in `FoliageFrame`.
		float Detail = 1.0f, Scaled = 1.0f, Cover = 1.0f, Thinned = 0.0f;
		uint64_t Serial = 0;
		uint64_t MovedFrame = 0;
		FoliageCounts Last;
	};

	void ReleaseFoliage(RendererAccess::Impl &state);
	void ForgetFoliage(RendererAccess::Impl &state, uint64_t world, const core::Name &name);
	// Changes every frame while the wind moves a drawn plant, and zero otherwise.
	uint64_t FoliageMotionSignature(const RendererAccess::Impl &state, double seconds);
	// The box round a view's plants that cast, no further than `reach` metres from
	// the eye on each axis, or nothing.
	std::optional<core::AABB>
	FoliageCasterBounds(std::span<const FoliageFieldView> fields, const core::Vector3 &eye, float reach);
}
