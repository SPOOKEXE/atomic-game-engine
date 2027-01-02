#pragma once

// The engine-owned boundary between a world and one rendered frame.
//
// Client and Studio both present the same scene vocabulary. The derived rows
// and graph installation rules live here so either host cannot quietly omit a
// frame input or choose a different fallback pipeline.
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/graph/RowBounds.hpp>
#include <engine/render/SceneLight.hpp>
#include <engine/render/SurfaceView.hpp>
#include <engine/render/View.hpp>
#include <engine/render/capture/DataCapture.hpp>
#include <engine/render/presentation/PresentationDamage.hpp>
#include <engine/render/presentation/WrittenRows.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/environment/ReceiverIndex.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::graph {
	class PipelineSet;
	enum class RecursionSource : uint8_t;
}

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct SurfaceSlot;
}

namespace engine::render {
	class Renderer;

	// Selects the active first-person Humanoid body, including a held camera's
	// original rig: the followed humanoid when the eye sits at its drawn head.
	// Clears both selections for an eye further out or other subjects.
	void SelectFirstPersonBody(const ecs::Store &store, View &view);

	// Resolves EyePlayer against this world's current player-character links.
	// Missing or ambiguous identities clear EyeRig; held camera copies are omitted.
	void ResolveEyeBody(ecs::Store &store, View &view);

	// A fresh nonzero `DrawList::RowsRevision`, unique across every list in the process.
	uint64_t NextDrawRowsRevision();

	// The pose one skinned row wore on the last tick and on this one, relative to
	// its part, so that it can be drawn between the two as a plain part is.
	struct SkinPose {
		// Joint transforms of the last tick that was drawn.
		std::vector<core::CFrame> Last;
		// Joint transforms of the tick being drawn.
		std::vector<core::CFrame> Now;
		// The tick `Now` belongs to.
		uint64_t Tick = 0;
		// Ticks from `Last` to `Now`. More than one when ticks pass undrawn.
		uint64_t Gap = 1;
		// The collection that used this pose last. A row that was away for one
		// starts anew.
		uint64_t Collection = 0;
		// Where that collection put its joints, for another row of the same source.
		uint32_t First = 0;
		// `DrawInstance::Cuts` of the row. After a cut the pose starts anew too.
		uint16_t Cuts = 0;
		// The rig's bones in walk order, that rig, and the store's count of bones
		// that came and went and parent column they were gathered at.
		//@{
		std::vector<ecs::Entity> Bones;
		ecs::Entity BonesOf;
		uint64_t BonesLayout = 0;
		uint64_t BonesParents = 0;
		//@}
		// Whether the pose moves from picture to picture, as `RenderStepped`
		// writes it. It is drawn as it is.
		bool EveryPicture = false;
		// Whether the pose of this tick was drawn twice, and whether it moved.
		//@{
		bool Repeated = false;
		bool Moved = false;
		//@}
	};

	// What one world publishes for a presentation host to draw.
	//
	// This is derived state in the ECS. Its capacity survives between frames,
	// while serialisation deliberately writes no instances because PreRender
	// rebuilds them before use.
	struct DrawList {
		// Revisions distinguish value edits from component membership changes.
		struct SourceRevision {
			uint64_t Writes = 0;	 // Writes to existing component values.
			uint64_t Membership = 0; // Entities gaining or losing the component.
		};

