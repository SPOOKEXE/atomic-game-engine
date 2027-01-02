#include <engine/assets/Builtin.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Noise.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/game/WaterSpray.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/water/Spray.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/water/WaterStep.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::game {
	namespace {
		using core::Vector3;
		using ecs::Entity;

		// Bursts a second from each fall. More of them would not look smoother, and a burst is
		// a row the renderer is told of.
		constexpr float FALL_BURSTS = 10.0f;
		// What a fall at its strongest throws in one burst.
		//@{
		constexpr float FALL_DROPS = 20.0f;
		constexpr float FALL_MIST = 3.0f;
		//@}
		// Places along the foot that share a burst. From one alone it would rise as a ball.
		constexpr int FALL_PLACES = 4;
		// What the strongest wave throws at once from each of the places along its rock.
		//@{
		constexpr int STRIKE_PLACES = 14;
		constexpr float STRIKE_WHITE = 9.0f;
		constexpr float STRIKE_DROPS = 18.0f;
		constexpr float STRIKE_MIST = 2.4f;
		//@}
		// Metres a second a strike throws water up at least, for each one the water rose at, and at
		// most. A metre of swell on a cliff rises at about one.
		//@{
		constexpr float STRIKE_LIFT = 4.0f, STRIKE_LIFTS = 11.0f, STRIKE_LIFTS_MOST = 17.0f;
		//@}
		// Metres from the eye at which a strike is thrown with half as many particles.
		constexpr float STRIKE_HALF_AT = 70.0f;
		// Particles alive at a time for everything one machine shows, whatever sprays. The
		// nearest sources take of it first. A wave strikes a cliff along all of it.
		// To move them costs the card a tenth of a millisecond.
		constexpr uint32_t MOST_PARTICLES = 8192;

		// Particles are lit as if they stood in the open, and white drops under a wood would glow. A
		// fall that crowns stand over gets emitters as much darker as its water is there.
		//@{
		constexpr float SHADED_LIGHT = 0.13f;
		// Metres round a fall where trees are looked for, how high one is at least, and the reach of
		// its crown for each metre of that.
		constexpr float SHADE_REACH = 12.0f, SHADE_TREE = 4.0f, SHADE_CROWN = 0.4f;
		// The share of the ground there that crowns cover from which on a fall is shaded.
		constexpr float SHADE_COVER = 0.2f;
		// What stands between a fall and the sun is looked for this far, trees no higher than this.
		constexpr float SUN_REACH = 300.0f, SUN_TREE = 32.0f;
		// Metres between two places on that way where trees are looked for, and round each of them.
		constexpr float SUN_STEP = 10.0f, SUN_ROUND = 7.0f;
		// Crowns in the way of the sun that take it all: what one lets through another stops.
		constexpr int SUN_CROWNS = 2;
		// Seconds until a fall is looked at again, for trees that came, grew or were felled.
		constexpr float SHADE_HOLDS = 2.0f;
		//@}

		// The light a fall stands in.
		enum class FallLight : uint8_t {
			Open,
			// Something stands before the sun, and the sky is over it.
			Sunless,
			// Under crowns.
			Shaded
		};

		// The emitters of one body, all in the colour of its foam.
		struct SprayCloud {
			Entity Body;
			Entity White;
			Entity Drops;
			Entity Mist;
			core::Color3 Colour;
			FallLight Light = FallLight::Open;
			// A body has either falls or a shore.
			water::SprayKind Kind = water::SprayKind::Fall;
			// Away from where its particles fall.
			Vector3 Up = Vector3::YAxis;
		};

		// What `LightOn` said of a fall.
		struct FallShade {
			uint64_t Id = 0;
			float Left = 0.0f;
			FallLight Light = FallLight::Open;
		};

		// Particles that are all gone after so many seconds.
		struct Thrown {
			float Left = 0.0f;
			uint32_t Count = 0;
		};

		struct WaterSpray {
			std::shared_ptr<water::SprayCollector> Collector;
			std::vector<SprayCloud> Clouds;
			std::vector<FallShade> Shades;
			// Seconds since the last bursts of the falls.
			float Since = 0.0f;
			// Told on for each burst, so that no two are alike.
			uint64_t Dice = 0;
			// What was thrown and may still be alive, and the sum of it.
			//@{
			std::vector<Thrown> Alive;
			uint32_t Count = 0;
			//@}
		};

		// A share of one, another each time.
		float Roll(WaterSpray &spray) {
			return static_cast<float>(core::math::noise::Mix(++spray.Dice) >> 40) * 0x1p-24f;
		}

		// A whole number that is `amount` on average, so that a weak source throws now and then.
		uint32_t Whole(WaterSpray &spray, float amount) {
			return static_cast<uint32_t>(std::max(amount, 0.0f) + Roll(spray));
		}

		// Draws an emitter with the engine's picture of torn water, that comes apart as a
		// particle ages.
		void SplashOf(effects::ParticleEmitter &emitter) {
			static const core::Name spray(assets::BuiltinName(assets::BuiltinTexture::Spray));
			emitter.Texture = spray;
			emitter.Flipbook = effects::FlipbookLayout::Grid4x4;
			emitter.FlipbookPlayback = effects::FlipbookMode::OneShot;
			emitter.FlipbookFrames = 16;
		}

		// The body of a burst: water so full of air that it is white and hardly lets light
		// through. Each picture is drawn out along its way, so that neighbours close up to one
		// sheet with spires on it. Turned any way instead, they are balls beside each other.
		effects::ParticleEmitter WhiteOf(const core::Color3 &colour) {
			effects::ParticleEmitter white;
			white.Rate = 0.0f;
			white.Colour = core::ColorSequence{colour};
			SplashOf(white);
			// Of all sizes, the largest three times the smallest.
			white.Size.Keypoints[0] = {0.0f, 0.75f, 0.4f};
			white.Size.Keypoints[1] = {0.4f, 1.7f, 0.85f};
			white.Size.Keypoints[2] = {1.0f, 2.6f, 1.2f};
			white.Size.Count = 3;
			white.Squash.Keypoints[0] = {0.0f, 1.3f};
			white.Squash.Keypoints[1] = {0.5f, 0.9f};
			white.Squash.Keypoints[2] = {1.0f, 0.3f};
			white.Squash.Count = 3;
			white.Orientation = effects::ParticleOrientation::VelocityParallel;
			// It thins as it spreads, or its last pieces would stand in the air as clumps.
			white.Transparency.Keypoints[0] = {0.0f, 0.15f};
			white.Transparency.Keypoints[1] = {0.45f, 0.5f};
			white.Transparency.Keypoints[2] = {1.0f, 1.0f};
			white.Transparency.Count = 3;
			white.Lifetime = {0.9f, 2.0f};
			white.Speed = {0.0f, 2.2f};
			white.SpreadAngle = {24.0f, 24.0f};
			white.Acceleration = {0.0f, -9.81f, 0.0f};
			white.Drag = 0.6f;
			white.LightInfluence = 1.0f;
			white.DepthFade = 0.2f;
			return white;
		}

		// The fringe of it, fine enough that the eye takes many for one.
		effects::ParticleEmitter DropsOf(const core::Color3 &colour, water::SprayKind kind) {
			effects::ParticleEmitter drops;
			drops.Rate = 0.0f;
			drops.Colour = core::ColorSequence{colour};
			SplashOf(drops);
			// Short streaks, and rounder as they slow. Larger, one would see that they are all
			// one picture.
			drops.Size.Keypoints[0] = {0.0f, 0.16f, 0.1f};
			drops.Size.Keypoints[1] = {1.0f, 0.3f, 0.2f};
			drops.Squash = core::NumberSequence{1.6f};
			drops.Squash.Keypoints[1].Value = 0.8f;
			drops.Orientation = effects::ParticleOrientation::VelocityParallel;
			drops.Transparency.Keypoints[0] = {0.0f, 0.1f};
			drops.Transparency.Keypoints[1] = {0.6f, 0.4f};
			drops.Transparency.Keypoints[2] = {1.0f, 1.0f};
			drops.Transparency.Count = 3;
			drops.Lifetime = {0.5f, 1.4f};
			// What a wave throws up a cliff is seen to come down again.
			if (kind == water::SprayKind::Strike) drops.Lifetime = {0.8f, 2.4f};
			drops.Speed = {0.0f, 3.2f};
			drops.SpreadAngle = {26.0f, 26.0f};
			drops.Acceleration = {0.0f, -9.81f, 0.0f};
			drops.Drag = 0.3f;
			drops.LightInfluence = 1.0f;
			drops.DepthFade = 0.2f;
			return drops;
		}

		effects::ParticleEmitter MistOf(const core::Color3 &colour) {
			effects::ParticleEmitter mist;
			SplashOf(mist);
			mist.Rate = 0.0f;
			mist.Colour = core::ColorSequence{colour};
			mist.Size.Keypoints[0] = {0.0f, 0.9f, 0.3f};
			mist.Size.Keypoints[1] = {1.0f, 3.6f, 1.0f};
			// It comes in as it goes out, or each puff would show its birth. Quickly, or a puff
			// that is thrown up would first be seen in the air.
			mist.Transparency.Keypoints[0] = {0.0f, 1.0f};
			mist.Transparency.Keypoints[1] = {0.1f, 0.62f};
			mist.Transparency.Keypoints[2] = {0.5f, 0.8f};
			mist.Transparency.Keypoints[3] = {1.0f, 1.0f};
			mist.Transparency.Count = 4;
			mist.Lifetime = {1.2f, 2.6f};
			mist.Speed = {0.1f, 0.9f};
			mist.SpreadAngle = {50.0f, 50.0f};
			mist.Rotation = {0.0f, 360.0f};
			mist.Drag = 1.2f;
			mist.Acceleration = {0.0f, -0.8f, 0.0f};
			mist.RotationSpeed = {-12.0f, 12.0f};
			mist.LightInfluence = 1.0f;
			mist.DepthFade = 1.0f;
			return mist;
		}

		Entity MakeEmitter(ecs::Store &store, const effects::ParticleEmitter &settings, uint32_t rows) {
			// Out of the range no authority sends, on a replica and on the authority alike.
			const Entity made = store.CreatePredicted();
			if (made == ecs::NULL_ENTITY) return made;
			store.Set(made, settings);
			store.Set(made, WaterSprayEmitter{});
			effects::ReserveParticles(store, made, rows);
			return made;
		}

		void Drop(ecs::Store &store, Entity emitter) {
			effects::ReserveParticles(store, emitter, 0);
			if (store.Alive(emitter)) store.Destroy(emitter);
		}

		bool ShadedAt(const ecs::Store &store, const Vector3 &place) {
			float covered = 0.0f;
			for (const vegetation::PlantNear &plant :
				 vegetation::StandingPlantsNear(store, place, SHADE_REACH, ecs::NULL_ENTITY, false))
				if (plant.Height > SHADE_TREE) covered += plant.Height * plant.Height;
			return covered * SHADE_CROWN * SHADE_CROWN > SHADE_COVER * SHADE_REACH * SHADE_REACH;
		}

		// Whether rock, ground or trees stand between `place` and the sun.
		//
		// @param up    Unit, away from the ground.
		// @param toSun Unit.
		bool
		SunHidden(const ecs::Store &store, const Vector3 &place, const Vector3 &up, const Vector3 &toSun) {
			const float rise = toSun.Dot(up);
			if (rise < 0.02f) return true;
			if (physics::HasPhysicsWorld(store) && physics::Raycast(store, {place, toSun}, SUN_REACH))
				return true;
			const Vector3 level = toSun - up * rise;
			const float run = level.Magnitude();
			if (run < 0.05f) return false;
			const float farthest = std::min(SUN_TREE * run / rise, SUN_REACH);
			// Two places share plants, and one crown is not two.
			std::vector<Vector3> crowns;
			for (float along = SUN_STEP * 0.5f; along < farthest; along += SUN_STEP)
				for (const vegetation::PlantNear &plant : vegetation::StandingPlantsNear(
						 store, place + level * (along / run), SUN_ROUND, ecs::NULL_ENTITY, false
					 )) {
					if (plant.Height < SHADE_TREE) continue;
					// A crown is a ball over the bare part of the stem.
					const Vector3 root = plant.Plant.Position,
								  off = root + plant.Plant.Up * (plant.Height * 0.62f) - place;
					const float ahead = off.Dot(toSun), reach = plant.Height * 0.3f;
					if (ahead < 0.0f || (off - toSun * ahead).MagnitudeSquared() > reach * reach) continue;
					if (std::ranges::find(crowns, root) != crowns.end()) continue;
					crowns.push_back(root);
					if (crowns.size() >= SUN_CROWNS) return true;
				}
			return false;
		}

		// The light on a fall, kept for about `SHADE_HOLDS`, so that not all falls are looked at in one step.
		FallLight LightOn(
			const ecs::Store &store,
			WaterSpray &spray,
			const water::SpraySource &source,
			const Vector3 &up,
			const Vector3 &toSun
		) {
			if (source.Kind != water::SprayKind::Fall) return FallLight::Open;
			const auto held = std::ranges::find(spray.Shades, source.Id, &FallShade::Id);
			if (held != spray.Shades.end()) return held->Light;
			// Clear of the water and of the stones it lands on.
			const Vector3 stands = source.Place + source.Out + up;
			FallLight light = FallLight::Open;
			if (ShadedAt(store, source.Place))
				light = FallLight::Shaded;
			else if (SunHidden(store, stands, up, toSun))
				light = FallLight::Sunless;
			spray.Shades.push_back({source.Id, SHADE_HOLDS * (0.75f + 0.5f * Roll(spray)), light});
			return light;
		}

		// What is left of the light on a particle without the sun. The renderer gives it half of the sun and
		// half of the light of the sky. In steps, or a day that goes by would change the emitters each frame.
		core::Color3 SunlessShare(const scene::WorldLighting &lighting) {
			const auto share = [](float ambient, float sky, float sun) {
				const float still = ambient + 0.5f * sky;
				return std::round(32.0f * still / std::max(still + 0.5f * sun, 1e-4f)) / 32.0f;
			};
			return {
				share(lighting.Ambient.R, lighting.OutdoorAmbient.R, lighting.Direct.R),
				share(lighting.Ambient.G, lighting.OutdoorAmbient.G, lighting.Direct.G),
				share(lighting.Ambient.B, lighting.OutdoorAmbient.B, lighting.Direct.B)
			};
		}

		// Has the particles of `cloud` fall away from `up`. Emitters fall one way for all of
		// theirs, and round a planet what is near an eye has nearly one up.
		void Stand(ecs::Store &store, SprayCloud &cloud, const Vector3 &up) {
			constexpr float SAME_WAY = 0.9998f;
			if (up == cloud.Up || cloud.Up.Dot(up) > SAME_WAY) return;
			cloud.Up = up;
			for (const Entity emitter : {cloud.White, cloud.Drops, cloud.Mist})
				if (auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter))
					settings->Acceleration = up * -settings->Acceleration.Magnitude();
		}

		// The emitters of a body for falls in one light or for its strikes, made when it first sprays there.
		//
		// @param sunless What `SunlessShare` says now.
		SprayCloud *CloudOf(
			ecs::Store &store,
			WaterSpray &spray,
			Entity body,
			water::SprayKind kind,
			FallLight light,
			const core::Color3 &sunless
		) {
			const auto *look = store.Get<scene::WaterAppearance>(body);
			core::Color3 colour = look != nullptr ? look->FoamColour : scene::WaterAppearance{}.FoamColour;
			if (light == FallLight::Shaded) colour = colour * SHADED_LIGHT;
			if (light == FallLight::Sunless) colour = colour * sunless;
			auto held = std::ranges::find_if(spray.Clouds, [&](const SprayCloud &cloud) {
				return cloud.Body == body && cloud.Light == light;
			});
			if (held == spray.Clouds.end()) {
				// Of a strike the drops are five in eight and the white less than a third. The rows
				// are drawn full or not, so none has more than it can fill.
				const SprayCloud cloud{
					body,
					MakeEmitter(store, WhiteOf(colour), MOST_PARTICLES / 2),
					MakeEmitter(store, DropsOf(colour, kind), MOST_PARTICLES * 3 / 4),
					MakeEmitter(store, MistOf(colour), MOST_PARTICLES / 4),
					colour,
					light,
					kind
				};
				if (cloud.White == ecs::NULL_ENTITY || cloud.Drops == ecs::NULL_ENTITY ||
					cloud.Mist == ecs::NULL_ENTITY) {
					Drop(store, cloud.White);
					Drop(store, cloud.Drops);
					Drop(store, cloud.Mist);
					return nullptr;
				}
				held = spray.Clouds.insert(held, cloud);
			}
			if (held->Colour != colour) {
				held->Colour = colour;
				store.Set(held->White, WhiteOf(colour));
				store.Set(held->Drops, DropsOf(colour, held->Kind));
				store.Set(held->Mist, MistOf(colour));
				held->Up = Vector3::YAxis;
			}
			return &*held;
		}

		void Burst(
			ecs::Store &store,
			WaterSpray &spray,
			Entity emitter,
			uint32_t count,
			const Vector3 &place,
			const Vector3 &velocity
		) {
			count = std::min(count, MOST_PARTICLES - spray.Count);
			if (count == 0 ||
				!effects::EmitParticlesAt(
					store, emitter, count, {.Position = place, .Velocity = velocity, .Placed = true}
				))
				return;
			spray.Alive.push_back({store.Get<effects::ParticleEmitter>(emitter)->Lifetime.Maximum, count});
			spray.Count += count;
		}

		void ThrowFall(
			ecs::Store &store, WaterSpray &spray, const SprayCloud &cloud, const water::SpraySource &source
		) {
			const float force = source.Strength * source.Shown;
			const Vector3 side = source.Out.Cross(cloud.Up);
			// What falls further comes down faster and is thrown higher, up to a fifth of its fall.
			const float thrown = std::sqrt(2.0f * 9.81f * std::min(source.Height, 20.0f) * 0.2f);
			for (int place = 0; place < FALL_PLACES; place++) {
				// The pictures are metres wide, so their middles stay in from the sides of the fall.
				const float across = (static_cast<float>(place) + Roll(spray)) * 2.0f / FALL_PLACES - 1.0f;
				const auto burst = [&](Entity emitter, float count, float lift, float forward) {
					// Clear of the sheet. A picture fades out where water is close behind it, so spray
					// right at the foot would show in the gaps of the sheet alone and seem to stand
					// behind it.
					const Vector3 at = source.Place + side * (across * 0.7f * source.HalfWidth) +
									   source.Out * (0.4f + 0.6f * Roll(spray));
					const Vector3 up = cloud.Up * (thrown * lift * (0.4f + 0.6f * Roll(spray)));
					Burst(
						store,
						spray,
						emitter,
						Whole(spray, count * force / FALL_PLACES),
						at,
						up + source.Out * (thrown * forward * Roll(spray))
					);
				};
				// No white clumps, which a stream that never stops would show as puffs.
				burst(cloud.Drops, FALL_DROPS, 0.9f, 0.3f);
				burst(cloud.Mist, FALL_MIST, 0.25f, 0.15f);
			}
		}

		// @param away Metres from the eye.
		void ThrowStrike(
			ecs::Store &store,
			WaterSpray &spray,
			const SprayCloud &cloud,
			const water::SpraySource &source,
			float away
		) {
			const float thins = away / STRIKE_HALF_AT, force = source.Struck * source.Shown;
			const float many = force / (1.0f + thins * thins);
			const Vector3 side = source.Out.Cross(cloud.Up);
			// The sheet stands highest at one place and falls off to both sides, and it is higher at
			// one piece of the rock than at the next.
			const float peak = Roll(spray) * 1.2f - 0.6f;
			const float lift = std::min(STRIKE_LIFT + STRIKE_LIFTS * source.Rise, STRIKE_LIFTS_MOST) *
							   (0.45f + 0.55f * std::min(force, 1.0f)) * (0.65f + 0.45f * Roll(spray));
			for (int place = 0; place < STRIKE_PLACES; place++) {
				const float across = (static_cast<float>(place) + Roll(spray)) * 2.0f / STRIKE_PLACES - 1.0f;
				const Vector3 at = source.Place + side * (across * source.HalfWidth) + source.Out * 0.4f;
				const float off = (across - peak) / 0.5f;
				const float share = 0.3f + 0.7f * std::exp(-off * off);
				// Up the face and back over the sea. The speeds of the emitters are added to it, so
				// that there is water all the way from the foot to the tip.
				const float rise = lift * share * (0.75f + 0.25f * Roll(spray));
				const Vector3 velocity = cloud.Up * rise + source.Out * (rise * 0.2f);
				Burst(store, spray, cloud.White, Whole(spray, STRIKE_WHITE * many), at, velocity * 0.8f);
				// The finest are thrown furthest.
				Burst(store, spray, cloud.Drops, Whole(spray, STRIKE_DROPS * many), at, velocity);
				Burst(store, spray, cloud.Mist, Whole(spray, STRIKE_MIST * many), at, velocity * 0.45f);
			}
		}

		water::SprayEye EyeOf(const SprayView &view) {
			water::SprayEye eye{view.Place.Position, view.Place.LookVector(), -1.0f};
			// With parallel rays what is near is seen from anywhere, so it looks all round.
			if (scene::HasVanishingPoint(view.Camera)) {
				const float half = std::tan(view.Camera.FieldOfViewRadians * 0.5f);
				eye.CosHalf = 1.0f / std::sqrt(1.0f + half * half * (1.0f + view.Aspect * view.Aspect));
			}
			return eye;
		}
	}

	void RegisterWaterSpray() {
		ecs::Components::Register<WaterSprayEmitter>("game.WaterSprayEmitter");
		// What one machine sees. A load begins again.
		ecs::Components::Register<WaterSpray>(
			"game.WaterSpray",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				std::fill_n(static_cast<WaterSpray *>(destination), count, WaterSpray{});
			}
		);
	}

	void StepWaterSpray(ecs::Store &store, const SprayView &view, float seconds) {
		const auto *held = store.Resource<WaterSpray>();
		// Only a machine that draws has particles.
		if (store.Resource<effects::ParticleSystem>() == nullptr) return;
		if (store.CountMatching<scene::WaterBody>() == 0 && (held == nullptr || held->Clouds.empty())) return;
		ENGINE_PROFILE_CAT("water spray", core::ProfileCategory::Particles);
		if (held == nullptr || held->Collector == nullptr) {
			// A world that was loaded may have emitters of the run it was saved in.
			std::vector<Entity> left;
			store.Each<const WaterSprayEmitter>([&](Entity entity, const WaterSprayEmitter &) {
				left.push_back(entity);
			});
			for (const Entity emitter : left)
				Drop(store, emitter);
			WaterSpray fresh;
			fresh.Collector = std::make_shared<water::SprayCollector>();
			store.SetResource(std::move(fresh));
		}
		// Out of the store while it is worked on, because an emitter may move the resource.
		WaterSpray spray = std::move(*store.ResourceMutable<WaterSpray>());
		std::erase_if(spray.Clouds, [&](const SprayCloud &cloud) {
			if (store.Alive(cloud.Body)) return false;
			Drop(store, cloud.White);
			Drop(store, cloud.Drops);
			Drop(store, cloud.Mist);
			return true;
		});
		ENGINE_DELTA("game.water.spray.step");
		const water::SprayEye eye = EyeOf(view);
		if (view.Edited) {
			// The water of a tick would never see an edit. No fading, because the next view in
			// turn may look elsewhere.
			const water::WaterField edited =
				water::CompileWater(store, water::WaterSeconds(store), scene::TerrainWait::Never);
			spray.Collector->Step(store, edited, std::span(&eye, 1), 1.0f);
		} else {
			spray.Collector->Step(store, water::CurrentWater(store), std::span(&eye, 1), seconds);
		}

		std::erase_if(spray.Alive, [&](Thrown &thrown) {
			thrown.Left -= std::max(seconds, 0.0f);
			if (thrown.Left > 0.0f) return false;
			spray.Count -= thrown.Count;
			return true;
		});
		std::erase_if(spray.Shades, [&](FallShade &shade) {
			shade.Left -= std::max(seconds, 0.0f);
			return shade.Left <= 0.0f;
		});
		spray.Since = std::min(spray.Since + std::max(seconds, 0.0f), 2.0f / FALL_BURSTS);
		const std::span<const water::SpraySource> shown = spray.Collector->Sources();
		// The turn of the falls stays until a view has one in sight, so that of two views no
		// one has them all.
		const bool falls =
			spray.Since >= 1.0f / FALL_BURSTS &&
			std::ranges::find(shown, water::SprayKind::Fall, &water::SpraySource::Kind) != shown.end();
		if (falls) spray.Since -= 1.0f / FALL_BURSTS;
		// Only what throws in this step. In most steps nothing does.
		std::vector<water::SpraySource> throwing;
		for (const water::SpraySource &source : shown)
			if (source.Kind == water::SprayKind::Fall ? falls : source.Struck > 0.0f)
				throwing.push_back(source);
		if (!throwing.empty()) {
			ENGINE_PROFILE_CAT("water.spray-throw", core::ProfileCategory::Particles);
			std::ranges::sort(throwing, {}, [&](const water::SpraySource &source) {
				return (source.Place - eye.Place).MagnitudeSquared();
			});
			const scene::WorldGravity world = scene::WorldGravityOf(store);
			const scene::WorldLighting lighting = scene::LightingOf(store);
			const core::Color3 sunless = SunlessShare(lighting);
			for (const water::SpraySource &source : throwing) {
				SprayCloud *cloud = CloudOf(
					store,
					spray,
					source.Body,
					source.Kind,
					LightOn(store, spray, source, world.UpAt(source.Place), lighting.Direction * -1.0f),
					sunless
				);
				if (cloud == nullptr) continue;
				Stand(store, *cloud, world.UpAt(source.Place));
				if (source.Kind == water::SprayKind::Fall)
					ThrowFall(store, spray, *cloud, source);
				else
					ThrowStrike(store, spray, *cloud, source, (source.Place - eye.Place).Magnitude());
			}
		}
		*store.ResourceMutable<WaterSpray>() = std::move(spray);
	}

	size_t WaterSpraySources(const ecs::Store &store) {
		const auto *spray = store.Resource<WaterSpray>();
		return spray != nullptr && spray->Collector != nullptr ? spray->Collector->Sources().size() : 0;
	}

	void RegisterWaterSpraySystem(ecs::Scheduler &scheduler) {
		scheduler.Add(
			"water.spray",
			ecs::Phase::Simulation,
			[](ecs::Store &store) {
				const auto *active = store.Resource<scene::ActiveCamera>();
				if (active == nullptr || !store.Alive(active->Entity)) return;
				const auto *camera = store.Get<scene::Camera>(active->Entity);
				const auto *placed = store.Get<scene::Transform>(active->Entity);
				if (camera == nullptr || placed == nullptr) return;
				StepWaterSpray(
					store,
					{placed->Frame, *camera, active->AspectRatio},
					static_cast<float>(store.Time().Delta)
				);
			},
			// Its bursts are to be born in the tick that asks for them.
			ecs::SystemOrder{{}, {}, {"refresh-emitters-after-scripts"}}
		);
		scheduler.SetCategory("water.spray", core::ProfileCategory::Particles);
	}
}
