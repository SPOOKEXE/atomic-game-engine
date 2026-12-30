#pragma once

// Bakes the light of a `LightProbeVolume`: rays from every probe through the world as it stands,
// and what comes of them as the picture `LightProbes::Baked` names.
//
//     render::ProbeBake bake(frame, probes);
//     while (bake.Advance(renderer, view) == render::ProbeBakePhase::Working) DrawAFrame();
//     if (bake.Phase() == render::ProbeBakePhase::Done) Store(bake.Picture());
//
// The view says which world and which light, and its rows are what is there: hand over only what
// stands still. It is lit by the sun, the lamps, what shines by itself and the flat light of the
// world as its sky, so an open place comes out as bright as it is without probes.
//
// @tier L12 · client

#include <engine/assets/Texture.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/scene/environment/BouncedLight.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}
namespace engine::scene {
	struct DrawInstance;
}

namespace engine::render {
	class Renderer;
	struct View;

	// How much light a bake follows, and from which seed.
	struct ProbeBakeSettings {
		// Paths through each of the 64 ways round a probe.
		uint32_t Samples = 256;
		// Surfaces light may scatter at on its way to a probe.
		uint32_t Bounces = 6;
		uint32_t Seed = 1;
	};

	enum class ProbeBakePhase : uint8_t {
		Working,
		Done,
		// The device cannot trace the world, or the world never stood still.
		Failed,
	};

	// One bake of a field of light probes, a slice a frame until `ProbeBakePhase::Done`.
	class ProbeBake {
	  public:
		ProbeBake(
			const core::CFrame &frame, const scene::LightProbes &probes, ProbeBakeSettings settings = {}
		);

		// Traces some more, waits for it, and returns within a few hundredths of a second once the
		// world is there. A world that changed starts it again.
		ProbeBakePhase Advance(Renderer &renderer, const View &view);

		ProbeBakePhase Phase() const {
			return State;
		}
		// From 0 to 1.
		float Progress() const;
		uint32_t Probes() const {
			return Grid.Total();
		}
		// How many of them stand inside of something and give no light. Known once it is done.
		uint32_t Buried() const {
			return BuriedProbes;
		}
		// Empty until it is done.
		const assets::TextureData &Picture() const {
			return Baked;
		}

	  private:
		core::CFrame Frame;
		scene::ProbeGrid Grid;
		ProbeBakeSettings Settings;
		ProbeBakePhase State = ProbeBakePhase::Working;
		// Metres, past which a distance is not told apart.
		float Farthest = 0.0f;
		std::vector<float> Distances;
		uint32_t Traced = 0, Step = 1, Restarts = 0, BuriedProbes = 0;
		assets::TextureData Baked;
	};

	// Leaves in `rows` what stands still and has not come from elsewhere: no simulated body, nothing
	// with a skeleton, no copy of another world's thing.
	void StillRows(
		const ecs::Store &store,
		core::Name world,
		std::span<const scene::DrawInstance> all,
		std::vector<scene::DrawInstance> &rows
	);

	// A name for the picture of these probes in this view, `light/<world>/<number>.atex`, which is
	// another one as soon as something the light depends on has changed.
	std::string LightProbeContent(
		std::string_view world, const View &view, const core::CFrame &frame, const scene::LightProbes &probes
	);

	// The picture of probes from what they saw: for each a tile of 8 by 8 ways as `TraceProbes`
	// lays them out, `row` tiles a row, with the light in one and the distances in the other.
	//
	// @param farthest The distance a way has that met nothing.
	// @param buried How many are taken to stand inside of something.
	assets::TextureData ProbePictureFrom(
		uint32_t probes,
		uint32_t row,
		const std::vector<float> &light,
		const std::vector<float> &distances,
		float farthest,
		uint32_t &buried
	);
}
