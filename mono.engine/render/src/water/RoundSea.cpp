// See RoundSea.hpp.

#include "RoundSea.hpp"

#include "../sky/PlanetClouds.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace engine::render {
	namespace {
		// How far from its anchor an eye may be, in metres and as a share of the ball. Past this a
		// float cannot tell ripples apart, or the pattern is squeezed at its side.
		constexpr double SEA_ANCHOR_METRES = 2048.0, SEA_ANCHOR_SHARE = 0.02;
		// The pattern starts over after so many metres.
		constexpr double SEA_PATTERN_METRES = 8192.0;
		// Metres from the eye from which on the water is found behind each pixel and not by the mesh,
		// and as a share of the ball.
		constexpr double SEA_MESH_METRES = 1500.0, SEA_MESH_SHARE = 0.15;
		// The foam of water nobody spoke for: more makes a crest one solid patch of white.
		constexpr float SEA_PLAIN_FOAM = 0.5f;
		// Metres under the level of a sea from which on its bed counts as open, in a trough too.
		constexpr double SEABED_LEAST = 2.0;
		// Metres that water in the ground goes down where nothing is known of it, for its foam.
		constexpr float SEA_DEEP = 400.0f;

		glm::dvec3 SeaPlaceOf(const scene::PlanetPlace &place) {
			return {place[0], place[1], place[2]};
		}
		scene::PlanetPlace SeaPlaceOf(const glm::dvec3 &place) {
			return {place.x, place.y, place.z};
		}

		core::CFrame SeaFrameOf(const RoundAnchor &anchor) {
			const auto vector = [](const glm::dvec3 &way) {
				return core::Vector3{float(way.x), float(way.y), float(way.z)};
			};
			return core::CFrame::FromMatrix(core::Vector3::Zero, vector(anchor.AxisX), vector(anchor.Up));
		}
	}

	void CarrySeaAnchor(RoundAnchor &anchor, const glm::dvec3 &up) {
		const glm::dvec3 axis = glm::cross(anchor.Up, up);
		const double cosine = glm::dot(anchor.Up, up);
		// Straight across the ball every way is as short, and X stays where it is.
		if (cosine > -0.999999)
			anchor.AxisX = anchor.AxisX * cosine + glm::cross(axis, anchor.AxisX) +
						   axis * (glm::dot(axis, anchor.AxisX) / (1.0 + cosine));
		anchor.Up = up;
		anchor.AxisX = glm::normalize(anchor.AxisX - up * glm::dot(anchor.AxisX, up));
		anchor.AxisZ = glm::cross(anchor.AxisX, up);
	}

	namespace {
		// `view` with all its places and ways in another frame.
		//
		// @param viewProjection What `view` was made of.
		WaterViewRow
		SeaViewFrom(const WaterViewRow &view, const glm::mat4 &viewProjection, const glm::dmat4 &toWorld) {
			const glm::dmat3 back = glm::transpose(glm::dmat3(toWorld));
			const glm::dvec3 zero(toWorld[3]);
			const auto turned = [&](const glm::vec4 &way) {
				return glm::vec4(glm::vec3(back * glm::dvec3(way)), way.w);
			};
			const auto placed = [&](const glm::vec4 &at) {
				return glm::vec4(glm::vec3(back * (glm::dvec3(at) - zero)), at.w);
			};
			WaterViewRow out = view;
			out.ViewProjection = PassClip::OfScene(viewProjection, toWorld);
			out.InverseViewProjection = PassUnclip::OfScene(viewProjection, toWorld);
			out.LightViewProjection = glm::mat4(glm::dmat4(view.LightViewProjection) * toWorld);
			out.Eye = placed(view.Eye);
			out.CameraDepth = turned(view.CameraDepth);
			out.CameraDepth.w =
				float(double(view.CameraDepth.w) + glm::dot(glm::dvec3(view.CameraDepth), zero));
			out.Sun = turned(view.Sun);
			for (int axis = 0; axis < 3; ++axis)
				out.World[size_t(axis)] = glm::vec4(glm::vec3(toWorld[axis]), 0.0f);
			for (glm::vec4 &lamp : out.LampPlace)
				lamp = placed(lamp);
			// `WaterShown` has the eye itself there.
			out.Paint = glm::vec4(0.0f, 0.0f, 0.0f, view.Paint.w);
			return out;
		}
	}

	glm::dvec2 RoundAnchor::To(const glm::dvec3 &up, double radius) const {
		const glm::dvec3 across = glm::cross(Up, up);
		const double sine = glm::length(across), angle = std::atan2(sine, glm::dot(Up, up));
		const glm::dvec2 aside{glm::dot(up, AxisX), glm::dot(up, AxisZ)};
		const double far = glm::length(aside);
		return far > 0.0 ? aside * (radius * angle / far) : glm::dvec2(0.0);
	}

	RoundAnchor RoundAnchor::For(const glm::dvec3 &up, double radius) const {
		const glm::dvec2 far = To(up, radius);
		if (glm::length(far) <= std::min(SEA_ANCHOR_METRES, SEA_ANCHOR_SHARE * radius)) return *this;
		RoundAnchor next = *this;
		CarrySeaAnchor(next, up);
		next.Pattern = Pattern + far;
		for (int side = 0; side < 2; ++side)
			next.Pattern[side] -= SEA_PATTERN_METRES * std::round(next.Pattern[side] / SEA_PATTERN_METRES);
		return next;
	}

	std::shared_ptr<RoundSeas> SyncRoundSeas(
		const std::shared_ptr<RoundSeas> &held,
		const std::shared_ptr<const water::RoundWater> &water,
		ecs::Store &store,
		double seconds
	) {
		if (water == nullptr || water->Balls.empty()) return nullptr;
		auto seas = std::make_shared<RoundSeas>();
		seas->Water = water;
		for (const water::RoundDress &dress : water->Dresses) {
			RoundLook look;
			look.Row = WaterLookOf(store, dress.Body, seconds, look.Net);
			if (store.Get<scene::WaterAppearance>(dress.Body) == nullptr)
				look.Row.Absorption.a = SEA_PLAIN_FOAM;
			look.Row.Axes = {1.0f, 0.0f, 0.0f, 1.0f};
			look.Row.Extent = {1.0f, 1.0f, 0.0f, float(WaterKind::Ocean)};
			const core::Vector3 &flow = dress.Settings.Flow;
			look.Row.Flow = {flow.X, flow.Y, flow.Z, float(dress.Waves.Count)};
			float speed = 0.0f;
			if (dress.Waving.Model == scene::WaterWaveModel::WindSea) {
				const float heading = glm::radians(dress.Waving.Direction);
				speed = std::clamp(dress.Waving.WindSpeed, 0.0f, 100.0f);
				look.Wind = glm::vec2{std::cos(heading), std::sin(heading)} * speed;
			}
			look.Row.Grid.w = WhiteCrestsFrom(dress.Waves, speed);
			seas->Looks.push_back(look);
		}
		if (scene::HasSmoothTerrain(store))
			seas->GroundCell = 1.0f / (float(scene::TERRAIN_CHUNK_CELLS) *
									   std::max(scene::SmoothTerrainSettings(store).Detail, 1.0f));
		if (held != nullptr) seas->Anchors = held->Anchors;
		seas->Anchors.resize(water->Balls.size());
		return seas;
	}

	bool SameRoundSeas(const RoundSeas *a, const RoundSeas *b) {
		if (a == nullptr || b == nullptr) return a == b;
		const water::RoundWater &one = *a->Water, &other = *b->Water;
		if (a->GroundCell != b->GroundCell || a->Looks.size() != b->Looks.size() ||
			one.Balls.size() != other.Balls.size())
			return false;
		for (size_t index = 0; index < a->Looks.size(); ++index)
			if (std::memcmp(&a->Looks[index].Row, &b->Looks[index].Row, sizeof(WaterBodyRow)) != 0 ||
				a->Looks[index].Net != b->Looks[index].Net || a->Looks[index].Wind != b->Looks[index].Wind ||
				one.Dresses[index].Waves.Reach != other.Dresses[index].Waves.Reach)
				return false;
		return std::ranges::equal(one.Balls, other.Balls, [](const auto &ball, const auto &next) {
			return ball.Middle == next.Middle && ball.Radius == next.Radius && ball.Sea == next.Sea &&
				   ball.HasSea == next.HasSea && ball.Land == next.Land;
		});
	}

	SeabedRows
	SeabedRowsOf(const RoundSeas *seas, const WaterViewRow &view, const glm::mat4 &viewProjection) {
		SeabedRows rows;
		if (seas == nullptr || seas->Water == nullptr || seas->Water->Balls.empty()) return rows;
		const water::RoundWater::Ball &ball =
			seas->Water->Nearest(core::Vector3{view.Eye.x, view.Eye.y, view.Eye.z});
		if (!ball.HasSea) return rows;
		const glm::dvec3 from = glm::dvec3(view.Eye) - SeaPlaceOf(ball.Middle);
		const double away = glm::length(from), over = away - ball.Radius - ball.Sea;
		const double reach = seas->Water->Dresses[ball.SeaDress].Waves.Reach;
		// From under the waves the surface mirrors the bed.
		if (!(over > reach)) return rows;
		// Clip x, y and w of a way to look, which a place far from the zero of the world has no part in.
		const glm::dmat4 clip = glm::transpose(glm::dmat4(viewProjection));
		const glm::dmat3 looks = glm::inverse(
			glm::transpose(glm::dmat3(glm::dvec3(clip[0]), glm::dvec3(clip[1]), glm::dvec3(clip[3])))
		);
		const auto towards = [&](double x, double y) {
			const glm::dvec3 way = looks * glm::dvec3(x, y, 1.0);
			return way / glm::dot(way, glm::dvec3(view.CameraDepth));
		};
		const glm::dvec3 corner = towards(-1.0, 1.0);
		rows.Corner = glm::vec4(glm::vec3(corner), float(away));
		rows.Across = glm::vec4(glm::vec3(towards(1.0, 1.0) - corner), 0.0f);
		rows.Down = glm::vec4(glm::vec3(towards(-1.0, -1.0) - corner), 0.0f);
		rows.Eye = glm::vec4(glm::vec3(from / away), float(over + reach + SEABED_LEAST));
		return rows;
	}

	std::optional<RoundSeaView> RoundSeaViewOf(
		RoundSeas &seas,
		const WaterViewRow &view,
		const glm::mat4 &viewProjection,
		const core::Vector3 &eye,
		const PlaceRows &place
	) {
		if (seas.Water == nullptr || seas.Water->Balls.empty()) return std::nullopt;
		const water::RoundWater::Ball &ball = seas.Water->Nearest(eye);
		RoundSeaView out;
		out.Ball = size_t(&ball - seas.Water->Balls.data());
		const glm::dvec3 from = glm::dvec3(eye.X, eye.Y, eye.Z) - SeaPlaceOf(ball.Middle);
		const double away = glm::length(from);
		if (!(away > 1.0)) return std::nullopt;
		out.Up = from / away;
		out.Altitude = away - ball.Radius;
		RoundAnchor &anchor = seas.Anchors[out.Ball];
		anchor = anchor.For(out.Up, ball.Radius);
		out.Eye = anchor.To(out.Up, ball.Radius);

		const glm::dmat3 axes{anchor.AxisX, anchor.Up, anchor.AxisZ}, back = glm::transpose(axes);
		const glm::dvec3 zero = SeaPlaceOf(ball.Middle) + anchor.Up * ball.Radius;
		out.ToWorld = glm::dmat4(axes);
		out.ToWorld[3] = glm::dvec4(zero, 1.0);
		const auto turned = [&](const glm::vec4 &way) {
			return glm::vec4(glm::vec3(back * glm::dvec3(way)), way.w);
		};
		const auto placed = [&](const glm::vec4 &at) {
			return glm::vec4(glm::vec3(back * (glm::dvec3(at) - zero)), at.w);
		};

		out.Matrix = glm::mat4(glm::dmat4(viewProjection) * out.ToWorld);
		out.View = SeaViewFrom(view, viewProjection, out.ToWorld);

		out.Rows.Ball = {float(ball.Radius), 0.0f, float(anchor.Pattern.x), float(anchor.Pattern.y)};
		out.Rows.Eye = glm::vec4(glm::vec3(back * out.Up), 0.0f);
		out.Rows.Place = place;
		out.Rows.Place.Head[0] = turned(place.Head[0]);
		out.Rows.Place.Head[1] = placed(place.Head[1]);
		out.Rows.Place.Head[7] = turned(place.Head[7]);
		return out;
	}

	bool ShadeRoundSea(RoundSeaView &view, const WeatherShadowLightingUniforms &clouds) {
		if (!(clouds.Controls.w < 0.0f)) return false;
		glm::dvec3 right, over;
		PlanetSunAxes(glm::vec3(clouds.ToSun), right, over);
		const glm::dmat3 back = glm::transpose(glm::dmat3(view.ToWorld));
		view.Rows.CloudRegions = clouds.Regions;
		view.Rows.CloudControls = clouds.Controls;
		view.Rows.CloudRight = glm::vec4(glm::vec3(back * right), 0.0f);
		view.Rows.CloudOver = glm::vec4(glm::vec3(back * over), 0.0f);
		view.Rows.CloudMiddle = glm::vec4(
			glm::vec3(back * (glm::dvec3(clouds.Receiver) - glm::dvec3(view.ToWorld[3]))), clouds.Receiver.w
		);
		view.View.Sun.w = 0.0f;
		return true;
	}

	std::optional<RoundLens> RoundLensOf(
		const RoundSeas &seas,
		const WaterViewRow &view,
		const glm::mat4 &viewProjection,
		const core::Vector3 &eye,
		float reach
	) {
		if (seas.Water == nullptr || seas.Water->Balls.empty()) return std::nullopt;
		const water::LevelWater level = seas.Water->LevelAt(eye);
		const auto water = level.Field.At(core::Vector3::Zero);
		if (!water || water->Height < -reach) return std::nullopt;
		const water::RoundWater::Ball &ball = seas.Water->Nearest(eye);
		const RoundAnchor &anchor = seas.Anchors[size_t(&ball - seas.Water->Balls.data())];
		const water::CompiledWater &body = level.Field.Bodies.front();
		const glm::dvec3 up = glm::normalize(glm::dvec3(eye.X, eye.Y, eye.Z) - SeaPlaceOf(ball.Middle));
		RoundAnchor here = anchor;
		CarrySeaAnchor(here, up);
		// The pattern of the net of light lies still while the eye goes through it.
		const glm::dvec2 rest = anchor.Pattern + anchor.To(up, ball.Radius);

		RoundLens lens;
		lens.RestHeight = body.SurfaceY;
		glm::dmat4 toWorld(glm::dmat3(here.AxisX, here.Up, here.AxisZ));
		toWorld[3] =
			glm::dvec4(glm::dvec3(eye.X, eye.Y, eye.Z) - here.AxisX * rest.x - here.AxisZ * rest.y, 1.0);
		lens.View = SeaViewFrom(view, viewProjection, toWorld);
		const RoundLook &look = seas.Looks[level.Dress];
		lens.Net = look.Net;
		lens.Row = look.Row;
		lens.Row.Place = {0.0f, body.SurfaceY, 0.0f, body.Settings.Size.Y};

		water::WaveSet waves = water::RoundWavesAt(
			seas.Water->Dresses[level.Dress].Waves, ball.Radius, SeaPlaceOf(up), SeaFrameOf(here)
		);
		for (int32_t index = 0; index < waves.Count; ++index) {
			water::Wave &wave = waves.Waves[size_t(index)];
			// As high as the ones that lift what floats here, which a shore calms.
			wave.Amplitude = body.Waves.Waves[size_t(index)].Amplitude;
			const double along = double(wave.DirectionX) * rest.x + double(wave.DirectionZ) * rest.y;
			wave.Phase = float(
				std::remainder(double(wave.Phase) - double(wave.WaveNumber) * along, 2.0 * std::numbers::pi)
			);
		}
		lens.Waves = PackWaves(waves);
		return lens;
	}

	void AddSilt(WaterBodyRow &row, float silt) {
		// Those of `river-silt.glsl`.
		constexpr glm::vec3 SOME{0.055f, 0.072f, 0.034f}, MUCH{0.115f, 0.095f, 0.052f},
			TAKES{0.25f, 0.45f, 1.1f};
		const glm::vec3 clear = glm::mix(glm::vec3(row.Colour), SOME, glm::smoothstep(0.0f, 0.4f, silt));
		row.Colour = {
			glm::mix(clear, MUCH, glm::smoothstep(0.4f, 1.0f, silt)),
			row.Colour.a * glm::mix(0.4f, 1.0f, glm::smoothstep(0.0f, 0.3f, silt)) +
				silt * (0.35f + 2.4f * silt)
		};
		row.Absorption += glm::vec4(TAKES * silt, 0.0f);
		row.Drying.w *= 1.0f - glm::smoothstep(0.08f, 0.35f, silt);
	}

	void AddSiltWithin(WaterBodyRow &row, float silt, float shown, float down) {
		if (!(shown > 0.0f)) return;
		const WaterBodyRow clear = row;
		AddSilt(row, silt);
		const float more = std::max(row.Colour.a - clear.Colour.a, 0.0f);
		// `water-underwater.frag` lifts what clear water sends back by three, which would make mud glow: from
		// above it sends back no more than its colour.
		const float lifted = glm::mix(1.0f, 1.0f / 3.0f, glm::smoothstep(0.0f, 0.4f, silt));
		row.Colour *= glm::vec4(glm::vec3(lifted * std::exp(-0.12f * more * std::max(down, 0.0f))), 1.0f);
		row.Colour = glm::mix(clear.Colour, row.Colour, shown);
		row.Absorption = glm::mix(clear.Absorption, row.Absorption, shown);
		row.Drying.w = glm::mix(clear.Drying.w, row.Drying.w, shown);
	}

	WaterWakes
	RoundWakesOf(const RoundSeas &seas, const RoundSeaView &view, const WaterWakes &wakes, uint32_t count) {
		return WakesFrom(seas.Water->Balls[view.Ball], seas.Anchors[view.Ball], wakes, count);
	}

	WaterWakes WakesFrom(
		const water::RoundWater::Ball &ball,
		const RoundAnchor &anchor,
		const WaterWakes &wakes,
		uint32_t count
	) {
		WaterWakes out = wakes;
		for (uint32_t index = 0; index < count; ++index) {
			WaterWake &wake = out[index];
			const auto laid = [&](const glm::vec4 &place) {
				const glm::dvec3 from = glm::dvec3(place) - SeaPlaceOf(ball.Middle);
				const glm::dvec2 at = anchor.Pattern + anchor.To(glm::normalize(from), ball.Radius);
				return glm::vec4(float(at.x), float(glm::length(from) - ball.Radius), float(at.y), place.w);
			};
			wake.Place = laid(wake.Place);
			for (size_t mark = 0; mark < static_cast<size_t>(wake.Motion.y); ++mark)
				wake.Marks[mark] = laid(wake.Marks[mark]);
		}
		return out;
	}

	glm::vec4 RoundWindOf(const RoundSeas &seas, const RoundSeaView &view, size_t dress) {
		const glm::vec2 &wind = seas.Looks[dress].Wind;
		const float speed = glm::length(wind);
		if (!(speed > 0.0f)) return glm::vec4(0.0f);
		const RoundAnchor &anchor = seas.Anchors[view.Ball];
		water::Wave blows;
		blows.DirectionX = wind.x / speed;
		blows.DirectionZ = wind.y / speed;
		blows.WaveNumber = 1.0f;
		const water::RoundWave here = water::RoundWaveAt(
			blows, seas.Water->Balls[view.Ball].Radius, SeaPlaceOf(anchor.Up), SeaFrameOf(anchor)
		);
		return {here.AxisX, here.Sine, here.AxisZ, speed};
	}

	namespace {
		// A surface of one level with the waves of `dress` as they are at the anchor, and a grid laid
		// over it.
		//
		// @param centre Metres along the ground from the anchor to what the grid is finest at.
		// @param reach How far from there the grid goes.
		RoundSurface SeaSurfaceOf(
			const RoundSeas &seas,
			const RoundSeaView &view,
			size_t dressed,
			double level,
			const glm::dvec2 &middle,
			double finest,
			double reach,
			size_t grid
		) {
			const water::RoundWater::Ball &ball = seas.Water->Balls[view.Ball];
			const water::RoundDress &dress = seas.Water->Dresses[dressed];
			const RoundLook &look = seas.Looks[dressed];
			const RoundAnchor &anchor = seas.Anchors[view.Ball];
			RoundSurface out;
			out.Net = look.Net;
			out.Rows = view.Rows;
			out.Rows.Ball.y = float(level);
			const double over = view.Altitude - level;
			out.Rows.Eye.w = float(over);

			const core::CFrame frame = SeaFrameOf(anchor);
			const scene::PlanetPlace up = SeaPlaceOf(anchor.Up);
			for (int32_t index = 0; index < dress.Waves.Count; ++index) {
				const water::Wave &wave = dress.Waves.Waves[size_t(index)];
				const water::RoundWave here =
					water::RoundWaveAt(wave, ball.Radius, up, frame, water::RoundWaveRise(index));
				out.Rows.Waves[size_t(index)] = {
					{here.AxisX, here.AxisZ, wave.WaveNumber, wave.Amplitude},
					{wave.Sharpness, wave.AngularFrequency, here.Phase, here.Sine}
				};
			}
			out.Rows.Wind = RoundWindOf(seas, view, dressed);
			// Under water the mesh is all there is, for the ball is seen from inside.
			const double mesh = over > 0.0 ? std::min(SEA_MESH_METRES, SEA_MESH_SHARE * ball.Radius) : 1.0e9;
			out.Rows.Reach = {float(mesh), float(reach), 0.0f, seas.GroundCell};

			out.Row = look.Row;
			out.Row.Place = {0.0f, float(level), 0.0f, SEA_DEEP};
			out.Grid = grid;
			const float side = float(WATER_GRID_SIDES[grid]);
			// In halves, as `PlaceWaterGrid` has it, so that a rising eye does not slide the surface.
			const double spacing = std::exp2(std::round(std::log2(finest)));
			const glm::dvec2 centre = glm::round((anchor.Pattern + middle) / spacing) * spacing;
			const glm::vec2 stretch = WaterStretch(float(spacing), side, float(reach));
			out.Row.Grid = {float(centre.x), float(centre.y), side, look.Row.Grid.w};
			out.Row.Stretch = {stretch.x, stretch.y, stretch.x, stretch.y};
			return out;
		}

		// How far along the ground an eye `over` metres high sees water that stands up to `waves`.
		double SeaHorizonOf(double shell, double over, double waves) {
			const double high = std::max(over, 0.0) + 2.0 * waves + 1.0;
			return shell * std::acos(std::clamp(shell / (shell + high), -1.0, 1.0));
		}

		// Metres between the vertices under an eye so high: finer is not seen.
		double SeaFinestOf(double over, double radius) {
			return std::clamp(std::abs(over) * 0.04, 0.125, std::max(0.02 * radius, 0.125));
		}
	}

	std::optional<RoundSurface> RoundSeaOf(const RoundSeas &seas, const RoundSeaView &view) {
		const water::RoundWater::Ball &ball = seas.Water->Balls[view.Ball];
		if (!ball.HasSea) return std::nullopt;
		// The bed of a lake may lie lower than the sea, and there is none of that in it.
		const scene::PlanetLake lake = ball.LakeOver(SeaPlaceOf(view.Up), view.Altitude);
		if (lake.Share > 0.0) return std::nullopt;
		const double over = view.Altitude - ball.Sea;
		const double horizon = SeaHorizonOf(
			ball.Radius + ball.Sea, over, double(seas.Water->Dresses[ball.SeaDress].Waves.Reach)
		);
		return SeaSurfaceOf(
			seas,
			view,
			ball.SeaDress,
			ball.Sea,
			view.Eye,
			SeaFinestOf(over, ball.Radius),
			std::min(1.05 * horizon + 32.0, 1.5 * ball.Radius),
			over < 2000.0 ? 3 : 2
		);
	}

	std::vector<RoundSurface>
	RoundLakesOf(const RoundSeas &seas, const RoundSeaView &view, std::span<const water::RoundLake> lakes) {
		// Pixels a lake has to be wide to be worth a draw.
		constexpr double LEAST_PIXELS = 4.0;
		const water::RoundWater::Ball &ball = seas.Water->Balls[view.Ball];
		const RoundAnchor &anchor = seas.Anchors[view.Ball];
		const double waves = double(seas.Water->Dresses[ball.LakeDress].Waves.Reach);
		struct Seen {
			uint32_t Lake = 0;
			double Pixels = 0.0, Far = 0.0;
		};
		std::vector<Seen> found;
		const double pixel = std::max(double(view.View.Images.z), 1.0e-6);
		// What is nearer than the horizon of the lowest ground: the least cosine to ask the rest of.
		const double low = ball.Radius - 2.0e4,
					 sees = SeaHorizonOf(low, ball.Radius + view.Altitude - low, 0.0) / low;
		const graph::Frustum sides = graph::Frustum::FromViewProjection(view.Matrix);
		for (uint32_t index = 0; index < lakes.size(); ++index) {
			const water::RoundLake &lake = lakes[index];
			const double wide = lake.Reach * ball.Radius;
			if (ball.HasSea && lake.Level <= ball.Sea) continue;
			// The largest come first, and none of the rest is wide enough from this high.
			if (2.0 * wide < LEAST_PIXELS * pixel * std::max(view.Altitude - ball.Highest, 0.0)) break;
			const double cosine = std::clamp(glm::dot(SeaPlaceOf(lake.Middle), view.Up), -1.0, 1.0);
			if (cosine < 0.0 && lake.Reach < 0.5) continue;
			const double far = std::acos(cosine) * ball.Radius;
			const double over = view.Altitude - lake.Level;
			if (far - 1.6 * wide >
				std::min(sees * ball.Radius, SeaHorizonOf(ball.Radius + lake.Level, over, waves)))
				continue;
			const double beside = std::max(far - wide, 0.0);
			const double pixels = 2.0 * wide / (pixel * std::max(std::hypot(beside, over), 1.0));
			if (pixels < LEAST_PIXELS) continue;
			const glm::dvec3 way = SeaPlaceOf(lake.Middle) * (ball.Radius + lake.Level);
			const glm::dvec3 from = way - anchor.Up * ball.Radius;
			const core::Vector3 at{
				float(glm::dot(from, anchor.AxisX)),
				float(glm::dot(from, anchor.Up)),
				float(glm::dot(from, anchor.AxisZ))
			};
			const float half = float(1.1 * wide + waves);
			if (!sides.Intersects(
					core::AABB{at - core::Vector3{half, half, half}, at + core::Vector3{half, half, half}}
				))
				continue;
			found.push_back({index, pixels, far});
		}
		std::ranges::sort(found, [](const Seen &a, const Seen &b) {
			return a.Pixels != b.Pixels ? a.Pixels > b.Pixels : a.Lake < b.Lake;
		});
		if (found.size() > MOST_ROUND_LAKES) found.resize(MOST_ROUND_LAKES);

		std::vector<RoundSurface> out;
		for (const Seen &seen : found) {
			const water::RoundLake &lake = lakes[seen.Lake];
			const double wide = std::asin(std::min(lake.Reach, 1.0)) * ball.Radius;
			const double over = view.Altitude - lake.Level;
			// Under the eye where that is over the lake, else at the shore before it.
			const glm::dvec2 middle = anchor.To(SeaPlaceOf(lake.Middle), ball.Radius);
			const glm::dvec2 off = middle - view.Eye;
			const double away = glm::length(off);
			const double steps = std::max(away - wide, 0.0);
			const glm::dvec2 centre = away > 0.0 ? view.Eye + off * (steps / away) : view.Eye;
			const double horizon = SeaHorizonOf(ball.Radius + lake.Level, over, waves);
			// Far from the anchor the pattern is drawn out sideways, by up to half a turn's worth.
			const double angle = std::min(glm::length(middle) / ball.Radius, 1.5);
			const double drawn = angle > 1.0e-3 ? angle / std::sin(angle) : 1.0;
			const double reach =
				std::min((away - steps + wide) * drawn, 1.05 * std::max(horizon, wide) + 32.0);
			const size_t grid = seen.Pixels > 1000.0  ? 3
								: seen.Pixels > 200.0 ? 2
								: seen.Pixels > 40.0  ? 1
													  : 0;
			const double finest = SeaFinestOf(std::hypot(over, steps), ball.Radius);
			RoundSurface surface =
				SeaSurfaceOf(seas, view, ball.LakeDress, lake.Level, centre, finest, reach, grid);
			surface.Lake = seen.Lake;
			surface.Rows.Reach.z = 1.0f;
			const water::LakeAxes axes = water::AxesOf(lake);
			const auto turned = [&](const scene::PlanetPlace &way) {
				const glm::dvec3 to = SeaPlaceOf(way);
				return glm::vec4(
					glm::dvec4(
						glm::dot(to, anchor.AxisX),
						glm::dot(to, anchor.Up),
						glm::dot(to, anchor.AxisZ),
						1.0 / lake.Reach
					)
				);
			};
			surface.Rows.LakeX = turned(axes.X);
			surface.Rows.LakeZ = turned(axes.Z);
			out.push_back(std::move(surface));
		}
		return out;
	}
}
