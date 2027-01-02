#pragma once

// Studio's bake of `LightProbeVolume`s and `ReflectionProbe`s, one after another and a little each
// frame.
//
// It traces in the view a panel draws of the volume's world, so a world nobody looks at waits. An
// edit starts the volume under way again by itself, since the picture is of the world as it is.
// A volume here is either of the two.

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/render/SceneLight.hpp>
#include <engine/render/raytrace/ProbeBake.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/scene/environment/ReflectionProbe.hpp>
#include <engine/world/World.hpp>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace engine::ecs {
	class Store;
}
namespace engine::render {
	class Renderer;
	struct View;
}

namespace studio {
	class CommandLog;

	struct LightProbeBaking {
		struct Asked {
			engine::world::WorldId World;
			engine::ecs::Entity Volume;
			bool operator==(const Asked &) const = default;
		};
		// The first of them is under way.
		std::vector<Asked> Queue;
		std::optional<engine::render::ProbeBake> Bake;
		// What the first was when its bake began.
		engine::core::CFrame Frame;
		// arch-waiver ecs-copy: what the bake was asked for, to see an edit of the volume and begin again.
		std::variant<engine::scene::LightProbes, engine::scene::ReflectionProbe> Probes;

		// The picture that is done and has still to be put in the world.
		std::string Content;
		std::vector<std::byte> Bytes;

		// How the last ones went, for the panel and the tools.
		uint32_t Finished = 0, Failed = 0;
		std::string Status;

		std::vector<engine::scene::DrawInstance> Rows;
		std::vector<engine::render::SceneLight> Lights;

		bool Wants(engine::world::WorldId world) const {
			return !Queue.empty() && Queue.front().World == world && Bytes.empty();
		}
		bool Holds(const Asked &asked) const;
		// From 0 to 1 of the one under way.
		float Progress() const {
			return Bake ? Bake->Progress() : 0.0f;
		}

		// Puts one at the end, or does nothing for one that waits already.
		void Ask(engine::world::WorldId world, engine::ecs::Entity volume);
		// Puts every volume of a world at the end. Returns how many it has.
		size_t AskAll(engine::world::WorldId world, const engine::ecs::Store &store);
		void Cancel();

		// Goes on with the first in `drawn`, the view a panel has just been given of its world.
		void Step(
			engine::render::Renderer &renderer,
			engine::ecs::Store &store,
			std::string_view world,
			const engine::render::View &drawn
		);

		// Drops the first, with why.
		void Drop(std::string why);

		// Writes the picture that is done under `baked` and names it on its volume, as one edit of an
		// open recording. The queue goes on either way.
		bool Land(
			engine::ecs::Store &store,
			CommandLog &commands,
			const std::filesystem::path &baked,
			std::string &error
		);
	};
}
