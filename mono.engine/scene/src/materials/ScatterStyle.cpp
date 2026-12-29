#include <engine/scene/materials/ScatterStyle.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <type_traits>

namespace engine::scene {
	namespace {
		constexpr std::string_view SCATTER_PREFIX = "scatter:";

		template <class T>
		constexpr bool SCATTER_FLOATS = std::is_trivially_copyable_v<T> && sizeof(T) % sizeof(float) == 0;
		static_assert(
			SCATTER_FLOATS<ScatterCommon> && SCATTER_FLOATS<BiomeNumbers> && SCATTER_FLOATS<PlantNumbers>
		);
#define COMMON_AT(member) static_cast<uint32_t>(offsetof(ScatterCommon, member) / sizeof(float))
#define BIOME_AT(member) static_cast<uint32_t>(offsetof(BiomeNumbers, member) / sizeof(float))
#define PLANT_AT(member) static_cast<uint32_t>(offsetof(PlantNumbers, member) / sizeof(float))
		// clang-format off
		constexpr StyleField COMMON_FIELDS[] = {
			{"layers", "Layers", "Layers",
			 "Seen from close by; far off it takes fewer",
			 COMMON_AT(Layers), 1, 2.0f, 64.0f, {}, true},
			{"layerCurve", "Spacing curve", "Layers",
			 "1 far apart at the ground and close at the tops, -1 the other way",
			 COMMON_AT(LayerCurve), 1, -1.0f, 1.0f},
			{"fins", "Fins", "Layers",
			 "How far round from the silhouette fins stand, 0 none",
			 COMMON_AT(Fins), 1, 0.0f, 1.0f},
			{"seed", "Seed", "Layers",
			 "Another number is another place of the same kind",
			 COMMON_AT(Seed), 1, 0.0f, 999.0f, {}, true},
			{"shade", "Depth shade", "Layers",
			 "How dark it is under plants and between them",
			 COMMON_AT(Shade), 1, 0.0f, 1.0f},
		};
		constexpr StyleField BIOME_FIELDS[] = {
			{"noise", "Noise", "Noise",
			 "Smooth patches, winding paths, a patchwork, round spots, or all the ground",
			 BIOME_AT(Noise), 1, 0.0f, 4.0f, "smooth,ridges,cells,spots,everywhere", true},
			{"size", "Size", "Noise",
			 "How wide its patches are, in sizes",
			 BIOME_AT(Size), 1, 0.02f, 50.0f},
			{"detail", "Detail", "Noise",
			 "How many finer noises are laid over it",
			 BIOME_AT(Detail), 1, 1.0f, 5.0f, {}, true},
			{"rough", "Roughness", "Noise",
			 "How strong each finer one is",
			 BIOME_AT(Rough), 1, 0.0f, 1.0f},
			{"warp", "Warp", "Noise",
			 "How far its edge is pulled about",
			 BIOME_AT(Warp), 1, 0.0f, 1.0f},
			{"seed", "Seed", "Noise",
			 "Another number lies elsewhere",
			 BIOME_AT(Seed), 1, 0.0f, 999.0f, {}, true},

			{"cover", "Cover", "Place",
			 "The share of the ground it takes",
			 BIOME_AT(Cover), 1, 0.0f, 1.0f},
			{"edge", "Soft edge", "Place",
			 "How far it thins out at its edge",
			 BIOME_AT(Edge), 1, 0.0f, 1.0f},
			{"mix", "Mix", "Place",
			 "It lies inside the one it is in, takes what is outside it, or joins it",
			 BIOME_AT(Mix), 1, 0.0f, 2.0f, "inside,outside,joined", true},
			{"claim", "Claim", "Place",
			 "How much of its ground the biomes before it lose",
			 BIOME_AT(Claim), 1, 0.0f, 1.0f},
			{"facing", "Facing up", "Place",
			 "1 only where the skin faces up, -1 only below, 0 anywhere",
			 BIOME_AT(Facing), 1, -1.0f, 1.0f},

			{"scale", "Scale", "All in it",
			 "How large everything in it is, biomes too",
			 BIOME_AT(Scale), 1, 0.05f, 10.0f},
			{"amount", "Amount", "All in it",
			 "How dense everything in it stands",
			 BIOME_AT(Amount), 1, 0.0f, 1.0f},
			{"tall", "Tallness", "All in it",
			 "How tall its plants are",
			 BIOME_AT(Tall), 1, 0.1f, 3.0f},
			{"tint", "Tint", "All in it",
			 "Multiplies the colours of its plants",
			 BIOME_AT(Tint), 3, 0.0f, 4.0f},
			{"ground", "Ground", "All in it",
			 "The colour of its ground",
			 BIOME_AT(Ground), 3, 0.0f, 4.0f},
			{"groundAmount", "Ground cover", "All in it",
			 "How much that covers the Material's own colour",
			 BIOME_AT(GroundAmount), 1, 0.0f, 1.0f},
			{"show", "Shown", "All in it",
			 "0 leaves it out with all that is in it",
			 BIOME_AT(Show), 1, 0.0f, 1.0f, {}, true},
		};
		constexpr StyleField PLANT_FIELDS[] = {
			{"kind", "Kind", "Place",
			 "Tufts of grass, rings of leaves, flowers, mushrooms, round things, or leaves that lie like shingles",
			 PLANT_AT(Kind), 1, 0.0f, 5.0f, "grass,leaves,flower,mushroom,round,shingle", true},
			{"spacing", "Spacing", "Place",
			 "How far one is from the next, in sizes",
			 PLANT_AT(Spacing), 1, 0.004f, 4.0f},
			{"density", "Density", "Place",
			 "The share of places that hold one",
			 PLANT_AT(Density), 1, 0.0f, 1.0f},
			{"gather", "Gather", "Place",
			 "0 evenly spread, 1 in groups with bare places between",
			 PLANT_AT(Gather), 1, 0.0f, 1.0f},
			{"scatter", "Scatter", "Place",
			 "0 they stand in rows, 1 anywhere",
			 PLANT_AT(Scatter), 1, 0.0f, 1.0f},

			{"width", "Width", "Shape",
			 "How much of its spacing it fills",
			 PLANT_AT(Width), 1, 0.05f, 1.0f},
			{"height", "Height", "Shape",
			 "A share of the Material's height",
			 PLANT_AT(Height), 1, 0.01f, 1.0f},
			{"uneven", "Uneven", "Shape",
			 "How much they differ in size",
			 PLANT_AT(Uneven), 1, 0.0f, 1.0f},
			{"lean", "Lean", "Shape",
			 "How far each leans its own way. Blades of a tuft fall apart by it",
			 PLANT_AT(Lean), 1, 0.0f, 1.0f},
			{"count", "Count", "Shape",
			 "Blades across a tuft, leaves in a ring or petals",
			 PLANT_AT(Count), 1, 2.0f, 24.0f, {}, true},
			{"rows", "Rows", "Shape",
			 "Rings of leaves or petals over one another",
			 PLANT_AT(Rows), 1, 1.0f, 4.0f, {}, true},
			{"leaf", "Leaf width", "Shape",
			 "How wide a leaf, petal or blade is for its length",
			 PLANT_AT(Leaf), 1, 0.02f, 1.5f},
			{"point", "Pointed", "Shape",
			 "0 round ends, 1 sharp ones. Of a mushroom, how steep the cap is",
			 PLANT_AT(Point), 1, 0.0f, 1.0f},
			{"cup", "Cup", "Shape",
			 "-1 leaves droop, 0 they arch, 1 they rise to their ends",
			 PLANT_AT(Cup), 1, -1.0f, 1.0f},
			{"stem", "Stem", "Shape",
			 "How thick the stalk is for the width",
			 PLANT_AT(Stem), 1, 0.0f, 1.0f},
			{"head", "Head", "Shape",
			 "The share of the height the bloom or the cap takes",
			 PLANT_AT(Head), 1, 0.05f, 1.0f},
			{"spots", "Veins and spots", "Shape",
			 "How strong the veins of a leaf, the spots of a cap or the lumps of a round thing are",
			 PLANT_AT(Spots), 1, 0.0f, 1.0f},

			{"root", "Root colour", "Colour",
			 "At the foot of a blade, the heart of a leaf or the rim of a cap",
			 PLANT_AT(Root), 3, 0.0f, 4.0f},
			{"tip", "Tip colour", "Colour",
			 "And at the end or the top",
			 PLANT_AT(Tip), 3, 0.0f, 4.0f},
			{"heart", "Heart colour", "Colour",
			 "The heart of a flower and the spots of a cap",
			 PLANT_AT(Heart), 3, 0.0f, 4.0f},
			{"stalk", "Stalk colour", "Colour",
			 "The stalk of a flower or a mushroom",
			 PLANT_AT(Stalk), 3, 0.0f, 4.0f},
			{"vary", "Contrast", "Colour",
			 "How much they differ in brightness",
			 PLANT_AT(Vary), 1, 0.0f, 1.0f},
			{"shine", "Shine", "Colour",
			 "0 dull, 1 wet",
			 PLANT_AT(Shine), 1, 0.0f, 1.0f},
			{"picture", "Picture", "Colour",
			 "Which cell of the texture `pictures` it wears, 1 to 16 by rows of four. 0 is none",
			 PLANT_AT(Picture), 1, 0.0f, 16.0f, {}, true},
			{"show", "Shown", "Colour",
			 "0 leaves it out",
			 PLANT_AT(Show), 1, 0.0f, 1.0f, {}, true},
		};
		// clang-format on
#undef COMMON_AT
#undef BIOME_AT
#undef PLANT_AT

