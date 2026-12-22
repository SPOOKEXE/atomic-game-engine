// The device-free half of the `decals` node. See `DecalPack.hpp`.

#include "DecalPack.hpp"

#include <engine/graph/Frustum.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::render {
	namespace {
		// Below this many pixels across a decal is not drawn; it fades in from here
		// to twice the size, so nothing pops at the edge of sight.
		constexpr float SMALLEST_PIXELS = 1.0f;

		// The last share of `FadeDistance` a decal fades over.
		constexpr float DISTANCE_FADE = 0.2f;

		core::AABB Joined(const core::AABB &a, const core::AABB &b) {
			return {
				{std::min(a.Minimum.X, b.Minimum.X),
				 std::min(a.Minimum.Y, b.Minimum.Y),
				 std::min(a.Minimum.Z, b.Minimum.Z)},
				{std::max(a.Maximum.X, b.Maximum.X),
				 std::max(a.Maximum.Y, b.Maximum.Y),
				 std::max(a.Maximum.Z, b.Maximum.Z)}
			};
		}

		// The world box around an oriented one.
		core::AABB Around(const core::CFrame &frame, const core::Vector3 &half) {
			const core::Vector3 x = frame.VectorToWorldSpace({half.X, 0.0f, 0.0f});
			const core::Vector3 y = frame.VectorToWorldSpace({0.0f, half.Y, 0.0f});
			const core::Vector3 z = frame.VectorToWorldSpace({0.0f, 0.0f, half.Z});
			return core::AABB::FromCentre(
				frame.Position,
				{std::abs(x.X) + std::abs(y.X) + std::abs(z.X),
				 std::abs(x.Y) + std::abs(y.Y) + std::abs(z.Y),
				 std::abs(x.Z) + std::abs(y.Z) + std::abs(z.Z)}
			);
		}

		bool Allows(const effects::DecalInstance &decal, uint64_t tags, bool character, bool owner) {
			if (decal.ReceiverTags != 0 && (tags & decal.ReceiverTags) == 0) return false;
			if ((tags & decal.IgnoreTags) != 0) return false;
			switch (decal.Receivers) {
			case effects::DecalReceivers::Scenery:
				return !character;
			case effects::DecalReceivers::Everything:
				return true;
			case effects::DecalReceivers::Characters:
				return character;
			case effects::DecalReceivers::ParentOnly:
				return owner;
			}
			return false;
		}
	}

	std::array<core::Name, 5> DecalMaps(const effects::DecalInstance &decal) {
		return {decal.ColourMap, decal.NormalMap, decal.RoughnessMap, decal.MetalnessMap, decal.EmissiveMap};
	}

	DecalArea SelectDecals(
		const effects::DecalFrame &frame, const DecalView &view, std::vector<VisibleDecal> &visible
	) {
		visible.clear();
		if (view.Width == 0 || view.Height == 0) return {};
		const graph::Frustum frustum = graph::Frustum::FromViewProjection(view.ViewProjection);
		const glm::mat4 &clip = view.ViewProjection;
		// Pixels one metre covers at a clip `w` of one.
		const float scale = 0.5f * static_cast<float>(view.Height) *
							glm::length(glm::vec3{clip[0][1], clip[1][1], clip[2][1]});
		float left = 1.0f, right = -1.0f, bottom = 1.0f, top = -1.0f;
		for (uint32_t index = 0; index < frame.Instances.size(); ++index) {
			const effects::DecalInstance &decal = frame.Instances[index];
			const core::AABB bounds = Around(decal.Frame, decal.HalfExtent);
			if (!frustum.Intersects(bounds)) continue;
			const core::Vector3 centre = decal.Frame.Position;
			const core::Vector3 from = centre - view.Eye;
			float opacity = decal.Opacity;
			const float radius = decal.HalfExtent.Magnitude();
			if (decal.FadeDistance > 0.0f)
				opacity *= std::clamp(
					(decal.FadeDistance - from.Magnitude()) / (decal.FadeDistance * DISTANCE_FADE), 0.0f, 1.0f
				);
			const float w =
				clip[0][3] * centre.X + clip[1][3] * centre.Y + clip[2][3] * centre.Z + clip[3][3];
			// An eye inside or beside the box is as close as it gets.
			if (w > radius) {
				const float pixels = 2.0f * std::max(decal.HalfExtent.X, decal.HalfExtent.Y) * scale / w;
				opacity *= std::clamp(pixels / SMALLEST_PIXELS - 1.0f, 0.0f, 1.0f);
			}
			if (!(opacity > 0.0f)) continue;
			visible.push_back({index, opacity, bounds});

			for (int corner = 0; corner < 8; ++corner) {
				const glm::vec4 at = clip * glm::vec4{
												(corner & 1) != 0 ? bounds.Maximum.X : bounds.Minimum.X,
												(corner & 2) != 0 ? bounds.Maximum.Y : bounds.Minimum.Y,
												(corner & 4) != 0 ? bounds.Maximum.Z : bounds.Minimum.Z,
												1.0f
											};
				if (!(at.w > 1.0e-4f)) {
					left = bottom = -1.0f;
					right = top = 1.0f;
					break;
				}
				left = std::min(left, at.x / at.w);
				right = std::max(right, at.x / at.w);
				bottom = std::min(bottom, at.y / at.w);
				top = std::max(top, at.y / at.w);
			}
		}
		if (visible.empty()) return {};
		// A pixel of room on each side for rounding.
		const auto pixel = [](float ndc, uint32_t size, float room) {
			const float at = (std::clamp(ndc, -1.0f, 1.0f) * 0.5f + 0.5f) * static_cast<float>(size) + room;
			return static_cast<uint32_t>(std::clamp(at, 0.0f, static_cast<float>(size)));
		};
		const uint32_t x0 = pixel(left, view.Width, -1.0f), x1 = pixel(right, view.Width, 2.0f);
		const uint32_t y0 = pixel(-top, view.Height, -1.0f), y1 = pixel(-bottom, view.Height, 2.0f);
		if (x1 <= x0 || y1 <= y0) {
			visible.clear();
			return {};
		}
		return {x0, y0, x1 - x0, y1 - y0};
	}

	PixelRays RaysOf(const DecalView &view, const glm::vec4 &cameraDepth) {
		// About the eye, where a perspective camera's rows lose their constant term.
		const glm::dmat4 clip =
			glm::translate(glm::dmat4(view.ViewProjection), glm::dvec3{view.Eye.X, view.Eye.Y, view.Eye.Z});
		const auto row = [&](int index) {
			return glm::dvec4{clip[0][index], clip[1][index], clip[2][index], clip[3][index]};
		};
		const glm::dvec4 x = row(0), y = row(1), w = row(3);
		const glm::dvec3 axis{cameraDepth.x, cameraDepth.y, cameraDepth.z};
		const double axisOffset =
			glm::dot(axis, glm::dvec3{view.Eye.X, view.Eye.Y, view.Eye.Z}) + double(cameraDepth.w);
		// `w` runs along the depth axis or not at all: w = slope * depth + base.
		const double slope = glm::dot(glm::dvec3(w), axis) / glm::dot(axis, axis);
		const double base = w.w - slope * axisOffset;
		// The point where clip x, clip y and depth take given values.
		const glm::dmat3 solve = glm::inverse(glm::transpose(glm::dmat3(glm::dvec3(x), glm::dvec3(y), axis)));

		PixelRays rays;
		const glm::dvec3 ndcX{-1.0, 2.0 / view.Width, 0.0};
		const glm::dvec3 ndcY{1.0, 0.0, -2.0 / view.Height};
		for (int term = 0; term < 3; ++term) {
			const double constant = term == 0 ? 1.0 : 0.0;
			const glm::dvec3 direction =
				solve[0] * (ndcX[term] * slope) + solve[1] * (ndcY[term] * slope) + solve[2] * constant;
			const glm::dvec3 origin = solve[0] * (ndcX[term] * base - x.w * constant) +
									  solve[1] * (ndcY[term] * base - y.w * constant) -
									  solve[2] * (axisOffset * constant);
			rays.Direction[static_cast<size_t>(term)] = glm::vec4(glm::vec3(direction), 0.0f);
			rays.Origin[static_cast<size_t>(term)] = glm::vec4(glm::vec3(origin), 0.0f);
		}
		return rays;
	}

	uint32_t DecalReceiverPlan::ClassFor(uint64_t tags, bool character) {
		for (uint32_t index = 0; index < Classes.size(); ++index)
			if (!Classes[index].Owners && Classes[index].Tags == tags &&
				Classes[index].Character == character)
				return index;
		if (Classes.size() > MAXIMUM) return MAXIMUM + 1;
		Classes.push_back({.Tags = tags, .Character = character, .Owners = false, .Members = {}});
		return static_cast<uint32_t>(Classes.size()) - 1;
	}

	void DecalReceiverPlan::PlaceOwners() {
		for (uint32_t index = 0; index < Owners.size(); ++index) {
			Owner &owner = Owners[index];
			if (!owner.Seen) continue;
			const auto fits = [&](const Class &shared) {
				return shared.Owners && shared.Tags == owner.Tags && shared.Character == owner.Character &&
					   std::none_of(shared.Members.begin(), shared.Members.end(), [&](uint32_t other) {
						   return Owners[other].Painted.Overlaps(owner.Bounds) ||
								  owner.Painted.Overlaps(Owners[other].Bounds);
					   });
			};
			const auto found = std::find_if(Classes.begin(), Classes.end(), fits);
			if (found != Classes.end()) {
				found->Members.push_back(index);
				owner.Class = static_cast<uint32_t>(found - Classes.begin());
			} else if (Classes.size() <= MAXIMUM) {
				owner.Class = static_cast<uint32_t>(Classes.size());
				Classes.push_back(
					{.Tags = owner.Tags, .Character = owner.Character, .Owners = true, .Members = {index}}
				);
			} else {
				owner.Class = MAXIMUM + 1;
			}
		}
	}

	void DecalReceiverPlan::Build(
		std::span<const effects::DecalInstance> decals,
		std::span<const VisibleDecal> visible,
		std::span<const scene::DrawInstance> rows,
		std::span<const uint32_t> order,
		core::Name viewWorld,
		core::Name decalWorld
	) {
		Classes.resize(1);
		Owners.clear();
		OwnerOf.clear();
		RefusedRows = 0;

		uint64_t tags = 0;
		bool telling = false;
		core::AABB reach;
		for (size_t at = 0; at < visible.size(); ++at) {
			const effects::DecalInstance &decal = decals[visible[at].Index];
			const core::AABB &bounds = visible[at].Bounds;
			reach = at == 0 ? bounds : Joined(reach, bounds);
			tags |= decal.ReceiverTags | decal.IgnoreTags;
			telling |= decal.Receivers != effects::DecalReceivers::Everything;
			if (decal.Receivers != effects::DecalReceivers::ParentOnly || decal.Owner == 0) continue;
			const auto [found, made] = OwnerOf.try_emplace(decal.Owner, static_cast<uint32_t>(Owners.size()));
			if (made)
				Owners.push_back({.Painted = bounds, .Bounds = {}});
			else
				Owners[found->second].Painted = Joined(Owners[found->second].Painted, bounds);
		}
		if (!telling && tags == 0) return;

		MarkOf.assign(order.size(), 0);
		OwnerAt.assign(order.size(), 0);
		const auto mark = [&](size_t at, uint32_t chosen) {
			// The refused share the last class, which paints nothing.
			if (chosen > MAXIMUM) {
				RefusedRows++;
				chosen = MAXIMUM;
			}
			MarkOf[at] = static_cast<uint8_t>(chosen);
		};
		for (size_t at = 0; at < order.size(); ++at) {
			if (order[at] >= rows.size()) continue;
			const scene::DrawInstance &row = rows[order[at]];
			const bool character = row.Rig != 0;
			// A handle and a tag bit mean something in their own world only.
			const bool local = !row.SourceWorld.IsValid() || row.SourceWorld == viewWorld ||
							   (decalWorld.IsValid() && row.SourceWorld == decalWorld);
			const uint64_t carried = local ? row.TagMask & tags : 0;
			const auto owner = local ? OwnerOf.find(row.Source) : OwnerOf.end();
			if (!character && carried == 0 && owner == OwnerOf.end()) continue;
			// A skinned mesh is drawn where its joints are, not where its box is.
			const float radius = row.HalfExtent.Magnitude();
			const core::AABB bounds =
				core::AABB::FromCentre(row.Frame.Position, core::Vector3{radius, radius, radius});
			if (row.SkinCount == 0 && !bounds.Overlaps(reach)) continue;
			if (owner == OwnerOf.end()) {
				mark(at, ClassFor(carried, character));
				continue;
			}
			Owner &held = Owners[owner->second];
			held.Bounds = held.Seen ? Joined(held.Bounds, bounds) : bounds;
			held.Seen = true;
			held.Tags = carried;
			held.Character = character;
			OwnerAt[at] = owner->second + 1;
		}
		PlaceOwners();
		for (size_t at = 0; at < order.size(); ++at)
			if (OwnerAt[at] != 0) mark(at, Owners[OwnerAt[at] - 1].Class);
	}

	glm::uvec4 DecalReceiverPlan::ClassesOf(const effects::DecalInstance &decal) const {
		glm::uvec4 bits{0u};
		const auto owner = OwnerOf.find(decal.Owner);
		const uint32_t own =
			owner != OwnerOf.end() && Owners[owner->second].Seen ? Owners[owner->second].Class : 0;
		for (uint32_t index = 0; index < Classes.size(); ++index) {
			if (RefusedRows != 0 && index == MAXIMUM) break;
			const Class &held = Classes[index];
			if (Allows(decal, held.Tags, held.Character, own != 0 && own == index))
				bits[static_cast<int>(index / 32)] |= 1u << (index % 32);
		}
		return bits;
	}

	DecalRow PackDecal(const effects::DecalInstance &decal, float opacity) {
		DecalRow row;
		const std::array axes{
			core::Vector3{1.0f, 0.0f, 0.0f}, core::Vector3{0.0f, 1.0f, 0.0f}, core::Vector3{0.0f, 0.0f, 1.0f}
		};
		const std::array half{decal.HalfExtent.X, decal.HalfExtent.Y, decal.HalfExtent.Z};
		for (size_t axis = 0; axis < axes.size(); ++axis) {
			const core::Vector3 out = decal.Frame.VectorToWorldSpace(axes[axis]);
			row.Axes[axis] = {out.X, out.Y, out.Z, std::max(half[axis], 1.0e-4f)};
		}
		const core::Vector3 centre = decal.Frame.Position;
		row.Centre = {centre.X, centre.Y, centre.Z, opacity};
		row.Colour = {decal.Colour.R, decal.Colour.G, decal.Colour.B, decal.ColourWeight};
		row.Emission = {decal.Emission.R, decal.Emission.G, decal.Emission.B, decal.SurfaceWeight};
		row.Surface = {decal.Roughness, decal.Metalness, decal.NormalWeight, decal.Flatness};
		// Two equal angles are a hard edge, which the shader's ramp cannot be given.
		const float end = std::min(decal.FadeEndCosine, decal.FadeStartCosine - 1.0e-3f);
		row.Fades = {decal.DepthFade, decal.EdgeFade, decal.FadeStartCosine, end};
		row.Cell = {1.0f, 0.0f, 0.0f, decal.Shape == effects::DecalShape::Ellipse ? 1.0f : 0.0f};
		return row;
	}
}
