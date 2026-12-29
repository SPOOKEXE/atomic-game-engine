#pragma once

#include "ImageComposerGraph.hpp"

#include <engine/angview/View.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Values.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/imagegraph/Histogram.hpp>
#include <engine/world/Universe.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <studio/ImageComposerAssignment.hpp>
#include <unordered_map>
#include <vector>

namespace studio {
	class CommandLog;

	// The canvas is an ang graph over a native image document: node ids are the
	// document's node ids and params hold its properties.
	// Builds an editor graph from a validated image graph document.
	bool LoadImageComposerGraph(
		const engine::imagegraph::Document &document,
		engine::ang::Graph &out,
		engine::imagegraph::Diagnostic &diagnostic
	);
	// Compiles an editor canvas and its outputs into a validated graph document.
	bool SaveImageComposerGraph(
		const engine::ang::Graph &graph,
		std::span<const engine::imagegraph::Output> outputs,
		engine::imagegraph::Document &out,
		engine::imagegraph::Diagnostic &diagnostic
	);

	// Undoable snapshot of the authored graph and its document controls.
	struct ImageComposerSnapshot {
		// Canvas graph at the time of the snapshot.
		engine::ang::Graph Graph;
		// Named image outputs authored in the document.
		std::vector<engine::imagegraph::Output> Outputs;
		// Output selected by the composer.
		std::string SelectedOutput;
		// Base directory used to resolve source paths.
		std::filesystem::path SourceRoot;
		// Named parameters and their defaults.
		std::vector<engine::imagegraph::Parameter> Parameters;
		// Links from graph nodes to named parameters.
		std::vector<engine::imagegraph::Binding> Bindings;
		// Intermediate precision of the document.
		engine::imagegraph::Precision Storage = engine::imagegraph::Precision::Byte;
	};
	// Mutable authoring, source, preview, and history state for the composer.
	struct ImageComposerState {
		// Canvas holds a reference to Graph, so the state never moves.
		ImageComposerState() = default;
		ImageComposerState(const ImageComposerState &) = delete;
		ImageComposerState &operator=(const ImageComposerState &) = delete;
		ImageComposerState(ImageComposerState &&) = delete;
		ImageComposerState &operator=(ImageComposerState &&) = delete;

