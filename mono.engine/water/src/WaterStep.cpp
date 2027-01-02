#include "WaterRegions.hpp"
#include "WaterWeather.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/BodyPush.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/water/Buoyancy.hpp>
#include <engine/water/RoundWater.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <unordered_map>

namespace engine::water {
	namespace {
		using core::Vector3;

		// A change of level worth writing, in metres.
		constexpr double LEVEL_STEP = 0.001;
		constexpr double MILLIMETRES_PER_HOUR = 1.0e-3 / 3600.0;
		// A sleeping body wakes when the surface over it has moved this far.
		constexpr float WAKE_RISE = 0.01f;
		// Water slower than this leaves a resting body asleep.
		constexpr float WAKE_SPEED = 0.05f;
		// A floater slower than this, in metres and radians a second, for this long
		// on still water sleeps. Physics lays down bodies that touch something, and
		// sooner, so the two never argue over one.
		//@{
		constexpr float STILL_SPEED = 0.01f;
		constexpr float STILL_SECONDS = 1.0f;
		//@}
		// A body that meets the surface slower than this makes no splash.
		constexpr float SPLASH_SPEED = 0.5f;
		// How long the foam of a splash is seen, and how fast its ring opens in metres a second.
		//@{
		constexpr double SPLASH_SECONDS = 1.2;
		constexpr float SPLASH_OPENS = 0.8f;
		//@}

		constexpr std::string_view STATE_COMPONENT = "water.State";

		// A part near water, with what one tick needs of it. Read before anything
		// is written, so rows never move under a reference.
		struct Candidate {
			ecs::Entity Part;
			core::CFrame Frame;
			scene::Collider Collider;
			Vector3 Velocity;
			Vector3 Spin;
			float VolumeScale = 1.0f;
			float DragScale = 1.0f;
			bool Moving = false;
		};

		// A part in the water of a round body: where its level frame stands, and who that water is of.
		struct Levelled {
			core::CFrame Frame;
			double Altitude = 0.0;
			bool Any = false;
		};

		// Lays a part in the water of a round body, in a level frame at its place.
		WetPart SubmergeRound(
			const RoundWater &round,
			const core::CFrame &frame,
			std::span<const FloatCell> cells,
			Levelled &levelled
		) {
			const LevelWater level = round.LevelAt(frame.Position);
			if (level.Field.Bodies.empty()) return {};
			levelled = {level.Frame, level.Altitude, true};
			return Submerge(level.Field, level.Frame.ToObjectSpace(frame), cells);
		}

		// A body as it is in a level frame. It is pushed with what it was.
		physics::MovingBody InFrame(const physics::MovingBody &body, const core::CFrame &frame) {
			physics::MovingBody local = body;
			local.Centre = frame.PointToObjectSpace(body.Centre);
			local.Linear = frame.VectorToObjectSpace(body.Linear);
			local.Angular = frame.VectorToObjectSpace(body.Angular);
			const Vector3 x = frame.RightVector(), y = frame.UpVector(), z = frame.ZVector();
			const Vector3 spinX = frame.VectorToObjectSpace(body.SpinFrom(x));
			const Vector3 spinY = frame.VectorToObjectSpace(body.SpinFrom(y));
			const Vector3 spinZ = frame.VectorToObjectSpace(body.SpinFrom(z));
			const std::array turned{spinX.X, spinY.Y, spinZ.Z, spinX.Y, spinX.Z, spinY.Z};
			std::ranges::copy(turned, local.InverseInertia);
			return local;
		}

		// What `Buoyancy` under a part asks for. False when it asks for nothing.
		bool ReadBuoyancy(const ecs::Store &store, Candidate &candidate) {
			bool floats = true;
			store.EachChild(candidate.Part, [&](ecs::Entity child) {
				const auto *settings = store.Get<scene::Buoyancy>(child);
				if (settings == nullptr) return;
				floats = settings->Enabled;
				candidate.VolumeScale = settings->VolumeScale;
				candidate.DragScale = settings->DragScale;
			});
			return floats && candidate.VolumeScale >= 0.0f && std::isfinite(candidate.VolumeScale) &&
				   candidate.DragScale >= 0.0f && std::isfinite(candidate.DragScale);
		}

