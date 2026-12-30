#include "capture/RowChangeSight.hpp"

#include "portal/SurfaceCapturePlan.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>

namespace engine::render {
	namespace {
		core::AABB Grown(const core::AABB &box, float by) {
			const core::Vector3 room{by, by, by};
			return {box.Minimum - room, box.Maximum + room};
		}

		// The box a row stays in. Bones and an authored shader take it out of its own, as far as
		// `graph::MaySee` says.
		core::AABB ReachOf(const scene::DrawInstance &row) {
			const core::AABB box = graph::BoundsOf(row);
			if (row.SkinCount == 0 && !row.Shader.IsValid()) return box;
			const float reach = 2.0f * row.HalfExtent.Magnitude();
			return box.Union(Grown({row.Frame.Position, row.Frame.Position}, reach));
		}

		bool Casts(const scene::DrawInstance &row) {
			return row.CastShadow && row.Transparency < 1.0f;
		}

		// How far a box goes along `way` until it has left `ground` for good.
		float LeavesAfter(const core::AABB &box, const core::Vector3 &way, const core::AABB &ground) {
			float after = std::numeric_limits<float>::max();
			const auto axis = [&](float along, float low, float high, float least, float most) {
				if (along > 0.0f)
					after = std::min(after, (most - low) / along);
				else if (along < 0.0f)
					after = std::min(after, (high - least) / -along);
			};
			axis(way.X, box.Minimum.X, box.Maximum.X, ground.Minimum.X, ground.Maximum.X);
			axis(way.Y, box.Minimum.Y, box.Maximum.Y, ground.Minimum.Y, ground.Maximum.Y);
			axis(way.Z, box.Minimum.Z, box.Maximum.Z, ground.Minimum.Z, ground.Maximum.Z);
			return after;
		}

		bool SamePose(std::span<const core::CFrame> now, std::span<const core::CFrame> before) {
			static_assert(std::is_trivially_copyable_v<core::CFrame>);
			return now.size() == before.size() &&
				   (now.empty() || std::memcmp(now.data(), before.data(), now.size_bytes()) == 0);
		}

		// The bones of a row, or none if they are not all there.
		std::span<const core::CFrame>
		BonesOf(const scene::DrawInstance &row, std::span<const core::CFrame> joints) {
			if (size_t(row.SkinFirst) + row.SkinCount > joints.size()) return {};
			return joints.subspan(row.SkinFirst, row.SkinCount);
		}
	}

	void RowChangeSight::Add(const scene::DrawInstance &row, const std::optional<SunFall> &sun) {
		const core::AABB body = ReachOf(row);
		Trace &trace = Traces.emplace_back();
		trace.Row = &row;
		if (sun && Casts(row)) {
			trace.Shade = Grown(body, sun->Margin);
			trace.Reach = sun->Reach;
			// It may stand beside the ground already, and still shades itself.
			if (sun->Ground)
				trace.Reach = std::clamp(LeavesAfter(trace.Shade, sun->Way, *sun->Ground), 0.0f, trace.Reach);
		}
		if (Traces.size() % BLOCK == 1) {
			Blocks.push_back({body, trace.Shade, trace.Reach});
			return;
		}
		Block &block = Blocks.back();
		block.Body = block.Body.Union(body);
		if (trace.Reach < 0.0f) return;
		block.Shade = block.Reach < 0.0f ? trace.Shade : block.Shade.Union(trace.Shade);
		block.Reach = std::max(block.Reach, trace.Reach);
	}

	void RowChangeSight::ListSkinned(const Scene &scene) {
		if (SkinnedReady) return;
		Skinned.clear();
		for (size_t index = 0; index < scene.Rows.size(); ++index)
			if (scene.Rows[index].SkinCount != 0) Skinned.push_back(uint32_t(index));
		SkinnedReady = true;
	}

	void RowChangeSight::AddPosed(const Scene &scene, const std::optional<SunFall> &sun) {
		if (SamePose(scene.Joints, Joints)) return;
		for (const uint32_t index : Skinned) {
			const scene::DrawInstance &row = scene.Rows[index];
			const std::span<const core::CFrame> bones = BonesOf(row, scene.Joints);
			if (!bones.empty() && SamePose(bones, BonesOf(row, Joints))) continue;
			if (Traces.size() == 2 * MAXIMUM_ROWS) {
				Everything = true;
				return;
			}
			Add(row, sun);
		}
	}

