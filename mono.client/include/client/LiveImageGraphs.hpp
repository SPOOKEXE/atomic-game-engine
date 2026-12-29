#pragma once

// The image graphs the drawn worlds use, kept installed on the renderer.
//
// The client and Studio run the same one. What a world asks for is worked out when
// one of its graphs or references changes. In between a frame only lets the renderer
// go on with evaluations that are not finished.
//
// @tier L13 · client

#include <engine/core/Name.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/world/Universe.hpp>

#include <client/GraphRefusals.hpp>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	class ImageGraphMeshUploader;
	class Renderer;
}

namespace client {
	// A world whose graphs are kept running.
	struct ImageGraphWorld {
		// Which world it is.
		engine::world::WorldId World{};
		// Who owns the graphs its instances carry.
		engine::core::Name Owner{};
		// Who owns the graphs it names as assets. None shares them between worlds.
		engine::core::Name AssetOwner{};
		// The graph references its rows name.
		std::span<const engine::core::Name> References{};
		// Nobody looks at this world now. Its graphs still get their first picture, then
		// take no new input values until a call that does not say so.
		bool Resting = false;
	};

	// The graphs of one content session.
	class LiveImageGraphs {
	  public:
		// What the program that shows the worlds lends for one call.
		struct Host {
			// Where the worlds are.
			engine::world::Universe &Worlds;
			// What evaluates and publishes the graphs.
			engine::render::Renderer &Renderer;
			// Sends the mesh attributes that graphs read.
			engine::render::ImageGraphMeshUploader &Meshes;
			// The graph files that have arrived.
			const engine::imagegraph::Content &Content;
			// Asks for an asset on behalf of an owner. Asking again costs little.
			const std::function<void(engine::core::Name asset, engine::core::Name owner)> &Request;
			// Whether an instance in an interface template that has a copy on screen
			// stands aside for the copy.
			bool SkipTemplates = false;
		};

		// Installs what changed, evaluates what is due and drops what nobody names.
		//
		// @return True when a published image changed.
		bool Refresh(const Host &host, std::span<const ImageGraphWorld> worlds);

		// How many graphs were worked out from their rows so far, new input values included. For tests.
		uint64_t DemandsBuilt() const {
			return Built;
		}

	  private:
		// One graph somebody shows, as its rows say it.
		struct Demand {
			engine::core::Name Owner{};
			// Who owns the content files it reads.
			engine::core::Name AssetOwner{};
			engine::core::Name Name{};
			engine::core::Name Asset{};
			std::vector<engine::core::Name> Outputs{};
			// Those outputs by their name within the graph.
			std::vector<std::string> OutputNames{};
			std::vector<engine::imagegraph::InputOverride> Inputs{};
			// Fingerprint of Inputs, so one graph moving never reinstalls the others: an
			// install abandons a sliced evaluation that is still running.
			uint64_t Revision = 0;
			// The world that owns the instance, for mesh attribute lowering.
			engine::world::WorldId World{};
			// Hash of the script-authored graph text that replaces Asset, or zero.
			uint64_t DocumentHash = 0;
			// That text, copied only when its hash is not the one already applied.
			std::string Document{};
			// What ReadDocuments made of that text, until Apply takes it.
			std::optional<engine::imagegraph::Document> Runtime{};
			// The instance's cache generation, zero for a direct asset reference.
			uint32_t CacheGeneration = 0;
			// Another instance claims the same name, and then neither is shown.
			bool Disputed = false;
			// Whether its world is one nobody looks at. A graph that worlds share never rests.
			bool Resting = false;
		};

		// One ImageGraph row, in the order the store walks them.
		struct Row {
			static constexpr size_t NONE = ~size_t{0};
			// Fold of everything but its input values.
			uint64_t Shape = 0;
			// Its place in the demands of its world, or NONE when nobody shows it.
			size_t Demand = NONE;
		};

		// What one world was seen to ask for.
		struct WorldDemand {
			// Version of the tree and the rows in it, and of the values in those rows.
			uint64_t Seen = 0;
			uint64_t Values = 0;
			std::vector<Row> Rows;
			// Whether a reference names an instance at all.
			bool ReadsRows = false;
			std::vector<engine::core::Name> References;
			std::vector<Demand> Demands;
			bool Open = false;
		};

		// What the renderer was last given for one graph.
		struct Applied {
			engine::core::Name Owner;
			engine::core::Name Name;
			engine::core::Name Asset;
			uint64_t ContentRevision = 0;
			uint64_t InputRevision = 0;
			std::vector<engine::core::Name> Outputs;
			// A change drops the cached images.
			uint32_t CacheGeneration = 0;
			// Hash of the script-authored text last parsed, or zero for an asset.
			uint64_t DocumentHash = 0;
			// The admitted script-authored document, when one parsed.
			std::optional<engine::imagegraph::Document> Runtime;
			// That document with the inputs last installed, before its meshes were lowered.
			engine::imagegraph::Document Resolved;
			// Whether the installed document reads mesh attributes.
			bool Lowers = false;
			// Signature of the lowered mesh attribute sources last installed.
			uint64_t Lowered = 0;
			// Mesh references of the graph last lowered, and their LoweringSignature then:
			// zero until a lowering is installed, so the next call lowers again.
			std::vector<std::string> Meshes;
			uint64_t MeshSignature = 0;
			// Whether every output has had a picture since the graph took its present shape, and
			// whether the last call left nothing unfinished.
			bool Pictured = false;
			bool Settled = false;
			// Whether the last call left a picture of it that the device is still drawing.
			bool Drawing = false;
			// The graphs whose pictures the last call missed, as keys of Graphs.
			std::vector<uint64_t> Awaits;
			// Refusals of this graph, each logged once.
			GraphRefusals Refusals;
			bool Seen = false;
		};

		static uint64_t KeyOf(engine::core::Name owner, engine::core::Name name) {
			return (uint64_t(owner.Id()) << 32) | name.Id();
		}

		bool Survey(const Host &host, std::span<const ImageGraphWorld> worlds);
		// Takes new input values of a world whose rows are otherwise the ones it was surveyed with.
		//
		// @return False when a row is another one, and the world needs a survey.
		bool MoveInputs(engine::ecs::Store &store, WorldDemand &world);
		// Parses the script-authored documents not seen before, side by side.
		void ReadDocuments();
		bool Apply(const Host &host, Demand &demand);
		// Whether a graph's picture is on its way: it is being drawn, or waits for one that is.
		bool IsComing(uint64_t graph) const;

		std::unordered_map<uint32_t, WorldDemand> Worlds;
		// Every world's demands, one entry for one graph.
		std::vector<Demand> Demands;
		std::unordered_map<uint64_t, Applied> Graphs;
		uint64_t Built = 0;
	};
}
