// Picks what a local light's shadow map draws. See `LampCasters.hpp`.

#include "LampCasters.hpp"

#include "bodies/BodyField.hpp"
#include "groups/InstanceGroups.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::render {
	namespace {
		constexpr uint32_t ALWAYS = 0x80000000u;
		// Drawing a few equal things too many costs less than a further draw.
		constexpr uint32_t LARGEST_GAP = 16;

		// Whether the box of a slot says where it is drawn.
		bool Bounded(RendererAccess::Impl &state, uint32_t slot, std::span<const uint32_t> residents) {
			const std::vector<uint32_t> &skins = state.SlotAt(state.ActiveSlot).SkinOffsets;
			if (slot >= state.SlotBox.size() || slot >= residents.size() ||
				(state.Bodies != nullptr && state.Bodies->CarrierAt(slot) != nullptr) ||
				(residents[slot] < skins.size() && skins[residents[slot]] != UINT32_MAX))
				return false;
			// The box of a group has room for what a shader does.
			if (state.Groups != nullptr && state.Groups->CarrierAt(slot) != nullptr) return true;
			const core::Name shader = state.SlotShader[slot];
			if (!shader.IsValid()) return true;
			const auto variant =
				state.ShaderVariants.find(state.ShaderVariantKey(shader, state.SlotShaderOwner[slot]));
			return variant == state.ShaderVariants.end() || !variant->second.BendsShadow();
		}
	}

	LampCasters::LampCasters(
		RendererAccess::Impl &state,
		uint32_t reflected,
		uint32_t surfaceFirst,
		uint32_t surface,
		const glm::vec4 &positionAndRange,
		uint32_t texels
	)
		: State(state), Reflected(reflected), Texels(texels) {
		if (!(positionAndRange.w > 0.0f)) return;
		ENGINE_PROFILE_CAT("lamp casters", core::ProfileCategory::Render);
		const std::vector<uint32_t> &residents = state.SlotAt(state.ActiveSlot).InstanceIndices;
		const core::Vector3 lamp{positionAndRange.x, positionAndRange.y, positionAndRange.z};
		const auto touches = [&](const core::AABB &box) {
			const core::Vector3 nearest{
				std::clamp(lamp.X, box.Minimum.X, box.Maximum.X),
				std::clamp(lamp.Y, box.Minimum.Y, box.Maximum.Y),
				std::clamp(lamp.Z, box.Minimum.Z, box.Maximum.Z),
			};
			return (nearest - lamp).MagnitudeSquared() <= positionAndRange.w * positionAndRange.w;
		};
		ENGINE_DELTA("render.lamps.casters.find");
		if (state.SlotsTouching(touches, Slots)) {
			size_t casting = 0;
			for (const uint32_t slot : Slots)
				if (slot < reflected || (slot >= surfaceFirst && slot - surfaceFirst < surface))
					Slots[casting++] = slot | (Bounded(state, slot, residents) ? 0u : ALWAYS);
			Slots.resize(casting);
			return;
		}
		const auto look = [&](uint32_t first, uint32_t count) {
			for (uint32_t slot = first; slot < first + count; ++slot) {
				if (slot < state.SlotBox.size()) {
					const auto &box = state.SlotBox[slot];
					const core::Vector3 apart = box.Frame.Position - lamp;
					const float reach = positionAndRange.w + box.Radius;
					if (apart.Dot(apart) <= reach * reach) {
						Slots.push_back(slot | (Bounded(state, slot, residents) ? 0u : ALWAYS));
						continue;
					}
				}
				if (!Bounded(state, slot, residents)) Slots.push_back(slot | ALWAYS);
			}
		};
		look(0, reflected);
		look(surfaceFirst, surface);
	}

	std::span<const LampCasters::Range> LampCasters::In(const glm::mat4 &viewProjection) {
		// The four sides and the far end, each as a plane whose inner side is positive. What
		// lies before the near end still casts, because the pipeline clamps depth.
		struct Side {
			core::Vector3 Way;
			float Length = 0.0f, Offset = 0.0f;
		};
		const auto side = [&](int row, float sign) {
			const auto part = [&](int column) {
				return viewProjection[column][3] + sign * viewProjection[column][row];
			};
			const core::Vector3 way{part(0), part(1), part(2)};
			return Side{way, way.Magnitude(), part(3)};
		};
		const std::array sides{side(0, 1.0f), side(0, -1.0f), side(1, 1.0f), side(1, -1.0f), side(2, -1.0f)};
		const auto sees = [&](const auto &box) {
			return std::ranges::all_of(sides, [&](const Side &plane) {
				const float middle = plane.Way.Dot(box.Frame.Position) + plane.Offset;
				// The sphere round the box needs no rotation.
				if (middle >= 0.0f) return true;
				if (middle < -plane.Length * box.Radius) return false;
				const core::Vector3 way = box.Frame.VectorToObjectSpace(plane.Way);
				return middle >= -(std::abs(way.X) * box.HalfExtent.X + std::abs(way.Y) * box.HalfExtent.Y +
								   std::abs(way.Z) * box.HalfExtent.Z);
			});
		};

		// What is smaller than a texel darkens one by luck or none, as in the wide maps of the sun.
		const graph::SmallestSeen smallest = graph::SmallestSeen::Of(viewProjection, float(Texels), 1.0f);
		const auto tiny = [&](const auto &box) {
			const core::Vector3 &at = box.Frame.Position;
			const glm::vec4 &deep = smallest.Depth;
			return 2.0f * box.Radius <
				   smallest.Width * (deep.x * at.X + deep.y * at.Y + deep.z * at.Z + deep.w);
		};

		Ranges.clear();
		for (const uint32_t entry : Slots) {
			const uint32_t slot = entry & ~ALWAYS;
			if ((entry & ALWAYS) == 0 && (tiny(State.SlotBox[slot]) || !sees(State.SlotBox[slot]))) continue;
			if (!Ranges.empty()) {
				Range &last = Ranges.back();
				const uint32_t end = last.First + last.Count;
				const bool together = (last.First < Reflected) == (slot < Reflected) &&
									  slot - end <= LARGEST_GAP &&
									  (slot == end || State.SlotMesh[end - 1] == State.SlotMesh[slot]);
				if (together) {
					last.Count = slot + 1 - last.First;
					continue;
				}
			}
			Ranges.push_back({slot, 1});
		}
		return Ranges;
	}
}