		// A box round the part, wherever it is turned.
		core::AABB BoxOf(const Candidate &candidate) {
			const Vector3 &half = candidate.Collider.Extent;
			// A capsule is longer than its half height by its radius.
			const float reach = std::sqrt(half.X * half.X + half.Y * half.Y + half.Z * half.Z) + half.X;
			return core::AABB::FromCentre(candidate.Frame.Position, {reach, reach, reach});
		}

		void Gather(ecs::Store &store, const WaterField &field, std::vector<Candidate> &candidates) {
			candidates.clear();
			const auto take = [&](ecs::Entity entity,
								  const scene::Transform &placed,
								  const scene::Collider &collider,
								  const scene::Motion &motion,
								  bool moving) {
				Candidate candidate{
					.Part = entity,
					.Frame = placed.Frame,
					.Collider = collider,
					.Velocity = motion.Linear,
					.Spin = motion.Angular,
					.Moving = moving
				};
				if (field.Reaches(BoxOf(candidate)) && ReadBuoyancy(store, candidate))
					candidates.push_back(candidate);
			};
			store
				.Query<
					const scene::Transform,
					const scene::Collider,
					const scene::Motion,
					const scene::RigidBody>()
				.With<scene::Simulated>()
				.Without<scene::OutsideWorld, scene::Suspended>()
				.Each([&](ecs::Entity entity,
						  const scene::Transform &placed,
						  const scene::Collider &collider,
						  const scene::Motion &motion,
						  const scene::RigidBody &body) {
					take(entity, placed, collider, motion, body.Kind == scene::BodyKind::Dynamic);
				});
			std::ranges::sort(candidates, {}, [](const Candidate &candidate) { return candidate.Part.Id; });
		}

		// Wakes sleepers whose water moved from under them. Only the parts the last
		// step left wet are looked at, so sleepers elsewhere cost nothing.
		void WakeSleepers(ecs::Store &store, const WaterField &field, std::vector<WetBody> &wet) {
			std::vector<WetBody> asleep;
			for (WetBody &before : wet) {
				if (!store.Alive(before.Part) || store.Has<scene::Motion>(before.Part) ||
					!store.Has<scene::Simulated>(before.Part))
					continue;
				const scene::Transform *placed = store.Get<scene::Transform>(before.Part);
				if (placed == nullptr) continue;
				auto water = field.At(placed->Frame.Position);
				// The middle of a part may hang out under a box of water that holds its top.
				if (!water)
					water = field.At({placed->Frame.Position.X, before.SurfaceY, placed->Frame.Position.Z});
				const bool moved = !water || std::fabs(water->Height - before.SurfaceY) > WAKE_RISE ||
								   water->Velocity.Magnitude() > WAKE_SPEED;
				if (moved && physics::SetSleeping(store, before.Part, false)) continue;
				before.Impact = 0.0f;
				before.Velocity = {};
				asleep.push_back(before);
			}
			wet = std::move(asleep);
		}

		// Wakes what sleeps where the painted water has changed: it may stand in water now that was
		// not there. What was in the water already is in the care of `WakeSleepers`.
		void WakeWherePainted(ecs::Store &store, const WaterField &field, WaterState &state) {
			std::shared_ptr<const scene::TerrainVolume> now;
			float voxel = 1.0f;
			for (const CompiledWater &water : field.Bodies)
				if (water.Painted != nullptr) {
					now = water.Painted->Volume;
					voxel = water.Painted->VoxelSize;
				}
			const auto before = std::exchange(state.Painted, now);
			if (before == now || !state.Ready) return;
			static const scene::TerrainVolume NONE;
			std::array<double, 2> low, high;
			if (!scene::ChangedTerrainArea(
					before != nullptr ? *before : NONE, now != nullptr ? *now : NONE, voxel, low, high
				))
				return;
			const world::WorldPoint origin = world::WorldPointOf(store, Vector3::Zero);
			std::vector<ecs::Entity> asleep;
			store.Query<const scene::Simulated, const scene::Transform>().Without<scene::Motion>().Each(
				[&](ecs::Entity part, const auto &, const scene::Transform &placed) {
					const Vector3 &at = placed.Frame.Position;
					const double x = at.X + origin.X, z = at.Z + origin.Z;
					// A wide part may reach in from outside.
					constexpr double REACH = 8.0;
					if (x > low[0] - REACH && x < high[0] + REACH && z > low[1] - REACH &&
						z < high[1] + REACH)
						asleep.push_back(part);
				}
			);
			for (const ecs::Entity part : asleep)
				(void)physics::SetSleeping(store, part, false);
		}

