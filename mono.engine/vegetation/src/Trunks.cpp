#include "Trunks.hpp"

#include "PlantBuilder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		constexpr size_t STEM_STEPS = 12;
		constexpr size_t ARM_STEPS = 5;
		// The most arms one plant ends in, so that no recipe asks for thousands.
		constexpr size_t MOST_ENDS = 72;
		// What is left of a radius on each arm when a stem parts in two, three or four: together
		// they carry what the stem did.
		constexpr std::array<float, 5> PARTED{1.0f, 1.0f, 0.745f, 0.627f, 0.554f};
		// How much shorter arms are than those they grew from.
		constexpr float SHORTER = 0.8f;

		// Metres over the ground up to which arms and roots are solid. Nobody walks into more.
		constexpr float WALKED = 3.2f;
		constexpr size_t MOST_TRUNKS = 24;

		// Sine and cosine by their series, in doubles: right to the last bit of a float for the
		// turns asked here.
		double Quarter(double x) {
			const double s = x * x;
			double sum = 1.0;
			for (int term = 9; term >= 1; --term)
				sum = 1.0 - s / static_cast<double>((2 * term) * (2 * term + 1)) * sum;
			return x * sum;
		}
		float EvenSine(float radians) {
			constexpr double WHOLE = 6.283185307179586476925;
			double x = static_cast<double>(radians);
			x -= WHOLE * std::floor(x / WHOLE + 0.5);
			if (x > WHOLE * 0.25) x = WHOLE * 0.5 - x;
			if (x < -WHOLE * 0.25) x = -WHOLE * 0.5 - x;
			return static_cast<float>(Quarter(x));
		}
		float EvenCosine(float radians) {
			constexpr double WHOLE = 6.283185307179586476925;
			double x = static_cast<double>(radians);
			x = WHOLE * 0.25 - std::abs(x - WHOLE * std::floor(x / WHOLE + 0.5));
			return static_cast<float>(Quarter(x));
		}
		float LooksSine(float radians) {
			return std::sin(radians);
		}
		float LooksCosine(float radians) {
			return std::cos(radians);
		}

		float Smooth(float t) {
			t = std::clamp(t, 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		// How much wider a stem is `up` of its bare part, 0 at the ground and 1 where the crown
		// begins.
		float GirthAt(const SpeciesRecipe &recipe, float up) {
			const float belly = recipe.SwellHeight;
			const float share = up < belly ? 0.45f + 0.55f * Smooth(up / belly)
										   : 1.0f - Smooth((up - belly) / (1.12f - belly));
			// What stands on stilts was a thin young tree where they begin, and never grew there.
			const float stilts = recipe.RootCount >= 3.0f ? 1.0f - recipe.RootWeb : 0.0f;
			const float under =
				1.0f -
				0.55f * stilts * (1.0f - Smooth(up * recipe.BareStem / std::max(recipe.RootHeight, 0.01f)));
			return (1.0f + recipe.Swell * share) * under;
		}

		// Pulls what grew above `foot` to the height and the reach the recipe names, so that a fork
		// more or less does not change how large a tree is.
		void Fit(std::vector<Bole> &boles, size_t first, const Vector3 &foot, float height, float reach) {
			float high = 1e-3f, wide = 1e-3f;
			for (size_t index = first; index < boles.size(); ++index) {
				if (!boles[index].Last) continue;
				const Vector3 end = boles[index].Points.back() - foot;
				high = std::max(high, end.Y);
				wide = std::max(wide, Vector3{end.X, 0.0f, end.Z}.Magnitude());
			}
			const float across = std::clamp(reach / wide, 0.05f, 20.0f);
			const float up = std::clamp((height - foot.Y) / high, 0.05f, 20.0f);
			for (size_t index = first; index < boles.size(); ++index)
				for (Vector3 &point : boles[index].Points)
					point =
						foot +
						Vector3{
							(point.X - foot.X) * across, (point.Y - foot.Y) * up, (point.Z - foot.Z) * across
						};
		}

		// Lets the stem at the end of `boles` fork and its arms fork again.
		void Fork(
			const SpeciesRecipe &recipe,
			std::vector<Bole> &boles,
			const Vector3 &wind,
			float height,
			float reach,
			const Stream &seeds,
			const Circle &circle
		) {
			const auto ways = static_cast<size_t>(recipe.ForkWays);
			const float thin = PARTED[std::min(ways, PARTED.size() - 1)];
			const size_t root = boles.size() - 1;
			const Vector3 foot = boles[root].Points.back();
			float length = std::max(height - foot.Y, 0.1f);
			size_t from = root, to = boles.size();
			for (uint32_t fork = 1; fork <= static_cast<uint32_t>(recipe.Forks); ++fork) {
				if ((to - from) * ways > MOST_ENDS) break;
				for (size_t parent = from; parent < to; ++parent) {
					boles[parent].Last = false;
					Stream random = seeds.Fork(parent * 8 + 1);
					const Vector3 end = boles[parent].Points.back();
					const Vector3 way = (end - boles[parent].Points[boles[parent].Points.size() - 2]).Unit();
					const float thick = boles[parent].Radii.back();
					const Basis basis = BasisAbout(way);
					const float turn = random.Unit() * 2.0f * PI;
					for (size_t arm = 0; arm < ways; ++arm) {
						Bole next;
						next.Parent = static_cast<int>(parent);
						next.Forks = fork;
						next.Stem = boles[parent].Stem;
						next.Phase = random.Unit();
						const float about = turn +
											2.0f * PI * static_cast<float>(arm) / static_cast<float>(ways) +
											random.Signed() * 0.35f;
						const Vector3 aside =
							basis.Side * circle.Cosine(about) + basis.Over * circle.Sine(about);
						const float open = random.Range(0.55f, 0.95f);
						Vector3 heading = (way + aside * open).Unit();
						// The collar: an arm begins inside the end of what it leaves and nearly as
						// thick, so no gap shows between two of them.
						const float own = thick * thin * random.Range(0.92f, 1.06f);
						next.Points = {end - way * (thick * 0.7f), end + heading * (thick * 0.55f)};
						next.Radii = {thick * 0.96f, (thick * 0.94f + own) * 0.5f};
						const float step =
							length * random.Range(0.82f, 1.15f) / static_cast<float>(ARM_STEPS);
						Vector3 at = next.Points.back();
						for (size_t index = 0; index < ARM_STEPS; ++index) {
							const float t = static_cast<float>(index + 1) / static_cast<float>(ARM_STEPS);
							const Vector3 wander{random.Signed(), random.Signed() * 0.6f, random.Signed()};
							heading = (heading + wander * (recipe.Crook * 0.4f) +
									   UP * (0.05f + recipe.LightSeeking * 0.3f) + wind * 0.12f)
										  .Unit();
							at = at + heading * step;
							next.Points.push_back(at);
							next.Radii.push_back(own * (1.0f - 0.16f * t));
						}
						next.Girth.assign(next.Points.size(), 1.0f);
						boles.push_back(std::move(next));
					}
				}
				from = to;
				to = boles.size();
				length *= SHORTER;
			}
			// An arm that carries branches ends as thin as they do.
			if (recipe.BranchCount > 0.0f)
				for (size_t arm = from; arm < to; ++arm)
					for (size_t point = 0; point < boles[arm].Radii.size(); ++point) {
						const float t =
							static_cast<float>(point) / static_cast<float>(boles[arm].Radii.size() - 1);
						boles[arm].Radii[point] *= 1.0f - 0.75f * t * t * t;
					}
			Fit(boles, root + 1, foot, height, reach);
		}
	}

	const Circle LOOKS_CIRCLE{LooksSine, LooksCosine};
	const Circle EVEN_CIRCLE{EvenSine, EvenCosine};

	Vector3 SurfaceRoot::At(float share, float web) const {
		const float left = 1.0f - share;
		const float out = (1.0f - left * left) * (1.0f - web) + share * share * web;
		const float high = (1.0f - share * share) * (1.0f - web) + left * left * web;
		// It leaves the middle of the stem and forgets on the way where that was.
		return Vector3{From.X, 0.0f, From.Z} * left + Out * (Reach * out) + UP * (From.Y * high);
	}

	Framework RaiseStems(const SpeciesRecipe &recipe, const GrowthRequest &request, const Circle &circle) {
		const Stream seeds(request.Seed);
		const float ageScale = AgeScale(request.Age);
		const float height = recipe.Height * ageScale;
		const float thick = recipe.StemRadius * AgeRadiusScale(request.Age);
		const bool forks = recipe.Forks >= 1.0f;
		// The bare foot of a tree that forks is a stem of its own.
		const float bare = std::max(recipe.BareStem, 0.06f);
		const float risen = forks ? height * bare : height;
		const Vector3 wind{request.Wind.X + 2.2f * recipe.WindLean, 0.0f, request.Wind.Y};
		const auto stems = static_cast<size_t>(recipe.Stems);
		Framework out;
		for (size_t index = 0; index < stems; ++index) {
			Stream random = seeds.Fork(index + 1);
			Bole stem;
			stem.Stem = static_cast<uint32_t>(index);
			stem.Phase = random.Unit();
			const float turn = static_cast<float>(index) * GOLDEN_ANGLE + random.Unit();
			const Vector3 aside{circle.Cosine(turn), 0.0f, circle.Sine(turn)};
			// Several stems share the ground, so each leans away from the middle.
			const float lean = Radians(recipe.Lean) * (stems > 1 ? random.Range(0.45f, 1.0f) : random.Unit());
			const Vector3 direction =
				(UP * circle.Cosine(lean) + aside * circle.Sine(lean) + wind * 0.12f).Unit();
			const Vector3 start =
				stems > 1 ? aside * (recipe.StemRadius * random.Range(0.5f, 2.5f)) : Vector3{};
			const float length = risen * (stems > 1 ? random.Range(0.7f, 1.0f) : 1.0f);
			stem.Points.push_back(start);
			Vector3 heading = direction;
			Vector3 at = start;
			const float step = length / static_cast<float>(STEM_STEPS);
			for (size_t point = 0; point < STEM_STEPS; ++point) {
				// Wanders, then corrects toward the light, so a crooked stem still
				// stands over its root.
				const Vector3 wander{random.Signed(), 0.0f, random.Signed()};
				const float higher = static_cast<float>(point) / static_cast<float>(STEM_STEPS);
				heading = (heading + wander * (recipe.Crook * 0.34f) +
						   UP * (0.12f + recipe.LightSeeking * 0.15f) + wind * (0.13f * higher))
							  .Unit();
				at = at + heading * step;
				stem.Points.push_back(at);
			}
			for (size_t point = 0; point <= STEM_STEPS; ++point) {
				const float t = static_cast<float>(point) / static_cast<float>(STEM_STEPS);
				stem.Girth.push_back(GirthAt(recipe, forks ? t : t / bare));
				stem.Radii.push_back(thick * (forks ? 1.0f - 0.1f * t : 1.0f) * stem.Girth.back());
			}
			out.Boles.push_back(std::move(stem));
			if (forks) {
				// Branches and leaves go on from where the arms end.
				const float beyond = recipe.BranchCount > 0.0f ? 0.62f : 0.88f;
				Fork(
					recipe,
					out.Boles,
					wind,
					height * (recipe.BranchCount > 0.0f ? 0.86f : 0.94f),
					recipe.Spread * ageScale * beyond,
					random.Fork(78),
					circle
				);
			}
		}
		const auto roots = static_cast<size_t>(recipe.RootCount);
		if (roots == 0 || recipe.RootHeight <= 0.0f || recipe.RootReach <= 0.0f) return out;
		const Bole stem = out.Boles.front();
		const float top = stem.Points.back().Y;
		Stream seen = seeds.Fork(90);
		const float turned = seen.Unit() * 2.0f * PI;
		for (size_t index = 0; index < roots; ++index) {
			Stream random = seeds.Fork(index + 100);
			SurfaceRoot root;
			const float turn = turned + 2.0f * PI * (static_cast<float>(index) + random.Signed() * 0.3f) /
											static_cast<float>(roots);
			root.Out = {circle.Cosine(turn), 0.0f, circle.Sine(turn)};
			// Stilts leave the stem at every height, buttresses nearly at one.
			const float least = 0.35f + 0.35f * recipe.RootWeb;
			const float rise = std::min(height * recipe.RootHeight * random.Range(least, 1.0f), top);
			const float along =
				std::clamp(rise / std::max(top, 1e-3f), 0.0f, 1.0f) * static_cast<float>(STEM_STEPS);
			const size_t below = std::min(static_cast<size_t>(along), STEM_STEPS - 1);
			const float over = along - static_cast<float>(below);
			root.From = stem.Points[below].Lerp(stem.Points[below + 1], over);
			root.From.Y = rise;
			root.Reach = recipe.RootReach * ageScale * random.Range(0.7f, 1.1f) *
						 (0.6f + 0.4f * rise / std::max(height * recipe.RootHeight, 1e-3f));
			root.Radius = thick * (0.3f - 0.14f * recipe.RootWeb) * random.Range(0.8f, 1.15f);
			root.Phase = stem.Phase;
			out.Roots.push_back(root);
		}
		return out;
	}

	Vector3 PalmLean(const SpeciesRecipe &recipe, const GrowthRequest &request, const Circle &circle) {
		Stream random = Stream(request.Seed).Fork(1);
		const float turn = random.Unit() * 2.0f * PI;
		return Vector3{circle.Cosine(turn), 0.0f, circle.Sine(turn)} *
				   (circle.Sine(Radians(recipe.Lean)) * random.Range(0.4f, 1.0f)) +
			   Vector3{request.Wind.X, 0.0f, request.Wind.Y} * 0.35f;
	}

	Vector3 PalmStemAt(const Vector3 &lean, float height, float share) {
		// Leans most low down and straightens as it seeks the light.
		return UP * (height * share) + lean * (height * (1.6f * share - 0.6f * share * share));
	}

	std::vector<CactusColumn>
	CactusColumns(const SpeciesRecipe &recipe, const GrowthRequest &request, const Circle &circle) {
		const Stream seeds(request.Seed);
		const float scale = AgeScale(request.Age);
		const float height = recipe.Height * scale;
		const float radius = recipe.StemRadius * AgeRadiusScale(request.Age);
		const auto arms = static_cast<size_t>(std::round(recipe.BranchCount * request.Age));
		std::vector<CactusColumn> columns;
		Stream random = seeds.Fork(1);
		const Vector3 lean =
			Vector3{random.Signed(), 0.0f, random.Signed()} * circle.Sine(Radians(recipe.Lean));
		CactusColumn body{{}, radius};
		for (int index = 0; index <= 8; ++index) {
			const float t = static_cast<float>(index) / 8.0f;
			body.Path.push_back(
				UP * (height * t - (index == 0 ? radius * 0.5f : 0.0f)) + lean * (height * t * t)
			);
		}
		columns.push_back(std::move(body));
		for (size_t index = 0; index < arms; ++index) {
			Stream arm = seeds.Fork(index + 20);
			const float turn = static_cast<float>(index) * GOLDEN_ANGLE + arm.Signed() * 0.5f;
			const Vector3 across{circle.Cosine(turn), 0.0f, circle.Sine(turn)};
			const float at = arm.Range(0.32f, 0.62f);
			const Vector3 start = UP * (height * at) + lean * (height * at * at);
			const float thick = radius * arm.Range(0.5f, 0.7f);
			const float reach =
				std::max(recipe.Spread * scale * arm.Range(0.6f, 1.0f), radius + thick * 1.6f);
			const float rise = height * arm.Range(0.22f, 0.45f);
			// Out, round an even bend, and up. In turns of a sixteenth: how far out, and how far up.
			CactusColumn column{{}, thick};
			const float bend = std::max(thick * 2.0f, reach * 0.7f);
			for (const auto &[out, up] : std::initializer_list<std::pair<float, float>>{
					 {0.0f, 0.0f}, {0.3827f, 0.0761f}, {0.7071f, 0.2929f}, {0.9239f, 0.6173f}, {1.0f, 1.0f}
				 })
				column.Path.push_back(start + across * (reach * out) + UP * (bend * up));
			for (const float share : {0.5f, 1.0f})
				column.Path.push_back(start + across * reach + UP * (bend + rise * share));
			columns.push_back(std::move(column));
		}
		return columns;
	}

	namespace {
		// How far `point` lies from the line between two others.
		float Off(const Vector3 &point, const Vector3 &from, const Vector3 &to) {
			const Vector3 line = to - from;
			const float share =
				std::clamp((point - from).Dot(line) / std::max(line.MagnitudeSquared(), 1e-9f), 0.0f, 1.0f);
			return (point - from - line * share).Magnitude();
		}

		// Cuts a bent and tapering piece of wood into few straight cylinders, each a part in
		// physics. Where bodies walk they stay within a quarter of its radius of it, or within
		// what nobody feels; higher up a rough stand-in is enough.
		class Sawmill {
		  public:
			Sawmill(float scale, float share, std::vector<Trunk> &out)
				: Scale(scale), Share(share), Walked(WALKED / scale), Felt(0.06f / scale), Out(out) {}

			// @param top Metres of the unscaled plant above which nothing is solid.
			void Saw(const std::vector<Vector3> &points, const std::vector<float> &radii, float top) {
				for (size_t from = 0; from + 1 < points.size() && Out.size() < MOST_TRUNKS;) {
					if (points[from].Y >= top) return;
					size_t to = from + 1;
					while (to + 1 < points.size() && points[to].Y < top && Fits(points, radii, from, to + 1))
						++to;
					Vector3 end = points[to];
					if (end.Y > top && end.Y > points[from].Y)
						end = points[from].Lerp(end, (top - points[from].Y) / (end.Y - points[from].Y));
					float mean = 0.0f;
					for (size_t index = from; index <= to; ++index)
						mean += radii[index];
					mean /= static_cast<float>(to - from + 1);
					Add(points[from], end, mean);
					from = to;
				}
			}
			void Add(const Vector3 &from, const Vector3 &to, float radius) {
				const Vector3 way = to - from;
				const float length = way.Magnitude();
				if (!(length > 0.0f) || !(radius > 0.0f)) return;
				Out.push_back({radius * Scale * Share, length * Scale, from * Scale, way / length});
			}

		  private:
			bool Fits(
				const std::vector<Vector3> &points, const std::vector<float> &radii, size_t from, size_t to
			) const {
				const bool high = points[from].Y >= Walked;
				float thin = radii[from], thick = thin;
				for (size_t index = from; index <= to; ++index) {
					thin = std::min(thin, radii[index]);
					thick = std::max(thick, radii[index]);
					const float free = std::max(Felt, 0.25f * radii[index]) * (high ? 4.0f : 1.0f);
					if (thick - thin > 2.0f * free || Off(points[index], points[from], points[to]) > free)
						return false;
				}
				return true;
			}

			float Scale, Share, Walked, Felt;
			std::vector<Trunk> &Out;
		};
	}

	SpeciesRecipe IndividualOf(const SpeciesRecipe &recipe, uint64_t seed) {
		SpeciesRecipe own = recipe;
		if (recipe.Form != PlantForm::Tree && recipe.Form != PlantForm::Shrub) return own;
		Stream random = Stream(seed).Fork(0x63726f776eull);
		const float much = recipe.CrownVariation;
		const float wide = 1.0f + 0.4f * much * random.Signed();
		own.Spread *= wide;
		// As much leaf for the crown's outline.
		own.LeafLength *= 1.0f + 0.5f * (wide - 1.0f);
		own.BareStem = std::clamp(own.BareStem + 0.14f * much * random.Signed(), 0.0f, 0.95f);
		const float bright = 1.0f + 0.22f * much * random.Signed();
		const float yellow = 0.45f * much * random.Unit();
		own.LeafColour = own.LeafColour.Lerp(own.LeafAccent, yellow) * bright;
		own.LeafAccent = own.LeafAccent * bright;
		return own;
	}

	std::vector<Trunk> TrunksOf(const SpeciesRecipe &species, const GrowthRequest &request, float scale) {
		const SpeciesRecipe recipe =
			species.CrownVariation > 0.0f ? IndividualOf(species, request.Seed) : species;
		std::vector<Trunk> trunks;
		if (recipe.Collision <= 0.0f || !(scale > 0.0f)) return trunks;
		Sawmill mill(scale, recipe.Collision, trunks);
		const float age = std::clamp(request.Age, 0.0f, 1.0f);
		const float height = recipe.Height * AgeScale(age);
		const float radius = recipe.StemRadius * AgeRadiusScale(age);
		const float walked = WALKED / scale;
		// Above the first branches nothing walks into the stem, once they are over a head.
		const float top =
			std::max(height * std::max(recipe.BareStem, 0.6f), std::min(height * 0.95f, walked));
		switch (recipe.Form) {
		case PlantForm::Tree: {
			const Framework frame = RaiseStems(recipe, request, EVEN_CIRCLE);
			for (const Bole &bole : frame.Boles)
				if (bole.Parent < 0) mill.Saw(bole.Points, bole.Radii, bole.Last ? top : 1e9f);
			for (const Bole &bole : frame.Boles)
				if (bole.Parent >= 0) mill.Saw(bole.Points, bole.Radii, walked);
			// The feet of all roots before what is higher of any, so that what is out of reach is
			// what gets lost.
			for (const auto &[outer, inner] : {std::pair{1.0f, 0.55f}, {0.55f, 0.0f}})
				for (const SurfaceRoot &root : frame.Roots) {
					Vector3 from = root.At(outer, recipe.RootWeb), to = root.At(inner, recipe.RootWeb);
					// A buttress is a wall, and its middle is lower than its edge.
					from.Y *= 1.0f - 0.4f * recipe.RootWeb;
					to.Y *= 1.0f - 0.4f * recipe.RootWeb;
					mill.Saw({from, to}, {root.Radius, root.Radius}, walked);
				}
			break;
		}
		case PlantForm::Palm: {
			const Vector3 lean = PalmLean(recipe, request, EVEN_CIRCLE);
			std::vector<Vector3> points;
			std::vector<float> radii;
			for (const float share : {0.0f, 0.15f, 0.3f, 0.45f, 0.6f}) {
				points.push_back(PalmStemAt(lean, height, share));
				radii.push_back(radius * (1.0f - 0.35f * share));
			}
			mill.Saw(points, radii, top);
			break;
		}
		case PlantForm::Cactus: {
			bool body = true;
			for (const CactusColumn &column : CactusColumns(recipe, request, EVEN_CIRCLE)) {
				mill.Saw(
					column.Path, std::vector<float>(column.Path.size(), column.Radius), body ? 1e9f : walked
				);
				body = false;
			}
			break;
		}
		case PlantForm::Log:
			// Lies along X, settled into the ground by a third of its radius.
			mill.Add(
				{-0.5f * height, radius * 0.6f, 0.0f}, {0.5f * height, radius * 0.6f, 0.0f}, radius * 0.83f
			);
			break;
		case PlantForm::Shrub:
		case PlantForm::Fern:
		case PlantForm::Grass:
		case PlantForm::Flower:
		case PlantForm::Moss:
		case PlantForm::Mushroom:
		case PlantForm::Litter:
			break;
		}
		return trunks;
	}
}