		template <class T> const float *ScatterFloats(const T &numbers) {
			return reinterpret_cast<const float *>(&numbers);
		}

		bool ScatterFail(std::string *problem, std::string why) {
			if (problem != nullptr) *problem = std::move(why);
			return false;
		}

		bool BiomeShown(const BiomeNumbers &numbers) {
			return numbers.Show >= 0.5f && numbers.Amount > 0.0f;
		}

		int BiomeIndex(const ScatterStyle &style, std::string_view name) {
			const auto found = std::ranges::find(style.Biomes, name, &ScatterBiome::Name);
			return found == style.Biomes.end() ? -1 : static_cast<int>(found - style.Biomes.begin());
		}

		// Which biomes lie in `root` however deep, itself with them.
		std::vector<bool> BiomesWithin(const ScatterStyle &style, std::string_view root) {
			std::vector<bool> within(style.Biomes.size());
			for (size_t at = 0; at < style.Biomes.size(); ++at) {
				const ScatterBiome &biome = style.Biomes[at];
				const int in = BiomeIndex(style, biome.In);
				within[at] = biome.Name == root || (in >= 0 && static_cast<size_t>(in) < at && within[in]);
			}
			return within;
		}

		// --- the noise ----------------------------------------------------------
		//
		// The twin of `engine-noise.glsl` and of `BiomeNoiseAt` in `engine-scatter.glsl`.