		// Adds what the water does to one part of `body` to the body's load.
		void AddPart(
			const Candidate &candidate,
			const WetPart &part,
			const scene::WaterBody &water,
			float gravity,
			const physics::MovingBody &body,
			WaterLoad &load,
			float &dragged
		) {
			const float displaced = part.DisplacedMass * candidate.VolumeScale;
			const Vector3 arm = part.Centre - body.Centre;
			const float lift = displaced * gravity;
			load.Lift += lift;
			// The arm crossed with a force straight up.
			load.LiftMoment = load.LiftMoment + arm.Cross(Vector3{0.0f, lift, 0.0f});
			const float density = part.DisplacedMass / part.Submerged;
			const float area = part.SurfaceArea * density * candidate.VolumeScale * gravity;
			load.Stiffness += area;
			load.RollStiffness += part.RollMoment * candidate.VolumeScale * gravity + area * arm.Z * arm.Z;
			load.PitchStiffness += part.PitchMoment * candidate.VolumeScale * gravity + area * arm.X * arm.X;

			const Vector3 slip = body.Linear + body.Angular.Cross(arm) - part.WaterVelocity;
			const float speed = slip.Magnitude();
			const float wetShare = std::min(part.Submerged / std::max(part.Volume, 1.0e-9f), 1.0f);
			const float form = speed > 1.0e-4f
								   ? 0.5f * density * water.FormDrag * speed * wetShare *
										 FrontalArea(candidate.Collider, candidate.Frame, slip / speed)
								   : 0.0f;
			const float drag = (displaced * water.LinearDrag + form) * candidate.DragScale;
			load.Drag += drag;
			load.DragArm = load.DragArm + arm * drag;
			load.WaterVelocity = load.WaterVelocity + part.WaterVelocity * displaced;
			dragged += displaced;
			// A spin moves the shape's ends through the water, so it is stopped by
			// form drag too.
			const float share = std::min(displaced / body.Mass, 4.0f) * candidate.DragScale;
			load.SpinDrag += share * (water.AngularDrag + 0.5f * water.FormDrag * body.Angular.Magnitude());
		}

		// One moving body and what the water does to all of its parts.
		struct Loaded {
			physics::MovingBody Body;
			WaterLoad Load;
			float Dragged = 0.0f;
			// The least any of its parts has been still for.
			float StillSeconds = 0.0f;
			// The frame `Load` is in, of the first part that was in the water of a round body, and the
			// body as it is there.
			//@{
			Levelled Level;
			physics::MovingBody Local;
			//@}
		};

		// Tells the picture where a part got wet, through the wetness it already has.
		//
		// @param up The way out of the water there.
		void WetSurface(ecs::Store &store, const WetBody &wet, float height, const Vector3 &up) {
			std::vector<ecs::Entity> surfaces;
			store.EachChild(wet.Part, [&](ecs::Entity child) {
				if (store.Has<scene::SurfaceWetness>(child)) surfaces.push_back(child);
			});
			for (const ecs::Entity surface : surfaces) {
				scene::WetnessStroke stroke;
				stroke.Point = wet.Position - up * (height * 0.5f);
				stroke.Radius = std::max(height, wet.Radius);
				stroke.Amount = 1.0f;
				stroke.Kind = scene::WetnessStrokeKind::Splash;
				(void)scene::AddWetnessStroke(store, surface, stroke);
			}
		}

		// Notes a splash, unless the part is deeper in than it can have come in a few ticks: that
		// one was in the water already, and only now came into this machine's view.
		//
		// @param place  Where the surface was met.
		// @param height Metres of it under water.
		void NoteSplash(
			const ecs::Store &store,
			std::vector<WaterSplash> &splashes,
			const WetBody &wet,
			const Vector3 &place,
			float height,
			float seconds,
			double now
		) {
			if (height > 3.0f * wet.Impact * seconds + 0.05f) return;
			if (splashes.size() >= MAX_WATER_SPLASHES) splashes.erase(splashes.begin());
			splashes.push_back({world::WorldPointOf(store, place), wet.Radius, wet.Impact, now});
		}

