#pragma once

// The render pipeline editor's state: which document is open, how it was reached,
// the canvas that shows it and the edits a frame has not accepted yet.
//
// A level is one document. The first is a profile or a subgraph; opening a
// composite adds the subgraph it names. `Save` writes the shown canvas back into
// the profile set with everything that follows from it: the copy of a built-in
// that was edited, and the composites that use a renamed port. All of it arrives
// together or not at all, so the set never holds a frame the renderer refuses.
//
// Nothing here draws or asks a device. The renderer's verdict comes in as a
// function.
//
// @tier L13 · client

#include "GraphHistory.hpp"
#include "RenderPipelineLayers.hpp"
#include "RenderPipelineStructure.hpp"

#include <engine/ang/Graph.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/SubgraphAssets.hpp>

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <studio/RenderPipelineCatalogue.hpp>
#include <studio/RenderPipelineGraph.hpp>
#include <studio/RenderPipelineTrace.hpp>
#include <vector>

namespace studio {

	class RenderPipelineWorkspace {
	  public:
		struct Level {
			engine::core::Name Document;
			// The composite that led here. Invalid on the first level.
			engine::core::Name Composite;
		};

		enum class SaveResult : uint8_t {
			// The set already says what the canvas says.
			Unchanged,
			// The set changed.
			Saved,
			// `Status` says why not. The canvas keeps the edit and the set keeps what
			// it had.
			Refused,
		};

		// Shows a document of the set, or a built-in subgraph. Edits a refusal held
		// back are dropped.
		bool Open(const engine::graph::PipelineSet &profiles, engine::core::Name document);

		// Takes changes others made to the set: a plugin, an undo, a loaded file.
		//
		// @return Whether the canvas was replaced.
		bool Follow(const engine::graph::PipelineSet &profiles);

		// Opens the subgraph a composite names.
		bool Enter(const std::string &node);
		// Returns to an earlier level. Level 0 is the document that was opened.
		void Leave(size_t level);

		std::span<const Level> Path() const {
			return Levels;
		}
		// The document the canvas shows. Invalid before anything opened.
		engine::core::Name Shown() const {
			return Levels.empty() ? engine::core::Name{} : Levels.back().Document;
		}
		// The set as this editor has it, accepted or not.
		const engine::graph::PipelineSet &Documents() const {
			return Drafts;
		}
		// The shown document as it would be saved.
		const engine::graph::PipelineDocument &Document() const {
			return Current;
		}

		// Whether the shown subgraph is the engine's, which the first edit copies
		// into the set.
		bool ShowsBuiltin() const;
		// Whether the set replaces a built-in subgraph with the shown document.
		bool ShowsCopy() const;

		const engine::ang::Graph &Canvas() const {
			return Graph;
		}
		// For the view, which edits the graph it shows and hands over the records.
		engine::ang::Graph &ViewedCanvas() {
			return Graph;
		}
		const RenderPipelineCatalogue &Catalogue() const {
			return Types;
		}

		// Applies one undo step. `amend` folds it into the last one.
		bool Apply(std::span<const engine::ang::Edit> edits, bool amend = false);
		bool Apply(const engine::ang::Edit &edit, bool amend = false) {
			return Apply(std::span(&edit, 1), amend);
		}
		// Takes edits the view already applied. Removing or copying a boundary node
		// is taken back.
		void Record(std::vector<engine::ang::EditRecord> records);

		// The last edit, or the last Make Subsystem or Expand.
		bool Undo();
		bool Redo();
		bool CanUndo() const {
			return History.CanUndo() || !Past.empty();
		}
		bool CanRedo() const {
			return History.CanRedo() || !Future.empty();
		}

		// The ports of the subgraph shown here.
		std::vector<RenderPipelineBoundaryPort> Ports(bool input) const;
		// Each one is refused, with `Status` saying why, when the name is empty or
		// another port on the same side has it.
		//@{
		bool AddPort(bool input, engine::core::Name name);
		bool RemovePort(bool input, engine::core::Name name);
		// Replaces a port. Its wires follow a rename.
		bool ChangePort(
			bool input, engine::core::Name name, const RenderPipelineBoundaryPort &port, bool amend = false
		);
		//@}

		// Moves the named canvas nodes into a new subgraph. See
		// `render_pipeline::MakeSubsystem`.
		bool MakeSubsystem(std::span<const std::string> nodes, engine::core::Name name);
		// Replaces a composite with the nodes of its subgraph.
		bool Expand(const std::string &node);

		// A setting of the shown subgraph that its composites may give a value.
		struct Exposed {
			engine::core::Name Name;
			// The node it drives, as the document calls it, and which setting of it.
			engine::core::Name Node;
			engine::core::Name Setting;
		};
		// In line order. A name that drives several settings is there once for each.
		std::vector<Exposed> Parameters() const;
		// Each one is refused, with `Status` saying why, when the subgraph cannot have
		// that parameter. Composites of it follow a rename.
		//@{
		bool Expose(const std::string &node, engine::core::Name setting, engine::core::Name name);
		bool RenameParameter(engine::core::Name name, engine::core::Name now);
		bool RemoveParameter(engine::core::Name name);
		//@}

