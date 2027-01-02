// The device-free half of the `decals` node. See `DecalPack.hpp`.

#include "DecalPack.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace engine::render {
	namespace {
		// Below this many pixels across a decal is not drawn; it fades in from here
		// to twice the size, so nothing pops at the edge of sight.
		constexpr float SMALLEST_PIXELS = 1.0f;

		// The last share of `FadeDistance` a decal fades over.
		constexpr float DISTANCE_FADE = 0.2f;

		// How much further away than another a decal may be and still keep its place.
		constexpr float KEPT_MARGIN = 1.1f;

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

		// What two boxes have in common, the wrong way round on an axis that parts them. A
		// box that overlaps even that still overlaps both.
		core::AABB Shared(const core::AABB &a, const core::AABB &b) {
			return {a.Minimum.Max(b.Minimum), a.Maximum.Min(b.Maximum)};
		}

		// A frame's axes in the world, by the quaternion written out: this runs for
		// every decal of the world, and three rotations are three times the work.
		std::array<core::Vector3, 3> AxesOf(const core::CFrame &frame) {
			const float x = frame.QuaternionX, y = frame.QuaternionY;
			const float z = frame.QuaternionZ, w = frame.QuaternionW;
			const float xx = 2.0f * x * x, yy = 2.0f * y * y, zz = 2.0f * z * z;
			const float xy = 2.0f * x * y, xz = 2.0f * x * z, yz = 2.0f * y * z;
			const float wx = 2.0f * w * x, wy = 2.0f * w * y, wz = 2.0f * w * z;
			return {
				core::Vector3{1.0f - yy - zz, xy + wz, xz - wy},
				core::Vector3{xy - wz, 1.0f - xx - zz, yz + wx},
				core::Vector3{xz + wy, yz - wx, 1.0f - xx - yy}
			};
		}

		// A clip coordinate over a box: at its centre, and how far it gets from that.
		struct Reach {
			float At;
			float Out;
		};
		Reach ReachOf(const glm::vec4 &row, const core::Vector3 &centre, const core::Vector3 &half) {
			return {
				row.x * centre.X + row.y * centre.Y + row.z * centre.Z + row.w,
				std::abs(row.x) * half.X + std::abs(row.y) * half.Y + std::abs(row.z) * half.Z
			};
		}

		// Takes out all but the nearest `MAXIMUM_VISIBLE_DECALS`, without reordering.
		void KeepNearest(
			const effects::DecalFrame &frame,
			const core::Vector3 &from,
			std::vector<VisibleDecal> &visible,
			DecalChoice *choice
		) {
			if (visible.size() <= MAXIMUM_VISIBLE_DECALS) {
				if (choice != nullptr) choice->Drawn.clear();
				return;
			}
			// By distance, and by what never changes where that is equal.
			struct Rank {
				float Away;
				uint64_t Id;
				uint32_t Index;
				auto operator<=>(const Rank &) const = default;
			};
			const auto rank = [&](const VisibleDecal &seen) {
				const effects::DecalInstance &decal = frame.Instances[seen.Index];
				float away = (decal.Frame.Position - from).MagnitudeSquared();
				if (choice != nullptr && std::ranges::binary_search(choice->Drawn, decal.Id))
					away /= KEPT_MARGIN * KEPT_MARGIN;
				return Rank{away, decal.Id, seen.Index};
			};
			std::vector<Rank> ranks(visible.size());
			std::ranges::transform(visible, ranks.begin(), rank);
			std::vector<Rank> nearest = ranks;
			const auto last = nearest.begin() + std::ptrdiff_t(MAXIMUM_VISIBLE_DECALS - 1);
			std::ranges::nth_element(nearest, last, [](const Rank &a, const Rank &b) { return a < b; });
			size_t kept = 0;
			for (size_t at = 0; at < visible.size(); ++at)
				if (ranks[at] <= *last) visible[kept++] = visible[at];
			visible.resize(kept);
			if (choice == nullptr) return;
			choice->Drawn.clear();
			for (const VisibleDecal &seen : visible)
				choice->Drawn.push_back(frame.Instances[seen.Index].Id);
			std::ranges::sort(choice->Drawn);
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

	float DecalGround::OffBy(const core::Vector3 &place) const {
		if (Source == 0 || !(Coarse > Whole)) return 0.0f;
		const core::Vector3 away = place - Eye;
		const float distance = std::max({std::abs(away.X), std::abs(away.Y), std::abs(away.Z)});
		// Half of the widest cell the ground has there: two samples at `Coarse`, and as
		// much wider as it is further. The rim of a dug hole is off by that much, a
		// hillside by a tenth of it.
		const float started = std::clamp((distance - Whole) / (Coarse - Whole), 0.0f, 1.0f);
		return started * VoxelSize * distance / Coarse;
	}

	std::array<core::Name, 5> DecalMaps(const effects::DecalInstance &decal) {
		return {decal.ColourMap, decal.NormalMap, decal.RoughnessMap, decal.MetalnessMap, decal.EmissiveMap};
	}

	DecalArea SelectDecals(
		const effects::DecalFrame &frame,
		const DecalView &view,
		std::vector<VisibleDecal> &visible,
		DecalChoice *choice
	) {
		visible.clear();
		if (view.Width == 0 || view.Height == 0) return {};
		const glm::mat4 rows = glm::transpose(view.ViewProjection);
		// Pixels one metre covers at a clip `w` of one.
		const float scale =
			0.5f * static_cast<float>(view.Height) * glm::length(glm::vec3{rows[1].x, rows[1].y, rows[1].z});
		const scene::Viewer afar = view.Viewer.Afar();
		float left = 1.0f, right = -1.0f, bottom = 1.0f, top = -1.0f;
		for (uint32_t index = 0; index < frame.Instances.size(); ++index) {
			const effects::DecalInstance &decal = frame.Instances[index];
			const core::Vector3 &centre = decal.Frame.Position;
			core::Vector3 half = decal.HalfExtent;
			const float slack = view.Ground.OffBy(centre);
			half.Z += slack;
			const std::array<core::Vector3, 3> axes = AxesOf(decal.Frame);
			const core::Vector3 around{
				std::abs(axes[0].X) * half.X + std::abs(axes[1].X) * half.Y + std::abs(axes[2].X) * half.Z,
				std::abs(axes[0].Y) * half.X + std::abs(axes[1].Y) * half.Y + std::abs(axes[2].Y) * half.Z,
				std::abs(axes[0].Z) * half.X + std::abs(axes[1].Z) * half.Y + std::abs(axes[2].Z) * half.Z
			};
			const Reach x = ReachOf(rows[0], centre, around), y = ReachOf(rows[1], centre, around);
			const Reach z = ReachOf(rows[2], centre, around), w = ReachOf(rows[3], centre, around);
			// Outside one side of the view, by the furthest corner towards it.
			const float farthest = w.At + w.Out;
			// One whose place is no number is on neither side of anything.
			if (!(x.At - x.Out <= farthest && x.At + x.Out >= -farthest && y.At - y.Out <= farthest &&
				  y.At + y.Out >= -farthest && z.At + z.Out >= 0.0f && z.At - z.Out <= farthest))
				continue;
			float opacity = decal.Opacity;
			if (decal.FadeDistance > 0.0f)
				opacity *= std::clamp(
					(decal.FadeDistance - (centre - afar.Position).Magnitude() * afar.DistanceScale()) /
						(decal.FadeDistance * DISTANCE_FADE),
					0.0f,
					1.0f
				);
			// An eye inside or beside the box is as close as it gets.
			const bool ahead = w.At - w.Out > 1.0e-4f;
			if (ahead) {
				const float pixels = 2.0f * std::max(half.X, half.Y) * scale / w.At;
				opacity *= std::clamp(pixels / SMALLEST_PIXELS - 1.0f, 0.0f, 1.0f);
			}
			if (!(opacity > 0.0f)) continue;
			visible.push_back({index, opacity, axes, core::AABB::FromCentre(centre, around), slack});

			if (!ahead) {
				left = bottom = -1.0f;
				right = top = 1.0f;
				continue;
			}
			// The box's sides over the depth that carries each furthest out.
			const float nearer = 1.0f / (w.At - w.Out), further = 1.0f / farthest;
			const auto lowest = [&](const Reach &side) {
				const float at = side.At - side.Out;
				return at * (at < 0.0f ? nearer : further);
			};
			const auto highest = [&](const Reach &side) {
				const float at = side.At + side.Out;
				return at * (at > 0.0f ? nearer : further);
			};
			left = std::min(left, lowest(x));
			right = std::max(right, highest(x));
			bottom = std::min(bottom, lowest(y));
			top = std::max(top, highest(y));
		}
		// The pixels of the ones left out are kept: they cost a little and jump less.
		KeepNearest(frame, afar.Position, visible, choice);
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
		Classes.push_back({.Tags = tags, .Character = character, .Owners = false});
		return static_cast<uint32_t>(Classes.size()) - 1;
	}

	void DecalReceiverPlan::SeatOwners() {
		const uint32_t leaves = std::bit_ceil(static_cast<uint32_t>(Sweep.size()));
		constexpr float FAR = std::numeric_limits<float>::infinity();
		const core::AABB none{{FAR, FAR, FAR}, {-FAR, -FAR, -FAR}};
		const core::AABB all{{-FAR, -FAR, -FAR}, {FAR, FAR, FAR}};
		Tree.assign(size_t(leaves) * 2, {none, none, all, all, {}});
		LeafOf.resize(Owners.size());
		Middles.resize(Owners.size());
		for (const uint32_t index : Sweep)
			Middles[index] = Joined(Owners[index].Painted, Owners[index].Bounds).Centre();

		// Halves the owners along the axis they are spread furthest on, down to one.
		std::vector<uint32_t> &order = Seats;
		order = Sweep;
		const auto seat = [&](auto &&self, uint32_t node, uint32_t size, std::span<uint32_t> group) -> void {
			if (group.size() == 1) {
				LeafOf[group.front()] = node * size;
				return;
			}
			core::Vector3 low = Middles[group.front()], high = low;
			for (const uint32_t index : group) {
				low = low.Min(Middles[index]);
				high = high.Max(Middles[index]);
			}
			const core::Vector3 spread = high - low;
			const auto axis = spread.X >= spread.Y && spread.X >= spread.Z ? &core::Vector3::X
							  : spread.Y >= spread.Z					   ? &core::Vector3::Y
																		   : &core::Vector3::Z;
			const size_t half = (group.size() + 1) / 2;
			std::ranges::nth_element(group, group.begin() + std::ptrdiff_t(half), {}, [&](uint32_t index) {
				return Middles[index].*axis;
			});
			self(self, node * 2, size / 2, group.first(half));
			self(self, node * 2 + 1, size / 2, group.subspan(half));
		};
		if (!order.empty()) seat(seat, 1, leaves, order);
	}

	DecalReceiverPlan::ClassBits
	DecalReceiverPlan::TakenAround(const Owner &owner, const ClassBits &wanted) const {
		ClassBits left = wanted;
		std::array<uint32_t, 40> open{1};
		size_t count = 1;
		while (count != 0) {
			const uint32_t at = open[--count];
			const Branch &node = Tree[at];
			// Nothing in it, or nothing that is not known to be taken.
			if ((node.Held[0] & left[0]) == 0 && (node.Held[1] & left[1]) == 0) continue;
			if (!owner.Bounds.Overlaps(node.Painted) && !owner.Painted.Overlaps(node.Bounds)) continue;
			// Reaching what they all share is reaching each.
			if (at * 2 >= Tree.size() || owner.Bounds.Overlaps(node.AllPainted) ||
				owner.Painted.Overlaps(node.AllBounds)) {
				left[0] &= ~node.Held[0];
				left[1] &= ~node.Held[1];
				continue;
			}
			open[count++] = at * 2;
			open[count++] = at * 2 + 1;
		}
		return {wanted[0] & ~left[0], wanted[1] & ~left[1]};
	}

	void DecalReceiverPlan::Hold(uint32_t index) {
		const Owner &owner = Owners[index];
		for (uint32_t at = LeafOf[index]; at != 0; at /= 2) {
			Branch &node = Tree[at];
			node.Painted = Joined(node.Painted, owner.Painted);
			node.Bounds = Joined(node.Bounds, owner.Bounds);
			node.AllPainted = Shared(node.AllPainted, owner.Painted);
			node.AllBounds = Shared(node.AllBounds, owner.Bounds);
			node.Held[owner.Class / 64] |= uint64_t{1} << (owner.Class % 64);
		}
	}

	void DecalReceiverPlan::PlaceOwners() {
		const auto start = [&](uint32_t index) {
			return std::min(Owners[index].Painted.Minimum.X, Owners[index].Bounds.Minimum.X);
		};
		Sweep.clear();
		for (uint32_t index = 0; index < Owners.size(); ++index)
			if (Owners[index].Seen) Sweep.push_back(index);
		std::ranges::sort(Sweep, {}, [&](uint32_t index) { return std::pair{start(index), index}; });
		SeatOwners();
		// Each takes the first class that nobody it could be mistaken for has.
		for (const uint32_t index : Sweep) {
			Owner &owner = Owners[index];
			ClassBits wanted{};
			for (uint32_t held = 1; held < Classes.size(); ++held)
				if (Classes[held].Owners && Classes[held].Tags == owner.Tags &&
					Classes[held].Character == owner.Character)
					wanted[held / 64] |= uint64_t{1} << (held % 64);
			const ClassBits taken = TakenAround(owner, wanted);
			const ClassBits free{wanted[0] & ~taken[0], wanted[1] & ~taken[1]};
			if (free[0] != 0)
				owner.Class = static_cast<uint32_t>(std::countr_zero(free[0]));
			else if (free[1] != 0)
				owner.Class = 64 + static_cast<uint32_t>(std::countr_zero(free[1]));
			else if (Classes.size() <= MAXIMUM) {
				owner.Class = static_cast<uint32_t>(Classes.size());
				Classes.push_back({.Tags = owner.Tags, .Character = owner.Character, .Owners = true});
			} else {
				// Without a class it can take none from another.
				owner.Class = MAXIMUM + 1;
				continue;
			}
			Hold(index);
		}
	}

	void DecalReceiverPlan::Build(
		std::span<const effects::DecalInstance> decals,
		std::span<const VisibleDecal> visible,
		std::span<const scene::DrawInstance> rows,
		std::span<const uint32_t> order,
		core::Name viewWorld,
		core::Name decalWorld,
		const DecalGround &ground
	) {
		Classes.resize(1);
		Owners.clear();
		OwnerOf.clear();
		RefusedRows = 0;
		MarkOfGround = 0;

		uint64_t tags = 0;
		bool telling = false, deeper = false;
		core::AABB &reach = Painted;
		for (size_t at = 0; at < visible.size(); ++at) {
			const effects::DecalInstance &decal = decals[visible[at].Index];
			const core::AABB &bounds = visible[at].Bounds;
			reach = at == 0 ? bounds : Joined(reach, bounds);
			tags |= decal.ReceiverTags | decal.IgnoreTags;
			telling |= decal.Receivers != effects::DecalReceivers::Everything;
			deeper |= visible[at].Slack > 0.0f;
			if (decal.Receivers != effects::DecalReceivers::ParentOnly || decal.Owner == 0) continue;
			const auto [found, made] = OwnerOf.try_emplace(decal.Owner, static_cast<uint32_t>(Owners.size()));
			if (made)
				Owners.push_back({.Painted = bounds, .Bounds = {}});
			else
				Owners[found->second].Painted = Joined(Owners[found->second].Painted, bounds);
		}
		if (deeper) MarkOfGround = GROUND_BIT;
		if (!telling && tags == 0) return;

		MarkOf.assign(order.size(), 0);
		OwnerAt.assign(order.size(), 0);
		const auto admitted = [&](uint32_t chosen) {
			// The refused share the last class, which paints nothing.
			if (chosen <= MAXIMUM) return chosen;
			RefusedRows++;
			return MAXIMUM;
		};
		const auto mark = [&](size_t at, uint32_t chosen) {
			MarkOf[at] = static_cast<uint8_t>(admitted(chosen));
		};
		const uint64_t groundTags = ground.Source != 0 ? ground.Tags & tags : 0;
		const auto groundOwner = ground.Source != 0 ? OwnerOf.find(ground.Source) : OwnerOf.end();
		if (groundOwner != OwnerOf.end()) {
			// It may be under any of the decals.
			Owner &held = Owners[groundOwner->second];
			held.Bounds = reach;
			held.Seen = true;
			held.Tags = groundTags;
		} else if (groundTags != 0) {
			MarkOfGround |= admitted(ClassFor(groundTags, false));
		}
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
		if (groundOwner != OwnerOf.end()) MarkOfGround |= admitted(Owners[groundOwner->second].Class);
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

	void PlaceDecal(DecalRow &row, const effects::DecalInstance &decal, const VisibleDecal &visible) {
		const std::array half{decal.HalfExtent.X, decal.HalfExtent.Y, decal.HalfExtent.Z};
		for (size_t axis = 0; axis < half.size(); ++axis) {
			const core::Vector3 &out = visible.Axes[axis];
			row.Axes[axis] = {out.X, out.Y, out.Z, std::max(half[axis], 1.0e-4f)};
		}
		const core::Vector3 centre = decal.Frame.Position;
		row.Centre = {centre.X, centre.Y, centre.Z, visible.Opacity};
		row.Maps.y = std::bit_cast<uint32_t>(visible.Slack);
	}

	DecalRow PackDecalLook(const effects::DecalInstance &decal) {
		DecalRow row;
		row.Colour = {decal.Colour.R, decal.Colour.G, decal.Colour.B, decal.ColourWeight};
		row.Emission = {decal.Emission.R, decal.Emission.G, decal.Emission.B, decal.SurfaceWeight};
		row.Surface = {decal.Roughness, decal.Metalness, decal.NormalWeight, decal.Flatness};
		// Two equal angles are a hard edge, which the shader's ramp cannot be given.
		const float end = std::min(decal.FadeEndCosine, decal.FadeStartCosine - 1.0e-3f);
		row.Fades = {decal.DepthFade, decal.EdgeFade, decal.FadeStartCosine, end};
		row.Maps.z = std::bit_cast<uint32_t>(decal.TileSize);
		row.Maps.w = std::bit_cast<uint32_t>(decal.HeightMix);
		row.Cell = {1.0f, 0.0f, 0.0f, decal.Shape == effects::DecalShape::Ellipse ? 1.0f : 0.0f};
		return row;
	}
}
