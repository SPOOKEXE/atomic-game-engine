#pragma once

// The `Editor` members whose types are heavy headers, owned in one place so
// `studio/Editor.hpp` can forward-declare them.
//
// `Editor` keeps a reference to each by its old name, so call sites read
// `Renderer.X` and `FreeEyes[i]` as before. Include this from a file that
// needs one of the nested types (`FreeEye`, `PreviewedTrack` and the others
// defined below); a file that only calls the renderer includes
// `engine/render/Renderer.hpp` instead.
//
// @tier L13 · client

#include "AssetImport.hpp"
#include "BiomeEditor.hpp"
#include "ClippedRows.hpp"
#include "ComponentPanelLayout.hpp"
#include "ContentProcessing.hpp"
#include "ControlAutomation.hpp"
#include "DeviceMonitor.hpp"
#include "EffectGraph.hpp"
#include "EffectTimeline.hpp"
#include "FoliageBrush.hpp"
#include "GpuGraphFrames.hpp"
#include "InputActionsPanel.hpp"
#include "LightProbeBaking.hpp"
#include "LocalizationPanel.hpp"
#include "MaterialGraphPanel.hpp"
#include "MemoryGraphs.hpp"
#include "NetworkTotals.hpp"
#include "PanelImages.hpp"
#include "PhysicsSettings.hpp"
#include "PipelineProfileSource.hpp"
#include "PlanetPanel.hpp"
#include "PlayedSounds.hpp"
#include "PresentedTime.hpp"
#include "ProbeView.hpp"
#include "RenderPipelineDocumentAdapter.hpp"
#include "RenderPipelineFrames.hpp"
#include "RenderPipelineWorkspace.hpp"
#include "RobloxImportJob.hpp"
#include "ScriptEdits.hpp"
#include "StrandEditor.hpp"
#include "StreamingPanel.hpp"
#include "SurfaceMaskBrush.hpp"
#include "TerrainBrush.hpp"
#include "Thumbnails.hpp"
#include "UpdatesPanel.hpp"
#include "VegetationPanel.hpp"

#include <engine/core/GpuTraffic.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/game/Game.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Highlights.hpp>
#include <engine/gui/Input.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/inputactions/ProfileKeeper.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/SurfaceView.hpp>
#include <engine/render/compute/ImageGraphMeshes.hpp>
#include <engine/render/diagnostics/RuntimeDiagnostics.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/interface/ViewportFrames.hpp>
#include <engine/render/presentation/RenderCameras.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/resources/EditableImages.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/BreakHistory.hpp>
#include <engine/script/BreakpointHost.hpp>

