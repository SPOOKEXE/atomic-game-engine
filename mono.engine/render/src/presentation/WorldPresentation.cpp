#include "EnvironmentModes.hpp"
#include "portal/DoorwayImage.hpp"
#include "presentation/PresentationSource.hpp"
#include "presentation/PresentationSourceDamage.hpp"
#include "presentation/PresentationSourceOrder.hpp"
#include "presentation/PresentationSourceRows.hpp"
#include "weather/DomeCloudShadows.hpp"
#include "weather/WeatherVortexGpu.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/render/presentation/Media.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/MakeDrawInstance.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/content/ContentEffect.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/environment/LightEmitter.hpp>
#include <engine/scene/environment/LocalLight.hpp>
#include <engine/scene/environment/ReceiverIndex.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/weather/Clock.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace engine::render {
	namespace {
		// How close to the followed head the eye must be to count as first
		// person, in metres before portal scale. The default camera script puts
		// a first-person eye on the head, 1.5 above the root; any third-person
		// zoom is further out than this.
		constexpr float FIRST_PERSON_EYE_RADIUS = 1.0f;
		constexpr float FIRST_PERSON_HEAD_HEIGHT = 1.5f;
	}

	void SelectFirstPersonBody(const ecs::Store &store, View &view) {
		view.EyeRig = 0;
		view.EyePlayer.reset();
		const auto *active = store.Resource<scene::ActiveCamera>();
		if (!active) return;
		const auto *subject = store.Get<scene::CameraSubject>(active->Entity);
		if (!subject || !store.Has<scene::Humanoid>(subject->Target)) return;
		const auto root = scene::CameraSubjectRoot(store, active->Entity);
		if (root == ecs::NULL_ENTITY) return;
		// First person is an eye at the head, wherever the camera script put it.
		core::CFrame drawn;
		const auto *eye = store.Get<scene::Transform>(active->Entity);
		if (!eye || !scene::RenderFrameOf(store, root, drawn)) return;
		const auto *went = store.Get<scene::PortalTransit>(root);
		const float scale = went != nullptr && went->Scale > 0.0f ? went->Scale : 1.0f;
		const core::Vector3 head = drawn.Position + drawn.UpVector() * (FIRST_PERSON_HEAD_HEIGHT * scale);
		if ((eye->Frame.Position - head).Magnitude() > FIRST_PERSON_EYE_RADIUS * scale) return;
		view.EyeRig = root.Id;
		const auto player = scene::PlayerOf(store, store.ParentOf(root));
		if (const auto *identity = store.Get<scene::PlayerIdentity>(player))
			view.EyePlayer = identity->UserId;
		const auto *held = store.Resource<scene::CameraCharacterHold>();
		const auto *body = store.Resource<scene::CameraBodyPose>();
		if (held && held->Active && held->Root == root &&
			(store.Alive(held->SourceRoot) || (body && body->SourceRoot == held->SourceRoot)))
			view.EyeRig = held->SourceRoot.Id;
	}

	void ResolveEyeBody(ecs::Store &store, View &view) {
		view.EyeRig = 0;
		if (!view.EyePlayer) return;
		ENGINE_PROFILE_CAT("eye body resolve", core::ProfileCategory::Portals);
		const auto *held = store.Resource<scene::CameraCharacterHold>();
		bool ambiguous = false;
		store.Each<const scene::PlayerIdentity, const scene::PlayerCharacters>(
			[&](ecs::Entity player, const scene::PlayerIdentity &identity, const scene::PlayerCharacters &) {
				if (identity.UserId != *view.EyePlayer || (held && player == held->Player)) return;
				const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
				if (!rig || !store.Alive(rig->Root)) return;
				ambiguous = ambiguous || view.EyeRig != 0;
				view.EyeRig = rig->Root.Id;
			}
		);
		if (ambiguous) view.EyeRig = 0;
	}

	namespace {
		struct LightInfluence {
			float ReceiverDistance = 0.0f;
			float ReceiverCentreDistance = 0.0f;
			float EyeDistance = 0.0f;
		};

		// The GPU only sees a light where its range reaches a receiver. Ordering by its centre
		// drops a far light even when its sphere reaches visible geometry, so this measures
		// from the sphere's nearest receiver point. The eye is the receiver when there is none.
		//
		// @param likely The places of lights that are likely among the nearest. Any answer the
		//     same, and good ones make it a short search. Sorted here.
		void MeasureInfluences(
			std::span<const SceneLight> lights,
			const core::Vector3 &eye,
			std::span<const core::AABB> receivers,
			const LightReceivers *kept,
			std::vector<size_t> &likely,
			std::vector<LightInfluence> &influences
		) {
			ENGINE_PROFILE_CAT("lights.reach", core::ProfileCategory::Render);
			influences.resize(lights.size());
			for (size_t index = 0; index < lights.size(); index++) {
				const float distance = (lights[index].Position - eye).Magnitude();
				influences[index] = {
					.ReceiverDistance = std::max(distance - lights[index].Range, 0.0f),
					.ReceiverCentreDistance = distance,
					.EyeDistance = distance,
				};
			}
			static thread_local scene::ReceiverIndex own;
			static thread_local std::vector<core::AABB> boxed;
			static thread_local size_t asked = 0;
			const scene::ReceiverIndex *index = kept != nullptr ? kept->Index() : nullptr;
			std::optional<LightReceivers::SeenFilter> sees;
			if (index != nullptr) sees.emplace(*kept);
			const scene::ReceiverFilter *const filter = sees ? &*sees : nullptr;
			if (index == nullptr) {
				if (receivers.empty()) return;
				// An eye that stands still sees the same boxes, and the tree over them is most of
				// the work. Compared by their bytes, so the answers are those of a fresh tree.
				const bool standing =
					boxed.size() == receivers.size() && asked == lights.size() &&
					std::memcmp(boxed.data(), receivers.data(), receivers.size_bytes()) == 0;
				if (!standing) {
					own.Build(receivers, lights.size());
					boxed.assign(receivers.begin(), receivers.end());
					asked = lights.size();
				}
				index = &own;
			}

			// Only the first few of thousands are wanted, so a light is searched for no farther
			// than it takes to say that it is none of them. How far that is, is the two distances
			// of the last one known to be in: they are never less than zero, so their bits in one
			// number are in the order `LightInfluenceBefore` puts them.
			const auto keyOf = [](const LightInfluence &influence) {
				return uint64_t(std::bit_cast<uint32_t>(influence.ReceiverDistance + 0.0f)) << 32 |
					   std::bit_cast<uint32_t>(influence.ReceiverCentreDistance + 0.0f);
			};
			std::atomic<uint64_t> last{std::numeric_limits<uint64_t>::max()};
			const auto measure = [&, index, filter](size_t at) {
				// A little farther than it has to be, for the rounding of a square and its root.
				constexpr float ROOM = 1.001f;
				const uint64_t key = last.load(std::memory_order_relaxed);
				const float range = lights[at].Range;
				// Less than any distance, so nothing is searched for it.
				constexpr float NOTHING = -1.0f;
				scene::ReceiverDistance limit, found;
				bool settled = false;
				if (key != std::numeric_limits<uint64_t>::max()) {
					const float reach = (std::bit_cast<float>(uint32_t(key >> 32)) + range) * ROOM;
					limit.NearestSquared = reach * reach;
					if ((key >> 32) == 0) {
						// The last one reaches what is seen. So one before it has a middle nearer
						// than that one's, which is mostly a step away, where its range is a house.
						const float centre = std::bit_cast<float>(uint32_t(key)) * ROOM;
						limit.CentreSquared = centre * centre;
						found = index->Nearest(lights[at].Position, filter, {NOTHING, limit.CentreSquared});
						settled = found.CentreSquared > limit.CentreSquared ||
								  found.NearestSquared <= range * range;
					} else {
						// Out of reach of all that is seen, so one that comes nearer is before it
						// wherever the middles are.
						found = index->Nearest(lights[at].Position, filter, {limit.NearestSquared, NOTHING});
						settled = found.NearestSquared > limit.NearestSquared;
					}
				}
				if (!settled) found = index->Nearest(lights[at].Position, filter, limit);
				influences[at].ReceiverDistance = std::max(std::sqrt(found.NearestSquared) - range, 0.0f);
				influences[at].ReceiverCentreDistance = std::sqrt(found.CentreSquared);
			};

			// A few that are likely among the ones wanted first: those of the picture before, or
			// the ones nearest to the eye. Others would do too, and take longer.
			static thread_local std::vector<uint32_t> order;
			order.resize(lights.size());
			std::iota(order.begin(), order.end(), 0u);
			const size_t first = std::min(MAX_SCENE_LIGHTS, lights.size());
			if (likely.size() == first && std::ranges::max(likely) < lights.size()) {
				// Ascending, so each finds its number still at its own place.
				std::ranges::sort(likely);
				for (size_t at = 0; at < first; at++)
					std::swap(order[at], order[likely[at]]);
			} else
				std::nth_element(
					order.begin(),
					order.begin() + ptrdiff_t(first - 1),
					order.end(),
					[&](uint32_t a, uint32_t b) {
						return influences[a].EyeDistance < influences[b].EyeDistance;
					}
				);
			// The first few so far, the last of them in front.
			using Placed = std::pair<uint64_t, float>;
			std::array<Placed, MAX_SCENE_LIGHTS> nearest;
			nearest.fill({std::numeric_limits<uint64_t>::max(), 0.0f});
			const auto enter = [&](std::array<Placed, MAX_SCENE_LIGHTS> &into, uint32_t at) {
				const Placed placed{keyOf(influences[at]), influences[at].EyeDistance};
				if (!(placed < into.front())) return false;
				std::ranges::pop_heap(into);
				into.back() = placed;
				std::ranges::push_heap(into);
				return true;
			};
			for (const uint32_t at : std::span(order).first(first)) {
				const LightInfluence before = influences[at];
				measure(at);
				if (influences[at].ReceiverCentreDistance == std::numeric_limits<float>::infinity()) {
					// Nothing at all is seen, so the eye stays what the lights are ordered by.
					influences[at] = before;
					return;
				}
				enter(nearest, at);
			}
			if (first < MAX_SCENE_LIGHTS) return;
			std::span<uint32_t> others = std::span(order).subspan(first);
			if (nearest.front().first != 0) {
				// The eye has turned away from some of them. What takes their place is near it.
				constexpr size_t NEXT = 64;
				const size_t next = std::min(NEXT, others.size());
				if (next < others.size())
					std::ranges::nth_element(others, others.begin() + ptrdiff_t(next), {}, [&](uint32_t at) {
						return influences[at].EyeDistance;
					});
				for (const uint32_t at : others.first(next)) {
					last.store(nearest.front().first, std::memory_order_relaxed);
					measure(at);
					enter(nearest, at);
				}
				others = others.subspan(next);
			}
			last.store(nearest.front().first, std::memory_order_relaxed);
			if (nearest.front().first == 0) {
				// Lamps mostly stand in the middle of their part, so as many as are wanted are at no
				// distance from what is seen. The eye is all that orders those, and one farther from
				// it than the last of them is not wanted, wherever it is.
				const float farthest = nearest.front().second;
				const auto out = std::ranges::partition(others, [&](uint32_t at) {
					return influences[at].EyeDistance <= farthest;
				});
				for (const uint32_t at : out)
					influences[at].ReceiverDistance = std::numeric_limits<float>::infinity();
				others = {others.begin(), out.begin()};
			}
			const size_t grain = std::max<size_t>(32, 4096 / std::max<size_t>(index->Effort(), 1));
			parallel::Jobs::For(
				others.size(),
				grain,
				[&, others](size_t begin, size_t end) {
					// Those of this share, whose last one is no nearer than that of all.
					std::array<Placed, MAX_SCENE_LIGHTS> own = nearest;
					for (size_t at = begin; at < end; at++) {
						measure(others[at]);
						if (!enter(own, others[at])) continue;
						uint64_t known = last.load(std::memory_order_relaxed);
						while (
							own.front().first < known &&
							!last.compare_exchange_weak(known, own.front().first, std::memory_order_relaxed)
						)
							;
					}
				},
				grain * 4
			);
		}

		bool LightInfluenceBefore(const LightInfluence &left, const LightInfluence &right) {
			if (left.ReceiverDistance != right.ReceiverDistance)
				return left.ReceiverDistance < right.ReceiverDistance;
			if (left.ReceiverCentreDistance != right.ReceiverCentreDistance)
				return left.ReceiverCentreDistance < right.ReceiverCentreDistance;
			return left.EyeDistance < right.EyeDistance;
		}

		bool BytewiseLess(std::string_view left, std::string_view right) {
			return std::lexicographical_compare(
				left.begin(), left.end(), right.begin(), right.end(), [](char a, char b) {
					return static_cast<unsigned char>(a) < static_cast<unsigned char>(b);
				}
			);
		}

		// Writes a label only when it differs, recording that a row changed.
		void SetLabel(uint32_t &label, uint32_t value, bool &changed) {
			if (label == value) return;
			label = value;
			changed = true;
		}

		// Whether the world names nothing for a capture, which is most of them. Then no row
		// has a label, and the rows are read only when some had one before.
		bool ClearAbsentCaptureLabels(const ecs::Store &store, DrawList &drawList, bool &changed) {
			const auto *attributes = store.Resource<ecs::AttributeTable>();
			if (attributes != nullptr && attributes->HasValues())
				for (const char *name : {"DataFactoryId", "DataFactorySemanticId", "DataFactoryPartId"})
					if (ecs::AnyAttributeNamed(store, core::Name(name))) return false;

			// Clear retained rows once when their authored tables disappear. Fresh
			// source rows and seam copies then keep their zero label defaults.
			if (!drawList.ObjectLabels.empty() || !drawList.SemanticLabels.empty() ||
				!drawList.PartLabels.empty()) {
				ENGINE_PROFILE_CAT("clear absent capture labels", core::ProfileCategory::Simulation);
				for (scene::DrawInstance &instance : drawList.Instances) {
					SetLabel(instance.ObjectLabel, 0, changed);
					SetLabel(instance.SemanticLabel, 0, changed);
					SetLabel(instance.PartLabel, 0, changed);
				}
				drawList.ObjectLabels.clear();
				drawList.SemanticLabels.clear();
				drawList.PartLabels.clear();
			}
			drawList.ObjectLabelsValid = true;
			drawList.SemanticLabelsValid = true;
			drawList.PartLabelsValid = true;
			return true;
		}

		// Returns whether any row's label changed.
		bool AssignObjectLabels(ecs::Store &store, DrawList &drawList) {
			bool changed = false;
			drawList.ObjectLabelsValid = true;
			const core::Name attributeName("DataFactoryId");
			// Most scenes label nothing. Skip a lookup per drawn instance then.
			if (!ecs::AnyAttributeNamed(store, attributeName)) {
				drawList.ObjectLabels.clear();
				for (scene::DrawInstance &instance : drawList.Instances)
					SetLabel(instance.ObjectLabel, 0, changed);
				return changed;
			}
			std::vector<std::pair<uint64_t, std::string>> identifiers;
			identifiers.reserve(drawList.Instances.size());
			for (const scene::DrawInstance &instance : drawList.Instances) {
				ecs::AttributeValue attribute;
				if (!ecs::GetAttribute(store, ecs::Entity(instance.Source), attributeName, attribute) ||
					attribute.Type != ecs::PropertyType::String || attribute.String.empty())
					continue;
				if (attribute.String.size() > 256 || attribute.String.find('\0') != std::string::npos ||
					!DataCaptureUtf8(attribute.String)) {
					drawList.ObjectLabelsValid = false;
					continue;
				}
				identifiers.emplace_back(instance.Source, attribute.String);
			}
			std::sort(identifiers.begin(), identifiers.end(), [](const auto &left, const auto &right) {
				return BytewiseLess(left.second, right.second) ||
					   (!BytewiseLess(right.second, left.second) && left.first < right.first);
			});
			identifiers.erase(
				std::unique(
					identifiers.begin(),
					identifiers.end(),
					[](const auto &left, const auto &right) { return left.first == right.first; }
				),
				identifiers.end()
			);
			drawList.ObjectLabels.clear();
			drawList.ObjectLabelsValid =
				drawList.ObjectLabelsValid && identifiers.size() <= MAX_DATA_CAPTURE_OBJECT_LABELS;
			for (size_t index = 1; index < identifiers.size(); ++index) {
				if (identifiers[index - 1].second == identifiers[index].second) {
					drawList.ObjectLabelsValid = false;
					break;
				}
			}
			std::unordered_map<uint64_t, uint32_t> labels;
			if (drawList.ObjectLabelsValid) {
				drawList.ObjectLabels.reserve(identifiers.size());
				for (size_t index = 0; index < identifiers.size(); ++index) {
					const auto &[source, id] = identifiers[index];
					const uint32_t label = static_cast<uint32_t>(index + 1);
					drawList.ObjectLabels.push_back({label, id});
					labels.emplace(source, label);
				}
			}
			if (!ValidDataCaptureObjectLabels(drawList.ObjectLabels)) {
				drawList.ObjectLabels.clear();
				drawList.ObjectLabelsValid = false;
				labels.clear();
			}
			for (scene::DrawInstance &instance : drawList.Instances) {
				SetLabel(
					instance.ObjectLabel,
					labels.contains(instance.Source) ? labels.at(instance.Source) : 0,
					changed
				);
			}
			return changed;
		}

		// Returns whether any row's label changed.
		template <typename Label>
		bool AssignAuthoredLabels(
			ecs::Store &store,
			DrawList &drawList,
			std::string_view attributeName,
			std::vector<Label> &output,
			bool &valid,
			uint32_t scene::DrawInstance::*member,
			bool allowShared
		) {
			valid = true;
			bool changed = false;
			const core::Name name(attributeName);
			if (!ecs::AnyAttributeNamed(store, name)) {
				output.clear();
				for (scene::DrawInstance &instance : drawList.Instances)
					SetLabel(instance.*member, 0, changed);
				return changed;
			}
			std::vector<std::pair<uint64_t, std::string>> identifiers;
			for (const scene::DrawInstance &instance : drawList.Instances) {
				ecs::AttributeValue attribute;
				if (!ecs::GetAttribute(store, ecs::Entity(instance.Source), name, attribute) ||
					attribute.Type != ecs::PropertyType::String || attribute.String.empty())
					continue;
				if (attribute.String.size() > 256 || attribute.String.find('\0') != std::string::npos ||
					!DataCaptureUtf8(attribute.String)) {
					valid = false;
					continue;
				}
				identifiers.emplace_back(instance.Source, attribute.String);
			}
			std::sort(identifiers.begin(), identifiers.end(), [](const auto &left, const auto &right) {
				return BytewiseLess(left.second, right.second) ||
					   (!BytewiseLess(right.second, left.second) && left.first < right.first);
			});
			identifiers.erase(
				std::unique(
					identifiers.begin(),
					identifiers.end(),
					[](const auto &left, const auto &right) { return left.first == right.first; }
				),
				identifiers.end()
			);
			output.clear();
			std::vector<std::string> names;
			for (const auto &identifier : identifiers)
				if (names.empty() || names.back() != identifier.second) names.push_back(identifier.second);
			valid = valid && names.size() <= MAX_DATA_CAPTURE_OBJECT_LABELS;
			if (!allowShared)
				for (size_t index = 1; index < identifiers.size(); ++index)
					if (identifiers[index - 1].second == identifiers[index].second) valid = false;
			std::unordered_map<uint64_t, uint32_t> labels;
			if (valid) {
				output.reserve(names.size());
				for (size_t index = 0; index < names.size(); ++index)
					output.push_back({static_cast<uint32_t>(index + 1), names[index]});
				for (const auto &[source, name] : identifiers) {
					const auto found = std::lower_bound(names.begin(), names.end(), name, BytewiseLess);
					labels.emplace(source, static_cast<uint32_t>(found - names.begin() + 1));
				}
			}
			if (!ValidDataCaptureObjectLabels(output)) {
				output.clear();
				valid = false;
				labels.clear();
			}
			for (scene::DrawInstance &instance : drawList.Instances)
				SetLabel(
					instance.*member,
					labels.contains(instance.Source) ? labels.at(instance.Source) : 0,
					changed
				);
			return changed;
		}

		// Assigns object, semantic and part labels; returns whether any row's
		// label changed.
		bool AssignCaptureLabels(ecs::Store &store, DrawList &drawList) {
			bool changed = AssignObjectLabels(store, drawList);
			changed = AssignAuthoredLabels(
						  store,
						  drawList,
						  "DataFactorySemanticId",
						  drawList.SemanticLabels,
						  drawList.SemanticLabelsValid,
						  &scene::DrawInstance::SemanticLabel,
						  true
					  ) ||
					  changed;
			changed = AssignAuthoredLabels(
						  store,
						  drawList,
						  "DataFactoryPartId",
						  drawList.PartLabels,
						  drawList.PartLabelsValid,
						  &scene::DrawInstance::PartLabel,
						  false
					  ) ||
					  changed;
			return changed;
		}

		uint64_t FoldPresentation(uint64_t signature, uint64_t word) {
			return scene::MixSignature(signature, word);
		}

		template <typename Value> uint64_t FoldPresentationObject(uint64_t signature, const Value &value) {
			static_assert(std::is_trivially_copyable_v<Value>);
			const auto bytes = std::as_bytes(std::span<const Value>(&value, 1));
			uint64_t word = 1469598103934665603ull;
			// Eight bytes at a time: a view signs every vertex of its ribbons each frame.
			for (size_t at = 0; at < bytes.size(); at += sizeof(uint64_t)) {
				uint64_t part = 0;
				std::memcpy(&part, bytes.data() + at, std::min(sizeof(part), bytes.size() - at));
				word = (word ^ part) * 1099511628211ull;
				word ^= word >> 32;
			}
			return FoldPresentation(signature, word);
		}

		uint64_t ContentOwnerSignature(const View &view) {
			uint64_t signature = FoldPresentation(0, view.ContentOwner.Id());
			signature = FoldPresentation(signature, view.ImageGraphWorldName.Id());
			signature = FoldPresentation(signature, view.ForeignContentOwners.size());
			for (const auto &binding : view.ForeignContentOwners) {
				signature = FoldPresentation(signature, binding.World.Id());
				signature = FoldPresentation(signature, binding.Owner.Id());
			}
			return signature;
		}

		uint64_t ProjectionSignature(const View &view) {
			uint64_t signature = FoldPresentation(0, view.Projection.has_value() ? 1u : 0u);
			signature = FoldPresentation(signature, view.SurfaceBudget.has_value());
			if (view.SurfaceBudget) {
				signature = FoldPresentation(signature, view.SurfaceBudget->Depth);
				signature = FoldPresentation(signature, view.SurfaceBudget->Pixels);
			}
			if (view.Projection) {
				for (int column = 0; column < 4; column++) {
					for (int row = 0; row < 4; row++) {
						const float value = (*view.Projection)[column][row];
						signature = FoldPresentationObject(signature, value == 0 ? 0.0f : value);
					}
				}
			}
			return signature;
		}

		template <typename Value>
		uint64_t FoldPresentationSpan(uint64_t signature, std::span<const Value> values) {
			signature = FoldPresentation(signature, values.size());
			for (const Value &value : values) {
				signature = FoldPresentationObject(signature, value);
			}
			return signature;
		}

		// The face images by the revisions of their chunks, and the rest of the
		// ribbons by what they are.
		uint64_t FoldRibbons(uint64_t signature, const View &view) {
			if (view.RibbonFaces == nullptr) {
				signature = FoldPresentationSpan(signature, view.RibbonRuns);
				return FoldPresentationSpan(signature, view.RibbonVertices);
			}
			const effects::FaceImageStretch &faces = *view.RibbonFaces;
			signature = FoldPresentationSpan(signature, view.RibbonRuns.first(faces.FirstRun));
			signature = FoldPresentation(signature, faces.Runs);
			for (const effects::FaceRunChunk &chunk : faces.RunChunks)
				signature = FoldPresentation(signature, chunk.Revision);
			signature =
				FoldPresentationSpan(signature, view.RibbonRuns.subspan(size_t{faces.FirstRun} + faces.Runs));
			signature = FoldPresentation(signature, faces.Vertices);
			for (const uint64_t revision : faces.VertexRevisions)
				signature = FoldPresentation(signature, revision);
			return FoldPresentationSpan(signature, view.RibbonVertices.subspan(faces.Vertices));
		}

		uint64_t FoldGroundGrid(uint64_t signature, const View::GroundGrid &grid) {
			signature = FoldPresentation(signature, grid.Enabled ? 1u : 0u);
			for (const float value : {
					 grid.Step,
					 grid.Major,
					 grid.Reach,
					 grid.Strength,
					 grid.Offset.X,
					 grid.Offset.Y,
					 grid.Offset.Z,
					 grid.Colour.R,
					 grid.Colour.G,
					 grid.Colour.B,
					 grid.Alpha,
					 grid.AxisX.R,
					 grid.AxisX.G,
					 grid.AxisX.B,
					 grid.AxisZ.R,
					 grid.AxisZ.G,
					 grid.AxisZ.B,
					 grid.AxisAlpha,
				 })
				signature = FoldPresentationObject(signature, value);
			return signature;
		}

		uint64_t FoldCFrame(uint64_t signature, const core::CFrame &frame) {
			for (const float value :
				 {frame.Position.X,
				  frame.Position.Y,
				  frame.Position.Z,
				  frame.QuaternionX,
				  frame.QuaternionY,
				  frame.QuaternionZ,
				  frame.QuaternionW})
				signature = FoldPresentationObject(signature, value == 0 ? 0.0f : value);
			return signature;
		}

		uint64_t FoldGpuParticleField(uint64_t signature, const GpuParticleFieldView &packet) {
			const auto &field = packet.Field;
			signature = FoldPresentation(signature, packet.Source.Id);
			signature = FoldPresentation(signature, packet.DefinitionRevision);
			signature = FoldPresentationObject(signature, packet.Seconds);
			signature = FoldCFrame(signature, packet.Frame);
			signature = FoldPresentation(signature, field.Enabled);
			signature = FoldPresentation(signature, field.Layers);
			signature = FoldPresentation(signature, field.RequestedCount);
			signature = FoldPresentation(signature, field.Seed);
			signature = FoldPresentationObject(signature, field.HalfExtent);
			signature = FoldPresentationObject(signature, field.VelocityResponse);
			for (const auto &style : field.Styles) {
				signature = FoldPresentationObject(signature, style.Colour);
				signature = FoldPresentationObject(signature, style.Alpha);
				signature = FoldPresentationObject(signature, style.Size);
				signature = FoldPresentationObject(signature, style.Acceleration);
			}
			signature = FoldPresentation(signature, field.SpawnSamples.size());
			// Collected packets carry the ECS epoch. Hand-built views have no such
			// owner and must sign their samples directly to notice authored edits.
			if (packet.DefinitionRevision == 0)
				signature = FoldPresentationSpan(
					signature, std::span<const scene::GpuParticleSpawnSample>(field.SpawnSamples)
				);
			const auto &fall = packet.Precipitation;
			signature = FoldPresentationObject(signature, fall.BoundMillimetresPerHour);
			signature = FoldPresentationObject(signature, fall.Scale);
			signature = FoldPresentationObject(signature, fall.PathWindMetresPerSecond);
			signature = FoldPresentation(signature, fall.AuthoredSamples);
			signature = FoldPresentation(signature, packet.VortexCount);
			signature = FoldPresentationObject(signature, packet.VortexScale);
			for (const auto &vortex : std::span(packet.Vortices).first(packet.VortexCount))
				signature = FoldPresentationObject(signature, VortexUniformOf(vortex));
			signature = FoldPresentation(signature, fall.SizedStones);
			const auto &flow = packet.ForceField;
			signature = FoldCFrame(signature, flow.Frame);
			signature = FoldPresentationObject(signature, flow.Vector);
			signature = FoldPresentationObject(signature, flow.HalfExtent);
			signature = FoldPresentationObject(signature, flow.Axis);
			signature = FoldPresentation(signature, flow.Source.Id);
			signature = FoldPresentationObject(signature, flow.Radial);
			signature = FoldPresentationObject(signature, flow.Tangential);
			signature = FoldPresentationObject(signature, flow.Falloff);
			signature = FoldPresentation(signature, flow.LocalSpace);
			return FoldPresentation(signature, flow.TwoDimensional);
		}

		uint64_t FoldVolumeState(uint64_t signature, const scene::VolumeState &volume) {
			signature = FoldCFrame(signature, volume.Frame);
			for (const float value :
				 {volume.Colour.R,
				  volume.Colour.G,
				  volume.Colour.B,
				  volume.HalfExtent.X,
				  volume.HalfExtent.Y,
				  volume.HalfExtent.Z,
				  volume.Density,
				  volume.Extinction,
				  volume.Falloff,
				  volume.NoiseScale,
				  volume.NoiseStrength,
				  volume.Scattering})
				signature = FoldPresentationObject(signature, value == 0 ? 0.0f : value);
			signature = FoldPresentation(signature, volume.Steps);
			signature = FoldPresentation(signature, volume.ShadowSteps);
			signature = FoldPresentation(signature, volume.Seed);
			signature = FoldPresentation(signature, static_cast<uint8_t>(volume.Shape));
			if (volume.Vortex) {
				signature = FoldPresentationObject(signature, VortexUniformOf(*volume.Vortex));
				signature = FoldPresentation(signature, volume.VortexDebris ? 2u : 1u);
			}
			return FoldPresentation(signature, volume.Enabled ? 1u : 0u);
		}

		uint64_t FoldShaderLensState(uint64_t signature, const scene::ShaderLensState &lens) {
			signature = FoldCFrame(signature, lens.Frame);
			signature = FoldPresentation(signature, lens.Shader.Id());
			signature = FoldPresentation(signature, lens.EntityId);
			for (const float value :
				 {lens.Radius,
				  lens.InnerRadius,
				  lens.Falloff,
				  lens.Strength,
				  lens.Spin,
				  lens.Colour.R,
				  lens.Colour.G,
				  lens.Colour.B})
				signature = FoldPresentationObject(signature, value == 0 ? 0.0f : value);
			signature = FoldPresentation(signature, static_cast<uint32_t>(lens.Priority));
			return FoldPresentation(signature, static_cast<uint8_t>(lens.Shape));
		}

		uint64_t FoldWormholeState(uint64_t signature, const scene::WormholeState &pair) {
			signature = FoldCFrame(signature, pair.FrameA);
			signature = FoldCFrame(signature, pair.FrameB);
			signature = FoldPresentation(signature, pair.EntityA);
			signature = FoldPresentation(signature, pair.EntityB);
			for (const float value :
				 {pair.Size.X,
				  pair.Size.Y,
				  pair.Size.Z,
				  pair.Depth,
				  pair.Squash,
				  pair.Softness,
				  pair.LensRadius})
				signature = FoldPresentationObject(signature, value == 0 ? 0.0f : value);
			return FoldPresentation(signature, static_cast<uint8_t>(pair.Shape));
		}

		// The bodies a world is lit by and has its sky from.
		uint64_t FoldPlanets(uint64_t signature, const scene::PlanetSet &planets) {
			for (const scene::PlanetSet::Body &body : planets.All()) {
				signature = FoldPresentationObject(signature, body.Middle);
				signature = FoldPresentation(signature, scene::PlanetSignature(body.Planet));
			}
			return signature;
		}

		uint64_t FoldWorldLighting(uint64_t signature, const scene::WorldLighting &lighting) {
			signature = FoldPlanets(signature, lighting.EnvironmentState.Planets);
			for (const float value :
				 {lighting.Direction.X,
				  lighting.Direction.Y,
				  lighting.Direction.Z,
				  lighting.Ambient.R,
				  lighting.Ambient.G,
				  lighting.Ambient.B,
				  lighting.OutdoorAmbient.R,
				  lighting.OutdoorAmbient.G,
				  lighting.OutdoorAmbient.B,
				  lighting.Direct.R,
				  lighting.Direct.G,
				  lighting.Direct.B,
				  lighting.FogColor.R,
				  lighting.FogColor.G,
				  lighting.FogColor.B,
				  lighting.FogStart,
				  lighting.FogEnd,
				  lighting.HazeDistance,
				  lighting.BloomThreshold,
				  lighting.BloomIntensity,
				  lighting.BloomRadius,
				  lighting.DepthOfFieldIntensity,
				  lighting.DepthOfFieldFocusDistance,
				  lighting.DepthOfFieldFocusRange,
				  lighting.DepthOfFieldRadius,
				  lighting.GodRayIntensity,
				  lighting.GodRayThreshold,
				  lighting.GodRayRadius,
				  lighting.Stars.Density,
				  lighting.Stars.Size,
				  lighting.Stars.Brightness,
				  lighting.Stars.Color.R,
				  lighting.Stars.Color.G,
				  lighting.Stars.Color.B,
				  lighting.Stars.ColorVariation,
				  lighting.Stars.Twinkle,
				  lighting.Stars.HorizonFade,
				  lighting.Aurora.Brightness,
				  lighting.Aurora.Cover,
				  lighting.Aurora.Speed,
				  lighting.Aurora.Color.R,
				  lighting.Aurora.Color.G,
				  lighting.Aurora.Color.B,
				  lighting.Aurora.CrownColor.R,
				  lighting.Aurora.CrownColor.G,
				  lighting.Aurora.CrownColor.B})
				signature = FoldPresentationObject(signature, value == 0 ? 0.0f : value);
			signature = FoldPresentation(signature, lighting.Aurora.Seed);
			signature = FoldPresentation(signature, lighting.Aurora.Enabled ? 1u : 0u);
			signature = FoldPresentation(signature, lighting.Stars.Seed);
			signature = FoldPresentation(signature, lighting.Stars.Enabled ? 1u : 0u);
			signature = FoldPresentation(signature, lighting.RenderFeatures.Enable);
			signature = FoldPresentation(signature, lighting.RenderFeatures.Disable);
			signature = FoldPresentation(signature, lighting.HalfResolutionAmbientOcclusion ? 1u : 0u);
			signature = FoldPresentation(signature, static_cast<uint64_t>(lighting.ScreenSpaceReflections));
			signature = FoldPresentation(signature, static_cast<uint64_t>(lighting.BouncedLight));
			signature = FoldPresentation(signature, lighting.LightProbeCount);
			for (size_t index = 0; index < lighting.LightProbeCount; ++index) {
				const scene::LightProbeState &probes = lighting.LightProbes[index];
				signature = FoldPresentationObject(signature, probes.Frame);
				signature = FoldPresentationObject(signature, probes.Size);
				signature = FoldPresentationObject(signature, probes.Counts);
				signature = FoldPresentationObject(signature, probes.Intensity);
				signature = FoldPresentationObject(signature, probes.Fade);
				signature = FoldPresentation(signature, probes.Baked.Id());
			}
			for (const float value :
				 {lighting.SunShadows.ContactLength,
				  lighting.SunShadows.MicroShadows,
				  lighting.SunShadows.Distance,
				  lighting.SunShadows.FineDistance})
				signature = FoldPresentationObject(signature, value);
			signature = FoldPresentation(signature, lighting.PassCount);
			for (size_t index = 0; index < lighting.PassCount; ++index) {
				const auto &pass = lighting.Passes[index];
				signature = FoldPresentation(signature, pass.Shader.Id());
				signature = FoldPresentation(signature, pass.Demand.Id());
				signature = FoldPresentation(
					signature, (pass.Composite ? 1u : 0u) | uint32_t(pass.ParameterMask) << 1u
				);
				signature = FoldPresentationObject(signature, pass.Scale);
				for (const float value : pass.Parameters)
					signature = FoldPresentationObject(signature, value);
			}
			const size_t volumeCount = std::min(lighting.VolumeCount, lighting.Volumes.size());
			signature = FoldPresentation(signature, volumeCount);
			for (const auto &volume : std::span(lighting.Volumes).first(volumeCount))
				signature = FoldVolumeState(signature, volume);
			return signature;
		}

		uint64_t FoldWeatherState(uint64_t signature, const scene::Environment &environment) {
			const auto &controls = environment.Weather;
			signature = FoldPresentation(signature, environment.CloudProvider.Id);
			signature = FoldPresentation(signature, controls.LayerName.Text().size());
			for (const unsigned char byte : controls.LayerName.Text())
				signature = FoldPresentation(signature, byte);
			for (const float scalar : {
					 controls.CellSizeMetres,
					 controls.BaseHeightMetres,
					 controls.ThicknessMetres,
					 controls.ExtentMetres.X,
					 controls.ExtentMetres.Y,
					 controls.ExtentMetres.Z,
					 controls.HorizonDistanceMetres,
					 scene::PresentsHorizon(controls) ? 1.0f : 0.0f,
					 controls.Coverage,
					 controls.CondensateScale,
					 controls.VapourMixingRatio,
					 controls.VapourScale,
					 controls.BaseTemperatureCelsius,
					 controls.BasePressureHectopascals,
					 controls.TemperatureLapseCelsiusPerKilometre,
					 controls.TemperatureVariationCelsius,
					 controls.PressureVariationHectopascals,
					 controls.WindMetresPerSecond.X,
					 controls.WindMetresPerSecond.Y,
					 controls.WindMetresPerSecond.Z,
					 controls.TurbulenceMetresPerSecond,
					 controls.ShearMetresPerSecond,
					 controls.LiftMetresPerSecond,
					 controls.FrontContrast,
					 controls.GrowthRate,
					 controls.TimeScale,
					 controls.MaintenanceSeconds,
					 controls.LodError,
					 controls.AtmosphereDensityStrength,
					 controls.AtmosphereHazeStrength,
					 controls.AtmosphereGlareSuppression,
					 controls.FogStrength,
					 controls.PrecipitationRate,
					 controls.IceFraction,
					 controls.StormIntensity,
					 controls.HailIntensity,
					 controls.LightningRate,
					 controls.CellStrength,
					 controls.CellSpacingMetres,
					 controls.CellLifetimeSeconds,
					 controls.CellUpdraftMetresPerSecond,
					 controls.ColdPoolCelsius,
					 controls.ColdPoolDepthMetres,
					 controls.FrontDropCelsius,
					 controls.FrontHeadingDegrees,
					 controls.FrontOffsetMetres,
					 controls.FrontSpeedMetresPerSecond,
					 controls.FrontWidthMetres,
					 controls.RainEvaporation,
				 })
				signature = FoldPresentationObject(signature, scalar == 0 ? 0.0f : scalar);
			const auto sounding = scene::SoundingOf(controls);
			signature = FoldPresentation(signature, sounding.Count);
			for (uint32_t level = 0; level < sounding.Count; ++level) {
				const auto &values = sounding.Levels[level];
				for (const float scalar :
					 {values.AltitudeMetres,
					  values.TemperatureCelsius,
					  values.VapourMixingRatio,
					  values.WindMetresPerSecond.X,
					  values.WindMetresPerSecond.Y,
					  values.WindMetresPerSecond.Z})
					signature = FoldPresentationObject(signature, scalar == 0 ? 0.0f : scalar);
			}
			signature = FoldPresentation(signature, controls.Seed);
			signature = FoldPresentation(signature, controls.AlgorithmVersion);
			signature = FoldPresentation(signature, controls.DefinitionRevision);
			signature = FoldPresentation(signature, static_cast<uint8_t>(controls.Mode));
			if (controls.Mode == scene::WeatherMode::Stateful) {
				signature = FoldPresentation(signature, static_cast<uint8_t>(controls.BoundaryX));
				signature = FoldPresentation(signature, static_cast<uint8_t>(controls.BoundaryZ));
				signature = FoldPresentation(signature, static_cast<uint8_t>(controls.TopBoundary));
				signature = FoldPresentation(signature, controls.TerrainRevision);
				signature =
					FoldPresentationObject(signature, controls.GroundVapourFluxKilogramsPerSquareMetreSecond);
				signature = FoldPresentationObject(signature, controls.RainFallSpeedMetresPerSecond);
			}
			signature = FoldPresentation(signature, controls.FeatureCells);
			signature = FoldPresentation(signature, controls.TickRate);
			signature = FoldPresentation(signature, controls.Paused);
			signature = FoldPresentation(signature, controls.MaximumResidentBricks);
			signature = FoldPresentation(signature, controls.MaximumLod);
			signature = FoldPresentation(signature, controls.ShadowsEnabled);
			if (controls.ShadowsEnabled) {
				signature = FoldPresentationObject(signature, controls.ShadowStrength);
				signature = FoldPresentationObject(signature, controls.ShadowDistanceMetres);
				signature = FoldPresentation(signature, controls.ShadowResolution);
				signature = FoldPresentation(signature, controls.ShadowCascades);
				signature = FoldPresentationObject(signature, controls.ShadowUpdateSeconds);
			}
			// Receipt fractions and packet sequence do not alter the canonical field.
			const auto time = weather::WeatherTimeOf(environment.Clock);
			signature = FoldPresentation(signature, time.has_value());
			if (time) {
				if (!environment.Clock.Paused && !environment.Clock.WorldPaused)
					signature = FoldPresentation(signature, time->Tick);
				signature = FoldPresentation(signature, time->PhaseTick);
				signature = FoldPresentation(signature, time->PhaseFractionQ16);
				signature = FoldPresentation(signature, time->Revision);
				for (const auto displacement : time->DisplacementQ8)
					signature = FoldPresentation(signature, displacement);
			}
			signature = FoldPresentation(signature, environment.Clock.Epoch);
			return FoldPresentation(signature, environment.WeatherHistoryRevision);
		}

		uint64_t FoldSceneLight(uint64_t signature, const SceneLight &light) {
			for (const float value :
				 {light.Position.X,
				  light.Position.Y,
				  light.Position.Z,
				  light.Range,
				  light.Colour.R,
				  light.Colour.G,
				  light.Colour.B,
				  light.Direction.X,
				  light.Direction.Y,
				  light.Direction.Z,
				  light.ConeCosine,
				  light.Radius})
				signature = FoldPresentationObject(signature, value == 0 ? 0.0f : value);
			signature = FoldPresentation(signature, light.Shadows ? 1u : 0u);
			return FoldPresentation(signature, light.DataFactoryId.Id());
		}
	}

	bool EnvironmentLayerPresent(const scene::WorldLighting &lighting) {
		const scene::Environment &environment = lighting.EnvironmentState;
		const EnvironmentUniformModes modes = EnvironmentModesOf(environment);
		const bool texturedSky =
			modes.Skybox == 1 &&
			(environment.Textures.Front.IsValid() || environment.Textures.Back.IsValid() ||
			 environment.Textures.Left.IsValid() || environment.Textures.Right.IsValid() ||
			 environment.Textures.Up.IsValid() || environment.Textures.Down.IsValid());
		return texturedSky || modes.Skybox == 2 || modes.Atmosphere != 0 || modes.Clouds != 0 ||
			   modes.Planet || CloudCastsShadow(environment);
	}

	uint64_t
	LightingPresentationSignature(const scene::WorldLighting &lighting, std::span<const SceneLight> lights) {
		View view;
		view.OverrideLighting = true;
		view.Lighting = lighting;
		view.Grid.Enabled = true;
		ScenePresentationState state;
		state.Lighting = lighting;
		const ScenePresentationSignatures signatures = ScenePresentationSignaturesOf(view, state);
		uint64_t signature = scene::MixSignature(signatures.Objects, signatures.Environment);
		for (const SceneLight &light : lights)
			signature = FoldSceneLight(signature, light);
		return signature;
	}

	bool RibbonsFollowClock(const View &view) {
		const auto graded = [](const effects::RibbonRun &run) {
			return run.Effect != scene::SurfaceEffect::None;
		};
		if (view.RibbonFaces == nullptr) return std::ranges::any_of(view.RibbonRuns, graded);
		const size_t first = view.RibbonFaces->FirstRun, count = view.RibbonFaces->Runs;
		return std::ranges::any_of(view.RibbonRuns.first(first), graded) ||
			   std::ranges::any_of(view.RibbonRuns.subspan(first + count), graded);
	}

	uint64_t ParticleVisibilitySignature(const View &view) {
		if (view.Particles.empty() && view.RibbonRuns.empty() && !view.GpuParticles &&
			view.WeatherParticles.empty()) {
			return 0;
		}

		uint64_t signature = FoldPresentationObject(0, view.VisibilityCameraFrame());
		signature = FoldPresentationObject(signature, view.Camera);
		signature = FoldPresentation(signature, ProjectionSignature(view));
		signature = FoldPresentation(signature, view.World);
		signature = FoldPresentation(signature, view.WorldName.Id());
		signature = FoldPresentation(signature, view.ParticleWorld);
		signature = FoldPresentation(signature, view.ParticleWorldName.Id());
		signature = FoldPresentation(signature, ContentOwnerSignature(view));
		signature = FoldPresentation(signature, view.ParticleLayoutRevision);
		signature = FoldPresentation(signature, view.ParticleResidentRevision);
		signature = FoldPresentation(signature, view.Particles.size());
		// Device positions can enter the frustum without changing CPU residency.
		signature = FoldPresentation(signature, view.GpuParticles.has_value());
		if (view.GpuParticles) signature = FoldGpuParticleField(signature, *view.GpuParticles);
		signature = FoldPresentation(signature, !view.WeatherParticles.empty());
		for (const auto &packet : view.WeatherParticles)
			signature = FoldGpuParticleField(signature, packet);
		return signature;
	}

	uint64_t NextDrawRowsRevision() {
		static std::atomic<uint64_t> next{0};
		return next.fetch_add(1, std::memory_order_relaxed) + 1;
	}

	namespace {
		// The row signature of `view.Instances`. A revised list is hashed once
		// and remembered per thread by (rows, count, revision), so a batch of
		// cameras over one world pays one pass and an unchanged batch pays a
		// lookup. A few entries cover a frame's distinct lists; the oldest is
		// replaced first.
		uint64_t InstanceRowsSignature(const View &view) {
			if (view.InstanceRevision == 0) return scene::SignatureOf(view.Instances);
			struct Remembered {
				const scene::DrawInstance *Rows = nullptr;
				size_t Count = 0;
				uint64_t Revision = 0;
				uint64_t Signature = 0;
			};
			constexpr size_t ENTRIES = 8;
			static thread_local std::array<Remembered, ENTRIES> remembered{};
			static thread_local size_t next = 0;
			for (const Remembered &entry : remembered)
				if (entry.Revision == view.InstanceRevision && entry.Rows == view.Instances.data() &&
					entry.Count == view.Instances.size())
					return entry.Signature;
			const uint64_t signature = scene::SignatureOf(view.Instances);
			remembered[next] = {
				view.Instances.data(), view.Instances.size(), view.InstanceRevision, signature
			};
			next = (next + 1) % ENTRIES;
			return signature;
		}
	}

	ScenePresentationSignatures
	ScenePresentationSignaturesOf(const View &view, const ScenePresentationState &state) {
		ScenePresentationSignatures signatures;
		const uint64_t projection = ProjectionSignature(view);
		const uint64_t contentOwners = ContentOwnerSignature(view);
		const auto &lighting = view.OverrideLighting ? view.Lighting : state.Lighting;
		const size_t lensCount = std::min<size_t>(lighting.ShaderLensCount, std::size(lighting.ShaderLenses));
		const size_t wormholeCount = std::min<size_t>(lighting.WormholeCount, std::size(lighting.Wormholes));
		uint64_t &objects = signatures.Objects;
		const bool adorned = view.Adornments != nullptr && !view.Adornments->Empty();
		const bool objectLayer = !view.Instances.empty() || view.Grid.Enabled || adorned ||
								 state.PostProcess.IsValid() || lensCount != 0 || wormholeCount != 0 ||
								 !view.Bodies.empty() || !view.Groups.empty() || !view.Foliage.empty() ||
								 view.Terrain != nullptr || !view.RibbonRuns.empty();
		if (objectLayer) {
			objects = FoldPresentationSpan(objects, view.JointFrames);
			objects = FoldPresentationObject(objects, view.CameraFrame);
			objects = FoldPresentationObject(objects, view.VisibilityCameraFrame());
			objects = FoldPresentationObject(objects, view.Camera);
			objects = FoldPresentation(objects, projection);
			objects = FoldPresentationObject(objects, view.EdgeFade);
			objects = FoldPresentation(objects, view.World);
			objects = FoldPresentation(objects, view.WorldName.Id());
			objects = FoldPresentation(objects, contentOwners);
			objects = FoldPresentation(objects, view.EyeRig);
			objects = FoldPresentationSpan(objects, view.EyeHiddenRows);
			objects = FoldPresentation(objects, view.Pipeline.Id());
			// Wet surfaces change on the clock alone while rain falls or any dries.
			objects = FoldPresentationObject(objects, view.RainSeconds);
			objects = FoldPresentationObject(objects, view.RainMillimetresPerHour);
			objects = FoldPresentationObject(objects, view.RainExposureExtentMetres);
			// Deformer springs and filters move on the world clock alone.
			if (!view.MeshDeformers.empty()) objects = FoldPresentationObject(objects, view.DeformSeconds);
			// What was asked of them. `Renderer::TextureAnimationSignature` says
			// whether they are still moving.
			for (const GpuBodyFieldView &bodies : view.Bodies) {
				objects = FoldPresentation(objects, bodies.Source.Id);
				objects = FoldPresentation(objects, bodies.DefinitionRevision);
				objects = FoldCFrame(objects, bodies.Frame);
				objects = FoldPresentationObject(objects, bodies.Gravity);
			}
			for (const InstanceGroupView &group : view.Groups) {
				objects = FoldPresentation(objects, group.Source.Id);
				objects = FoldPresentation(objects, group.Revision);
				objects = FoldCFrame(objects, group.Frame);
			}
			for (const FoliageFieldView &foliage : view.Foliage) {
				objects = FoldPresentation(objects, foliage.Source.Id);
				objects = FoldPresentation(objects, foliage.Revision);
				objects = FoldCFrame(objects, foliage.Frame);
			}
			if (!view.Foliage.empty())
				for (const FoliageBender &bender : view.FoliageBenders) {
					objects = FoldPresentation(objects, bender.Source.Id);
					objects = FoldPresentationObject(objects, bender.Feet);
					objects = FoldPresentationObject(objects, bender.Reach);
					objects = FoldPresentationObject(objects, bender.Axis);
				}
			// A trail that stands is the same picture whatever the clock says.
			if (const scene::TrampleTrail *const trail = view.Trampled;
				trail != nullptr && !view.Foliage.empty()) {
				objects = FoldPresentation(objects, trail->Next);
				if (TrampleMoves(*trail, view.Foliage))
					objects = FoldPresentationObject(objects, trail->Seconds);
			}
			if (const TerrainView *const ground = view.Terrain; ground != nullptr) {
				objects = FoldPresentation(objects, ground->Ground.Recipe);
				objects = FoldPresentation(objects, ground->EditsKey);
				objects = FoldPresentation(objects, ground->LayersKey);
				objects = FoldPresentationObject(objects, ground->Horizon);
				objects = FoldPresentationObject(objects, ground->Detail);
			}
			// GroundGrid has padding after Enabled. Hash its visible fields so a
			// fresh View with identical authored values keeps the same cache key.
			objects = FoldGroundGrid(objects, view.Grid);
			// HighlightSource holds a Name, so fold its fields rather than its bytes.
			objects = FoldPresentationSpan(objects, view.Highlights);
			objects = FoldPresentation(objects, view.HighlightSources.size());
			for (const gui::HighlightSource &source : view.HighlightSources) {
				objects = FoldPresentation(objects, source.World.Id());
				objects = FoldPresentation(objects, source.Source);
				objects = FoldPresentation(objects, source.Highlight);
			}
			objects = FoldPresentation(objects, adorned ? view.Adornments->Revision() : 0);
			objects = FoldPresentation(objects, view.Decals != nullptr ? view.Decals->Revision : 0);
			objects = FoldPresentation(objects, state.Animation);
			objects = FoldPresentation(objects, state.Resources);
			objects = FoldPresentation(objects, state.PostProcess.Id());
			objects = FoldPresentation(objects, state.Untextured ? 1u : 0u);
			objects = FoldPresentation(objects, state.Wireframe ? 1u : 0u);
			for (const SceneLight &light : view.Lights)
				objects = FoldSceneLight(objects, light);
			objects = FoldPresentation(objects, view.Glow != nullptr ? view.Glow->Signature : 0);
			objects = FoldWorldLighting(objects, lighting);
			objects = FoldPresentation(objects, view.OverrideLighting ? 1u : 0u);
			for (const auto &pair : std::span(lighting.Wormholes).first(wormholeCount))
				objects = FoldWormholeState(objects, pair);
			if (lensCount != 0) {
				for (const auto &lens : std::span(lighting.ShaderLenses).first(lensCount))
					objects = FoldShaderLensState(objects, lens);
				objects = FoldPresentation(objects, view.LensPrograms);
				if (view.LensPrograms == 0)
					objects =
						FoldPresentation(objects, view.LensContentOwner.value_or(view.ContentOwner).Id());
				objects = FoldPresentation(objects, view.LensTimeSeconds.has_value());
				if (view.LensTimeSeconds) objects = FoldPresentationObject(objects, *view.LensTimeSeconds);
			}
			// A drifting aurora is another picture each frame, also over a world that stands still.
			if (lighting.Aurora.Enabled && lighting.Aurora.Speed > 0.0f && view.LensTimeSeconds)
				objects = FoldPresentationObject(objects, *view.LensTimeSeconds);
			// Thousands of rows, so they come last: where anything above moved, the
			// picture is another one whatever the rows say.
			const bool moved =
				state.LastBesideRows != nullptr && std::exchange(*state.LastBesideRows, objects) != objects;
			objects = FoldPresentation(objects, moved ? NextDrawRowsRevision() : InstanceRowsSignature(view));
		}

		uint64_t &environmentSignature = signatures.Environment;
		// Only the selected environment enters the pixel signature. Lower siblings
		// and providers outside Lighting cannot reach the sky node, so changing one
		// of them must not redraw an identical scene.
		const scene::Environment &environment = lighting.EnvironmentState;
		const EnvironmentUniformModes environmentModes = EnvironmentModesOf(environment);
		const bool cloudShadows = CloudCastsShadow(environment);
		if (!EnvironmentLayerPresent(lighting)) {
			environmentSignature = 0;
		} else {
			environmentSignature = FoldPresentation(environmentSignature, projection);
			environmentSignature = FoldPresentation(environmentSignature, contentOwners);
			environmentSignature = FoldPresentationObject(environmentSignature, lighting.Direction);
			environmentSignature = FoldPresentationObject(environmentSignature, lighting.Ambient);
			environmentSignature = FoldPresentationObject(environmentSignature, lighting.OutdoorAmbient);
			environmentSignature = FoldPresentationObject(environmentSignature, lighting.Direct);
			environmentSignature =
				FoldPresentation(environmentSignature, static_cast<uint8_t>(environment.Skybox));
			if (environment.Skybox == scene::SkyboxSource::Textures) {
				environmentSignature =
					FoldPresentation(environmentSignature, environment.Textures.Enabled ? 1u : 0u);
				if (environment.Textures.Enabled) {
					for (const core::Name face :
						 {environment.Textures.Front,
						  environment.Textures.Back,
						  environment.Textures.Left,
						  environment.Textures.Right,
						  environment.Textures.Up,
						  environment.Textures.Down}) {
						environmentSignature = FoldPresentation(environmentSignature, face.Id());
					}
				}
			} else if (environment.Skybox == scene::SkyboxSource::Compute) {
				environmentSignature =
					FoldPresentation(environmentSignature, environment.SkyCompute.Enabled ? 1u : 0u);
				if (environment.SkyCompute.Enabled) {
					environmentSignature =
						FoldPresentationObject(environmentSignature, environment.SkyCompute);
				}
			}
			if (environmentModes.Atmosphere != 0) {
				environmentSignature = FoldPresentationObject(environmentSignature, environment.Air);
				if (environmentModes.Atmosphere == 2) {
					environmentSignature =
						FoldPresentationObject(environmentSignature, environment.AirCompute);
				}
			}
			if (environmentModes.Planet) {
				environmentSignature = FoldPlanets(environmentSignature, environment.Planets);
				environmentSignature = FoldPresentation(
					environmentSignature,
					(environment.HasAtmosphere ? 1u : 0u) | (environment.HasAtmosphereCompute ? 2u : 0u)
				);
				environmentSignature = FoldPresentationObject(environmentSignature, environment.Air);
				environmentSignature = FoldPresentationObject(environmentSignature, environment.AirCompute);
				// The sky of a place is another one as the eye climbs.
				environmentSignature = FoldCFrame(environmentSignature, view.CameraFrame);
			}
			if (environmentModes.PlanetClouds) {
				environmentSignature = FoldPresentationObject(environmentSignature, environment.CloudLayer);
				environmentSignature = FoldPresentationObject(environmentSignature, environment.CloudVolume);
				environmentSignature = FoldPresentationObject(environmentSignature, environment.CloudTime);
			}
			if (environmentModes.Clouds != 0) {
				environmentSignature = FoldPresentation(environmentSignature, environmentModes.Clouds);
				environmentSignature = FoldPresentationObject(environmentSignature, environment.CloudLayer);
				if (environmentModes.Clouds == 2) {
					environmentSignature =
						FoldPresentationObject(environmentSignature, environment.CloudVolume);
				}
			}
			if (environmentModes.Clouds == 3 || cloudShadows) {
				if (cloudShadows) {
					environmentSignature =
						FoldPresentationObject(environmentSignature, environment.CloudLayer.Density);
					environmentSignature =
						FoldPresentationObject(environmentSignature, environment.CloudLayer.Cover);
				}
				environmentSignature = FoldWeatherState(environmentSignature, environment);
				if (environment.Weather.Mode == scene::WeatherMode::Stateful) {
					environmentSignature =
						FoldPresentation(environmentSignature, view.WeatherTerrainRevision);
					environmentSignature =
						FoldPresentation(environmentSignature, view.WeatherSimulationLayer.Text().size());
					for (const unsigned char byte : view.WeatherSimulationLayer.Text())
						environmentSignature = FoldPresentation(environmentSignature, byte);
					environmentSignature =
						FoldPresentation(environmentSignature, view.WeatherCheckpointVersion);
					environmentSignature = FoldPresentation(environmentSignature, view.WeatherCheckpointTick);
					environmentSignature =
						FoldPresentation(environmentSignature, view.WeatherCheckpointEpoch);
					environmentSignature =
						FoldPresentation(environmentSignature, view.WeatherCheckpointRevision);
					environmentSignature =
						FoldPresentation(environmentSignature, view.WeatherCheckpoint.size());
					// Unowned hand-built views have no publication version to certify their bytes.
					if (view.WeatherCheckpointVersion == 0)
						for (const auto byte : view.WeatherCheckpoint)
							environmentSignature =
								FoldPresentation(environmentSignature, std::to_integer<uint8_t>(byte));
				}

				// Volumetric weather depends on the eye, including cloud-only worlds.
				environmentSignature = FoldCFrame(environmentSignature, view.CameraFrame);
				environmentSignature = FoldPresentationObject(environmentSignature, view.Camera);
			}
			environmentSignature = FoldPresentation(environmentSignature, view.OverrideLighting ? 1u : 0u);
			if (view.OverrideLighting) {
				environmentSignature = FoldWorldLighting(environmentSignature, lighting);
			}
		}

		uint64_t &particles = signatures.Particles;
		const bool particleLayer = !view.Particles.empty() || !view.RibbonRuns.empty() ||
								   view.GpuParticles.has_value() || !view.WeatherParticles.empty();
		if (particleLayer) {
			particles = FoldPresentation(particles, projection);
			particles = FoldPresentation(particles, contentOwners);
			particles = FoldPresentation(particles, view.ParticleWorld);
			particles = FoldPresentation(particles, view.ParticleWorldName.Id());
			// A pool without batches steps on, and draws nothing.
			if (!view.Particles.empty()) {
				particles = FoldPresentation(particles, view.ParticleRevision);
				particles = FoldPresentation(particles, view.ParticleLayoutRevision);
				particles = FoldPresentation(particles, view.ParticleResidentRevision);
			}
			particles = FoldRibbons(particles, view);
			if (view.GpuParticles || !view.WeatherParticles.empty()) {
				particles = FoldPresentation(particles, view.World);
				particles = FoldPresentation(particles, view.WorldName.Id());
				particles = FoldCFrame(particles, view.CameraFrame);
				particles = FoldPresentationObject(particles, view.Camera);
				particles = FoldWorldLighting(particles, lighting);
				particles = FoldPresentation(particles, view.GpuParticles.has_value());
				if (view.GpuParticles) particles = FoldGpuParticleField(particles, *view.GpuParticles);
				particles = FoldPresentation(particles, !view.WeatherParticles.empty());
				for (const auto &packet : view.WeatherParticles)
					particles = FoldGpuParticleField(particles, packet);
			}
		}

		uint64_t &portals = signatures.Portals;
		const bool eyeLayer =
			view.EyeImage != 0 || view.EyeSpatialOverlayImage != 0 || view.EyeImageKey.IsValid() ||
			std::any_of(
				view.EyeTransparentImages.begin(), view.EyeTransparentImages.end(), [](uint64_t image) {
					return image != 0;
				}
			);
		for (const DoorwayPicture &picture : view.DoorwayPictures) {
			portals = FoldPresentation(portals, picture.Mouth);
			portals = FoldPresentation(portals, picture.Revision);
		}
		const bool portalLayer = eyeLayer || !view.Surfaces.empty();
		if (portalLayer) {
			portals = FoldPresentation(portals, contentOwners);
			if (eyeLayer) {
				portals = FoldPresentation(portals, view.EyeImage);
				portals = FoldPresentation(portals, view.EyeSpatialOverlayImage);
				for (const auto image : view.EyeTransparentImages)
					portals = FoldPresentation(portals, image);
				portals = FoldPresentation(portals, view.EyeImageKey.Id());
				portals = FoldPresentation(portals, view.World);
				portals = FoldPresentation(portals, view.WorldName.Id());
				portals = FoldPresentation(portals, view.Slot);
			}
			portals = FoldPresentation(portals, projection);
			portals = FoldPresentation(portals, state.SurfaceBounces);
			portals = FoldPresentation(portals, state.SurfaceLimit);

			portals = FoldPresentation(portals, view.Surfaces.size());
			for (const SurfaceView &surface : view.Surfaces) {
				portals = FoldPresentationObject(portals, surface.Index);
				portals = FoldPresentationObject(portals, surface.Frame);
				portals = FoldPresentationObject(portals, surface.PaneCentre);
				portals = FoldPresentationObject(portals, surface.PaneNormal);
				portals = FoldPresentationObject(portals, surface.PaneFirst);
				portals = FoldPresentationObject(portals, surface.PaneSecond);
				portals = FoldPresentationObject(portals, surface.PaneNear);
				portals = FoldPresentationObject(portals, surface.PaneFar);
				portals = FoldPresentationObject(portals, surface.Projection);
				portals = FoldPresentationObject(portals, surface.Width);
				portals = FoldPresentationObject(portals, surface.Height);
				portals = FoldPresentationObject(portals, surface.ImageOpacity);
				portals = FoldPresentationObject(portals, surface.Effect);
				portals = FoldPresentationObject(portals, surface.TagFilter);
				portals = FoldPresentationObject(portals, surface.FPS);
			}
		}
		return signatures;
	}

	uint64_t ScenePresentationSignature(const View &view, const ScenePresentationState &state) {
		const ScenePresentationSignatures signatures = ScenePresentationSignaturesOf(view, state);
		return FoldPresentation(
			FoldPresentation(signatures.Objects, signatures.Particles),
			FoldPresentation(signatures.Environment, signatures.Portals)
		);
	}

	uint64_t ViewportPresentationSignature(uint32_t width, uint32_t height) {
		return FoldPresentation(FoldPresentation(0, width), height);
	}
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using engine::scene::Bone;
	using engine::scene::Bounds;
	using engine::scene::CharacterLimb;
	using engine::scene::DrawInstance;
	using engine::scene::LocalTransparency;
	using engine::scene::LODAuto;
	using engine::scene::LODCustom;
	using engine::scene::LODSettings;
	using engine::scene::PreviousTransform;
	using engine::scene::Rendered;
	using engine::scene::RenderEffects;
	using engine::scene::Skeleton;
	using engine::scene::SurfaceAppearance;
	using engine::scene::Tags;
	using engine::scene::Transform;
	using engine::scene::Visual;

	// The smallest run of instances worth handing to another worker.
	//
	// **Reasoned by analogy and not measured, which is the whole of what is
	// known about it.** The number it is copied from is
	// `physics::INTEGRATE_GRAIN`, and the analogy is close enough to be worth
	// making: that body carries a whole `core::CFrame` per row through a
	// quaternion product and a normalise, and this one carries two through an
	// `NLerp` - the same shape of arithmetic, the same reciprocal square
	// root, over roughly three times the bytes. `Integrate.hpp` measured its
	// crossover at 8,000 rows when this was set, and 1024 puts this loop's
	// floor at 8192. It has since re-measured at about 4,000 and moved to 512;
	// this loop has not been re-measured.
	//
	// **What it replaces is the default, and the default was certainly
	// wrong.** `Jobs::DEFAULT_GRAIN` is calibrated for three float adds per
	// row; taking it put this loop's floor at 32,768 instances, so a scene of
	// twenty thousand parts ran the whole draw list on one thread - the exact
	// failure `Integrate.hpp` records for the same reason, where the default
	// cost 73.5 us against 27.3 us for a dispatch it declined to make. Being
	// approximately right beats being precisely calibrated for somebody
	// else's body.
	//
	// **1024 rather than the 512 the analogy would also allow**, because a
	// range is not free: `engine.parallel.bench.dispatch` fits the handover at
	// about 6.2 us to wake the pool plus 0.19 us a range. Halving the grain
	// doubles the ranges to buy a floor this loop has no measurement for.
	//
	// **`engine.ecs.bench.iteration` is the suite that would settle it**, over
	// this body rather than over three float adds, laddering either side of
	// 8192. Until that exists this constant is an estimate, and a reading that
	// disagrees with it should win.
	constexpr size_t DRAW_LIST_GRAIN = 1024;

	// The one phase that turns simulation state into something to draw. It
	// reads the simulation and writes only the draw list, which is what
	// "PreRender never mutates simulation state" means in practice.
	void CollectInstances(Store &store) {
		CollectInstances(store, DrawCollectionTime::Interpolated);
	}

	void CollectInstances(Store &store, DrawCollectionTime time) {
		const float alpha = time == DrawCollectionTime::CurrentTick ? 1.0f : store.Time().Alpha;

		auto *drawList = store.ResourceMutable<DrawList>();

		// Split into spans that cost nothing to separate.
		//
		// The counting, the sizing and the arithmetic are three different
		// answers to "why is this system slow" - a cached query that is not
		// as cached as it looks, a vector reallocating every frame, or the
		// interpolation itself. One number covering all three cannot tell
		// them apart.
		//
		// It stops here. Going finer means a scope *inside* the row loop,
		// and a scope costs a clock read and a push - several times what a
		// quaternion multiply costs. That measurement would be mostly of
		// itself.
		size_t matching = 0;
		{
			ENGINE_PROFILE_CAT("count entities", engine::core::ProfileCategory::Simulation);
			matching = PresentationSource::CountWorldDrawables(store);
		}
		const size_t skeletons = store.CountMatching<Skeleton>();
		const size_t bones = skeletons == 0 ? 0 : store.CountMatching<Bone>();
		PresentationSourceDamage sourceChanges;
		{
			ENGINE_PROFILE_CAT("source changes", engine::core::ProfileCategory::Simulation);
			sourceChanges = CollectPresentationSourceDamage(store, *drawList, matching, skeletons, bones);
		}
		if (!sourceChanges.Full) {
			// Rows past the source prefix are last collection's derived rows.
			bool changed = drawList->Instances.size() != drawList->BaseInstanceCount;
			drawList->Instances.resize(drawList->BaseInstanceCount);
			bool whole = true;
			const bool placed = drawList->HasInterpolation || sourceChanges.Pose;
			if (placed) {
				ENGINE_PROFILE_CAT("update draw frames", engine::core::ProfileCategory::Simulation);
				whole = RefreshPresentationSourceRows(
					store, *drawList, alpha, DRAW_LIST_GRAIN, sourceChanges.Pose, changed
				);
			}
			if (whole && !sourceChanges.Rows.empty())
				whole = PatchPresentationSourceRows(store, *drawList, sourceChanges.Rows, alpha, changed);
			if (whole) {
				if (skeletons == 0) {
					drawList->JointFrames.clear();
					drawList->SkinPoses.clear();
					drawList->PosesMove = false;
				} else if (placed || drawList->PosesMove || !sourceChanges.Rows.empty()) {
					CollectSkinPalettes(store, *drawList, alpha, true);
					changed = true;
				}
				engine::core::Metrics::Count(
					"render.instances", static_cast<double>(drawList->Instances.size())
				);
				{
					ENGINE_PROFILE_CAT("reuse draw list.derived", engine::core::ProfileCategory::Simulation);
					changed = AppendPresentationDerivedRows(store, *drawList) || changed;
				}
				if (!ClearAbsentCaptureLabels(store, *drawList, changed)) {
					ENGINE_PROFILE_CAT("reuse draw list.labels", engine::core::ProfileCategory::Simulation);
					changed = AssignCaptureLabels(store, *drawList) || changed;
				}
				if (changed) drawList->RowsRevision = NextDrawRowsRevision();
				return;
			}
			// A row appeared or went, many were written, or a source query changed
			// shape without a matching component epoch: every row is built again.
		}

		{
			// Sized once, then written by index. The vector is not cleared
			// first, so on a steady scene this is a no-op: the buffer is the
			// size it already was, and no element is value-initialised only
			// to be overwritten a moment later. A reading above zero here
			// means the scene changed size or the capacity is being lost.
			//
			// The count is a floor rather than a contract - it comes from a
			// different query than the one EachBatch walks, and this system
			// does not get to assume the two agree. The batches decide the
			// real size, and the shrink below settles it.
			ENGINE_PROFILE_CAT("size draw list", engine::core::ProfileCategory::Simulation);
			drawList->Instances.resize(matching);
		}

		size_t written = 0;
		std::atomic_bool hasFullyTransparent = false;
		std::atomic_bool hasInterpolation = false;
		{
			// Parallel, and this is the loop that earns it. The arithmetic
			// stopped being the cost once the interpolation lost its
			// transcendentals; what is left is a hundred and fifty bytes of
			// traffic per entity, over half of it the instance being written.
			// A memory-bound loop is the case where more threads means more
			// loads in flight, so it is the one that crosses over soonest.
			//
			// **Which is why it passes `DRAW_LIST_GRAIN` and stopped taking
			// the default.** This paragraph and a dispatch floor of 32,768
			// instances contradicted each other for as long as both were
			// here, and the floor was the one winning.
			//
			// Each slice is told where its rows land in the output, so the
			// workers never touch the same bytes and the array comes out in
			// the same order every frame. No atomic, no locking, no
			// frame-to-frame reshuffling of the draw list.
			ENGINE_PROFILE_CAT("interpolate", engine::core::ProfileCategory::Simulation);

			// Taken once, outside. A worker cannot grow the vector - that is
			// a reallocation under every other worker's feet - so the buffer
			// is sized before the loop starts and the body writes into it.
			DrawInstance *const out = drawList->Instances.data();
			const size_t capacity = drawList->Instances.size();

			// **`Rendered` is in the signature and nothing reads it**, which
			// is the point of a tag: it is a term in the query, so the
			// archetype walk never reaches a row that has not been marked as
			// a visible descendant of `Workspace`. A branch here could not
			// have done the same job - this loop writes `out[first + row]`
			// so that no two workers touch the same bytes, and skipping a
			// row would leave a hole in the draw list and make `written` a
			// lie. `scene/Visibility.hpp` has the whole argument.
			// **`SurfaceAppearance` and `Tags` are columns rather than an
			// optional join**, which is the whole reason both live on
			// `BasePart` rather than on `MeshPart`. A batched parallel walk
			// is handed fixed columns; a component that only some rows had
			// could not be read here without splitting the query.
			// **One writer, two walks.** A limb has to carry the rig it
			// belongs to - see `DrawInstance::Rig`, which is what lets a
			// portal cut a character in one piece instead of a dozen times -
			// and `CharacterLimb` is on some drawable rows and not others.
			// A batched parallel walk has no optional join, so the query is
			// split on the component instead
			// and each half is a walk with a required column list. Every
			// other field is written by the same function in both.
			const auto write = [out, capacity, alpha, &hasFullyTransparent, &hasInterpolation](
								   size_t base,
								   size_t first,
								   size_t rows,
								   const Entity *entities,
								   const Transform *transforms,
								   const PreviousTransform *previous,
								   const Bounds *bounds,
								   const Visual *visuals,
								   const SurfaceAppearance *appearances,
								   const Tags *tags,
								   const LocalTransparency *locals,
								   const CharacterLimb *limbs
							   ) {
				// The count came from a different query than the one being
				// walked. They agree, and this is what happens if they ever
				// stop: instances go missing and the number on the panel
				// drops, rather than a worker writing past the end of the
				// buffer.
				const size_t at = base + first;
				if (at >= capacity) {
					return;
				}
				rows = std::min(rows, capacity - at);
				bool foundFullyTransparent = false;
				bool foundInterpolation = false;

				for (size_t row = 0; row < rows; row++) {
					foundInterpolation |= !SamePresentedFrame(previous[row].Frame, transforms[row].Frame);
					// Interpolated, not the tick position. At 300 fps
					// against a 60 Hz tick, drawing tick positions shows
					// each one five times and then jumps - which reads as
					// a frame-rate problem rather than as a tick-rate one.
					//
					// NLerp, not Lerp. The endpoints are one simulation
					// tick apart - a few degrees at most - and over an arc
					// that short the two agree to well inside a pixel.
					// Lerp's constant angular speed costs an acos and
					// three sin calls per entity, which on this loop was
					// the single most expensive thing in the frame.
					//
					// A `CFrame` and a half-extent, not a matrix: this is
					// what the world knows, and `render` is what turns it
					// into something a GPU binds.
					//
					out[at + row] = PresentationSource::MakeDrawInstance(
						PresentedFrame(previous[row].Frame, transforms[row].Frame, alpha),
						bounds[row],
						visuals[row],
						&appearances[row],
						&tags[row],
						entities[row],
						&locals[row],
						limbs == nullptr ? nullptr : &limbs[row]
					);
					foundFullyTransparent |= out[at + row].Transparency >= 1.0f;
				}
				if (foundFullyTransparent) {
					hasFullyTransparent.store(true, std::memory_order_relaxed);
				}
				if (foundInterpolation) {
					hasInterpolation.store(true, std::memory_order_relaxed);
				}
			};

			const size_t loose = PresentationSource::QueryWorldDrawables(store)
									 .Without<CharacterLimb>()
									 .EachBatchEntitiesParallel(
										 [&write](
											 size_t first,
											 size_t rows,
											 const Entity *entities,
											 const Transform *transforms,
											 const PreviousTransform *previous,
											 const Bounds *bounds,
											 const Visual *visuals,
											 const SurfaceAppearance *appearances,
											 const Tags *tags,
											 const LocalTransparency *locals
										 ) {
											 write(
												 0,
												 first,
												 rows,
												 entities,
												 transforms,
												 previous,
												 bounds,
												 visuals,
												 appearances,
												 tags,
												 locals,
												 nullptr
											 );
										 },
										 DRAW_LIST_GRAIN
									 );

			// After the loose rows, so the two halves cannot overlap. Their
			// order relative to each other is not a promise anything reads -
			// `EachBatch` already says a batch boundary is not a unit
			// anybody declared - and within each half it is as deterministic
			// as it was.
			const size_t rigged =
				PresentationSource::QueryRiggedWorldDrawables(store).EachBatchEntitiesParallel(
					[&write, loose](
						size_t first,
						size_t rows,
						const Entity *entities,
						const Transform *transforms,
						const PreviousTransform *previous,
						const Bounds *bounds,
						const Visual *visuals,
						const SurfaceAppearance *appearances,
						const Tags *tags,
						const LocalTransparency *locals,
						const CharacterLimb *limbs
					) {
						write(
							loose,
							first,
							rows,
							entities,
							transforms,
							previous,
							bounds,
							visuals,
							appearances,
							tags,
							locals,
							limbs
						);
					},
					DRAW_LIST_GRAIN
				);

			written = loose + rigged;
		}
		drawList->HasInterpolation = hasInterpolation.load(std::memory_order_relaxed);
		drawList->RowsMade += written;

		{
			ENGINE_PROFILE_CAT("publish draw list", engine::core::ProfileCategory::Simulation);

			// Whatever the count said, this is how many there are. Shrinking
			// a vector writes nothing and keeps the capacity, so the frame
			// after an entity is destroyed still does not allocate.
			drawList->Instances.resize(std::min(written, drawList->Instances.size()));
			FinalizePresentationSourceRows(
				store, *drawList, hasFullyTransparent.load(std::memory_order_relaxed)
			);

			engine::core::Metrics::Count("render.instances", static_cast<double>(drawList->Instances.size()));
		}

		// Every row above was assigned from a fresh `DrawInstance`, whose skin run
		// is empty. Avoid an entity lookup per drawable in worlds with no rigs.
		if (skeletons == 0) {
			drawList->JointFrames.clear();
			drawList->SkinPoses.clear();
			drawList->PosesMove = false;
		} else {
			CollectSkinPalettes(store, *drawList, alpha);
		}
		drawList->BaseInstanceCount = drawList->Instances.size();
		drawList->RowsRevision = NextDrawRowsRevision();

		// Diagnostic face markers are appended only by callers explicitly
		// requesting inspection geometry.
		(void)AppendPresentationDerivedRows(store, *drawList);
		bool labelsChanged = false;
		if (ClearAbsentCaptureLabels(store, *drawList, labelsChanged)) return;
		(void)AssignCaptureLabels(store, *drawList);
	}

	void ParticleFrame::Detach() {
		if (Detached) {
			return;
		}
		Blocks.clear();
		SpawnStates.clear();
		RuntimeStates.clear();
		Blocks.reserve(Batches.size());
		SpawnStates.reserve(Batches.size());
		RuntimeStates.reserve(Batches.size());
		for (const ParticleBatch &batch : Batches) {
			if (batch.Block != nullptr && batch.Spawn != nullptr && batch.Runtime != nullptr) {
				Blocks.push_back(*batch.Block);
				SpawnStates.push_back(*batch.Spawn);
				RuntimeStates.push_back(*batch.Runtime);
			}
		}

		// Reserve before repointing so no later growth invalidates an earlier
		// batch pointer.
		size_t at = 0;
		for (ParticleBatch &batch : Batches) {
			if (batch.Block != nullptr && batch.Spawn != nullptr && batch.Runtime != nullptr) {
				batch.Block = Blocks.data() + at;
				batch.Spawn = SpawnStates.data() + at;
				batch.Runtime = RuntimeStates.data() + at;
				at++;
			}
		}
		Detached = true;
	}

	void ParticleFrame::Clear() {
		Batches.clear();
		Blocks.clear();
		SpawnStates.clear();
		RuntimeStates.clear();
		Births.clear();
		Pool = 0;
		BlockCount = 0;
		SourceWorld = {};
		SourceRevision = 0;
		SourceLayoutRevision = 0;
		SourceResidentRevision = 0;
		SourceSelectionRevision = 0;
		SourceSelection = {};
		Detached = false;
	}

	size_t
	CollectParticleBatches(ecs::Store &store, ParticleFrame &frame, const ParticleBatchSelection &selection) {
		ENGINE_PROFILE_CAT("collect particle batches", core::ProfileCategory::Particles);
		auto *system = store.ResourceMutable<effects::ParticleSystem>();
		const core::Name sourceWorld(store.Name());
		const uint64_t sourceRevision = system == nullptr ? 0 : system->PresentationRevision;
		const uint64_t sourceLayoutRevision = system == nullptr ? 0 : system->LayoutRevision;
		const uint64_t sourceResidentRevision = system == nullptr ? 0 : system->ResidentRevision;
		const world::WorldOrigin origin = world::WorldOriginOf(store);
		const bool moved = world::MoveBetween(frame.Origin, origin) != core::Vector3{};
		frame.Origin = origin;
		if (!moved && frame.SourceWorld == sourceWorld && frame.SourceRevision == sourceRevision &&
			frame.SourceLayoutRevision == sourceLayoutRevision &&
			frame.SourceResidentRevision == sourceResidentRevision &&
			frame.SourceSelection == selection.Name && frame.SourceSelectionRevision == selection.Revision) {
			ENGINE_PROFILE_CAT("collect effects.reuse", core::ProfileCategory::Particles);
			return frame.Batches.size();
		}

		bool rebuildLayout =
			frame.SourceWorld != sourceWorld || frame.SourceLayoutRevision != sourceLayoutRevision ||
			frame.SourceSelection != selection.Name || frame.SourceSelectionRevision != selection.Revision;
		if (!rebuildLayout && frame.Detached &&
			(frame.Blocks.size() != frame.Batches.size() ||
			 frame.SpawnStates.size() != frame.Batches.size() ||
			 frame.RuntimeStates.size() != frame.Batches.size())) {
			// A malformed detached frame cannot safely be refreshed in place. Treat
			// it as a cold snapshot rather than leaving one batch pointing outside
			// the copied block array.
			rebuildLayout = true;
		}

		if (rebuildLayout) {
			frame.Clear();
			frame.LayoutRevision++;
		}
		frame.SourceWorld = sourceWorld;
		frame.SourceRevision = sourceRevision;
		frame.SourceLayoutRevision = sourceLayoutRevision;
		frame.SourceSelection = selection.Name;
		frame.SourceSelectionRevision = selection.Revision;
		const bool refreshResident = rebuildLayout || frame.SourceResidentRevision != sourceResidentRevision;
		frame.SourceResidentRevision = sourceResidentRevision;
		frame.Revision++;
		if (refreshResident) {
			frame.ResidentRevision++;
		}

		if (system == nullptr || system->Blocks.empty()) {
			return 0;
		}
		frame.Pool = system->Capacity;
		frame.BlockCount = static_cast<uint32_t>(system->Blocks.size());
		frame.Births.assign(system->Births.begin(), system->Births.end());

		if (!rebuildLayout && refreshResident) {
			ENGINE_PROFILE_CAT("collect effects.resident", core::ProfileCategory::Particles);
			for (size_t at = 0; at < frame.Batches.size(); at++) {
				ParticleBatch &batch = frame.Batches[at];
				assert(batch.Index < system->Blocks.size());
				if (frame.Detached) {
					frame.Blocks[at] = system->Blocks[batch.Index];
					frame.SpawnStates[at] = system->SpawnStates[batch.Index];
					frame.RuntimeStates[at] = system->RuntimeStates[batch.Index];
					batch.Block = frame.Blocks.data() + at;
					batch.Spawn = frame.SpawnStates.data() + at;
					batch.Runtime = frame.RuntimeStates.data() + at;
				} else {
					batch.Block = system->Blocks.data() + batch.Index;
					batch.Spawn = system->SpawnStates.data() + batch.Index;
					batch.Runtime = system->RuntimeStates.data() + batch.Index;
				}
			}
		}
		if (!rebuildLayout) {
			return frame.Batches.size();
		}

		// Walk the emitter column because it owns presentation properties. The
		// block only owns resident simulation state. This walk is a layout rebuild,
		// not a simulation-revision cost: unchanged emitters retain this ordered
		// metadata while changed block values refresh around it. The emitter
		// fields copied below are the ones `BatchKeyOf` in `ParticleSystem.cpp` folds; keep the
		// two lists the same.
		ENGINE_PROFILE_CAT("collect effects.layout", core::ProfileCategory::Particles);
		store.Each<const effects::ParticleEmitter, const effects::EmitterSlot>(
			[&](ecs::Entity entity,
				const effects::ParticleEmitter &emitter,
				const effects::EmitterSlot &slot) {
				if (selection.Includes != nullptr && !selection.Includes(store, entity, emitter)) {
					return;
				}
				if (slot.Index == effects::NO_SLOT || slot.Index >= system->Blocks.size()) {
					return;
				}

				const effects::EmitterBlock &block = system->Blocks[slot.Index];
				if (block.Capacity == 0) {
					return;
				}

				ParticleBatch batch;
				batch.Block = &block;
				batch.Spawn = &system->SpawnStates[slot.Index];
				batch.Runtime = &system->RuntimeStates[slot.Index];
				batch.Index = slot.Index;
				batch.Texture = emitter.Texture;
				batch.SourceWorld = sourceWorld;
				batch.FlipbookSide = static_cast<float>(effects::FlipbookSide(emitter.Flipbook));
				batch.ZOffset = emitter.ZOffset;
				batch.LightEmission = emitter.LightEmission;
				batch.LightInfluence = emitter.LightInfluence;
				batch.Additive = emitter.Additive;
				batch.Orientation = emitter.Orientation;
				batch.SoftParticles = emitter.SoftParticles;
				batch.DepthFade = emitter.DepthFade;
				batch.HaloSize = emitter.HaloSize;
				batch.HaloStrength = emitter.HaloStrength;
				batch.Effect = scene::ContentEffectOf(store, entity);
				batch.Shader = scene::ContentShaderOf(store, entity);
				if (const auto *mesh = store.Get<effects::ParticleMesh>(entity);
					mesh && mesh->Mesh.IsValid()) {
					batch.Mesh = *mesh;
					batch.Glow = emitter.LightEmission * emitter.Brightness;
				}
				frame.Batches.push_back(batch);
			}
		);

		return frame.Batches.size();
	}

	namespace {
		// Keeps the part a light sits inside from shadowing it, and takes the light to be as
		// big as that part.
		void HouseLight(const ecs::Store &store, ecs::Entity parent, SceneLight &light) {
			if (store.Has<scene::Attachment>(parent)) parent = store.ParentOf(parent);
			const auto *bounds = store.Get<scene::Bounds>(parent);
			core::CFrame placed;
			if (bounds == nullptr || !scene::DrawnCarrier(store, parent, placed)) return;
			const core::Vector3 &half = bounds->HalfExtent;
			const core::Vector3 local = placed.PointToObjectSpace(light.Position);
			if (std::abs(local.X) > half.X || std::abs(local.Y) > half.Y || std::abs(local.Z) > half.Z)
				return;
			light.ShadowNear = std::min(half.Magnitude() + 0.05f, std::max(light.Range * 0.5f, 0.05f));
			light.Housing = placed.Position;
			light.HousingReach = std::max(0.01f, 0.5f * std::min({half.X, half.Y, half.Z}));
			// The ball that looks as big as the box does on average, seen from all sides. A part
			// over a metre across is a wall or a room with a lamp in it.
			const float faces = half.X * half.Y + half.Y * half.Z + half.Z * half.X;
			light.Radius =
				std::clamp(std::sqrt(faces * (2.0f / std::numbers::pi_v<float>)), light.Radius, 0.5f);
		}
	}

	bool WantsLightReceivers(ecs::Store &store) {
		const auto *effects = store.Resource<effects::EffectRuns>();
		const size_t flashes = effects != nullptr ? effects->Flashes.size() : 0;
		if (flashes + store.CountMatching<const scene::Light>() +
				store.CountMatching<const scene::LightEmitter>() <=
			MAX_SCENE_LIGHTS)
			return false;
		// A world can hold hundreds of lamps with a few of them lit. Never less than
		// `CollectLights` finds: that also drops the ones with no place.
		size_t lit = flashes;
		store.Query<const scene::Light>().Without<scene::OutsideWorld>().Each([&](ecs::Entity entity,
																				  const scene::Light &bulb) {
			if (bulb.Brightness > 0.0f && bulb.Range > 0.0f &&
				(bulb.Enabled || effects::EffectLevel(effects, entity) > 0.0f))
				lit++;
		});
		store.Query<const scene::LightEmitter>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity, const scene::LightEmitter &emitter) { lit += emitter.Enabled ? 1 : 0; }
		);
		return lit > MAX_SCENE_LIGHTS;
	}

	std::span<const core::AABB> LightReceivers::Collect(
		ecs::Store &store,
		std::span<const scene::DrawInstance> instances,
		const graph::Frustum &frustum,
		uint64_t revision,
		const graph::SmallestSeen &smallest
	) {
		Boxes.clear();
		Answers = false;
		if (instances.empty() || !WantsLightReceivers(store)) return {};
		Seen = frustum;
		Smallest = smallest;
		const bool stands = revision != 0 && revision == Promise && instances.data() == Rows.data() &&
							instances.size() == Rows.size();
		if (stands && Stood == STANDS) {
			Answers = true;
			return {};
		}
		core::AABB all;
		Bounds.CullAndBound(instances, frustum, Visible, all, revision, smallest);
		const std::span<const core::AABB> kept = Bounds.Boxes();
		Rows = instances;
		Promise = revision;
		Stood = stands ? Stood + 1 : 0;
		if (Stood == STANDS) {
			ENGINE_PROFILE_CAT("light receivers.tree", core::ProfileCategory::Render);
			Bounds.GatherSkinned(Skinned);
			Tree.Build(kept, std::numeric_limits<size_t>::max(), Skinned);
		}
		Boxes.reserve(Visible.size());
		for (const uint32_t index : Visible)
			Boxes.push_back(kept[index]);
		return Boxes;
	}

	size_t CollectLights(
		ecs::Store &store,
		const core::Vector3 &eye,
		std::span<const core::AABB> receivers,
		std::vector<SceneLight> &lights,
		std::vector<SceneLight> *rest,
		const LightReceivers *kept
	) {
		lights.clear();
		if (rest != nullptr) rest->clear();
		// What only a light that is kept has to be asked, one for each of `lights`. The order
		// does not depend on it, and a hall has far more lamps than are kept.
		struct Origin {
			// Whose factory id the light carries, or null.
			ecs::Entity Named;
			// The part that may house it, or null.
			ecs::Entity House;
		};
		static thread_local std::vector<Origin> origins;
		origins.clear();

		// What a light is in this picture.
		struct Found {
			SceneLight Light;
			Origin From;
			bool Lit = false;
		};
		// @param level How far on an effect holds it, over its own `Enabled`.
		// @param place Where it stands instead of at its parent, or null.
		// @param scale How many times as far it reaches, as `EffectRuns::Flash::Scale` has it.
		const auto find = [&store = std::as_const(store)](
							  ecs::Entity entity,
							  const scene::Light &authored,
							  float level,
							  const core::Vector3 *place,
							  float scale
						  ) {
			Found found;
			scene::Light bulb = authored;
			if (level > 0.0f && (place != nullptr || !bulb.Enabled)) {
				bulb.Enabled = true;
				bulb.Brightness *= level * scale * scale;
				bulb.Range *= scale;
			}
			scene::ResolvedLocalLight source;
			if (scene::ResolveLocalLight(store, entity, bulb, source, scene::LightPlace::AsDrawn) !=
				scene::LocalLightRejection::None)
				return found;
			SceneLight &light = found.Light;
			light.Position = place != nullptr ? *place : source.Position;
			light.Range = source.Range;
			light.Colour = source.Colour;
			light.Direction = source.Direction;
			light.ConeCosine = source.ConeCosine;
			light.Shadows = bulb.Shadows;
			found.From = {entity, place != nullptr ? ecs::NULL_ENTITY : store.ParentOf(entity)};
			found.Lit = true;
			return found;
		};
		const auto add = [&](const Found &found) {
			if (!found.Lit) return;
			lights.push_back(found.Light);
			origins.push_back(found.From);
		};
		const auto *effects = store.Resource<effects::EffectRuns>();
		static thread_local std::vector<std::pair<ecs::Entity, const scene::Light *>> bulbs;
		static thread_local std::vector<Found> found;
		bulbs.clear();
		store.Each<const scene::Light>([&](ecs::Entity entity, const scene::Light &bulb) {
			bulbs.emplace_back(entity, &bulb);
		});
		found.resize(bulbs.size());
		// A few lookups each, and an imported place has thousands.
		constexpr size_t LIGHT_GRAIN = 128, LIGHT_FLOOR = 512;
		{
			ENGINE_PROFILE_CAT("lights.find", core::ProfileCategory::Render);
			parallel::Jobs::For(
				bulbs.size(),
				LIGHT_GRAIN,
				[&find, effects, asked = bulbs.data(), out = found.data()](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++) {
						const auto &[entity, bulb] = asked[at];
						out[at] = find(entity, *bulb, effects::EffectLevel(effects, entity), nullptr, 1.0f);
					}
				},
				LIGHT_FLOOR
			);
		}
		std::ranges::for_each(found, add);
		if (effects != nullptr)
			for (const effects::EffectRuns::Flash &flash : effects->Flashes)
				if (const scene::Light *bulb = store.Get<scene::Light>(flash.Light); bulb != nullptr)
					add(find(flash.Light, *bulb, effects::FlashLevel(flash), &flash.Position, flash.Scale));

		// A light field is also a real point light at its centre, so it lights
		// fog, clouds, particles and surfaces and casts shadows.
		store.Each<const scene::LightEmitter>([&](ecs::Entity entity, const scene::LightEmitter &emitter) {
			scene::ShaderLensState field;
			if (!scene::ResolveLightEmitter(store, entity, emitter, field)) return;
			SceneLight light;
			light.Position = field.Frame.Position;
			light.Range = field.Radius;
			light.Colour = core::Color3{
				field.Colour.R * field.Strength,
				field.Colour.G * field.Strength,
				field.Colour.B * field.Strength
			};
			light.Shadows = true;
			lights.push_back(light);
			origins.push_back({ecs::NULL_ENTITY, store.ParentOf(entity)});
		});

		if (lights.size() > MAX_SCENE_LIGHTS) {
			static thread_local std::vector<LightInfluence> influences;
			static thread_local std::vector<size_t> order;
			static thread_local std::vector<SceneLight> selected;
			static thread_local std::vector<Origin> selectedOrigins;
			// The ones chosen last, of whichever picture that was.
			static thread_local std::vector<size_t> chosen;
			MeasureInfluences(lights, eye, receivers, kept, chosen, influences);
			order.resize(lights.size());
			std::iota(order.begin(), order.end(), size_t{0});
			// Equal ones keep the order they were found in.
			std::partial_sort(
				order.begin(), order.begin() + MAX_SCENE_LIGHTS, order.end(), [](size_t left, size_t right) {
					if (LightInfluenceBefore(influences[left], influences[right])) return true;
					if (LightInfluenceBefore(influences[right], influences[left])) return false;
					return left < right;
				}
			);
			chosen.assign(order.begin(), order.begin() + MAX_SCENE_LIGHTS);
			selected.clear();
			selectedOrigins.clear();
			for (const size_t index : std::span(order).first(MAX_SCENE_LIGHTS)) {
				selected.push_back(lights[index]);
				selectedOrigins.push_back(origins[index]);
			}
			if (rest != nullptr)
				for (const size_t index : std::span(order).subspan(MAX_SCENE_LIGHTS))
					rest->push_back(lights[index]);
			lights.assign(selected.begin(), selected.end());
			origins.assign(selectedOrigins.begin(), selectedOrigins.end());
		}

		static const core::Name DATA_FACTORY_ID("DataFactoryId");
		for (size_t index = 0; index < lights.size(); index++) {
			const auto [named, house] = origins[index];
			ecs::AttributeValue identifier;
			if (named != ecs::NULL_ENTITY && ecs::GetAttribute(store, named, DATA_FACTORY_ID, identifier) &&
				identifier.Type == ecs::PropertyType::String)
				lights[index].DataFactoryId = core::Name(identifier.String);
			if (house != ecs::NULL_ENTITY) HouseLight(store, house, lights[index]);
		}

		return lights.size();
	}

	core::Name WorldPipelineKey(core::Name profile, uint64_t world) {
		if (!profile.IsValid()) return {};
		return core::Name(std::format("{}#{}", profile.Text(), world));
	}

	core::Name InnerPipelineKey(core::Name outer, graph::RecursionSource source, core::Name frame) {
		if (!frame.IsValid()) return {};
		const std::string_view key = outer.Text();
		const size_t world = key.rfind('#');
		return core::Name(
			std::format(
				"{}/{}{}",
				frame.Text(),
				graph::Describe(source),
				world == std::string_view::npos ? std::string_view{} : key.substr(world)
			)
		);
	}

	// Installs the frames `outer` names for its inner views and adds the keys that
	// are in use to `keeps`.
	static void InstallInnerPipelines(
		const graph::PipelineSet &profiles,
		Renderer &renderer,
		core::Name outer,
		std::vector<core::Name> &keeps
	) {
		const graph::FrameRecursion recursion = renderer.RecursionOf(outer);
		for (size_t index = 0; index < recursion.size(); ++index) {
			const auto source = static_cast<graph::RecursionSource>(index);
			const core::Name frame = recursion[index].Graph;
			if (!frame.IsValid()) continue;
			const core::Name key = InnerPipelineKey(outer, source, frame);
			const graph::PipelineDocument *document = graph::FindFrame(profiles, frame);
			const bool usable = document != nullptr;
			// A refused update leaves the last working one in.
			if (usable) keeps.push_back(key);
			std::string reason;
			if (!usable) {
				reason =
					profiles.Find(frame) == nullptr ? "there is no frame of that name" : "it is a subgraph";
			} else if (source == graph::RecursionSource::Doorway) {
				if (const auto picture = DoorwayDocument(*document, &profiles, reason);
					picture && !renderer.SetPipelineDocument(key, *picture))
					reason = "the renderer refused it";
			} else if (!renderer.SetPipelineDocument(key, *document, &profiles)) {
				reason = "the renderer refused it";
			}
			if (!reason.empty())
				ENGINE_WARN(
					"pipeline '{}': {} views cannot draw with '{}': {}",
					outer.Text(),
					graph::Describe(source),
					frame.Text(),
					reason
				);
		}
	}

	core::Name InstallWorldPipeline(
		const graph::PipelineSet &profiles, Renderer &renderer, uint64_t world, core::Name selected
	) {
		graph::RegisterRenderNodeKinds();
		DefaultPipelineTier tier = DefaultPipelineTier::A;
		PipelineTierDecision decision;
		if (renderer.Backend().Device != nullptr) {
			decision = ChooseDefaultPipeline(renderer.Capabilities());
			tier = decision.Tier;
			for (const PipelineTierRejection &rejected : decision.Fallthrough) {
				ENGINE_INFO(
					"{} default skipped: {}{}{}",
					Describe(rejected.Tier),
					Describe(rejected.Cause.Status),
					rejected.Cause.Status == CapabilityStatus::MissingFormat ? ": " : "",
					rejected.Cause.Status == CapabilityStatus::MissingFormat
						? graph::Describe(rejected.Cause.Format)
						: ""
				);
			}
		}
		const auto defaultDocument = [tier] {
			switch (tier) {
			case DefaultPipelineTier::A:
				return graph::DefaultPbrDocument();
			case DefaultPipelineTier::B:
				return graph::DefaultPbrTierBDocument();
			case DefaultPipelineTier::C:
				return graph::DefaultForwardTierCDocument();
			case DefaultPipelineTier::Unavailable:
				return graph::PipelineDocument{};
			}
			return graph::PipelineDocument{};
		};

		// What this world draws with now goes only once something takes its place.
		const std::vector<core::Name> installed = renderer.Pipelines();
		const std::string suffix = "#" + std::to_string(world);
		const auto replaceWith = [&](core::Name kept) {
			std::vector<core::Name> keeps{kept};
			if (kept.IsValid()) InstallInnerPipelines(profiles, renderer, kept, keeps);
			for (const core::Name key : installed)
				if (std::find(keeps.begin(), keeps.end(), key) == keeps.end() && key.Text().ends_with(suffix))
					(void)renderer.RemovePipeline(key);
			return kept;
		};

		graph::PipelineSet defaults;
		const graph::PipelineSet *available = &profiles;
		if (profiles.Count() == 0) {
			defaults.Set(core::Name("Default PBR"), defaultDocument());
			available = &defaults;
		}

		std::vector<core::Name> candidates;
		const auto addCandidate = [&](core::Name name) {
			// `Default PBR` is what this device can draw, chosen last, unless the set has
			// its own.
			const bool known = name != core::Name("Default PBR") || available->Find(name) != nullptr;
			if (known && graph::FindFrame(*available, name) != nullptr &&
				std::find(candidates.begin(), candidates.end(), name) == candidates.end()) {
				candidates.push_back(name);
			}
		};
		addCandidate(selected);
		addCandidate(core::Name("Default PBR"));
		for (const core::Name name : available->Names()) {
			addCandidate(name);
		}
		// `Default PBR` is every world's setting until somebody picks another.
		if (selected.IsValid() && selected != core::Name("Default PBR") &&
			graph::FindFrame(*available, selected) == nullptr)
			ENGINE_WARN(
				"no rendering profile is called '{}', in the game or in the engine; world {} is drawn with "
				"'{}'",
				selected.Text(),
				world,
				candidates.empty() ? "Default PBR" : candidates.front().Text()
			);

		for (const core::Name name : candidates) {
			const graph::PipelineDocument *document = graph::FindFrame(*available, name);
			assert(document != nullptr);

			const core::Name key = WorldPipelineKey(name, world);
			if (renderer.SetPipelineDocument(key, *document, available)) return replaceWith(key);
			// An update that cannot run leaves the last working frame of that profile.
			if (std::find(installed.begin(), installed.end(), key) != installed.end()) {
				ENGINE_WARN(
					"pipeline '{}': the update was refused, so the last working frame stays", name.Text()
				);
				return replaceWith(key);
			}
		}

		if (profiles.Count() > 0 && tier != DefaultPipelineTier::Unavailable) {
			const graph::PipelineDocument fallback = defaultDocument();
			const core::Name key = WorldPipelineKey(core::Name("Default PBR"), world);
			if (renderer.SetPipelineDocument(key, fallback)) return replaceWith(key);
		}
		return replaceWith({});
	}

	// What each component is for, shown on hover in Studio. Hidden rows are
	// bookkeeping the Components panel leaves out unless asked.
	constexpr ecs::ComponentDoc RENDER_COMPONENT_DOCS[] = {
		{"client.DrawList",
		 "Per-world singleton draw list a presentation host reads: the instances, joint frames and revisions "
		 "`PreRender` rebuilds every frame.",
		 true},
		{"render.AnimationCatalogue",
		 "Per-world singleton of clip data indexed for animation playback, rebuilt rather than saved.",
		 true},
	};

	void RegisterPresentationComponents() {
		ecs::Components::Document(RENDER_COMPONENT_DOCS);

		// Preserve the stable name written by earlier saves even though ownership
		// has moved from the client library into the render module.
		ecs::Components::Register<DrawList>(
			"client.DrawList",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *lists = static_cast<DrawList *>(destination);
				for (size_t index = 0; index < count; index++) {
					lists[index].Instances.clear();
					lists[index].JointFrames.clear();
					lists[index].BaseInstanceCount = 0;
					lists[index].Revisions = {};
					lists[index].SourceEntityCount = 0;
					lists[index].SkeletonCount = 0;
					lists[index].BoneCount = 0;
					lists[index].SourcesReady = false;
					lists[index].DrawableSourcesReady = false;
					lists[index].DrawableSourceIds.clear();
					lists[index].DrawableSourceOrder.clear();
					lists[index].SourceMoves.clear();
					lists[index].HasInterpolation = false;
					lists[index].PosesMove = false;
					lists[index].SkinPoses.clear();
					lists[index].SkinnedRows.clear();
				}
			}
		);
		ecs::Components::Register<AnimationCatalogue>(
			"render.AnimationCatalogue",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *catalogues = static_cast<AnimationCatalogue *>(destination);
				for (size_t index = 0; index < count; index++) {
					catalogues[index].Clips.clear();
					catalogues[index].Buffers.clear();
					catalogues[index].Masks.clear();
					catalogues[index].Inertial.clear();
				}
			}
		);
	}
	namespace {
		// A collected surface view's sort key (its camera's entity id) and its
		// place in the collected list. The views themselves are several
		// kilobytes, so they are ordered through these rather than moved.
		using OrderedView = std::pair<uint32_t, uint32_t>;
		std::vector<OrderedView> &OrderedSurfaceViews() {
			static thread_local std::vector<OrderedView> ordered;
			return ordered;
		}

		// A camera entity id and the position of the first record naming it,
		// sorted so the first record for a camera is found by binary search.
		using CameraRecord = std::pair<uint64_t, uint32_t>;

		void IndexByCamera(std::vector<CameraRecord> &index) {
			std::sort(index.begin(), index.end());
		}

		// The position of the first record naming `camera`, or UINT32_MAX.
		uint32_t FirstForCamera(const std::vector<CameraRecord> &index, uint64_t camera) {
			const auto found = std::lower_bound(index.begin(), index.end(), CameraRecord{camera, 0u});
			return found != index.end() && found->first == camera ? found->second : UINT32_MAX;
		}
	}
	void ApplySurfaceSlots(
		std::span<scene::DrawInstance> instances, std::span<const scene::SurfaceSlot> slots, core::Name world
	) {
		if (slots.empty()) return;
		static thread_local std::vector<scene::SurfaceSlot> parts;
		parts.assign(slots.begin(), slots.end());
		// Multiple cameras on one part follow AimSurfaceCameras' last-camera
		// ownership. The highest camera retains that decision without a sort allocation.
		std::sort(parts.begin(), parts.end(), [](const auto &left, const auto &right) {
			return left.Part.Id == right.Part.Id ? left.Camera.Id < right.Camera.Id
												 : left.Part.Id < right.Part.Id;
		});
		for (auto &instance : instances) {
			if (instance.SourceWorld.IsValid() && instance.SourceWorld != world) {
				continue;
			}
			const auto found = std::upper_bound(
				parts.begin(), parts.end(), instance.Source, [](uint64_t source, const auto &part) {
					return source < part.Part.Id;
				}
			);
			if (found != parts.begin() && (found - 1)->Part.Id == instance.Source) {
				instance.Surface = (found - 1)->Index;
			}
		}
	}

	size_t CollectSurfaceViews(
		ecs::Store &store,
		std::vector<SurfaceView> &views,
		const View *viewer,
		std::span<const scene::SurfaceSlot> slots
	) {
		views.clear();
		OrderedSurfaceViews().clear();
		static thread_local std::vector<scene::SurfaceSlot> requestSlots;
		if (viewer != nullptr && slots.empty()) {
			scene::GatherSurfaceSlots(store, requestSlots);
			slots = requestSlots;
		}

		// **The panes, measured once for the whole walk.** A mirror's camera is a
		// function of its pane and whoever is looking at it, so the renderer needs
		// the rectangle in order to place that camera for a viewer deeper than the
		// eye - see `render::SurfaceView::PaneCentre`. Measuring a face is
		// `GatherSurfacePanes`' business and not this file's: `ReachOf` and the
		// face's two axes were re-derived in three places once, and a marker drawn
		// on a face the camera was not projecting off is a debugging aid that lies.

		static thread_local std::vector<scene::SurfacePane> panes;
		(void)scene::GatherSurfacePanes(store, panes);

		// The slot and the pane of each camera, looked up by entity: a mirror
		// ball has a thousand of each, and the first match in list order wins.
		static thread_local std::vector<CameraRecord> slotOf;
		static thread_local std::vector<CameraRecord> paneOf;
		slotOf.clear();
		paneOf.clear();
		if (viewer != nullptr) {
			for (size_t at = 0; at < slots.size(); ++at)
				slotOf.push_back({slots[at].Camera.Id, uint32_t(at)});
			IndexByCamera(slotOf);
		}
		for (size_t at = 0; at < panes.size(); ++at)
			paneOf.push_back({panes[at].Camera.Id, uint32_t(at)});
		IndexByCamera(paneOf);

		store.Each<const scene::SurfaceCamera, const scene::Camera, const scene::Transform>(
			// `panes` needs no capture: it has static storage duration, for the
			// reason every other scratch buffer in this file does - a per-frame
			// allocation in a walk that runs once per world per frame.
			[&store, &views, viewer, slots](
				ecs::Entity entity,
				const scene::SurfaceCamera &target,
				const scene::Camera &,
				const scene::Transform &placement
			) {
				// A surface camera in storage renders nothing; see
				// `scene/WorldMembership.hpp`.
				if (store.Has<scene::OutsideWorld>(entity)) {
					return;
				}
				int16_t index = target.Surface;
				if (viewer != nullptr) {
					if (const uint32_t slot = FirstForCamera(slotOf, entity.Id); slot != UINT32_MAX) {
						index = slots[slot].Index;
					}
				}
				if (index < 0) {
					return;
				}

				// **A camera with no pane draws nothing**: parented to the world
				// rather than to a part, it has no face to reflect through.
				//
				// Matched by entity and not by slot. Two cameras naming one index
				// is a scene mistake the renderer resolves by keeping the first,
				// and matching on the number here would hand the survivor the
				// loser's rectangle.
				const uint32_t at = FirstForCamera(paneOf, entity.Id);
				if (at == UINT32_MAX) {
					return;
				}
				const scene::SurfacePane &pane = panes[at];

				// Where its camera is: placed for the viewer when there is one,
				// and where `AimSurfaceCameras` left it otherwise. A pane the
				// viewer sees edge-on, or from behind when it is one-sided, has no
				// camera, and neither has one never aimed.
				scene::SurfaceLens lens;
				core::CFrame frame = placement.Frame;
				if (viewer != nullptr) {
					const scene::Viewer seen = viewer->SeenFrom();
					core::CFrame eye = viewer->VisibilityCameraFrame();
					eye.Position = seen.Position;
					scene::SurfacePane behind = pane;
					behind.NearPlane += seen.Back;
					behind.FarPlane += seen.Back;
					const auto reflected = scene::ReflectCamera(behind, eye, {});
					if (!reflected.Renders) {
						return;
					}
					lens = reflected.Lens;
					frame = reflected.Frame;
				} else if (const auto *fitted = store.template Get<scene::SurfaceLens>(entity);
						   fitted != nullptr) {
					lens = *fitted;
				} else {
					return;
				}

				SurfaceView &view = views.emplace_back();
				view.Index = index;
				view.Frame = frame;
				view.Width = target.Width;
				view.Height = target.Height;
				view.PaneCentre = pane.Centre;
				view.PaneNormal = pane.Normal;
				view.PaneFirst = pane.First;
				view.PaneSecond = pane.Second;
				view.PaneNear = pane.NearPlane;
				view.PaneFar = pane.FarPlane;
				view.DoubleSided = pane.DoubleSided;
				view.Projection = scene::SurfaceProjection(lens, frame);

				// **Opacity here, transparency in the component**, and the flip
				// happens once. `scene::SurfaceCamera::ImageTransparency` is
				// authored the way a script thinks - 0 is solid, like every
				// other transparency in this engine - and the shader multiplies
				// by the opposite, so converting at the boundary beats one
				// subtraction in a shader nobody can put a breakpoint in.
				// **Not clamped here.** The property setter is the authored gate
				// and `Renderer` clamps again at its own boundary because
				// `SurfaceView` is a public struct any host fills - a third copy
				// in between makes none of the three read as the authority, and
				// a future widening of the range has to find all of them.
				view.ImageOpacity = 1.0f - target.ImageTransparency;

				// Copied straight across: the renderer applies it and nothing
				// between here and there has an opinion about it.
				view.Effect = target.Effect;

				// **And how often it may redraw**, which is the same kind of
				// pass-through. A surface is a whole scene render and there is
				// no reason it should keep the screen's rate - see
				// `scene::SurfaceCamera::FPS` for why the default is a rate
				// rather than "every frame".
				view.FPS = target.FPS;

				// **Copied rather than resolved.** The filter is already a mask
				// on the component, because a name would be a lookup per
				// instance per pass; whatever authored the camera did the
				// registration once.
				view.TagFilter = target.TagFilter;

				// **Kept beside its entity id, because `SurfaceView` does not
				// carry one and should not.** It is what the renderer takes, and
				// an entity handle in it would be a world's identifier in a type
				// the device layer reads.
				//
				// The order matters: two cameras claiming one index is a scene
				// mistake the renderer refuses by keeping the *first*, and
				// without a stable order there is no first. `Each` walks
				// archetypes in an order that moves whenever anything changes a
				// component set.
				OrderedSurfaceViews().push_back({uint32_t(entity.Id), uint32_t(views.size() - 1)});
			}
		);

		auto &ordered = OrderedSurfaceViews();
		const auto byEntity = [](const OrderedView &left, const OrderedView &right) {
			return left.first < right.first;
		};
		// `Each` usually walks the cameras in entity order already, and then
		// nothing moves.
		if (!std::is_sorted(ordered.begin(), ordered.end(), byEntity)) {
			std::sort(ordered.begin(), ordered.end(), byEntity);
			static thread_local std::vector<SurfaceView> sorted;
			sorted.clear();
			sorted.reserve(ordered.size());
			for (const OrderedView &entry : ordered) {
				sorted.push_back(std::move(views[entry.second]));
			}
			views.swap(sorted);
		}

		return views.size();
	}

}