		float ScatterFract(float value) {
			return value - std::floor(value);
		}

		float ScatterHash(core::Vector3 p) {
			p = {ScatterFract(p.X * 0.1031f), ScatterFract(p.Y * 0.1031f), ScatterFract(p.Z * 0.1031f)};
			const float add = p.X * (p.Z + 31.32f) + p.Y * (p.Y + 31.32f) + p.Z * (p.X + 31.32f);
			return ScatterFract((p.X + add + p.Y + add) * (p.Z + add));
		}

		core::Vector3 ScatterHash3(core::Vector3 p) {
			p = {ScatterFract(p.X * 0.1031f), ScatterFract(p.Y * 0.1030f), ScatterFract(p.Z * 0.0973f)};
			const float add = p.X * (p.Y + 33.33f) + p.Y * (p.X + 33.33f) + p.Z * (p.Z + 33.33f);
			p = {p.X + add, p.Y + add, p.Z + add};
			return {
				ScatterFract((p.X + p.Y) * p.Z),
				ScatterFract((p.X + p.X) * p.Y),
				ScatterFract((p.Y + p.X) * p.X)
			};
		}

		float ScatterValue(const core::Vector3 &p) {
			const core::Vector3 cell{std::floor(p.X), std::floor(p.Y), std::floor(p.Z)};
			core::Vector3 f{p.X - cell.X, p.Y - cell.Y, p.Z - cell.Z};
			f = {
				f.X * f.X * (3.0f - 2.0f * f.X),
				f.Y * f.Y * (3.0f - 2.0f * f.Y),
				f.Z * f.Z * (3.0f - 2.0f * f.Z)
			};
			float corner[8];
			for (int index = 0; index < 8; ++index)
				corner[index] = ScatterHash(
					{cell.X + float(index & 1), cell.Y + float(index >> 1 & 1), cell.Z + float(index >> 2)}
				);
			const auto between = [](float a, float b, float t) { return a + (b - a) * t; };
			const float low =
				between(between(corner[0], corner[1], f.X), between(corner[2], corner[3], f.X), f.Y);
			const float high =
				between(between(corner[4], corner[5], f.X), between(corner[6], corner[7], f.X), f.Y);
			return between(low, high, f.Z);
		}

		// Nothing lies along an axis; `SHELL_TURN` in `engine-shell.glsl`.
		core::Vector3 ScatterTurn(const core::Vector3 &p) {
			return {
				0.36f * p.X - 0.8f * p.Y + 0.48f * p.Z,
				0.48f * p.X + 0.6f * p.Y + 0.64f * p.Z,
				-0.8f * p.X + 0.6f * p.Z
			};
		}

		float BiomeNoiseAt(BiomeNoise kind, int detail, float rough, float warp, core::Vector3 at) {
			if (warp > 0.0f) {
				const core::Vector3 p = at * 0.9f;
				const auto pull = [&](float by) {
					return (ScatterValue({p.X + by, p.Y + by, p.Z + by}) - 0.5f) * 3.0f * warp;
				};
				at = {at.X + pull(11.0f), at.Y + pull(47.0f), at.Z + pull(83.0f)};
			}
			if (kind == BiomeNoise::Cells || kind == BiomeNoise::Spots) {
				const core::Vector3 corner{
					std::floor(at.X - 0.5f), std::floor(at.Y - 0.5f), std::floor(at.Z - 0.5f)
				};
				float best = 1e9f, own = 0.0f;
				for (int index = 0; index < 8; ++index) {
					const core::Vector3 cell{
						corner.X + float(index & 1),
						corner.Y + float(index >> 1 & 1),
						corner.Z + float(index >> 2)
					};
					const core::Vector3 stray = ScatterHash3(cell);
					const core::Vector3 to{
						cell.X + 0.5f + (stray.X - 0.5f) * 0.7f - at.X,
						cell.Y + 0.5f + (stray.Y - 0.5f) * 0.7f - at.Y,
						cell.Z + 0.5f + (stray.Z - 0.5f) * 0.7f - at.Z
					};
					const float far = to.X * to.X + to.Y * to.Y + to.Z * to.Z;
					if (far >= best) continue;
					best = far;
					own = ScatterHash({cell.X + 71.0f, cell.Y + 71.0f, cell.Z + 71.0f});
				}
				return kind == BiomeNoise::Cells ? own : 1.0f - std::sqrt(best);
			}
			float sum = 0.0f, all = 0.0f, strength = 1.0f, often = 1.0f;
			for (int octave = 0; octave < detail; ++octave) {
				const float by = float(octave) * 19.0f;
				sum += ScatterValue({at.X * often + by, at.Y * often + by, at.Z * often + by}) * strength;
				all += strength;
				strength *= rough;
				often *= 2.0f;
			}
			sum /= all;
			return kind == BiomeNoise::Ridges ? 1.0f - std::abs(sum * 2.0f - 1.0f) : sum;
		}

