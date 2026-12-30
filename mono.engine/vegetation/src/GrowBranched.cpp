// Trees, shrubs and dead trees: branches, twigs, leaves and the skin of what `RaiseStems` stands.

#include "PlantBuilder.hpp"
#include "Trunks.hpp"

#include <engine/scene/foliage/FoliageSpray.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace engine::vegetation {

	namespace {
		using core::Color3;
		using core::Vector3;

		constexpr size_t BRANCH_STEPS = 6;
		constexpr size_t TWIG_STEPS = 3;
		// da Vinci's rule says 2; measured trees fall between 2 and 2.5, and the
		// upper end keeps limbs lighter than the stem.
		constexpr float PIPE_EXPONENT = 2.35f;

		// The leaves of the poorest branch over those of an average one. Rich branches are the
		// clumps of a crown, and poor ones the gaps between them.
		constexpr float BRANCH_LEAST = 0.25f;
		// How many sprays stand for each leaf a recipe asks of a tree. They are smaller for it.
		constexpr float SPRAYS = 2.0f;
		// The area of all sprays over that of the leaves in their place, before holes.
		constexpr float SPRAY_AREA = 2.0f;
		// How much wider the corners of a broad leaf stand than the leaf that is cut out of them,
		// to cover what one of six corners does.
		constexpr float BROAD_WIDEN = 1.42f;

		// Whether a species carries sprays, as `LeafCut` has them. Needles are sprays
		// already, and narrow leaves hang one by one.
		bool Sprays(const SpeciesRecipe &recipe) {
			return recipe.Leaf != LeafShape::Needle && recipe.Leaf != LeafShape::None &&
				   recipe.LeafWidth >= 0.4f;
		}
		// A bush is walked past, so what is near shows its leaves one by one, with their veins and
		// a rim of their own.
		bool SpraysAt(const SpeciesRecipe &recipe, size_t level) {
			return Sprays(recipe) && (recipe.Form == PlantForm::Tree || level >= 2);
		}

		// Metres of a spray from which its leaves would be as long as a hand, so each of them is a
		// small spray instead.
		constexpr float FINE_SPRAY_LENGTH = 0.6f;

		// What is cut out of a spray of this species. The coarse levels of a tree have so few that each
		// is a bough, which would read as the frond of a fern with leaves in rows.
		LeafCut SprayCut(const SpeciesRecipe &recipe, size_t level) {
			if (recipe.Form == PlantForm::Tree && level > 0) return LeafCut::Bough;
			if (recipe.Form == PlantForm::Tree && recipe.LeafLength >= FINE_SPRAY_LENGTH)
				return LeafCut::FineSpray;
			return recipe.Leaf == LeafShape::Lobed ? LeafCut::LobedSpray : LeafCut::Spray;
		}

		// One stem, branch or twig as a polyline with a radius at each point.
		struct Limb {
			std::vector<Vector3> Points;
			std::vector<float> Radii;
			// Of a stem: what swells it at each point, and for the arm of a fork its own radii, which
			// no branch changes.
			std::vector<float> Girth;
			std::vector<float> Fixed;
			int Order = 0;
			// Of an arm: how many forks are below it, and whether leaves grow at its end.
			uint32_t Forks = 0;
			bool Leafy = false;
			// Index of the parent limb and where on it this one starts, 0 to 1.
			int Parent = -1;
			float At = 0.0f;
			float Phase = 0.0f;
			// Orders limbs for the coarser levels: the lowest ranks stay.
			float Rank = 0.0f;
			// How leafy it is against the others of its tree. One on average.
			float Vigour = 1.0f;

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
			std::vector<SurfaceRoot> Roots;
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

		// A direction with a share of its climb taken off. One that is upright keeps enough to have a way.
		Vector3 Levelled(const Vector3 &direction, float share) {
			return Vector3{direction.X, direction.Y * (1.0f - 0.98f * share), direction.Z}.Unit();
		}

		// Walks a limb out from `start`, bending as it goes. `level` is how far it lies down.
		void Extend(
			Limb &limb,
			const Vector3 &start,
			Vector3 direction,
			float length,
			size_t steps,
			float rise,
			float droop,
			float crook,
			float level,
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
				if (level > 0.0f) direction = Levelled(direction, level * 0.5f);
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
				if (!limb.Fixed.empty()) {
					limb.Radii = limb.Fixed;
					continue;
				}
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
			// Last, so that no branch is thicker for leaving a stem where it swells.
			for (Limb &limb : limbs)
				for (size_t point = 0; point < limb.Girth.size(); ++point)
					limb.Radii[point] *= limb.Girth[point];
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
				twig.Vigour = parent.Vigour * random.Fork(1).Range(0.5f, 1.5f);
				const Vector3 along = parent.DirectionAt(twig.At);
				// Twigs of one branch lie in a flat fan, turned a little from it.
				const Vector3 flat = UP.Cross(along).MagnitudeSquared() > 0.01f ? UP.Cross(along).Unit()
																				: BasisAbout(along).Side;
				const Vector3 side = Turn(
					index % 2 == 0 ? flat : -flat,
					along,
					random.Signed() * (recipe.Crown == CrownShape::Cone ? 0.35f : 1.0f) *
						(1.0f - recipe.Flatness)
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
					recipe.Flatness,
					random
				);
				skeleton.Limbs.push_back(std::move(twig));
			}
		}

		// The branches one stem or one arm carries.
		//
		// @param count  How many.
		// @param bare   The share of it below the first.
		// @param spread How far the longest reach.
		void AddBranches(
			const SpeciesRecipe &recipe,
			float age,
			Skeleton &skeleton,
			size_t stemIndex,
			size_t count,
			float bare,
			float spread,
			const Stream &seeds
		) {
			const float height = skeleton.Limbs[stemIndex].Length();
			const auto whorl = static_cast<size_t>(recipe.Whorl);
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
				branch.Vigour = random.Fork(10).Range(BRANCH_LEAST, 2.0f - BRANCH_LEAST);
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
				Vector3 direction = (axis * std::cos(angle) + out * std::sin(angle)).Unit();
				// The outline is a horizontal reach, so a steep branch is longer. One
				// near the top may not outgrow the stem it stands on.
				float reach = spread * CrownReach(recipe.Crown, u) * random.Range(0.8f, 1.12f);
				if (recipe.WindLean > 0.0f) {
					// Buds on the side the wind comes from die, and the others grow away from it.
					reach *=
						1.0f - 0.95f * recipe.WindLean * std::clamp(0.2f - 1.4f * direction.X, 0.0f, 1.0f);
					direction = (direction + Vector3{1.1f * recipe.WindLean, 0.0f, 0.0f}).Unit();
				}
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
					recipe.Flatness,
					random
				);
				skeleton.Limbs.push_back(std::move(branch));
				const float share =
					std::clamp(length / std::max(spread, 0.01f), 0.25f, 1.2f) * (0.4f + 0.6f * age);
				AddTwigs(recipe, skeleton, skeleton.Limbs.size() - 1, share, random.Fork(9));
			}
		}

		// @param leaf How long a leaf is.
		void MeasureCrown(Skeleton &skeleton, float leaf) {
			Vector3 low{1e9f, 1e9f, 1e9f};
			Vector3 high{-1e9f, -1e9f, -1e9f};
			for (const Limb &limb : skeleton.Limbs) {
				if (limb.Leafy) {
					// Its tuft stands round its end.
					low = low.Min(limb.Points.back() - Vector3{leaf, leaf * 0.3f, leaf});
					high = high.Max(limb.Points.back() + Vector3{leaf, leaf, leaf});
					continue;
				}
				if (limb.Order == 0 && skeleton.Limbs.size() > 1) continue;
				for (const Vector3 &point : limb.Points) {
					low = low.Min(point);
					high = high.Max(point);
				}
			}
			skeleton.CrownCentre = (low + high) * 0.5f;
			skeleton.CrownHalf = ((high - low) * 0.5f).Max({0.05f, 0.05f, 0.05f});
		}

		void AddLeaves(
			const SpeciesRecipe &recipe, const GrowthRequest &request, Skeleton &skeleton, const Stream &seeds
		) {
			if (recipe.Leaf == LeafShape::None) return;
			const auto wanted = static_cast<size_t>(std::round(
				recipe.LeafCount * request.Leaves * (0.15f + 0.85f * request.Age * request.Age) *
				(SpraysAt(recipe, 0) ? SPRAYS : 1.0f)
			));
			// Leaves sit on twigs and on the outer half of branches; a stem with
			// neither carries its own.
			struct Carrier {
				size_t Limb;
				float From;
				float Weight;
			};
			std::vector<Carrier> carriers;
			float total = 0.0f;
			for (size_t index = 0; index < skeleton.Limbs.size(); ++index) {
				const Limb &limb = skeleton.Limbs[index];
				if (!limb.Leafy && limb.Order == 0 &&
					skeleton.Limbs.size() > static_cast<size_t>(recipe.Stems))
					continue;
				float from = limb.Order == 2 ? 0.1f : limb.Order == 1 ? 0.45f : 0.3f;
				if (recipe.Tufted > 0.0f) from += (0.9f - from) * recipe.Tufted;
				const float length = limb.Length() * (1.0f - from);
				// Its share of the leaves, for its length and how well it does.
				carriers.push_back({index, from, length * limb.Vigour});
				total += length * limb.Vigour;
			}
			if (carriers.empty() || total <= 0.0f || wanted == 0) return;
			skeleton.Leaves.reserve(wanted + carriers.size());
			const bool conifer = recipe.Leaf == LeafShape::Needle;
			float owed = 0.0f;
			for (size_t carrier = 0; carrier < carriers.size(); ++carrier) {
				const Carrier &from = carriers[carrier];
				const Limb &limb = skeleton.Limbs[from.Limb];
				Stream random = seeds.Fork(carrier + 1);
				owed += static_cast<float>(wanted) * from.Weight / total;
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
					} else if (recipe.Tufted > 0.0f) {
						// A rosette: the youngest stand up along the twig and the oldest lie back over it.
						const float rise = 0.45f + (random.Range(-0.35f, 1.5f) - 0.45f) * recipe.Tufted;
						leaf.Along = (along * rise + out * 0.8f + outward * (0.35f * (1.0f - recipe.Tufted)) -
									  UP * (recipe.LeafDroop * 0.9f))
										 .Unit();
						leaf.Facing = (along * 0.9f + UP * 0.4f - out * 0.3f).Unit();
					} else {
						leaf.Along =
							(along * 0.45f + out * 0.8f + outward * 0.35f - UP * (recipe.LeafDroop * 0.9f))
								.Unit();
						leaf.Facing = (UP * 0.7f + outward * 0.8f +
									   Vector3{random.Signed(), random.Signed(), random.Signed()} * 0.55f)
										  .Unit();
					}
					if (recipe.Flatness > 0.0f) {
						leaf.Along = Levelled(leaf.Along, recipe.Flatness * 0.9f);
						leaf.Facing = leaf.Facing.Lerp(UP, recipe.Flatness * 0.8f).Unit();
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

		// The length of a leaf that stands for `kept` of all of them.
		float LeafLengthOf(const SpeciesRecipe &recipe, float ageScale) {
			const float own = recipe.LeafLength * (0.55f + 0.45f * ageScale);
			return SpraysAt(recipe, 0) ? own * std::sqrt(SPRAY_AREA / SPRAYS) : own;
		}

		// How open each place in a crown is to the sky, through the leaves that grew there. So a
		// clump is dark within and light at its edge, and the light falls in where a gap is.
		class CrownLight {
		  public:
			CrownLight(const SpeciesRecipe &recipe, const Skeleton &skeleton, float ageScale) {
				if (skeleton.Leaves.empty()) return;
				Half = skeleton.CrownHalf * 1.1f + Vector3{0.05f, 0.05f, 0.05f};
				Low = skeleton.CrownCentre - Half;
				const float length = LeafLengthOf(recipe, ageScale);
				const Vector3 cell = Half * (2.0f / static_cast<float>(SIDE));
				// Half of a leaf's area stands across the light on average, and an ovate leaf fills
				// half of the box round it.
				const float each = 0.5f * 0.5f * length * length * recipe.LeafWidth *
								   (SpraysAt(recipe, 0) ? FillOf(SprayCut(recipe, 0)) : 1.0f) /
								   (cell.X * cell.Y * cell.Z);
				std::vector<float> thick(SIDE * SIDE * SIDE);
				for (const LeafSite &leaf : skeleton.Leaves) {
					const auto [x, y, z] = CellOf(leaf.Base + leaf.Along * (length * 0.5f));
					thick[Index(x, y, z)] += each * leaf.Size * leaf.Size;
				}
				// Most of the sky's light comes from above. `crown-shade.glsl` has the same ways.
				Open.assign(thick.size(), 0.0f);
				std::vector<float> depth(thick.size());
				Cross(thick, depth, 1, 1, 0.0f, 0.2f, cell.Y);
				Cross(thick, depth, 1, -1, 0.0f, 0.12f, cell.Y);
				for (const int axis : {0, 2}) {
					const float width = axis == 0 ? cell.X : cell.Z;
					// A flat crown has lower cells than the light climbs in one.
					const float climb = std::min(0.34f / 0.94f * width, cell.Y);
					for (const int side : {1, -1})
						Cross(thick, depth, axis, side, climb / cell.Y, 0.17f, std::hypot(width, climb));
				}
			}

			// 0 to 1, between the middles of the cells round `point`.
			float At(const Vector3 &point) const {
				if (Open.empty()) return 1.0f;
				const Vector3 place = (point - Low) / Half * (0.5f * SIDE) - Vector3{0.5f, 0.5f, 0.5f};
				const auto held = [](float value) {
					return std::clamp(value, 0.0f, static_cast<float>(SIDE - 1) - 1e-3f);
				};
				const float x = held(place.X), y = held(place.Y), z = held(place.Z);
				const int i = static_cast<int>(x), j = static_cast<int>(y), k = static_cast<int>(z);
				float open = 0.0f;
				for (int corner = 0; corner < 8; ++corner) {
					const int a = corner & 1, b = corner >> 1 & 1, c = corner >> 2;
					const auto part = [](float value, int whole, int next) {
						const float over = value - static_cast<float>(whole);
						return next != 0 ? over : 1.0f - over;
					};
					open += Open[Index(i + a, j + b, k + c)] * part(x, i, a) * part(y, j, b) * part(z, k, c);
				}
				return open;
			}

		  private:
			// Cells a side. A clump is a few of them.
			static constexpr int SIDE = 14;

			static size_t Index(int x, int y, int z) {
				return static_cast<size_t>((z * SIDE + y) * SIDE + x);
			}
			std::array<int, 3> CellOf(const Vector3 &point) const {
				const Vector3 place = (point - Low) / Half * (0.5f * SIDE);
				const auto held = [](float value) {
					return std::clamp(static_cast<int>(std::clamp(value, -1.0f, SIDE + 1.0f)), 0, SIDE - 1);
				};
				return {held(place.X), held(place.Y), held(place.Z)};
			}

			// Adds the sky of one way to `Open`. It goes through the cells layer by layer from where
			// that light comes in, so each asks only the one before it.
			//
			// @param depth Room to work in, as large as `thick`.
			// @param axis  Which way a layer lies, 0 to 2, and on which `side` the light comes in.
			// @param climb Cells it comes down from one layer to the next, below one.
			// @param share Of all the sky's light.
			// @param step  Metres from one layer to the next.
			void Cross(
				const std::vector<float> &thick,
				std::vector<float> &depth,
				int axis,
				int side,
				float climb,
				float share,
				float step
			) {
				const auto lies = [axis](int layer, int height, int across) {
					return axis == 0   ? Index(layer, height, across)
						   : axis == 1 ? Index(height, layer, across)
									   : Index(across, height, layer);
				};
				for (int count = 0; count < SIDE; ++count) {
					const int layer = side > 0 ? SIDE - 1 - count : count;
					for (int height = 0; height < SIDE; ++height)
						for (int across = 0; across < SIDE; ++across) {
							const size_t own = lies(layer, height, across);
							// `depth` is up to a cell's far side, so half of its own leaves come off.
							float before = 0.0f;
							const auto add = [&](int from, float part) {
								if (count > 0 && from < SIDE)
									before += part * depth[lies(layer + side, from, across)];
							};
							add(height, 1.0f - climb);
							add(height + 1, climb);
							depth[own] = before + thick[own] * step;
							Open[own] += share * std::exp(-before - 0.5f * thick[own] * step);
						}
				}
			}

			Vector3 Low, Half{1.0f, 1.0f, 1.0f};
			std::vector<float> Open;
		};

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

		// The openness of a vertex from the share of the sky its place has. The outermost leaf
		// still has half a crown behind it and counts as open.
		float OpenOf(float sky) {
			return std::clamp(0.17f + 1.17f * sky, 0.17f, 1.0f);
		}

		void MeshLimb(
			const SpeciesRecipe &recipe,
			const Skeleton &skeleton,
			const Limb &limb,
			const CrownLight &light,
			const LevelPlan &plan,
			PlantBuilder &builder
		) {
			// Each fork halves what a stem is seen by.
			const uint32_t sides =
				limb.Order == 0 ? std::max(plan.StemSides - std::min(limb.Forks * 2, plan.StemSides - 3), 3u)
				: limb.Order == 1 ? plan.BranchSides
								  : plan.TwigSides;
			if (sides < 3) return;
			const PlantBuilder::Mark before = builder.Here();
			std::vector<Ring> rings;
			std::vector<float> flares;
			const size_t last = limb.Points.size() - 1;
			// A belly needs its rings, and an arm has fewer points than a stem.
			const size_t stride = std::min(
				recipe.Swell > 0.0f && limb.Order == 0 ? std::min<size_t>(plan.Stride, 3) : plan.Stride, last
			);
			const auto add = [&](const Vector3 &centre, float radius, float t, float flare) {
				Ring ring;
				ring.Centre = centre;
				ring.Radius = radius;
				const float height = std::clamp(centre.Y / skeleton.Height, 0.0f, 1.2f);
				// Below the crown the light comes in from the sides, and less of it the nearer a place is to
				// the leaves over it. A trunk that stayed light up to them would end there like a sawn post.
				const float within = std::clamp(
					(centre.Y - skeleton.CrownCentre.Y) / skeleton.CrownHalf.Y * 0.9f + 1.95f, 0.0f, 1.0f
				);
				ring.Occlusion = 1.0f + (0.7f * OpenOf(light.At(centre)) - 1.0f) * within;
				// Young wood is lighter than the old bark of the stem.
				ring.Colour =
					limb.Order == 0
						? recipe.BarkAccent.Lerp(
							  recipe.BarkColour, limb.Forks > 0 ? 1.0f : std::min(0.35f + t * 1.6f, 1.0f)
						  )
						: recipe.BarkColour.Lerp(recipe.BarkAccent, limb.Order == 1 ? 0.25f : 0.4f);
				ring.Sway = height * height + (limb.Order > 0 ? 0.12f * t * t : 0.0f);
				ring.Phase = limb.Phase;
				rings.push_back(ring);
				flares.push_back(flare);
			};
			if (limb.Order == 0 && limb.Parent < 0 && recipe.RootFlare > 0.0f) {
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
			for (size_t index = stride; index <= last; index += stride) {
				if (index + stride > last) index = last;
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
			if (recipe.Moss > 0.0f && limb.Order < 2) builder.Moss(before, recipe.Moss, skeleton.Height);
		}

		// A root above the ground: a round edge, and below it the wall of a buttress.
		void MeshRoot(
			const SpeciesRecipe &recipe,
			const Skeleton &skeleton,
			const SurfaceRoot &root,
			size_t level,
			PlantBuilder &builder
		) {
			constexpr std::array<size_t, PLANT_LEVELS> STEPS{7, 5, 3, 2};
			constexpr std::array<uint32_t, PLANT_LEVELS> SIDES{7, 5, 4, 3};
			// How deep a root goes under the ground, so that a slope shows no gap.
			const float deep = 0.25f + root.Reach * 0.12f;
			const PlantBuilder::Mark before = builder.Here();
			const float web = recipe.RootWeb;
			const size_t steps = STEPS[level];
			std::vector<Ring> rings;
			const auto ringAt = [&](const Vector3 &centre, float t) {
				Ring ring;
				ring.Centre = centre;
				ring.Radius = root.Radius * (1.0f - (0.35f + 0.25f * web) * t);
				ring.Occlusion = 0.75f - 0.2f * t;
				ring.Colour = recipe.BarkColour.Lerp(recipe.BarkAccent, 0.25f + 0.45f * t);
				ring.Phase = root.Phase;
				const float height = std::clamp(centre.Y / skeleton.Height, 0.0f, 1.0f);
				ring.Sway = height * height;
				return ring;
			};
			for (size_t index = 0; index <= steps; ++index) {
				const float t = static_cast<float>(index) / static_cast<float>(steps);
				rings.push_back(ringAt(root.At(t, web), t));
			}
			// A stilt goes on down, and the ridge of a buttress runs out along the ground.
			rings.push_back(ringAt(rings.back().Centre + root.Out * (deep * web * 1.5f) - UP * deep, 1.0f));
			builder.Tube(rings, SIDES[level], false);
			if (web > 0.02f) {
				const Vector3 side{-root.Out.Z, 0.0f, root.Out.X};
				for (const float hand : {1.0f, -1.0f}) {
					uint32_t last = 0;
					for (size_t index = 0; index <= steps; ++index) {
						const Ring &ring = rings[index];
						const float fall = (ring.Centre.Y + deep) * web;
						for (const float down : {0.0f, 1.0f}) {
							PlantVertex vertex;
							// Thicker at the ground than under its edge.
							vertex.Position = ring.Centre +
											  side * (hand * ring.Radius * (0.85f + 0.9f * down)) -
											  UP * (fall * down);
							vertex.Normal = (side * hand + root.Out * 0.25f + UP * 0.2f).Unit();
							const float out =
								root.Reach * static_cast<float>(index) / static_cast<float>(steps);
							vertex.UV = {
								out / (2.0f * PI * std::max(recipe.StemRadius, 0.05f)), vertex.Position.Y
							};
							vertex.Colour = ring.Colour;
							vertex.Occlusion = ring.Occlusion * (0.9f - 0.25f * down);
							vertex.Sway = down > 0.0f ? 0.0f : ring.Sway;
							vertex.Phase = ring.Phase;
							const uint32_t made = builder.Vertex(vertex);
							if (down > 0.0f && index > 0) {
								if (hand > 0.0f) {
									builder.Triangle(last, made, last + 1);
									builder.Triangle(last, made - 1, made);
								} else {
									builder.Triangle(last, last + 1, made);
									builder.Triangle(last, made, made - 1);
								}
							}
							if (down > 0.0f) last = made - 1;
						}
					}
				}
			}
			if (recipe.Moss > 0.0f) builder.Moss(before, recipe.Moss, skeleton.Height);
			(void)builder.KeepWithin(before, PLANT_TRIANGLES[level]);
		}

		void MeshLeaves(
			const SpeciesRecipe &recipe,
			const Skeleton &skeleton,
			const CrownLight &open,
			float ageScale,
			size_t level,
			uint32_t budget,
			PlantBuilder &builder
		) {
			if (skeleton.Leaves.empty()) return;
			const LevelPlan &plan = PLANS[level];
			const bool sprays = SpraysAt(recipe, level);
			// Needles stay needles: a sheet for each spray turned a spruce into a broadleaf
			// tree and covered half as much again.
			const LeafShape shape =
				plan.Outer && recipe.Leaf != LeafShape::Needle ? LeafShape::Ovate : recipe.Leaf;
			// Leafy trees make a wood, and their last level has to look like one up to where impostors
			// begin. Nothing else has the use of so many triangles there.
			const bool boughs = sprays && SprayCut(recipe, level) == LeafCut::Bough;
			constexpr uint32_t FAR_TRIANGLES = 640;
			const bool forked = recipe.Forks >= 1.0f && recipe.Form == PlantForm::Tree;
			if (level + 1 == PLANT_LEVELS && !boughs)
				budget = std::min(budget, forked ? 2 * FAR_TRIANGLES : FAR_TRIANGLES);
			const auto left = budget > builder.Triangles() ? budget - builder.Triangles() : size_t{0};
			// A leaf close by has more corners where all of them fit: the finest level of any
			// plant, and the next of a bush, which one walks past.
			const bool broad = shape == LeafShape::Ovate && !plan.Outer && !sprays && Sprays(recipe);
			const bool round =
				shape == LeafShape::Ovate && !plan.Outer && !sprays && !broad &&
				(plan.Leaves >= 1.0f || recipe.Form == PlantForm::Shrub) &&
				static_cast<float>(skeleton.Leaves.size() * 8) * plan.Leaves < static_cast<float>(left);
			const size_t each = plan.Outer ? 2 : sprays || (shape == LeafShape::Ovate && !round) ? 4 : 8;
			const size_t room = left / each;
			const float fit = static_cast<float>(room) / static_cast<float>(skeleton.Leaves.size());
			const float kept = std::min(boughs && level + 1 == PLANT_LEVELS ? 0.12f : plan.Leaves, fit);
			if (kept <= 0.0f) return;
			// Fewer leaves of the same total area, up to where one leaf would
			// stand out from the crown.
			const float across = std::min(skeleton.CrownHalf.X, skeleton.CrownHalf.Z);
			// Leaves that lie flat stick out of no layer, however low it is.
			const float half =
				std::min(across, std::max(skeleton.CrownHalf.Y, across * 0.42f * recipe.Flatness));
			const float full = LeafLengthOf(recipe, ageScale);
			// A bush turns its leaves into sprays on the way, and those have holes. So have the sprays of a
			// tree, and its boughs fewer.
			const float before = SpraysAt(recipe, 0) ? FillOf(SprayCut(recipe, 0)) : 1.0f;
			const float holes = sprays ? before / FillOf(SprayCut(recipe, level)) : 1.0f;
			const float whole = full * std::sqrt(holes / kept);
			// The leaves of a tuft are its outline: they get wider and not longer.
			const bool swords = recipe.Tufted > 0.0f && recipe.LeafWidth < 0.4f;
			const float length = swords ? full * 1.1f : std::min(whole, std::max(half * 0.75f, full));
			// Needles have the room to get back in width what that limit takes off their
			// length. A young gorse covered a quarter less at the last level without it.
			const bool needles = plan.Outer && shape == LeafShape::Needle;
			// Up to where a needle is wider than a pixel its spray is cut out like those of leaves.
			const bool twigs = shape == LeafShape::Needle && !plan.Outer;
			// Four corners fill less of the box round a sword than eight.
			const float slim = !swords || round ? 1.0f : plan.Outer ? 1.55f : 1.2f;
			const float widen = needles || swords ? slim * (whole * whole) / (length * length)
								: broad			  ? BROAD_WIDEN
												  : 1.0f;
			size_t drawn = 0;
			for (const LeafSite &leaf : skeleton.Leaves) {
				if (leaf.Rank >= kept || drawn >= room) continue;
				++drawn;
				// Out of the crown, but never down: sky light reaches what faces up, and
				// `Occlusion` already darkens the underside once.
				Vector3 outward = (leaf.Base - skeleton.CrownCentre) / skeleton.CrownHalf;
				// The crown of a tree is a ball that turns one side to the sun, and what grows low is lit
				// from above.
				const bool ball = recipe.Form == PlantForm::Tree && sprays;
				outward.Y = std::max(outward.Y, -1.0f) * (ball ? 0.6f : 0.45f) + (ball ? 0.55f : 0.75f);
				outward = outward.Unit();
				LeafTraits traits;
				// Crowns are dark inside and underneath, which is what gives them form.
				const float lifted = (leaf.Base.Y - skeleton.CrownCentre.Y) / skeleton.CrownHalf.Y;
				traits.Occlusion = OpenOf(open.At(leaf.Base + leaf.Along * (full * 0.5f)));
				traits.Cut = broad ? LeafCut::Broad : !sprays ? LeafCut::None : SprayCut(recipe, level);
				// Leaves in the sun are the lighter and yellower ones, those in the shade are thin,
				// dark and blue.
				const float sunny = std::clamp(traits.Occlusion * 1.5f - 0.35f, 0.0f, 1.0f);
				const float light = std::clamp(leaf.Shade * 0.6f + 0.6f * sunny - 0.1f, 0.0f, 1.0f);
				traits.Colour =
					recipe.LeafColour.Lerp(recipe.LeafAccent, light * 0.8f) * (0.85f + 0.3f * leaf.Shade);
				// A bough has leaves of every green, so none stands out from the others.
				if (traits.Cut == LeafCut::Bough)
					traits.Colour =
						recipe.LeafColour.Lerp(recipe.LeafAccent, 0.1f + 0.48f * sunny + 0.12f * leaf.Shade);
				const float cool = (1.0f - sunny) * 0.22f;
				traits.Colour.R *= 1.0f - cool;
				traits.Colour.B *= 1.0f + cool;
				traits.TipColour = traits.Colour.Lerp(recipe.LeafAccent, 0.3f);
				const float height = std::clamp(leaf.Base.Y / skeleton.Height, 0.0f, 1.2f);
				traits.Sway = height * height + 0.12f;
				traits.Phase = leaf.Phase;
				traits.Outward = outward;
				traits.Round = round;
				if (ball) traits.Glitter = 0.2f;
				if (swords) traits.Fold = std::min(2.0f * recipe.LeafWidth, 1.0f);
				// The few boughs of the last level lie less over each other, so smaller ones cover as much.
				// The largest would close the air between the layers of a whorled crown.
				const bool layered = level + 1 == PLANT_LEVELS && recipe.Whorl >= 1.0f;
				const float loose = 0.94f - (layered ? 0.24f * recipe.Flatness : 0.0f);
				const float size = length * leaf.Size * (ball && plan.Outer ? loose : 1.0f);
				Vector3 along = leaf.Along;
				Vector3 facing = leaf.Facing;
				if (plan.Outer) {
					// Turned a little out of the crown, to where a viewer on the ground stands. Just so
					// far that the leaves in view stand as near as in the finest crown: turned further,
					// they hide the far side, and the crown is too bright with the sun behind the viewer
					// and too dark against it. Needles seen along their sheet show nothing, so they turn
					// more. The sprays of a cone hang one over the other and turn all the way, or the
					// ground shows between them.
					const float turned = !needles ? 0.2f : recipe.Crown == CrownShape::Cone ? 1.0f : 0.5f;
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
					facing = ((aside * 1.2f + UP * (0.25f * lifted + 0.15f)) * turned +
							  leaf.Facing * (1.0f - 0.7f * turned))
								 .Unit();
					along = (along - facing * (along.Dot(facing) * 0.8f)).Unit();
				}
				const float width =
					size * widen *
					std::max(recipe.LeafWidth, plan.Outer && !swords ? OUTER_LEAF_WIDTH : 0.0f);
				if (!twigs) {
					builder.Leaf(shape, leaf.Base, along, facing, size, width, traits);
					continue;
				}
				// The end of a branch and one beside it, by turns on either hand. Both together cover what
				// the spikes of a coarser level do.
				// The needles of a bush lie closer over each other, so there they are smaller.
				const float first = recipe.Form == PlantForm::Shrub ? 0.86f : 0.92f;
				const float second = first - 0.08f;
				traits.Cut = LeafCut::Needles;
				builder.Leaf(LeafShape::Ovate, leaf.Base, along, facing, size * first, width * first, traits);
				const Vector3 aside = along.Cross(facing).Unit() * (leaf.Shade < 0.5f ? 1.0f : -1.0f);
				builder.Leaf(
					LeafShape::Ovate,
					leaf.Base + along * (size * 0.12f),
					(along * 0.62f + aside * 0.75f + facing * 0.16f).Unit(),
					facing,
					size * second,
					width * second,
					traits
				);
			}
		}

		// What an eye far off sees of a leafy mesh, from three sides at its own height and from
		// three above.
		struct CrownView {
			// The share of the plant's pixels that is wood.
			float Wood = 0.0f;
			// The light of a pixel of wood over one of leaves, for each colour.
			Color3 WoodOverLeaves{1.0f, 1.0f, 1.0f};
		};

		// The light a vertex sends on for its colour: from the sky, and from a sun forty degrees up
		// that stands on each of four sides for a quarter of the time. Bark stands upright and lets
		// none through, so it is darker beside leaves than the sky alone tells.
		float LightOf(const PlantVertex &vertex) {
			constexpr float LOW = 0.766f, HIGH = 0.643f;
			float sun = 0.0f;
			for (const Vector3 &way :
				 {Vector3{LOW, HIGH, 0.0f}, {-LOW, HIGH, 0.0f}, {0.0f, HIGH, LOW}, {0.0f, HIGH, -LOW}}) {
				const float faced = vertex.Normal.Dot(way);
				const float through = vertex.Tissue == PlantTissue::Wood ? 0.0f : 0.5f;
				sun += 0.25f * std::max(faced, -through * faced);
			}
			// A clear day's sky sends a level surface about a third of what the sun sends one that
			// faces it.
			return 0.36f * vertex.Occlusion + sun;
		}

		// Takes the crown for a ball of even leaves, where what lies deeper shows less often.
		// Drawing twelve trees from twelve sides agreed within 4 % of the pixels, at 60 and at 700
		// pixels alike.
		//
		// @param outer Whether its leaves are one triangle seen from both sides, not two.
		// @param lit   Whether to work out `WoodOverLeaves`, which takes most of the time.
		CrownView ViewCrown(const Skeleton &skeleton, const PlantMesh &mesh, bool outer, bool lit) {
			// Triangles looked at. More change no share by half a hundredth.
			constexpr size_t SAMPLES = 1000;
			const size_t step = std::max<size_t>(mesh.Triangles() / SAMPLES, 1) | 1;
			// They lie all over the mesh, so what the six sides need of each is read once.
			struct Sample {
				// Twice its area along its normal.
				Vector3 Spanned;
				// In half crowns from the middle.
				Vector3 Place;
				std::array<Color3, 3> Colours;
				std::array<float, 3> Lights{};
				float Fill = 1.0f;
				bool Wood = false;
			};
			const Vector3 half = skeleton.CrownHalf;
			std::vector<Sample> samples;
			samples.reserve(mesh.Triangles() / step + 1);
			for (size_t at = 0; at + 2 < mesh.Indices.size(); at += 3 * step) {
				const std::array<const PlantVertex *, 3> corners{
					&mesh.Vertices[mesh.Indices[at]],
					&mesh.Vertices[mesh.Indices[at + 1]],
					&mesh.Vertices[mesh.Indices[at + 2]]
				};
				const Vector3 &a = corners[0]->Position, &b = corners[1]->Position, &c = corners[2]->Position;
				Sample &sample = samples.emplace_back();
				sample.Spanned = (b - a).Cross(c - a);
				sample.Place = ((a + b + c) / 3.0f - skeleton.CrownCentre) / half;
				sample.Fill = FillOf(corners[0]->Cut);
				sample.Wood = corners[0]->Tissue == PlantTissue::Wood;
				if (!lit) continue;
				for (size_t corner = 0; corner < corners.size(); ++corner) {
					sample.Colours[corner] = corners[corner]->Colour;
					sample.Lights[corner] = LightOf(*corners[corner]);
				}
			}
			std::array<float, 2> areas{};
			std::array<Color3, 2> lights{};
			for (int side = 0; side < 6; ++side) {
				const float turn = static_cast<float>(side) * PI / 3.0f, up = side % 2 == 0 ? 0.0f : 0.64f;
				const float flat = std::sqrt(1.0f - up * up);
				const Vector3 way{flat * std::cos(turn), up, flat * std::sin(turn)};
				const Vector3 squeezed = way / half;
				const float stretch = squeezed.Magnitude();
				const auto areaOf = [&](const Sample &sample) {
					const float area = 0.5f * sample.Spanned.Dot(way);
					return (outer && !sample.Wood ? std::abs(area) : area) * sample.Fill;
				};
				float leaves = 0.0f;
				for (const Sample &sample : samples)
					if (!sample.Wood) leaves += std::max(areaOf(sample), 0.0f);
				const float dense =
					leaves * static_cast<float>(step) / (4.0f / 3.0f * PI * half.X * half.Y * half.Z);
				for (const Sample &sample : samples) {
					const float area = areaOf(sample);
					if (!(area > 0.0f)) continue;
					const float along = sample.Place.Dot(squeezed) / stretch;
					const float inside = along * along - sample.Place.Dot(sample.Place) + 1.0f;
					float before = 0.0f;
					if (inside > 0.0f) {
						const float root = std::sqrt(inside);
						before = (std::max(root - along, 0.0f) - std::max(-root - along, 0.0f)) / stretch;
					}
					const float seen = area * std::exp(-dense * before);
					const size_t kind = sample.Wood ? 1 : 0;
					areas[kind] += seen;
					if (!lit) continue;
					for (size_t corner = 0; corner < sample.Colours.size(); ++corner)
						lights[kind] =
							lights[kind] + sample.Colours[corner] * (seen / 3.0f * sample.Lights[corner]);
				}
			}
			CrownView view;
			if (areas[0] <= 0.0f || areas[1] <= 0.0f) return view;
			view.Wood = areas[1] / (areas[0] + areas[1]);
			if (!lit) return view;
			const auto over = [&](float wood, float leaves) {
				return (wood / areas[1]) / std::max(leaves / areas[0], 1e-6f);
			};
			view.WoodOverLeaves = {
				over(lights[1].R, lights[0].R), over(lights[1].G, lights[0].G), over(lights[1].B, lights[0].B)
			};
			return view;
		}

		// A coarse level drops twigs, and leaves stand in their pixels. Those leaves lose of each
		// colour what the twigs took from the crown, or a tree grows brighter and greener as it goes
		// away. They gain of none: that would be tinted with the leaves in autumn.
		void DimForLostTwigs(const Skeleton &skeleton, Plant &plant) {
			if (skeleton.Leaves.empty()) return;
			const CrownView fine = ViewCrown(skeleton, plant.Levels[0], PLANS[0].Outer, true);
			for (size_t level = 1; level < PLANT_LEVELS; ++level) {
				PlantMesh &mesh = plant.Levels[level];
				const float kept = ViewCrown(skeleton, mesh, PLANS[level].Outer, false).Wood;
				const float lost = std::max(fine.Wood - kept, 0.0f) / std::max(1.0f - kept, 0.1f);
				const auto left = [&](float over) { return 1.0f - lost * std::max(1.0f - over, 0.0f); };
				const Color3 &over = fine.WoodOverLeaves;
				const Color3 dimmed{left(over.R), left(over.G), left(over.B)};
				for (PlantVertex &vertex : mesh.Vertices)
					if (vertex.Tissue != PlantTissue::Wood) vertex.Colour = vertex.Colour * dimmed;
			}
		}
	}

	void GrowBranched(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		const Stream seeds(request.Seed);
		const float ageScale = AgeScale(request.Age);
		Skeleton skeleton;
		skeleton.Height = recipe.Height * ageScale;
		Framework frame = RaiseStems(recipe, request, LOOKS_CIRCLE);
		skeleton.Roots = std::move(frame.Roots);
		const float spread = recipe.Spread * ageScale;
		const float branches = recipe.BranchCount * (0.35f + 0.65f * request.Age);
		const auto stems = static_cast<size_t>(recipe.Stems);
		const auto ends = static_cast<float>(std::ranges::count(frame.Boles, true, &Bole::Last));
		const bool forked = frame.Boles.size() > stems;
		// Which limb each bole became.
		std::vector<int> limbs;
		float owed = 0.0f;
		for (size_t index = 0; index < frame.Boles.size(); ++index) {
			Bole &bole = frame.Boles[index];
			Limb limb;
			limb.Points = std::move(bole.Points);
			limb.Phase = bole.Phase;
			limb.Forks = bole.Forks;
			limb.Rank = static_cast<float>(bole.Stem) / static_cast<float>(stems);
			if (forked)
				limb.Fixed = std::move(bole.Radii);
			else if (recipe.Swell > 0.0f || !skeleton.Roots.empty())
				limb.Girth = std::move(bole.Girth);
			if (bole.Parent >= 0) {
				limb.Parent = limbs[static_cast<size_t>(bole.Parent)];
				limb.At = 1.0f;
			}
			limbs.push_back(static_cast<int>(skeleton.Limbs.size()));
			skeleton.Limbs.push_back(std::move(limb));
			const size_t own = skeleton.Limbs.size() - 1;
			if (!forked) {
				AddBranches(
					recipe,
					request.Age,
					skeleton,
					own,
					static_cast<size_t>(std::round(branches / std::max(recipe.Stems, 1.0f))),
					recipe.BareStem,
					spread,
					seeds.Fork(bole.Stem + 1).Fork(77)
				);
				continue;
			}
			if (!bole.Last) continue;
			owed += branches / ends;
			const auto count = static_cast<size_t>(owed);
			owed -= static_cast<float>(count);
			skeleton.Limbs[own].Leafy = count == 0;
			// The arms stand apart already, so what each carries is a small crown.
			if (count > 0)
				AddBranches(
					recipe, request.Age, skeleton, own, count, 0.3f, spread * 0.5f, seeds.Fork(index + 200)
				);
		}
		// Children must follow parents for `Thicken`, which pushing in depth order gives.
		Thicken(skeleton.Limbs, recipe.StemRadius * AgeRadiusScale(request.Age));
		MeasureCrown(skeleton, recipe.LeafLength * ageScale);
		AddLeaves(recipe, request, skeleton, seeds.Fork(1000));
		const CrownLight light(recipe, skeleton, ageScale);

		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			const LevelPlan &plan = PLANS[level];
			PlantBuilder builder(plant.Levels[level]);
			// A list of megabytes that grows by halves is copied over and over.
			plant.Levels[level].Indices.reserve(PLANT_TRIANGLES[level] * 3);
			plant.Levels[level].Vertices.reserve(PLANT_TRIANGLES[level] * 2);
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
					MeshLimb(recipe, skeleton, limb, light, plan, builder);
				}
			}
			for (const SurfaceRoot &root : skeleton.Roots)
				if (builder.Triangles() < wood) MeshRoot(recipe, skeleton, root, level, builder);
			MeshLeaves(recipe, skeleton, light, ageScale, level, PLANT_TRIANGLES[level], builder);
		}
		DimForLostTwigs(skeleton, plant);
	}
}