		// Editable node graph.
		engine::ang::Graph Graph;
		// Selection, view and interaction over Graph; made by ConfigureImageComposerCanvas.
		std::unique_ptr<engine::angview::View> Canvas;
		// Outputs available for selection and publishing.
		std::vector<engine::imagegraph::Output> Outputs;
		// Currently selected output name.
		std::string SelectedOutput = "image";
		// Named document parameters and their defaults.
		std::vector<engine::imagegraph::Parameter> Parameters;
		// Parameter bindings attached to graph nodes.
		std::vector<engine::imagegraph::Binding> Bindings;
		// Intermediate precision of the document.
		engine::imagegraph::Precision Storage = engine::imagegraph::Precision::Byte;
		// Root used to resolve relative source paths.
		std::filesystem::path SourceRoot;
		// Baked content store; its textures are copied under SourceRoot/store when a source picks one.
		std::filesystem::path StoreRoot;
		// Decoded source images currently available to evaluation.
		std::unordered_map<std::string, engine::imagegraph::Image> Sources;
		// Total decoded source bytes currently held.
		size_t SourceBytes = 0;
		// Version of the current source set.
		uint64_t SourceVersion = 0;
		// Most recently observed version for each source key.
		std::unordered_map<std::string, uint64_t> SourceVersions;
		// GPU texture upload tracked for one source version.
		struct SourceUpload {
			// Stable key identifying the source image.
			std::string Key;
			// Registered texture name used by graph evaluation.
			engine::core::Name Texture;
			// Source version represented by the uploaded texture.
			uint64_t Version = 0;
		};
		// Uploaded sources retained for the current graph preview.
		std::vector<SourceUpload> UploadedSources;
		// World supplying local editable image sources, when active.
		engine::core::Name LocalSourceWorld;
		// Version of the local editable image source set.
		uint64_t LocalSourceVersion = 0;
		// Revision of source content used to validate live publication.
		uint64_t SourceRevision = 1;
		// Source revision attached to the last evaluation attempt.
		uint64_t AttemptRevision = 0;
		// Key describing the graph and inputs of the last attempt.
		std::string Attempt;
		// CPU-evaluated preview image.
		engine::imagegraph::Image Preview;
		// Encoded texture prepared for display or export.
		engine::assets::TextureData PreviewTexture;
		// Host texture handle used to display the preview.
		void *PreviewHandle = nullptr;
		// Width of the displayed preview texture.
		uint32_t PreviewWidth = 0;
		// Height of the displayed preview texture.
		uint32_t PreviewHeight = 0;
		// Graph revision represented by the current preview.
		uint64_t PreviewRevision = 0;
		// True when the displayed preview came from the GPU evaluator.
		bool GpuPreview = false;
		// True after the default graph and controls have been initialized.
		bool Initialized = false;
		// Most recent authoring or export failure.
		std::string Error;
		// Most recent graph evaluation failure.
		std::string EvaluationError;
		// Non-failure status shown by the composer.
		std::string Notice;
		// Path buffer for the currently open project.
		std::array<char, 1024> ProjectPath{};
		// Editable name for the selected output.
		std::array<char, 128> OutputName{"image"};
		// Editable name for a baked texture asset.
		std::array<char, 128> AssetName{"image.atex"};
		// Editable name for a live graph asset.
		std::array<char, 128> LiveAssetName{"image.aimagegraph"};
		// Editable name for a graph input parameter.
		std::array<char, 128> InputName{"input"};
		// Property selected for parameter binding.
		std::string BindingProperty;
		// Name of the graph most recently published live.
		std::string PublishedGraph;
		// Fingerprint of the graph and sources used by the last live publication.
		std::string PublishedKey;
		// Image property selected for applying the composer result.
		std::string TargetProperty;
		// Apply writes a baked texture when true, a live graph output when false.
		bool StaticApply = false;
		// Directory holding saved graph projects; the dock lists the ones in it.
		std::filesystem::path ProjectRoot;
		// Live asset (`name.aimagegraph`) the open project publishes to on Save, when linked.
		std::string LinkedGraph;
		// Image slot that reads LinkedGraph by reference.
		std::string LinkedProperty;
		// The slot still needs its `imagegraph://` reference written on the next linked save.
		bool LinkPending = false;
		// Most recent undo snapshot.
		ImageComposerSnapshot Last;
		// Snapshots available for undo.
		std::vector<ImageComposerSnapshot> Past;
		// Snapshots available for redo.
		std::vector<ImageComposerSnapshot> Future;
		// Stable graph/output names avoid growing the intern table on every edit.
		engine::core::Name PreviewOwner;
		// Alternating names used to retain two preview textures.
		std::array<engine::core::Name, 2> PreviewNames;
		// Preview texture currently selected for display.
		size_t PreviewSlot = 0;
		// Histogram of one node's input, kept until the graph or its sources change.
		struct Measurement {
			// Node whose first input was measured; empty before the first one.
			std::string Node;
			// Graph and source state the numbers belong to.
			std::string Attempt;
			uint64_t SourceRevision = 0;
			engine::imagegraph::Histogram Values;
		} Measured;
	};
	// Borrowed host texture and dimensions for the latest rendered preview.
	struct ImageComposerPreview {
		// Host-owned texture handle consumed by the preview UI.
		void *Handle = nullptr;
		// Width of the host texture in pixels.
		uint32_t Width = 0;
		// Height of the host texture in pixels.
		uint32_t Height = 0;
	};
	// PBR maps that hold numbers rather than colour, so a graph feeding one must
	// output linear data.
	bool ImageComposerNumericSlot(std::string_view property);
	// Callbacks and asset locations supplied by the Studio host.
	struct ImageComposerHost {
		// Resolves source paths to decoded images.
		engine::imagegraph::SourceResolver Sources;
		// Resolves typed graph sources, including non-file inputs.
		engine::imagegraph::TypedSourceResolver TypedSources;
		// Copies editable mesh attributes for mesh attribute nodes; previews them on the CPU.
		engine::imagegraph::MeshResolver Meshes;
		// GPU hosts accept a validated resolved graph and exact cached sources without CPU readback.
		// Its selected preview output uses linear storage so ImGui preserves encoded byte channels.
		std::function<bool(
			const engine::imagegraph::Document &,
			std::string_view,
			const engine::imagegraph::TypedSourceResolver &,
			ImageComposerPreview &,
			engine::imagegraph::Diagnostic &
		)>
			Gpu;
		// Publishes the current graph document under a live asset name.
		std::function<
			bool(const engine::imagegraph::Document &, std::string_view, std::string &, std::string &)>
			LivePublish;
		// Image properties available as live graph targets.
		std::vector<std::string> ImageSlots;
		// Queues image properties on the selected instances to point at composer results.
		std::function<void(std::vector<ImageComposerAssignment>)> Apply;
		// Uploads texture data and returns its host handle.
		std::function<bool(const engine::assets::TextureData &, void *&, std::string &)> Upload;
		// Registers baked texture bytes under the supplied asset name.
		std::function<void(std::span<const std::byte>, const std::string &)> Register;
		// Reads the graph document of the one selected ImageGraph, for import.
		std::function<bool(std::string &document, std::string &failure)> ImportSelection;
		// Writes a graph document into the one selected ImageGraph, with undo.
		std::function<void(std::string document)> ExportSelection;
		// Refreshes the host after published assets change.
		std::function<void()> Publish;
		// Directory receiving baked texture assets.
		std::filesystem::path BakedRoot;
	};

