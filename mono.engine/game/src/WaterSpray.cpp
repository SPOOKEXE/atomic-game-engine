#include <engine/core/Profiling.hpp>
#include <engine/core/math/Noise.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/game/WaterSpray.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/environment/WaterBody.hpp>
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
		constexpr float FALL_DROPS = 8.0f;
		constexpr float FALL_MIST = 1.6f;
		//@}
		// What the strongest wave throws at once from each of the places along its rock.
		//@{
		constexpr int STRIKE_PLACES = 6;
		constexpr float STRIKE_DROPS = 20.0f;
		constexpr float STRIKE_MIST = 0.8f;
		//@}
		// Rows for all sources together: bursts a second, times drops, times seconds alive.
		//@{
		constexpr uint32_t DROP_ROWS = 3072;
		constexpr uint32_t MIST_ROWS = 1536;
		//@}

		// The emitters of one body, both in the colour of its foam.
		struct SprayCloud {
			Entity Body;
			Entity Drops;
			Entity Mist;
			core::Color3 Colour;
		};

		struct WaterSpray {
			std::shared_ptr<water::SprayCollector> Collector;
			std::vector<SprayCloud> Clouds;
			// Seconds since the last bursts of the falls.
			float Since = 0.0f;
			// Told on for each burst, so that no two are alike.
			uint64_t Dice = 0;
		};

		// A share of one, another each time.
		float Roll(WaterSpray &spray) {
			return static_cast<float>(core::math::noise::Mix(++spray.Dice) >> 40) * 0x1p-24f;
		}

		// A whole number that is `amount` on average, so that a weak source throws now and then.
		uint32_t Whole(WaterSpray &spray, float amount) {
			return static_cast<uint32_t>(std::max(amount, 0.0f) + Roll(spray));
		}

		effects::ParticleEmitter DropsOf(const core::Color3 &colour) {
			effects::ParticleEmitter drops;
			drops.Rate = 0.0f;
			drops.Colour = core::ColorSequence{colour};
			drops.Size = core::NumberSequence{0.1f};
			// Four centimetres wide and 28 long, and rounder with time: water that is torn off
			// is strings before it is drops.
			drops.Squash = core::NumberSequence{1.8f};
			drops.Squash.Keypoints[1].Value = 0.4f;
			drops.Orientation = effects::ParticleOrientation::VelocityParallel;
			drops.Transparency = core::NumberSequence{0.25f};
			drops.Transparency.Keypoints[1].Value = 1.0f;
			drops.Lifetime = {0.6f, 1.3f};
			drops.Speed = {0.5f, 3.5f};
			drops.SpreadAngle = {40.0f, 40.0f};
			drops.Acceleration = {0.0f, -9.81f, 0.0f};
			drops.Drag = 0.4f;
			drops.LightInfluence = 1.0f;
			drops.SoftParticles = true;
			return drops;
		}

		effects::ParticleEmitter MistOf(const core::Color3 &colour) {
			effects::ParticleEmitter mist;
			mist.Rate = 0.0f;
			mist.Colour = core::ColorSequence{colour};
			mist.Size = core::NumberSequence{0.5f};
			mist.Size.Keypoints[1].Value = 2.4f;
			// It comes in as it goes out, or each puff would show its birth. Quickly, or a puff
			// that is thrown up would first be seen in the air.
			mist.Transparency.Keypoints[0] = {0.0f, 1.0f};
			mist.Transparency.Keypoints[1] = {0.06f, 0.86f};
			mist.Transparency.Keypoints[2] = {1.0f, 1.0f};
			mist.Transparency.Count = 3;
			mist.Lifetime = {1.6f, 3.0f};
			mist.Speed = {0.1f, 0.7f};
			mist.SpreadAngle = {60.0f, 60.0f};
			mist.Rotation = {0.0f, 360.0f};
			mist.Drag = 1.2f;
			mist.Acceleration = {0.0f, -0.4f, 0.0f};
			mist.LightInfluence = 1.0f;
			mist.SoftParticles = true;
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

		// The emitters of a body, made when it first sprays.
		SprayCloud *CloudOf(ecs::Store &store, WaterSpray &spray, Entity body) {
			const auto *look = store.Get<scene::WaterAppearance>(body);
			const core::Color3 colour =
				look != nullptr ? look->FoamColour : scene::WaterAppearance{}.FoamColour;
			auto held = std::ranges::find(spray.Clouds, body, &SprayCloud::Body);
			if (held == spray.Clouds.end()) {
				const SprayCloud cloud{
					body,
					MakeEmitter(store, DropsOf(colour), DROP_ROWS),
					MakeEmitter(store, MistOf(colour), MIST_ROWS),
					colour
				};
				if (cloud.Drops == ecs::NULL_ENTITY || cloud.Mist == ecs::NULL_ENTITY) {
					Drop(store, cloud.Drops);
					Drop(store, cloud.Mist);
					return nullptr;
				}
				held = spray.Clouds.insert(held, cloud);
			}
			if (held->Colour != colour) {
				held->Colour = colour;
				store.Set(held->Drops, DropsOf(colour));
				store.Set(held->Mist, MistOf(colour));
			}
			return &*held;
		}

		void Burst(
			ecs::Store &store, Entity emitter, uint32_t count, const Vector3 &place, const Vector3 &velocity
		) {
			if (count > 0)
				(void)effects::EmitParticlesAt(
					store, emitter, count, {.Position = place, .Velocity = velocity, .Placed = true}
				);
		}

		void ThrowFall(
			ecs::Store &store, WaterSpray &spray, const SprayCloud &cloud, const water::SpraySource &source
		) {
			const float force = source.Strength * source.Shown;
			const Vector3 side{-source.Out.Z, 0.0f, source.Out.X};
			const auto along = [&] {
				return source.Place + side * ((Roll(spray) * 2.0f - 1.0f) * source.HalfWidth) +
					   source.Out * (Roll(spray) * 0.8f);
			};
			// What falls further comes down faster and is thrown higher, up to a fifth of its fall.
			const float thrown = std::sqrt(2.0f * 9.81f * std::min(source.Height, 20.0f) * 0.2f);
			const Vector3 up{0.0f, thrown * (0.4f + 0.6f * Roll(spray)), 0.0f};
			Burst(
				store,
				cloud.Drops,
				Whole(spray, FALL_DROPS * force),
				along(),
				up + source.Out * (thrown * 0.4f * Roll(spray))
			);
			Burst(
				store,
				cloud.Mist,
				Whole(spray, FALL_MIST * force),
				along() + Vector3{0.0f, 0.3f, 0.0f},
				up * 0.5f + source.Out * (thrown * 0.3f)
			);
		}

		void ThrowStrike(
			ecs::Store &store, WaterSpray &spray, const SprayCloud &cloud, const water::SpraySource &source
		) {
			const float force = source.Struck * source.Shown;
			const Vector3 side{-source.Out.Z, 0.0f, source.Out.X};
			for (int place = 0; place < STRIKE_PLACES; place++) {
				const float across = (static_cast<float>(place) + Roll(spray)) * 2.0f / STRIKE_PLACES - 1.0f;
				const Vector3 at = source.Place + side * (across * source.HalfWidth) + source.Out * 0.2f;
				// Up the face and back over the sea, some of it hardly at all, or the whole fan
				// would leave the water behind. Mist hangs where the drops have gone from.
				const float rise = (3.0f + 6.0f * std::min(force, 1.0f)) * (0.2f + 0.8f * Roll(spray));
				const Vector3 velocity = Vector3{0.0f, rise, 0.0f} + source.Out * (rise * 0.2f);
				Burst(store, cloud.Drops, Whole(spray, STRIKE_DROPS * force), at, velocity);
				Burst(store, cloud.Mist, Whole(spray, STRIKE_MIST * force), at, velocity * 0.3f);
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
			Drop(store, cloud.Drops);
			Drop(store, cloud.Mist);
			return true;
		});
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

		spray.Since = std::min(spray.Since + std::max(seconds, 0.0f), 2.0f / FALL_BURSTS);
		const std::span<const water::SpraySource> sources = spray.Collector->Sources();
		// The turn of the falls stays until a view has one in sight, so that of two views no
		// one has them all.
		const bool falls =
			spray.Since >= 1.0f / FALL_BURSTS &&
			std::ranges::find(sources, water::SprayKind::Fall, &water::SpraySource::Kind) != sources.end();
		if (falls) spray.Since -= 1.0f / FALL_BURSTS;
		for (const water::SpraySource &source : sources) {
			const bool fall = source.Kind == water::SprayKind::Fall;
			if (fall ? !falls : source.Struck <= 0.0f) continue;
			const SprayCloud *cloud = CloudOf(store, spray, source.Body);
			if (cloud == nullptr) continue;
			if (fall)
				ThrowFall(store, spray, *cloud, source);
			else
				ThrowStrike(store, spray, *cloud, source);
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