		// The noise above which `cover` of all places lie.
		float BiomeThreshold(const BiomeNumbers &numbers) {
			if (numbers.Cover >= 1.0f || numbers.Noise > 3.5f) return -2.0f;
			if (numbers.Cover <= 0.0f) return 3.0f;
			// Asked for again with each step of a slider and each question of a script, mostly
			// about the same few noises.
			struct Known {
				float Noise = -1.0f, Detail = 0.0f, Rough = 0.0f, Cover = 0.0f, Threshold = 0.0f;
			};
			thread_local std::array<Known, 32> known;
			thread_local size_t next = 0;
			for (const Known &one : known)
				if (one.Noise == numbers.Noise && one.Detail == numbers.Detail &&
					one.Rough == numbers.Rough && one.Cover == numbers.Cover)
					return one.Threshold;
			constexpr size_t PLACES = 512;
			std::array<float, PLACES> found;
			for (size_t at = 0; at < PLACES; ++at) {
				// The sequence of the plastic number in three dimensions fills space evenly.
				const auto step = [&](float by) { return ScatterFract(0.5f + by * float(at)) * 61.0f; };
				found[at] = BiomeNoiseAt(
					static_cast<BiomeNoise>(numbers.Noise),
					static_cast<int>(numbers.Detail),
					numbers.Rough,
					0.0f,
					{step(0.8191725f), step(0.6710436f), step(0.5497005f)}
				);
			}
			const size_t rank = std::min(static_cast<size_t>((1.0f - numbers.Cover) * PLACES), PLACES - 1);
			std::nth_element(found.begin(), found.begin() + rank, found.end());
			known[next++ % known.size()] = {
				numbers.Noise, numbers.Detail, numbers.Rough, numbers.Cover, found[rank]
			};
			return found[rank];
		}

		// A biome as the shader has it, with what those around it do to it.
		struct PackedBiome {
			BiomeNumbers Numbers;
			// Among the packed ones, or -1.
			int In = -1;
			float Threshold = 0.0f, Soft = 0.0f, Shift = 0.0f;
			// The product of the scales around it, for what grows in it.
			float Scale = 1.0f;
		};

		// The biomes that are shown, and where each of the stack went among them or -1.
		std::vector<PackedBiome> PackBiomes(const ScatterStyle &style, std::vector<int> &place) {
			std::vector<PackedBiome> packed;
			place.assign(style.Biomes.size(), -1);
			for (size_t at = 0; at < style.Biomes.size() && packed.size() < MAXIMUM_SCATTER_BIOMES; ++at) {
				const ScatterBiome &biome = style.Biomes[at];
				PackedBiome out;
				out.Numbers = biome.Numbers;
				const int in = BiomeIndex(style, biome.In);
				if (!BiomeShown(biome.Numbers)) continue;
				if (in >= 0) {
					if (static_cast<size_t>(in) >= at || place[in] < 0) continue;
					const PackedBiome &around = packed[place[in]];
					out.In = place[in];
					out.Numbers.Size *= around.Scale;
					out.Numbers.Amount *= around.Numbers.Amount;
					out.Numbers.Tall *= around.Numbers.Tall;
					out.Numbers.Tint = out.Numbers.Tint * around.Numbers.Tint;
					out.Scale = around.Scale;
				}
				out.Scale *= biome.Numbers.Scale;
				out.Threshold = BiomeThreshold(biome.Numbers);
				out.Soft = std::max(biome.Numbers.Edge * 0.3f, 0.002f);
				// A step no cell or octave repeats.
				out.Shift = biome.Numbers.Seed * 7.31f + style.Common.Seed * 13.7f;
				place[at] = static_cast<int>(packed.size());
				packed.push_back(std::move(out));
			}
			return packed;
		}

		float ScatterStep(float from, float to, float value) {
			const float t = std::clamp((value - from) / (to - from), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}
	}

	std::span<const StyleField> ScatterCommonFields() {
		return COMMON_FIELDS;
	}
	std::span<const StyleField> BiomeFields() {
		return BIOME_FIELDS;
	}
	std::span<const StyleField> PlantFields() {
		return PLANT_FIELDS;
	}

