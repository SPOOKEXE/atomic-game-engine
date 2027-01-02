#pragma once

// Which pictures of a view show the parts that changed since the frame before.
//
// `SceneRowWatch` says which rows are others. A mirror has to be drawn again only for one that
// was or is in its sight, or whose shadow falls in there. So each changed row is kept as it was
// and as it is, with the way its shadow takes, and a picture asks whether it sees any of that.
//
// **A yes may be wrong and a no may not**, as with `graph::Frustum::Intersects`. Where nobody can
// tell what changed, everything did.

#include "capture/SceneRowWatch.hpp"

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::render {
	struct CaptureSight;

	class RowChangeSight {
	  public:
		// With more of them than this, asking costs more than a picture.
		static constexpr size_t MAXIMUM_ROWS = 4096;

		// How the shadows of the rows fall.
		struct SunFall {
			// The way of the light, one metre long.
			core::Vector3 Way;
			// How far beside a thing its shadow may show, in metres.
			float Margin = 0.0f;
			// How far a shadow goes at most.
			float Reach = 0.0f;
			// All that shadows can fall on, if that has an end.
			std::optional<core::AABB> Ground;
		};

		struct Scene {
			std::span<const scene::DrawInstance> Rows;
			std::span<const core::CFrame> Joints;
			// With what came and what is gone.
			SceneRowWatch::Changes Changes;
			// Whether the rows came with a revision. Then there is no need to look whether those
			// the watch does not know are others.
			bool Revised = false;
			// Unset without shadows.
			std::optional<SunFall> Sun;
			// Whether a change shows wherever it is.
			bool Everywhere = false;
			// Rows that look otherwise each time though nothing in them changes.
			std::span<const uint32_t> Moving = {};
		};

		// Takes up what changed. Once after each `SceneRowWatch::Observe`, or else what was asked
		// about the frames before is no longer to be relied on.
		void Follow(const Scene &scene);

		// Whether a picture may have changed by it. The rows have to be there still.
		bool ShowsIn(const CaptureSight &sight) const;

		// Whether the shadow of a changed row may fall in the light of a lamp.
		bool ShadesIn(const core::Vector3 &lamp, float range) const;

		// Whether nothing changed at all.
		bool Empty() const {
			return !Everything && Traces.empty();
		}

	  private:
		// A changed row as it was or is.
		struct Trace {
			const scene::DrawInstance *Row = nullptr;
			core::AABB Shade;
			// How far its shadow goes, or less than nothing if it has none.
			float Reach = -1.0f;
		};
		// The traces of one stretch together, so that a mirror far from all of them asks once.
		struct Block {
			core::AABB Body, Shade;
			float Reach = -1.0f;
		};
		static constexpr size_t BLOCK = 32;

		void Add(const scene::DrawInstance &row, const std::optional<SunFall> &sun);
		// Adds the rows whose bones moved while they did not.
		void AddPosed(const Scene &scene, const std::optional<SunFall> &sun);
		void ListSkinned(const Scene &scene);

		std::vector<Trace> Traces;
		std::vector<Block> Blocks;
		core::Vector3 Way;
		bool Everything = true;

		std::vector<core::CFrame> Joints;
		std::vector<uint32_t> Skinned;
		bool SkinnedReady = false;
		// Of the last list, if neither the watch nor a revision told of it.
		std::optional<uint64_t> Signature;
	};
}