#include <array>
#include <atomic>
#include <client/ContentDecoding.hpp>
#include <client/LiveImageGraphs.hpp>
#include <client/Videos.hpp>
#include <memory>
#include <studio/BreakpointView.hpp>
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

	// A mesh's true extent, for framing the camera on it.
	struct Editor::PreviewBounds {
		engine::core::Vector3 Centre;
		float Radius = 1.0f;

		// The material maps the preview samples, all invalid for a bare mesh.
		//
		// **Set for a material and left empty for a mesh**, which is the
		// whole of the difference between the two previews: a material is
		// the engine's sphere wearing its colour map, and a mesh is its own
		// geometry wearing nothing. Both are one instance in one slot, so
		// carrying the appearance on the record rather than branching in
		// `RenderPreviewSlot` keeps that function about the camera.
		engine::scene::SurfaceAppearance Appearance;
	};

	// Last value written for one subject and property in a drag gesture.
	struct Editor::PropertyGestureValue {
		// Stable identity of the edited instance.
		EditId Subject;
		// Name of the edited property.
		engine::core::Name Property;
		// Value expected before the next gesture update.
		engine::game::PropertyValue After;
	};

	// Input override edit queued for application to an instance.
	struct Editor::PendingImageGraphInput {
		// World containing the target instance.
		WorldId World;
		// Instance whose graph input will change.
		Entity Instance;
		// Input override to apply.
		engine::imagegraph::InputOverride Input;
		// Whether to clear the override instead of setting it.
		bool Reset = false;
	};

	// The videos of one world a viewport shows; see `Editor::PumpVideos`.
	struct ViewportVideos {
		client::VideoStage Stage;
		// The residency namespace its textures are in.
		engine::core::Name Owner;
		// The pump that last found the world on screen.
		uint64_t Pass = 0;
	};

	// What the name typed in the Render Pipeline panel's dialog is for.
	// What the Layers tab of the pipeline panel has chosen.
	struct RenderPipelineLayerForm {
		engine::core::Name Layer;
		// The effect being moved. Invalid while a new one is described.
		engine::core::Name Effect;
		engine::graph::LayerPoint Point = engine::graph::LayerPoint::End;
		engine::core::Name Anchor;
		// The subgraph a new effect is.
		engine::core::Name Graph;
		std::array<char, 64> NewLayer{};
	};

	enum class RenderPipelineNaming : uint8_t { None, NewProfile, SaveAs, MakeSubsystem };

	// What the Breakpoint History panel shows. The identities are the records'
	// own, so a choice holds while the rings turn over.
	struct BreakpointHistoryView {
		std::string Filter;
		// `DebugRun::Identity`, and the place chosen in it.
		uint64_t Run = 0;
		std::string Source;
		int Line = 0;
		int EndLine = 0;
		// Captures: the one shown, and the one it is compared with.
		uint64_t Picked = 0;
		uint64_t Compared = 0;
		// `ProfiledIteration::Index` of the one whose flame graph is shown. Zero
		// is every iteration together.
		uint64_t Iteration = 0;
		FlameValue Value = FlameValue::Time;
		// Set to bring the panel to the front.
		bool Focus = false;

		// The table of the chosen history, rebuilt when a capture comes or goes.
		//@{
		engine::script::HistoryTable Table;
		std::vector<std::vector<float>> Series;
		// How wide each column starts, from what is in it.
		std::vector<float> Widths;
		uint64_t TableFirst = 0;
		uint64_t TableLast = 0;
		//@}

		// What a save dialog is about to write.
		//@{
		std::string SavePath;
		std::string SaveText;
		bool AskSave = false;
		//@}
	};

	// The editor's list, the live runs and the ended ones, as one host.
	struct Editor::BreakpointRuns final : engine::script::BreakpointHost {
		explicit BreakpointRuns(Editor &owner) : Owner(owner) {}

		using BreakpointHost::List;
		engine::script::Debugger &List() override;
		std::vector<engine::script::DebugRun> Runs() const override;

		Editor &Owner;
		EndedRuns Ended;
	};

	struct EditorState {
		engine::render::Renderer Renderer;
		// Read by the pipeline panels; see `studio::RenderPipelineFrames`.
		studio::RenderPipelineRecording RenderPipelineRecording{Renderer};
		studio::RenderPipelineFrames RenderPipelineFrames{Renderer, RenderPipelineRecording};
		// The viewport and the frame the Pipeline Profile panel measures.
		PipelineProfileSource PipelineProfile{Renderer, RenderPipelineRecording};
		GpuGraphFrames GpuGraphWants;
		std::vector<engine::render::SurfaceView> Surfaces;
		std::unordered_map<engine::core::Name, engine::render::ParticleFrame> ParticleFrames;
		// Each drawn world's device bodies, kept so a quiet field is copied once.
		std::unordered_map<engine::core::Name, std::vector<engine::render::GpuBodyFieldView>> BodyFields;
		std::unordered_map<engine::core::Name, engine::render::GpuBodyObstacles> BodyObstacles;
		// Each drawn world's groups of points, kept the same way.
		std::unordered_map<engine::core::Name, std::vector<engine::render::InstanceGroupView>> Groups;
		// The ribbons and face images of each drawn world, kept so that only the
		// face images that changed are copied, and those of the world this
		// viewport shows, or none.
		//@{
		// arch-waiver ecs-copy: made for this program's eye, beside the one a world has for its own.
		std::unordered_map<engine::core::Name, engine::effects::RibbonBuffer> Ribbons;
		// arch-waiver ecs-copy: one of those.
		const engine::effects::RibbonBuffer *DrawnRibbons = nullptr;
		//@}
		// Each drawn world's plants, kept the same way.
		std::unordered_map<engine::core::Name, std::vector<engine::render::FoliageFieldView>> Foliage;
		// And its smooth ground.
		std::unordered_map<engine::core::Name, std::optional<engine::render::TerrainView>> Ground;
		// The light many lamps scatter in fog. One per panel, as it follows the panel's eye.
		std::unordered_map<size_t, engine::render::LampGlowField> Glows;
		// The visible boxes each panel's lights are ordered by.
		std::unordered_map<size_t, engine::render::LightReceivers> LightReceivers;
		studio::PanelImages PanelImages;
		studio::PresentedTime PresentedTime;
		std::unordered_map<engine::core::Name, std::unordered_map<Entity, Editor::PreviewedTrack>>
			AnimationPreviews;
		std::vector<Editor::FreeEye> FreeEyes;
		std::vector<engine::scene::DrawInstance> DrawnInstances;
		// `DrawList::RowsRevision` of the list that `DrawnInstances` is a plain copy of, or
		// zero when it is edited, joined from several or of nothing.
		uint64_t DrawnCopy = 0;
		std::vector<engine::scene::DrawInstance> FrozenVisibleInstances;
		// The drawn viewport's highlights, and a replica's before they are
		// merged in. Rebuilt per viewport; kept for their capacity.
		engine::gui::HighlightFrame Highlights;
		engine::gui::HighlightFrame ReplicaHighlights;
		// The drawn viewport's projected decals. Rebuilt per viewport.
		engine::effects::DecalFrame Decals;
		// One per panel, indexed like `Overlays`; see `Editor::ResolveAdornments`.
		std::vector<engine::render::AdornmentGeometry> Adornments;
		// The lines diagnostics add to the viewport being built. Kept for capacity.
		std::vector<engine::render::AdornmentLine> DiagnosticLines;
		// The probes on show, one list per panel as a view points into its own until it is drawn.
		std::vector<ProbeView> Probes;
		engine::render::LightPathGeometry LightPathProbes;
		std::unordered_map<std::string, Editor::PreviewBounds> PreviewMeshBounds;
		std::unordered_map<uint32_t, engine::scene::FlipbookFacts> ContentTextureFacts;
		// The shapes of the mounted content, merged into each world as it opens.
		//
		// arch-waiver ecs-copy: content belongs to the editor and every world gets its own
		// copy.
		engine::scene::CollisionShapes ContentShapes;
		// The maps of planets that came, which every world shares.
		engine::scene::PlanetMaps ContentPlanetMaps;
		// Delivered content on its way there, and what one frame registers of it.
		//@{
		client::ContentDecoder ContentDecoding;
		engine::game::ArrivingCollision ContentCollision;
		engine::delivery::IntakeBudget RegisterBudget{client::ContentDecoder::FRAME_BYTES};
		//@}
		engine::imagegraph::Content ImageGraphContent;
		client::LiveImageGraphs LiveGraphs;
		engine::render::ShaderLibrary Shaders;
		engine::render::ShaderCompiler ShaderInspector;
		engine::render::ShaderCompilation InspectedShader;
		engine::render::EditableMeshUploader EditableMeshes;
		engine::render::EditableImageUploader EditableImages;
		engine::render::ImageGraphMeshUploader ImageGraphMeshes;
		PlayedSounds Sounds;
		client::VideoLibrary Videos;
		// By `Store::Identity`. After the library, whose worker they hold.
		std::unordered_map<uint64_t, ViewportVideos> VideoStages;
		engine::render::InterfacePass GameInterface;
		engine::render::ViewportFrames ViewportImages;
		// By `Store::Identity`, so two panels on one world share its pictures.
		std::unordered_map<uint64_t, engine::render::RenderCameras> RenderCameras;
		engine::game::UniverseFileOptions UniverseFileSettings;
		engine::game::PreparedWorldImport PreparedWorld;
		struct WorldImportTask {
			// Set to give up waiting for content. Before `Work`, which reads it
			// until it ends.
			std::atomic<bool> Cancelled{false};
			engine::parallel::Arrival<bool> Prepared{"world import"};
			engine::parallel::TaskScope Work{
				"studio.world-import",
				engine::parallel::TaskLane::Background,
				engine::core::ProfileCategory::Assets
			};
		};
		// Reset by Shutdown, which waits for a running import to end.
		std::unique_ptr<WorldImportTask> WorldImport;
		// Never null. Shutdown replaces it, which stops its work.
		std::unique_ptr<RobloxImportJob> RobloxImport = std::make_unique<RobloxImportJob>();
		// Cell bundles a worker fetches for a game being opened or imported. The
		// worker touches `Cells` and the atomics until it ends.
		struct CellWaitTask {
			const char *Title = "";
			std::atomic<bool> Cancelled{false};
			std::atomic<float> Fraction{0.0f};
			FetchedCells Cells;
			std::function<void(FetchedCells &)> Then;
			engine::parallel::Arrival<bool> Fetched{"cell bundles"};
			engine::parallel::TaskScope Work{
				"studio.cell-bundles",
				engine::parallel::TaskLane::Background,
				engine::core::ProfileCategory::Assets
			};
		};
		// Reset by Shutdown, like the import.
		std::unique_ptr<CellWaitTask> CellWait;
		// Files the list of assets shows a picture of, while they are read. Reset by Shutdown.
		//@{
		std::vector<ThumbnailReading> ThumbnailReadings;
		std::unique_ptr<engine::parallel::TaskScope> ThumbnailWork;
		//@}
		engine::game::GameInfo PendingUniverseOpenInfo;
		// The GPU Traffic panel's copy of `core::GpuTraffic`, refreshed each
		// frame it draws unless paused.
		engine::core::GpuTrafficSample GpuTraffic;
		ScriptEditCapture ScriptEdits;
		LocalizationPanel Localization;
		MaterialGraphPanel MaterialGraph;
		InputActionsPanel InputActionMaps;
		// The controls of the person who plays here. Null until a window opens.
		std::unique_ptr<engine::inputactions::ProfileKeeper> InputProfiles;
		EffectTimelinePanel EffectTimeline;
		EffectGraphPanel EffectGraph;
		StreamingPanel Streaming;
		LightProbeBaking LightProbes;
		// The Network panel's stages, added up while it is open and not paused.
		StageTotals NetworkStages;
		// Of the delivery client in use.
		MissingContent ContentMissing;
		FoliageBrushPanel FoliageBrush;
		TerrainBrushPanel TerrainBrush;
		DeviceMonitor Devices;
		// The client world Play has just started, whose panel is still to get the
		// keyboard. See `Editor::ResolveFocusedViewport`.
		WorldId PlayedWorldToFocus;
		// The draw list the native accessibility tree was made from. The tree is read by nobody
		// on most machines, and a list with the same signature makes the same tree.
		uint64_t AccessibilitySignature = 0;

		// The Content Processing panel: which source it reads, and what it keeps of it.
		ContentProcessingPanel Processing;

		VegetationPanel Vegetation;
		StrandEditorPanel Strands;
		BiomeEditorPanel Biomes;
		PlanetPanel Planets;
		automation::ScreenshotFolder Screenshots;
		PhysicsSettingsPanel PhysicsSettings;
		SurfaceMaskPanel SurfaceMasks;
		// The document the Render Pipeline panel edits. Its canvas is drawn by
		// `Editor::RenderPipelineCanvas`.
		RenderPipelineWorkspace RenderPipelines;
		// Every import of source art, whoever asked for it.
		AssetImports Imports{engine::assets::DefaultLocalPaths()};
		// The generation of `RenderPipelines` the canvas was last told about, and the
		// document it showed then.
		uint64_t RenderPipelineGeneration = 0;
		std::pair<engine::core::Name, size_t> RenderPipelineShown;
		RenderPipelineNaming RenderPipelineNamed = RenderPipelineNaming::None;
		// Whether the open name dialog has a refusal to show.
		bool RenderPipelineNameRefused = false;
		// Made on first use, because it speaks for the editor that owns this.
		std::unique_ptr<Editor::BreakpointRuns> BreakRuns;
		BreakpointHistoryView BreakHistory;
		RenderPipelineLayerForm RenderPipelineLayerEdit;
		// What the Properties panel offers an effect component.
		render_pipeline::EffectNodeCache RenderEffects;
		// What the Components panel lists for the selection, and the size of each row.
		//@{
		ComponentPanelLayout ComponentLayout;
		detail::ClippedRows ComponentRows;
		//@}
		// The panel a right or middle press gave the keyboard to while the inspectors
		// stay on `Editor::FocusedViewport`, or `NO_VIEWPORT`. `Editor::DriveCamera`
		// flies it until the keyboard goes elsewhere or a left click chooses a panel.
		size_t FlownViewport = NO_VIEWPORT;
		UpdatesPanel Updates;
		MemoryGraphs Memory;
		// The profilers as a page in a browser, and the panel that starts and stops it.
		//@{
		engine::dashboard::Dashboard Web;
		bool ShowWeb = false;
		// The port the panel's button opens. The one that is open is `Web.Port()`.
		int WebPort = engine::dashboard::DEFAULT_STUDIO_PORT;
		// Why the last start or the last try to open a browser failed, or empty.
		std::string WebFailure;
		//@}
	};
}