		// Raises each lake by what is in it, a few millimetres at a time.
		void WriteDisplaced(ecs::Store &store, const WaterField &field, const std::vector<float> &volumes) {
			for (size_t index = 0; index < field.Bodies.size(); index++) {
				const CompiledWater &water = field.Bodies[index];
				if (water.Settings.Shape == scene::WaterShape::River || water.OfGround) continue;
				const float area = water.SurfaceArea();
				if (!(area > 0.0f)) continue;
				// A load bigger than the lake cannot push the water higher than it
				// was deep.
				const float rise =
					std::min(volumes[index] / area, 0.5f * std::max(water.Settings.Size.Y, 0.0f));
				if (std::fabs(rise - water.Settings.Displaced) < scene::WATER_DISPLACED_STEP) continue;
				scene::WaterBody next = *store.Get<scene::WaterBody>(water.Body);
				next.Displaced = rise;
				store.Set(water.Body, next);
			}
		}

		// Cubic metres a second springs and drains give each body, where no
		// simulated body takes them.
		std::vector<double> SourceRates(ecs::Store &store, const WaterField &field) {
			std::vector<double> rates(field.Bodies.size(), 0.0);
			if (store.CountMatching<scene::WaterSource>() == 0) return rates;
			struct Found {
				ecs::Entity Entity;
				Vector3 Place;
				float Rate = 0.0f;
			};
			std::vector<Found> found;
			store.Query<const scene::WaterSource, const scene::Transform>()
				.Without<scene::OutsideWorld>()
				.Each([&](ecs::Entity entity,
						  const scene::WaterSource &source,
						  const scene::Transform &placed) {
					if (source.Enabled && std::isfinite(source.Rate))
						found.push_back({entity, placed.Frame.Position, source.Rate});
				});
			std::ranges::sort(found, {}, [](const Found &row) { return row.Entity.Id; });
			for (const Found &row : found) {
				if (std::ranges::any_of(field.Bodies, [&](const CompiledWater &water) {
						return water.Cells != nullptr && water.Cells->Holds(row.Place);
					}))
					continue;
				const auto water = field.At(row.Place);
				if (!water) continue;
				rates[static_cast<size_t>(field.Of(water->Body) - field.Bodies.data())] += row.Rate;
			}
			return rates;
		}

		// Rain, inflow, evaporation and overflow, on the bodies that take them.
		void StepLevels(ecs::Store &store, const WaterField &field, float seconds) {
			const std::vector<double> springs = SourceRates(store, field);
			for (size_t index = 0; index < field.Bodies.size(); index++) {
				const CompiledWater &water = field.Bodies[index];
				if (water.Cells != nullptr || water.OfGround) continue;
				const scene::WaterBalance *authored = store.Get<scene::WaterBalance>(water.Body);
				if (authored == nullptr || !authored->Dynamic) continue;
				const scene::WaterBalance balance = *authored;
				const double area = water.SurfaceArea();
				double metres = 0.0;
				float temperature = 20.0f;
				if (const auto weather = WeatherOver(store, WeatherProviderOf(store), water.Position)) {
					// Rain lands on the water itself and drains in from the land round it.
					const double gathered = area > 0.0 ? 1.0 + balance.Catchment / area : 1.0;
					metres += weather->Rain * MILLIMETRES_PER_HOUR * gathered;
					temperature = weather->TemperatureCelsius;
				}
				if (area > 0.0) metres += (balance.Inflow + springs[index]) / area;
				// Warm air drinks about 7% more for each degree.
				metres -= balance.Evaporation * MILLIMETRES_PER_HOUR *
						  std::pow(1.07, std::clamp(temperature - 20.0f, -40.0f, 40.0f));
				auto *ledger = store.GetMutable<scene::WaterLedger>(water.Body);
				if (ledger == nullptr || !std::isfinite(metres)) continue;
				ledger->PendingMetres += metres * seconds;
				const float lowest = std::min(balance.LowestLevel, balance.OverflowLevel);
				const double wanted = water.Settings.Level + ledger->PendingMetres;
				const float level = static_cast<float>(std::clamp(
					wanted, static_cast<double>(lowest), static_cast<double>(balance.OverflowLevel)
				));
				// What a full lake cannot hold has run off, and a dry one owes nothing.
				if (wanted > balance.OverflowLevel || wanted < lowest)
					ledger->PendingMetres = level - water.Settings.Level;
				if (std::fabs(ledger->PendingMetres) < LEVEL_STEP) continue;
				ledger->PendingMetres = 0.0;
				scene::WaterBody next = *store.Get<scene::WaterBody>(water.Body);
				next.Level = level;
				store.Set(water.Body, next);
			}
		}
	}

