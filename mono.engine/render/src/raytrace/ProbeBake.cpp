#include "raytrace/PathTracer.hpp"
#include "raytrace/TraceInputs.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/raytrace/ProbeBake.hpp>
#include <engine/render/raytrace/ProbePicture.hpp>
#include <engine/render/raytrace/ReflectionPicture.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <SDL3/SDL_timer.h>
#include <glm/geometric.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <unordered_map>

namespace engine::render {
	namespace {
		constexpr uint32_t SIDE = ProbePicture::SIDE, TILE = ProbePicture::TILE, WAYS = SIDE * SIDE;

		// Metres past which a reflection probe takes a thing for sky.
		constexpr float REFLECTED_DISTANCE = 4000.0f;
		// Paths of a reflection probe for each one of a light probe.
		constexpr uint32_t REFLECTED_SAMPLES = 4;
		// Ways looked at for each texel of a blurred copy.
		constexpr uint32_t BLUR_SAMPLES = 128;
		// What a way that met something, and one that met the back of it, has in blue. As `PROBE_BACK`
		// of path-trace.comp.
		constexpr uint32_t BACK = 1024;
		// Milliseconds one call should take.
		constexpr double MOST_WAIT = 30.0;
		constexpr uint32_t MOST_RESTARTS = 16;
		// The square of this is the largest whole square a half float holds.
		constexpr float MOST_DISTANCE = 250.0f;
		// A probe that sees the backs of more things than this is inside of one.
		constexpr float MOST_BACKS = 0.25f;
		// The brightest a half float holds, with room for a filter.
		constexpr float MOST_LIGHT = 60000.0f;

		// A place on the unit square as a direction. As `FromProbe` of path-trace.comp.
		glm::vec3 WayAt(glm::vec2 square, float &spread) {
			const glm::vec2 at = square * 2.0f - 1.0f;
			glm::vec3 way(at.x, 1.0f - std::fabs(at.x) - std::fabs(at.y), at.y);
			if (way.y < 0.0f) {
				const glm::vec2 folded(1.0f - std::fabs(at.y), 1.0f - std::fabs(at.x));
				way.x = std::copysign(folded.x, at.x);
				way.z = std::copysign(folded.y, at.y);
			}
			const float length = glm::length(way);
			// The solid angle a piece of the square covers.
			spread = 1.0f / (length * length * length);
			return way / length;
		}

		// How much the light of each way counts on a surface that faces another. A row adds up to
		// one, so even light of 1 gives 1: the light that falls on it over pi.
		using Shares = std::array<std::array<float, WAYS>, WAYS>;
		const Shares &WayShares() {
			static const Shares shares = [] {
				constexpr uint32_t FINE = 8;
				Shares made{};
				for (uint32_t facing = 0; facing < WAYS; ++facing) {
					float spread;
					const glm::vec3 normal = WayAt(
						(glm::vec2(float(facing % SIDE), float(facing / SIDE)) + 0.5f) / float(SIDE), spread
					);
					float sum = 0.0f;
					for (uint32_t way = 0; way < WAYS; ++way) {
						for (uint32_t part = 0; part < FINE * FINE; ++part) {
							const glm::vec2 within =
								(glm::vec2(float(part % FINE), float(part / FINE)) + 0.5f) / float(FINE);
							const glm::vec3 from = WayAt(
								(glm::vec2(float(way % SIDE), float(way / SIDE)) + within) / float(SIDE),
								spread
							);
							made[facing][way] += std::max(glm::dot(normal, from), 0.0f) * spread;
						}
						sum += made[facing][way];
					}
					for (float &share : made[facing])
						share /= sum;
				}
				return made;
			}();
			return shares;
		}