		// Source epochs last inspected by CollectInstances. Named fields keep a
		// new source component from being coupled to an array position.
		// Last inspected revision for each source component.
		struct SourceRevisions {
			// Source revision for world transforms.
			SourceRevision Transform{};
			// Source revision for prior-tick transforms.
			SourceRevision PreviousTransform{};
			// Source revision for visibility bounds.
			SourceRevision Bounds{};
			// Source revision for visual components.
			SourceRevision Visual{};
			// Source revision for surface appearance.
			SourceRevision SurfaceAppearance{};
			// Source revision for visibility tags.
			SourceRevision Tags{};
			// Source revision for local transparency modifiers.
			SourceRevision LocalTransparency{};
			// Source revision for parts only this machine shows.
			SourceRevision LocalReveal{};
			// Source revision for things put elsewhere without a movement.
			SourceRevision PlacementCut{};
			// Source revision for character limb membership.
			SourceRevision CharacterLimb{};
			// Source revision for skeleton data.
			SourceRevision Skeleton{};
			// Source revision for bone data.
			SourceRevision Bone{};
			// Source revision for render enablement.
			SourceRevision Rendered{};
			// Source revision for automatic level of detail.
			SourceRevision LODAuto{};
			// Source revision for custom level of detail.
			SourceRevision LODCustom{};
			// Source revision for level of detail settings.
			SourceRevision LODSettings{};
			// Source revision for LOD hide distances.
			SourceRevision LODHider{};
			// Source revision for impostor distances.
			SourceRevision LODImpostor{};
			// Source revision for the instance tree, which inherited LOD rows follow.
			SourceRevision Hierarchy{};
			// Source revision for render effects.
			SourceRevision RenderEffects{};
		};

		// The parent of every instance on a drawn row's ancestor path, as it was
		// when inherited LOD rows were last resolved. A tree edit re-resolves only
		// the rows under an instance whose parent differs from this. Empty while
		// the world holds no inheritable LOD row.
		std::unordered_map<uint64_t, uint64_t> LodResolvedParents;

		// One row per visible scene instance.
		std::vector<scene::DrawInstance> Instances;
		// Moves whenever any row in Instances may have changed: a rebuild, a
		// pose refresh, derived seam and particle rows, or a capture label. A
		// quiet collection leaves it alone, so hosts pass it on as
		// `View::InstanceRevision` and presentation signing skips the row hash.
		// Values come from `NextDrawRowsRevision`, unique in the process, so a
		// replaced world never repeats an earlier list's revision. Zero means
		// never collected.
		uint64_t RowsRevision = 0;
		// The rows the last collection wrote that moved `RowsRevision`, when it knew them.
		WrittenRows Written;
		// Sorted entity IDs for the world-drawable rows, before transparent rows are filtered.
		std::vector<uint64_t> DrawableSourceIds;
		// Entity IDs in row order from the build that sorted DrawableSourceIds.
		std::vector<uint64_t> DrawableSourceOrder;
		// Where each of DrawableSourceIds stands in DrawableSourceOrder.
		std::vector<uint32_t> DrawableSourcePositions;
		// The row each place of DrawableSourceOrder has in Instances, or NO_ROW when
		// it is fully transparent. Empty while every place is its own row.
		static constexpr uint32_t NO_ROW = 0xFFFFFFFFu;
		std::vector<uint32_t> SourceRows;
		// One for each place of DrawableSourceOrder that is drawn between two ticks,
		// and how many of those there are. Empty while nobody has looked.
		std::vector<uint8_t> SourceMoves;
		size_t MovingSources = 0;
		// How many rows were made from their components, and how many were placed,
		// since the world was made. For tests and benchmarks.
		uint64_t RowsMade = 0;
		uint64_t RowsPlaced = 0;
		// Stable object identities indexed by captured object-id values.
		std::vector<DataCaptureObjectLabel> ObjectLabels;
		// Stable semantic identities indexed by captured class values.
		std::vector<DataCaptureSemanticLabel> SemanticLabels;
		// Stable part identities indexed by captured part-id values.
		std::vector<DataCapturePartLabel> PartLabels;
		// False when ObjectLabels cannot describe this draw list completely.
		bool ObjectLabelsValid = true;
		// False when SemanticLabels cannot describe this draw list completely.
		bool SemanticLabelsValid = true;
		// False when PartLabels cannot describe this draw list completely.
		bool PartLabelsValid = true;

		// Joint transforms for those instances, flattened into one allocation.
		std::vector<core::CFrame> JointFrames;

		// What the skinned rows wore on their last ticks, by source entity.
		std::unordered_map<uint64_t, SkinPose> SkinPoses;
		// The rows whose source has a `Skeleton`, found by the last collection
		// that looked at every row. A `Skeleton` added or taken off moves
		// `Revisions.Skeleton.Membership`, and that makes the next one look again.
		std::vector<uint32_t> SkinnedRows;
		// Counts palette collections, to find the poses no row wears any more.
		uint64_t SkinCollections = 0;