	SplashRing SplashAt(const WaterSplash &splash, double seconds) {
		const double age = seconds - splash.Seconds;
		if (!(age >= 0.0 && age < SPLASH_SECONDS)) return {splash.Radius, 0.0f};
		const auto left = static_cast<float>(1.0 - age / SPLASH_SECONDS);
		return {splash.Radius + SPLASH_OPENS * static_cast<float>(age), splash.Speed * left * left};
	}

	WaterState *EnsureWaterState(ecs::Store &store) {
		if (!ecs::Components::Find(core::Name(STATE_COMPONENT)).IsValid()) return nullptr;
		if (!store.HasResource<WaterState>()) store.SetResource(WaterState{});
		return store.ResourceMutable<WaterState>();
	}

	namespace {
		// The zero of the world moved within a tick: whoever asks for water before the next step must not be
		// told of the place that had those numbers before.
		void ShiftWater(ecs::Store &store, const Vector3 &delta) {
			if (!store.HasResource<WaterState>()) return;
			WaterState *state = store.ResourceMutable<WaterState>();
			state->Ready = false;
			const RoundWater *round = state->Field.Round.get();
			for (WetBody &wet : state->Wet) {
				wet.Position = wet.Position + delta;
				// Over a planet it counts from the zero height of the ball, which went along.
				if (round == nullptr || round->Of(wet.Body) == nullptr) wet.SurfaceY += delta.Y;
			}
		}
	}

