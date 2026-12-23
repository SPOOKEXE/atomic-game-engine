// What the particles of an interface cost a frame on the thread that compiles it:
// the step, and the copy the interface pass draws from. The passes over nothing are
// the point of the first two, since every client makes them every frame.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/testing/Bench.hpp>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

TEST_SUITE_ID("engine.effects.bench.interface_particles")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::effects::ParticleEmitter;
using engine::testing::Consume;

namespace interface_particles_bench {
	constexpr size_t MOST = engine::effects::MAX_INTERFACE_EMITTER_PARTICLES;

	struct World {
		Store Rows{"effects.bench.interface_particles"};
		engine::gui::CompileRequest Request;
		engine::gui::Compiled List;
		engine::effects::InterfaceParticleFrame Frame;
		double Seconds = 10.0;

		Entity Make(const char *type, Entity parent) {
			const Entity made = Rows.CreateInstance(engine::ecs::Classes::Find(Name(type)));
			Rows.SetParent(made, parent);
			return made;
		}

		// `emitters` panels with one emitter each, brought to `particles` alive in all. It
		// throws if they are not: a pool that is full refuses some without a word here.
		World(size_t panels, size_t emitters, size_t particles) {
			engine::effects::RegisterEffectClasses();
			Request.Display.Width = 1920.0f;
			Request.Display.Height = 1080.0f;
			const Entity container =
				Rows.CreateInstance(engine::ecs::Classes::Find(Name("Instance")), "StarterGui");
			const Entity screen = Make("ScreenGui", container);
			for (size_t index = 0; index < panels; index++) {
				const Entity panel = Make("Frame", screen);
				auto &element = *Rows.GetMutable<engine::gui::Element>(panel);
				element.Position = {0.0f, float(index % 16) * 110.0f, 0.0f, float(index / 16) * 60.0f};
				element.Size = {0.0f, 100.0f, 0.0f, 50.0f};
				if (index >= emitters) continue;
				const Entity emitter = Make("ParticleEmitter2D", panel);
				auto &settings = *Rows.GetMutable<ParticleEmitter>(emitter);
				settings.Lifetime = {1.0f, 1.0f};
				// Each lives a second. A block of the most rows is kept full.
				const size_t each = particles / emitters;
				settings.Rate = float(each) * (each == MOST ? 1.1f : 1.0f);
			}
			size_t live = 0;
			for (int step = 0; step < 90; step++)
				live = Step();
			if (live * 25 > particles * 26 || live * 25 < particles * 24)
				throw std::runtime_error(
					"wanted " + std::to_string(particles) + " particles and has " + std::to_string(live)
				);
		}

		size_t Step() {
			Seconds += 1.0 / 60.0;
			List.Rebuild(Rows, Request);
			return Draw();
		}

		size_t Draw() {
			engine::effects::AdvanceInterfaceParticles(
				Rows, List.Commands(), List.Signature(), Seconds, Frame
			);
			return Frame.Particles.size();
		}
	};

	size_t Frames(World &world, size_t count) {
		size_t drawn = 0;
		for (size_t index = 0; index < count; index++) {
			world.Seconds += 1.0 / 60.0;
			drawn += world.Draw();
		}
		return drawn;
	}
}

using interface_particles_bench::Frames;
using interface_particles_bench::World;

BENCH("an interface of 256 panels and no emitter, a frame", 1000) {
	static World world(256, 0, 0);
	Consume(Frames(world, 1000));
}

BENCH("16 emitters of 20 particles, a frame", 200) {
	static World world(256, 16, 320);
	Consume(Frames(world, 200));
}

BENCH("16 emitters of 250 particles, a frame", 100) {
	static World world(256, 16, 4000);
	Consume(Frames(world, 100));
}

BENCH("64 emitters of 400 particles, a frame", 20) {
	static World world(256, 64, 25600);
	Consume(Frames(world, 20));
}

BENCH("8 emitters of 4,096 particles, a full pool, a frame", 20) {
	static World world(256, 8, 8 * interface_particles_bench::MOST);
	Consume(Frames(world, 20));
}