	bool PlantUses(PlantKind kind, const StyleField &field) {
		const auto among = [&](std::initializer_list<PlantKind> kinds) {
			return std::ranges::find(kinds, kind) != kinds.end();
		};
		using enum PlantKind;
		if (field.Key == "count") return among({Grass, Leaves, Flower});
		if (field.Key == "rows") return among({Leaves, Flower});
		if (field.Key == "leaf") return !among({Mushroom, Round});
		if (field.Key == "point") return !among({Grass, Round});
		if (field.Key == "cup") return among({Leaves, Flower, Shingle});
		if (field.Key == "stem" || field.Key == "stalk" || field.Key == "head")
			return among({Flower, Mushroom});
		if (field.Key == "heart") return among({Flower, Mushroom});
		if (field.Key == "spots") return !among({Grass});
		if (field.Key == "lean") return !among({Round});
		return true;
	}

	bool IsScatterStyle(std::string_view text) {
		return text.starts_with(SCATTER_PREFIX);
	}

	bool IsScatterName(std::string_view name) {
		const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
		return !name.empty() && name.size() <= MAXIMUM_SCATTER_NAME && letter(name.front()) &&
			   name.back() != ' ' && std::ranges::all_of(name, [&](char c) {
				   return letter(c) || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_';
			   });
	}

	bool CheckScatterStyle(const ScatterStyle &style, std::string *problem) {
		if (style.Biomes.size() > MAXIMUM_SCATTER_BIOMES)
			return ScatterFail(
				problem, "a stack holds at most " + std::to_string(MAXIMUM_SCATTER_BIOMES) + " biomes"
			);
		if (style.Plants.size() > MAXIMUM_SCATTER_PLANTS)
			return ScatterFail(
				problem, "a stack holds at most " + std::to_string(MAXIMUM_SCATTER_PLANTS) + " plants"
			);
		for (size_t at = 0; at < style.Biomes.size(); ++at) {
			const ScatterBiome &biome = style.Biomes[at];
			if (!IsScatterName(biome.Name))
				return ScatterFail(problem, "'" + biome.Name + "' is no name for a biome");
			if (BiomeIndex(style, biome.Name) != static_cast<int>(at))
				return ScatterFail(problem, "two biomes are called '" + biome.Name + "'");
			if (biome.In.empty()) continue;
			const int in = BiomeIndex(style, biome.In);
			if (in < 0 || static_cast<size_t>(in) >= at)
				return ScatterFail(
					problem, "'" + biome.Name + "' lies in '" + biome.In + "', which is no biome before it"
				);
		}
		for (const ScatterPlant &plant : style.Plants) {
			if (!IsScatterName(plant.Name))
				return ScatterFail(problem, "'" + plant.Name + "' is no name for a plant");
			if (!plant.In.empty() && BiomeIndex(style, plant.In) < 0)
				return ScatterFail(
					problem, "'" + plant.Name + "' grows in '" + plant.In + "', which is no biome"
				);
		}
		return true;
	}

	bool ParseScatterStyle(std::string_view text, ScatterStyle &out, std::string *problem) {
		if (!IsScatterStyle(text)) return ScatterFail(problem, "a stack of biomes starts with 'scatter:'");
		text.remove_prefix(SCATTER_PREFIX.size());
		ScatterStyle style;
		for (bool first = true; first || !text.empty(); first = false) {
			const size_t end = std::min(text.find('|'), text.size());
			std::string_view section = text.substr(0, end);
			text.remove_prefix(std::min(end + 1, text.size()));
			if (section.empty()) continue;
			const auto inside = [](void *in, std::string_view key, std::string_view value) {
				if (key == "in") *static_cast<std::string *>(in) = value;
				return key == "in";
			};
			const size_t equals = section.find('=');
			const std::string_view what = section.substr(0, equals);
			if (what != "biome" && what != "plant") {
				if (!ReadStyleFields(section, COMMON_FIELDS, StyleValues(style.Common), "a stack", problem))
					return false;
				continue;
			}
			const size_t stop = std::min(section.find(';'), section.size());
			const std::string name(section.substr(equals + 1, stop - equals - 1));
			section.remove_prefix(std::min(stop + 1, section.size()));
			if (what == "biome") {
				ScatterBiome &biome = style.Biomes.emplace_back();
				biome.Name = name;
				if (!ReadStyleFields(
						section,
						BIOME_FIELDS,
						StyleValues(biome.Numbers),
						"a biome",
						problem,
						inside,
						&biome.In
					))
					return false;
			} else {
				ScatterPlant &plant = style.Plants.emplace_back();
				plant.Name = name;
				if (!ReadStyleFields(
						section,
						PLANT_FIELDS,
						StyleValues(plant.Numbers),
						"a plant",
						problem,
						inside,
						&plant.In
					))
					return false;
			}
		}
		if (!CheckScatterStyle(style, problem)) return false;
		out = std::move(style);
		return true;
	}

