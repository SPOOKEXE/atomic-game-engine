// Low plants and palms: fronds, blades, flower heads and cushions.

#include "PlantBuilder.hpp"
#include "Trunks.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace engine::vegetation {

	namespace {
		using core::Color3;
		using core::Vector2;
		using core::Vector3;

		// Leans every height with the plant's own wind history.
		Vector3 Leaned(const GrowthRequest &request, float amount) {
			return Vector3{request.Wind.X, 0.0f, request.Wind.Y} * amount;
		}

		// A curve from `base` that starts along `direction` and falls by `droop`.
		std::vector<Vector3>
		Arc(const Vector3 &base, Vector3 direction, float length, float droop, size_t steps) {
			std::vector<Vector3> path{base};
			const float step = length / static_cast<float>(steps);
			Vector3 at = base;
			for (size_t index = 0; index < steps; ++index) {
				const float t = (static_cast<float>(index) + 0.5f) / static_cast<float>(steps);
				const Vector3 heading = (direction - UP * (droop * 1.9f * t)).Unit();
				at = at + heading * step;
				path.push_back(at);
			}
			return path;
		}

		// One frond: a rib with leaflets on both sides. One-sided leaflets are the few of a
		// far frond: a triangle each, whose broad feet are the rib. `fill` is how much wider
		// one is than a leaflet of the finest level, to cover as much as those that are gone,
		// and `spread` how wide that one is for each metre of rib.
		void Frond(
			PlantBuilder &builder,
			const std::vector<Vector3> &rib,
			const Vector3 &side,
			float width,
			size_t pairs,
			float fill,
			float spread,
			const LeafTraits &traits,
			float baseSway,
			Stream random
		) {
			const size_t last = rib.size() - 1;
			if (!traits.OneSided) {
				LeafTraits stalk = traits;
				stalk.Colour = traits.Colour * 0.8f;
				stalk.Cut = LeafCut::None;
				builder.Blade(rib, side, std::max(width * 0.035f, 0.003f), stalk, baseSway);
			}
			for (size_t pair = 0; pair < pairs; ++pair) {
				const float t = 0.1f + 0.88f * (static_cast<float>(pair) + 0.5f) / static_cast<float>(pairs);
				const float scaled = t * static_cast<float>(last);
				const size_t index = std::min(static_cast<size_t>(scaled), last - 1);
				const Vector3 at = rib[index].Lerp(rib[index + 1], scaled - static_cast<float>(index));
				const Vector3 along = (rib[index + 1] - rib[index]).Unit();
				const Vector3 face = side.Cross(along).Unit();
				// Long in the middle, short at both ends.
				const float reach =
					width * 0.5f * std::sin(PI * (0.12f + 0.86f * std::pow(t, 0.75f))) * 1.05f;
				// A leaflet cut into small ones has gaps, so it is wider and lies over the next.
				const float most = traits.Cut == LeafCut::None ? 0.4f : 0.55f;
				const float wide =
					fill * std::min(spread * (rib.back() - rib.front()).Magnitude(), reach * most);
				for (const float hand : {-1.0f, 1.0f}) {
					LeafTraits leaflet = traits;
					leaflet.Sway = baseSway + (traits.Sway - baseSway) * t;
					leaflet.Colour =
						traits.Colour.Lerp(traits.TipColour, t * 0.7f) * random.Range(0.88f, 1.1f);
					leaflet.Occlusion = traits.Occlusion + (1.0f - traits.Occlusion) * t;
					// Leaflets sweep toward the tip and hang below the rib.
					const Vector3 out = (side * hand + along * (0.35f + 0.5f * t) - face * 0.28f).Unit();
					if (traits.OneSided) {
						const std::array<Vector3, 2> path{at, at + out * std::max(reach, width * 0.06f)};
						// The foot of a blade is three quarters of its width.
						builder.Blade(path, along * -hand, wide / 0.75f, leaflet, leaflet.Sway);
						continue;
					}
					builder.Leaf(
						LeafShape::Ovate, at, out, face, std::max(reach, width * 0.06f), wide, leaflet
					);
				}
			}
		}

		struct BladePlan {
			// Share of the blades kept and the steps of each.
			float Share;
			size_t Steps;
			// How much wider a blade of so few steps has to be to cover what one of four
			// does: `PlantBuilder::Blade` rounds its sides, and one step is a bare triangle.
			float Fill;
		};
		constexpr std::array<BladePlan, PLANT_LEVELS> BLADE_PLANS{
			{{1.0f, 4, 1.0f}, {0.6f, 2, 1.1f}, {0.34f, 1, 1.78f}, {0.2f, 1, 1.78f}}
		};

		// The brown club of a bulrush round its stalk, with the thin spike over it.
		void Club(
			PlantBuilder &builder,
			const SpeciesRecipe &recipe,
			const Vector3 &base,
			const Vector3 &along,
			float length,
			float thick,
			size_t level,
			float phase
		) {
			struct Step {
				float Up, Wide, Shade;
			};
			constexpr std::array<Step, 6> STEPS{
				{{0.0f, 0.35f, 0.7f},
				 {0.07f, 1.0f, 0.85f},
				 {0.93f, 0.96f, 1.0f},
				 {1.0f, 0.3f, 0.9f},
				 {1.05f, 0.16f, 1.5f},
				 {1.6f, 0.08f, 1.7f}}
			};
			std::vector<Ring> rings;
			for (const Step &step : STEPS)
				rings.push_back(
					{base + along * (length * step.Up),
					 0.5f * thick * step.Wide,
					 recipe.PetalColour.Lerp(recipe.PetalAccent, step.Up * 0.5f) * step.Shade,
					 1.0f,
					 1.0f,
					 phase}
				);
			builder.Tube(rings, level == 0 ? 8 : 4, true);
		}

		// Blades from one root. Coarser levels keep fewer, wider ones.
		void Blades(
			PlantBuilder &builder,
			const SpeciesRecipe &recipe,
			const GrowthRequest &request,
			size_t level,
			float heightShare,
			const Stream &seeds
		) {
			const auto full =
				static_cast<size_t>(std::round(recipe.BladeCount * (0.5f + 0.5f * request.Age)));
			if (full == 0) return;
			const BladePlan &plan = BLADE_PLANS[level];
			const auto count =
				std::max<size_t>(static_cast<size_t>(std::ceil(static_cast<float>(full) * plan.Share)), 1);
			// A thin blade needs no more than three steps to bend, a broad leaf shows its outline.
			const size_t steps = recipe.BladeWidth < 0.03f ? std::min<size_t>(plan.Steps, 3) : plan.Steps;
			const float widen = plan.Fill * static_cast<float>(full) / static_cast<float>(count);
			const float height = recipe.Height * heightShare * AgeScale(request.Age);
			// Grass closes over the ground: wide at the foot, of every length and bend. The few
			// leaves about a flower stay even, or a coarser level gains and loses cover.
			const bool sward = recipe.BladeCount > 16.0f;
			const float reach = recipe.Spread * (sward ? 0.5f : 0.45f);
			const float tilt = sward ? 0.3f : 0.14f;
			for (size_t index = 0; index < count; ++index) {
				Stream random = seeds.Fork(index + 1);
				const float turn = static_cast<float>(index) * GOLDEN_ANGLE + random.Signed() * 0.5f;
				const Vector3 out{std::cos(turn), 0.0f, std::sin(turn)};
				const float ring = std::sqrt((static_cast<float>(index) + 0.5f) / static_cast<float>(count));
				const Vector3 base =
					out * (reach * ring * (sward ? random.Range(0.75f, 1.15f) : random.Range(0.6f, 1.2f)));
				// Many short, some full, and now and then one that stands over the rest.
				const float draw = random.Unit();
				const float length = height * (!sward		  ? 0.62f + 0.46f * draw
											   : draw > 0.93f ? 1.2f
															  : 0.38f + 0.67f * std::sqrt(draw));
				const float splay = 0.12f + recipe.BladeBend * 0.55f * ring;
				const Vector3 heading =
					(UP + out * splay + Vector3{random.Signed(), 0.0f, random.Signed()} * tilt +
					 Leaned(request, 0.5f))
						.Unit();
				const std::vector<Vector3> path =
					Arc(base,
						heading,
						length,
						recipe.BladeBend * (sward ? random.Range(0.3f, 1.35f) * (0.45f + 0.55f * ring)
												  : random.Range(0.45f, 1.0f) * (0.35f + 0.65f * ring)),
						steps);
				LeafTraits traits;
				const float shade = random.Range(0.72f, 1.18f);
				// A blade in fourteen is last year's.
				const bool old = random.Unit() < 0.07f;
				const Color3 fresh = recipe.LeafColour.Lerp(recipe.LeafAccent, random.Unit() * 0.35f);
				traits.Colour = (old ? fresh.Lerp(recipe.AutumnColour, 0.3f) * 0.85f : fresh) * shade;
				traits.TipColour =
					traits.Colour.Lerp(recipe.LeafAccent * shade, old ? 0.2f : random.Range(0.2f, 0.75f));
				// Roots stand in the shade of the clump.
				traits.Occlusion = 0.12f;
				traits.Sward = height * 0.8f;
				traits.Sway = 1.0f;
				traits.Phase = random.Unit();
				traits.Flutter = 0.7f;
				// Ground cover shades with the ground, or a meadow reads as noise.
				traits.Outward = UP;
				const Vector3 side = Vector3{-out.Z, 0.0f, out.X};
				const Vector3 across = (side + out * (random.Signed() * 0.8f)).Unit();
				const float width = recipe.BladeWidth * widen * random.Range(0.8f, 1.25f);
				const bool seeded =
					recipe.SeedHead > 0.0f && level < 3 && random.Unit() <= (sward ? 0.4f : 0.24f);
				// What carries a head among a few broad leaves is a stalk and no leaf.
				builder.Blade(path, across, seeded && !sward ? width * 0.55f : width, traits);
				if (!seeded) continue;

				const Vector3 tip = path.back();
				const Vector3 along = (path.back() - path[path.size() - 2]).Unit();
				const float head = height * recipe.SeedHead;
				const float thick = std::max(recipe.BladeWidth * 1.1f, head * 0.055f);
				if (!sward && level < 2) {
					const float club = std::max(recipe.BladeWidth * 0.7f, head * 0.12f);
					Club(
						builder, recipe, tip - along * (head * 1.3f), along, head, club, level, traits.Phase
					);
					continue;
				}
				// A seed head: a spindle over the end of a stalk.
				LeafTraits seed = traits;
				seed.Tissue = PlantTissue::Petal;
				seed.Colour = recipe.PetalColour;
				seed.TipColour = recipe.PetalAccent;
				seed.Occlusion = 1.0f;
				builder.Spindle(tip - along * (head * 0.45f), along, across, head, thick, seed);
			}
		}

		// Round leaves on stalks from one root, close to the ground.
		void Rosette(
			PlantBuilder &builder,
			const SpeciesRecipe &recipe,
			const GrowthRequest &request,
			size_t level,
			const Stream &seeds
		) {
			const auto count =
				static_cast<size_t>(std::round(recipe.BladeCount * (0.5f + 0.5f * request.Age)));
			// Corners of a leaf's edge, and how much larger a leaf of so few has to be.
			constexpr std::array<uint32_t, PLANT_LEVELS> CORNERS{16, 7, 4, 3};
			constexpr std::array<float, PLANT_LEVELS> FILL{1.0f, 1.04f, 1.32f, 1.95f};
			// How far the edge of the finest leaf goes in at every third corner, between two lobes.
			constexpr float LOBE = 0.13f;
			const uint32_t corners = CORNERS[level];
			const float height = recipe.Height * AgeScale(request.Age);
			for (size_t index = 0; index < count; ++index) {
				Stream random = seeds.Fork(index + 1);
				const float turn = static_cast<float>(index) * GOLDEN_ANGLE + random.Signed() * 0.35f;
				const Vector3 out{std::cos(turn), 0.0f, std::sin(turn)};
				const float ring = std::sqrt((static_cast<float>(index) + 0.5f) / static_cast<float>(count));
				const float rise = random.Range(0.6f, 1.05f) * (1.0f - 0.55f * ring);
				const Vector3 at = out * (recipe.Spread * 0.5f * ring * random.Range(0.8f, 1.1f)) +
								   UP * (height * rise) + Leaned(request, 0.3f) * height;
				const Vector3 facing = (UP + out * (0.15f + 0.5f * ring) +
										Vector3{random.Signed(), 0.0f, random.Signed()} * 0.55f)
										   .Unit();
				const Vector3 side = facing.Cross(out).Unit();
				const Vector3 along = side.Cross(facing).Unit();
				const float radius = recipe.BladeWidth * 0.5f * random.Range(0.55f, 1.3f) * FILL[level];

				PlantVertex vertex;
				// High leaves take the light, low ones are the older and darker.
				const float shade = random.Range(0.7f, 0.9f) + 0.25f * std::clamp(rise, 0.0f, 1.0f);
				const Color3 green = recipe.LeafColour.Lerp(recipe.LeafAccent, random.Unit() * 0.5f) * shade;
				vertex.Phase = random.Unit();
				vertex.Tissue = PlantTissue::Leaf;
				// Low leaves lie in the shade of the high ones.
				vertex.Occlusion = 0.5f + 0.5f * std::clamp(rise, 0.0f, 1.0f);
				const auto corner = [&](const Vector3 &place, const Vector3 &own, const Color3 &colour) {
					vertex.Position = place;
					// Half with the ground, as grass does, or those turned from a low sun are black
					// spots on it.
					vertex.Normal = (UP + own).Unit();
					vertex.Colour = colour;
					vertex.Sway = std::clamp(place.Y / height, 0.0f, 1.0f);
					vertex.Flutter = 0.4f;
					return builder.Vertex(vertex);
				};
				// The edge from one side of the notch at the stalk round to the other.
				vertex.UV = {0.5f, 0.0f};
				const uint32_t middle = corner(at - facing * (radius * 0.2f), facing, green * 0.7f);
				for (uint32_t step = 0; step < corners; ++step) {
					const float share = static_cast<float>(step) / static_cast<float>(corners - 1);
					const float angle = (share * 2.0f - 1.0f) * PI * (level < 2 ? 0.93f : 0.8f);
					const float lobe = level == 0 ? (step % 3 == 0 ? -LOBE : LOBE * 0.5f) : 0.0f;
					const Vector3 way = along * std::cos(angle) + side * std::sin(angle);
					vertex.UV = {0.5f + 0.5f * std::sin(angle), 0.5f + 0.5f * std::cos(angle)};
					(void)corner(
						at + way * (radius * (1.0f + lobe + random.Signed() * 0.06f)) -
							UP * (radius * 0.12f * random.Unit()),
						facing + way * 0.35f,
						green.Lerp(recipe.LeafAccent * shade, 0.35f)
					);
				}
				for (uint32_t step = 0; step + 1 < corners; ++step)
					builder.Both(middle, middle + 1 + step, middle + 2 + step);

				// A leaf as wide as an arm is long hangs on a stalk one sees across a clearing.
				if (recipe.BladeWidth > 0.25f && level < 3) {
					std::array<Ring, 2> rings;
					for (const size_t end : {size_t{0}, size_t{1}}) {
						Ring &stalkRing = rings[end];
						stalkRing.Centre = end == 0 ? out * (recipe.Spread * 0.05f) - UP * 0.05f : at;
						stalkRing.Radius = recipe.BladeWidth * (end == 0 ? 0.045f : 0.022f);
						stalkRing.Colour = green * (end == 0 ? 0.6f : 0.85f);
						stalkRing.Occlusion = end == 0 ? 0.35f : 0.7f;
						stalkRing.Sway = end == 0 ? 0.0f : std::clamp(at.Y / height, 0.0f, 1.0f);
						stalkRing.Phase = vertex.Phase;
					}
					builder.Tube(
						rings,
						3,
						false,
						{.Lobes = 0.0f, .Depths = {}, .Groove = 0.0f, .Tissue = PlantTissue::Leaf}
					);
					continue;
				}
				if (level > 0) continue;
				LeafTraits stalk;
				stalk.Colour = green * 0.7f;
				stalk.TipColour = green;
				stalk.Occlusion = 0.1f;
				stalk.Sway = 1.0f;
				stalk.Phase = vertex.Phase;
				stalk.Outward = UP;
				const std::array<Vector3, 2> path{out * (recipe.Spread * 0.05f), at};
				builder.Blade(path, side, 0.005f, stalk);
			}
		}

		// One flower head on `axis`.
		void Head(
			PlantBuilder &builder,
			const SpeciesRecipe &recipe,
			size_t level,
			const Vector3 &at,
			const Vector3 &axis,
			float scale,
			float phase,
			const Color3 &petal,
			Stream random
		) {
			LeafTraits traits;
			traits.Tissue = PlantTissue::Petal;
			traits.Sway = 1.0f;
			traits.Phase = phase;
			traits.Flutter = 0.35f;
			const Basis basis = BasisAbout(axis);
			const float length = recipe.PetalLength * scale;
			const auto petals = static_cast<size_t>(recipe.PetalCount);
			const float centre = length * recipe.CentreSize;
			if (level >= 2) {
				// Far away a head is one small upright disc of a few corners, as large as the
				// petals and the middle together. An ovate petal fills half its box.
				const uint32_t corners = level == 2 ? 5 : 3;
				const float round = PI * (length + centre) * (length + centre);
				const float shown = std::min(
					0.5f * recipe.PetalCount * length * length * std::min(recipe.PetalWidth, 1.4f) +
						PI * centre * centre,
					round
				);
				const float wedge = PI / static_cast<float>(corners);
				const float reach =
					std::sqrt(shown / (static_cast<float>(corners) * std::sin(wedge) * std::cos(wedge)));
				const std::array<Vector2, 2> disc{{{reach, 0.0f}, {0.0f, length * 0.25f}}};
				const Color3 mixed =
					petal.Lerp(recipe.CentreColour, std::min(recipe.CentreSize * 0.35f, 0.5f));
				builder.Dome(at, axis, disc, corners, mixed, petal, traits);
				return;
			}
			// Many petals follow the golden angle in rising rings, few stand evenly. They have a
			// round end: with four corners each a daisy would be a star of spikes.
			const bool layered = petals > 9;
			const size_t drawn = level == 0 ? petals : std::min<size_t>(petals, layered ? 9 : 6);
			traits.Round = true;
			const float widen = drawn > 0 ? static_cast<float>(petals) / static_cast<float>(drawn) : 1.0f;
			for (size_t index = 0; index < drawn; ++index) {
				const float share = static_cast<float>(index) / static_cast<float>(drawn);
				const float turn = layered ? static_cast<float>(index) * GOLDEN_ANGLE
										   : 2.0f * PI * share + random.Signed() * 0.08f;
				const Vector3 out = basis.Side * std::cos(turn) + basis.Over * std::sin(turn);
				const float cup =
					Radians(recipe.PetalCup + (layered ? share * 45.0f : 0.0f) + random.Signed() * 6.0f);
				const Vector3 along = (out * std::cos(cup) + axis * std::sin(cup)).Unit();
				const Vector3 face = (axis * std::cos(cup) - out * std::sin(cup)).Unit();
				traits.Colour = petal * random.Range(0.86f, 1.02f);
				traits.TipColour = petal * 1.08f;
				const float size = length * (layered ? 1.0f - share * 0.45f : 1.0f);
				builder.Leaf(
					LeafShape::Ovate,
					at + out * (centre * 0.5f),
					along,
					face,
					size,
					size * std::min(recipe.PetalWidth * widen, 1.4f),
					traits
				);
			}
			traits.Round = false;
			if (centre > 0.0f) {
				const std::array<Vector2, 3> dome{
					{{centre, 0.0f}, {centre * 0.75f, centre * 0.4f}, {0.0f, centre * 0.55f}}
				};
				builder.Dome(
					at,
					axis,
					dome,
					level == 0 ? 7 : 5,
					recipe.CentreColour,
					recipe.CentreColour * 0.7f,
					traits
				);
			}
		}
	}

	void GrowFronds(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		const Stream seeds(request.Seed);
		const float ageScale = AgeScale(request.Age);
		const bool palm = recipe.Form == PlantForm::Palm;

		// A palm's stem curves out from its foot and rises to its crown.
		std::vector<Ring> stem;
		Vector3 crown{};
		if (palm) {
			const float height = recipe.Height * ageScale;
			const float radius = recipe.StemRadius * AgeRadiusScale(request.Age);
			const Vector3 lean = PalmLean(recipe, request, LOOKS_CIRCLE);
			constexpr size_t STEPS = 14;
			for (size_t index = 0; index <= STEPS; ++index) {
				const float t = static_cast<float>(index) / static_cast<float>(STEPS);
				Ring ring;
				ring.Centre = PalmStemAt(lean, height, t) - UP * (index == 0 ? radius : 0.0f);
				ring.Radius = radius * (1.0f - 0.35f * t) * (1.0f + recipe.RootFlare * std::exp(-14.0f * t));
				// Old leaf scars ring the stem.
				ring.Colour =
					index % 2 == 0 ? recipe.BarkColour : recipe.BarkColour.Lerp(recipe.BarkAccent, 0.55f);
				ring.Sway = t * t;
				ring.Occlusion = 1.0f - 0.35f * std::max(t * 5.0f - 4.0f, 0.0f);
				stem.push_back(ring);
			}
			crown = stem.back().Centre;
		}

		const auto full =
			static_cast<size_t>(std::round(recipe.LeafCount * request.Leaves * (0.4f + 0.6f * request.Age)));
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			PlantBuilder builder(plant.Levels[level]);
			if (palm) {
				const size_t stride = level == 0 ? 1 : level == 1 ? 2 : 7;
				std::vector<Ring> rings;
				for (size_t index = 0; index < stem.size(); index += stride)
					rings.push_back(stem[index]);
				constexpr std::array<uint32_t, PLANT_LEVELS> SIDES{10, 7, 5, 3};
				builder.Tube(rings, SIDES[level], true);
			}
			if (full == 0) continue;
			// The leaflets of a palm are narrow and leave gaps; those of a fern close its frond.
			constexpr std::array<size_t, PLANT_LEVELS> PALM_PAIRS{30, 18, 12, 8};
			constexpr std::array<size_t, PLANT_LEVELS> FERN_PAIRS{22, 14, 7, 4};
			const std::array<size_t, PLANT_LEVELS> &PAIRS = palm ? PALM_PAIRS : FERN_PAIRS;
			constexpr std::array<size_t, PLANT_LEVELS> STEPS{7, 4, 3, 2};
			constexpr std::array<float, PLANT_LEVELS> SHARES{1.0f, 1.0f, 0.75f, 0.5f};
			const auto count =
				std::max<size_t>(static_cast<size_t>(static_cast<float>(full) * SHARES[level]), 1);
			for (size_t index = 0; index < count; ++index) {
				const bool few = level >= 2;
				const size_t trianglesEach = few ? PAIRS[level] * 2 : (PAIRS[level] * 2 + STEPS[level]) * 4;
				if (builder.Triangles() + trianglesEach > PLANT_TRIANGLES[level]) break;
				Stream random = seeds.Fork(index + 100);
				const float share = (static_cast<float>(index) + 0.5f) / static_cast<float>(count);
				const float turn = static_cast<float>(index) * GOLDEN_ANGLE + random.Signed() * 0.25f;
				const Vector3 across{std::cos(turn), 0.0f, std::sin(turn)};
				// The youngest fronds stand up in the middle, the oldest hang at the rim.
				const float rise = palm ? Radians(78.0f - 95.0f * share) : Radians(74.0f - 38.0f * share);
				const Vector3 heading =
					(across * std::cos(rise) + UP * std::sin(rise) + Leaned(request, 0.2f)).Unit();
				const float length = recipe.LeafLength * ageScale * random.Range(0.82f, 1.1f) *
									 (palm ? 1.0f : 0.75f + 0.25f * share);
				const std::vector<Vector3> rib =
					Arc(crown + across * (palm ? recipe.StemRadius * 0.4f : recipe.Spread * 0.04f),
						heading,
						length,
						recipe.LeafDroop * random.Range(0.75f, 1.15f),
						STEPS[level]);
				LeafTraits traits;
				traits.Colour = recipe.LeafColour * random.Range(0.85f, 1.1f);
				// The lowest fronds are the first to yellow.
				if (palm && share > 0.85f) traits.Colour = traits.Colour.Lerp(recipe.AutumnColour, 0.5f);
				traits.TipColour = traits.Colour.Lerp(recipe.LeafAccent, 0.7f);
				traits.Occlusion = palm ? 0.55f : 0.35f;
				traits.Sway = palm ? 1.25f : 1.0f;
				traits.Phase = random.Unit();
				traits.Flutter = 0.6f;
				traits.Outward = (UP * 0.8f + across * 0.5f).Unit();
				traits.OneSided = few;
				// The leaflet of a fern is a small frond itself.
				const bool twice = !palm && !few;
				if (twice) traits.Cut = LeafCut::Spray;
				const Vector3 side{-across.Z, 0.0f, across.X};
				Frond(
					builder,
					rib,
					side,
					length * recipe.LeafWidth,
					PAIRS[level],
					static_cast<float>(PAIRS[0] * full) / static_cast<float>(PAIRS[level] * count),
					// Wide leaflets lie over each other near the rib and lose cover there.
					(palm	 ? few ? 1.4f : 1.1f
					 : twice ? 2.1f
							 : 1.35f) /
						static_cast<float>(PAIRS[0]),
					traits,
					palm ? 1.0f : 0.0f,
					random.Fork(3)
				);
			}
		}
	}

	void GrowBlades(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			PlantBuilder builder(plant.Levels[level]);
			const Stream seeds = Stream(request.Seed).Fork(1);
			// Lobed leaves stand on stalks, every other shape is a blade.
			if (recipe.Leaf == LeafShape::Lobed)
				Rosette(builder, recipe, request, level, seeds);
			else
				Blades(builder, recipe, request, level, 1.0f, seeds);
		}
	}

	void GrowFlowers(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		const Stream seeds(request.Seed);
		const float height = recipe.Height * AgeScale(request.Age);
		const auto stems = static_cast<size_t>(recipe.Stems);
		const auto heads = request.Blooming ? static_cast<size_t>(recipe.FlowerCount) : size_t{0};
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			PlantBuilder builder(plant.Levels[level]);
			Blades(builder, recipe, request, level, 0.45f, seeds.Fork(1));
			// Far away a spike keeps fewer, larger heads.
			constexpr std::array<size_t, PLANT_LEVELS> THIN{1, 2, 4, 6};
			for (size_t stem = 0; stem < stems; ++stem) {
				Stream random = seeds.Fork(stem + 10);
				const float turn = static_cast<float>(stem) * GOLDEN_ANGLE + random.Unit();
				const Vector3 across{std::cos(turn), 0.0f, std::sin(turn)};
				const float ring =
					stems > 1 ? std::sqrt((static_cast<float>(stem) + 0.3f) / static_cast<float>(stems))
							  : 0.0f;
				const float lean = Radians(recipe.Lean) * random.Range(0.3f, 1.0f);
				const Vector3 heading =
					(UP * std::cos(lean) + across * std::sin(lean) + Leaned(request, 0.3f)).Unit();
				const float length = height * random.Range(0.72f, 1.05f);
				const size_t steps = level == 0 ? 4 : level == 1 ? 2 : 1;
				const std::vector<Vector3> path =
					Arc(across * (recipe.Spread * 0.5f * ring),
						heading,
						length,
						0.06f + recipe.Crook * 0.2f,
						steps);
				LeafTraits stalk;
				stalk.Colour = recipe.LeafColour * 0.85f;
				stalk.TipColour = recipe.LeafColour;
				stalk.Occlusion = 0.4f;
				stalk.Sway = 1.0f;
				stalk.Phase = random.Unit();
				stalk.Flutter = 0.2f;
				stalk.Outward = UP;
				const Vector3 side{-across.Z, 0.0f, across.X};
				const float thick = recipe.StemRadius * 2.4f * BLADE_PLANS[level].Fill;
				builder.Blade(path, side, thick, stalk);
				if (level < 2) builder.Blade(path, across, thick, stalk);

				const size_t mine = heads / stems + (stem < heads % stems ? 1 : 0);
				const Color3 petal = recipe.PetalColour.Lerp(recipe.PetalAccent, random.Unit());
				const size_t stride = recipe.FlowerSpike > 0.0f ? THIN[level] : 1;
				// How far up the stem a head sits. A spike opens from the foot, so its top is
				// still in bud and its heads grow downwards.
				const auto up = [&](size_t index) {
					return recipe.FlowerSpike > 0.0f && mine > 1
							   ? 1.0f - recipe.FlowerSpike * static_cast<float>(index) /
											static_cast<float>(mine - 1)
							   : 1.0f;
				};
				const auto open = [&](size_t index) {
					return recipe.FlowerSpike > 0.0f ? 0.45f + 0.75f * (1.0f - up(index)) / recipe.FlowerSpike
													 : 1.0f;
				};
				// The heads drawn cover together what all of them do.
				float all = 0.0f, kept = 0.0f;
				for (size_t index = 0; index < mine; ++index) {
					all += open(index) * open(index);
					if (index % stride == 0) kept += open(index) * open(index);
				}
				const float widen = std::sqrt(all / std::max(kept, 0.01f));
				for (size_t index = 0; index < mine; index += stride) {
					const float t = up(index);
					const float scaled = t * static_cast<float>(steps);
					const size_t at = std::min(static_cast<size_t>(scaled), steps - 1);
					Vector3 base = path[at].Lerp(path[at + 1], scaled - static_cast<float>(at));
					const Vector3 along = (path[at + 1] - path[at]).Unit();
					// From the stem's own turn, or the heads of all stems look the same way.
					const float angle = turn + static_cast<float>(index) * GOLDEN_ANGLE;
					const Vector3 out = Vector3{std::cos(angle), 0.0f, std::sin(angle)};
					Vector3 axis = (along + Vector3{random.Signed(), 0.0f, random.Signed()} * 0.3f).Unit();
					const float scale = open(index) * widen * random.Range(0.85f, 1.12f);
					if (recipe.FlowerSpike > 0.0f) {
						axis = (out + along * 0.4f).Unit();
					} else if (index > 0) {
						base = base +
							   out * (recipe.PetalLength * 2.2f * std::sqrt(static_cast<float>(index))) -
							   UP * (recipe.PetalLength * 0.5f * static_cast<float>(index % 3));
						builder.Blade(
							std::array{path[steps - 1], base}, side, recipe.StemRadius * 1.5f, stalk
						);
					}
					Head(
						builder, recipe, level, base, axis, scale, stalk.Phase, petal, random.Fork(index + 5)
					);
				}
			}
		}
	}

	// Dead leaves strewn over a disc. Each is of one of three trees: a round one, a narrow leaflet or
	// a lobed one. It is folded along its rib and curled along its length, and lies as it fell.
	void GrowLitter(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		struct Plan {
			// Share of the leaves kept, the pieces along each and how much larger one is.
			float Share;
			uint32_t Pieces;
			float Larger;
		};
		constexpr std::array<Plan, PLANT_LEVELS> LITTER_PLANS{
			{{1.0f, 6, 1.0f}, {1.0f, 2, 1.06f}, {0.5f, 2, 1.45f}, {0.25f, 1, 2.3f}}
		};
		const auto full = static_cast<size_t>(std::round(recipe.BladeCount * request.Leaves));
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			const Plan &plan = LITTER_PLANS[level];
			PlantBuilder builder(plant.Levels[level]);
			const auto count = static_cast<size_t>(std::ceil(static_cast<float>(full) * plan.Share));
			for (size_t index = 0; index < count; ++index) {
				const PlantBuilder::Mark before = builder.Here();
				Stream random = Stream(request.Seed).Fork(index + 1);
				const float spot = random.Unit() * 2.0f * PI, turn = random.Unit() * 2.0f * PI;
				// How high it lies on those below it.
				const float lies = random.Unit() * random.Unit();
				const float out = recipe.Spread * 0.5f * std::sqrt(random.Unit());
				const Vector3 base{
					std::cos(spot) * out, recipe.Height * (0.12f + 0.6f * lies), std::sin(spot) * out
				};
				const Vector3 facing =
					(UP + Vector3{random.Signed(), 0.0f, random.Signed()} * (0.2f + 0.45f * lies)).Unit();
				const Vector3 side = facing.Cross({std::cos(turn), 0.0f, std::sin(turn)}).Unit();
				const Vector3 along = side.Cross(facing).Unit();
				const float kind = random.Unit();
				const bool narrow = kind > 0.72f, lobed = kind < 0.3f;
				const float length = recipe.BladeWidth * random.Range(0.6f, 1.2f) * plan.Larger;
				const float width = length * (narrow ? 0.34f : lobed ? 0.66f : 0.58f);
				// A dry leaf rolls up, and a wet one lies flat.
				const float curl = random.Signed() * 0.32f, fold = random.Range(0.02f, 0.3f);

				// New ones are light, last year's are dark and nearly earth.
				const float age = random.Unit();
				const Color3 fresh = recipe.LeafColour.Lerp(recipe.LeafAccent, random.Unit());
				const Color3 colour = (age < 0.3f ? fresh.Lerp(recipe.AutumnColour, 0.8f) : fresh) *
									  (age > 0.7f ? random.Range(0.3f, 0.55f) : random.Range(0.7f, 1.1f));
				PlantVertex vertex;
				vertex.Tissue = PlantTissue::Leaf;
				vertex.Phase = random.Unit();
				// The lowest lie in the shade of the others.
				vertex.Occlusion = 0.45f + 0.55f * std::sqrt(lies);
				const auto corner = [&](float across, float reach) {
					const float bow = reach * (1.0f - reach) * 4.0f;
					vertex.Position = base + along * ((reach - 0.5f) * length) + side * (across * width) +
									  facing * (length * (curl * bow + fold * std::abs(across)));
					vertex.Normal =
						(UP * 0.7f + facing + along * (curl * (reach - 0.5f) * 2.0f) - side * (across * fold))
							.Unit();
					vertex.UV = {0.5f + across, reach};
					// The rim dries first.
					vertex.Colour = colour * (1.0f - 0.5f * std::abs(across));
					return builder.Vertex(vertex);
				};
				uint32_t rib = corner(0.0f, 0.0f), right = rib, left = rib;
				for (uint32_t piece = 1; piece <= plan.Pieces; ++piece) {
					const bool tip = piece == plan.Pieces;
					// The last level is one diamond.
					const float reach = static_cast<float>(piece) / static_cast<float>(plan.Pieces);
					if (tip && plan.Pieces == 1) {
						const uint32_t end = corner(0.0f, 1.0f);
						const uint32_t over = corner(0.42f, 0.5f), under = corner(-0.42f, 0.5f);
						builder.Both(rib, over, end);
						builder.Both(rib, end, under);
						break;
					}
					const float wide = tip ? 0.0f
										   : 0.5f * std::pow(std::sin(PI * std::pow(reach, 0.85f)), 0.7f) *
												 (lobed && level == 0 && piece % 2 == 0 ? 0.58f : 1.0f);
					const uint32_t next = corner(0.0f, reach);
					const uint32_t over = tip ? next : corner(wide, reach);
					const uint32_t under = tip ? next : corner(-wide, reach);
					if (right != rib) {
						builder.Both(rib, right, over);
						builder.Both(rib, under, left);
					}
					if (!tip) {
						builder.Both(rib, over, next);
						builder.Both(rib, next, under);
					}
					rib = next, right = over, left = under;
				}
				if (!builder.KeepWithin(before, PLANT_TRIANGLES[level])) break;
			}
		}
	}

	void GrowMoss(const SpeciesRecipe &recipe, const GrowthRequest &request, Plant &plant) {
		Stream random = Stream(request.Seed).Fork(1);
		const float radius = recipe.Spread * AgeScale(request.Age);
		const float height = recipe.Height * AgeScale(request.Age);
		std::array<float, 3> waves{random.Unit() * 6.28f, random.Unit() * 6.28f, random.Unit() * 6.28f};
		constexpr std::array<uint32_t, PLANT_LEVELS> SIDES{14, 9, 6, 4};
		constexpr std::array<uint32_t, PLANT_LEVELS> RINGS{4, 2, 1, 1};
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			PlantBuilder builder(plant.Levels[level]);
			const uint32_t sides = SIDES[level];
			const uint32_t rings = RINGS[level];
			// One ring makes a cone, which has to be higher to show as much as a cushion.
			const float cone = rings == 1 ? 1.35f : 1.0f;
			// An uneven outline and small lumps, so neighbouring cushions join
			// into one carpet instead of a row of buttons.
			// What is tufted stands by itself, as a heap of small branches over a dark foot.
			const float tufted = recipe.Tufted;
			const auto place = [&](float share, float angle) {
				const float edge = 1.0f + 0.22f * std::sin(angle * 2.0f + waves[0]) +
								   0.13f * std::sin(angle * 5.0f + waves[1]);
				const float reach = radius * edge * share * (1.0f - 0.3f * tufted);
				const float lump = 0.8f + 0.2f * std::sin(angle * 3.0f + share * 7.0f + waves[2]);
				const float dome = std::sqrt(std::max(1.0f - share * share, 0.0f));
				return Vector3{
					std::cos(angle) * reach,
					height * ((dome * lump * 1.15f * cone) * (1.0f - 0.35f * tufted) - 0.15f),
					std::sin(angle) * reach
				};
			};
			const auto vertex = [&](float share, float angle) {
				PlantVertex point;
				point.Position = place(share, angle);
				constexpr float STEP = 0.02f;
				const Vector3 radial =
					place(share + STEP, angle) - place(std::max(share - STEP, 0.0f), angle);
				const Vector3 around = place(share, angle + STEP) - place(share, angle - STEP);
				const Vector3 normal = around.Cross(radial);
				// The rim shades with the ground it runs into.
				point.Normal = (normal.Unit() * (1.0f - share * share) + UP * (0.35f + share)).Unit();
				// One place for all: a cushion has no rib and no veins.
				point.UV = {0.5f, 0.5f};
				const float shade = 0.5f + 0.5f * std::sin(angle * 4.0f + share * 9.0f + waves[2]);
				point.Colour =
					recipe.LeafColour.Lerp(recipe.LeafAccent, (1.0f - share) * 0.6f + shade * 0.3f);
				// Nothing stands over a rim this low, and a dark one would draw a line round it.
				point.Occlusion = 1.0f - tufted * (0.45f + 0.3f * share * share);
				point.Tissue = PlantTissue::Leaf;
				return builder.Vertex(point);
			};
			constexpr std::array<uint32_t, PLANT_LEVELS> TUFTS{64, 24, 9, 4};
			// Fewer lie less over each other, so each needs less than its share.
			constexpr std::array<float, PLANT_LEVELS> LARGER{1.0f, 0.84f, 0.6f, 0.52f};
			const auto tufts = static_cast<uint32_t>(std::round(static_cast<float>(TUFTS[level]) * tufted));
			Stream sown = Stream(request.Seed).Fork(2);
			for (uint32_t index = 0; index < tufts; ++index) {
				const float share =
					std::sqrt((static_cast<float>(index) + 0.5f) / static_cast<float>(tufts)) * 0.94f;
				const float angle = static_cast<float>(index) * GOLDEN_ANGLE + waves[0];
				const Vector3 out{std::cos(angle), 0.0f, std::sin(angle)};
				const float own = sown.Unit();
				LeafTraits tuft;
				tuft.Colour = recipe.LeafColour.Lerp(recipe.LeafAccent, own * 0.6f) * 0.8f;
				tuft.TipColour = recipe.LeafColour.Lerp(recipe.LeafAccent, 0.5f + own * 0.5f);
				tuft.Occlusion = 1.0f - 0.35f * share * share;
				tuft.Cut = LeafCut::Needles;
				tuft.Outward = (UP * 1.3f + out * (share * 0.5f)).Unit();
				const float size =
					height * sown.Range(0.75f, 1.15f) *
					std::sqrt(static_cast<float>(TUFTS[0]) / static_cast<float>(TUFTS[level])) *
					LARGER[level];
				const Vector3 along = (UP * (1.15f - share * 0.75f) + out * share +
									   Vector3{sown.Signed(), 0.0f, sown.Signed()} * 0.35f)
										  .Unit();
				const Vector3 at = place(share, angle);
				builder.Leaf(
					LeafShape::Ovate,
					{at.X, at.Y * 0.55f, at.Z},
					along,
					(out.Cross(UP) * sown.Signed() + out * 0.6f + UP * 0.5f).Unit(),
					std::min(size, height * 2.2f),
					size * 0.85f,
					tuft
				);
			}
			const uint32_t middle = vertex(0.0f, 0.0f);
			for (uint32_t ring = 1; ring <= rings; ++ring)
				for (uint32_t column = 0; column < sides; ++column)
					vertex(
						static_cast<float>(ring) / static_cast<float>(rings),
						2.0f * PI * (static_cast<float>(column) + 0.5f * static_cast<float>(ring % 2)) /
							static_cast<float>(sides)
					);
			for (uint32_t column = 0; column < sides; ++column) {
				const uint32_t next = (column + 1) % sides;
				builder.Triangle(middle, middle + 1 + next, middle + 1 + column);
				for (uint32_t ring = 0; ring + 1 < rings; ++ring) {
					const uint32_t a = middle + 1 + ring * sides + column;
					const uint32_t b = middle + 1 + ring * sides + next;
					// Rings are staggered by half a column, so the pairing alternates.
					const uint32_t c = a + sides;
					const uint32_t d = b + sides;
					if (ring % 2 == 0) {
						builder.Triangle(a, b, d);
						builder.Triangle(a, d, c);
					} else {
						builder.Triangle(a, b, c);
						builder.Triangle(b, d, c);
					}
				}
			}
		}
	}
}