		// The way on a square of `side` whose light a texel of the square with a border holds. Past the
		// edge the ways go on from the mirrored place of the same edge.
		size_t WayUnder(uint32_t x, uint32_t y, uint32_t side) {
			uint32_t column = std::clamp(x, 1u, side) - 1, row = std::clamp(y, 1u, side) - 1;
			if (y == 0 || y == side + 1) column = side - 1 - column;
			if (x == 0 || x == side + 1) row = side - 1 - row;
			return size_t(row) * side + column;
		}

		// Writes one square with a texel round it.
		void PutTile(
			assets::TextureData &picture,
			uint32_t left,
			uint32_t top,
			uint32_t side,
			std::span<const glm::vec4> tile
		) {
			for (uint32_t y = 0; y < side + 2; ++y)
				for (uint32_t x = 0; x < side + 2; ++x) {
					const uint64_t packed = glm::packHalf4x16(tile[WayUnder(x, y, side)]);
					std::memcpy(
						picture.Pixels.data() + (size_t(top + y) * picture.Width + left + x) * 8, &packed, 8
					);
				}
		}

		// A square of ways, and a way's place on it. The other way of `WayAt`.
		struct WaySquare {
			uint32_t Side = 0;
			std::vector<glm::vec4> Ways;

			glm::vec4 At(const glm::vec3 &way) const {
				const glm::vec3 flat = way / (std::fabs(way.x) + std::fabs(way.y) + std::fabs(way.z));
				glm::vec2 at(flat.x, flat.z);
				if (flat.y < 0.0f)
					at = {
						std::copysign(1.0f - std::fabs(flat.z), flat.x),
						std::copysign(1.0f - std::fabs(flat.x), flat.z)
					};
				// In texels of the square with its border.
				at = (at * 0.5f + 0.5f) * float(Side) + 0.5f;
				const uint32_t x = std::min(uint32_t(std::max(at.x, 0.0f)), Side),
							   y = std::min(uint32_t(std::max(at.y, 0.0f)), Side);
				const glm::vec2 between = at - glm::vec2(float(x), float(y));
				const auto read = [&](uint32_t across, uint32_t down) {
					return Ways[WayUnder(across, down, Side)];
				};
				return glm::mix(
					glm::mix(read(x, y), read(x + 1, y), between.x),
					glm::mix(read(x, y + 1), read(x + 1, y + 1), between.x),
					between.y
				);
			}

			WaySquare Half() const {
				WaySquare half{Side / 2, std::vector<glm::vec4>(size_t(Side / 2) * (Side / 2))};
				for (uint32_t y = 0; y < half.Side; ++y)
					for (uint32_t x = 0; x < half.Side; ++x) {
						const size_t from = size_t(y) * 2 * Side + size_t(x) * 2;
						half.Ways[size_t(y) * half.Side + x] =
							(Ways[from] + Ways[from + 1] + Ways[from + Side] + Ways[from + Side + 1]) * 0.25f;
					}
				return half;
			}
		};