	void RowChangeSight::Follow(const Scene &scene) {
		ENGINE_PROFILE_CAT("follow changed rows", core::ProfileCategory::Portals);
		const SceneRowWatch::Changes &changes = scene.Changes;
		Traces.clear();
		Blocks.clear();
		Everything = false;
		Way = scene.Sun ? scene.Sun->Way : core::Vector3{};
		// A row that only moved has the bones it had.
		SkinnedReady = SkinnedReady && changes.Known && changes.PlacedOnly;
		if (changes.Told) {
			Signature.reset();
			Everything = changes.Came.size() > MAXIMUM_ROWS || changes.Gone.size() > MAXIMUM_ROWS;
		} else if (scene.Revised) {
			Signature.reset();
			Everything = true;
		} else {
			// Too many to compare one by one, but they may all be what they were.
			ENGINE_DELTA("render.rows.sign");
			const uint64_t signature = scene::SignatureOf(scene.Rows);
			Everything = std::exchange(Signature, signature) != signature;
		}
		if (!Everything) {
			std::optional<SunFall> sun = scene.Sun;
			if (!scene.Joints.empty()) {
				ListSkinned(scene);
				// Bones reach out of what the rows are bounded by.
				if (sun && sun->Ground)
					for (const uint32_t index : Skinned)
						sun->Ground = sun->Ground->Union(ReachOf(scene.Rows[index]));
			}
			for (const scene::DrawInstance &row : changes.Gone)
				Add(row, sun);
			for (const uint32_t index : changes.Came)
				Add(scene.Rows[index], sun);
			if (!scene.Joints.empty()) AddPosed(scene, sun);
			Everything = Everything || scene.Moving.size() > MAXIMUM_ROWS;
			if (!Everything)
				for (const uint32_t index : scene.Moving)
					Add(scene.Rows[index], sun);
			Everything = Everything || (scene.Everywhere && !Traces.empty());
		}
		Joints.assign(scene.Joints.begin(), scene.Joints.end());
	}

	bool RowChangeSight::ShadesIn(const core::Vector3 &lamp, float range) const {
		if (Everything) return true;
		const auto near = [&](const core::AABB &box) {
			const core::Vector3 at{
				std::clamp(lamp.X, box.Minimum.X, box.Maximum.X),
				std::clamp(lamp.Y, box.Minimum.Y, box.Maximum.Y),
				std::clamp(lamp.Z, box.Minimum.Z, box.Maximum.Z)
			};
			return (at - lamp).MagnitudeSquared() <= range * range;
		};
		for (size_t block = 0; block < Blocks.size(); ++block) {
			if (!near(Blocks[block].Body)) continue;
			const size_t first = block * BLOCK, last = std::min(first + BLOCK, Traces.size());
			for (size_t at = first; at < last; ++at)
				if (Casts(*Traces[at].Row) && near(ReachOf(*Traces[at].Row))) return true;
		}
		return false;
	}

	bool RowChangeSight::ShowsIn(const CaptureSight &sight) const {
		if (Everything) return true;
		const graph::Frustum &frustum = sight.Frustum;
		for (size_t block = 0; block < Blocks.size(); ++block) {
			const Block &all = Blocks[block];
			const bool bodies = frustum.Intersects(all.Body);
			const bool shades = all.Reach >= 0.0f && frustum.IntersectsAlong(all.Shade, Way, all.Reach);
			if (!bodies && !shades) continue;
			const size_t first = block * BLOCK, last = std::min(first + BLOCK, Traces.size());
			for (size_t at = first; at < last; ++at) {
				const Trace &trace = Traces[at];
				if (bodies && sight.Sees(*trace.Row)) return true;
				if (shades && trace.Reach >= 0.0f && frustum.IntersectsAlong(trace.Shade, Way, trace.Reach))
					return true;
			}
		}
		return false;
	}
}