		// The source-built prefix excludes portal clones and face markers. Keeping
		// it lets a quiet object layer reuse interpolation and palette work while
		// those view-derived rows are rebuilt independently.
		size_t BaseInstanceCount = 0;

		// Derived cache state that deliberately does not cross snapshots.
		SourceRevisions Revisions{};
		// Entity count used to size the cached source rows.
		size_t SourceEntityCount = 0;
		// Number of skeletons represented by the cached source rows.
		size_t SkeletonCount = 0;
		// Number of bones represented by the cached joint palette.
		size_t BoneCount = 0;
		// Whether the last collection skinned a `scene::AnimationPreview` pose.
		bool PreviewPosed = false;
		// Whether source rows are ready for collection.
		bool SourcesReady = false;
		// Whether DrawableSourceIds describes the current source rows.
		bool DrawableSourcesReady = false;
		// Whether the draw list was built from interpolated tick state.
		bool HasInterpolation = false;
		// Whether a skinned pose may look different in the next picture of the
		// same tick. The rows stand, and only the palettes are built again.
		bool PosesMove = false;
	};

	// Renderer settings that affect scene pixels without changing a draw row.
	struct ScenePresentationState {
		// Lighting, animation, resource, surface, shader, and debug inputs.
		//@{
		scene::WorldLighting Lighting;
		uint64_t Animation = 0;
		uint64_t Resources = 0;
		uint32_t SurfaceBounces = 0;
		uint32_t SurfaceLimit = 0;
		core::Name PostProcess;
		bool Untextured = false;
		bool Wireframe = false;
		//@}

		// What everything but the draw rows signed as the last time, kept by a
		// caller that only asks whether a picture changed. While that moves, as it
		// does under a moving camera, the rows are not read and the object
		// signature is one that never comes again. Null reads them each time.
		uint64_t *LastBesideRows = nullptr;

		// Whether to leave the draw rows and the poses of their skins out, for a caller that
		// follows those row by row.
		bool BesideRows = false;
	};

	// Signs all inputs that can change the scene layer. Game and host interface
	// signatures deliberately do not enter this value.
	uint64_t ScenePresentationSignature(const View &view, const ScenePresentationState &state);

	// The same scene inputs split by resident source for cache diagnostics.
	ScenePresentationSignatures
	ScenePresentationSignaturesOf(const View &view, const ScenePresentationState &state);

	// Signs resolved lighting and local lights without reading padding. Portal-image renewal uses this
	// value because its reply must stay stable for equivalent copied world snapshots.
	uint64_t
	LightingPresentationSignature(const scene::WorldLighting &lighting, std::span<const SceneLight> lights);

	// Signs inputs that can move an invisible particle layer back into a camera.
	// CPU simulation time is absent, so an off-camera resident pool can advance
	// without invalidating pixels. GPU fields include their clock because live
	// device positions have no retained host bounds to prove they remain invisible.
	uint64_t ParticleVisibilitySignature(const View &view);

	// Whether a ribbon looks otherwise in every frame though its geometry stands: one with
	// a `ContentEffect`, whose grain moves on the renderer's clock. No signature holds that
	// clock. A face image never has one.
	bool RibbonsFollowClock(const View &view);

	// Signs the ribbons that may show in a picture, or in any of several.
	//
	// @param sights What the pictures see.
	// @return Zero when no ribbon is in sight, or none when one of those in sight looks
	//         otherwise in every frame.
	std::optional<uint64_t> SeenRibbonsSignature(const View &view, std::span<const graph::Frustum> sights);

	// Whether the selected Lighting children produce an environment layer.
	// Base lighting still affects objects, but an empty Lighting service has no
	// sky, atmosphere or clouds to retain and is therefore not a cache source.
	bool EnvironmentLayerPresent(const scene::WorldLighting &lighting);

	// Signs the target geometry independently from its contents.
	uint64_t ViewportPresentationSignature(uint32_t width, uint32_t height);

	// Everything one frame of a world's particles needs.
	struct ParticleFrame {
		// One batch per emitter with a live resident block.
		std::vector<ParticleBatch> Batches;

