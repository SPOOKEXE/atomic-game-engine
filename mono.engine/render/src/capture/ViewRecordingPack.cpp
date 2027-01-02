// The instance packing phase of a view recording: scene rows become device
// layout rows and only changed ranges are staged for upload.

#include "ContentHash.hpp"
#include "DisplayColour.hpp"
#include "bodies/BodyField.hpp"
#include "capture/ViewPreparation.hpp"
#include "groups/InstanceGroups.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "weather/RainGpu.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstring>
#include <limits>
#include <span>
#include <sstream>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {

		template <typename Value>
		void StageRanges(
			Value *destination, std::span<const InstanceUploadRange> ranges, std::span<const Value> source
		) {
			for (const InstanceUploadRange &range : ranges) {
				std::memcpy(
					destination + range.First,
					source.data() + range.First,
					static_cast<size_t>(range.Count) * sizeof(Value)
				);
			}
		}

		// What a probe found for a draw slot, kept in `SlotInstanceCurrent`.
		// The packed row is current, the key holds a stale slot, or neither.
		constexpr uint8_t RESIDENT_MISSING = 0;
		constexpr uint8_t RESIDENT_CURRENT = 1;
		constexpr uint8_t RESIDENT_HELD = 2;
		// Set beside the state when a parallel finish claimed the slot.
		constexpr uint8_t RESIDENT_CLAIMED = 0x80;
	}

	// The instance rows, the slot tables beside them, and the occlusion plan
	// that partitions the opaque head.
	//
	// **This is where a `CFrame` and a `Color3` become a `mat4` and an RGBA,
	// and it is the only place in the engine that happens.** A world produces
	// scene data; a device layout is this module's business. The conversion
	// updates stable host slots, then only changed packed rows are staged for the
	// resident device pool. Visibility and order are a separate uint stream.
	//
	// **A phase of `Begin` rather than a node**, because nothing here
	// touches the device queue: the copy pass it stages for is submitted by
	// `RecordUploads`, which is what the `delta-upload` node calls.
	void ViewPreparation::PackInstances() {
		ENGINE_PROFILE_CAT("pack instances", core::ProfileCategory::Render);
		Impl *const state = this->State;
		const core::CFrame &behaviourFrame = Input.VisibilityCameraFrame;
		const uint32_t uploadCount = Prepared.UploadCount;
		const uint32_t sceneCount = Prepared.SceneCount;
		const uint32_t cameraBase = sceneCount;
		const uint32_t plainOpaque = Prepared.PlainOpaque;
		const bool occlusionCulling = Prepared.OcclusionCulling;
		bool &haveInstances = Prepared.HaveInstances;
		Impl::SceneSlot &target = state->SlotAt(Input.TargetSlot);
		// Resident rows belong to the store they came from. A Play client view
		// shares its authority's content identity, but its rows are keyed by its
		// own world, and sharing one residency made each view release the
		// other's rows and upload them again.
		const bool ownStore = Input.Source->ParticleWorldName.IsValid();
		Impl::InstanceWorld &residentWorld = state->InstanceWorldFor(
			ownStore ? Input.Source->ParticleWorld : Input.Source->World,
			ownStore ? Input.Source->ParticleWorldName : Input.Source->WorldName
		);
		state->ActiveInstanceWorld = &residentWorld;
		state->ActiveRain = nullptr;
		if (state->Rain)
			if (const auto rain = state->Rain->Worlds.find(Input.World); rain != state->Rain->Worlds.end())
				state->ActiveRain = &rain->second;
		InstanceResidency &residency = residentWorld.Instances;
		{
			ENGINE_PROFILE_CAT("begin instance residency", core::ProfileCategory::Render);
			residency.BeginFrame(state->FrameCounter);
		}
		{
			ENGINE_PROFILE_CAT("prepare instance metadata", core::ProfileCategory::Render);
			target.InstanceIndices.resize(uploadCount);

			state->SlotMesh.Kept().resize(sceneCount);
			state->SlotTexture.Kept().resize(sceneCount);
			state->SlotContentOwner.Kept().resize(sceneCount);
			state->SlotShaderOwner.Kept().resize(sceneCount);
			state->SlotImageGraphWorld.Kept().resize(sceneCount);
			state->SlotImageGraphFallbackWorld.Kept().resize(sceneCount);
			state->SlotNormalMap.Kept().resize(sceneCount);
			state->SlotRoughnessMap.Kept().resize(sceneCount);
			state->SlotOcclusionMap.Kept().resize(sceneCount);
			state->SlotHeightMap.Kept().resize(sceneCount);
			state->SlotMetalnessMap.Kept().resize(sceneCount);
			state->SlotEmissiveMap.Kept().resize(sceneCount);
			state->SlotPackedPbrMap.Kept().resize(sceneCount);
			state->SlotSpecularFactor.Kept().resize(sceneCount);
			state->SlotTransmissionFactor.Kept().resize(sceneCount);
			state->SlotIndexOfRefraction.Kept().resize(sceneCount);
			state->SlotThickness.Kept().resize(sceneCount);
			state->SlotScatterMap.Kept().resize(sceneCount);
			state->SlotScatter.Kept().resize(sceneCount);
			state->SlotMaterialTexture0.Kept().resize(sceneCount);
			state->SlotMaterialValues.Kept().resize(sceneCount);
			state->SlotMaterialTexture1.Kept().resize(sceneCount);
			state->SlotPackedPbrChannels.Kept().resize(sceneCount);
			state->SlotResample.Kept().resize(sceneCount);
			state->SlotShadowDetail.Kept().resize(sceneCount);
			state->SlotBox.resize(sceneCount);
			state->SlotTwoSided.Kept().resize(sceneCount);
			state->SlotCarries.Kept().resize(sceneCount);
			state->SlotShader.Kept().resize(sceneCount);
			state->SlotTags.Kept().resize(sceneCount);
			state->SlotInstanceKey.resize(sceneCount);
			state->SlotInstanceCurrent.resize(sceneCount);
			// Written for every slot only after a view that chose levels. The rest of the
			// time it is as long as the scene and says nothing.
			if (!state->SlotLodPlain) state->SlotLod.clear();
			state->SlotLod.resize(uploadCount, NO_LOD_DRAW);
			state->SlotLodPlain = true;
			state->SceneSlotOfSource.resize(sceneCount);
			std::swap(state->LodFrame, state->LodKept);
			state->LodFrame.Clear();
			state->Lod.Ready = false;
		}
		// What a packed row comes from besides its scene row. Not `ContentSignature`, which
		// also moves with a texture, a pipeline or a lens's clock and would have every row
		// looked up again for it.
		uint64_t sourceSignature = scene::MixSignature(state->Meshes.Edition(), Input.Source->World);
		for (const core::Name &name :
			 {Input.Source->WorldName, Input.Source->ContentOwner, residentWorld.Name})
			sourceSignature = scene::MixSignature(sourceSignature, name.Id());
		sourceSignature = scene::MixSignature(sourceSignature, state->ShaderOwnersFollowWorlds ? 1 : 0);
		sourceSignature = scene::MixSignature(sourceSignature, residentWorld.Id);
		for (const WorldContentOwner &binding : Input.Source->ForeignContentOwners) {
			sourceSignature = scene::MixSignature(sourceSignature, binding.World.Id());
			sourceSignature = scene::MixSignature(sourceSignature, binding.Owner.Id());
		}
		if (std::exchange(target.InstanceSourceSignature, sourceSignature) != sourceSignature)
			target.InstanceSourcesReady = false;
		const bool seenNone = residency.SeenNone();
		const SceneRowWatch::Changes &changes = Prepared.SceneRowChanges;
		// A list that is longer or shorter by what is known is followed like any other.
		const size_t hadRows = target.InstanceSources.size();
		const bool resized = hadRows != sceneCount;
		bool haveOwnSources =
			target.InstanceSourcesReady && hadRows == (changes.Known ? changes.Had : sceneCount);
		// Targets drawing one world share its resident rows, so a frame of another
		// target can release a slot this one retained, or this target can now draw
		// a different world. Retained slots are reused only while still held.
		if (haveOwnSources && target.InstanceSourcesGeneration != residency.Generation()) {
			ENGINE_PROFILE_CAT("resident.scene.revalidate", core::ProfileCategory::Render);
			const auto released = residency.ReleasedSince(target.InstanceSourcesGeneration);
			const auto free = [&](uint32_t slot) {
				return slot >= target.InstanceOwners.size() || target.InstanceOwners[slot] == 0;
			};
			// Few slots that went are looked up among those this target names.
			if (target.InstanceOwnersReady && !target.InstanceSourcesShared && released &&
				std::ranges::all_of(*released, free))
				target.InstanceSourcesGeneration = residency.Generation();
			else
				for (const Impl::SceneSlot::InstanceSourceRow &cached : target.InstanceSources) {
					if (!residency.Holds(cached.ResidentSlot, cached.Key)) {
						haveOwnSources = false;
						target.InstanceSourcesReady = false;
						break;
					}
				}
			if (haveOwnSources) target.InstanceSourcesGeneration = residency.Generation();
		}
		// The rows that changed, when they are known and few enough to follow one by one.
		// `Known` compares with the rows this target packed last, so nothing else moved.
		constexpr size_t MOST_FOLLOWED = 4096;
		const bool followChanges = haveOwnSources && changes.Known && !target.InstanceSourcesShared &&
								   changes.Rows.size() <= MOST_FOLLOWED &&
								   changes.Rows.size() * SceneRowWatch::BUSY_SHARE <= sceneCount;
		if (resized && !followChanges) haveOwnSources = false;
		// Or every row is the one it was, and may only stand somewhere else.
		const bool followMoved =
			haveOwnSources && !followChanges && changes.OnlyMoved && !target.InstanceSourcesShared;
		const bool rebuildOwnSources =
			!haveOwnSources || (!followChanges && !followMoved &&
								(Prepared.Damage.Objects || (changes.Known && !changes.Rows.empty())));
		bool sourceOrderRetained = false;
		bool metadataRetained = false;
		// The slots this target names no more, when it named every live one before.
		const bool coversAll = followChanges && residency.Covers(target.InstanceCoverage);
		std::vector<uint32_t> &left = state->SlotsLeft;
		left.clear();
		const auto knowOwners = [&] {
			if (std::exchange(target.InstanceOwnersReady, true)) return;
			target.InstanceOwners.assign(residency.SlotCount(), 0);
			for (size_t source = 0; source < std::min<size_t>(hadRows, sceneCount); source++)
				target.InstanceOwners[target.InstanceSources[source].ResidentSlot] = uint32_t(source + 1);
		};
		if (!haveOwnSources) {
			target.InstanceSources.resize(sceneCount);
			target.InstanceSourcesReady = false;
		} else if (resized) {
			knowOwners();
			for (size_t source = sceneCount; source < hadRows; source++) {
				left.push_back(target.InstanceSources[source].ResidentSlot);
				target.InstanceOwners[left.back()] = 0;
			}
			target.InstanceSources.resize(sceneCount);
			target.InstanceCoverage = 0;
			target.SceneIndexStamp++;
		}

		const core::Name viewWorld = Input.Source->WorldName;
		const auto writeMetadata = [&](uint32_t drawSlot,
									   const scene::DrawInstance &instance,
									   const MeshEntry *mesh) {
			state->SlotMesh[drawSlot] = mesh;
			state->SlotTexture[drawSlot] = instance.Texture;
			state->SlotContentOwner[drawSlot] = Input.Source->ContentOwnerOf(instance.SourceWorld);
			state->SlotShaderOwner[drawSlot] = state->ShaderOwnerOf(*Input.Source, instance.SourceWorld);
			state->SlotImageGraphWorld[drawSlot] =
				instance.SourceWorld.IsValid() ? instance.SourceWorld : viewWorld;
			state->SlotImageGraphFallbackWorld[drawSlot] = viewWorld;
			state->SlotNormalMap[drawSlot] = instance.NormalMap;
			state->SlotRoughnessMap[drawSlot] = instance.RoughnessMap;
			state->SlotOcclusionMap[drawSlot] = instance.OcclusionMap;
			state->SlotHeightMap[drawSlot] = instance.HeightMap;
			state->SlotMetalnessMap[drawSlot] = instance.MetalnessMap;
			state->SlotEmissiveMap[drawSlot] = instance.EmissiveMap;
			state->SlotPackedPbrMap[drawSlot] = instance.PackedPbrMap;
			state->SlotSpecularFactor[drawSlot] = instance.SpecularFactor;
			state->SlotTransmissionFactor[drawSlot] = instance.TransmissionFactor;
			state->SlotIndexOfRefraction[drawSlot] = instance.IndexOfRefraction;
			state->SlotThickness[drawSlot] = instance.Thickness;
			state->SlotScatterMap[drawSlot] = instance.ScatterMap;
			state->SlotScatter[drawSlot] =
				glm::vec3{instance.Scattering, instance.Sparkle, instance.SparkleGrains};
			state->SlotMaterialTexture0[drawSlot] = instance.MaterialTexture0;
			state->SlotMaterialTexture1[drawSlot] = instance.MaterialTexture1;
			auto &materialValues = state->SlotMaterialValues[drawSlot];
			std::copy(
				std::begin(instance.MaterialParameters),
				std::end(instance.MaterialParameters),
				std::begin(materialValues.Values)
			);
			materialValues.Mask = instance.MaterialParameterMask;
			state->SlotPackedPbrChannels[drawSlot] = glm::vec4{
				static_cast<float>(instance.RoughnessChannel),
				static_cast<float>(instance.OcclusionChannel),
				static_cast<float>(instance.HeightChannel),
				static_cast<float>(instance.MetalnessChannel),
			};
			state->SlotResample[drawSlot] = instance.Resample;
			// The other modes only mix colours, and `shadow.frag` cuts holes for this one alone.
			state->SlotShadowDetail[drawSlot] = instance.Alpha == scene::AlphaMode::Transparency;
			state->SlotBox[drawSlot] = {instance.Frame, instance.HalfExtent, instance.HalfExtent.Magnitude()};
			state->SlotTwoSided[drawSlot] = instance.Surface >= 0;
			state->SlotCarries[drawSlot] = instance.Variant >> 32 == GroupDevice::CARRIER ||
										   instance.Variant >> 8 == BodyDevice::CARRIER;
			state->SlotShader[drawSlot] = instance.Shader;
			state->SlotTags[drawSlot] = instance.TagMask;
		};
		const auto probe = [&](uint32_t drawSlot,
							   const scene::DrawInstance &instance,
							   uint32_t fallback,
							   const Impl::SceneSlot::InstanceSourceRow *cached = nullptr) {
			const MeshEntry &mesh = state->Meshes.Resolve(
				instance.Mesh,
				state->ViewMeshOwner(
					instance.Mesh,
					Input.Source->ContentOwnerOf(instance.SourceWorld),
					instance.SourceWorld.IsValid() ? instance.SourceWorld : viewWorld
				)
			);
			writeMetadata(drawSlot, instance, &mesh);

			InstanceKey &key = state->SlotInstanceKey[drawSlot];
			key = InstanceKey{
				instance.SourceWorld.IsValid() ? instance.SourceWorld : viewWorld,
				instance.Source,
				instance.Variant,
				instance.Source == 0 ? fallback + 1u : 0u,
				instance.Cuts,
			};
			uint32_t residentSlot = std::numeric_limits<uint32_t>::max();
			bool current = false;
			// A guess that is wrong or whose slot is gone costs the lookup it would have saved.
			if (cached != nullptr && cached->Key == key && residency.Holds(cached->ResidentSlot, key)) {
				residentSlot = cached->ResidentSlot;
				current = residency.ProbeSlot(residentSlot, key, instance, mesh);
			} else {
				current = residency.Probe(key, instance, mesh, residentSlot);
			}
			state->SlotInstanceCurrent[drawSlot] = current								? RESIDENT_CURRENT
												   : residency.Holds(residentSlot, key) ? RESIDENT_HELD
																						: RESIDENT_MISSING;
			target.InstanceIndices[drawSlot] = residentSlot;
		};
		const auto rememberSource = [&](uint32_t source, uint32_t drawSlot) {
			target.InstanceSources[source] = {
				.Key = state->SlotInstanceKey[drawSlot],
				.Mesh = state->SlotMesh[drawSlot],
				.ResidentSlot = target.InstanceIndices[drawSlot],
			};
		};
		const auto finishResident =
			[&](uint32_t drawSlot, const scene::DrawInstance &instance, const MeshEntry &mesh) {
				if (state->SlotInstanceCurrent[drawSlot] == RESIDENT_CURRENT) {
					residency.Touch(target.InstanceIndices[drawSlot]);
					return;
				}
				target.InstanceIndices[drawSlot] = residency.UpsertSlot(
					target.InstanceIndices[drawSlot],
					state->SlotInstanceKey[drawSlot],
					ToGpu(instance, mesh),
					instance,
					mesh
				);
			};

		{
			ENGINE_PROFILE_CAT("resolve resident instances", core::ProfileCategory::Render);
			{
				ENGINE_PROFILE_CAT("resident.scene", core::ProfileCategory::Render);
				{
					ENGINE_PROFILE_CAT("resident.scene.order check", core::ProfileCategory::Render);
					sourceOrderRetained = state->SceneOrderTarget == Input.TargetSlot ||
										  target.InstanceSourceOrder == state->SceneOrder;
				}
				if (!rebuildOwnSources) {
					const size_t rows = state->SceneOrder.size();
					const size_t ordered = target.InstanceSourceOrder.size();
					metadataRetained = state->PackedMetadataTarget == Input.TargetSlot &&
									   ordered == hadRows && state->SlotJoins.size() == ordered;
					if (metadataRetained && resized) state->ResizeSlots(rows);
					if (!metadataRetained || !sourceOrderRetained) {
						ENGINE_PROFILE_CAT("resident.scene.reuse copy", core::ProfileCategory::Render);
						const uint32_t *const order = state->SceneOrder.data();
						// Blended rows change places as the eye moves, and the rest of the scene
						// keeps its slots.
						std::vector<uint32_t> &moved = state->MovedSlots;
						moved.clear();
						if (metadataRetained) {
							const uint32_t *const before = target.InstanceSourceOrder.data();
							for (size_t index = 0; index < std::min(rows, ordered); index++)
								if (order[index] != before[index])
									moved.push_back(static_cast<uint32_t>(index));
							for (size_t index = ordered; index < rows; index++)
								moved.push_back(static_cast<uint32_t>(index));
							for (const uint32_t index : moved)
								state->ForgetSlotJoins(index);
						}
						ENGINE_DELTA_ROWS(
							"render.instances.slots.write", rows, metadataRetained ? moved.size() : rows
						);
						const uint32_t *const only = metadataRetained ? moved.data() : nullptr;
						if (!metadataRetained || !moved.empty()) target.SceneIndexStamp++;
						constexpr size_t COPY_GRAIN = 1024;
						constexpr size_t COPY_PARALLEL_MINIMUM = 4096;
						parallel::Jobs::For(
							metadataRetained ? moved.size() : rows,
							COPY_GRAIN,
							[&](size_t begin, size_t end) {
								for (size_t at = begin; at < end; at++) {
									const uint32_t index =
										only != nullptr ? only[at] : static_cast<uint32_t>(at);
									const uint32_t source = order[index];
									const Impl::SceneSlot::InstanceSourceRow &cached =
										target.InstanceSources[source];
									writeMetadata(index, state->SceneInstances[source], cached.Mesh);
									target.InstanceIndices[index] = cached.ResidentSlot;
									state->SceneSlotOfSource[source] = index;
								}
							},
							COPY_PARALLEL_MINIMUM
						);
					} else {
						// Slot metadata, resident indices and the inverse order are all still
						// the exact prefix this target packed on its previous view.
						ENGINE_PROFILE_CAT("resident.scene.reuse retained", core::ProfileCategory::Render);
					}
					if (followChanges && !changes.Rows.empty()) {
						ENGINE_PROFILE_CAT("resident.scene.changed rows", core::ProfileCategory::Render);
						// arch-waiver delta-name: the list holds only rows that changed
						ENGINE_DELTA_ROWS(
							"render.instances.rows.follow", changes.Rows.size(), changes.Rows.size()
						);
						std::vector<uint32_t> &owners = target.InstanceOwners;
						knowOwners();
						// What the changed rows had is free for any of them.
						for (const uint32_t source : changes.Rows) {
							if (source >= hadRows) continue;
							left.push_back(target.InstanceSources[source].ResidentSlot);
							owners[left.back()] = 0;
						}
						const auto own = [&](uint32_t source, uint32_t slot) {
							if (slot >= owners.size()) owners.resize(size_t(slot) + 1, 0);
							target.InstanceSourcesShared |= std::exchange(owners[slot], source + 1) != 0;
						};
						for (const uint32_t source : changes.Rows) {
							const uint32_t index = state->SceneSlotOfSource[source];
							const scene::DrawInstance &instance = state->SceneInstances[source];
							const uint32_t before = target.InstanceSources[source].ResidentSlot;
							probe(index, instance, source, &target.InstanceSources[source]);
							finishResident(index, instance, *state->SlotMesh[index]);
							rememberSource(source, index);
							if (metadataRetained) state->ForgetSlotJoins(index);
							// Where another row has the slot as well the two look like one, which
							// takes a rebuild to draw as ever.
							own(source, target.InstanceIndices[index]);
							if (target.InstanceIndices[index] == before) continue;
							target.SceneIndexStamp++;
							target.InstanceCoverage = 0;
						}
					}
					if (followMoved) {
						ENGINE_PROFILE_CAT("resident.scene.moved rows", core::ProfileCategory::Render);
						// One job a stretch, as each stretch has a stamp of its own.
						constexpr size_t GRAIN = Impl::SLOT_STRETCH;
						const size_t ranges = (rows + GRAIN - 1) / GRAIN;
						const std::span<InstanceResidency::HeldPass> passes = residency.HeldPasses(ranges);
						const uint32_t stamp = state->LastSlotStamp + 1;
						std::atomic_bool stamped = false;
						parallel::Jobs::For(
							ranges,
							1,
							[&](size_t firstRange, size_t endRange) {
								for (size_t range = firstRange; range < endRange; range++) {
									bool any = false;
									const size_t end = std::min(rows, (range + 1) * GRAIN);
									for (size_t index = range * GRAIN; index < end; index++) {
										const uint32_t source = state->SceneOrder[index];
										const scene::DrawInstance &instance = state->SceneInstances[source];
										core::CFrame &shown = state->SlotBox[index].Frame;
										if (std::memcmp(&shown, &instance.Frame, sizeof(shown)) != 0) {
											shown = instance.Frame;
											if (metadataRetained) state->SlotStamps[index] = stamp;
											any = true;
										}
										// Another target of this world may have been here before.
										const uint32_t resident = target.InstanceIndices[index];
										if (residency.PlacedAt(resident, instance.Frame)) continue;
										const MeshEntry &mesh = *target.InstanceSources[source].Mesh;
										residency.RefreshHeld(
											resident, ToGpu(instance, mesh), instance, mesh, passes[range]
										);
									}
									if (!any || !metadataRetained) continue;
									state->StretchStamps[range] = stamp;
									stamped.store(true, std::memory_order_relaxed);
								}
							},
							2
						);
						size_t moved = 0;
						for (InstanceResidency::HeldPass &pass : passes) {
							moved += pass.Dirty.size();
							residency.MergeHeld(pass);
						}
						if (stamped.load(std::memory_order_relaxed)) state->LastSlotStamp = stamp;
						ENGINE_DELTA_ROWS("render.instances.rows.move", rows, moved);
					}
					{
						ENGINE_PROFILE_CAT("resident.scene.reuse touch", core::ProfileCategory::Render);
						if (coversAll && !target.InstanceSourcesShared) {
							std::erase_if(left, [&](uint32_t slot) {
								return target.InstanceOwners[slot] != 0;
							});
							residency.TouchAllBut(left, target.InstanceCoverage);
						} else
							residency.TouchAll(
								std::span<const uint32_t>(target.InstanceIndices).first(sceneCount),
								seenNone,
								target.InstanceCoverage
							);
					}
				} else {
					target.InstanceCoverage = 0;
					target.SceneIndexStamp++;
					// At 100,000 resident rows this probe and metadata pass measured 10.9 ms
					// serial in release, and a 10,000 row scene whose parts all move spent
					// 1.7 ms here, most of it waiting on scattered scene rows. Four thousand
					// rows leave far more work than the job system's measured handover.
					// Smaller scenes keep the same two phases visible so a resident rebuild
					// says whether lookup or packing cost it.
					constexpr size_t RESIDENT_GRAIN = 1024;
					constexpr size_t RESIDENT_PARALLEL_MINIMUM = 4096;
					const size_t rows = state->SceneOrder.size();
					if (rows < RESIDENT_PARALLEL_MINIMUM) {
						ENGINE_PROFILE_CAT("resident.scene.rebuild serial", core::ProfileCategory::Render);
						{
							ENGINE_PROFILE_CAT("resident.scene.serial probe", core::ProfileCategory::Render);
							for (uint32_t index = 0; index < rows; index++) {
								const uint32_t source = state->SceneOrder[index];
								probe(
									index,
									state->SceneInstances[source],
									source,
									&target.InstanceSources[source]
								);
							}
						}
						{
							ENGINE_PROFILE_CAT("resident.scene.serial finish", core::ProfileCategory::Render);
							for (uint32_t index = 0; index < rows; index++) {
								const uint32_t source = state->SceneOrder[index];
								const scene::DrawInstance &instance = state->SceneInstances[source];
								state->SceneSlotOfSource[source] = index;
								finishResident(index, instance, *state->SlotMesh[index]);
								rememberSource(source, index);
							}
						}
					} else {
						{
							ENGINE_PROFILE_CAT(
								"resident.scene.parallel probe", core::ProfileCategory::Render
							);
							parallel::Jobs::For(
								rows,
								RESIDENT_GRAIN,
								[&](size_t begin, size_t end) {
									for (size_t index = begin; index < end; index++) {
										const uint32_t source = state->SceneOrder[index];
										probe(
											static_cast<uint32_t>(index),
											state->SceneInstances[source],
											source,
											&target.InstanceSources[source]
										);
									}
								},
								RESIDENT_PARALLEL_MINIMUM
							);
						}
						{
							ENGINE_PROFILE_CAT(
								"resident.scene.parallel finish", core::ProfileCategory::Render
							);
							// Every row whose key holds its slot is claimed in draw order, then
							// touched or rewritten across the pool. A slot a second row names,
							// and a key with no slot yet, finish serially afterwards in draw
							// order, so the result matches the serial finish.
							residency.BeginClaims();
							for (size_t index = 0; index < rows; index++) {
								uint8_t &mark = state->SlotInstanceCurrent[index];
								if (mark != RESIDENT_MISSING &&
									residency.ClaimHeld(target.InstanceIndices[index]))
									mark |= RESIDENT_CLAIMED;
							}
							const size_t ranges = (rows + RESIDENT_GRAIN - 1) / RESIDENT_GRAIN;
							const std::span<InstanceResidency::HeldPass> passes =
								residency.HeldPasses(ranges);
							parallel::Jobs::For(
								ranges,
								1,
								[&](size_t firstRange, size_t endRange) {
									for (size_t range = firstRange; range < endRange; range++) {
										const size_t end = std::min(rows, (range + 1) * RESIDENT_GRAIN);
										for (size_t index = range * RESIDENT_GRAIN; index < end; index++) {
											const uint8_t mark = state->SlotInstanceCurrent[index];
											if ((mark & RESIDENT_CLAIMED) == 0) continue;
											const uint32_t drawSlot = static_cast<uint32_t>(index);
											const uint32_t source = state->SceneOrder[index];
											const scene::DrawInstance &instance =
												state->SceneInstances[source];
											const uint32_t residentSlot = target.InstanceIndices[index];
											state->SceneSlotOfSource[source] = drawSlot;
											if ((mark & ~RESIDENT_CLAIMED) == RESIDENT_CURRENT) {
												residency.TouchHeld(residentSlot, passes[range]);
											} else {
												const MeshEntry &mesh = *state->SlotMesh[index];
												residency.RefreshHeld(
													residentSlot,
													ToGpu(instance, mesh),
													instance,
													mesh,
													passes[range]
												);
											}
											rememberSource(source, drawSlot);
										}
									}
								},
								2
							);
							for (InstanceResidency::HeldPass &pass : passes) {
								residency.MergeHeld(pass);
							}
							for (uint32_t index = 0; index < rows; index++) {
								if ((state->SlotInstanceCurrent[index] & RESIDENT_CLAIMED) != 0) continue;
								const uint32_t source = state->SceneOrder[index];
								state->SceneSlotOfSource[source] = index;
								finishResident(index, state->SceneInstances[source], *state->SlotMesh[index]);
								rememberSource(source, index);
							}
						}
					}
					if (core::DeltaProfile::IsEnabled())
						ENGINE_DELTA_ROWS(
							"render.instances.rows.probe",
							rows,
							std::ranges::count_if(state->SlotInstanceCurrent, [](uint8_t mark) {
								return (mark & ~RESIDENT_CLAIMED) != RESIDENT_CURRENT;
							})
						);
					// Of two rows with one slot the later one's look is drawn, so neither can
					// be followed without the other.
					residency.BeginClaims();
					target.InstanceSourcesShared = false;
					for (const uint32_t slot : std::span<const uint32_t>(target.InstanceIndices).first(rows))
						target.InstanceSourcesShared =
							!residency.ClaimHeld(slot) || target.InstanceSourcesShared;
					target.InstanceSourcesReady = true;
					target.InstanceOwnersReady = false;
				}
				target.InstanceSourcesGeneration = residency.Generation();
				if (!metadataRetained) {
					state->SlotJoins.assign(sceneCount, Impl::SlotJoin::Unknown);
					state->SlotRunsKnown = 0;
					state->StampSlots(sceneCount);
				}
				if (!sourceOrderRetained) {
					ENGINE_PROFILE_CAT("resident.scene.order store", core::ProfileCategory::Render);
					target.InstanceSourceOrder.assign(state->SceneOrder.begin(), state->SceneOrder.end());
				}
				state->SceneOrderTarget = Input.TargetSlot;
				state->PackedMetadataTarget = Input.TargetSlot;
			}
			{
				ENGINE_PROFILE_CAT("resident.camera", core::ProfileCategory::Render);
				const size_t cameraRows = state->DrawOrder.size();
				// The tail of the last view still stands when it was gathered in this order
				// from these scene slots, and none of them has another row since. An occlusion
				// plan moves the tail's indices about, so it never does.
				const bool ordered = metadataRetained && !resized && sourceOrderRetained &&
									 state->PackedCameraReady && !occlusionCulling &&
									 state->PackedCameraOrder == state->DrawOrder;
				state->PackedCameraReady = !occlusionCulling;
				if (!ordered || (followChanges && !changes.Rows.empty())) {
					ENGINE_DELTA("render.instances.camera.gather");
					// What is in a slot is told by its scene slot, which `SlotTable` looks up, so
					// where that is and its row are all a camera slot needs.
					state->CameraSlots.resize(cameraRows);
					uint32_t *const slots = state->CameraSlots.data();
					const uint32_t *const order = state->DrawOrder.data();
					const uint32_t *const slotOf = state->SceneSlotOfSource.data();
					const uint32_t *const rows = target.InstanceIndices.data();
					uint32_t *const tail = target.InstanceIndices.data() + cameraBase;
					constexpr size_t CAMERA_ROWS_GRAIN = 8192;
					constexpr size_t CAMERA_ROWS_PARALLEL_MINIMUM = 32'768;
					parallel::Jobs::For(
						cameraRows,
						CAMERA_ROWS_GRAIN,
						[=](size_t begin, size_t end) {
							for (size_t index = begin; index < end; index++) {
								slots[index] = slotOf[order[index]];
								tail[index] = rows[slots[index]];
							}
						},
						CAMERA_ROWS_PARALLEL_MINIMUM
					);
				}
				if (!ordered)
					state->PackedCameraOrder.assign(state->DrawOrder.begin(), state->DrawOrder.end());
			}
		}

		{
			ENGINE_PROFILE_CAT("slot wetness", core::ProfileCategory::Weather);
			const RainResources *rain = state->Rain.get();
			if (rain == nullptr || rain->Wetness.empty()) {
				state->SlotWetness.clear();
			} else {
				size_t wet = 0;
				state->SlotWetness.assign(uploadCount, 0);
				for (uint32_t slot = 0; slot < uploadCount; ++slot) {
					const uint32_t row =
						slot < sceneCount ? state->SceneOrder[slot] : state->DrawOrder[slot - cameraBase];
					const uint64_t part = state->SceneInstances[row].Source;
					if (rain->Find(state->WetnessOwnerOf(slot), part) == nullptr) continue;
					state->SlotWetness[slot] = part;
					++wet;
				}
				ENGINE_DELTA_ROWS("render.instances.wetness.find", uploadCount, wet);
			}
		}

		PlaceBodySlots(*state, sceneCount, uploadCount);
		PlaceGroupSlots(*state, sceneCount, uploadCount);

		if ((Prepared.SceneRowFlags & Prepared.SCENE_ROWS_AUTHORED_LOD) != 0) {
			ENGINE_PROFILE_CAT("build authored lod", core::ProfileCategory::Render);
			const auto instanceAt = [&](uint32_t slot) -> const scene::DrawInstance & {
				return state->SceneInstances
					[slot < sceneCount ? state->SceneOrder[slot] : state->DrawOrder[slot - cameraBase]];
			};
			state->LodAsks.clear();
			ContentHash asked;
			asked.Add(state->Meshes.Edition());
			for (uint32_t slot = 0; slot < uploadCount; ++slot) {
				const scene::DrawInstance &instance = instanceAt(slot);
				if (instance.LodStrategyMode == scene::LodStrategy::None || instance.LodLevels < 2) {
					continue;
				}

				LodAsk ask{.Slot = slot};
				std::array<const MeshEntry *, scene::LOD_LEVELS> &levels = ask.Levels;
				levels[0] = state->SlotMesh[slot];
				uint32_t levelCount = 1;
				const uint32_t wanted = std::clamp<uint32_t>(instance.LodLevels, 1u, scene::LOD_LEVELS);
				const core::Name billboard = instance.LodBillboard;
				const core::Name billboardOwner = state->TextureContentOwnerWithFallback(
					billboard,
					state->SlotContentOwner[slot],
					state->SlotImageGraphWorld[slot],
					state->SlotImageGraphFallbackWorld[slot]
				);
				const bool billboardResident =
					billboard.IsValid() && state->Textures.FindWorn(billboard, billboardOwner) != nullptr;
				const uint32_t meshLimit = billboardResident ? wanted - 1 : wanted;
				for (uint32_t level = 1; level < meshLimit; ++level) {
					const core::Name name = instance.LodMeshes[level - 1];
					const core::Name owner = state->ViewMeshOwner(
						name, state->SlotContentOwner[slot], state->SlotImageGraphWorld[slot]
					);
					if (!name.IsValid() || !state->Meshes.Has(name, owner)) {
						break;
					}
					levels[level] = &state->Meshes.Resolve(name, owner);
					levelCount++;
				}
				if (billboardResident && levelCount < wanted) {
					ask.Billboard = &state->Meshes.Resolve(
						core::Name(assets::BuiltinName(assets::BuiltinMesh::Billboard))
					);
					// The final page is a real textured plane. The preceding mesh remains
					// selected when the authored texture has not become resident.
					levels[levelCount] = levels[levelCount - 1];
					levelCount++;
				}
				if (levelCount < 2) continue;
				ask.LevelCount = levelCount;
				state->LodAsks.push_back(ask);
				// Rows of the scene are drawn wherever they stand, and those of the camera are not.
				asked.Add(slot).Add(slot < sceneCount ? 1u : 0u).AddRow(instance).Add(levelCount);
				for (const MeshEntry *const level : levels)
					asked.Add(level);
				if (ask.Billboard != nullptr) asked.AddRow(behaviourFrame).Add(ask.Billboard);
			}
			const uint64_t key = asked.Value();
			const bool stands = state->LodKept.Key == key;
			if (stands) std::swap(state->LodFrame, state->LodKept);
			for (uint32_t draw = 0; draw < state->LodAsks.size(); ++draw) {
				const LodAsk &ask = state->LodAsks[draw];
				state->SlotLod[ask.Slot] = draw;
				state->SlotLodPlain = false;
				if (stands) continue;
				const scene::DrawInstance &instance = instanceAt(ask.Slot);
				scene::DrawInstance billboardInstance;
				if (ask.Billboard != nullptr) {
					billboardInstance = instance;
					billboardInstance.Frame = core::CFrame::FromMatrix(
						instance.Frame.Position, behaviourFrame.RightVector(), -behaviourFrame.LookVector()
					);
					billboardInstance.HalfExtent.Z = instance.HalfExtent.Y;
					billboardInstance.Texture = instance.LodBillboard;
					billboardInstance.Alpha = scene::AlphaMode::Transparency;
				}
				for (uint32_t level = 0; level < ask.LevelCount; ++level)
					state->Meshes.BoundClusters(*ask.Levels[level]);
				(void)AppendAuthoredLod(
					state->LodFrame,
					ask.Slot,
					instance,
					std::span<const MeshEntry *const>(ask.Levels.data(), ask.LevelCount),
					ask.Billboard != nullptr ? instance.LodBillboard : core::Name{},
					ask.Billboard,
					ask.Billboard != nullptr ? &billboardInstance : nullptr
				);
				// The rows before the camera's cast shadows into the picture from
				// outside it too.
				state->LodFrame.Selections.back().MinimumDistances.w = ask.Slot < sceneCount ? 1.0f : 0.0f;
			}
			state->LodFrame.Key = key;
			ENGINE_DELTA_ROWS("render.instances.lod.list", uploadCount, stands ? 0 : state->LodAsks.size());
		}

		// --- the occlusion plan --------------------------------
		//
		// Each opaque slot-run is partitioned in place: the
		// instances big and near enough to occlude move to its
		// head and draw in the early phase; the tail waits on the
		// GPU test against the pyramid the early phase's depth
		// seeds. **Only resident-slot indices move.** Every per-slot
		// array is constant across a run by `SlotsShareRun`'s
		// definition, so swapping rows inside one changes no run
		// boundary and no other pass's picture - an opaque draw
		// is order-independent under the depth test.
		state->OcclusionFrame.Reset();
		if (occlusionCulling && plainOpaque > 0) {
			ENGINE_PROFILE_CAT("occlusion plan", core::ProfileCategory::Render);
			ENGINE_DELTA("render.instances.occlusion.plan");
			Impl::OcclusionPlan &occlusionPlan = state->OcclusionFrame;

			// Drawn as an occluder when its widest world extent
			// subtends at least this fraction of its distance -
			// roughly six degrees. Lower drafts more occluders and
			// costs early-phase overdraw; higher seeds the pyramid
			// with too little to cull against. Not measured
			// finely; revisit with a real scene if the cull rate
			// disappoints.
			constexpr float OCCLUDER_SCORE = 0.1f;

			const glm::vec3 eye{
				Input.VisibilityViewer.Position.X,
				Input.VisibilityViewer.Position.Y,
				Input.VisibilityViewer.Position.Z
			};
			const auto base = static_cast<uint32_t>(cameraBase);
			const uint32_t opaqueEnd = base + plainOpaque;

			std::vector<uint32_t> &earlyRows = occlusionPlan.EarlyRows;
			std::vector<uint32_t> &lateRows = occlusionPlan.LateRows;
			uint32_t slot = base;
			while (slot < opaqueEnd) {
				uint32_t run = 1;
				while (slot + run < opaqueEnd && state->SlotsShareRun(slot + run - 1, slot + run)) {
					run++;
				}

				const MeshEntry &runMesh = *state->SlotMesh[slot];
				const glm::vec3 meshCentre{runMesh.Centre.X, runMesh.Centre.Y, runMesh.Centre.Z};
				const glm::vec3 meshExtent{runMesh.Extent.X, runMesh.Extent.Y, runMesh.Extent.Z};

				const auto runIndex = static_cast<uint32_t>(occlusionPlan.RunFirstSlot.size());
				earlyRows.clear();
				lateRows.clear();
				for (uint32_t at = slot; at < slot + run; at++) {
					const uint32_t residentSlot = target.InstanceIndices[at];
					const GpuInstance &row = residency.Row(residentSlot);

					// The world box, from the same matrix the
					// vertex shader draws with: the mesh's own box
					// mapped through the model. `ToGpu` built the
					// model to fill the part's box exactly, so
					// this bound is tight rather than approximate.
					//
					// **Rebuilt from the packed row rather than
					// carried on it.** The row holds a rotation, a
					// scale and a translation since v0.19, and
					// `ModelMatrixOf` decodes them exactly as
					// `instance.glsl` does - so the box still
					// bounds the geometry that is drawn rather than
					// the geometry that was asked for, which is a
					// quantisation error apart.
					const glm::mat4 model = ModelMatrixOf(row);
					const glm::mat3 basis{model};
					const glm::vec3 centre = glm::vec3(model * glm::vec4(meshCentre, 1.0f));
					const glm::vec3 extent = glm::abs(basis[0]) * meshExtent.x +
											 glm::abs(basis[1]) * meshExtent.y +
											 glm::abs(basis[2]) * meshExtent.z;

					const float widest = std::max(extent.x, std::max(extent.y, extent.z));
					const float away = std::max(glm::distance(centre, eye), 0.01f);
					if (widest >= away * OCCLUDER_SCORE) {
						earlyRows.push_back(residentSlot);
						occlusionPlan.EarlyInstances.push_back(
							state->SceneInstances[state->DrawOrder[at - base]]
						);
					} else {
						lateRows.push_back(residentSlot);
						occlusionPlan.LateInstances.push_back(
							state->SceneInstances[state->DrawOrder[at - base]]
						);
						occlusionPlan.CandidatePairs.emplace_back(centre, std::bit_cast<float>(runIndex));
						// Bones take a skinned one out of its box, as far as `graph::MaySee` says.
						occlusionPlan.CandidatePairs.emplace_back(
							runMesh.JointCount == 0 ? extent : glm::vec3(2.0f * glm::length(extent)),
							std::bit_cast<float>(residentSlot)
						);
					}
				}

				const auto earlyCount = static_cast<uint32_t>(earlyRows.size());
				std::copy(earlyRows.begin(), earlyRows.end(), target.InstanceIndices.begin() + slot);
				std::copy(
					lateRows.begin(), lateRows.end(), target.InstanceIndices.begin() + slot + earlyCount
				);

				occlusionPlan.RunFirstSlot.push_back(slot);
				occlusionPlan.RunEarly.push_back(earlyCount);
				occlusionPlan.RunCandidates.push_back(static_cast<uint32_t>(lateRows.size()));
				occlusionPlan.EarlyTotal += earlyCount;
				occlusionPlan.ArgCount += DrawArgumentCount(runMesh);
				slot += run;
			}

			occlusionPlan.RunCount = static_cast<uint32_t>(occlusionPlan.RunFirstSlot.size());
			occlusionPlan.CandidateCount = static_cast<uint32_t>(occlusionPlan.CandidatePairs.size() / 2);

			// Nothing big enough to seed the pyramid means nothing
			// can be culled, and nothing to test means nothing to
			// cull either way - both fall back to the plain draw,
			// which is what "conservative" costs in the worst case.
			occlusionPlan.Active = occlusionPlan.EarlyTotal > 0 && occlusionPlan.CandidateCount > 0 &&
								   occlusionPlan.ArgCount > 0;
		}
		residency.EndFrame();

		if (uploadCount == 0) {
			target.ResidentIndices.Plan(
				static_cast<uint32_t>(state->FrameCounter % IndexResidency::VERSIONS), {}, false
			);
			target.ResidentIndices.Acknowledge();
			Result.InstanceChunks = 0;
			Result.InstanceChunksDirty = 0;
			Result.InstanceRows = 0;
			Result.InstanceRowsDirty = 0;
			return;
		}

		{
			ENGINE_PROFILE_CAT("prepare skin palettes", core::ProfileCategory::Bones);
			if (!target.SkinOffsetsPlain) target.SkinOffsets.clear();
			target.SkinOffsets.resize(std::max<uint32_t>(residency.SlotCount(), 1), UINT32_MAX);
			// The offsets that are set, whatever order the slots come in.
			uint64_t placed = 0;
			size_t skinned = 0;
			const auto place = [&](uint32_t residentSlot, uint32_t word) {
				target.SkinOffsets[residentSlot] = word;
				placed += scene::MixSignature(scene::MixSignature(3, residentSlot), word);
				skinned++;
			};
			const auto assignSkin = [&](uint32_t drawSlot, const scene::DrawInstance &instance) {
				const uint32_t residentSlot = target.InstanceIndices[drawSlot];
				const MeshEntry *mesh = state->SlotMesh[drawSlot];
				// A part the post-skin stage deformed this frame names its record
				// instead of a palette; the vertex stages read it already skinned.
				if (state->MeshDeform && mesh != nullptr && residentSlot < target.SkinOffsets.size()) {
					const uint32_t word = state->MeshDeform->SkinWord(
						instance.SourceWorld.IsValid() ? instance.SourceWorld : viewWorld,
						instance.Source,
						*mesh
					);
					if (word != UINT32_MAX) {
						place(residentSlot, word);
						return;
					}
				}
				const uint64_t end = static_cast<uint64_t>(instance.SkinFirst) + instance.SkinCount;
				// A palette may be longer than the slots a mesh names: a script rig
				// binds every bone it built, and an editable mesh counts only the
				// slots its weights reach.
				if (residentSlot < target.SkinOffsets.size() && mesh != nullptr && mesh->JointCount != 0 &&
					mesh->JointCount <= instance.SkinCount && end <= state->SceneJointFrames.size()) {
					place(residentSlot, instance.SkinFirst);
				}
			};
			// With no skinned row and no deformed part every offset stays empty,
			// which its own signature seed says without walking the slots.
			const bool anySkin = (Prepared.SceneRowFlags & Prepared.SCENE_ROWS_SKINNED) != 0 ||
								 (state->MeshDeform && state->MeshDeform->HasDeformed());
			target.SkinOffsetsPlain = !anySkin;
			uint64_t skinOffsetSignature = scene::MixSignature(2, target.SkinOffsets.size());
			if (anySkin) {
				const bool deformed = state->MeshDeform && state->MeshDeform->HasDeformed();
				const scene::RowFacts *const facts = state->SceneLooks;
				const bool known = facts != nullptr && facts->Count() == state->SceneInstances.size();
				const uint8_t *const has = known ? facts->AllFacts().data() : nullptr;
				const bool none = known && !deformed && !facts->Any(scene::RowFacts::SKINNED);
				for (uint32_t drawSlot = 0; drawSlot < (none ? 0 : sceneCount); drawSlot++) {
					const uint32_t index = state->SceneOrder[drawSlot];
					if (known && !deformed && (has[index] & scene::RowFacts::SKINNED) == 0) continue;
					const scene::DrawInstance &row = state->SceneInstances[index];
					if (deformed || row.SkinCount != 0) assignSkin(drawSlot, row);
				}
				skinOffsetSignature =
					scene::MixSignature(scene::MixSignature(1, target.SkinOffsets.size()), placed);
				ENGINE_DELTA_ROWS(
					"render.instances.skins.place",
					skinned,
					target.SkinOffsetSignature != skinOffsetSignature ? skinned : 0
				);
			}
			target.SkinOffsetsDirty = target.SkinOffsetsDirty || !target.SkinOffsetsReady ||
									  target.SkinOffsetSignature != skinOffsetSignature;
			target.SkinOffsetSignature = skinOffsetSignature;
			target.SkinOffsetsReady = true;

			// Packing a joint costs several times what reading it does, and a crowd that
			// stands still is read in every picture.
			const std::span<const core::CFrame> joints(state->SceneJointFrames);
			const uint64_t poses = ContentHash().AddRows(joints).Value();
			const bool posed = !target.JointWordsReady || target.JointWordSignature != poses;
			ENGINE_DELTA_ROWS("render.instances.joints.pack", joints.size(), posed ? joints.size() : 0);
			if (posed) {
				target.JointWords.assign(
					std::max<size_t>(joints.size() * GPU_JOINT_WORDS, GPU_JOINT_WORDS), 0
				);
				for (size_t index = 0; index < joints.size(); index++) {
					const core::CFrame &frame = joints[index];
					const PackedRotation rotation = PackRotation(frame.Rotation());
					const size_t word = index * GPU_JOINT_WORDS;
					target.JointWords[word] = std::bit_cast<uint32_t>(frame.Position.X);
					target.JointWords[word + 1] = std::bit_cast<uint32_t>(frame.Position.Y);
					target.JointWords[word + 2] = std::bit_cast<uint32_t>(frame.Position.Z);
					target.JointWords[word + 3] = rotation.Words[0];
					target.JointWords[word + 4] = rotation.Words[1];
					target.JointWords[word + 5] = rotation.Words[2];
					target.JointWords[word + 6] = rotation.Words[3];
				}
				target.JointWordsDirty = true;
				target.JointWordSignature = poses;
				target.JointWordsReady = true;
			}

			const auto ensureSkinBuffer = [&](SDL_GPUBuffer *&buffer,
											  SDL_GPUTransferBuffer *&transfer,
											  uint32_t &capacity,
											  uint32_t words,
											  const char *label,
											  bool &dirty) {
				if (buffer != nullptr && transfer != nullptr && capacity >= words) {
					return true;
				}
				uint32_t grown = capacity == 0 ? 256 : capacity;
				while (grown < words) {
					grown *= 2;
				}
				if (buffer != nullptr) {
					gpu::ReleaseBuffer(state->Device, buffer);
				}
				if (transfer != nullptr) {
					gpu::ReleaseTransferBuffer(state->Device, transfer);
				}
				SDL_GPUBufferCreateInfo bufferInfo{};
				bufferInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
				bufferInfo.size = grown * sizeof(uint32_t);
				buffer = gpu::CreateBuffer(state->Device, &bufferInfo);
				SDL_GPUTransferBufferCreateInfo transferInfo{};
				transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
				transferInfo.size = bufferInfo.size;
				transfer = gpu::CreateTransferBuffer(state->Device, &transferInfo);
				if (buffer == nullptr || transfer == nullptr) {
					ENGINE_ERROR("{} buffer of {} words: {}", label, grown, SDL_GetError());
					capacity = 0;
					return false;
				}
				capacity = grown;
				dirty = true;
				return true;
			};
			if (!ensureSkinBuffer(
					target.SkinOffsetBuffer,
					target.SkinOffsetTransfer,
					target.SkinOffsetCapacity,
					static_cast<uint32_t>(target.SkinOffsets.size()),
					"skin offset",
					target.SkinOffsetsDirty
				) ||
				!ensureSkinBuffer(
					target.JointBuffer,
					target.JointTransfer,
					target.JointWordCapacity,
					static_cast<uint32_t>(target.JointWords.size()),
					"joint palette",
					target.JointWordsDirty
				)) {
				return;
			}

			{
				ENGINE_PROFILE_CAT("stage skin palettes", core::ProfileCategory::Bones);
				if (target.SkinOffsetsDirty) {
					void *skinMapped =
						SDL_MapGPUTransferBuffer(state->Device, target.SkinOffsetTransfer, true);
					if (skinMapped == nullptr) {
						ENGINE_ERROR("skin offsets: SDL_MapGPUTransferBuffer: {}", SDL_GetError());
						return;
					}
					std::memcpy(
						skinMapped, target.SkinOffsets.data(), target.SkinOffsets.size() * sizeof(uint32_t)
					);
					SDL_UnmapGPUTransferBuffer(state->Device, target.SkinOffsetTransfer);
				}
				if (target.JointWordsDirty) {
					void *jointMapped = SDL_MapGPUTransferBuffer(state->Device, target.JointTransfer, true);
					if (jointMapped == nullptr) {
						ENGINE_ERROR("joint palettes: SDL_MapGPUTransferBuffer: {}", SDL_GetError());
						return;
					}
					std::memcpy(
						jointMapped, target.JointWords.data(), target.JointWords.size() * sizeof(uint32_t)
					);
					SDL_UnmapGPUTransferBuffer(state->Device, target.JointTransfer);
				}
			}
			state->SkinOffsetBuffer = target.SkinOffsetBuffer;
			state->SkinOffsetTransfer = target.SkinOffsetTransfer;
			state->JointBuffer = target.JointBuffer;
			state->JointTransfer = target.JointTransfer;
		}

		bool rowsReallocated = false;
		bool indicesReallocated = false;
		{
			ENGINE_PROFILE_CAT("ensure instance capacity", core::ProfileCategory::Render);
			if (!state->EnsureInstanceCapacity(
					residency.SlotCount(), uploadCount, rowsReallocated, indicesReallocated
				)) {
				return;
			}
			if (rowsReallocated) {
				residency.MarkAllDirty();
			}

			constexpr uint32_t METRIC_CHUNK_ROWS = 256;
			const uint32_t residentChunks =
				(residency.SlotCount() + METRIC_CHUNK_ROWS - 1) / METRIC_CHUNK_ROWS;
			if (residentWorld.MetricFrame != state->FrameCounter) {
				Result.InstanceChunks = residentChunks;
				Result.InstanceRows = residency.LiveCount();
				residentWorld.MetricFrame = state->FrameCounter;
			}
			uint32_t dirtyChunks = 0;
			uint32_t coveredChunkEnd = 0;
			for (const InstanceUploadRange &range : residency.DirtyRanges()) {
				const uint32_t first = range.First / METRIC_CHUNK_ROWS;
				const uint32_t end = (range.First + range.Count - 1) / METRIC_CHUNK_ROWS + 1;
				// Ordered ranges can share a metric chunk even though their rows do not overlap.
				dirtyChunks += end - std::max(first, coveredChunkEnd);
				coveredChunkEnd = end;
			}
			Result.InstanceChunksDirty = dirtyChunks;
			Result.InstanceRowsDirty = residency.DirtyCount();
			target.ResidentIndices.Plan(
				static_cast<uint32_t>(state->FrameCounter % IndexResidency::VERSIONS),
				target.InstanceIndices,
				indicesReallocated,
				sceneCount,
				target.SceneIndexStamp
			);

			if (target.ResidentIndices.DirtyCount() > 0) {
				ENGINE_PROFILE_CAT("stage instance indices", core::ProfileCategory::Render);
				void *mapped = SDL_MapGPUTransferBuffer(state->Device, state->InstanceIndexTransfer, true);
				if (mapped == nullptr) {
					ENGINE_ERROR("instance indices: SDL_MapGPUTransferBuffer: {}", SDL_GetError());
					return;
				}
				auto *staged = static_cast<uint32_t *>(mapped);
				StageRanges<uint32_t>(staged, target.ResidentIndices.DirtyRanges(), target.InstanceIndices);
				SDL_UnmapGPUTransferBuffer(state->Device, state->InstanceIndexTransfer);
			} else {
				target.ResidentIndices.Acknowledge();
			}

			haveInstances = true;

			if (!state->LodFrame.Selections.empty()) {
				LodPlan &lod = state->LodFrame;
				if (!state->EnsureLodResources(
						static_cast<uint32_t>(lod.Selections.size()),
						static_cast<uint32_t>(lod.Instances.size()),
						static_cast<uint32_t>(lod.Commands.size())
					)) {
					lod.Clear();
				} else {
					void *mapped = SDL_MapGPUTransferBuffer(state->Device, state->Lod.Transfer, true);
					if (mapped == nullptr) {
						ENGINE_ERROR("lod staging: SDL_MapGPUTransferBuffer: {}", SDL_GetError());
						lod.Clear();
					} else {
						const LodTransferLayout layout = TransferLayoutOf(lod);
						auto *bytes = static_cast<uint8_t *>(mapped);
						std::memcpy(
							bytes + layout.Selections,
							lod.Selections.data(),
							lod.Selections.size() * sizeof(GpuLodSelection)
						);
						std::memcpy(
							bytes + layout.Clusters,
							lod.Clusters.data(),
							lod.Clusters.size() * sizeof(GpuLodCluster)
						);
						std::memcpy(
							bytes + layout.Instances,
							lod.Instances.data(),
							lod.Instances.size() * sizeof(GpuInstance)
						);
						std::memcpy(
							bytes + layout.Indices, lod.Indices.data(), lod.Indices.size() * sizeof(uint32_t)
						);
						std::memcpy(
							bytes + layout.SkinOffsets,
							lod.SkinOffsets.data(),
							lod.SkinOffsets.size() * sizeof(uint32_t)
						);
						std::memcpy(
							bytes + layout.Arguments,
							lod.Commands.data(),
							lod.Commands.size() * sizeof(SDL_GPUIndexedIndirectDrawCommand)
						);
						SDL_UnmapGPUTransferBuffer(state->Device, state->Lod.Transfer);
					}
				}
			}

			// Stage what the cull reads and the indirect draws consume. Its
			// own transfer rather than a tail on the instance one, so the
			// plain path pays nothing for a feature it never authored.
			if (state->OcclusionFrame.Active) {
				Impl::OcclusionPlan &occlusionPlan = state->OcclusionFrame;
				if (!state->EnsureOcclusionResources(
						occlusionPlan.ArgCount,
						occlusionPlan.CandidateCount,
						occlusionPlan.RunCount,
						plainOpaque
					)) {
					occlusionPlan.Active = false;
				} else {
					void *staged = SDL_MapGPUTransferBuffer(state->Device, state->Occlusion.Transfer, true);
					if (staged == nullptr) {
						ENGINE_ERROR("occlusion staging: SDL_MapGPUTransferBuffer: {}", SDL_GetError());
						occlusionPlan.Active = false;
					} else {
						auto *commands = static_cast<SDL_GPUIndexedIndirectDrawCommand *>(staged);
						auto *lateArgRuns = reinterpret_cast<uint32_t *>(
							reinterpret_cast<uint8_t *>(staged) +
							static_cast<size_t>(occlusionPlan.ArgCount) * 2 *
								sizeof(SDL_GPUIndexedIndirectDrawCommand) +
							static_cast<size_t>(occlusionPlan.CandidateCount) * 2 * sizeof(glm::vec4) +
							static_cast<size_t>(occlusionPlan.RunCount) * sizeof(uint32_t)
						);

						// The early and late commands for one draw differ
						// only in what fills their instance count and where
						// their instances start: the early phase draws the
						// run's occluder head out of the instance buffer,
						// the late phase draws the compacted survivors out
						// of the late buffer, whose slots drop `cameraBase`
						// so a view's opaque head starts it at zero.
						uint32_t argument = 0;
						for (uint32_t runIndex = 0; runIndex < occlusionPlan.RunCount; runIndex++) {
							const MeshEntry &runMesh = *state->SlotMesh[occlusionPlan.RunFirstSlot[runIndex]];
							const uint32_t firstSlot = occlusionPlan.RunFirstSlot[runIndex];
							const uint32_t lateFirst =
								firstSlot - cameraBase + occlusionPlan.RunEarly[runIndex];
							const auto emitArgs = [&](const MeshRange &range) {
								if (range.IndexCount == 0) {
									return;
								}
								commands[argument] = SDL_GPUIndexedIndirectDrawCommand{
									range.IndexCount,
									occlusionPlan.RunEarly[runIndex],
									range.FirstIndex,
									range.VertexOffset,
									firstSlot,
								};
								commands[occlusionPlan.ArgCount + argument] =
									SDL_GPUIndexedIndirectDrawCommand{
										range.IndexCount,
										0,
										range.FirstIndex,
										range.VertexOffset,
										lateFirst,
									};
								lateArgRuns[argument] = runIndex;
								argument++;
							};
							if (runMesh.DrawnWhole()) {
								emitArgs(runMesh.Whole);
							} else {
								for (const MeshRange &range : runMesh.Runs) {
									emitArgs(range);
								}
							}
						}

						auto *cursor = reinterpret_cast<uint8_t *>(staged) +
									   static_cast<size_t>(occlusionPlan.ArgCount) * 2 *
										   sizeof(SDL_GPUIndexedIndirectDrawCommand);
						std::memcpy(
							cursor,
							occlusionPlan.CandidatePairs.data(),
							occlusionPlan.CandidatePairs.size() * sizeof(glm::vec4)
						);
						cursor += occlusionPlan.CandidatePairs.size() * sizeof(glm::vec4);

						auto *runTable = reinterpret_cast<uint32_t *>(cursor);
						for (uint32_t runIndex = 0; runIndex < occlusionPlan.RunCount; runIndex++) {
							runTable[runIndex] = occlusionPlan.RunFirstSlot[runIndex] - cameraBase +
												 occlusionPlan.RunEarly[runIndex];
						}
						cursor += static_cast<size_t>(occlusionPlan.RunCount) * sizeof(uint32_t) +
								  static_cast<size_t>(occlusionPlan.ArgCount) * sizeof(uint32_t);

						// The zeros the cull's atomics count up from.
						std::memset(
							cursor, 0, static_cast<size_t>(occlusionPlan.RunCount) * sizeof(uint32_t)
						);

						SDL_UnmapGPUTransferBuffer(state->Device, state->Occlusion.Transfer);
					}
				}
			}
		}
	}

}