	std::string FormatScatterStyle(const ScatterStyle &style) {
		static const ScatterCommon COMMON;
		static const BiomeNumbers BIOME;
		static const PlantNumbers PLANT;
		std::string text(SCATTER_PREFIX);
		WriteStyleFields(text, COMMON_FIELDS, ScatterFloats(style.Common), ScatterFloats(COMMON), false);
		const auto open = [&](const char *what, const std::string &name, const std::string &in) {
			if (text.size() > SCATTER_PREFIX.size()) text += '|';
			text += what;
			text += name;
			if (!in.empty()) text += ";in=" + in;
		};
		for (const ScatterBiome &biome : style.Biomes) {
			open("biome=", biome.Name, biome.In);
			WriteStyleFields(text, BIOME_FIELDS, ScatterFloats(biome.Numbers), ScatterFloats(BIOME), true);
		}
		for (const ScatterPlant &plant : style.Plants) {
			open("plant=", plant.Name, plant.In);
			WriteStyleFields(text, PLANT_FIELDS, ScatterFloats(plant.Numbers), ScatterFloats(PLANT), true);
		}
		return text;
	}

	ScatterBiome *FindBiome(ScatterStyle &style, std::string_view name) {
		const int at = BiomeIndex(style, name);
		return at < 0 ? nullptr : &style.Biomes[at];
	}
	const ScatterBiome *FindBiome(const ScatterStyle &style, std::string_view name) {
		const int at = BiomeIndex(style, name);
		return at < 0 ? nullptr : &style.Biomes[at];
	}

	std::string FreeBiomeName(const ScatterStyle &style, std::string_view name) {
		std::string base(IsScatterName(name) ? name : std::string_view("Biome"));
		if (BiomeIndex(style, base) < 0) return base;
		// "Clover 2" after "Clover" and after "Clover 1", not "Clover 2 2".
		while (base.size() > 1 && base.back() >= '0' && base.back() <= '9')
			base.pop_back();
		while (base.back() == ' ')
			base.pop_back();
		base.resize(std::min(base.size(), MAXIMUM_SCATTER_NAME - 4));
		for (int number = 2;; ++number) {
			std::string tried = base + " " + std::to_string(number);
			if (BiomeIndex(style, tried) < 0) return tried;
		}
	}

	bool RenameBiome(ScatterStyle &style, std::string_view from, std::string_view to) {
		const std::string before(from), after(to);
		ScatterBiome *const biome = FindBiome(style, before);
		if (biome == nullptr || !IsScatterName(after) || FindBiome(style, after) != nullptr) return false;
		biome->Name = after;
		for (ScatterBiome &other : style.Biomes)
			if (other.In == before) other.In = after;
		for (ScatterPlant &plant : style.Plants)
			if (plant.In == before) plant.In = after;
		return true;
	}

	ScatterStyle TakeBiome(const ScatterStyle &style, std::string_view name) {
		ScatterStyle taken;
		taken.Common = style.Common;
		const std::vector<bool> within = BiomesWithin(style, name);
		for (size_t at = 0; at < style.Biomes.size(); ++at) {
			if (!within[at]) continue;
			taken.Biomes.push_back(style.Biomes[at]);
			if (taken.Biomes.back().Name == name) taken.Biomes.back().In.clear();
		}
		for (const ScatterPlant &plant : style.Plants)
			if (!plant.In.empty() && FindBiome(taken, plant.In) != nullptr) taken.Plants.push_back(plant);
		return taken;
	}

	bool RemoveBiome(ScatterStyle &style, std::string_view name) {
		if (FindBiome(style, name) == nullptr) return false;
		const ScatterStyle gone = TakeBiome(style, name);
		const auto held = [&](std::string_view biome) { return FindBiome(gone, biome) != nullptr; };
		std::erase_if(style.Plants, [&](const ScatterPlant &plant) { return held(plant.In); });
		std::erase_if(style.Biomes, [&](const ScatterBiome &biome) { return held(biome.Name); });
		return true;
	}

	bool MoveBiome(ScatterStyle &style, std::string_view name, bool later) {
		const int at = BiomeIndex(style, name);
		if (at < 0) return false;
		// The neighbour is the next one in the same biome.
		int other = -1;
		for (int index = later ? at + 1 : at - 1; index >= 0 && index < int(style.Biomes.size());
			 index += later ? 1 : -1)
			if (style.Biomes[index].In == style.Biomes[at].In) {
				other = index;
				break;
			}
		if (other < 0) return false;
		const std::string first = style.Biomes[std::min(at, other)].Name;
		const std::string second = style.Biomes[std::max(at, other)].Name;
		const std::vector<bool> low = BiomesWithin(style, first), high = BiomesWithin(style, second);
		// All of the second, then all of the first, where the first began. The rest keep their
		// order, and none of them is in either.
		std::vector<ScatterBiome> moved;
		for (size_t index = 0; index < style.Biomes.size(); ++index) {
			if (int(index) == std::min(at, other)) {
				for (size_t inner = 0; inner < style.Biomes.size(); ++inner)
					if (high[inner]) moved.push_back(style.Biomes[inner]);
				for (size_t inner = 0; inner < style.Biomes.size(); ++inner)
					if (low[inner]) moved.push_back(style.Biomes[inner]);
			}
			if (!low[index] && !high[index]) moved.push_back(style.Biomes[index]);
		}
		style.Biomes = std::move(moved);
		return true;
	}

