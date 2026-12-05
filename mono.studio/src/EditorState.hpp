#pragma once

// The `Editor` members whose types are heavy headers, owned in one place so
// `studio/Editor.hpp` can forward-declare them.
//
// `Editor` keeps a reference to each by its old name, so call sites read
// `Renderer.X` and `FreeEyes[i]` as before. Include this from a file that
// needs one of the nested types (`FreeEye`, `PreviewedTrack`); a file that
// only calls the renderer includes `engine/render/Renderer.hpp` instead.
//
// @tier L13 · client

#include <engine/render/Renderer.hpp>
#include <engine/render/SurfaceView.hpp>
#include <engine/render/diagnostics/RuntimeDiagnostics.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/portals/WormholeRider.hpp>

#include <studio/Editor.hpp>
#include <unordered_map>
#include <vector>

namespace studio {

	// One panel's free camera ride through wormhole mouths in `World`.
	struct Editor::FreeEye {
		WorldId World;
		engine::scene::FreeEyeRide Ride;
	};

	// One animation track's last seen authored row and its previewed copy.
	struct Editor::PreviewedTrack {
		engine::scene::AnimationTrack Authored;
		engine::scene::AnimationTrack Preview;
	};

	struct EditorState {
		engine::render::Renderer Renderer;
		std::vector<engine::render::SurfaceView> Surfaces;
		std::unordered_map<engine::core::Name, engine::render::ParticleFrame> ParticleFrames;
		std::unordered_map<engine::core::Name, std::unordered_map<Entity, Editor::PreviewedTrack>>
			AnimationPreviews;
		std::vector<Editor::FreeEye> FreeEyes;
		std::vector<engine::scene::DrawInstance> DrawnInstances;
		std::vector<engine::scene::DrawInstance> FrozenVisibleInstances;
		engine::render::LightPathGeometry LightPathProbes;
	};
}