		// Number of resident particle slots required for this world.
		uint32_t Pool = 0;

		// Number of blocks the world has allocated.
		uint32_t BlockCount = 0;

		// The world's origin the blocks are relative to.
		//
		// arch-waiver ecs-copy: a frame's value for the renderer, which reads no store.
		world::WorldOrigin Origin;

		// Monotonically identifies the collected presentation state.
		uint64_t Revision = 0;

		// Monotonically identifies emitter membership and draw-state ordering.
		uint64_t LayoutRevision = 0;

		// Monotonically identifies resident block parameter and curve content.
		uint64_t ResidentRevision = 0;

		// Source identity and source revisions represented by this snapshot.
		//@{
		core::Name SourceWorld;
		uint64_t SourceRevision = 0;
		uint64_t SourceLayoutRevision = 0;
		uint64_t SourceResidentRevision = 0;
		uint64_t SourceSelectionRevision = 0;
		//@}

		// The optional emitter selection represented by this snapshot. Stored so
		// switching between a complete client frame and a filtered editor frame
		// cannot reuse the other one's batch membership. The predicate itself is
		// call-local and never crosses the world boundary.
		core::Name SourceSelection;

		// Copies of blocks used when the frame outlives the store boundary.
		//@{
		std::vector<effects::EmitterBlock> Blocks;
		std::vector<effects::EmitterSpawnState> SpawnStates;
		std::vector<effects::EmitterRuntime> RuntimeStates;
		//@}

		// The pool's bursts that start somewhere else than their emitter.
		std::vector<effects::ParticleBirths> Births;

		// Whether batch pointers already name Blocks.
		bool Detached = false;

		// Copies pointed-to blocks into this frame and repoints every batch.
		void Detach();

		// Clears frame-local arrays while preserving their capacity.
		void Clear();
	};

	// Optional membership rule for a particle presentation snapshot.
	//
	// The predicate is a plain function pointer because collection is a hot
	// boundary and owns no callable allocation. Revision must change whenever
	// state read only by the predicate changes.
	struct ParticleBatchSelection {
		// Non-owning test applied while the world is entered.
		using Predicate = bool (*)(const ecs::Store &, ecs::Entity, const effects::ParticleEmitter &);

		// Stable policy name, predicate, and caller-owned invalidation revision.
		//@{
		core::Name Name;
		Predicate Includes = nullptr;
		uint64_t Revision = 0;
		//@}
	};

	// The regular presentation packet interpolates between completed ticks. A
	// data-factory snapshot instead renders the current completed tick exactly.
	enum class DrawCollectionTime : uint8_t { Interpolated, CurrentTick };

	// Rebuilds the world-owned draw list from visible scene rows.
	//
	// Interpolation and device-neutral draw payload construction happen once
	// here for every presentation host. The resulting resource is consumed by
	// the renderer and serialises as derived state.
	//
	// @param store The world being presented.
	void CollectInstances(ecs::Store &store);
	// Rebuilds the draw list using the requested completed-tick time policy. What
	// is collected beside the rows of `CurrentTick` needs a `scene::PictureAtTick`.
	void CollectInstances(ecs::Store &store, DrawCollectionTime time);

	// Rebuilds the flat joint palette and assigns each skinned draw row its run.
	// Useful to both the live-world and replicated collectors.
	//
	// The bones stand where their part is on this tick, and the palette is taken
	// relative to that, so they follow the row to wherever it is drawn. The pose
	// itself goes from the last tick's to this one's by `alpha`. A row that was
	// not drawn before, and a pose written anew for every picture, are drawn as
	// they are.
	//
	// @param alpha    How far the picture is from the last tick to this one.
	// @param sameRows Whether the rows and who has a `Skeleton` are as they were
	//                 at the last collection. Only the skinned ones are visited then.
	void
	CollectSkinPalettes(ecs::Store &store, DrawList &drawList, float alpha = 1.0f, bool sameRows = false);

	// Copies the palettes referenced by copied rows into their destination and
	// rewrites every offset. An invalid source range becomes an unskinned row.
	void RebaseSkinPalettes(
		std::span<scene::DrawInstance> instances,
		std::span<const core::CFrame> source,
		std::vector<core::CFrame> &destination
	);