		// What a surface of a roughness shows of a square when looked at from straight above, by ways
		// drawn as its GGX lobe has them. Each is read from a copy about as coarse as the ways are far
		// apart, after Krivanek and Colbert, "Real-time Shading with Filtered Importance Sampling",
		// EGSR 2008.
		std::vector<glm::vec4> Blurred(const std::vector<WaySquare> &sharp, uint32_t side, float roughness) {
			struct Way {
				glm::vec3 Towards;
				float Share, Copy;
			};
			constexpr float TURN = 6.2831853f;
			const float spread = roughness * roughness, squared = spread * spread;
			const float texel = 2.0f * TURN / float(sharp.front().Ways.size());
			std::vector<Way> ways;
			for (uint32_t index = 0; index < BLUR_SAMPLES; ++index) {
				uint32_t reversed = index;
				reversed = (reversed << 16) | (reversed >> 16);
				reversed = ((reversed & 0x00FF00FFu) << 8) | ((reversed & 0xFF00FF00u) >> 8);
				reversed = ((reversed & 0x0F0F0F0Fu) << 4) | ((reversed & 0xF0F0F0F0u) >> 4);
				reversed = ((reversed & 0x33333333u) << 2) | ((reversed & 0xCCCCCCCCu) >> 2);
				reversed = ((reversed & 0x55555555u) << 1) | ((reversed & 0xAAAAAAAAu) >> 1);
				const float along = (float(index) + 0.5f) / float(BLUR_SAMPLES),
							height = (float(reversed >> 8) + 0.5f) / 16777216.0f;
				const float cosine = std::sqrt((1.0f - height) / (1.0f + (squared - 1.0f) * height));
				const float sine = std::sqrt(std::max(1.0f - cosine * cosine, 0.0f));
				// Mirrored at the half way, which leaves it twice as far from the middle.
				const glm::vec3 towards(
					2.0f * cosine * sine * std::cos(TURN * along),
					2.0f * cosine * sine * std::sin(TURN * along),
					2.0f * cosine * cosine - 1.0f
				);
				if (towards.z <= 0.0f) continue;
				const float narrow = cosine * cosine * (squared - 1.0f) + 1.0f;
				const float density = squared / (0.5f * TURN * narrow * narrow) * 0.25f;
				const float covers = 1.0f / (float(BLUR_SAMPLES) * std::max(density, 1e-6f));
				ways.push_back({towards, towards.z, std::max(0.5f * std::log2(covers / texel) + 1.0f, 0.0f)});
			}
			std::vector<glm::vec4> made(size_t(side) * side);
			for (size_t place = 0; place < made.size(); ++place) {
				float unused;
				const glm::vec3 up =
					WayAt((glm::vec2(float(place % side), float(place / side)) + 0.5f) / float(side), unused);
				const glm::vec3 across = glm::normalize(
					glm::cross(std::fabs(up.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0), up)
				);
				const glm::vec3 along = glm::cross(up, across);
				glm::vec4 sum(0.0f);
				float shares = 0.0f;
				for (const Way &way : ways) {
					const auto copy = std::min(size_t(way.Copy + 0.5f), sharp.size() - 1);
					sum +=
						sharp[copy].At(across * way.Towards.x + along * way.Towards.y + up * way.Towards.z) *
						way.Share;
					shares += way.Share;
				}
				made[place] = sum / shares;
			}
			return made;
		}
	}

	ProbeBake::ProbeBake(
		const core::CFrame &frame, const scene::LightProbes &probes, ProbeBakeSettings settings
	)
		: Frame(frame), Grid(scene::ProbeGridOf(probes.Size, probes.Spacing)), Settings(settings) {
		Settings.Samples = std::clamp(Settings.Samples, 1u, MAXIMUM_REFERENCE_SAMPLES);
		// Past the farthest corner of the cells it stands at, a probe is not asked how far it sees.
		Farthest = std::min(1.5f * Grid.Spacing.Magnitude(), MOST_DISTANCE);
	}

	ProbeBake::ProbeBake(
		const core::CFrame &frame, const scene::ReflectionProbe &probe, ProbeBakeSettings settings
	)
		: Frame(frame.PointToWorldSpace(probe.Offset), frame.Rotation()), Settings(settings),
		  Farthest(REFLECTED_DISTANCE), Side(scene::ReflectionResolution(probe.Resolution)), Reflects(true) {
		Settings.Samples = std::clamp(Settings.Samples, 1u, MAXIMUM_REFERENCE_SAMPLES / REFLECTED_SAMPLES) *
						   REFLECTED_SAMPLES;
		// The edge of a window is to be as fine in what is there as in its light.
		DistanceSamples = std::min(Settings.Samples, 256u);
	}

	float ProbeBake::Progress() const {
		if (State == ProbeBakePhase::Done) return 1.0f;
		const uint32_t before = Distances.empty() ? 0 : DistanceSamples;
		return float(before + Traced) / float(DistanceSamples + Settings.Samples);
	}