		// A change to the layers of a frame, which knows the set it is in. Returns false
		// with a reason to leave the frame alone.
		using LayerChange = std::function<
			bool(engine::graph::PipelineDocument &, const engine::graph::PipelineSet &, std::string &)>;
		// Makes one as a step of its own. Refused, with `Status` saying why, when the
		// layers would not run in that order. `done` is the status when it went in.
		bool EditLayers(const LayerChange &change, std::string done);
		// Which layer every canvas node draws in.
		const RenderLayerCaptions &LayerCaptions() const {
			return Captions;
		}
		// The canvas node that shows a node of the document. Empty for none.
		std::string CanvasNode(engine::core::Name node) const;
		// A name no node of the frame has yet.
		engine::core::Name FreeNodeName(std::string base) const;

		// The composites that name the shown document, in every frame of the set.
		const std::vector<engine::graph::SubgraphInstance> &Users() const {
			return Used;
		}
		// The revisions a composite can be pointed at: the subgraph and its published
		// versions, whichever of them it names now.
		std::vector<engine::core::Name> RevisionsOf(engine::core::Name graph) const;

		// Starts the next version of the shown subgraph. What is renamed from here on is
		// noted for composites wired for the one before.
		bool RaiseVersion();
		// Points a composite at another revision of its subgraph, a published one for
		// example, and binds it to what that one has.
		bool UseRevision(const std::string &node, engine::core::Name graph);

		// Whether the canvas changed since the last `Save`.
		bool Changed() const {
			return Pending;
		}
		// Whether the set does not have what the canvas shows.
		bool Refused() const {
			return Held;
		}
		// Writes the canvas into the set when every frame it changes can run.
		//
		// See `graph::PlanReplacement` for which frames those are.
		SaveResult Save(engine::graph::PipelineSet &profiles, const engine::graph::PipelineAdmission &admit);

		// What the canvas nodes are in the last frame that was accepted, or null when
		// it does not run.
		const RenderPipelineTrace *Trace() const {
			return Traced.has_value() ? &*Traced : nullptr;
		}

		// Goes up when the canvas shows another document or its node types changed, so
		// a view has to be told.
		uint64_t Generation() const {
			return Generations;
		}

		// One line for the status text.
		std::string Status;

	  private:
		struct Snapshot {
			engine::graph::PipelineSet Opened;
			engine::graph::PipelineDocument Basis;
			engine::ang::Graph Graph;
			GraphHistory History;
		};
		// A level that was left for a deeper one.
		struct Parked {
			engine::graph::PipelineDocument Basis;
			engine::ang::Graph Graph;
			GraphHistory History;
			std::vector<Snapshot> Past;
			std::vector<Snapshot> Future;
			// The documents when it was left, to tell what changed below it.
			engine::graph::PipelineSet Drafts;
			// The document it saved as, and the node types it was drawn with.
			std::string Text;
			std::string Types;
		};

		bool ShowDocument();
		bool ReadCanvas();
		void Retrace();
		void Edited();
		std::string TypesText() const;
		bool HasBoundary() const;
		void Replace(engine::graph::PipelineSet drafts);
		bool SetParameters(
			engine::graph::PipelineDocument document, std::span<const engine::graph::Renamed> renames
		);
		bool SetPorts(
			bool input,
			const std::vector<RenderPipelineBoundaryPort> &ports,
			engine::core::Name from,
			engine::core::Name to,
			bool amend
		);

		engine::ang::Graph Graph;
		GraphHistory History;
		RenderPipelineCatalogue Types;
		std::vector<Level> Levels;
		// One for each level above the shown one.
		std::vector<std::optional<Parked>> Above;

		// The set when the shown canvas was loaded, and the document it was loaded
		// from. `Drafts` is always this plus what the canvas changes, so undoing an
		// edit also takes back what followed from it elsewhere.
		// arch-waiver ecs-copy: what undo goes back to, and no world's own set.
		engine::graph::PipelineSet Opened;
		engine::graph::PipelineDocument Basis;
		// arch-waiver ecs-copy: edits no frame has accepted yet.
		engine::graph::PipelineSet Drafts;
		engine::graph::PipelineDocument Current;
		RenderPipelineNames Names;
		RenderLayerCaptions Captions;
		// The profile set as last seen or saved.
		// arch-waiver ecs-copy: what to compare with to see that others changed it.
		engine::graph::PipelineSet Published;

		// Steps that replaced the whole canvas.
		std::vector<Snapshot> Past;
		std::vector<Snapshot> Future;

		std::optional<RenderPipelineTrace> Traced;
		std::vector<engine::graph::SubgraphInstance> Used;
		bool Pending = false;
		bool Held = false;
		uint64_t Generations = 0;
	};
}