	// Collects a world's resident particle inputs into one frame snapshot.
	//
	// Batches initially borrow the world's blocks. Call ParticleFrame::Detach
	// before leaving the store boundary when rendering happens later.
	//
	// @param store The world being presented.
	// @param frame Cleared and filled with the complete particle input.
	// @param selection Optional emitter membership rule and its revision.
	// @return The number of live emitter batches.
	size_t CollectParticleBatches(
		ecs::Store &store, ParticleFrame &frame, const ParticleBatchSelection &selection = {}
	);

	class LightReceivers;

	// Collects and orders the lights relevant to one camera.
	//
	// A light stands where its part is drawn in this picture. Lights without a
	// parent transform, and lights marked scene::OutsideWorld,
	// are skipped, then the result is capped by distance from their influence
	// volume to visible receiver bounds. Portal
	// transport is captured as a bounded seam light field by the render graph,
	// keeping a wide local lamp from multiplying into point lights at every mouth.
	// An empty receiver span falls back to the camera point for callers that do
	// not own a view.
	//
	// @param store The world being presented.
	// @param eye The camera position used when no visible receiver is supplied.
	// @param receivers Visible world-space receiver bounds used for ordering.
	// @param lights Cleared and filled, preserving capacity.
	// @param rest When given, cleared and filled with the lights over the cap, for `LampGlowField`.
	//             They come in no order and without a housing or a factory id.
	// @param kept When given, what `receivers` came from, which may answer for them.
	// @return The number of lights written.
	size_t CollectLights(
		ecs::Store &store,
		const core::Vector3 &eye,
		std::span<const core::AABB> receivers,
		std::vector<SceneLight> &lights,
		std::vector<SceneLight> *rest = nullptr,
		LightReceivers *kept = nullptr
	);

	// Whether `CollectLights` has more to order than fits, so that the visible receivers are
	// worth finding. They are every box in the picture, and most
	// worlds have a few lamps.
	//
	// @since v0.28
	bool WantsLightReceivers(ecs::Store &store);

	// The visible receivers `CollectLights` orders one camera's lights by.
	//
	// Keep one for each camera, and hand it to `CollectLights` with what `Collect` gave. It holds
	// the boxes of that camera's rows, so a frame makes them again only for the rows that moved.
	// Of rows that stand still it also keeps a tree, and then no frame looks at all of them:
	// each light's search asks only of the rows near it whether the camera sees them.
	//
	// @since v0.28
	class LightReceivers {
	  public:
		// Which receivers of `Index` the camera of the last `Collect` sees.
		struct SeenFilter final : scene::ReceiverFilter {
			const LightReceivers &Of;
			explicit SeenFilter(const LightReceivers &of) : Of(of) {}
			bool MayCount(const core::AABB &box) const override {
				return Of.Seen.Intersects(box);
			}
			bool Counts(uint32_t row) const override {
				return Of.Bounds.Sees(Of.Rows, row, Of.Seen, Of.Smallest);
			}
		};

		// @param store The world the lights are in.
		// @param instances The camera's draw rows.
		// @param frustum What it sees.
		// @param revision The rows' `View::InstanceRevision`.
		// @param smallest What looks smaller asks for no light.
		// @param written The rows' `View::Written`.
		// @return A box for each visible row, valid until the next call. None when the world
		//         has no more lights than fit, as their order then says nothing, and none
		//         when `Nearest` answers.
		std::span<const core::AABB> Collect(
			ecs::Store &store,
			std::span<const scene::DrawInstance> instances,
			const graph::Frustum &frustum,
			uint64_t revision = 0,
			const graph::SmallestSeen &smallest = {},
			const WrittenRows *written = nullptr
		);

		// The tree, when it is what answers for the last `Collect`, or null. The rows have to be
		// those of that call still.
		const scene::ReceiverIndex *Index() const {
			return Answers ? &Tree : nullptr;
		}

		// How near a light is to the nearest receiver of all, seen or not. No camera brings it
		// nearer, so most lights are ruled out by this alone.
		struct Near {
			// The bits of the two distances a light is ordered by, the first of them on top.
			uint64_t Distances = 0;
			// What they were measured for.
			core::Vector3 Position;
			float Range = 0.0f;
			bool Known = false;
		};