	ProbeBakePhase ProbeBake::Advance(Renderer &renderer, const View &view) {
		if (State != ProbeBakePhase::Working) return State;
		ENGINE_PROFILE_CAT("light probe bake", core::ProfileCategory::Render);
		ENGINE_DELTA("render.raytrace.probes.bake");
		const bool light = !Distances.empty();
		const ProbePicture picture = ProbePictureOf(Grid.Total());
		ProbeRays rays;
		rays.First = Frame.PointToWorldSpace(Grid.PlaceOf(0));
		rays.Across = Frame.VectorToWorldSpace({Grid.Spacing.X, 0, 0});
		rays.Up = Frame.VectorToWorldSpace({0, Grid.Spacing.Y, 0});
		rays.Along = Frame.VectorToWorldSpace({0, 0, Grid.Spacing.Z});
		rays.Counts = Grid.Counts;
		rays.Row = picture.Across;
		rays.Side = Side;
		rays.Farthest = light ? 0.0f : Farthest;
		rays.SkyBeyond = Reflects ? Farthest : 0.0f;
		ReferenceSettings settings;
		settings.Bounces = light ? Settings.Bounces : 0;
		settings.Seed = Settings.Seed;
		const uint32_t wanted = light ? Settings.Samples : DistanceSamples;
		std::vector<float> found;
		const uint64_t from = SDL_GetTicksNS();
		if (!TraceProbes(renderer, view, rays, std::min(Step, wanted - Traced), found, settings)) {
			State = ProbeBakePhase::Failed;
			return State;
		}
		const double took = double(SDL_GetTicksNS() - from) / 1e6;
		const uint32_t samples = ReferenceSamples(renderer);
		// The count falls back when something the picture depends on changed.
		if (samples < Traced && ++Restarts > MOST_RESTARTS) {
			ENGINE_WARN("light probe bake gave up: the world changed {} times under it", Restarts);
			State = ProbeBakePhase::Failed;
			return State;
		}
		Traced = std::min(samples, wanted);
		if (took < MOST_WAIT * 0.5)
			Step = std::min(Step * 2, 1024u);
		else if (took > MOST_WAIT * 1.5)
			Step = std::max(Step / 2, 1u);
		if (Traced < wanted) return State;
		if (!light) {
			Distances = std::move(found);
			Traced = 0;
			Step = 1;
			return State;
		}
		if (Reflects) {
			std::vector<float> met(size_t(Side) * Side);
			double backs = 0.0;
			for (size_t way = 0; way < met.size(); ++way) {
				const auto seen = uint32_t(std::lround(Distances[way * 4 + 2] * float(DistanceSamples)));
				met[way] = float(seen % BACK) / float(DistanceSamples);
				backs += double(seen / BACK) / double(DistanceSamples);
			}
			BuriedProbes = backs / double(met.size()) > double(MOST_BACKS) ? 1 : 0;
			Baked = ReflectionPictureFrom(Side, found, met);
		} else {
			Baked = ProbePictureFrom(Grid.Total(), picture.Across, found, Distances, Farthest, BuriedProbes);
		}
		State = ProbeBakePhase::Done;
		return State;
	}

	void StillRows(
		const ecs::Store &store,
		core::Name world,
		std::span<const scene::DrawInstance> all,
		std::vector<scene::DrawInstance> &rows
	) {
		rows.clear();
		for (const scene::DrawInstance &row : all) {
			if (row.Rig != 0 || row.SkinCount != 0 || row.Variant != 0) continue;
			if (row.SourceWorld.IsValid() && row.SourceWorld != world) continue;
			const ecs::Entity entity(row.Source);
			if (store.Alive(entity) && store.Has<scene::Simulated>(entity)) continue;
			rows.push_back(row);
		}
	}

