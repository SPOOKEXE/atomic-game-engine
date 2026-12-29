// What a world of playing effects costs a tick, apart from the particles they
// ask for. An effect walks its own events each tick, so the cost is meant to
// follow how many play and not how many the world holds.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Bench.hpp>

#include <cstddef>
#include <memory>

TEST_SUITE_ID("engine.effects.bench.visual_effects")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::effects::EffectEvent;
using engine::effects::EffectTrigger;
using engine::effects::ParticleEmitter;
using engine::effects::VisualEffect;
using engine::testing::Consume;

namespace effect_bench {
	constexpr float STEP = 1.0f / 60.0f;

	Entity Make(Store &store, const char *type, Entity parent) {
		const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name(type)));
		store.SetParent(made, parent);
		return made;
	}

	EffectEvent &AddEvent(Store &store, Entity effect, Entity target) {
		EffectEvent &event = *store.GetMutable<EffectEvent>(Make(store, "EffectEvent", effect));
		event.Target = target;
		return event;
	}

	// `count` looped effects of eight events: a lamp and a beam that come and go,
	// a burst a second, and five that wait for later in the loop. `playing` of
	// them play.
	std::unique_ptr<Store> Build(size_t count, size_t playing) {
		engine::effects::RegisterEffectClasses();
		auto store = std::make_unique<Store>("effects.bench.visual_effects");
		engine::effects::InstallParticles(*store, static_cast<uint32_t>(playing) * 16 + 8192);
		store->ResourceMutable<engine::effects::ParticleSystem>()->DeviceStepped = true;
		for (size_t index = 0; index < count; ++index) {
			engine::scene::PartDesc desc;
			desc.Simulated = false;
			const Entity part = engine::scene::MakePart(*store, desc);
			const Entity effect = Make(*store, "VisualEffect", part);
			VisualEffect &authored = *store->GetMutable<VisualEffect>(effect);
			authored.AutoPlay = false;
			authored.Looped = true;
			authored.Duration = 1.0f;
			const Entity light = Make(*store, "PointLight", part);
			const Entity beam = Make(*store, "Beam", part);
			const Entity emitter = Make(*store, "ParticleEmitter", part);
			ParticleEmitter &settings = *store->GetMutable<ParticleEmitter>(emitter);
			settings.Rate = 0.0f;
			settings.Lifetime = {0.5f, 0.5f};
			AddEvent(*store, effect, light).Duration = 0.5f;
			AddEvent(*store, effect, beam).Duration = 0.5f;
			AddEvent(*store, effect, emitter).Count = 4;
			for (int wait = 0; wait < 5; ++wait) {
				EffectEvent &event = AddEvent(*store, effect, emitter);
				event.Time = 0.9f;
				event.Count = 0;
			}
			if (index < playing) (void)engine::effects::PlayEffect(*store, effect, 0.0);
		}
		return store;
	}

	size_t Frame(Store &store) {
		store.ClearChanges();
		const size_t playing = engine::effects::StepEffects(store, STEP);
		engine::effects::RefreshEmitters(store);
		(void)engine::effects::StepParticles(store, STEP);
		return playing;
	}

	// The same world with its effects left out of the step, to take away from the rows above.
	size_t ParticlesAlone(Store &store) {
		store.ClearChanges();
		engine::effects::RefreshEmitters(store);
		return engine::effects::StepParticles(store, STEP).Live;
	}
}

using namespace effect_bench;

BENCH("Effects frame · 1,000 playing of 1,000", 60) {
	static const std::unique_ptr<Store> world = Build(1000, 1000);
	for (int pass = 0; pass < 60; ++pass) {
		Consume(Frame(*world));
	}
}

BENCH("Effects frame · 10 playing of 1,000", 200) {
	static const std::unique_ptr<Store> world = Build(1000, 10);
	for (int pass = 0; pass < 200; ++pass) {
		Consume(Frame(*world));
	}
}

BENCH("Effects step alone · none playing of 1,000", 1000) {
	static const std::unique_ptr<Store> world = Build(1000, 0);
	for (int pass = 0; pass < 1000; ++pass) {
		world->ClearChanges();
		Consume(engine::effects::StepEffects(*world, STEP));
	}
}

BENCH("Particles alone · 1,000 effects' emitters", 200) {
	static const std::unique_ptr<Store> world = Build(1000, 0);
	for (int pass = 0; pass < 200; ++pass) {
		Consume(ParticlesAlone(*world));
	}
}

// A burst whose every particle is followed: born and dying ones each cause
// another emitter's particles.
BENCH("Effects frame · 1,000 followed particles", 60) {
	static const std::unique_ptr<Store> world = [] {
		auto store = Build(0, 0);
		engine::scene::PartDesc desc;
		desc.Simulated = false;
		const Entity part = engine::scene::MakePart(*store, desc);
		const Entity effect = Make(*store, "VisualEffect", part);
		VisualEffect &authored = *store->GetMutable<VisualEffect>(effect);
		authored.AutoPlay = false;
		authored.Looped = true;
		authored.Duration = 1.0f;
		const Entity shells = Make(*store, "ParticleEmitter", part);
		const Entity sparks = Make(*store, "ParticleEmitter", part);
		for (const Entity emitter : {shells, sparks}) {
			ParticleEmitter &settings = *store->GetMutable<ParticleEmitter>(emitter);
			settings.Rate = 0.0f;
			settings.Lifetime = {0.9f, 0.95f};
		}
		AddEvent(*store, effect, shells).Count = 1000;
		EffectEvent &died = AddEvent(*store, effect, sparks);
		died.Trigger = EffectTrigger::ParticleDied;
		died.Source = shells;
		died.Count = 1;
		(void)engine::effects::PlayEffect(*store, effect, 0.0);
		return store;
	}();
	for (int pass = 0; pass < 60; ++pass) {
		Consume(Frame(*world));
	}
}

// A graph of effects: one star into five, and so on to 625. Every burst is an effect that a
// star of the one before it plays, so most of the 156 plays are of the last step.
BENCH("Effects frame · one star into 625 by four effects", 60) {
	static const std::unique_ptr<Store> world = [] {
		auto store = Build(0, 0);
		engine::scene::PartDesc desc;
		desc.Simulated = false;
		const Entity part = engine::scene::MakePart(*store, desc);
		Entity before = engine::ecs::NULL_ENTITY, stars = engine::ecs::NULL_ENTITY, first = before;
		for (int step = 0; step < 4; ++step) {
			const Entity effect = Make(*store, "VisualEffect", part);
			VisualEffect &authored = *store->GetMutable<VisualEffect>(effect);
			authored.AutoPlay = false;
			authored.Looped = step == 0;
			if (step == 0) authored.Duration = 1.0f;
			if (step > 0) {
				EffectEvent &pops = AddEvent(*store, before, effect);
				pops.Trigger = EffectTrigger::ParticleDied;
				pops.Source = stars;
			} else {
				first = effect;
			}
			stars = Make(*store, "ParticleEmitter", part);
			ParticleEmitter &settings = *store->GetMutable<ParticleEmitter>(stars);
			settings.Rate = 0.0f;
			settings.Lifetime = {0.2f, 0.22f};
			AddEvent(*store, effect, stars).Count = 5;
			before = effect;
		}
		(void)engine::effects::PlayEffect(*store, first, 0.0);
		return store;
	}();
	for (int pass = 0; pass < 60; ++pass) {
		Consume(Frame(*world));
	}
}