		// That of each light, while `Index` answers. Measured only for those that changed.
		//
		// @param standing How many of `lights` are those of the last call if `revision` is too.
		std::span<const Near>
		NearestOf(std::span<const SceneLight> lights, size_t standing, uint64_t revision);

	  private:
		// Frames that rows have to stand still for a tree over them to be worth making.
		static constexpr uint32_t STANDS = 8;

		graph::RowBounds Bounds;
		std::vector<uint32_t> Visible;
		std::vector<core::AABB> Boxes;
		std::vector<uint32_t> Skinned;
		scene::ReceiverIndex Tree;
		std::vector<Near> NearLights;
		uint64_t NearRevision = 0;
		graph::Frustum Seen;
		graph::SmallestSeen Smallest;
		std::span<const scene::DrawInstance> Rows;
		uint64_t Promise = 0;
		uint32_t Stood = 0;
		bool Answers = false;
	};

	// Convenience for collectors outside a camera view. The camera point is the
	// only available receiver, so view-aware callers should use the overload.
	inline size_t
	CollectLights(ecs::Store &store, const core::Vector3 &eye, std::vector<SceneLight> &lights) {
		return CollectLights(store, eye, {}, lights);
	}

	// Builds one renderer key for an authored profile in one world.
	//
	// A runtime pipeline is local to one world even when several worlds select
	// the same authored profile. Diagnostic and capture callers must derive this
	// key from the world they have already validated.
	//
	// @param profile The authored profile name.
	// @param world The stable world number that owns the runtime graph.
	// @return The renderer key for this profile in that one world.
	core::Name WorldPipelineKey(core::Name profile, uint64_t world);

	// Builds the renderer key for the frame that the inner views of one installed
	// graph draw with (`graph::RecursionSettings::Graph`). It keeps the world of
	// `outer`, and a doorway's copy is not the frame itself: it also hands its
	// picture to the doorway.
	//
	// @param outer  The key of the graph that names the frame.
	// @param source What the inner views are for.
	// @param frame  The frame's name in its set.
	core::Name InnerPipelineKey(core::Name outer, graph::RecursionSource source, core::Name frame);

	// Installs one universe rendering profile under a world-qualified key.
	//
	// The selected profile is tried first, from the universe's documents or the
	// engine's `graph::BuiltinFrames`, followed by DefaultPBR and the
	// remaining authored profiles. Invalid documents are reported and skipped,
	// except that a refused update to a profile this world already draws with leaves
	// the installed one in place. Nothing is removed before its replacement is in.
	// An invalid return selects the renderer's engine default graph.
	//
	// The frames it names for its inner views are installed beside it, under
	// `InnerPipelineKey`. One that is missing or refused is reported, and those
	// views draw with what they drew with before.
	//
	// @param profiles The universe-authored pipeline documents.
	// @param renderer The runtime pipeline cache.
	// @param world The stable world number used to qualify the installed key.
	// @param selected The profile selected by the world.
	// @return The installed key, or an invalid name when every candidate failed.
	core::Name InstallWorldPipeline(
		const graph::PipelineSet &profiles, Renderer &renderer, uint64_t world, core::Name selected
	);

	// Registers the engine-owned presentation resources under stable names.
	//
	// Idempotent. Call before any store first asks for DrawList's component id.
	void RegisterPresentationComponents();
	// Applies request-local slots to copied rows from this world only. Rows from
	// foreign presentation messages retain their independently owned indices.
	void ApplySurfaceSlots(
		std::span<scene::DrawInstance> instances, std::span<const scene::SurfaceSlot> slots, core::Name world
	);

	// Copies surface views in entity order. An explicit viewer derives mirror
	// frames through scene::ReflectCamera without changing the active camera.
	// A surface camera marked scene::OutsideWorld, or parented to no part, is
	// skipped.
	size_t CollectSurfaceViews(
		ecs::Store &store,
		std::vector<SurfaceView> &views,
		const View *viewer = nullptr,
		std::span<const scene::SurfaceSlot> slots = {}
	);

}