	namespace {
		uint64_t MixVector(uint64_t hash, const core::Vector3 &value, float last) {
			return MixTrace(hash, glm::vec4(value.X, value.Y, value.Z, last) + 0.0f);
		}

		// `light/<world>/<number>.atex` for what is baked of a view from a place, with `kind` a number of
		// how it is baked.
		std::string
		BakedContent(std::string_view world, const View &view, const core::CFrame &frame, uint64_t kind) {
			// Names are numbered anew each run, so their text counts.
			std::unordered_map<uint32_t, uint64_t> texts;
			const auto text = [&texts](core::Name name) {
				const auto [found, fresh] = texts.try_emplace(name.Id());
				if (fresh && name.IsValid())
					for (const char letter : name.Text())
						found->second = MixTrace(found->second, uint64_t(uint8_t(letter)));
				return found->second;
			};
			const auto mix = [](uint64_t hash, uint64_t value) { return MixTrace(hash, value); };
			const auto place = [&mix](uint64_t hash, const core::CFrame &at) {
				for (const core::Vector3 &part :
					 {at.Position, at.RightVector(), at.UpVector(), at.LookVector()})
					hash = MixTrace(hash, glm::vec4(part.X, part.Y, part.Z, 0.0f) + 0.0f);
				return hash;
			};
			const auto colour = [](uint64_t hash, const core::Color3 &value, float last) {
				return MixTrace(hash, glm::vec4(value.R, value.G, value.B, last));
			};
			// The rows come in any order, so they are added up.
			uint64_t rows = 0;
			for (const scene::DrawInstance &row : view.Instances) {
				uint64_t hash = place(mix(text(row.Mesh), text(row.Texture)), row.Frame);
				hash = mix(hash, text(row.Shader));
				hash = colour(hash, row.Tint, row.Transparency);
				rows += MixTrace(
					hash,
					glm::vec4(row.HalfExtent.X, row.HalfExtent.Y, row.HalfExtent.Z, row.EmissiveStrength)
				);
			}
			for (const SceneLight &light : view.Lights) {
				const uint64_t hash = colour(
					MixTrace(3, glm::vec4(light.Position.X, light.Position.Y, light.Position.Z, light.Range)),
					light.Colour,
					light.ConeCosine
				);
				rows +=
					MixTrace(hash, glm::vec4(light.Direction.X, light.Direction.Y, light.Direction.Z, 0.0f));
			}
			uint64_t hash = place(mix(1, rows), frame);
			hash = mix(hash, kind);
			const core::Vector3 &sun = view.Lighting.Direction;
			hash = MixTrace(hash, glm::vec4(sun.X, sun.Y, sun.Z, 0.0f));
			for (const core::Color3 &light :
				 {view.Lighting.Direct, view.Lighting.Ambient, view.Lighting.OutdoorAmbient})
				hash = colour(hash, light, 0.0f);
			std::string name = "light/";
			for (const char letter : world) {
				const bool plain = (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9');
				name += plain ? letter : letter >= 'A' && letter <= 'Z' ? char(letter - 'A' + 'a') : '-';
			}
			return std::format("{}/{:016x}.atex", name, hash);
		}
	}

	std::string LightProbeContent(
		std::string_view world, const View &view, const core::CFrame &frame, const scene::LightProbes &probes
	) {
		return BakedContent(world, view, frame, MixVector(1, probes.Size, probes.Spacing));
	}

	std::string ReflectionProbeContent(
		std::string_view world,
		const View &view,
		const core::CFrame &frame,
		const scene::ReflectionProbe &probe
	) {
		// Not by `Size`, which only a reader of the picture asks for.
		return BakedContent(
			world,
			view,
			frame,
			MixVector(2, probe.Offset, float(scene::ReflectionResolution(probe.Resolution)))
		);
	}