	bool PutBiome(ScatterStyle &style, std::string_view name, std::string_view in) {
		const std::string moved(name), around(in);
		const std::vector<bool> within = BiomesWithin(style, moved);
		const int at = BiomeIndex(style, moved), into = BiomeIndex(style, around);
		if (at < 0 || (!around.empty() && (into < 0 || within[into]))) return false;
		style.Biomes[at].In = around;
		if (into < at) return true;
		std::vector<ScatterBiome> order;
		for (size_t index = 0; index < style.Biomes.size(); ++index) {
			if (!within[index]) order.push_back(style.Biomes[index]);
			if (int(index) != into) continue;
			for (size_t inner = 0; inner < style.Biomes.size(); ++inner)
				if (within[inner]) order.push_back(style.Biomes[inner]);
		}
		style.Biomes = std::move(order);
		return true;
	}

	std::string AddStack(
		ScatterStyle &style,
		const ScatterStyle &from,
		std::string_view name,
		std::string_view in,
		float scale,
		float amount,
		std::string *problem
	) {
		const auto refuse = [&](std::string why) {
			(void)ScatterFail(problem, std::move(why));
			return std::string{};
		};
		if (!in.empty() && FindBiome(style, in) == nullptr)
			return refuse("there is no biome '" + std::string(in) + "'");
		const size_t roots =
			std::ranges::count_if(from.Biomes, [](const auto &biome) { return biome.In.empty(); });
		const bool loose =
			std::ranges::any_of(from.Plants, [](const auto &plant) { return plant.In.empty(); });
		ScatterStyle whole = style;
		// The biome that holds the rest: its own one, or a new one around them.
		std::string held;
		const bool one = roots == 1 && !loose;
		if (!one) {
			ScatterBiome &around = whole.Biomes.emplace_back();
			around.Name = held = FreeBiomeName(style, name);
			around.In = in;
			around.Numbers.Scale = scale;
			around.Numbers.Amount = amount;
			if (style.Biomes.empty()) around.Numbers.Noise = static_cast<float>(BiomeNoise::Everywhere);
		}
		std::vector<std::pair<std::string, std::string>> named;
		const auto now = [&](const std::string &before) {
			for (const auto &[was, is] : named)
				if (was == before) return is;
			return held;
		};
		for (const ScatterBiome &biome : from.Biomes) {
			ScatterBiome copy = biome;
			const bool root = biome.In.empty();
			copy.Name = FreeBiomeName(whole, root && one ? name : std::string_view(biome.Name));
			copy.In = root ? (one ? std::string(in) : held) : now(biome.In);
			if (root && one) {
				held = copy.Name;
				copy.Numbers.Scale *= scale;
				copy.Numbers.Amount *= amount;
			}
			named.emplace_back(biome.Name, copy.Name);
			whole.Biomes.push_back(std::move(copy));
		}
		for (const ScatterPlant &plant : from.Plants) {
			ScatterPlant copy = plant;
			copy.In = now(plant.In);
			whole.Plants.push_back(std::move(copy));
		}
		std::string why;
		if (!CheckScatterStyle(whole, &why)) return refuse(std::move(why));
		style = std::move(whole);
		return held;
	}

	std::vector<float> SampleBiomes(const ScatterStyle &style, const core::Vector3 &place, float up) {
		std::vector<int> where;
		const std::vector<PackedBiome> biomes = PackBiomes(style, where);
		const core::Vector3 turned = ScatterTurn(place);
		std::vector<float> own(biomes.size()), left(biomes.size());
		for (size_t at = 0; at < biomes.size(); ++at) {
			const PackedBiome &biome = biomes[at];
			const BiomeNumbers &numbers = biome.Numbers;
			float weight = 1.0f;
			if (biome.Threshold > -1.0f) {
				const float often = 1.0f / numbers.Size;
				const float noise = BiomeNoiseAt(
					static_cast<BiomeNoise>(numbers.Noise),
					static_cast<int>(numbers.Detail),
					numbers.Rough,
					numbers.Warp,
					{turned.X * often + biome.Shift,
					 turned.Y * often + biome.Shift,
					 turned.Z * often + biome.Shift}
				);
				weight = ScatterStep(biome.Threshold - biome.Soft, biome.Threshold + biome.Soft, noise);
			}
			if (numbers.Facing != 0.0f) {
				const float faced = numbers.Facing > 0.0f ? up : -up, need = std::abs(numbers.Facing);
				weight *= ScatterStep(need * 1.15f - 0.65f, need * 1.15f - 0.25f, faced * 0.9f);
			}
			const float around = biome.In >= 0 ? own[biome.In] : 1.0f;
			switch (static_cast<BiomeMix>(numbers.Mix)) {
			case BiomeMix::Inside:
				own[at] = around * weight;
				break;
			case BiomeMix::Outside:
				own[at] = around * (1.0f - weight);
				break;
			case BiomeMix::Joined:
				own[at] = biome.In >= 0 ? std::max(around, weight) : weight;
				break;
			}
			left[at] = own[at];
			for (size_t before = 0; before < at; ++before)
				left[before] *= 1.0f - numbers.Claim * own[at];
		}
		std::vector<float> out(style.Biomes.size(), 0.0f);
		for (size_t at = 0; at < where.size(); ++at)
			if (where[at] >= 0) out[at] = left[where[at]];
		return out;
	}

