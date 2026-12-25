// Trees, shrubs and dead trees: stems, branches, twigs and leaves.

#include "PlantBuilder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace engine::vegetation {

	namespace {
		using core::Color3;
		using core::Vector3;

		constexpr size_t STEM_STEPS = 12;
		constexpr size_t BRANCH_STEPS = 6;
		constexpr size_t TWIG_STEPS = 3;
		// da Vinci's rule says 2; measured trees fall between 2 and 2.5, and the
		// upper end keeps limbs lighter than the stem.
		constexpr float PIPE_EXPONENT = 2.35f;

		// One stem, branch or twig as a polyline with a radius at each point.
		struct Limb {
			std::vector<Vector3> Points;
			std::vector<float> Radii;
			int Order = 0;
			// Index of the parent limb and where on it this one starts, 0 to 1.
			int Parent = -1;
			float At = 0.0f;
			float Phase = 0.0f;
			// Orders limbs for the coarser levels: the lowest ranks stay.
			float Rank = 0.0f;

			float Length() const {
				float length = 0.0f;
				for (size_t index = 1; index < Points.size(); ++index)
					length += (Points[index] - Points[index - 1]).Magnitude();
				return length;
			}
			Vector3 PointAt(float t) const {
				const float scaled = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(Points.size() - 1);
				const size_t index = std::min(static_cast<size_t>(scaled), Points.size() - 2);
				return Points[index].Lerp(Points[index + 1], scaled - static_cast<float>(index));
			}
			Vector3 DirectionAt(float t) const {
				const float scaled = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(Points.size() - 1);
				const size_t index = std::min(static_cast<size_t>(scaled), Points.size() - 2);
				return (Points[index + 1] - Points[index]).Unit();
			}
			float RadiusAt(float t) const {
				const float scaled = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(Radii.size() - 1);
				const size_t index = std::min(static_cast<size_t>(scaled), Radii.size() - 2);
				return Radii[index] +
					   (Radii[index + 1] - Radii[index]) * (scaled - static_cast<float>(index));
			}
		};

		struct LeafSite {
			Vector3 Base;
			Vector3 Along;
			Vector3 Facing;
			float Size = 1.0f;
			float Shade = 0.0f;
			float Phase = 0.0f;
			float Rank = 0.0f;
		};

		struct Skeleton {
			std::vector<Limb> Limbs;
			std::vector<LeafSite> Leaves;
			Vector3 CrownCentre;
			Vector3 CrownHalf{1.0f, 1.0f, 1.0f};
			float Height = 1.0f;
		};

		// The horizontal reach of the crown at `u`, 0 at its foot and 1 at its top.
		float CrownReach(CrownShape shape, float u) {
			switch (shape) {
			case CrownShape::Round:
				// An egg with its widest part below the middle.
				return std::sqrt(std::max(1.0f - std::pow(std::abs(u - 0.4f) / 0.62f, 2.0f), 0.05f));
			case CrownShape::Cone:
				return 1.0f - 0.93f * u;
			case CrownShape::Umbrella:
				return 0.35f + 0.65f * std::sqrt(std::max(1.0f - std::pow((u - 0.75f) / 0.8f, 2.0f), 0.0f));
			case CrownShape::Column:
				return 0.55f + 0.45f * std::sqrt(std::max(1.0f - std::pow((u - 0.45f) / 0.6f, 2.0f), 0.0f));
			case CrownShape::Weeping:
				return std::sqrt(std::max(1.0f - std::pow((u - 0.55f) / 0.65f, 2.0f), 0.1f));
			}
			return 1.0f;
		}

		// Walks a limb out from `start`, bending as it goes.
		void Extend(
			Limb &limb,
			const Vector3 &start,
			Vector3 direction,
			float length,
			size_t steps,
			float rise,
			float droop,
			float crook,
			Stream &random
		) {
			limb.Points.reserve(steps + 1);
			limb.Points.push_back(start);
			const float step = length / static_cast<float>(steps);
			Vector3 at = start;
			for (size_t index = 0; index < steps; ++index) {
				const float t = static_cast<float>(index + 1) / static_cast<float>(steps);
				const Vector3 wander{random.Signed(), random.Signed() * 0.7f, random.Signed()};
				// Weight pulls hardest where a limb is thin, light lifts its end.
				direction =
					(direction + wander * (crook * 0.42f) + UP * (rise * 0.5f * t) - UP * (droop * 0.75f * t))
						.Unit();
				at = at + direction * step;
				limb.Points.push_back(at);
			}
		}

		// Radii from the ends down: each point of a limb carries the length beyond
		// it and every limb that leaves beyond it.
		void Thicken(std::vector<Limb> &limbs, float stemRadius) {
			std::vector<std::vector<float>> loads(limbs.size());
			float heaviest = 1e-4f;
			// Children follow their parents, so walking back sees every child first.
			for (size_t index = limbs.size(); index-- > 0;) {
				const Limb &limb = limbs[index];
				std::vector<float> &load = loads[index];
				load.resize(limb.Points.size());
				const float own = std::max(limb.Length(), 0.01f);
				const auto last = static_cast<float>(limb.Points.size() - 1);
				for (size_t point = 0; point < load.size(); ++point)
					load[point] += own * (1.0f - static_cast<float>(point) / last);
				if (limb.Parent < 0) {
					heaviest = std::max(heaviest, load.front());
					continue;
				}
				std::vector<float> &below = loads[static_cast<size_t>(limb.Parent)];
				below.resize(limbs[static_cast<size_t>(limb.Parent)].Points.size());
				const float joint = limb.At * static_cast<float>(below.size() - 1);
				for (size_t point = 0; point < below.size() && static_cast<float>(point) <= joint; ++point)
					below[point] += load.front();
			}
			for (size_t index = 0; index < limbs.size(); ++index) {
				Limb &limb = limbs[index];
				limb.Radii.resize(limb.Points.size());
				// Never thicker than where it leaves its parent.
				float limit = limb.Parent < 0
								  ? stemRadius
								  : limbs[static_cast<size_t>(limb.Parent)].RadiusAt(limb.At) * 0.8f;
				for (size_t point = 0; point < limb.Radii.size(); ++point) {
					const float share = std::max(loads[index][point], 1e-4f) / heaviest;
					limit = std::min(limit, stemRadius * std::pow(share, 1.0f / PIPE_EXPONENT));
					limb.Radii[point] = limit;
				}
			}
		}

		void AddTwigs(
			const SpeciesRecipe &recipe,
			Skeleton &skeleton,
			size_t parentIndex,
			float share,
			const Stream &seeds
		) {
			const float length = skeleton.Limbs[parentIndex].Length();
			const auto count = static_cast<size_t>(std::round(recipe.TwigCount * share));
			for (size_t index = 0; index < count; ++index) {
				Stream random = seeds.Fork(index + 1);
				Limb twig;
				const Limb &parent = skeleton.Limbs[parentIndex];
				twig.Order = 2;
				twig.Parent = static_cast<int>(parentIndex);
				twig.At = 0.22f + 0.76f * (static_cast<float>(index) + random.Range(0.2f, 0.8f)) /
									  static_cast<float>(count);
				twig.Phase = parent.Phase;
				twig.Rank = random.Unit();
				const Vector3 along = parent.DirectionAt(twig.At);
				// Twigs of one branch lie in a flat fan, turned a little from it.
				const Vector3 flat = UP.Cross(along).MagnitudeSquared() > 0.01f ? UP.Cross(along).Unit()
																				: BasisAbout(along).Side;
				const Vector3 side = Turn(
					index % 2 == 0 ? flat : -flat,
					along,
					random.Signed() * (recipe.Crown == CrownShape::Cone ? 0.35f : 1.0f)
				);
				const float angle = Radians(random.Range(38.0f, 62.0f));
				const Vector3 direction = (along * std::cos(angle) + side * std::sin(angle)).Unit();
				const float reach =
					length * recipe.TwigLength * (1.0f - 0.55f * twig.At) * random.Range(0.75f, 1.2f);
				Extend(
					twig,
					parent.PointAt(twig.At),
					direction,
					reach,
					TWIG_STEPS,
					recipe.LightSeeking * 0.5f,
					recipe.TwigDroop * 2.2f,
					recipe.Crook,
					random
				);
				skeleton.Limbs.push_back(std::move(twig));
			}
		}

		void AddBranches(
			const SpeciesRecipe &recipe, float age, Skeleton &skeleton, size_t stemIndex, const Stream &seeds
		) {
			const float height = skeleton.Limbs[stemIndex].Length();
			const float spread = recipe.Spread * AgeScale(age);
			const auto count = static_cast<size_t>(
				std::round(recipe.BranchCount * (0.35f + 0.65f * age) / std::max(recipe.Stems, 1.0f))
			);
			const auto whorl = static_cast<size_t>(recipe.Whorl);
			const float bare = recipe.BareStem;
			for (size_t index = 0; index < count; ++index) {
				Stream random = seeds.Fork(index + 1);
				const size_t level = whorl > 0 ? index / whorl : index;
				const size_t levels = whorl > 0 ? (count + whorl - 1) / whorl : count;
				const float u = std::clamp(
					(static_cast<float>(level) +
					 (whorl > 0 ? 0.5f + random.Signed() * 0.12f : random.Range(0.1f, 0.9f))) /
						static_cast<float>(std::max<size_t>(levels, 1)),
					0.0f,
					1.0f
				);
				Limb branch;
				const Limb &stem = skeleton.Limbs[stemIndex];
				branch.Order = 1;
				branch.Parent = static_cast<int>(stemIndex);
				branch.At = bare + (0.985f - bare) * u;
				branch.Phase = random.Unit();
				branch.Rank = random.Unit();
				const float turn =
					whorl > 0 ? 2.0f * PI * static_cast<float>(index % whorl) / static_cast<float>(whorl) +
									static_cast<float>(level) * 0.9f + random.Signed() * 0.22f
							  : static_cast<float>(index) * GOLDEN_ANGLE + random.Signed() * 0.4f;
				const Vector3 axis = stem.DirectionAt(branch.At);
				const Basis basis = BasisAbout(axis);
				const Vector3 out = basis.Side * std::cos(turn) + basis.Over * std::sin(turn);
				const float angle = Radians(
					recipe.BranchAngleLow + (recipe.BranchAngleHigh - recipe.BranchAngleLow) * u +
					random.Signed() * 9.0f
				);
				const Vector3 direction = (axis * std::cos(angle) + out * std::sin(angle)).Unit();
				// The outline is a horizontal reach, so a steep branch is longer. One
				// near the top may not outgrow the stem it stands on.
				const float reach = spread * CrownReach(recipe.Crown, u) * random.Range(0.8f, 1.12f);
				const float limit = std::max(height * (1.12f - branch.At) * 1.1f, height * 0.12f);
				const float length =
					std::min(reach / std::max(std::sin(angle), 0.45f), std::max(limit, reach * 0.6f));
				Extend(
					branch,
					stem.PointAt(branch.At),
					direction,
					length,
					BRANCH_STEPS,
					recipe.LightSeeking * 0.8f,
					recipe.BranchDroop,
					recipe.Crook,
					random
				);
				skeleton.Limbs.push_back(std::move(branch));
				const float share =
					std::clamp(length / std::max(spread, 0.01f), 0.25f, 1.2f) * (0.4f + 0.6f * age);
				AddTwigs(recipe, skeleton, skeleton.Limbs.size() - 1, share, random.Fork(9));
			}
		}

		void MeasureCrown(Skeleton &skeleton) {
			Vector3 low{1e9f, 1e9f, 1e9f};
			Vector3 high{-1e9f, -1e9f, -1e9f};
			for (const Limb &limb : skeleton.Limbs) {
				if (limb.Order == 0 && skeleton.Limbs.size() > 1) continue;
				for (const Vector3 &point : limb.Points) {
					low = low.Min(point);
					high = high.Max(point);
				}
			}
			skeleton.CrownCentre = (low + high) * 0.5f;
			skeleton.CrownHalf = ((high - low) * 0.5f).Max({0.05f, 0.05f, 0.05f});
		}

		// 0 at the middle of the crown and 1 at its surface or beyond.
		float CrownDepth(const Skeleton &skeleton, const Vector3 &point) {
			const Vector3 scaled = (point - skeleton.CrownCentre) / skeleton.CrownHalf;
			return std::min(scaled.Magnitude(), 1.0f);
		}

		void AddLeaves(
			const SpeciesRecipe &recipe, const GrowthRequest &request, Skeleton &skeleton, const Stream &seeds
		) {
			if (recipe.Leaf == LeafShape::None) return;
			const auto wanted = static_cast<size_t>(
				std::round(recipe.LeafCount * request.Leaves * (0.15f + 0.85f * request.Age * request.Age))
			);
			// Leaves sit on twigs and on the outer half of branches; a stem with
			// neither carries its own.
			struct Carrier {
				size_t Limb;
				float From;
				float Length;
			};
			std::vector<Carrier> carriers;
			float total = 0.0f;
			for (size_t index = 0; index < skeleton.Limbs.size(); ++index) {
				const Limb &limb = skeleton.Limbs[index];
				if (limb.Order == 0 && skeleton.Limbs.size() > static_cast<size_t>(recipe.Stems)) continue;
				const float from = limb.Order == 2 ? 0.1f : limb.Order == 1 ? 0.45f : 0.3f;
				const float length = limb.Length() * (1.0f - from);
				carriers.push_back({index, from, length});
				total += length;
			}
			if (carriers.empty() || total <= 0.0f || wanted == 0) return;
			skeleton.Leaves.reserve(wanted + carriers.size());
			const bool conifer = recipe.Leaf == LeafShape::Needle;
			float owed = 0.0f;
			for (size_t carrier = 0; carrier < carriers.size(); ++carrier) {
				const Carrier &from = carriers[carrier];
				const Limb &limb = skeleton.Limbs[from.Limb];
				Stream random = seeds.Fork(carrier + 1);
				owed += static_cast<float>(wanted) * from.Length / total;
				const auto count = static_cast<size_t>(owed);
				owed -= static_cast<float>(count);
				const float turn = random.Unit() * 2.0f * PI;
				for (size_t index = 0; index < count; ++index) {
					const float t = from.From + (1.0f - from.From) *
													(static_cast<float>(index) + random.Range(0.3f, 1.0f)) /
													static_cast<float>(count);
					LeafSite leaf;
					const Vector3 along = limb.DirectionAt(t);
					const Basis basis = BasisAbout(along);
					const float angle = turn + static_cast<float>(index) * GOLDEN_ANGLE;
					const Vector3 out = basis.Side * std::cos(angle) + basis.Over * std::sin(angle);
					leaf.Base = limb.PointAt(t);
					const Vector3 outward = ((leaf.Base - skeleton.CrownCentre) / skeleton.CrownHalf).Unit();
					if (conifer) {
						leaf.Along = (along * 0.75f + out * 0.75f - UP * (recipe.LeafDroop * 0.6f)).Unit();
						leaf.Facing = (UP + out * 0.3f).Unit();
					} else {
						leaf.Along =
							(along * 0.45f + out * 0.8f + outward * 0.35f - UP * (recipe.LeafDroop * 0.9f))
								.Unit();
						leaf.Facing = (UP * 0.7f + outward * 0.8f +
									   Vector3{random.Signed(), random.Signed(), random.Signed()} * 0.55f)
										  .Unit();
					}
					if (std::abs(leaf.Facing.Dot(leaf.Along)) > 0.96f)
						leaf.Facing = BasisAbout(leaf.Along).Side;
					leaf.Size = random.Range(0.72f, 1.2f);
					leaf.Shade = random.Unit();
					leaf.Phase = limb.Phase;
					leaf.Rank = random.Unit();
					skeleton.Leaves.push_back(leaf);
				}
			}
		}

		// How one level simplifies the skeleton.
		struct LevelPlan {
			uint32_t StemSides;
			uint32_t BranchSides;
			uint32_t TwigSides;
			// Keep every nth point of a limb.
			size_t Stride;
			// Shares of the limbs and leaves kept.
			float Branches;
			float Twigs;
			float Leaves;
			// Crown leaves become plain one-sided blades that face outward.
			bool Outer;
		};
		constexpr std::array<LevelPlan, PLANT_LEVELS> PLANS{{
			{12, 5, 3, 1, 1.0f, 1.0f, 1.0f, false},
			{8, 4, 3, 2, 1.0f, 0.35f, 0.42f, false},
			{5, 3, 0, 3, 0.6f, 0.0f, 0.3f, true},
			{4, 0, 0, 6, 0.0f, 0.0f, 0.12f, true},
		}};

		// The narrowest a leaf of an `Outer` level gets, so that few of them close a crown.
		constexpr float OUTER_LEAF_WIDTH = 0.45f;

		// Whether `Outer` levels show about as much wood as the finest. Leaves made wider
		// hide it, and a shrub loses half of its stems.
		bool KeepsWoodInView(const SpeciesRecipe &recipe) {
			return recipe.LeafWidth >= OUTER_LEAF_WIDTH && recipe.Stems < 3.0f;
		}

		void MeshLimb(
			const SpeciesRecipe &recipe,
			const Skeleton &skeleton,
			const Limb &limb,
			const LevelPlan &plan,
			PlantBuilder &builder
		) {
			const uint32_t sides = limb.Order == 0	 ? plan.StemSides
								   : limb.Order == 1 ? plan.BranchSides
													 : plan.TwigSides;
			if (sides < 3) return;
			std::vector<Ring> rings;
			std::vector<float> flares;
			const size_t last = limb.Points.size() - 1;
			const auto add = [&](const Vector3 &centre, float radius, float t, float flare) {
				Ring ring;
				ring.Centre = centre;
				ring.Radius = radius;
				const float height = std::clamp(centre.Y / skeleton.Height, 0.0f, 1.2f);
				const float inside = 1.0f - CrownDepth(skeleton, centre);
				ring.Occlusion =
					1.0f -
					0.45f * inside * std::min(static_cast<float>(skeleton.Leaves.size()) / 600.0f, 1.0f);
				// Young wood is lighter than the old bark of the stem.
				ring.Colour =
					limb.Order == 0
						? recipe.BarkAccent.Lerp(recipe.BarkColour, std::min(0.35f + t * 1.6f, 1.0f))
						: recipe.BarkColour.Lerp(recipe.BarkAccent, limb.Order == 1 ? 0.25f : 0.4f);
				ring.Sway = height * height + (limb.Order > 0 ? 0.12f * t * t : 0.0f);
				ring.Phase = limb.Phase;
				rings.push_back(ring);
				flares.push_back(flare);
			};
			if (limb.Order == 0 && recipe.RootFlare > 0.0f) {
				// Three rings of buttress below the first step of the stem, the lowest
				// under the ground so a slope shows no gap.
				const float radius = limb.Radii[0];
				const Vector3 direction = limb.DirectionAt(0.0f);
				const std::array<core::Vector2, 3> feet{{{-1.2f, 1.0f}, {0.35f, 0.62f}, {1.6f, 0.2f}}};
				for (const core::Vector2 &foot : feet)
					if (foot.X * radius < (limb.Points[1] - limb.Points[0]).Magnitude() * 0.8f)
						add(limb.Points[0] + direction * (foot.X * radius),
							radius * (1.0f + recipe.RootFlare * foot.Y),
							0.0f,
							0.24f * std::min(recipe.RootFlare, 1.0f) * foot.Y);
			} else {
				add(limb.Points[0], limb.Radii[0], 0.0f, 0.0f);
			}
			for (size_t index = plan.Stride; index <= last; index += plan.Stride) {
				if (index + plan.Stride > last) index = last;
				add(limb.Points[index],
					std::max(limb.Radii[index], 0.002f),
					static_cast<float>(index) / static_cast<float>(last),
					0.0f);
			}
			RingShape shape;
			shape.Lobes = 5.0f;
			// Few-sided stems cannot show buttresses.
			if (limb.Order == 0 && sides >= 8) shape.Depths = flares;
			builder.Tube(rings, sides, true, shape);
		}

		void MeshLeaves(
			const SpeciesRecipe &recipe,
			const Skeleton &skeleton,
			float ageScale,
			const LevelPlan &plan,
			uint32_t budget,
			PlantBuilder &builder
		) {
			if (skeleton.Leaves.empty()) return;
			// Needles stay needles: a sheet for each spray turned a spruce into a broadleaf
			// tree and covered half as much again.
			const LeafShape shape =
				plan.Outer && recipe.Leaf != LeafShape::Needle ? LeafShape::Ovate : recipe.Leaf;
			const size_t each = plan.Outer ? 2 : shape == LeafShape::Ovate ? 4 : 8;
			const size_t room = budget > builder.Triangles() ? (budget - builder.Triangles()) / each : 0;
			const float fit = static_cast<float>(room) / static_cast<float>(skeleton.Leaves.size());
			const float kept = std::min(plan.Leaves, fit);
			if (kept <= 0.0f) return;
			// Fewer leaves of the same total area, up to where one leaf would
			// stand out from the crown.
			const float half = std::min({skeleton.CrownHalf.X, skeleton.CrownHalf.Y, skeleton.CrownHalf.Z});
			const float full = recipe.LeafLength * (0.55f + 0.45f * ageScale);
			const float whole = full / std::sqrt(kept);
			const float length = std::min(whole, std::max(half * 0.75f, full));
			// Needles have the room to get back in width what that limit takes off their
			// length. A young gorse covered a quarter less at the last level without it.
			const bool needles = plan.Outer && shape == LeafShape::Needle;
			const float widen = needles ? (whole * whole) / (length * length) : 1.0f;
			size_t drawn = 0;
			for (const LeafSite &leaf : skeleton.Leaves) {
				if (leaf.Rank >= kept || drawn >= room) continue;
				++drawn;
				const float depth = CrownDepth(skeleton, leaf.Base);
				// Out of the crown, but never down: sky light reaches what faces up, and
				// `Occlusion` already darkens the underside once.
				Vector3 outward = (leaf.Base - skeleton.CrownCentre) / skeleton.CrownHalf;
				outward.Y = std::max(outward.Y, -1.0f) * 0.45f + 0.75f;
				outward = outward.Unit();
				LeafTraits traits;
				// Crowns are dark inside and underneath, which is what gives them form.
				const float lifted = (leaf.Base.Y - skeleton.CrownCentre.Y) / skeleton.CrownHalf.Y;
				traits.Occlusion = std::clamp(0.28f + 0.6f * depth * depth + 0.2f * lifted, 0.2f, 1.0f);
				const float light = std::clamp(leaf.Shade * 0.8f + 0.25f * lifted, 0.0f, 1.0f);
				traits.Colour =
					recipe.LeafColour.Lerp(recipe.LeafAccent, light * 0.75f) * (0.85f + 0.3f * leaf.Shade);
				traits.TipColour = traits.Colour.Lerp(recipe.LeafAccent, 0.3f);
				const float height = std::clamp(leaf.Base.Y / skeleton.Height, 0.0f, 1.2f);
				traits.Sway = height * height + 0.12f;
				traits.Phase = leaf.Phase;
				traits.Outward = outward;
				const float size = length * leaf.Size;
				Vector3 along = leaf.Along;
				Vector3 facing = leaf.Facing;
				if (plan.Outer) {
					// Lies on the crown's surface, so its one face looks out of it. A
					// viewer on the ground sees crowns from the side, so it leans that way.
					traits.OneSided = true;
					// Lit as it grew: by the way it lies, a crown loses half of its shine
					// against the sun, and lights up where its impostor takes over. A crown
					// with too little dark wood is too bright already and goes without.
					if (KeepsWoodInView(recipe))
						traits.ShadedFacing = leaf.Along.Cross(leaf.Facing).Unit().Cross(leaf.Along).Unit();
					const Vector3 aside =
						Vector3{
							leaf.Base.X - skeleton.CrownCentre.X, 0.0f, leaf.Base.Z - skeleton.CrownCentre.Z
						}
							.Unit();
					facing = (aside * 1.2f + UP * (0.25f * lifted + 0.15f) + leaf.Facing * 0.3f).Unit();
					along = (along - facing * (along.Dot(facing) * 0.8f)).Unit();
				}
				builder.Leaf(
					shape,
					leaf.Base,
					along,
					facing,
					size,
					size * widen * std::max(recipe.LeafWidth, plan.Outer ? OUTER_LEAF_WIDTH : 0.0f),
					traits
				);
			}
		}
	}

	void GrowBranched(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		const Stream seeds(request.Seed);
		const float ageScale = AgeScale(request.Age);
		Skeleton skeleton;
		skeleton.Height = recipe.Height * ageScale;
		const auto stems = static_cast<size_t>(recipe.Stems);
		for (size_t index = 0; index < stems; ++index) {
			Stream random = seeds.Fork(index + 1);
			Limb stem;
			stem.Rank = static_cast<float>(index) / static_cast<float>(stems);
			stem.Phase = random.Unit();
			const float turn = static_cast<float>(index) * GOLDEN_ANGLE + random.Unit();
			const Vector3 out{std::cos(turn), 0.0f, std::sin(turn)};
			// Several stems share the ground, so each leans away from the middle.
			const float lean = Radians(recipe.Lean) * (stems > 1 ? random.Range(0.45f, 1.0f) : random.Unit());
			const Vector3 direction = (UP * std::cos(lean) + out * std::sin(lean) +
									   Vector3{request.Wind.X, 0.0f, request.Wind.Y} * 0.12f)
										  .Unit();
			const Vector3 start =
				stems > 1 ? out * (recipe.StemRadius * random.Range(0.5f, 2.5f)) : Vector3{};
			const float length = skeleton.Height * (stems > 1 ? random.Range(0.7f, 1.0f) : 1.0f);
			stem.Points.push_back(start);
			Vector3 heading = direction;
			Vector3 at = start;
			const float step = length / static_cast<float>(STEM_STEPS);
			for (size_t point = 0; point < STEM_STEPS; ++point) {
				// Wanders, then corrects toward the light, so a crooked stem still
				// stands over its root.
				const Vector3 wander{random.Signed(), 0.0f, random.Signed()};
				const float higher = static_cast<float>(point) / static_cast<float>(STEM_STEPS);
				heading =
					(heading + wander * (recipe.Crook * 0.34f) + UP * (0.12f + recipe.LightSeeking * 0.15f) +
					 Vector3{request.Wind.X, 0.0f, request.Wind.Y} * (0.13f * higher))
						.Unit();
				at = at + heading * step;
				stem.Points.push_back(at);
			}
			skeleton.Limbs.push_back(std::move(stem));
			AddBranches(recipe, request.Age, skeleton, skeleton.Limbs.size() - 1, random.Fork(77));
		}
		// Children must follow parents for `Thicken`, which pushing in depth order gives.
		Thicken(skeleton.Limbs, recipe.StemRadius * AgeRadiusScale(request.Age));
		MeasureCrown(skeleton);
		AddLeaves(recipe, request, skeleton, seeds.Fork(1000));

		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			const LevelPlan &plan = PLANS[level];
			PlantBuilder builder(plant.Levels[level]);
			// Wood may take most of the budget of a bare tree and half of a leafy one.
			const auto wood = static_cast<size_t>(
				static_cast<float>(PLANT_TRIANGLES[level]) * (skeleton.Leaves.empty() ? 0.95f : 0.5f)
			);
			for (int order = 0; order <= 2; ++order) {
				const float share = order == 0 ? 1.0f : order == 1 ? plan.Branches : plan.Twigs;
				for (const Limb &limb : skeleton.Limbs) {
					if (limb.Order != order || limb.Rank >= share + (order == 0 ? 1.0f : 0.0f)) continue;
					if (builder.Triangles() >= wood) break;
					// A stem of a shrub far away is hidden by its leaves.
					if (order == 0 && level >= 2 && limb.Rank > 0.5f) continue;
					MeshLimb(recipe, skeleton, limb, plan, builder);
				}
			}
			MeshLeaves(recipe, skeleton, ageScale, plan, PLANT_TRIANGLES[level], builder);
		}
	}
}