	void RegisterWaterTypes() {
		RegisterRegionTypes();
		RegisterShoreTypes();
		(void)world::RegisterOriginShift("water", ShiftWater);
		ecs::Components::Register<WaterState>(
			STATE_COMPONENT,
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *states = static_cast<WaterState *>(destination);
				for (size_t index = 0; index < count; index++)
					states[index] = {};
			}
		);
		constexpr ecs::ComponentDoc DOCS[] = {
			{"water.State",
			 "Resource: which parts the last water step found in the water, the water it asked and the "
			 "channels of its rivers. "
			 "Derived on each machine; never saved or sent.",
			 true},
		};
		ecs::Components::Document(DOCS);
	}

	namespace {
		// Whether land that a field had to leave out has come since. A worker lays it at any moment of a
		// tick, and whoever is told of the land then must find its water too.
		bool LandHasCome(ecs::Store &store, const WaterField &field) {
			return field.Round != nullptr &&
				   std::ranges::any_of(field.Round->Awaited, [&](const scene::TerrainPlanet &planet) {
					   return scene::PlanetLandOf(store, planet).State != scene::PlanetLandState::Awaited;
				   });
		}
	}

	const WaterField &CurrentWater(ecs::Store &store) {
		if (!store.AdoptOnly()) AskShores(store);
		return TickWater(store);
	}

	const WaterField &TickWater(ecs::Store &store) {
		WaterState *state = EnsureWaterState(store);
		if (state != nullptr && state->Ready && state->Tick == store.Time().Tick &&
			!LandHasCome(store, state->Field))
			return state->Field;
		if (state == nullptr) {
			// A tool that registered no water types still gets an answer.
			static thread_local WaterField field;
			field = CompileWater(store, WaterSeconds(store));
			return field;
		}
		WaterField field = CompileWater(store, WaterSeconds(store));
		// The compile may have made weather's own resources, so look again.
		state = store.ResourceMutable<WaterState>();
		state->Field = std::move(field);
		state->Tick = store.Time().Tick;
		state->Ready = true;
		return state->Field;
	}

	const WaterField *PreparedWater(ecs::Store &store) {
		if (store.CountMatching<scene::WaterBody>() == 0 && !HasRoundWater(store)) return nullptr;
		const WaterState *state = WaterStateOf(store);
		const bool isFresh = state != nullptr && state->Ready && state->Tick <= store.Time().Tick &&
							 store.Time().Tick - state->Tick <= 1;
		return isFresh ? &state->Field : &TickWater(store);
	}

	const WaterState *WaterStateOf(const ecs::Store &store) {
		// Asking for a type nobody registered would register it.
		if (!ecs::Components::Find(core::Name(STATE_COMPONENT)).IsValid()) return nullptr;
		return store.Resource<WaterState>();
	}

	const WetBody *WetBodyOf(const ecs::Store &store, ecs::Entity part) {
		const WaterState *state = WaterStateOf(store);
		if (state == nullptr) return nullptr;
		const auto found =
			std::ranges::lower_bound(state->Wet, part.Id, {}, [](const WetBody &wet) { return wet.Part.Id; });
		return found != state->Wet.end() && found->Part == part ? &*found : nullptr;
	}

	bool
	AddWater(ecs::Store &store, ecs::Entity body, float cubicMetres, const Vector3 &place, float radius) {
		if (store.AdoptOnly() || !std::isfinite(cubicMetres + place.X + place.Y + place.Z) ||
			!(radius > 0.0f) || !std::isfinite(radius))
			return false;
		const WaterField &field = CurrentWater(store);
		const CompiledWater *water = field.Of(body);
		if (water == nullptr || water->OfGround) return false;
		if (water->Settings.Shape == scene::WaterShape::Simulated)
			return PourInRegion(store, body, cubicMetres, place, radius);
		const float area = water->SurfaceArea();
		if (!(area > 0.0f)) return false;
		scene::WaterBody next = *store.Get<scene::WaterBody>(body);
		next.Level += cubicMetres / area;
		if (const auto *balance = store.Get<scene::WaterBalance>(body);
			balance != nullptr && balance->Dynamic)
			next.Level = std::max(
				std::min(next.Level, balance->OverflowLevel),
				std::min(balance->LowestLevel, balance->OverflowLevel)
			);
		store.Set(body, next);
		return true;
	}

	void StepWater(ecs::Store &store) {
		ENGINE_PROFILE_CAT("water.step", core::ProfileCategory::Physics);
		// First, so that a world that was just loaded has its shores back for this tick.
		StepShores(store, store.Time().Delta);
		if (store.CountMatching<scene::WaterBody>() == 0 && !HasRoundWater(store)) {
			// The last body is gone, so what it held is dry.
			if (WaterState *state = EnsureWaterState(store); state != nullptr && state->Ready) {
				for (const WetBody &wet : state->Wet)
					if (store.Alive(wet.Part) && !store.AdoptOnly() && !store.Has<scene::Motion>(wet.Part))
						(void)physics::SetSleeping(store, wet.Part, false);
				*store.ResourceMutable<WaterState>() = {};
				StepRegions(store, {}, {}, 0.0f);
			}
			return;
		}
		WaterState *held = EnsureWaterState(store);
		if (held == nullptr) return;
		const bool authority = !store.AdoptOnly();
		const float seconds = store.Time().Delta;
		KeepWaterClock(store, *held);
		std::vector<WaterSplash> splashes = std::move(held->Splashes);
		WaterField field = CompileWater(store, WaterSeconds(store));

		// A clock that was set back starts over.
		std::erase_if(splashes, [&](const WaterSplash &splash) {
			return field.Seconds < splash.Seconds || field.Seconds >= splash.Seconds + SPLASH_SECONDS;
		});
		std::vector<WetBody> before = std::move(store.ResourceMutable<WaterState>()->Wet);
		std::vector<WetBody> wet = before;
		if (authority) {
			WakeSleepers(store, field, wet);
			WakeWherePainted(store, field, *store.ResourceMutable<WaterState>());
		} else {
			wet.clear();
		}

		static thread_local std::vector<Candidate> candidates;
		{
			ENGINE_PROFILE_CAT("water.gather", core::ProfileCategory::Physics);
			ENGINE_DELTA("water.bodies.gather");
			Gather(store, field, candidates);
		}
		// Water lies level along +Y, but for that of a round body, so what weighs a body there is the
		// pull down it.
		const scene::WorldGravity pulls = scene::WorldGravityOf(store);
		const auto weightAt = [&pulls](const core::Vector3 &at) { return std::max(-pulls.At(at).Y, 0.0f); };
		const scene::ColliderShapes shapes(store);

		std::vector<float> volumes(field.Bodies.size(), 0.0f);
		const auto displace = [&](const WetBody &row) {
			if (const CompiledWater *pool = field.Of(row.Body))
				volumes[static_cast<size_t>(pool - field.Bodies.data())] += row.Displaced;
		};
		// A sleeper still pushes its water aside.
		for (const WetBody &asleep : wet)
			displace(asleep);
		std::vector<Loaded> loads;
		// The load of each body, by its root. Looked up and never walked.
		std::unordered_map<uint64_t, size_t> loadOf;
		// Each part only reads the field, so the workers take them in any order. Two or
		// three microseconds a part make a few dozen worth a worker.
		constexpr size_t PARTS_A_WORKER = 32;
		std::vector<WetPart> parts(candidates.size());
		std::vector<Levelled> levels(field.Round != nullptr ? candidates.size() : 0);
		if (!candidates.empty()) {
			ENGINE_PROFILE_CAT("water.submerge", core::ProfileCategory::Physics);
			ENGINE_DELTA("water.bodies.submerge");
			parallel::Jobs::For(
				candidates.size(),
				PARTS_A_WORKER,
				[&, near = std::span<const Candidate>(candidates)](size_t begin, size_t end) {
					std::vector<FloatCell> cells;
					for (size_t index = begin; index < end; index++) {
						CutIntoCells(near[index].Collider, shapes, near[index].Part, cells);
						parts[index] = Submerge(field, near[index].Frame, cells);
						if (field.Round != nullptr && !(parts[index].Submerged > 0.0f))
							parts[index] =
								SubmergeRound(*field.Round, near[index].Frame, cells, levels[index]);
					}
				},
				PARTS_A_WORKER * 2
			);
		}
		for (size_t index = 0; index < candidates.size(); index++) {
			Candidate &candidate = candidates[index];
			const WetPart &part = parts[index];
			const Levelled level = levels.empty() ? Levelled{} : levels[index];
			// Gravity has already pulled this tick, which is not motion yet.
			const Vector3 pull = level.Any ? pulls.At(candidate.Frame.Position) : Vector3::Zero;
			const float gravity = level.Any ? std::max(-pull.Dot(level.Frame.UpVector()), 0.0f)
											: weightAt(candidate.Frame.Position);
			if (authority && candidate.Moving) {
				if (const auto *own = store.Get<scene::OwnGravity>(candidate.Part))
					candidate.Velocity = candidate.Velocity - own->Pull * seconds;
				else if (level.Any)
					candidate.Velocity = candidate.Velocity - pull * seconds;
				else
					candidate.Velocity.Y += gravity * seconds;
			}
			if (!(part.Submerged > 0.0f)) continue;
			// All below is about flat water, and what is kept of it is turned back.
			if (level.Any) {
				candidate.Frame = level.Frame.ToObjectSpace(candidate.Frame);
				candidate.Velocity = level.Frame.VectorToObjectSpace(candidate.Velocity);
			}
			const float height = std::max(part.SurfaceY - part.Centre.Y, 0.0f) * 2.0f;
			WetBody row{
				.Part = candidate.Part,
				.Body = part.Body,
				.Position =
					{part.Centre.X,
					 std::min(part.SurfaceY, candidate.Frame.Position.Y + height),
					 part.Centre.Z},
				.Velocity = candidate.Velocity,
				.Radius = std::max(candidate.Collider.Extent.X, candidate.Collider.Extent.Z),
				.Submerged = std::min(part.Submerged / std::max(part.Volume, 1.0e-9f), 1.0f),
				.Displaced = part.Submerged * candidate.VolumeScale,
				.SurfaceY = part.SurfaceY + float(level.Altitude)
			};
			if (candidate.Collider.Shape != scene::ShapeKind::Box &&
				candidate.Collider.Shape != scene::ShapeKind::Mesh)
				row.Radius = candidate.Collider.Extent.X;
			const auto known =
				std::ranges::lower_bound(before, candidate.Part.Id, {}, [](const WetBody &old) {
					return old.Part.Id;
				});
			const float meeting = (candidate.Velocity - part.WaterVelocity).Magnitude();
			bool splashed = false;
			if ((known == before.end() || known->Part != candidate.Part) && meeting > SPLASH_SPEED) {
				row.Impact = meeting;
				splashed = true;
			}
			const bool still = candidate.Velocity.Magnitude() < STILL_SPEED &&
							   candidate.Spin.Magnitude() < STILL_SPEED &&
							   part.WaterVelocity.Magnitude() < STILL_SPEED;
			if (still && known != before.end() && known->Part == candidate.Part &&
				std::fabs(known->SurfaceY - row.SurfaceY) < WAKE_RISE)
				row.StillSeconds = known->StillSeconds + seconds;
			Vector3 surface{row.Position.X, part.SurfaceY, row.Position.Z};
			if (level.Any) {
				surface = level.Frame.PointToWorldSpace(surface);
				row.Position = level.Frame.PointToWorldSpace(row.Position);
				row.Velocity = level.Frame.VectorToWorldSpace(row.Velocity);
			}
			if (splashed) {
				WetSurface(
					store,
					row,
					std::max(height, row.Radius),
					level.Any ? level.Frame.UpVector() : Vector3::YAxis
				);
				NoteSplash(store, splashes, row, surface, height, seconds, field.Seconds);
			}
			wet.push_back(row);

			displace(row);
			if (!authority || !candidate.Moving) continue;
			const auto body = physics::MovingBodyOf(store, candidate.Part);
			const RoundDress *dress = level.Any ? field.Round->Of(part.Body) : nullptr;
			const CompiledWater *water = level.Any ? nullptr : field.Of(part.Body);
			if (!body || (water == nullptr && dress == nullptr)) continue;
			const auto [at, fresh] = loadOf.try_emplace(body->Root.Id, loads.size());
			if (fresh)
				loads.push_back(
					{*body,
					 {},
					 0.0f,
					 STILL_SECONDS,
					 level,
					 level.Any ? InFrame(*body, level.Frame) : physics::MovingBody{}}
				);
			Loaded &load = loads[at->second];
			load.StillSeconds = std::min(load.StillSeconds, wet.back().StillSeconds);
			WetPart laid = part;
			if (load.Level.Any || level.Any) {
				// Each part had a frame of its own, and the body is pushed in one. Its parts lie so
				// close together that what they feel per metre of rise is as it was.
				const core::CFrame between =
					load.Level.Any ? load.Level.Frame.ToObjectSpace(level.Frame) : level.Frame;
				laid.Centre = between.PointToWorldSpace(part.Centre);
				laid.WaterVelocity = between.VectorToWorldSpace(part.WaterVelocity);
				candidate.Frame = between * candidate.Frame;
			}
			AddPart(
				candidate,
				laid,
				dress != nullptr ? dress->Settings : water->Settings,
				gravity,
				load.Level.Any ? load.Local : load.Body,
				load.Load,
				load.Dragged
			);
		}

		for (Loaded &loaded : loads) {
			WaterLoad &load = loaded.Load;
			if (loaded.Dragged > 0.0f) load.WaterVelocity = load.WaterVelocity / loaded.Dragged;
			if (load.Drag > 0.0f) load.DragArm = load.DragArm / load.Drag;
			const physics::MovingBody &body = loaded.Level.Any ? loaded.Local : loaded.Body;
			MotionChange change =
				IntegrateLoad(load, body.Mass, body.InverseInertia, body.Linear, body.Angular, seconds);
			if (loaded.Level.Any) {
				change.Linear = loaded.Level.Frame.VectorToWorldSpace(change.Linear);
				change.Angular = loaded.Level.Frame.VectorToWorldSpace(change.Angular);
			}
			(void)physics::PushBody(store, loaded.Body, change.Linear, change.Angular);
			if (loaded.StillSeconds >= STILL_SECONDS)
				(void)physics::SetSleeping(store, loaded.Body.Root, true);
		}
		if (authority) {
			ENGINE_PROFILE_CAT("water.levels", core::ProfileCategory::Physics);
			WriteDisplaced(store, field, volumes);
			StepLevels(store, field, seconds);
		}
		std::ranges::sort(wet, {}, [](const WetBody &row) { return row.Part.Id; });
		StepRegions(store, field, wet, seconds);
		core::Metrics::SetGauge("water.bodies", static_cast<double>(field.Bodies.size()));
		core::Metrics::SetGauge("water.wet_parts", static_cast<double>(wet.size()));
		WaterState *state = store.ResourceMutable<WaterState>();
		state->Wet = std::move(wet);
		state->Splashes = std::move(splashes);
		state->Field = std::move(field);
		state->Tick = store.Time().Tick;
		state->Ready = true;
	}

	void RegisterWaterSystem(ecs::Scheduler &scheduler) {
		scheduler.Add(
			WATER_SYSTEM,
			ecs::Phase::PreSimulation,
			StepWater,
			ecs::SystemOrder{{}, {}, {}, {"scene.gravity"}}
		);
		scheduler.SetCategory(WATER_SYSTEM, core::ProfileCategory::Physics);
	}
}
