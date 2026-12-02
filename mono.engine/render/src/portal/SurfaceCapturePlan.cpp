#include "portal/SurfaceCapturePlan.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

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
		struct Source {
			uint16_t Index = NO_SURFACE_CAPTURE;
			SurfaceCaptureKind Kind = SurfaceCaptureKind::Mirror;
		};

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
		ENGINE_PROFILE_CAT("bound capture slots", core::ProfileCategory::Render);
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
		ENGINE_PROFILE_CAT("surface capture signature", core::ProfileCategory::Render);
		uint64_t signature = 0;
		signature = MixCaptureFrame(signature, request.Frame);
		signature = MixCaptureMatrix(signature, request.Projection);
		signature = scene::MixSignature(signature, request.PixelBudget);
		signature = scene::MixSignature(signature, request.Width);
		signature = scene::MixSignature(signature, request.Height);
		signature = scene::MixSignature(signature, request.Depth);
		signature = scene::MixSignature(signature, request.MirrorDepth);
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
		signature = scene::MixSignature(signature, request.Portals.size());
		for (const PortalView &portal : request.Portals) {
			signature = scene::MixSignature(signature, static_cast<uint16_t>(portal.Index));
			signature = scene::MixSignature(signature, portal.ExternalImage);
			signature = scene::MixSignature(signature, static_cast<uint16_t>(portal.Partner));
			signature = MixCaptureVector(signature, portal.Centre);
			signature = MixCaptureVector(signature, portal.Normal);
			signature = MixCaptureVector(signature, portal.First);
			signature = MixCaptureVector(signature, portal.Second);
			signature = MixCaptureFrame(signature, portal.Warp.Frame);
			signature = MixCaptureVector(signature, portal.Warp.Origin);
			signature = MixCaptureFloat(signature, portal.Warp.Scale);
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
		ENGINE_PROFILE("order capture transparency");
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
		ENGINE_PROFILE("plan surface captures");
		plan.Entries.clear();
		plan.Postorder.clear();
		plan.Roots.fill(NO_SURFACE_CAPTURE);
		plan.Pixels = 0;
		if (request.Width == 0 || request.Height == 0 || request.Depth > 32 || request.MirrorDepth > 32 ||
			!Finite(request.Projection) || !Finite(request.Frame.ToMatrix())) {
			return SurfaceCaptureStatus::Invalid;
		}
		std::array<Source, scene::MAX_SURFACES> sources;
		const auto put = [&](int16_t slot, size_t index, SurfaceCaptureKind kind) {
			if (slot < 0 || size_t(slot) >= sources.size() || index >= NO_SURFACE_CAPTURE ||
				sources[slot].Index != NO_SURFACE_CAPTURE) {
				return false;
			}
			sources[slot] = {uint16_t(index), kind};
			return true;
		};
		for (size_t index = 0; index < request.Mirrors.size(); ++index) {
			if (!put(request.Mirrors[index].Index, index, SurfaceCaptureKind::Mirror)) {
				return SurfaceCaptureStatus::Invalid;
			}
		}
		for (size_t index = 0; index < request.Portals.size(); ++index) {
			if (!put(request.Portals[index].Index, index, SurfaceCaptureKind::Portal)) {
				return SurfaceCaptureStatus::Invalid;
			}
		}
		SurfaceCaptureStatus status = SurfaceCaptureStatus::Ok;
		const auto visit = [&](auto &&self,
							   const core::CFrame &frame,
							   const glm::mat4 &projection,
							   uint32_t width,
							   uint32_t height,
							   uint32_t depth,
							   uint32_t mirrorDepth,
							   int16_t arrival,
							   uint16_t parent) -> void {
			// A terminal capture has no children. Keep scanning only for a root
			// request with zero depth, which must still refuse visible captures.
			if (depth == 0 && parent != NO_SURFACE_CAPTURE) {
				return;
			}
			const glm::mat4 viewProjection = projection * glm::inverse(frame.ToMatrix());
			for (size_t slot = 0; slot < sources.size() && status == SurfaceCaptureStatus::Ok; ++slot) {
				const Source source = sources[slot];
				if (source.Index == NO_SURFACE_CAPTURE || int16_t(slot) == arrival) {
					continue;
				}
				if (source.Kind == SurfaceCaptureKind::Mirror && mirrorDepth == 0) {
					continue;
				}
				SurfaceCaptureEntry entry;
				entry.Children.fill(NO_SURFACE_CAPTURE);
				entry.Kind = source.Kind;
				entry.Source = source.Index;
				entry.Slot = int16_t(slot);
				entry.RootSlot = parent == NO_SURFACE_CAPTURE ? int16_t(slot) : plan.Entries[parent].RootSlot;
				entry.Depth = request.Depth - depth + 1;
				entry.Width = width;
				entry.Height = height;
				if (source.Kind == SurfaceCaptureKind::Portal) {
					const auto &portal = request.Portals[source.Index];
					if (portal.ExternalImage ||
						!graph::VisiblePane(viewProjection, portal.Centre, portal.First, portal.Second)) {
						continue;
					}
					entry.Frame = portal.Warp.Place(frame);
					const float side = (frame.Position - portal.Centre).Dot(portal.Normal);
					const auto outward = portal.Normal * (side >= 0 ? 1.0f : -1.0f);
					const auto normal = portal.Warp.Rotate(outward) * -1.0f;
					const auto point = portal.Warp.Point(portal.Centre) -
									   normal * scene::PortalClipBias(portal.Warp.Length(std::abs(side)));
					entry.Matrices = scene::ResolveSurfaceCamera(
						entry.Frame,
						scene::ObliqueProjection(projection, entry.Frame, normal, normal.Dot(point))
					);
					entry.Arrival = portal.Partner;
				} else {
					const auto &mirror = request.Mirrors[source.Index];
					if (!graph::VisiblePane(
							viewProjection, mirror.PaneCentre, mirror.PaneFirst, mirror.PaneSecond
						)) {
						continue;
					}
					scene::SurfacePane pane;
					pane.Centre = mirror.PaneCentre;
					pane.Normal = mirror.PaneNormal;
					pane.First = mirror.PaneFirst;
					pane.Second = mirror.PaneSecond;
					pane.NearPlane = mirror.PaneNear;
					pane.FarPlane = mirror.PaneFar;
					pane.DoubleSided = mirror.DoubleSided;
					const auto reflected = scene::ReflectCamera(pane, frame, {});
					if (!reflected.Renders) {
						continue;
					}
					entry.Frame = reflected.Frame;
					entry.Matrices = scene::ResolveSurfaceCamera(
						entry.Frame, scene::SurfaceProjection(reflected.Lens, entry.Frame)
					);
					// Sized to the pane's footprint on the image it appears in,
					// with the authored size as the ceiling.
					const uint32_t authored = std::max(mirror.Width, mirror.Height);
					const uint32_t held =
						parent == NO_SURFACE_CAPTURE && slot < request.Held.size() ? request.Held[slot] : 0;
					const uint32_t extent = MirrorCaptureExtent(
						authored,
						PaneScreenExtent(
							viewProjection, mirror.PaneCentre, mirror.PaneFirst, mirror.PaneSecond, width, height
						),
						held
					);
					entry.Width = mirror.Width;
					entry.Height = mirror.Height;
					if (extent < authored) {
						entry.Width = std::max(1u, uint32_t(uint64_t(mirror.Width) * extent / authored));
						entry.Height = std::max(1u, uint32_t(uint64_t(mirror.Height) * extent / authored));
					}
					if (entry.Width > width || entry.Height > height) {
						if (uint64_t(entry.Width) * height > uint64_t(entry.Height) * width) {
							entry.Height =
								std::max(1u, uint32_t(uint64_t(entry.Height) * width / entry.Width));
							entry.Width = width;
						} else {
							entry.Width =
								std::max(1u, uint32_t(uint64_t(entry.Width) * height / entry.Height));
							entry.Height = height;
						}
					}
					entry.Arrival = int16_t(slot);
				}
				if (depth == 0) {
					if (parent == NO_SURFACE_CAPTURE) {
						status = SurfaceCaptureStatus::BudgetExceeded;
					}
					continue;
				}
				if (!Finite(entry.Matrices.ViewProjection) || entry.Width == 0 || entry.Height == 0) {
					status = SurfaceCaptureStatus::Invalid;
					break;
				}
				const uint64_t pixels = uint64_t(entry.Width) * entry.Height;
				if (plan.Entries.size() == MAX_SURFACE_CAPTURES ||
					pixels > request.PixelBudget - plan.Pixels) {
					status = SurfaceCaptureStatus::BudgetExceeded;
					break;
				}
				plan.Pixels += pixels;
				const uint16_t index = uint16_t(plan.Entries.size());
				plan.Entries.push_back(entry);
				if (parent == NO_SURFACE_CAPTURE) {
					plan.Roots[slot] = index;
				} else {
					plan.Entries[parent].Children[slot] = index;
				}
				self(
					self,
					entry.Frame,
					entry.Matrices.Projection,
					entry.Width,
					entry.Height,
					depth - 1,
					mirrorDepth - uint32_t(source.Kind == SurfaceCaptureKind::Mirror),
					entry.Arrival,
					index
				);
				plan.Postorder.push_back(index);
			}
		};
		visit(
			visit,
			request.Frame,
			request.Projection,
			request.Width,
			request.Height,
			request.Depth,
			request.MirrorDepth,
			-1,
			NO_SURFACE_CAPTURE
		);
		if (status != SurfaceCaptureStatus::Ok) {
			plan.Entries.clear();
			plan.Postorder.clear();
			plan.Roots.fill(NO_SURFACE_CAPTURE);
			plan.Pixels = 0;
		}
		return status;
	}
}