	// Copies the current authoring state into an image graph document.
	bool SaveImageComposerDocument(
		const ImageComposerState &, engine::imagegraph::Document &, engine::imagegraph::Diagnostic &
	);
	// Binds a node property to a named document input.
	bool BindImageComposerInput(
		ImageComposerState &,
		std::string_view node,
		std::string_view property,
		std::string_view input,
		engine::imagegraph::Diagnostic &
	);
	// Queues the selected output, baked or live, into one image slot on the selection.
	bool ApplyImageComposer(ImageComposerState &, const ImageComposerHost &, std::string_view slot);
	// Queues every output named after an image slot (`NormalMap`, `RoughnessMap`, ...)
	// into that slot on the selection, baked or live, as one step.
	bool ApplyImageComposerSet(ImageComposerState &, const ImageComposerHost &);
	// Reports whether the last live publication still matches the current edits.
	bool CanApplyLiveImageComposer(const ImageComposerState &);
	// Publishes the current graph and records its live asset identity.
	bool PublishLiveImageComposer(ImageComposerState &, const ImageComposerHost &, std::string_view name);
	// Property change recorded while applying a graph to selected instances.
	struct ImageComposerWrite {
		// Instance whose image property was changed.
		engine::ecs::Entity Instance{};
		// Property value before the assignment.
		engine::game::PropertyValue Before{};
		// Property value written by the assignment.
		engine::game::PropertyValue After{};
	};
	// Where a Composer output goes for a selection, and what had to be made first.
	struct ImageComposerTargets {
		// The instances holding the slot, each once. A Material map of a selected
		// part is a slot of the Material it wears.
		std::vector<engine::ecs::Entity> Instances;
		// A Material made for the selected parts that wore none, else null.
		engine::ecs::Entity Material{};
		// The `PartMaterials` folder, when it had to be made, else null.
		engine::ecs::Entity Folder{};
		// `MaterialInstance` on each part pointed at that Material.
		std::vector<ImageComposerWrite> Bindings;
	};
	// The image slots every selected instance can fill. A part offers the maps of
	// the Material it wears or would be given.
	std::vector<std::string>
	ImageComposerSlots(const engine::ecs::Store &, std::span<const engine::ecs::Entity>);
	// Finds the instances holding one slot, giving the parts that wear no Material
	// one new Material between them. Changes nothing on failure.
	bool ResolveImageComposerTargets(
		engine::ecs::Store &,
		std::span<const engine::ecs::Entity>,
		engine::core::Name property,
		ImageComposerTargets &,
		std::string &failure
	);
	// Takes back what `ResolveImageComposerTargets` made.
	void RevertImageComposerTargets(engine::ecs::Store &, const ImageComposerTargets &);
	// Records what `ResolveImageComposerTargets` made, after the maps are written.
	void RecordImageComposerTargets(
		CommandLog &, engine::ecs::Store &, engine::world::WorldId, const ImageComposerTargets &
	);
	// Writes a texture name or `imagegraph://` reference into one image slot on every instance, all or none.
	bool ApplyImageComposerStatic(
		engine::ecs::Store &,
		std::span<const engine::ecs::Entity>,
		engine::core::Name property,
		engine::core::Name texture,
		bool authoritative,
		std::vector<ImageComposerWrite> &writes,
		std::string &failure
	);
	// Creates one persistent controller and atomically assigns its URI to eligible image slots.
	bool ApplyImageComposerSelection(
		engine::ecs::Store &,
		std::span<const engine::ecs::Entity>,
		engine::core::Name property,
		engine::core::Name graph,
		engine::core::Name output,
		engine::core::Name instanceKey,
		bool authoritative,
		engine::ecs::Entity &created,
		std::vector<ImageComposerWrite> &writes,
		std::string &failure
	);
	// Applies or resets one typed input override on a live graph instance.
	bool EditImageGraphInstanceInput(
		engine::ecs::Store &,
		engine::ecs::Entity,
		const engine::imagegraph::InputOverride &,
		bool reset,
		bool authoritative,
		const engine::imagegraph::Document *,
		engine::game::PropertyValue &before,
		engine::game::PropertyValue &after,
		std::string &failure
	);
	// Primitive named controls used by Composer defaults and scene instance overrides.
	// Draws the editor for one supported input value and reports whether it changed.
	bool DrawImageComposerInput(const char *label, engine::imagegraph::InputValue &value);
	// Creates the default graph and initializes authoring history.
	void InitialiseImageComposer(ImageComposerState &state);
	// Makes the canvas view over the state's graph with the composer theme.
	void ConfigureImageComposerCanvas(ImageComposerState &state);
	// The canvas view, made on first use.
	engine::angview::View &ImageComposerCanvas(ImageComposerState &state);
	// Draws the canvas into the current ImGui region and commits any edit it made.
	void DrawImageComposerCanvas(ImageComposerState &state);
	// Replaces the authored graph with a validated document and restarts its history.
	bool LoadImageComposerDocument(
		ImageComposerState &, const engine::imagegraph::Document &, engine::imagegraph::Diagnostic &
	);
	// Node palette and selected-node inspector shared by the composer and plugin editors.
	void DrawImageComposerPalette(ImageComposerState &state);
	// Records the current authoring state as the latest undo point.
	void CommitImageComposer(ImageComposerState &state);
	// Adds and selects a node without covering existing root nodes.
	std::string AddImageComposerNode(ImageComposerState &state, const std::string &type);
	// Adds or updates an output and maps it to a canvas node.
	bool SetImageComposerOutput(ImageComposerState &state, std::string_view name, std::string_view node);
	// Restores the previous committed authoring state when available.
	bool UndoImageComposer(ImageComposerState &state);
	// Reapplies the next authoring state when available.
	bool RedoImageComposer(ImageComposerState &state);
	// Clears cached sources so the next evaluation loads them again.
	void ReloadImageComposerSources(ImageComposerState &state);
	// A refused edit keeps the last good preview; export still refuses stale pixels.
	// Evaluates the current graph and updates the preview using the available host path.
	bool RefreshImageComposer(ImageComposerState &state, const ImageComposerHost &host);
	// Counts the values entering a node through its first input, on the CPU. The result stays in
	// `Measured`. A failure goes to `Error` and leaves the last measurement in place.
	bool MeasureImageComposerInput(
		ImageComposerState &state, const ImageComposerHost &host, std::string_view node
	);
	// Measures a levels node's input and sets its input range to it, as one undo point.
	bool
	FitImageComposerLevels(ImageComposerState &state, const ImageComposerHost &host, std::string_view node);
	// Opens and decodes an image graph project from disk.
	bool OpenImageComposerProject(ImageComposerState &state, const std::filesystem::path &path);
	// Writes the current image graph project to disk.
	bool SaveImageComposerProject(ImageComposerState &state, const std::filesystem::path &path);
	// Replaces the composer graph with the selected ImageGraph's document.
	bool ImportImageComposerSelection(ImageComposerState &, const ImageComposerHost &);
	// Writes the composer graph into the selected ImageGraph, which then draws it live.
	bool ExportImageComposerSelection(ImageComposerState &, const ImageComposerHost &);
	// `imagegraph://asset#output`: an image slot value the renderer resolves to that graph output.
	std::string ImageComposerGraphReference(std::string_view asset, std::string_view output);
	// Saved graph projects (`*.imagegraph`) directly under root, sorted by file name.
	std::vector<std::string> ListImageComposerGraphs(const std::filesystem::path &root);
	// Starts a new saved graph for one image slot and links the state to it. The
	// graph reads `seed` when it names an image file under root, else a white
	// solid; numeric slots get a linear output. It is saved as root/<Slot>-<n>.imagegraph
	// and published as <Slot>-<n>.aimagegraph by the next SaveLinkedImageComposer.
	bool CreateImageComposerSlotGraph(
		ImageComposerState &,
		const std::filesystem::path &root,
		std::string_view property,
		std::string_view seed
	);
	// Saves the project; when linked, republishes LinkedGraph and writes its
	// reference into a pending slot on the selection.
	bool SaveLinkedImageComposer(ImageComposerState &, const ImageComposerHost &);
	// Bakes the selected output to a texture asset and registers it with the host.
	bool ExportImageComposer(ImageComposerState &state, const ImageComposerHost &host, std::string_view name);
	// Draws the image graph editor and updates its open state.
	void DrawImageComposer(ImageComposerState &state, bool &open, const ImageComposerHost &host);
	// Asks for the host only when the panel's contents are drawn, for a host that costs time to make.
	void DrawImageComposer(
		ImageComposerState &state, bool &open, const std::function<ImageComposerHost()> &makeHost
	);
}
