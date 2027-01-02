#pragma once

// Which casters each map of the sun draws in a large world. The near map covers only the
// eye's surroundings, the middle one the land about it, the outer one as far as woods cast,
// and the far one the whole world with texels of many metres.
//
// The picked rows of the maps lie one after another in one index stream, so a run of
// equal things stays one draw however many of them a map leaves out. `DrawSlots` reads
// it as `SlotPicks`. In the middle and the far map a thing of a few texels casts its
// impostor if the camera has one for it, or else a coarse copy of its mesh when that is
// heavy (`CasterShapes`).
//
// The wide maps are kept from frame to frame while what they draw stays the same. What
// that is, `Content` says as one number. What bends by itself and stands well inside the
// near map is left to that one, so somebody who walks beside the eye does not end it.
// The outer map leaves all that stands well inside the middle one to that. The small points of
// an `InstanceGroup` that moves are left out of the wide maps altogether, and of one that only
// a shader bends they keep the shade of when the map was drawn. So does a part that wears the engine's
// shader for grown plants, whose sway is far below a texel of theirs.
//
// They follow the eye in steps, and both would be drawn again in the same frame. So the far
// one goes a frame later (`PlaceFar`). Until then all of it is that of the earlier place:
// what it draws, how it is drawn and how it is read. A change in it is still seen at once.

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"
#include "groups/InstanceGroups.hpp"
#include "impostor/PartImpostors.hpp"
#include "nodes/CasterShapes.hpp"
#include "resources/Primitives.hpp"
#include "terrain/TerrainDevice.hpp"

