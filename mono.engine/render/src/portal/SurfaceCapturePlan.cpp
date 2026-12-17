#include "portal/SurfaceCapturePlan.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace engine::render {
	namespace {
		bool Finite(const glm::mat4 &matrix) {
			for (int column = 0; column < 4; ++column) {
				for (int row = 0; row < 4; ++row) {
					if (!std::isfinite(matrix[column][row])) {
						return false;
					}
				}
			}
			return true;
		}

		// Which mirror of the request stands in each slot, or NO_SURFACE_CAPTURE.
		using MirrorSlots = std::array<uint16_t, scene::MAX_SURFACES>;

		// One camera on the path from the view to the capture being planned.
		struct PathLevel {
			core::CFrame Frame;
			glm::mat4 ViewProjection{1};
			uint32_t Width = 0;
			uint32_t Height = 0;
			// Captures and mirror captures this camera may still nest.
			uint32_t Depth = 0;
			uint32_t MirrorDepth = 0;
			// The slot the walk looks at next.
			uint32_t NextSlot = 0;
			// The mirror this camera reflects, which its own picture leaves out.
			int16_t Arrival = -1;
			// The capture this camera belongs to, or NO_SURFACE_CAPTURE for the view.
			uint16_t Capture = NO_SURFACE_CAPTURE;
		};

		// The camera `mirror` reflects `level` into, when it is in view and has a picture.
		std::optional<scene::MirrorEye> VisibleReflection(const PathLevel &level, const SurfaceView &mirror) {
			if (!graph::VisiblePane(
					level.ViewProjection, mirror.PaneCentre, mirror.PaneFirst, mirror.PaneSecond
				)) {
				return std::nullopt;
			}
			scene::SurfacePane pane;
			pane.Centre = mirror.PaneCentre;
			pane.Normal = mirror.PaneNormal;
			pane.First = mirror.PaneFirst;
			pane.Second = mirror.PaneSecond;
			pane.NearPlane = mirror.PaneNear;
			pane.FarPlane = mirror.PaneFar;
			pane.DoubleSided = mirror.DoubleSided;
			const auto reflected = scene::ReflectCamera(pane, level.Frame, {});
			if (!reflected.Renders) {
				return std::nullopt;
			}
			return reflected;
		}

		uint32_t ExtentOn(const PathLevel &level, const SurfaceView &mirror) {
			return PaneScreenExtent(
				level.ViewProjection,
				mirror.PaneCentre,
				mirror.PaneFirst,
				mirror.PaneSecond,
				level.Width,
				level.Height
			);
		}

		// Sized to the pane's footprint on the image it appears in, with the
		// authored size as the ceiling and the parent's image as the bound.
		void SizeCapture(
			const PathLevel &level,
			const SurfaceView &mirror,
			uint32_t held,
			uint32_t &width,
			uint32_t &height
		) {
			const uint32_t authored = std::max(mirror.Width, mirror.Height);
			const uint32_t extent = MirrorCaptureExtent(authored, ExtentOn(level, mirror), held);
			width = mirror.Width;
			height = mirror.Height;
			if (extent < authored) {
				width = std::max(1u, uint32_t(uint64_t(mirror.Width) * extent / authored));
				height = std::max(1u, uint32_t(uint64_t(mirror.Height) * extent / authored));
			}
			if (width > level.Width || height > level.Height) {
				if (uint64_t(width) * level.Height > uint64_t(height) * level.Width) {
					height = std::max(1u, uint32_t(uint64_t(height) * level.Width / width));
					width = level.Width;
				} else {
					width = std::max(1u, uint32_t(uint64_t(width) * level.Height / height));
					height = level.Height;
				}
			}
		}

		// Empties the slots of `mirrors` whose root capture does not fit `limit`.
		void LimitRoots(
			const SurfaceCaptureRequest &request, const PathLevel &view, uint32_t limit, MirrorSlots &mirrors
		) {
			static thread_local std::vector<std::pair<uint32_t, uint16_t>> ranked;
			ranked.clear();
			for (size_t slot = 0; slot < mirrors.size(); ++slot) {
				if (mirrors[slot] != NO_SURFACE_CAPTURE) {
					const SurfaceView &mirror = request.Mirrors[mirrors[slot]];
					if (VisibleReflection(view, mirror)) {
						ranked.emplace_back(ExtentOn(view, mirror), uint16_t(slot));
					}
				}
			}
			if (ranked.size() <= limit) {
				return;
			}
			std::nth_element(
				ranked.begin(),
				ranked.begin() + limit,
				ranked.end(),
				[](const auto &left, const auto &right) {
					return left.first != right.first ? left.first > right.first : left.second < right.second;
				}
			);
			for (size_t index = limit; index < ranked.size(); ++index) {
				mirrors[ranked[index].second] = NO_SURFACE_CAPTURE;
			}
		}

		uint64_t MixCaptureFloat(uint64_t signature, float value) {
			return scene::MixSignature(signature, std::bit_cast<uint32_t>(value));
		}

		uint64_t MixCaptureVector(uint64_t signature, const core::Vector3 &value) {
			signature = MixCaptureFloat(signature, value.X);
			signature = MixCaptureFloat(signature, value.Y);
			return MixCaptureFloat(signature, value.Z);
		}

		uint64_t MixCaptureFrame(uint64_t signature, const core::CFrame &value) {
			signature = MixCaptureVector(signature, value.Position);
			signature = MixCaptureFloat(signature, value.QuaternionX);
			signature = MixCaptureFloat(signature, value.QuaternionY);
			signature = MixCaptureFloat(signature, value.QuaternionZ);
			return MixCaptureFloat(signature, value.QuaternionW);
		}

		uint64_t MixCaptureMatrix(uint64_t signature, const glm::mat4 &value) {
			for (int column = 0; column < 4; ++column)
				for (int row = 0; row < 4; ++row)
					signature = MixCaptureFloat(signature, value[column][row]);
			return signature;
		}
	}

	uint32_t MirrorCaptureExtent(uint32_t authored, uint32_t needed, uint32_t held) {
		const uint32_t floor = std::max(needed, MIN_MIRROR_CAPTURE_EXTENT);
		uint32_t extent = authored;
		while (extent / 2 >= floor) {
			extent /= 2;
		}
		if (held > extent && held <= authored && uint64_t(needed) * 4 > held) {
			return held;
		}
		return extent;
	}

	uint32_t PaneScreenExtent(
		const glm::mat4 &viewProjection,
		const core::Vector3 &centre,
		const core::Vector3 &first,
		const core::Vector3 &second,
		uint32_t width,
		uint32_t height
	) {
		float least[2] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
		float most[2] = {-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max()};
		for (const float a : {-1.0f, 1.0f}) {
			for (const float b : {-1.0f, 1.0f}) {
				const core::Vector3 corner = centre + first * a + second * b;
				const glm::vec4 clip = viewProjection * glm::vec4(corner.X, corner.Y, corner.Z, 1.0f);
				if (!(clip.w > 1.0e-6f)) {
					return UINT32_MAX;
				}
				for (int axis = 0; axis < 2; ++axis) {
					const float ndc = clip[axis] / clip.w;
					least[axis] = std::min(least[axis], ndc);
					most[axis] = std::max(most[axis], ndc);
				}
			}
		}
		const float across = (most[0] - least[0]) * 0.5f * float(width);
		const float down = (most[1] - least[1]) * 0.5f * float(height);
		const float extent = std::ceil(std::max(across, down));
		if (!std::isfinite(extent) || extent >= float(UINT32_MAX)) {
			return UINT32_MAX;
		}
		return uint32_t(extent);
	}

	bool CaptureSlotBounds::Build(
		std::span<const scene::DrawInstance> instances, std::span<const uint32_t> packed, uint32_t count
	) {
		ENGINE_PROFILE_CAT("bound capture slots", core::ProfileCategory::Portals);
		Clear();
		if (count > packed.size()) {
			return false;
		}
		Slots.reserve(count);
		for (uint32_t slot = 0; slot < count; ++slot) {
			if (packed[slot] >= instances.size()) {
				Clear();
				return false;
			}
			Add(graph::BoundsOf(instances[packed[slot]]));
		}
		return true;
	}

	void CaptureSlotBounds::Clear() {
		Slots.clear();
		Blocks.clear();
	}

	void CaptureSlotBounds::Add(const core::AABB &box) {
		if (Slots.size() % BLOCK == 0) {
			Blocks.push_back(box);
		} else {
			Blocks.back() = Blocks.back().Union(box);
		}
		Slots.push_back(box);
	}

	uint32_t CullCaptureSlots(
		const CaptureSlotBounds &bounds, const graph::Frustum &frustum, std::vector<uint8_t> &mask
	) {
		const size_t count = bounds.Slots.size();
		mask.assign(count, 0u);
		uint32_t seen = 0;
		for (size_t block = 0; block < bounds.Blocks.size(); ++block) {
			if (!frustum.Intersects(bounds.Blocks[block])) {
				continue;
			}
			const size_t first = block * CaptureSlotBounds::BLOCK;
			const size_t last = std::min(first + CaptureSlotBounds::BLOCK, count);
			for (size_t slot = first; slot < last; ++slot) {
				if (frustum.Intersects(bounds.Slots[slot])) {
					mask[slot] = 1u;
					++seen;
				}
			}
		}
		return seen;
	}

	uint64_t SurfaceCaptureSignature(const SurfaceCaptureRequest &request) {
		ENGINE_PROFILE_CAT("surface capture signature", core::ProfileCategory::Portals);
		uint64_t signature = 0;
		signature = MixCaptureFrame(signature, request.Frame);
		signature = MixCaptureMatrix(signature, request.Projection);
		signature = scene::MixSignature(signature, request.PixelBudget);
		signature = scene::MixSignature(signature, request.Width);
		signature = scene::MixSignature(signature, request.Height);
		signature = scene::MixSignature(signature, request.Depth);
		signature = scene::MixSignature(signature, request.MirrorDepth);
		signature = scene::MixSignature(signature, request.RootLimit);
		signature = scene::MixSignature(signature, request.Held.size());
		for (const uint32_t held : request.Held) {
			signature = scene::MixSignature(signature, held);
		}
		signature = scene::MixSignature(signature, request.Mirrors.size());
		for (const SurfaceView &mirror : request.Mirrors) {
			signature = scene::MixSignature(signature, static_cast<uint16_t>(mirror.Index));
			signature = MixCaptureFrame(signature, mirror.Frame);
			signature = MixCaptureVector(signature, mirror.PaneCentre);
			signature = MixCaptureVector(signature, mirror.PaneNormal);
			signature = MixCaptureVector(signature, mirror.PaneFirst);
			signature = MixCaptureVector(signature, mirror.PaneSecond);
			signature = MixCaptureFloat(signature, mirror.PaneNear);
			signature = MixCaptureFloat(signature, mirror.PaneFar);
			signature = MixCaptureMatrix(signature, mirror.Projection);
			signature = scene::MixSignature(signature, mirror.Width);
			signature = scene::MixSignature(signature, mirror.Height);
			signature = scene::MixSignature(signature, mirror.DoubleSided);
		}
		return signature;
	}

	bool OrderCaptureTransparency(
		std::span<const scene::DrawInstance> instances,
		std::span<const uint32_t> packed,
		uint32_t first,
		uint32_t count,
		const core::Vector3 &eye,
		std::vector<CaptureBlendSlot> &output
	) {
		ENGINE_PROFILE_CAT("order capture transparency", core::ProfileCategory::Portals);
		output.clear();
		if (uint64_t(first) + count > packed.size()) {
			return false;
		}
		for (uint32_t offset = 0; offset < count; ++offset) {
			const uint32_t slot = first + offset;
			const uint32_t source = packed[slot];
			if (source >= instances.size()) {
				output.clear();
				return false;
			}
			const float distance = (instances[source].Frame.Position - eye).MagnitudeSquared();
			if (!std::isfinite(distance)) {
				output.clear();
				return false;
			}
			output.push_back({slot, source, distance});
		}
		std::sort(output.begin(), output.end(), [](const auto &left, const auto &right) {
			if (left.DistanceSquared != right.DistanceSquared) {
				return left.DistanceSquared > right.DistanceSquared;
			}
			if (left.Source != right.Source) {
				return left.Source < right.Source;
			}
			return left.Slot < right.Slot;
		});
		return true;
	}

	SurfaceCaptureStatus PlanSurfaceCaptures(const SurfaceCaptureRequest &request, SurfaceCapturePlan &plan) {
		ENGINE_PROFILE_CAT("plan surface captures", core::ProfileCategory::Portals);
		const auto refuse = [&plan](SurfaceCaptureStatus status) {
			plan.Entries.clear();
			plan.Postorder.clear();
			plan.Roots.fill(NO_SURFACE_CAPTURE);
			plan.Pixels = 0;
			return status;
		};
		refuse(SurfaceCaptureStatus::Ok);
		if (request.Width == 0 || request.Height == 0 || request.Depth > MAX_CAPTURE_DEPTH ||
			request.MirrorDepth > MAX_CAPTURE_DEPTH || !Finite(request.Projection) ||
			!Finite(request.Frame.ToMatrix())) {
			return SurfaceCaptureStatus::Invalid;
		}
		MirrorSlots mirrors;
		mirrors.fill(NO_SURFACE_CAPTURE);
		for (size_t index = 0; index < request.Mirrors.size(); ++index) {
			const int16_t slot = request.Mirrors[index].Index;
			if (slot < 0 || size_t(slot) >= mirrors.size() || index >= NO_SURFACE_CAPTURE ||
				mirrors[slot] != NO_SURFACE_CAPTURE) {
				return SurfaceCaptureStatus::Invalid;
			}
			mirrors[slot] = uint16_t(index);
		}

		std::array<PathLevel, MAX_CAPTURE_DEPTH> path;
		size_t levels = 0;
		path[levels++] = {
			.Frame = request.Frame,
			.ViewProjection = request.Projection * glm::inverse(request.Frame.ToMatrix()),
			.Width = request.Width,
			.Height = request.Height,
			.Depth = request.Depth,
			.MirrorDepth = request.MirrorDepth,
		};
		// The slots the view's own walk may capture; nested captures see every mirror.
		MirrorSlots roots = mirrors;
		if (request.RootLimit < request.Mirrors.size()) {
			LimitRoots(request, path[0], request.RootLimit, roots);
		}

		while (levels > 0) {
			PathLevel &level = path[levels - 1];
			const bool root = level.Capture == NO_SURFACE_CAPTURE;
			if (level.NextSlot == mirrors.size() || level.MirrorDepth == 0) {
				// Every child is recorded, so the capture itself can be.
				if (!root) {
					plan.Postorder.push_back(level.Capture);
				}
				--levels;
				continue;
			}
			const auto slot = int16_t(level.NextSlot++);
			const uint16_t source = root ? roots[slot] : mirrors[slot];
			if (source == NO_SURFACE_CAPTURE || slot == level.Arrival) {
				continue;
			}
			const SurfaceView &mirror = request.Mirrors[source];
			const auto reflected = VisibleReflection(level, mirror);
			if (!reflected) {
				continue;
			}
			// Only the view itself can be out of depth here: a capture with none
			// left is recorded without entering the path.
			if (level.Depth == 0) {
				return refuse(SurfaceCaptureStatus::BudgetExceeded);
			}

			const auto matrices = scene::ResolveSurfaceCamera(
				reflected->Frame, scene::SurfaceProjection(reflected->Lens, reflected->Frame)
			);
			uint32_t width = 0;
			uint32_t height = 0;
			SizeCapture(
				level,
				mirror,
				root && size_t(slot) < request.Held.size() ? request.Held[slot] : 0,
				width,
				height
			);
			if (!Finite(matrices.ViewProjection) || width == 0 || height == 0) {
				return refuse(SurfaceCaptureStatus::Invalid);
			}
			const uint64_t pixels = uint64_t(width) * height;
			if (plan.Entries.size() == MAX_SURFACE_CAPTURES || pixels > request.PixelBudget - plan.Pixels) {
				return refuse(SurfaceCaptureStatus::BudgetExceeded);
			}
			plan.Pixels += pixels;
			const auto index = uint16_t(plan.Entries.size());
			const int16_t rootSlot = root ? slot : plan.Entries[level.Capture].RootSlot;
			SurfaceCaptureEntry &entry = plan.Entries.emplace_back();
			entry.Children.fill(NO_SURFACE_CAPTURE);
			entry.Frame = reflected->Frame;
			entry.Matrices = matrices;
			entry.Width = width;
			entry.Height = height;
			entry.Depth = request.Depth - level.Depth + 1;
			entry.Source = source;
			entry.Slot = slot;
			entry.Arrival = slot;
			entry.RootSlot = rootSlot;
			if (root) {
				plan.Roots[slot] = index;
			} else {
				plan.Entries[level.Capture].Children[slot] = index;
			}
			if (level.Depth == 1) {
				plan.Postorder.push_back(index);
				continue;
			}
			path[levels++] = {
				.Frame = entry.Frame,
				.ViewProjection = entry.Matrices.Projection * glm::inverse(entry.Frame.ToMatrix()),
				.Width = width,
				.Height = height,
				.Depth = level.Depth - 1,
				.MirrorDepth = level.MirrorDepth - 1,
				.Arrival = slot,
				.Capture = index,
			};
		}
		core::FrameGraph::Count(
			"surface captures", core::ProfileCategory::Portals, static_cast<double>(plan.Entries.size())
		);
		core::FrameGraph::Count(
			"surface capture pixels", core::ProfileCategory::Portals, static_cast<double>(plan.Pixels)
		);
		return SurfaceCaptureStatus::Ok;
	}
}