	assets::TextureData
	ReflectionPictureFrom(uint32_t side, const std::vector<float> &light, const std::vector<float> &met) {
		ENGINE_PROFILE_CAT("reflection probe picture", core::ProfileCategory::Render);
		std::vector<WaySquare> sharp{{side, std::vector<glm::vec4>(size_t(side) * side)}};
		for (size_t way = 0; way < sharp[0].Ways.size(); ++way)
			sharp[0].Ways[way] = glm::vec4(
				glm::min(
					glm::vec3(light[way * 4], light[way * 4 + 1], light[way * 4 + 2]), glm::vec3(MOST_LIGHT)
				),
				met[way]
			);
		while (sharp.back().Side > 8)
			sharp.push_back(sharp.back().Half());
		const ReflectionPicture layout = ReflectionPictureOf(side);
		assets::TextureData picture;
		picture.Format = assets::TextureFormat::RGBA16_FLOAT;
		picture.Width = layout.Width;
		picture.Height = layout.Height;
		picture.Pixels.assign(size_t(picture.Width) * picture.Height * 8, std::byte{0});
		PutTile(picture, 0, 0, side, sharp[0].Ways);
		for (uint32_t level = 1; level < layout.Levels; ++level)
			PutTile(
				picture,
				layout.LeftOf(level),
				layout.TopOf(level),
				layout.SideOf(level),
				Blurred(sharp, layout.SideOf(level), layout.RoughnessOf(level))
			);
		return picture;
	}

	assets::TextureData ProbePictureFrom(
		uint32_t probes,
		uint32_t row,
		const std::vector<float> &light,
		const std::vector<float> &distances,
		float farthest,
		uint32_t &buried
	) {
		const ProbePicture layout = ProbePictureOf(probes);
		assets::TextureData picture;
		picture.Format = assets::TextureFormat::RGBA16_FLOAT;
		picture.Width = layout.Width;
		picture.Height = layout.Height;
		picture.Pixels.assign(size_t(picture.Width) * picture.Height * 8, std::byte{0});
		buried = 0;
		const Shares &shares = WayShares();
		for (uint32_t probe = 0; probe < probes; ++probe) {
			std::array<glm::vec3, WAYS> given;
			std::array<glm::vec4, WAYS> falls, measured;
			float backs = 0.0f;
			for (uint32_t way = 0; way < WAYS; ++way) {
				const size_t pixel =
					(size_t(probe / row * SIDE + way / SIDE) * row * SIDE + probe % row * SIDE + way % SIDE) *
					4;
				given[way] = {light[pixel], light[pixel + 1], light[pixel + 2]};
				// The mean of the ways that met something. One that went by the edge of a wall would
				// make the wall seem further off, and the probe light what is behind it.
				const auto met =
					uint32_t(std::lround(distances[pixel + 2] * float(ProbePicture::DISTANCE_SAMPLES)));
				const float hits = float(met % BACK) / float(ProbePicture::DISTANCE_SAMPLES);
				measured[way] =
					hits > 0.0f ? glm::vec4(distances[pixel] / hits, distances[pixel + 1] / hits, 0.0f, 1.0f)
								: glm::vec4(farthest, farthest * farthest, 0.0f, 1.0f);
				backs += float(met / BACK) / float(ProbePicture::DISTANCE_SAMPLES * WAYS);
			}
			const bool inside = backs > MOST_BACKS;
			buried += inside ? 1 : 0;
			for (uint32_t facing = 0; facing < WAYS; ++facing) {
				glm::vec3 sum(0.0f);
				for (uint32_t way = 0; way < WAYS; ++way)
					sum += given[way] * shares[facing][way];
				falls[facing] = glm::vec4(glm::min(sum, glm::vec3(MOST_LIGHT)), inside ? 0.0f : 1.0f);
			}
			const uint32_t left = probe % layout.Across * TILE, top = probe / layout.Across * TILE;
			PutTile(picture, left, top, SIDE, falls);
			PutTile(picture, left, top + layout.Down * TILE, SIDE, measured);
		}
		return picture;
	}
}
