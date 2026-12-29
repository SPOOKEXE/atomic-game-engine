// A component, its description, a script class and its properties.
// Pattern: mono.engine/scene/src/vehicles/Seats.cpp (RegisterSeatComponent, RegisterSeatClass)
// and mono.engine/scene/src/characters/MotionMatching.cpp (ClampedProperty).

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>

#include <array>

namespace example {

	// Eight bytes and no padding, so the generated serialiser may copy it raw.
	struct Lamp {
		float Brightness = 1.0f;
		float Radius = 8.0f;
	};

	constexpr engine::ecs::ComponentDoc LAMP_COMPONENT_DOCS[] = {
		{"example.Lamp", "How bright a lamp is and how far it reaches."},
	};

	constexpr engine::ecs::PropertyDoc LAMP_DOCS[] = {
		{"Brightness", "How bright the lamp is, 0 to 10."},
		{"Radius", "Reach in metres."},
	};

	void RegisterLampComponent() {
		engine::ecs::Components::Register<Lamp>("example.Lamp");
		engine::ecs::Components::Document(LAMP_COMPONENT_DOCS);
	}

	void RegisterLampClass() {
		using engine::ecs::Classes;
		using engine::ecs::Components;
		const engine::ecs::ClassId lamp = Classes::Register(
			"Lamp", Classes::RegisterInstanceRoot(), std::array{Components::Of<Lamp>()}
		);
		Classes::ClampedProperty<&Lamp::Brightness, 0.0f, 10.0f>(lamp, "Brightness");
		Classes::Property<&Lamp::Radius>(lamp, "Radius");
		Classes::Document(lamp, LAMP_DOCS);
	}

	// An instance is an entity of the class, and a property is a view of the column.
	bool SetBrightness(engine::ecs::Store &store, float value) {
		const engine::ecs::ClassId lamp = engine::ecs::Classes::Find(engine::core::Name("Lamp"));
		const engine::ecs::Entity instance = store.CreateInstance(lamp, "Porch");
		return store.SetProperty(instance, engine::core::Name("Brightness"), &value, sizeof value);
	}
}