	std::array<float, SCATTER_TEXELS * 4> ScatterTexels(const ScatterStyle &style) {
		std::array<float, SCATTER_TEXELS * 4> out{};
		std::vector<int> where;
		const std::vector<PackedBiome> biomes = PackBiomes(style, where);
		struct PackedPlant {
			const PlantNumbers *Numbers;
			int In;
		};
		std::vector<PackedPlant> plants;
		for (const ScatterPlant &plant : style.Plants) {
			const int in = BiomeIndex(style, plant.In);
			if (plant.Numbers.Show < 0.5f || plant.Numbers.Density <= 0.0f || (in >= 0 && where[in] < 0))
				continue;
			if (plants.size() < MAXIMUM_SCATTER_PLANTS)
				plants.push_back({&plant.Numbers, in >= 0 ? where[in] : -1});
		}
		const auto height = [&](const PackedPlant &plant) {
			const float tall = plant.In >= 0 ? biomes[plant.In].Numbers.Tall : 1.0f;
			return std::min(plant.Numbers->Height * tall, 1.0f);
		};
		// The shader stops at the first that is lower than its slice.
		std::ranges::stable_sort(plants, std::greater{}, height);

		const auto put = [&out](size_t texel, float x, float y, float z, float w) {
			const float four[] = {x, y, z, w};
			std::ranges::copy(four, out.begin() + static_cast<ptrdiff_t>(texel * 4));
		};
		put(0, float(biomes.size()), float(plants.size()), style.Common.Layers, style.Common.Shade);
		// The corners of a cell: a number the shader's compiler must not know, see there.
		put(1, style.Common.Seed * 3.7f, 8.0f, 0.0f, 0.0f);
		for (size_t at = 0; at < biomes.size(); ++at) {
			const PackedBiome &biome = biomes[at];
			const BiomeNumbers &n = biome.Numbers;
			const size_t to = SCATTER_HEAD_TEXELS + at * SCATTER_BIOME_TEXELS;
			put(to, n.Noise, n.Size, n.Detail, n.Rough);
			put(to + 1, n.Warp, biome.Shift, biome.Threshold, biome.Soft);
			put(to + 2, n.Mix, n.Claim, n.Facing, float(biome.In));
			put(to + 3, n.Tint.R, n.Tint.G, n.Tint.B, 0.0f);
			put(to + 4, n.Ground.R, n.Ground.G, n.Ground.B, n.GroundAmount);
		}
		// The biomes that have a say in how much there is of one: those it lies in, and those
		// that claim ground from it with the ones they lie in. The shader asks no other.
		const auto needed = [&biomes](int in) {
			uint32_t bits = 0;
			const auto chain = [&](int at) {
				for (; at >= 0; at = biomes[at].In)
					bits |= 1u << at;
			};
			chain(in);
			for (size_t later = size_t(in + 1); in >= 0 && later < biomes.size(); ++later)
				if (biomes[later].Numbers.Claim > 0.0f) chain(int(later));
			return float(bits);
		};
		for (size_t at = 0; at < plants.size(); ++at) {
			PlantNumbers n = *plants[at].Numbers;
			const int in = plants[at].In;
			const float scale = in >= 0 ? biomes[in].Scale : 1.0f;
			if (in >= 0) {
				const BiomeNumbers &around = biomes[in].Numbers;
				n.Density *= around.Amount;
				for (core::Color3 *const colour : {&n.Root, &n.Tip, &n.Heart, &n.Stalk})
					*colour = {
						colour->R * around.Tint.R, colour->G * around.Tint.G, colour->B * around.Tint.B
					};
			}
			const size_t to = SCATTER_HEAD_TEXELS + MAXIMUM_SCATTER_BIOMES * SCATTER_BIOME_TEXELS +
							  at * SCATTER_PLANT_TEXELS;
			put(to, n.Kind, height(plants[at]), n.Spacing * scale, float(in));
			put(to + 1, n.Density, n.Gather, n.Scatter, n.Width);
			put(to + 2, n.Uneven, n.Lean, n.Count, n.Rows);
			put(to + 3, n.Leaf, n.Point, n.Cup, n.Stem);
			put(to + 4, n.Head, n.Spots, n.Vary, n.Picture);
			put(to + 5, n.Root.R, n.Root.G, n.Root.B, n.Shine);
			put(to + 6, n.Tip.R, n.Tip.G, n.Tip.B, needed(in));
			put(to + 7, n.Heart.R, n.Heart.G, n.Heart.B, 0.0f);
			put(to + 8, n.Stalk.R, n.Stalk.G, n.Stalk.B, 0.0f);
		}
		return out;
	}
}