#include <glm/mat4x4.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {
	struct View;

	// The maps of the sun in a large world, finest first.
	enum class SunMap : uint32_t {
		Near,
		Middle,
		Outer,
		Far,
		Count,
	};

	// Who of the plants and of the ground looks for a wide map.
	inline FoliageEye WideSunPlants(SunMap map) {
		return map == SunMap::Far	  ? FoliageEye::SunFar
			   : map == SunMap::Outer ? FoliageEye::SunOuter
									  : FoliageEye::SunMiddle;
	}
	inline TerrainEye WideSunGround(SunMap map) {
		return map == SunMap::Far	  ? TerrainEye::SunFar
			   : map == SunMap::Outer ? TerrainEye::SunOuter
									  : TerrainEye::SunMiddle;
	}

	// Whose list of a group's points a map draws.
	inline GroupEye SunGroups(SunMap map) {
		return map == SunMap::Near	  ? GroupEye::SunNear
			   : map == SunMap::Far	  ? GroupEye::SunFar
			   : map == SunMap::Outer ? GroupEye::SunOuter
									  : GroupEye::SunMiddle;
	}

	class SunCasters {
	  public:
		// The caster slots of a view: `Reflected` from zero, and `Surface` from
		// `SurfaceFirst`.
		struct Slots {
			uint32_t Reflected = 0, SurfaceFirst = 0, Surface = 0;
		};
		struct Map {
			glm::mat4 Light{1.0f};
			// Its width. A map without any is not drawn.
			uint32_t Texels = 0;
			// Texels a thing must span to be drawn.
			float Least = 0.0f;
			// The light of a finer map that is read in place of this one wherever it reaches. What
			// stands well inside it is left out, so that whoever moves there does not end this one.
			std::optional<glm::mat4> Inside = std::nullopt;
			bool operator==(const Map &) const = default;
		};
		using Maps = std::array<Map, size_t(SunMap::Count)>;

		// A thing under one texel of a wide map covers no more than one of them, and which
		// one flickers with every change of the map. Zero draws every mesh as it is.
		float FarTexels = 1.0f;

		// Points of a group that are shorter than this in a wide map do not end it by moving: the
		// shade of a herd past the near map is a few grey texels, and all the woods and the
		// ground about it would be drawn again in every frame for them. The size is that of the
		// mesh's box, which for an animal has room for its neck and its legs in every pose.
		static constexpr float MOVER_TEXELS = 16.0f;

		// What else than the eye fits a view's maps.
		struct Scene {
			uint64_t World = 0;
			const void *Pipeline = nullptr;
			core::Vector3 Sun;
			bool operator==(const Scene &) const = default;
		};
		// The most frames in a row that the far map waits for the middle one.
		static constexpr uint32_t FAR_WAITS = 2;

		// Says what the far map of a view is fitted around. To be asked once in each frame that
		// draws the scene.
		//
		// @param here  This frame's place, which the middle map always has.
		// @param whole Whether the far map must have it as well.
		// @return The last place of the far map while the middle one takes a step, else `here`.
		SunPlace PlaceFar(size_t slot, const Scene &scene, const SunPlace &here, bool whole);
		// Whether the far map of a view has yet to follow, or a group that moved may have come to
		// rest, so that the scene has to be drawn though nothing in it changes. `TakeOwed` tells
		// it once.
		bool Owes(size_t slot) const {
			return slot < Places.size() && Places[slot].Owed;
		}
		bool TakeOwed(size_t slot) {
			return slot < Places.size() && std::exchange(Places[slot].Owed, false);
		}

		SunCasters() = default;
		SunCasters(const SunCasters &) = delete;
		SunCasters &operator=(const SunCasters &) = delete;
		~SunCasters();

		// Picks and uploads the rows of every map. Outside any pass.
		//
		// @return `false` when there is nothing to draw by, and every caster has to be.
		bool Record(
			RendererAccess::Impl &state,
			const View &view,
			SDL_GPUCommandBuffer *command,
			const Slots &slots,
			const Maps &maps
		);

		// The rows a map draws with their own mesh.
		const SlotPicks &Picks(SunMap map) const {
			return Picked[size_t(map)];
		}
		// The map itself, as `Record` was told of it.
		const Map &Of(SunMap map) const {
			return Told[size_t(map)];
		}
		// How often the things near the eye were looked for among all there are.
		uint32_t Searches() const {
			return SearchCount;
		}
		// How many rows a map draws as a coarse copy.
		uint32_t CoarseRows(SunMap map) const {
			return Coarse[size_t(map)].Rows;
		}
		const CasterShapes &Shapes() const {
			return Copies;
		}
		// Tells the parts a wide map draws from others: which they are, where they stand and
		// in what shape. Zero while one of them may look otherwise in every frame, as what is
		// bent on the device does. Colours count only where they cut holes.
		uint64_t Content(SunMap map) const {
			return Contents[size_t(map)];
		}
		// Empties one place of a depth texture and leaves the rest, which a clear cannot.
		// Outside any pass, and only if `Wipes`.
		bool Wipe(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *texture,
			SDL_GPUTextureFormat format,
			const AtlasQuadrant &place
		);
		// Whether it has the pipeline for that.
		bool Wipes(RendererAccess::Impl &state);
		// Draws those into the open depth pass, whose viewport is the map's.
		//
		// @return The draw calls it took.
		uint32_t DrawCoarse(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			SunMap map,
			const glm::mat4 &light,
			TargetFormats formats
		);

	  private:
		Maps Told;
		// Where the maps of a view were last, by its slot.
		struct Placed {
			std::optional<Scene> Of;
			SunPlace Middle, Far;
			uint32_t Waited = 0;
			bool Owed = false;
		};
		std::vector<Placed> Places;
		SDL_GPUDevice *Device = nullptr;
		// Rows on the device, that maps draw by.
		struct Stream {
			SDL_GPUBuffer *Buffer = nullptr;
			SDL_GPUTransferBuffer *Transfer = nullptr;
			uint32_t Capacity = 0;
			std::vector<uint32_t> Rows;
			// What the device has of them.
			std::vector<uint32_t> Sent;
		};
		// The near map's, which are others in every frame of an eye that moves, and those of
		// the wide ones, one map after another.
		Stream Close, Wide;
		// What the wide maps draw for a slot, a bit for each map in each field.
		struct Pick {
			uint32_t Slot = 0;
			uint8_t Mesh = 0, Impostor = 0;
			// For each level of `CasterShapes`.
			std::array<uint8_t, CasterShapes::CELLS.size()> Copy{};
			uint32_t Look = PartImpostors::NO_LOOK;
			// The maps of which it is the reason that they are not kept.
			uint8_t Changing = 0;
			// Of its own mesh where it stands.
			uint64_t Content = 0;
			bool operator==(const Pick &) const = default;
		};
		// Rows of one map that lie together and cast the same copy.
		struct Run {
			CasterShapes::Shape Shape;
			uint32_t First = 0, Count = 0;
		};
		struct CoarseMap {
			std::vector<Run> Runs;
			uint32_t Rows = 0;
		};
		// What is kept of a scene slot while its row stands. See `SlotStamps`.
		struct Known {
			// Of where it stands and how large it is, or zero while nobody asked.
			uint64_t Place = 0;
			uint32_t Stamp = 0;
			// The wide maps it is in, a bit each, over the number of the maps that was asked for.
			uint32_t Wide = 0;
		};
		std::vector<Known> Remembered;
		// Where each slot was when its `Known::Place` was made. While a thing keeps within `Slack`
		// of that it keeps the number, so a boat that rocks at its quay ends no map. It lies apart
		// as only what was written asks for it.
		struct Stand {
			uint64_t Place = 0;
			core::CFrame Frame;
			core::Vector3 HalfExtent;
			// Whether it is a little off that now.
			bool Drifts = false;
		};
		std::vector<Stand> Stands;
		// In metres: an eighth of the finest wide map's texel.
		float Slack = 0.0f;
		// The maps, a bit each, of whatever went farther than that in this frame.
		std::atomic<uint32_t> Left{0};
		// Counts how often the wide maps moved, and where they were last.
		uint32_t WidePlaces = 1;
		Maps WideTold;
		// What was asked for when `Kept` was picked.
		struct Question {
			uint32_t Reflected = 0, SurfaceFirst = 0, End = 0, WidePlaces = 0;
			uint8_t Every = 0;
			bool Copies = false;
			// Whether a slot that casts in both casts into the same maps.
			bool AsksLike(const Question &other) const {
				return WidePlaces == other.WidePlaces && Every == other.Every && Copies == other.Copies;
			}
			// Whether the same ones of these slots cast. A part that begins to cast moves the
			// end of all that do by one, which is far away from most of them.
			bool SameSlots(const Question &other, uint32_t first, uint32_t last) const {
				const auto of = [=](const Question &asked) {
					const uint32_t plain = std::clamp(asked.Reflected, first, last);
					const uint32_t from = std::clamp(std::max(asked.SurfaceFirst, plain), first, last);
					return std::array{plain, from, std::clamp(asked.End, from, last)};
				};
				return of(*this) == of(other);
			}
		};
		std::optional<Question> Answered;
		// The coarse copies that `Wide` was joined with, when it can stand.
		std::optional<uint64_t> Joined;
		// A range of slots, whose picks stand while its rows do and nothing changed of the few
		// that are not plain: of a plain one the row and the maps say all that it casts.
		struct Range {
			// `StretchStamps` of it, or zero when there is nothing to keep.
			uint32_t Stamp = 0;
			bool Stood = false;
			// What was picked for those that are not plain, also for one that no map draws.
			std::vector<Pick> Loose;
		};
		std::vector<Range> Ranges;
		// The ranges to pick anew.
		std::vector<uint32_t> Due;
		// The slots that may be in the near map wherever it lies within `ROOM` of where it was
		// when they were looked for, in their order. The eye takes many frames to leave that.
		struct Around {
			// In half widths of the map.
			static constexpr float ROOM = 0.125f;
			// The map's two axes with their offsets.
			std::array<glm::vec4, 2> Axes{};
			// How far any box that was left out reaches from the middle of the world, all three
			// axes added up. Zero while nothing is kept.
			float Farthest = 0.0f;
			uint32_t Stamp = 0;
			std::vector<uint32_t> Slots;
			// The box of each, side by side.
			std::vector<RendererAccess::Impl::Box> Boxes;
		} Nearby;
		uint32_t SearchCount = 0;
		// Those the near map does draw, for each share of a job.
		std::vector<std::vector<uint32_t>> CloseSlots;
		// The slots that any wide map draws, in their order, for each range.
		std::vector<std::vector<Pick>> Kept;
		std::vector<PartImpostors::ShadowRow> Cast;
		std::array<std::vector<uint32_t>, CasterShapes::CELLS.size()> CoarseSlots;
		// The slots with a mesh in each map's stream.
		std::array<std::vector<uint32_t>, size_t(SunMap::Count)> PickedSlots;
		std::array<SlotPicks, size_t(SunMap::Count)> Picked;
		std::array<CoarseMap, size_t(SunMap::Count)> Coarse;
		std::array<uint64_t, size_t(SunMap::Count)> Contents{};
		CasterShapes Copies;
		TargetPipeline Pipeline, Empty;
		bool PipelineTried = false, EmptyTried = false;

		bool LoadPipeline(RendererAccess::Impl &state);
		// Brings `Nearby` up to date.
		//
		// @return `false` when any slot may be in the map.
		bool FindNearby(RendererAccess::Impl &state, const Map &map);
		// Puts the slots that were written since into `Nearby`.
		//
		// @return `false` when they are too many, or not known.
		bool TakeWritten(const RendererAccess::Impl &state);
		bool Reserve(Stream &stream, uint32_t rows);
		bool Send(Stream &stream, SDL_GPUCommandBuffer *command);
		// `ContentHash` of the mesh a slot casts, or zero if it may change by itself.
		uint64_t ContentOf(RendererAccess::Impl &state, uint32_t slot, uint32_t resident, Known &known);
	};
}
