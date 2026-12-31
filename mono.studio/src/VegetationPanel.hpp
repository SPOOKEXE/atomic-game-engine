#pragma once

// What the Vegetation panel remembers between frames. Layers and species are read
// from the world each frame it is open.

#include "VegetationLayers.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/vegetation/Authoring.hpp>
#include <engine/vegetation/Species.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace studio {

	// Grows the edited species on a worker, for a picture of it.
	class PlantPreview {
	  public:
		// Asks for one plant. The newest request wins, and one already grown or
		// growing is not grown again.
		void Request(
			const engine::vegetation::SpeciesRecipe &recipe,
			const engine::vegetation::PlantOptions &options,
			size_t level
		);

		// Takes a finished plant into `World()` and starts the next. Called while
		// the panel is open.
		void Poll();

		// Gives up what is growing, before the job system stops.
		void Stop();

		// The store that holds the plant's mesh, for the renderer to read.
		engine::ecs::Store &World() {
			return *Store;
		}
		// The mesh as a part names it. Invalid until something has grown.
		engine::core::Name Mesh() const {
			return Content;
		}
		engine::core::Vector3 HalfExtent() const {
			return Half;
		}
		size_t Triangles() const {
			return Count;
		}
		float Milliseconds() const {
			return Took;
		}
		bool Growing() const {
			return Work.has_value() || Next.has_value();
		}
		// Moves when another plant is ready to be drawn.
		uint64_t Revision() const {
			return Ready;
		}

	  private:
		struct Order {
			engine::vegetation::SpeciesRecipe Recipe;
			engine::vegetation::PlantOptions Options;
			size_t Level = 0;
			uint64_t Key = 0;
		};
		struct Grown {
			engine::vegetation::GrownMesh Plant;
			float Milliseconds = 0.0f;
		};
		struct Job {
			engine::parallel::Arrival<Grown> Result{"a plant"};
			// Last, so it has ended before the result goes.
			engine::parallel::TaskScope Scope{
				"studio.plant-preview",
				engine::parallel::TaskLane::Background,
				engine::core::ProfileCategory::Render
			};
		};

		std::unique_ptr<engine::ecs::Store> Store;
		engine::ecs::Entity Holder;
		engine::core::Name Content;
		engine::core::Vector3 Half;
		size_t Count = 0;
		float Took = 0.0f;
		uint64_t Ready = 0;
		// The newest request, by content, so the same one is not made twice.
		uint64_t Asked = 0;
		std::optional<Order> Next;
		std::optional<Job> Work;
	};

	struct VegetationPanel {
		// The layer whose species and climate are shown, or null for none.
		engine::ecs::Entity Layer;
		std::string Mask;

		// The species in the editor, and the recipe being edited. The draft
		// follows the world until a widget changes it.
		std::string Species;
		std::optional<engine::vegetation::SpeciesRecipe> Draft;
		std::string SpeciesFilter;
		std::string Status;

		PlantPreview Plant;
		int Seed = 1;
		float Age = 1.0f;
		int Level = 0;
		// Radians the picture is turned. Dragging it turns the plant.
		float Orbit = 0.6f;

		// Whether the preview slot has something new to draw.
		bool PictureWanted = false;
		uint64_t PicturedRevision = 0;
		float PicturedOrbit = 0.0f;
		// Two captures, so the one on screen is never the one being replaced.
		std::array<engine::core::Name, 2> Pictures{};
		int PictureShown = -1;
		void *PictureHandle = nullptr;
		uint32_t PictureAge = 0;
		// Of `StockShaderReady`: there while the plants' shader is waited for, and why none came.
		std::unique_ptr<engine::ecs::Store> ShaderWorld;
		std::string ShaderError;

		bool ShowClimate = false;
		float ClimateExtent = 256.0f;
		std::array<ClimatePicture, CLIMATE_MAPS> Climate;
		std::array<void *, CLIMATE_MAPS> ClimateHandles{};
		// What `Climate` was drawn from.
		std::optional<engine::vegetation::VegetationLayer> ClimateLayer;
		engine::world::WorldPoint ClimateCentre;
		float ClimateDrawnExtent = 0.0f;
	};
}
