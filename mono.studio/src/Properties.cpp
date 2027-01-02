#include "EditorState.hpp"
#include "LodPreview.hpp"
#include "PropertyWidgets.hpp"
#include "RecordedWrite.hpp"
#include "RenderPipelineDocumentAdapter.hpp"
#include "SimulationInspection.hpp"
#include "UpscaleWidgets.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/game/Values.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/Enums.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <imgui.h>
#include <imgui_internal.h>
#include <optional>
#include <span>
#include <studio/Assets.hpp>
#include <studio/Editor.hpp>
#include <studio/Projection.hpp>
#include <studio/PropertySelection.hpp>
#include <studio/Widgets.hpp>
#include <vector>

namespace studio {
	namespace {
		// A square button with a small node-graph glyph: two boxes and the link between them.
		bool DrawGraphIconButton(float size) {
			const bool pressed = ImGui::Button("##graph", ImVec2(size, size));
			const ImVec2 min = ImGui::GetItemRectMin();
			const ImVec2 max = ImGui::GetItemRectMax();
			const float unit = (max.x - min.x) / 8.0f;
			const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
			ImDrawList *draw = ImGui::GetWindowDrawList();
			const ImVec2 left(min.x + unit * 1.5f, min.y + unit * 2.0f);
			const ImVec2 right(min.x + unit * 4.5f, min.y + unit * 4.0f);
			draw->AddRect(left, ImVec2(left.x + unit * 2.0f, left.y + unit * 2.0f), ink);
			draw->AddRect(right, ImVec2(right.x + unit * 2.0f, right.y + unit * 2.0f), ink);
			draw->AddLine(ImVec2(left.x + unit * 2.0f, left.y + unit), ImVec2(right.x, right.y + unit), ink);
			return pressed;
		}

		// Hover text for the component, property or field name drawn last.
		// `detail` is an optional second, dimmed line under the description.
		void DescriptionTooltip(std::string_view description, const char *detail = nullptr) {
			if (!ImGui::IsItemHovered()) {
				return;
			}
			ImGui::BeginTooltip();
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
			if (description.empty()) {
				ImGui::TextUnformatted("No Description Set");
			} else {
				ImGui::TextUnformatted(description.data(), description.data() + description.size());
			}
			ImGui::PopTextWrapPos();
			if (detail != nullptr) {
				ImGui::TextDisabled("%s", detail);
			}
			ImGui::EndTooltip();
		}
	}

	// The one asset picker in this panel, opened for whichever property
	// asked. One id because one modal can be up at a time.
	static constexpr const char *ASSET_PICKER = "Choose content";

	using engine::core::Name;
	using engine::ecs::Classes;
	using engine::ecs::ClassId;
	using engine::ecs::ComponentId;
	using engine::ecs::ComponentKind;
	using engine::ecs::Components;
	using engine::ecs::FieldDescriptor;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::PropertyDescriptor;
	using engine::ecs::PropertyType;
	using engine::ecs::Schema;
	using engine::ecs::Schemas;
	using engine::ecs::Store;
	using engine::ecs::TypeDescriptor;
	using engine::game::FormatValue;
	using engine::game::ParseValue;
	using engine::game::PropertyValue;
	using engine::game::ReadProperty;
	using engine::game::WriteProperty;

	namespace {

		bool DrawAutomaticLodRatio(float &value) {
			ImGuiStorage *storage = ImGui::GetStateStorage();
			const ImGuiID valueId = ImGui::GetID("##v");
			const ImGuiID activeId = ImGui::GetID("##auto-lod-active");
			const bool wasActive = storage->GetBool(activeId, false);
			float pending = wasActive ? storage->GetFloat(valueId, value) : value;
			const float previous = pending;
			const bool changed =
				ImGui::SliderFloat("##v", &pending, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			if (changed) {
				const float previousStep = std::round(previous / 0.05f) * 0.05f;
				pending = std::clamp(std::round(pending / 0.05f) * 0.05f, 0.0f, 1.0f);
				if (ImGui::IsItemFocused() && pending == previousStep) {
					const bool right = ImGui::IsKeyPressed(ImGuiKey_RightArrow, true) ||
									   ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, true);
					const bool left = ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true) ||
									  ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, true);
					if (right != left) {
						pending = std::clamp(previousStep + (right ? 0.05f : -0.05f), 0.0f, 1.0f);
					}
				}
			}
			const bool active = ImGui::IsItemActive();
			storage->SetFloat(valueId, pending);
			storage->SetBool(activeId, active);
			if (!wasActive || active || !ImGui::IsItemDeactivatedAfterEdit()) {
				return false;
			}
			value = pending;
			return true;
		}

		std::optional<size_t> LodDistanceLevel(Name property) {
			static const std::array LEVELS{Name("Lod1Distance"), Name("Lod2Distance"), Name("Lod3Distance")};
			const auto found = std::find(LEVELS.begin(), LEVELS.end(), property);
			if (found == LEVELS.end()) return std::nullopt;
			return static_cast<size_t>(found - LEVELS.begin());
		}

		// The two sizes of `Lighting`'s upscaling, which are picked from lists.
		//@{
		Name UpscaleScaleProperty() {
			static const Name name("UpscaleRenderScale");
			return name;
		}
		Name UpscaleTargetProperty() {
			static const Name name("UpscaleTargetLines");
			return name;
		}
		//@}

		enum class RenderEffectStage : uint8_t { Compute, PostProcess };

		std::optional<RenderEffectStage> RenderEffectStageOf(Name property) {
			// Interned once: every drawn row asks, and interning takes the registry's lock.
			static const Name COMPUTE("ComputeEffectNode");
			static const Name POST_PROCESS("PostProcessEffectNode");
			if (property == COMPUTE) return RenderEffectStage::Compute;
			if (property == POST_PROCESS) return RenderEffectStage::PostProcess;
			return std::nullopt;
		}

		std::optional<RenderEffectStage> RenderEffectStageOf(const PropertyDescriptor &property) {
			return RenderEffectStageOf(property.Name);
		}

		bool DrawRenderEffectNode(Name &value, std::span<const Name> choices, bool mixed = false) {
			const std::string preview = mixed			  ? "Multiple values"
										: value.IsValid() ? std::string(value.Text())
														  : std::string("None");
			bool changed = false;
			if (!ImGui::BeginCombo("##v", preview.c_str())) return false;
			if (ImGui::Selectable("None", !mixed && !value.IsValid())) {
				value = {};
				changed = true;
			}
			for (const Name choice : choices) {
				const bool selected = !mixed && choice == value;
				const std::string label(choice.Text());
				if (ImGui::Selectable(label.c_str(), selected)) {
					value = choice;
					changed = true;
				}
			}
			ImGui::EndCombo();
			return changed;
		}

		// Whether a property names the frame for a player without rays.
		bool NamesFallback(const PropertyDescriptor &property) {
			static const Name RENDERING_FALLBACK("RenderingFallback");
			return property.Name == RENDERING_FALLBACK;
		}

		// Whether a property names a frame, so both panels offer `DrawRenderingProfile` for it.
		bool NamesFrame(const PropertyDescriptor &property) {
			static const Name RENDERING_PROFILE("RenderingProfile");
			return property.Name == RENDERING_PROFILE || NamesFallback(property);
		}

		// `Lighting.RenderingProfile`: the frames this universe can draw, or the world's own setting.
		// `Lighting.RenderingFallback` lists only the ones that trace no rays, for another is passed over.
		// The enum also holds the frames of other games opened in this session, which are left out.
		// A name from elsewhere stays shown, for it is what the world will look for.
		bool DrawRenderingProfile(
			const PropertyDescriptor &property, Name &value, const engine::graph::PipelineSet &profiles
		) {
			const bool fallback = NamesFallback(property);
			const char *const UNSET = fallback ? "(engine's own)" : "(world's setting)";
			const Name unset = engine::world::MemberOfFrame({});
			const std::string preview = value == unset ? UNSET : std::string(value.Text());
			if (!ImGui::BeginCombo("##v", preview.c_str())) return false;
			bool changed = false;
			const auto offer = [&](const char *label, Name choice) {
				if (!ImGui::Selectable(label, choice == value)) return;
				value = choice;
				changed = true;
			};
			offer(UNSET, unset);
			// Whether a frame traces is found by building it, so that is asked once for an open list.
			static std::vector<Name> names;
			static uint64_t revision = 0;
			if (ImGui::IsWindowAppearing() || revision != profiles.Revision()) {
				revision = profiles.Revision();
				names = fallback ? render_pipeline::FallbackChoices(profiles)
								 : render_pipeline::FrameChoices(profiles);
			}
			for (const Name name : names)
				offer(std::string(name.Text()).c_str(), name);
			ImGui::EndCombo();
			return changed;
		}

		bool ReadSchemaValue(const void *component, const FieldDescriptor &field, PropertyValue &value) {
			alignas(8) std::array<std::byte, 8> scratch{};
			const void *source = Schemas::ReadField(component, field, scratch.data());
			if (source == nullptr) return false;
			value = PropertyValue{};
			value.Type = field.Type;
			switch (field.Type) {
			case PropertyType::Bool:
				value.Bool = *reinterpret_cast<const bool *>(source);
				return true;
			case PropertyType::Int32:
				value.Int32 = *reinterpret_cast<const int32_t *>(source);
				return true;
			case PropertyType::Int64:
				value.Int64 = *reinterpret_cast<const int64_t *>(source);
				return true;
			case PropertyType::Float:
				value.Float = *reinterpret_cast<const float *>(source);
				return true;
			case PropertyType::Double:
				value.Double = *reinterpret_cast<const double *>(source);
				return true;
			case PropertyType::Name:
			case PropertyType::Enum:
				value.Name = *reinterpret_cast<const Name *>(source);
				return true;
			case PropertyType::String:
				value.String = *reinterpret_cast<const std::string *>(source);
				return true;
			case PropertyType::Reference:
				value.Reference = *reinterpret_cast<const Entity *>(source);
				return true;
			case PropertyType::Vector3:
				value.Vector3 = *reinterpret_cast<const engine::core::Vector3 *>(source);
				return true;
			case PropertyType::CFrame:
				value.CFrame = *reinterpret_cast<const engine::core::CFrame *>(source);
				return true;
			case PropertyType::Color3:
				value.Color3 = *reinterpret_cast<const engine::core::Color3 *>(source);
				return true;
			case PropertyType::Vector2:
				value.Vector2 = *reinterpret_cast<const engine::core::Vector2 *>(source);
				return true;
			case PropertyType::UDim:
				value.UDim = *reinterpret_cast<const engine::core::UDim *>(source);
				return true;
			case PropertyType::UDim2:
				value.UDim2 = *reinterpret_cast<const engine::core::UDim2 *>(source);
				return true;
			case PropertyType::Rect:
				value.Rect = *reinterpret_cast<const engine::core::Rect *>(source);
				return true;
			case PropertyType::NumberRange:
				value.NumberRange = *reinterpret_cast<const engine::core::NumberRange *>(source);
				return true;
			case PropertyType::NumberSequence:
				value.NumberSequence = *reinterpret_cast<const engine::core::NumberSequence *>(source);
				return true;
			case PropertyType::ColorSequence:
				value.ColorSequence = *reinterpret_cast<const engine::core::ColorSequence *>(source);
				return true;
			case PropertyType::Ray:
				value.Ray = *reinterpret_cast<const engine::core::Ray *>(source);
				return true;
			case PropertyType::Opaque:
				return false;
			}
			return false;
		}

		bool WriteSchemaValue(void *component, const FieldDescriptor &field, const PropertyValue &value) {
			if (value.Type != field.Type) return false;
			switch (field.Type) {
			case PropertyType::Bool:
				return Schemas::WriteField(component, field, &value.Bool);
			case PropertyType::Int32:
				return Schemas::WriteField(component, field, &value.Int32);
			case PropertyType::Int64:
				return Schemas::WriteField(component, field, &value.Int64);
			case PropertyType::Float:
				return Schemas::WriteField(component, field, &value.Float);
			case PropertyType::Double:
				return Schemas::WriteField(component, field, &value.Double);
			case PropertyType::Name:
			case PropertyType::Enum:
				return Schemas::WriteField(component, field, &value.Name);
			case PropertyType::String:
				return Schemas::WriteField(component, field, &value.String);
			case PropertyType::Reference:
				return Schemas::WriteField(component, field, &value.Reference);
			case PropertyType::Vector3:
				return Schemas::WriteField(component, field, &value.Vector3);
			case PropertyType::CFrame:
				return Schemas::WriteField(component, field, &value.CFrame);
			case PropertyType::Color3:
				return Schemas::WriteField(component, field, &value.Color3);
			case PropertyType::Vector2:
				return Schemas::WriteField(component, field, &value.Vector2);
			case PropertyType::UDim:
				return Schemas::WriteField(component, field, &value.UDim);
			case PropertyType::UDim2:
				return Schemas::WriteField(component, field, &value.UDim2);
			case PropertyType::Rect:
				return Schemas::WriteField(component, field, &value.Rect);
			case PropertyType::NumberRange:
				return Schemas::WriteField(component, field, &value.NumberRange);
			case PropertyType::NumberSequence:
				return Schemas::WriteField(component, field, &value.NumberSequence);
			case PropertyType::ColorSequence:
				return Schemas::WriteField(component, field, &value.ColorSequence);
			case PropertyType::Ray:
				return Schemas::WriteField(component, field, &value.Ray);
			case PropertyType::Opaque:
				return false;
			}
			return false;
		}

		CollectionTagEdit DrawCollectionTags(
			const Store &store,
			const std::vector<Entity> &selection,
			std::string &draft,
			Name &original,
			bool &editing,
			bool &focus
		) {
			CollectionTagEdit edit;
			if (editing && original.IsValid() &&
				std::none_of(selection.begin(), selection.end(), [&](Entity entity) {
					return engine::scene::HasTag(store, entity, original);
				})) {
				editing = false;
				focus = false;
				original = Name{};
				draft.clear();
			}
			if (!ImGui::CollapsingHeader("Collection Tags", ImGuiTreeNodeFlags_DefaultOpen)) return edit;
			ImGui::PushID("collection-tags");
			size_t taggable = 0;
			for (const Entity instance : selection)
				if (store.Alive(instance) && store.ClassOf(instance).IsValid()) taggable++;
			ImGui::BeginDisabled(taggable == 0);
			const auto drawDraft = [&] {
				if (focus) ImGui::SetKeyboardFocusHere();
				TextField("##tag-name", draft, "tag name");
				const bool escaped = (ImGui::IsItemActive() || ImGui::IsItemDeactivated()) &&
									 ImGui::IsKeyPressed(ImGuiKey_Escape);
				const bool submit = (ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Enter)) ||
									(!focus && ImGui::IsItemDeactivated());
				focus = false;
				if (!escaped && !submit) return;
				const bool blank = draft.find_first_not_of(" \t\r\n") == std::string::npos;
				if (!escaped && !blank) edit = CollectionTagEdit{original, Name(draft), true};
				editing = false;
				original = Name{};
				draft.clear();
			};
			if (const engine::scene::TagTable *table = store.Resource<engine::scene::TagTable>()) {
				for (const Name tag : table->Names) {
					size_t tagged = 0;
					for (const Entity instance : selection)
						tagged += engine::scene::HasTag(store, instance, tag) ? 1u : 0u;
					if (tagged == 0) continue;
					ImGui::PushID(tag.Id());
					if (editing && original == tag) {
						drawDraft();
					} else {
						bool enabled = tagged == taggable;
						if (ImGui::Checkbox("##membership", &enabled))
							edit = enabled ? CollectionTagEdit{Name{}, tag, true}
										   : CollectionTagEdit{tag, Name{}, true};
						ImGui::SameLine();
						if (ImGui::Selectable(
								Label(tag),
								false,
								ImGuiSelectableFlags_AllowDoubleClick,
								ImVec2(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight(), 0)
							)) {
							original = tag;
							draft = std::string(tag.Text());
							editing = true;
							focus = true;
						}
						ImGui::SameLine();
						if (ImGui::SmallButton("x")) edit = CollectionTagEdit{tag, Name{}, true};
						if (tagged < taggable) {
							ImGui::SameLine();
							ImGui::TextDisabled("mixed");
						}
					}
					ImGui::PopID();
				}
			}
			if (editing && !original.IsValid()) {
				ImGui::PushID("new");
				drawDraft();
				ImGui::PopID();
			}
			if (ImGui::SmallButton("+")) {
				original = Name{};
				draft.clear();
				editing = true;
				focus = true;
			}
			ImGui::EndDisabled();
			ImGui::PopID();
			return edit;
		}

		// What the Simulation section shows for one selected instance. Gathered
		// inside the selection's `Enter`; the tier row of a replica's character
		// is read afterwards from its authority, so the two enters never nest.
		struct SimulationSection {
			Entity Humanoid;
			// arch-waiver ecs-copy: read for one frame's draw, from the selection's
			// world or its authority's, after the `Enter` that read it has closed.
			std::optional<engine::scene::CharacterFidelity> Tier;
			// Whether `Tier` came from the authority world rather than the
			// selection's own.
			bool FromAuthority = false;
			Entity Animator;
			std::vector<AnimatorTrackEntry> Tracks;
			bool JointPastCap = false;
			JointCapView Cap;
			MotionView Motion;

			bool Empty() const {
				return Humanoid == NULL_ENTITY && !JointPastCap && Motion.Empty();
			}
		};

		SimulationSection GatherSimulationSection(Store &store, Entity instance) {
			SimulationSection section;
			section.Humanoid = CharacterHumanoidOf(store, instance);
			if (section.Humanoid != NULL_ENTITY) {
				if (const auto *row = engine::scene::FidelityOf(store, section.Humanoid)) section.Tier = *row;
				section.Animator = AnimatorOfHumanoid(store, section.Humanoid);
				section.Tracks = AnimatorTracks(store, section.Animator);
			}
			if (JointPastCap(store, instance)) {
				section.JointPastCap = true;
				section.Cap = ReadJointCap(store);
			}
			section.Motion = InspectMotion(store, instance);
			return section;
		}

		// What a matcher last found, which feet are held, what a face is doing and
		// the selected part's morph targets.
		void DrawMotion(const MotionView &motion) {
			constexpr ImGuiTableFlags FLAGS = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg;
			if (motion.Empty()) return;
			ImGui::SeparatorText("Motion");
			if (ImGui::BeginTable("##motion", 2, FLAGS)) {
				const auto cell = [](const char *label) {
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(label);
					ImGui::TableNextColumn();
				};
				for (const MatcherEntry &matcher : motion.Matchers) {
					cell("matched clip");
					ImGui::Text(
						"%s at %.2f s",
						matcher.Clip.IsValid() ? Label(matcher.Clip) : "(none)",
						static_cast<double>(matcher.Time)
					);
					if (matcher.State.Searches == 0) continue;
					cell("last search");
					ImGui::Text(
						"cost %.2f, %u frames read",
						static_cast<double>(matcher.State.Cost),
						matcher.State.Compared
					);
					cell("since it started");
					ImGui::Text("%u searches, %u changes", matcher.State.Searches, matcher.State.Jumps);
				}
				for (const FeetEntry &feet : motion.Feet) {
					cell("feet held");
					ImGui::TextUnformatted(
						feet.Held[0] && feet.Held[1] ? "both"
						: feet.Held[0]				 ? "left"
						: feet.Held[1]				 ? "right"
													 : "none"
					);
					cell("stride");
					ImGui::Text("%.2f of the clip", static_cast<double>(feet.Stride));
				}
				for (const FaceEntry &face : motion.Faces) {
					cell("expression");
					ImGui::TextUnformatted(face.Expression.IsValid() ? Label(face.Expression) : "(none)");
					if (face.Speech) {
						cell("speaking");
						ImGui::Text("%.2f s in", static_cast<double>(*face.Speech));
					}
				}
				ImGui::EndTable();
			}
			if (motion.Morphs.empty()) return;
			ImGui::Text("%zu morph targets", motion.Morphs.size());
			if (!ImGui::BeginTable("##morphs", 2, FLAGS | ImGuiTableFlags_ScrollY, ImVec2(0.0f, 160.0f)))
				return;
			for (const engine::scene::MorphWeight &morph : motion.Morphs) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(Label(morph.Target));
				ImGui::TableNextColumn();
				if (morph.Weight == 0.0f)
					ImGui::TextDisabled("0.00");
				else
					ImGui::Text("%.2f", static_cast<double>(morph.Weight));
			}
			ImGui::EndTable();
		}

		// Tier, reason and schedule of a character, its animator's tracks, and
		// why a joint is inactive past the cap.
		void DrawSimulationSection(const SimulationSection &section) {
			if (section.Empty()) return;
			if (!ImGui::CollapsingHeader(
					"Simulation###simulation-inspection", ImGuiTreeNodeFlags_DefaultOpen
				))
				return;
			constexpr ImGuiTableFlags FLAGS = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg;
			const auto row = [](const char *label, auto &&value) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(label);
				ImGui::TableNextColumn();
				value();
			};

			if (section.JointPastCap) {
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				ImGui::TextWrapped(
					"inactive: past the joint cap. %llu joints, cap %llu, %llu left out; the lowest entity "
					"ids are solved",
					static_cast<unsigned long long>(section.Cap.Joints),
					static_cast<unsigned long long>(section.Cap.Cap),
					static_cast<unsigned long long>(section.Cap.Inactive)
				);
				ImGui::PopStyleColor();
			}
			DrawMotion(section.Motion);
			if (section.Humanoid == NULL_ENTITY) return;

			if (!section.Tier) {
				ImGui::TextDisabled(
					"no tier row: the world is not running, or character.tier has not reached it"
				);
			} else if (ImGui::BeginTable("##character-tier", 2, FLAGS)) {
				const engine::scene::CharacterFidelity &tier = *section.Tier;
				row("tier", [&] {
					ImGui::PushStyleColor(ImGuiCol_Text, ImU32(TierColour(tier.Tier)));
					ImGui::TextUnformatted(engine::scene::DescribeTier(tier.Tier).data());
					ImGui::PopStyleColor();
					if (section.FromAuthority) {
						ImGui::SameLine();
						ImGui::TextDisabled("from the authority");
					}
				});
				row("reason",
					[&] { ImGui::TextUnformatted(engine::scene::DescribeReason(tier.Reason).data()); });
				row("interval", [&] { ImGui::Text("every %u ticks", tier.Interval); });
				row("last step", [&] {
					ImGui::Text(
						"tick %llu, covering %u",
						static_cast<unsigned long long>(tier.LastStepTick),
						tier.StepTicks
					);
				});
				if (tier.Important) row("important", [] { ImGui::TextUnformatted("held at Full"); });
				if (tier.PromotedUntilTick > 0)
					row("promoted until", [&] {
						ImGui::Text("tick %llu", static_cast<unsigned long long>(tier.PromotedUntilTick));
					});
				// Process-wide gauges: with several worlds the last one ticked wins.
				const auto stepped = engine::core::Metrics::GetGauge("character.step.stepped");
				const auto micros = engine::core::Metrics::GetGauge("character.step.microseconds");
				if (stepped && micros)
					row("step cost", [&] {
						ImGui::Text("%.0f us for %.0f characters", micros->Value, stepped->Value);
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip(
								"The last character.step of any world, not this character alone."
							);
					});
				ImGui::EndTable();
			}

			if (section.Animator == NULL_ENTITY) return;
			ImGui::SeparatorText("Animator");
			if (section.Tracks.empty()) {
				ImGui::TextDisabled("no tracks loaded");
				return;
			}
			if (ImGui::BeginTable("##animator-tracks", 4, FLAGS)) {
				ImGui::TableSetupColumn("clip", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn("priority");
				ImGui::TableSetupColumn("weight");
				ImGui::TableSetupColumn("speed");
				ImGui::TableHeadersRow();
				for (const AnimatorTrackEntry &track : section.Tracks) {
					ImGui::TableNextRow();
					const bool playing = track.Row.Playing && !track.Row.Stopping;
					if (!playing) ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(track.Clip.IsValid() ? Label(track.Clip) : "(none)");
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(DescribePriority(track.Row.Priority).data());
					ImGui::TableNextColumn();
					ImGui::Text("%.2f", static_cast<double>(track.Row.Weight));
					ImGui::TableNextColumn();
					ImGui::Text("%.2f", static_cast<double>(track.Row.Speed));
					if (!playing) ImGui::PopStyleColor();
				}
				ImGui::EndTable();
			}
		}
	}

	void Editor::DrawShaderCapabilities(
		Entity shader, const engine::scene::ShaderSource &source, engine::core::Name name
	) {
		if (InspectedShaderWorld != SelectionWorld || InspectedShaderEntity != shader ||
			InspectedShaderRevision != source.Revision) {
			ShaderInspector.SetOptimise(true);
			InspectedShader =
				ShaderInspector.Compile(source.Code, engine::render::ShaderStage::Fragment, name.Text());
			InspectedShaderWorld = SelectionWorld;
			InspectedShaderEntity = shader;
			InspectedShaderRevision = source.Revision;
		}

		ImGui::SeparatorText("Shader capabilities");
		if (InspectedShader.Failed) {
			ImGui::TextWrapped("Compile failed: %s", InspectedShader.Error.c_str());
			return;
		}

		const engine::render::ShaderCapabilities &caps = InspectedShader.Capabilities;
		ImGui::Text(
			"%s, %u instructions, %.2f KiB SPIR-V",
			engine::render::Describe(caps.Stage),
			caps.Instructions,
			static_cast<double>(caps.SpirVBytes) / 1024.0
		);
		ImGui::TextDisabled(
			"static estimate: %u arithmetic, %u texture, %u memory, %u control flow",
			caps.ArithmeticInstructions,
			caps.TextureInstructions,
			caps.MemoryInstructions,
			caps.ControlFlowInstructions
		);
		ImGui::TextDisabled(
			"%u inputs, %u outputs, %zu resources, %llu minimum buffer bytes",
			caps.Inputs,
			caps.Outputs,
			caps.Resources.size(),
			static_cast<unsigned long long>(caps.DeclaredBufferBytes)
		);
		if (!caps.RequiredCapabilities.empty()) {
			ImGui::TextDisabled("SPIR-V capabilities:");
			for (const uint32_t capability : caps.RequiredCapabilities) {
				ImGui::SameLine();
				ImGui::TextDisabled("[%s]", engine::render::ShaderCapabilityName(capability).c_str());
			}
		}
		if (caps.Stage == engine::render::ShaderStage::Compute) {
			ImGui::TextDisabled("workgroup: %u x %u x %u", caps.WorkgroupX, caps.WorkgroupY, caps.WorkgroupZ);
		}

		if (!caps.Resources.empty() &&
			ImGui::BeginTable(
				"##shader-resources", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp
			)) {
			ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Slot", ImGuiTableColumnFlags_WidthFixed, 54.0f);
			ImGui::TableSetupColumn("Min bytes", ImGuiTableColumnFlags_WidthFixed, 74.0f);
			ImGui::TableHeadersRow();
			for (const engine::render::ShaderResourceEstimate &resource : caps.Resources) {
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted(resource.Name.c_str());
				ImGui::TableSetColumnIndex(1);
				ImGui::TextUnformatted(engine::render::Describe(resource.Kind));
				ImGui::TableSetColumnIndex(2);
				ImGui::Text("%u:%u", resource.Set, resource.Binding);
				ImGui::TableSetColumnIndex(3);
				if (resource.MinimumBytes > 0) {
					ImGui::Text("%llu", static_cast<unsigned long long>(resource.MinimumBytes));
				} else {
					ImGui::TextDisabled("runtime");
				}
			}
			ImGui::EndTable();
		}

		for (const engine::render::ShaderOptimizationStep &step : InspectedShader.Optimizations) {
			ImGui::BulletText(
				"%s: %u -> %u instructions%s",
				engine::render::Describe(step.Kind),
				step.BeforeInstructions,
				step.AfterInstructions,
				step.Changed ? "" : " (no opportunity)"
			);
		}
	}

	void Editor::DrawUniverseProperties() {
		ImGui::TextUnformatted("Universe");
		ImGui::Separator();

		ImGui::SetNextItemWidth(-1.0f);
		TextField("##property-filter", PropertyFilter, "filter properties");
		ImGui::Separator();

		const auto visible = [this](const char *label) {
			if (PropertyFilter.empty()) {
				return true;
			}

			int score = 0;
			return FuzzyMatch(PropertyFilter, label, score);
		};

		if (!ImGui::CollapsingHeader("Universe", ImGuiTreeNodeFlags_DefaultOpen)) {
			return;
		}

		if (!ImGui::BeginTable("Universe", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
			return;
		}

		ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.42f);
		ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.58f);

		const auto row = [](const char *name) {
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(name);
			ImGui::TableSetColumnIndex(1);
			ImGui::PushID(name);
			ImGui::SetNextItemWidth(-1.0f);
		};

		if (visible("Name")) {
			row("Name");
			TextField("##v", UniverseNameDraft);
			if (ImGui::IsItemDeactivatedAfterEdit()) {
				if (UniverseNameDraft.empty()) {
					UniverseNameDraft = std::string(GameName.Text());
				} else if (!GameName.IsValid() || UniverseNameDraft != GameName.Text()) {
					// Intern once after editing, not once per keystroke. `Name` keeps
					// every spelling it interns for the life of the process.
					GameName = Name(UniverseNameDraft);
					MarkModified();
				}
			}
			if (UniverseNameDraft.empty() && ImGui::IsItemHovered()) {
				ImGui::SetTooltip("A universe name cannot be empty");
			}
			ImGui::PopID();
		}

		const engine::world::UniverseSettings &settings = Universe->Settings();

		if (visible("Execution Mode")) {
			row("Execution Mode");
			int mode = settings.Mode == engine::world::ExecutionMode::WorldParallel ? 0 : 1;
			if (ImGui::Combo("##v", &mode, "World Parallel\0World Serial\0")) {
				Universe->SetMode(
					mode == 0 ? engine::world::ExecutionMode::WorldParallel
							  : engine::world::ExecutionMode::WorldSerial
				);
				MarkModified();
			}
			ImGui::PopID();
		}

		if (visible("Maximum Catch-Up Ticks")) {
			row("Maximum Catch-Up Ticks");
			int catchUp = settings.MaximumCatchUpTicks;
			if (ImGui::InputInt("##v", &catchUp)) {
				Universe->SetMaximumCatchUpTicks(catchUp);
				MarkModified();
			}
			ImGui::PopID();
		}

		if (visible("Bus Budget Per Tick")) {
			row("Bus Budget Per Tick");
			uint32_t budget = settings.BusBudgetPerTick;
			if (ImGui::InputScalar("##v", ImGuiDataType_U32, &budget)) {
				Universe->SetBusBudgetPerTick(budget);
				MarkModified();
			}
			ImGui::PopID();
		}

		if (visible("Channel Queue Limit")) {
			row("Channel Queue Limit");
			uint32_t queueLimit = settings.ChannelQueueLimit;
			if (ImGui::InputScalar("##v", ImGuiDataType_U32, &queueLimit)) {
				Universe->SetChannelQueueLimit(queueLimit);
				MarkModified();
			}
			ImGui::PopID();
		}

		if (visible("Channels Per World")) {
			row("Channels Per World");
			uint32_t channels = settings.ChannelsPerWorld;
			if (ImGui::InputScalar("##v", ImGuiDataType_U32, &channels)) {
				Universe->SetChannelsPerWorld(channels);
				MarkModified();
			}
			ImGui::PopID();
		}

		// --- diagnostics, read-only ------------------------------------
		//
		// Read every frame rather than cached, which is this program's rule
		// about anything the universe owns - a cached count is wrong for one
		// frame after a world is created, and one frame is enough to see.
		const engine::world::UniverseStatistics statistics = Universe->Statistics();

		if (visible("Federated Mode")) {
			row("Federated Mode");
			ImGui::TextUnformatted(settings.Federated ? "Federated" : "Local");
			ImGui::PopID();
		}

		if (visible("World Count")) {
			row("World Count");
			ImGui::Text("%zu", Universe->Count());
			ImGui::PopID();
		}

		if (visible("World States")) {
			row("World States");
			ImGui::Text(
				"%zu active · %zu suspended · %zu remote",
				statistics.ActiveWorlds,
				statistics.Suspended,
				statistics.Remote
			);
			ImGui::PopID();
		}

		if (visible("Fault Counts")) {
			row("Fault Counts");

			// Summed here rather than kept by the universe: a per-world fault
			// tally already exists on each world's statistics, and a second
			// running total would be the two-copies drift rule 2 names.
			uint32_t tickFaults = 0;
			for (const engine::world::WorldId world : Universe->Worlds()) {
				tickFaults += Universe->StatisticsOf(world).Faults;
			}
			ImGui::Text("%zu faulted worlds · %u tick faults", statistics.Faulted, tickFaults);
			ImGui::PopID();
		}

		if (visible("Tick Cost")) {
			row("Tick Cost");
			ImGui::Text("%.2f ms", statistics.LastTickMilliseconds);
			ImGui::PopID();
		}

		if (visible("Bus Traffic")) {
			row("Bus Traffic");
			ImGui::Text(
				"%llu operations · %llu deliveries",
				static_cast<unsigned long long>(statistics.BusOperations),
				static_cast<unsigned long long>(statistics.Deliveries)
			);
			ImGui::PopID();
		}

		ImGui::EndTable();
	}

	void Editor::DrawWorldProperties(WorldId world) {
		const Name name = Universe->NameOf(world);

		ImGui::Text("%s", name.IsValid() ? Label(name) : "?");
		ImGui::SameLine();
		ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
		ImGui::TextUnformatted("(world)");
		ImGui::PopStyleColor();
		ImGui::Separator();

		ImGui::SetNextItemWidth(-1.0f);
		TextField("##property-filter", PropertyFilter, "filter properties");
		ImGui::Separator();

		const auto visible = [this](const char *label) {
			if (PropertyFilter.empty()) {
				return true;
			}

			int score = 0;
			return FuzzyMatch(PropertyFilter, label, score);
		};

		if (!ImGui::CollapsingHeader("World", ImGuiTreeNodeFlags_DefaultOpen)) {
			return;
		}

		if (!ImGui::BeginTable("World", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
			return;
		}

		ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.42f);
		ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.58f);

		const auto row = [](const char *label) {
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(label);
			ImGui::TableSetColumnIndex(1);
			ImGui::PushID(label);
			ImGui::SetNextItemWidth(-1.0f);
		};

		// **Read every frame rather than held in a draft.** The universe panel's
		// rule and for its reason: these are the world's own numbers, a Play run
		// or a game file load can change them underneath this panel, and a
		// cached copy would show the old one until somebody clicked away.
		engine::world::WorldSettings settings = Universe->SettingsOf(world);
		bool edited = false;

		// **The name is not editable here.** The registry is keyed on it and
		// `Universe::Reconfigure` ignores it outright; renaming is Rename Scene
		// in the explorer's own context menu, which does the registry half.
		if (visible("Name")) {
			row("Name");
			ImGui::TextUnformatted(name.IsValid() ? Label(name) : "?");
			ImGui::PopID();
		}

		if (visible("State")) {
			row("State");
			ImGui::TextUnformatted(engine::world::Describe(Universe->StateOf(world)));
			ImGui::PopID();
		}

		// --- the three rates, which is what this panel exists for ------------

		if (visible("Tick Rate")) {
			row("Tick Rate");
			double rate = settings.TickRate;
			if (ImGui::InputDouble("##v", &rate, 0.0, 0.0, "%.1f Hz")) {
				// **Floored at one rather than left at what was typed.**
				// `FixedTimestep::SetRate` already refuses zero and substitutes
				// one, so a zero typed here would be shown back as zero and run
				// at 1 Hz - a panel disagreeing with the clock it is reporting.
				settings.TickRate = std::max(rate, 1.0);
				edited = true;
			}
			ImGui::PopID();
		}

		if (visible("Idle Tick Rate")) {
			row("Idle Tick Rate");
			double rate = settings.IdleTickRate;
			if (ImGui::InputDouble("##v", &rate, 0.0, 0.0, "%.1f Hz")) {
				settings.IdleTickRate = std::max(rate, 1.0);
				edited = true;
			}
			ImGui::PopID();
		}

		if (visible("Physics Tick Rate")) {
			row("Physics Tick Rate");
			double rate = settings.PhysicsTickRate;
			if (ImGui::InputDouble("##v", &rate, 0.0, 0.0, "%.1f Hz")) {
				// Zero is meaningful here and is the default: it follows
				// whichever tick rate is in force. Negative is not, and
				// `physics::SanePhysicsRate` would turn it into zero anyway -
				// clamping here means the panel shows what the clock will do.
				settings.PhysicsTickRate = std::max(rate, 0.0);
				edited = true;
			}
			ImGui::PopID();

			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"Physics steps per second. 0 follows the tick rate.\n"
					"Lower it to make a heavy world affordable: the solver is the most\n"
					"expensive thing in a tick and the least sensitive to running slower."
				);
			}
		}

		if (visible("Script Update Rate")) {
			row("Script Update Rate");
			double rate = settings.ScriptTickRate;
			const double minimum = 0.0;
			const double maximum = 240.0;
			if (ImGui::SliderScalar("##v", ImGuiDataType_Double, &rate, &minimum, &maximum, "%.1f Hz")) {
				settings.ScriptTickRate = std::max(rate, 0.0);
				edited = true;
			}
			ImGui::PopID();

			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"Script updates per second. 0 follows the world tick rate.\n"
					"Lower it for authored behaviour that does not need every simulation tick."
				);
			}
		}

		if (visible("Replication Tick Rate")) {
			row("Replication Tick Rate");
			double rate = settings.ReplicationTickRate;
			if (ImGui::InputDouble("##v", &rate, 0.0, 0.0, "%.1f Hz")) {
				settings.ReplicationTickRate = std::max(rate, 0.0);
				edited = true;
			}
			ImGui::PopID();

			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"Snapshots published per second. 0 publishes on every tick.\n"
					"Change bits are held across the ticks between two published ones,\n"
					"so a property written on a skipped tick still reaches the wire."
				);
			}
		}

		if (visible("Simulated Latency")) {
			row("Simulated Latency");
			double latency = settings.GlobalSimulatedNetworkLatency;
			if (ImGui::InputDouble("##v", &latency, 0.0, 0.0, "%.1f ms")) {
				settings.GlobalSimulatedNetworkLatency = std::max(latency, 0.0);
				edited = true;
			}
			ImGui::PopID();
		}

		if (visible("Fault Limit")) {
			row("Fault Limit");
			int limit = static_cast<int>(settings.FaultLimit);
			if (ImGui::InputInt("##v", &limit)) {
				settings.FaultLimit = static_cast<uint32_t>(std::max(limit, 1));
				edited = true;
			}
			ImGui::PopID();
		}

		// --- what a world is, rather than how fast it runs -------------------

		if (visible("Isolation")) {
			row("Isolation");
			ImGui::TextUnformatted(engine::world::Describe(settings.IsolationLevel));
			ImGui::PopID();
		}

		// **Read-only here and editable in the render pipeline panel**, which is
		// the one place that knows which profiles the universe actually has. Two
		// editors for one name would be two ways to set it to something that
		// does not exist.
		if (visible("Rendering Profile")) {
			row("Rendering Profile");
			ImGui::TextUnformatted(
				settings.RenderingProfile.IsValid() ? Label(settings.RenderingProfile) : "-"
			);
			ImGui::PopID();
		}

		// --- diagnostics, read-only ------------------------------------------

		const engine::world::WorldStatistics statistics = Universe->StatisticsOf(world);

		if (visible("Ticks")) {
			row("Ticks");
			ImGui::Text("%llu", static_cast<unsigned long long>(statistics.Ticks));
			ImGui::PopID();
		}

		if (visible("Tick Cost")) {
			row("Tick Cost");
			ImGui::Text(
				"%.2f ms · slowest %.2f ms",
				statistics.LastTickMilliseconds,
				statistics.SlowestTickMilliseconds
			);
			ImGui::PopID();
		}

		// **Dropped ticks beside the rate that produces them.** A number that
		// keeps climbing is a world that cannot keep up with its own tick rate,
		// which is the exact reading that should send somebody to the physics
		// rate two rows above.
		if (visible("Dropped Ticks")) {
			row("Dropped Ticks");
			if (statistics.DroppedTicks > 0) {
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				ImGui::Text("%llu", static_cast<unsigned long long>(statistics.DroppedTicks));
				ImGui::PopStyleColor();
			} else {
				ImGui::TextUnformatted("0");
			}
			ImGui::PopID();
		}

		if (visible("Replication Ticks")) {
			row("Replication Ticks");
			ImGui::Text("%llu", static_cast<unsigned long long>(statistics.ReplicationTicks));
			ImGui::PopID();
		}

		if (visible("Faults")) {
			row("Faults");
			ImGui::Text("%u", statistics.Faults);
			ImGui::PopID();
		}

		ImGui::EndTable();

		// **Applied after the table rather than inside it**, because
		// `ApplyWorldSettings` enters the world and a panel that entered while
		// drawing a row would be inside `Universe::Enter` twice over the course
		// of one table. The edit is one frame of numbers either way.
		if (edited) {
			ApplyWorldSettings(world, settings);
		}
	}

	void Editor::DrawProperties() {
		if (PickerProperty.IsValid()) {
			bool current = ShowProperties && Universe != nullptr && !UniverseSelected &&
						   !SelectedWorldRow.IsValid() && PickerWorld == SelectionWorld &&
						   PickerSelection == Selection && !Selection.empty();
			if (current) {
				bool sameStore = false;
				Universe->Enter(PickerWorld, [&](const Store &store) {
					sameStore = store.Identity() == PickerStoreIdentity;
				});
				current = sameStore;
			}
			if (!current) {
				// The popup belongs to the Properties window even when that panel is
				// hidden, so close its scoped ID without closing another modal.
				if (const ImGuiWindow *window = ImGui::FindWindowByName("Properties")) {
					const ImGuiID popup = ImHashStr(ASSET_PICKER, 0, window->ID);
					ImGuiContext &context = *ImGui::GetCurrentContext();
					for (int index = 0; index < context.OpenPopupStack.Size; ++index) {
						if (context.OpenPopupStack[index].PopupId == popup) {
							ImGui::ClosePopupToLevel(index, true);
							break;
						}
					}
				}
				PickerWanted = false;
				PickerProperty = Name{};
				PickerOwner = ClassId{};
				PickerSelection.clear();
			}
		}
		if (!ShowProperties) {
			return;
		}

		if (!BeginPanel("Properties", &ShowProperties)) {
			ImGui::End();
			return;
		}
		if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) PropertyGestureWaypoint = 0;

		// A hidden panel can miss selection changes and must not revive an old edit.
		const uint32_t propertyFrame = static_cast<uint32_t>(ImGui::GetFrameCount());
		if (propertyFrame - PropertyWidgetFrame > 1) {
			PropertyWidgetContextValid = false;
			PropertyWidgetEpoch++;
		}
		PropertyWidgetFrame = propertyFrame;
		if (UniverseSelected || SelectedWorldRow.IsValid() || Selection.empty() ||
			!SelectionWorld.IsValid()) {
			if (PropertyWidgetContextValid) {
				PropertyWidgetContextValid = false;
				PropertyWidgetEpoch++;
			}
		}

		if (UniverseSelected) {
			DrawUniverseProperties();
			ImGui::End();
			return;
		}

		// **After the universe and before the instance branch**, which is the
		// order the explorer's tree is in. The three are mutually exclusive
		// because `ClearRootSelection` is what any other selection goes through.
		if (SelectedWorldRow.IsValid()) {
			DrawWorldProperties(SelectedWorldRow);
			ImGui::End();
			return;
		}

		if (Selection.empty() || !SelectionWorld.IsValid()) {
			ImGui::TextDisabled("nothing selected");
			ImGui::End();
			return;
		}

		if (Selection.size() > 1) {
			// **Edits apply to every selected instance.** Stated rather than
			// left to be discovered, because the alternative reading - that it
			// edits the first one - is equally plausible and differs by however
			// many objects somebody just changed.
			ImGui::TextDisabled("%zu selected - an edit applies to all of them", Selection.size());
			ImGui::Separator();
		}

		ImGui::SetNextItemWidth(-1.0f);
		TextField("##property-filter", PropertyFilter, "filter properties");
		ImGui::Separator();

		struct Edit {
			Name Property;
			ClassId Owner;
			PropertyType Type = PropertyType::Opaque;
			PropertyValue Value;
			uint32_t GestureWidget = 0;
			bool Wanted = false;
		};
		Edit edit;
		uint64_t selectionStoreIdentity = 0;
		CollectionTagEdit tagEdit;
		struct SelectedShader {
			Entity Instance;
			engine::scene::ShaderSource Source;
			Name Label;
		};
		std::optional<SelectedShader> selectedShader;
		SimulationSection simulation;

		const bool authoritative = AuthorityOf(SelectionWorld) == EditAuthority::Authoritative;
		uint64_t selectionContext = SelectionWorld.Index;
		for (const Entity instance : Selection)
			selectionContext = (selectionContext * 1099511628211ULL) ^ instance.Id;
		const engine::world::WorldSettings worldSettings = Universe->SettingsOf(SelectionWorld);
		const render_pipeline::EffectNodes &effectChoices =
			State->RenderEffects.For(RenderingProfiles, worldSettings.RenderingProfile);
		Universe->Enter(SelectionWorld, [&](Store &store) {
			selectionStoreIdentity = store.Identity();
			if (!PropertyWidgetContextValid || PropertyWidgetContext != selectionContext ||
				PropertyWidgetSelectionRevision != SelectionChangeRevision ||
				PropertyWidgetStoreIdentity != selectionStoreIdentity) {
				PropertyWidgetContext = selectionContext;
				PropertyWidgetSelectionRevision = SelectionChangeRevision;
				PropertyWidgetStoreIdentity = selectionStoreIdentity;
				PropertyWidgetContextValid = true;
				PropertyWidgetEpoch++;
			}
			const auto primary = std::find_if(Selection.begin(), Selection.end(), [&](Entity instance) {
				return store.Alive(instance) && store.ClassOf(instance).IsValid();
			});
			if (primary == Selection.end()) {
				ImGui::TextDisabled("the selection is gone");
				return;
			}

			const ClassId primaryClass = store.ClassOf(*primary);
			const engine::ecs::ClassInfo &info = Classes::Describe(primaryClass);
			const bool oneClass = std::all_of(Selection.begin(), Selection.end(), [&](Entity instance) {
				return !store.Alive(instance) || store.ClassOf(instance) == primaryClass;
			});

			if (oneClass) {
				ImGui::Text("%s", Label(info.Name));
			} else {
				ImGui::Text("Mixed classes");
			}
			ImGui::SameLine();
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
			ImGui::Text("in %s", Label(Universe->NameOf(SelectionWorld)));
			ImGui::PopStyleColor();

			// **Where the edit lands, said before it is made rather than
			// discovered after.** The panel looks the same for a scene and for a
			// `Play` run's client view, and a write to the second reaches one
			// client and is undone by the next delta. Warning-coloured for that
			// case only: an author editing a scene is doing the ordinary thing
			// and does not need a badge shouting at them for it.
			const EditAuthority authority = AuthorityOf(SelectionWorld);
			if (authority == EditAuthority::ClientLocal) {
				ImGui::SameLine();
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				ImGui::Text("[%s]", Describe(authority));
				ImGui::PopStyleColor();

				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip(
						"This is a client's view of a run. An edit here changes that one\n"
						"client, is never sent, and is overwritten the next time the server\n"
						"replicates this row. Edit the scene itself to change every client."
					);
				}
			}

			// Only the first cloud under `Lighting` is drawn, so a second one, or
			// one anywhere else, would otherwise look broken with no explanation.
			if (oneClass && store.Get<engine::scene::Clouds>(*primary) != nullptr &&
				engine::scene::EnvironmentOf(store).CloudInstance != *primary) {
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				ImGui::TextWrapped("not drawn: only the first cloud under Lighting is drawn");
				ImGui::PopStyleColor();
			}

			// An old child answers for the settings below, which would otherwise seem to come
			// from nowhere.
			static const ClassId LIGHTING = Classes::Find(Name("Lighting"));
			if (oneClass && primaryClass == LIGHTING) {
				const Entity holder = engine::scene::RaytraceOptionsHolder(store, *primary);
				if (holder != *primary) {
					ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
					ImGui::TextWrapped(
						"ray tracing settings are those of %s", store.GetFullName(holder).c_str()
					);
					ImGui::PopStyleColor();
				}
			}

			ImGui::Separator();

			if (Selection.size() == 1 && CoatOf(store, *primary) && ImGui::Button("Edit strands"))
				OpenStrandEditor();
			if (Selection.size() == 1 && primaryClass == engine::scene::MaterialClass() &&
				engine::scene::ScatterOf(store, *primary) && ImGui::Button("Edit biomes"))
				OpenBiomeEditor();
			if (Selection.size() == 1 && (primaryClass == engine::scene::LightProbeVolumeClass() ||
										  primaryClass == engine::scene::ReflectionProbeClass()))
				DrawLightProbeBake(store, *primary);
			if (Selection.size() == 1 && store.Has<engine::scene::TerrainPlanet>(*primary) &&
				ImGui::Button("Bake planet"))
				OpenPlanetPanel();

			// A material graph's document is edited like a shader's source.
			if (Selection.size() == 1 && oneClass &&
				(primaryClass == engine::scene::ShaderScriptClass() ||
				 primaryClass == engine::scene::MaterialGraphClass())) {
				if (const engine::scene::ShaderSource *source =
						store.Get<engine::scene::ShaderSource>(*primary)) {
					selectedShader = SelectedShader{*primary, *source, store.InstanceNameOf(*primary)};
				}
			}

			const std::vector<SelectionPropertyGroup> groups = BuildTaggedPropertySelection(store, Selection);

			for (const auto &group : groups) {
				std::string heading(Label(group.PropertiesTag));
				if (group.Applicable != Selection.size()) {
					heading += " (" + std::to_string(group.Applicable) + " of " +
							   std::to_string(Selection.size()) + ")";
				}

				heading += "###properties-tag-" + std::string(group.PropertiesTag.Text());
				const bool matches = std::any_of(group.Rows.begin(), group.Rows.end(), [&](const auto &row) {
					int score = 0;
					return PropertyFilter.empty() ||
						   FuzzyMatch(PropertyFilter, Label(row.Descriptor->Name), score);
				});
				if (!matches || !ImGui::CollapsingHeader(heading.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
					continue;
				}

				if (!ImGui::BeginTable(
						Label(group.PropertiesTag),
						2,
						ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg
					)) {
					continue;
				}

				ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.42f);
				ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.58f);

				for (const SelectionPropertyRow &row : group.Rows) {
					const PropertyDescriptor *descriptor = row.Descriptor;
					if (descriptor == nullptr || (row.Owner == engine::scene::ImageGraphClass() &&
												  descriptor->Name == Name("Inputs"))) {
						continue;
					}
					if (!PropertyFilter.empty()) {
						int score = 0;
						if (!FuzzyMatch(PropertyFilter, Label(descriptor->Name), score)) {
							continue;
						}
					}
					const std::optional<size_t> lodDistanceLevel = descriptor->Type == PropertyType::Float
																	   ? LodDistanceLevel(descriptor->Name)
																	   : std::nullopt;
					PropertyValue value = row.Value;
					bool mixed = row.Mixed;
					if (lodDistanceLevel) {
						mixed = false;
						size_t resolved = 0;
						for (const Entity instance : Selection) {
							if (!store.Alive(instance) ||
								!SelectionPropertyApplies(
									store.ClassOf(instance), row.Owner, descriptor->Name, descriptor->Type
								)) {
								continue;
							}
							PropertyValue effective;
							effective.Type = PropertyType::Float;
							effective.Float = EffectiveLodDistanceBands(
								store.Get<engine::scene::LODSettings>(instance), LodMinimumDistances(Prefs)
							)[*lodDistanceLevel];
							if (resolved == 0) {
								value = effective;
							} else if (!engine::game::ValuesEqual(value, effective)) {
								mixed = true;
							}
							resolved++;
						}
					}
					const bool readable = row.Readable != 0;

					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted(Label(descriptor->Name));
					DescriptionTooltip(descriptor->Description);

					ImGui::TableSetColumnIndex(1);
					// Active widget state belongs to the complete selected set and world.
					ImGui::PushID(static_cast<int>(selectionContext));
					ImGui::PushID(static_cast<int>(selectionContext >> 32U));
					ImGui::PushID(static_cast<int>(PropertyWidgetEpoch));
					ImGui::PushID(static_cast<int>(row.Owner.Index));
					ImGui::PushID(group.PropertiesTag.Id());
					ImGui::PushID(Label(descriptor->Name));
					ImGui::SetNextItemWidth(-1.0f);

					if (!readable) {
						// The instance does not carry what the getter reads.
						// Shown as unavailable rather than hidden, because a
						// property that vanishes from the list when a part is
						// anchored reads as the editor losing it.
						ImGui::TextDisabled("-");
						ImGui::PopID();
						ImGui::PopID();
						ImGui::PopID();
						ImGui::PopID();
						ImGui::PopID();
						ImGui::PopID();
						continue;
					}

					const bool locked = !descriptor->Writable;
					ImGui::BeginDisabled(locked);

					PropertyValue changed = value;
					bool wrote = false;
					const std::optional<RenderEffectStage> effectStage = RenderEffectStageOf(*descriptor);

					if (mixed && descriptor->Type != PropertyType::Reference &&
						descriptor->Type != PropertyType::Opaque) {
						// A mixed selection has no truthful primary value. An empty
						// field says that directly and accepts the same textual form a
						// scene file does; once valid, the one value is written to every
						// selected instance that actually declares this property.
						if (effectStage) {
							const std::vector<Name> &choices = *effectStage == RenderEffectStage::Compute
																   ? effectChoices.Compute
																   : effectChoices.PostProcess;
							wrote = DrawRenderEffectNode(changed.Name, choices, true);
						} else {
							std::string text;
							TextField("##v", text);
							if (ImGui::IsItemDeactivatedAfterEdit()) {
								PropertyValue parsed;
								std::string reason;
								if (ParseValue(descriptor->Type, text, parsed, reason)) {
									changed = parsed;
									wrote = true;
								}
							}
							if (ImGui::IsItemHovered()) {
								ImGui::SetTooltip("selected instances have different values");
							}
						}
						ImGui::EndDisabled();
						if (wrote && !locked) {
							edit.Property = descriptor->Name;
							edit.Owner = row.Owner;
							edit.Type = descriptor->Type;
							edit.Value = changed;
							edit.Wanted = true;
						}
						ImGui::PopID();
						ImGui::PopID();
						ImGui::PopID();
						ImGui::PopID();
						ImGui::PopID();
						ImGui::PopID();
						continue;
					}

					switch (descriptor->Type) {
					case PropertyType::Bool:
						wrote = ImGui::Checkbox("##v", &changed.Bool);
						break;

					case PropertyType::Int32:
						if (descriptor->Name == UpscaleTargetProperty())
							wrote = DrawUpscaleTarget("##v", changed.Int32, {});
						else
							wrote = ImGui::DragInt("##v", &changed.Int32);
						break;

					case PropertyType::Int64:
						wrote = ImGui::InputScalar("##v", ImGuiDataType_S64, &changed.Int64);
						break;

					case PropertyType::Float:
						if (IsAutomaticLodRatioProperty(descriptor->Spelling)) {
							// The pending drag belongs to the selected world and primary
							// entity. A new selection must not inherit an old mouse-up.
							ImGui::PushID(SelectionWorld.Index);
							ImGui::PushID(static_cast<int>(primary->Id));
							ImGui::PushID(static_cast<int>(primary->Id >> 32U));
							wrote = DrawAutomaticLodRatio(changed.Float);
							ImGui::PopID();
							ImGui::PopID();
							ImGui::PopID();
							if (ImGui::IsItemHovered()) {
								ImGui::SetTooltip(
									"Fraction of source triangles retained when generating this LOD.\n"
									"0.40 keeps about 40%%. Distance thresholds are in Studio Preferences."
								);
							}
						} else if (descriptor->Name == UpscaleScaleProperty()) {
							const auto *upscale = store.Get<engine::scene::UpscaleOptions>(*primary);
							wrote = DrawRenderScale(
								"##v",
								changed.Float,
								upscale == nullptr ? engine::scene::Upscaler::Default : upscale->Method,
								0,
								{}
							);
						} else {
							wrote = ImGui::DragFloat("##v", &changed.Float, StepFor(changed.Float));
						}
						break;

					case PropertyType::Double:
						wrote = ImGui::InputScalar(
							"##v", ImGuiDataType_Double, &changed.Double, nullptr, nullptr, "%.17g"
						);
						break;

					case PropertyType::Vector3: {
						float parts[3]{changed.Vector3.X, changed.Vector3.Y, changed.Vector3.Z};
						if (ImGui::DragFloat3("##v", parts, StepFor(parts[0]))) {
							changed.Vector3 = engine::core::Vector3{parts[0], parts[1], parts[2]};
							wrote = true;
						}
						break;
					}

					case PropertyType::Color3: {
						float parts[3]{changed.Color3.R, changed.Color3.G, changed.Color3.B};
						if (ImGui::ColorEdit3("##v", parts, ImGuiColorEditFlags_Float)) {
							changed.Color3 = engine::core::Color3{parts[0], parts[1], parts[2]};
							wrote = true;
						}
						break;
					}

					case PropertyType::CFrame:
						wrote = DrawTransform(changed.CFrame);
						break;

					case PropertyType::Vector2: {
						float parts[2]{changed.Vector2.X, changed.Vector2.Y};
						if (ImGui::DragFloat2("##v", parts, StepFor(parts[0]))) {
							changed.Vector2 = engine::core::Vector2{parts[0], parts[1]};
							wrote = true;
						}
						break;
					}

					case PropertyType::UDim: {
						// **Scale and offset get different steps.** Scale is
						// a fraction, so a drag in whole numbers moves it
						// past the parent in one pixel of mouse travel;
						// offset is pixels and a hundredth of one is a drag
						// that never arrives. Two controls rather than a
						// `DragFloat2` is what buys the two steps.
						float scale = changed.UDim.Scale;
						float offset = changed.UDim.Offset;
						const float half = ImGui::GetContentRegionAvail().x * 0.5f - 2.0f;

						ImGui::SetNextItemWidth(half);
						if (ImGui::DragFloat("##s", &scale, 0.01f)) {
							changed.UDim.Scale = scale;
							wrote = true;
						}
						ImGui::SameLine(0.0f, 4.0f);
						ImGui::SetNextItemWidth(half);
						if (ImGui::DragFloat("##o", &offset, 1.0f, 0.0f, 0.0f, "%.0f")) {
							changed.UDim.Offset = offset;
							wrote = true;
						}
						break;
					}

					case PropertyType::UDim2: {
						// Two rows of the pair above, X then Y - which is
						// the shape Roblox's own property grid uses, and the
						// one an author reading `UDim2.new(0.5, -8, 0, 24)`
						// already has in their head.
						const float half = ImGui::GetContentRegionAvail().x * 0.5f - 2.0f;
						float axes[4]{
							changed.UDim2.X.Scale,
							changed.UDim2.X.Offset,
							changed.UDim2.Y.Scale,
							changed.UDim2.Y.Offset,
						};

						ImGui::SetNextItemWidth(half);
						if (ImGui::DragFloat("##xs", &axes[0], 0.01f)) {
							wrote = true;
						}
						ImGui::SameLine(0.0f, 4.0f);
						ImGui::SetNextItemWidth(half);
						if (ImGui::DragFloat("##xo", &axes[1], 1.0f, 0.0f, 0.0f, "%.0f")) {
							wrote = true;
						}
						ImGui::SetNextItemWidth(half);
						if (ImGui::DragFloat("##ys", &axes[2], 0.01f)) {
							wrote = true;
						}
						ImGui::SameLine(0.0f, 4.0f);
						ImGui::SetNextItemWidth(half);
						if (ImGui::DragFloat("##yo", &axes[3], 1.0f, 0.0f, 0.0f, "%.0f")) {
							wrote = true;
						}

						if (wrote) {
							changed.UDim2 = engine::core::UDim2{axes[0], axes[1], axes[2], axes[3]};
						}
						break;
					}

					case PropertyType::Rect: {
						// Four pixel offsets into an image, so one step and
						// one control. `%.0f` because a fractional texel in
						// a slice centre is an author's typo rather than an
						// intent.
						float parts[4]{
							changed.Rect.Min.X,
							changed.Rect.Min.Y,
							changed.Rect.Max.X,
							changed.Rect.Max.Y,
						};
						if (ImGui::DragFloat4("##v", parts, 1.0f, 0.0f, 0.0f, "%.0f")) {
							changed.Rect = engine::core::Rect{parts[0], parts[1], parts[2], parts[3]};
							wrote = true;
						}
						break;
					}

					case PropertyType::Ray: {
						// The origin above the direction.
						engine::core::Vector3 *const halves[]{&changed.Ray.Origin, &changed.Ray.Direction};
						for (engine::core::Vector3 *half : halves) {
							float parts[3]{half->X, half->Y, half->Z};
							ImGui::SetNextItemWidth(-FLT_MIN);
							ImGui::PushID(half);
							if (ImGui::DragFloat3("##v", parts, 0.1f)) {
								*half = {parts[0], parts[1], parts[2]};
								wrote = true;
							}
							ImGui::PopID();
						}
						break;
					}

					case PropertyType::Enum: {
						// **The registered set, not a text field.** That is
						// the whole reason `PropertyType::Enum` exists: a
						// typed `AlphaMode = "Clipp"` is refused where it
						// was written rather than landing in the component
						// and surfacing as a part drawn with the default.
						// A combo makes the typo impossible rather than
						// caught.
						// **Asked for inside the open combo, not beside it.**
						// `MembersOf` takes the enum registry's lock and
						// returns its member list *by value*, and the list is
						// read nowhere else - so a closed combo, which is
						// every combo on almost every frame, paid a lock and
						// a heap allocation per enum row for a vector it
						// threw away.
						if (NamesFrame(*descriptor)) {
							wrote = DrawRenderingProfile(*descriptor, changed.Name, RenderingProfiles);
							break;
						}
						const char *current = changed.Name.IsValid() ? Label(changed.Name) : "";
						if (ImGui::BeginCombo("##v", current)) {
							const std::vector<Name> members =
								engine::ecs::EnumTable::MembersOf(descriptor->EnumName);
							for (const Name member : members) {
								if (ImGui::Selectable(Label(member), member == changed.Name)) {
									changed.Name = member;
									wrote = true;
								}
							}
							ImGui::EndCombo();
						}
						break;
					}

					case PropertyType::Name: {
						if (effectStage) {
							const std::vector<Name> &choices = *effectStage == RenderEffectStage::Compute
																   ? effectChoices.Compute
																   : effectChoices.PostProcess;
							wrote = DrawRenderEffectNode(changed.Name, choices);
							break;
						}
						std::string text =
							changed.Name.IsValid() ? std::string(Label(changed.Name)) : std::string{};

						// **A picker for the handful of properties that name
						// content, and a plain field for every other `Name`.**
						// `MeshId`, `ColorMap`, `Texture`, `SoundId` and `Image`
						// take a string a publisher wrote - rule 4 - and getting
						// one wrong has no visible failure: an unknown mesh draws
						// the missing-mesh marker, which is also what a mesh that
						// has not streamed in yet looks like. Every other `Name`
						// property is an ordinary label, and a modal over one
						// would be a dialog in the way.
						const engine::assets::AssetKind content =
							ContentKindOfProperty(row.Owner, descriptor->Spelling);

						if (content == engine::assets::AssetKind::Unknown) {
							if (TextField("##v", text)) {
								changed.Name = text.empty() ? Name{} : Name(text);
								wrote = true;
							}
							break;
						}

						// **The field stays, narrowed.** Somebody who knows the
						// name should still be able to paste it, and a property
						// only settable through a modal would be one a script can
						// write and a person cannot.
						const float browse = engine::ui::Scaled(28.0f);
						const bool image = content == engine::assets::AssetKind::Texture;
						const float graphButton = image ? ImGui::GetFrameHeight() : 0.0f;
						ImGui::SetNextItemWidth(
							-(browse + ImGui::GetStyle().ItemSpacing.x +
							  (image ? graphButton + ImGui::GetStyle().ItemSpacing.x : 0.0f))
						);
						if (TextField("##v", text)) {
							changed.Name = text.empty() ? Name{} : Name(text);
							wrote = true;
						}

						ImGui::SameLine();
						if (ImGui::Button("...", ImVec2(browse, 0.0f)) && !locked) {
							// **Opened after the loop rather than here.** An
							// `OpenPopup` inside the table is inside this
							// property's `PushID`, so its id would not be the one
							// `BeginPopupModal` computes at the window's root, and
							// the popup would never appear. Recorded here and
							// opened where the modal is drawn.
							PickerWanted = true;
							PickerKind = content;
							PickerProperty = descriptor->Name;
							PickerWorld = SelectionWorld;
							PickerStoreIdentity = store.Identity();
							PickerSelection = Selection;
							PickerOwner = row.Owner;
							PickerType = descriptor->Type;
							PickerChoice = text;
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("choose from the content store");
						}
						if (image) {
							ImGui::SameLine();
							if (DrawGraphIconButton(graphButton) && !locked)
								OpenImageComposerFor(descriptor->Spelling, text);
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip("compose this image with a saved graph");
						}
						break;
					}

					case PropertyType::String:
						// **The same widget as `Name` and a different
						// meaning**, which is the whole of the distinction
						// showing up in the one place a person can see it:
						// the field is edited character by character, and
						// each keystroke used to intern a string that never
						// went away. Typing a sentence into a `Name`
						// property leaks it a letter at a time.
						if (TextField("##v", changed.String)) {
							wrote = true;
						}
						break;

					case PropertyType::Reference:
						wrote = DrawReference(store, changed.Reference, descriptor->ReferenceClass);
						break;

					case PropertyType::NumberRange: {
						float parts[2]{changed.NumberRange.Minimum, changed.NumberRange.Maximum};
						if (ImGui::DragFloat2("##v", parts, StepFor(parts[1]))) {
							// **Not clamped so the minimum stays below the
							// maximum.** Dragging either handle past the other
							// is how a person *inverts* a range, and a widget
							// that silently pushed the other end along would
							// make that impossible to express and impossible
							// to notice. `game::ParseValue` refuses to reorder
							// for the same reason.
							changed.NumberRange = engine::core::NumberRange{parts[0], parts[1]};
							wrote = true;
						}
						break;
					}

					// Commit a complete curve so partial keypoints never reach the store.
					case PropertyType::NumberSequence:
					case PropertyType::ColorSequence: {
						FieldDescriptor field{};
						field.Type = descriptor->Type;
						std::string draft;
						wrote = DrawSchemaValue(store, field, changed, draft);
						break;
					}

					case PropertyType::Opaque:
						ImGui::TextDisabled("(not readable as a value)");
						break;
					}
					if (lodDistanceLevel && ImGui::IsItemHovered()) {
						ImGui::SetTooltip(
							"Defaults apply until all three per-item distances are positive and ordered."
						);
					}

					ImGui::EndDisabled();

					if (wrote && !locked) {
						// Recorded rather than applied. Writing here works for
						// one instance and not for a multi-selection, and doing
						// it in two places is how the two get different rules.
						edit.Property = descriptor->Name;
						edit.Owner = row.Owner;
						edit.Type = descriptor->Type;
						edit.Value = changed;
						const bool dragType = descriptor->Type == PropertyType::Int32 ||
											  descriptor->Type == PropertyType::Float ||
											  descriptor->Type == PropertyType::Vector3 ||
											  descriptor->Type == PropertyType::Vector2 ||
											  descriptor->Type == PropertyType::UDim ||
											  descriptor->Type == PropertyType::UDim2 ||
											  descriptor->Type == PropertyType::Rect ||
											  descriptor->Type == PropertyType::Ray ||
											  descriptor->Type == PropertyType::NumberRange ||
											  descriptor->Type == PropertyType::Color3;
						if (dragType && ImGui::IsMouseDown(ImGuiMouseButton_Left))
							edit.GestureWidget = ImGui::GetActiveID();
						edit.Wanted = true;
					}

					ImGui::PopID();
					ImGui::PopID();
					ImGui::PopID();
					ImGui::PopID();
					ImGui::PopID();
					ImGui::PopID();
				}

				ImGui::EndTable();
			}
			const uint64_t context = PropertyWidgetEpoch;
			if (CollectionTagContext != context) {
				CollectionTagContext = context;
				CollectionTagEditing = false;
				CollectionTagDraft.clear();
				CollectionTagOriginal = Name{};
				CollectionTagFocus = false;
			}
			ImGui::PushID(static_cast<int>(context));
			tagEdit = DrawCollectionTags(
				store,
				Selection,
				CollectionTagDraft,
				CollectionTagOriginal,
				CollectionTagEditing,
				CollectionTagFocus
			);
			ImGui::PopID();
			if (Selection.size() == 1 && store.Get<engine::scene::ImageGraph>(Selection.front()) != nullptr)
				DrawImageGraphInstanceInputs(store, Selection.front());
			if (Selection.size() == 1) simulation = GatherSimulationSection(store, Selection.front());
		});
		// A replica has no tier rows; its authority keeps the same entity ids.
		if (simulation.Humanoid != NULL_ENTITY && !simulation.Tier && IsReplicaWorld(SelectionWorld)) {
			Universe->Enter(VisualWorldOf(SelectionWorld), [&](Store &store) {
				if (const auto *row = engine::scene::FidelityOf(store, simulation.Humanoid)) {
					simulation.Tier = *row;
					simulation.FromAuthority = true;
				}
			});
		}
		// Nor does it know what a search found: only the clip it led to is sent.
		if (!simulation.Motion.Matchers.empty() && Selection.size() == 1 && IsReplicaWorld(SelectionWorld)) {
			Universe->Enter(VisualWorldOf(SelectionWorld), [&](Store &store) {
				for (const MatcherEntry &found : InspectMotion(store, Selection.front()).Matchers)
					for (MatcherEntry &shown : simulation.Motion.Matchers)
						if (shown.Matcher == found.Matcher && shown.State.Searches == 0)
							shown.State = found.State;
			});
		}
		DrawSimulationSection(simulation);
		if (selectedShader) {
			DrawShaderCapabilities(selectedShader->Instance, selectedShader->Source, selectedShader->Label);
		}

		// **Drawn at the window's root, which is the only place its id
		// matches the `OpenPopup` beside it.** See the `...` button for why
		// the open is deferred rather than done where it is clicked.
		if (PickerWanted) {
			ImGui::OpenPopup(ASSET_PICKER);
			PickerWanted = false;
		}

		if (DrawAssetPicker(ASSET_PICKER, PickerKind, PickerChoice) && PickerProperty.IsValid()) {
			// A modal can outlive a plugin selection change or a world replacement.
			// Never apply its result to the new target.
			if (PickerWorld == SelectionWorld && PickerStoreIdentity == selectionStoreIdentity &&
				PickerSelection == Selection) {
				edit.Property = PickerProperty;
				edit.Owner = PickerOwner;
				edit.Type = PickerType;
				edit.Value = ChosenContentValue(PickerType, PickerChoice);
				edit.Wanted = true;
			}
			PickerProperty = Name{};
			PickerOwner = ClassId{};
			PickerSelection.clear();
		}
		if (!ImGui::IsPopupOpen(ASSET_PICKER)) {
			PickerProperty = Name{};
			PickerOwner = ClassId{};
			PickerSelection.clear();
		}

		ImGui::End();

		if (tagEdit.Wanted) {
			const WorldId world = SelectionWorld;
			const std::vector<Entity> selected = Selection;
			const auto *universe = Universe.get();
			auto *commands = Commands.get();
			bool applicable = false;
			Universe->Enter(world, [&](Store &store) {
				applicable = CanApplyCollectionTagEdit(store, selected, tagEdit);
			});
			std::optional<std::string> recording;
			if (applicable && authoritative && Commands != nullptr) {
				recording = Commands->TryBeginRecording("Collection Tags");
				if (!recording) applicable = false;
			}
			if (Universe.get() != universe || Commands.get() != commands) applicable = false;
			if (applicable && recording && !commands->IsRecordingInProgress(*recording)) applicable = false;
			bool changed = false;
			if (applicable) {
				Universe->Enter(world, [&](Store &store) {
					changed = ApplyCollectionTagEdit(
						store, world, selected, tagEdit, authoritative ? Commands.get() : nullptr
					);
				});
			}
			if (recording && Commands.get() == commands)
				Commands->FinishRecording(*recording, FinishOperation::Commit);
			if (changed && authoritative) MarkModified();
		}

		if (!edit.Wanted) {
			return;
		}

		// One edit may change several properties on several instances, but is one
		// undo step. Publish only after the world entry has returned.
		std::optional<CommandLog::Batch> batch;
		CommandLog *const gestureLog = Commands.get();
		bool continueGesture = edit.GestureWidget != 0 && PropertyGestureWidget == edit.GestureWidget &&
							   PropertyGestureLog == gestureLog &&
							   PropertyGestureStore == selectionStoreIdentity &&
							   PropertyGestureContext == selectionContext;
		if (continueGesture && PropertyGestureWaypoint != 0) {
			// Unrecorded writes must split the gesture too, including non-primary
			// instances and coupled properties from earlier movement frames.
			Universe->Enter(SelectionWorld, [&](Store &store) {
				for (const PropertyGestureValue &witness : PropertyGestureValues) {
					const auto [world, instance] = gestureLog->ResolveBinding(witness.Subject);
					if (world != SelectionWorld || !store.Alive(instance) ||
						std::find(Selection.begin(), Selection.end(), instance) == Selection.end()) {
						continueGesture = false;
						return;
					}
					const auto &properties = Classes::Describe(store.ClassOf(instance)).Properties;
					const auto descriptor =
						std::find_if(properties.begin(), properties.end(), [&](const auto &property) {
							return property.Name == witness.Property;
						});
					PropertyValue current;
					if (descriptor == properties.end() ||
						!ReadProperty(store, instance, *descriptor, current) ||
						!engine::game::ValuesEqual(current, witness.After)) {
						continueGesture = false;
						return;
					}
				}
			});
		}
		if (gestureLog != nullptr)
			batch.emplace(
				*gestureLog,
				authoritative,
				continueGesture ? PropertyGestureWaypoint : 0,
				continueGesture ? PropertyGestureRevision : 0
			);
		const uint64_t gestureWaypoint = batch ? batch->Waypoint() : 0;
		Universe->Enter(SelectionWorld, [&](Store &store) {
			for (const Entity instance : Selection) {
				if (!store.Alive(instance)) {
					continue;
				}

				const ClassId klass = store.ClassOf(instance);
				if (!klass.IsValid()) {
					continue;
				}

				if (!SelectionPropertyApplies(klass, edit.Owner, edit.Property, edit.Type)) {
					continue;
				}
				const auto writeProperty = [&](const PropertyDescriptor &descriptor,
											   const PropertyValue &value) {
					// **One command per instance, because the write is per
					// instance.** A multi-selection whose members held
					// different values before cannot be reversed by one
					// entry carrying one "before" - undo would give every
					// one of them whatever the first happened to have.
					if (WriteRecorded(
							store,
							SelectionWorld,
							instance,
							descriptor,
							value,
							"Set " + std::string(Label(descriptor.Name)),
							authoritative ? Commands.get() : nullptr
						) &&
						authoritative)
						MarkModified();
				};

				const std::span<const PropertyDescriptor> properties = Classes::Describe(klass).Properties;
				if (edit.Type == PropertyType::Float) {
					if (const std::optional<size_t> level = LodDistanceLevel(edit.Property)) {
						const std::array<float, 3> bands = EditedLodDistanceBands(
							store.Get<engine::scene::LODSettings>(instance),
							LodMinimumDistances(Prefs),
							*level,
							edit.Value.Float
						);
						for (const PropertyDescriptor &descriptor : properties) {
							const std::optional<size_t> propertyLevel = LodDistanceLevel(descriptor.Name);
							if (!propertyLevel || descriptor.Type != PropertyType::Float) {
								continue;
							}
							PropertyValue value;
							value.Type = PropertyType::Float;
							value.Float = bands[*propertyLevel];
							writeProperty(descriptor, value);
						}
						continue;
					}
				}
				for (const PropertyDescriptor &descriptor : properties) {
					if (descriptor.Name != edit.Property || descriptor.Type != edit.Type) {
						continue;
					}
					writeProperty(descriptor, edit.Value);
					break;
				}
			}
		});
		std::vector<PropertyGestureValue> witnesses;
		if (gestureWaypoint != 0) {
			if (continueGesture && gestureWaypoint == PropertyGestureWaypoint)
				witnesses = PropertyGestureValues;
			for (const Command &command : gestureLog->BatchSnapshot) {
				if (command.Kind != CommandKind::Property || command.World != SelectionWorld) {
					witnesses.clear();
					break;
				}
				const auto found = std::find_if(witnesses.begin(), witnesses.end(), [&](const auto &witness) {
					return witness.Subject == command.Subject && witness.Property == command.Property;
				});
				if (found == witnesses.end())
					witnesses.push_back({command.Subject, command.Property, command.After});
				else
					found->After = command.After;
			}
		}
		const uint64_t revisionBeforePublish = gestureLog != nullptr ? gestureLog->Revision : 0;
		if (batch) batch->Finish();
		const bool unchanged = Commands.get() == gestureLog &&
							   (gestureLog == nullptr || gestureLog->Revision == revisionBeforePublish);
		PropertyGestureWaypoint =
			edit.GestureWidget != 0 && unchanged && !witnesses.empty() ? gestureWaypoint : 0;
		PropertyGestureValues =
			PropertyGestureWaypoint != 0 ? std::move(witnesses) : std::vector<PropertyGestureValue>{};
		PropertyGestureRevision = unchanged && gestureLog != nullptr ? gestureLog->Revision : 0;
		PropertyGestureWidget = edit.GestureWidget;
		PropertyGestureStore = selectionStoreIdentity;
		PropertyGestureContext = selectionContext;
		PropertyGestureLog = gestureLog;
	}

	void ComponentPanelLayout::Refresh(const Store &store, Entity instance) {
		const std::span<const ComponentId> attached = store.ComponentsOf(instance);
		const ClassId instanceClass = store.ClassOf(instance);
		if (Class == instanceClass && ClassesRevision == Classes::Revision() &&
			SchemasRevision == Schemas::Revision() &&
			std::equal(Attached.begin(), Attached.end(), attached.begin(), attached.end())) {
			return;
		}
		Class = instanceClass;
		ClassesRevision = Classes::Revision();
		SchemasRevision = Schemas::Revision();
		Attached.assign(attached.begin(), attached.end());
		Attachable = AttachableComponents(store, instance);

		HasExposedFields = false;
		Properties.assign(Attached.size(), {});
		const std::span<const PropertyDescriptor> properties = store.PropertiesOf(instance);
		for (size_t place = 0; place < Attached.size(); place++) {
			const ComponentId component = Attached[place];
			if (const Schema *schema = Schemas::Of(component); schema != nullptr) {
				HasExposedFields |= std::any_of(
					schema->Fields().begin(), schema->Fields().end(), [](const FieldDescriptor &field) {
						return field.Exposed;
					}
				);
			}
			// The Image Composer edits a graph's inputs, not a text field.
			const bool imageGraph = component == Components::Of<engine::scene::ImageGraph>();
			for (size_t index = 0; index < properties.size(); index++) {
				const PropertyDescriptor &property = properties[index];
				if (property.Reads == nullptr || !property.Reads->Contains(component) ||
					(imageGraph && property.Spelling == "Inputs"))
					continue;
				Properties[place].push_back(static_cast<uint32_t>(index));
			}
		}
	}

	void Editor::DrawComponents() {
		if (!ShowComponents) {
			return;
		}

		if (!BeginPanel("Components", &ShowComponents)) {
			ImGui::End();
			return;
		}
		const uint32_t componentFrame = static_cast<uint32_t>(ImGui::GetFrameCount());
		if (componentFrame - ComponentDraftFrame > 1) {
			ComponentDraftWorld = {};
			ComponentDraftEpoch++;
			ComponentConfigDrafts.clear();
		}
		ComponentDraftFrame = componentFrame;

		if (Selection.empty() || !SelectionWorld.IsValid()) {
			if (ComponentDraftWorld.IsValid()) {
				ComponentDraftWorld = {};
				ComponentDraftEntity = 0;
				ComponentDraftEpoch++;
				ComponentConfigDrafts.clear();
			}
			ImGui::TextDisabled("nothing selected");
			ImGui::End();
			return;
		}

		ImGui::SetNextItemWidth(-1.0f);
		TextField("##component-filter", ComponentFilter, "filter components");
		ImGui::Separator();

		struct ComponentEdit {
			ComponentId Component;
			Name Field;
			PropertyValue Value;
			bool Wanted = false;
		};
		ComponentEdit componentEdit;
		struct PropertyEdit {
			Name Property;
			ClassId Owner;
			PropertyValue Value;
		};
		std::optional<PropertyEdit> propertyEdit;
		std::optional<ComponentId> attachComponent;
		const bool authoritative = AuthorityOf(SelectionWorld) == EditAuthority::Authoritative;
		const engine::world::WorldSettings worldSettings = Universe->SettingsOf(SelectionWorld);
		const render_pipeline::EffectNodes &effectChoices =
			State->RenderEffects.For(RenderingProfiles, worldSettings.RenderingProfile);
		std::optional<PanelProjection> focusedProjection;
		if (FocusedViewport < Overlays.size() && ViewportWorld(FocusedViewport) == SelectionWorld) {
			// ProjectionFor may enter a replica world. Finish that work before the
			// inspector enters its selected world, because Universe::Enter forbids nesting.
			focusedProjection = ProjectionFor(FocusedViewport);
		}

		Universe->Enter(SelectionWorld, [&](Store &store) {
			const Entity instance = Selection.front();
			if (!store.Alive(instance)) {
				ImGui::TextDisabled("the selection is gone");
				return;
			}
			if (ComponentDraftWorld != SelectionWorld || ComponentDraftEntity != instance.Id ||
				ComponentDraftSelectionRevision != SelectionChangeRevision ||
				ComponentDraftStoreIdentity != store.Identity()) {
				ComponentDraftWorld = SelectionWorld;
				ComponentDraftEntity = instance.Id;
				ComponentDraftSelectionRevision = SelectionChangeRevision;
				ComponentDraftStoreIdentity = store.Identity();
				ComponentDraftEpoch++;
				ComponentConfigDrafts.clear();
			}

			ComponentPanelLayout &listed = State->ComponentLayout;
			listed.Refresh(store, instance);
			detail::ClippedRows &clipped = State->ComponentRows;
			clipped.Begin(ComponentDraftEpoch);
			// A component, a name in it, and which of its lists the row is in.
			enum class RowList : uint32_t { Fields, Exposed, Properties };
			const auto rowKey = [](ComponentId component, Name name, RowList list) {
				return (static_cast<uint64_t>(list) << 62U) | (uint64_t{component.Index} << 32U) | name.Id();
			};

			const auto drawFieldCells = [&](ComponentId component,
											const TypeDescriptor &componentType,
											const FieldDescriptor &field,
											const void *componentValue,
											bool qualified) {
				PropertyValue value;
				const bool readable = ReadSchemaValue(componentValue, field, value);
				const std::string key =
					std::string(componentType.Name.Text()) + "." + std::string(field.Spelling);

				ImGui::TableSetColumnIndex(0);
				ImGui::AlignTextToFramePadding();
				if (qualified) {
					ImGui::TextUnformatted(key.c_str());
				} else {
					ImGui::TextUnformatted(
						field.Spelling.data(), field.Spelling.data() + field.Spelling.size()
					);
				}
				if (ImGui::IsItemHovered()) {
					std::array<char, 128> layout{};
					std::snprintf(
						layout.data(),
						layout.size(),
						"%s, %s packing, %u bits at %u:%u",
						engine::ecs::Describe(field.Type),
						engine::ecs::Describe(field.Packing),
						field.StorageBits,
						field.Offset,
						field.BitOffset
					);
					DescriptionTooltip(field.Description, layout.data());
				}
				if (field.Exposed && !qualified) {
					ImGui::SameLine();
					ImGui::TextDisabled("[config]");
				}
				for (const std::string &tag : field.Tags) {
					ImGui::SameLine();
					ImGui::TextDisabled("[%s]", tag.c_str());
				}

				ImGui::TableSetColumnIndex(1);
				if (!readable) {
					ImGui::TextDisabled("unavailable");
					return;
				}
				ImGui::PushID(static_cast<int>(SelectionWorld.Index));
				ImGui::PushID(static_cast<int>(instance.Id));
				ImGui::PushID(static_cast<int>(instance.Id >> 32U));
				ImGui::PushID(static_cast<int>(ComponentDraftEpoch));
				ImGui::PushID(component.Index);
				ImGui::PushID(field.Name.Id());
				ImGui::SetNextItemWidth(-1.0f);
				const std::optional<RenderEffectStage> effectStage = RenderEffectStageOf(field.Name);
				const bool changed =
					effectStage ? DrawRenderEffectNode(
									  value.Name,
									  *effectStage == RenderEffectStage::Compute ? effectChoices.Compute
																				 : effectChoices.PostProcess
								  )
								: DrawSchemaValue(store, field, value, ComponentConfigDrafts[key]);
				if (changed) {
					componentEdit = ComponentEdit{component, field.Name, value, true};
				}
				ImGui::PopID();
				ImGui::PopID();
				ImGui::PopID();
				ImGui::PopID();
				ImGui::PopID();
				ImGui::PopID();
			};

			// A field with no value to show, or a component without storage, has no row.
			const auto drawFieldRow = [&](ComponentId component,
										  const TypeDescriptor &componentType,
										  const FieldDescriptor &field,
										  const void *componentValue,
										  bool qualified) {
				if (componentValue == nullptr || field.Type == PropertyType::Opaque) return;
				const RowList list = qualified ? RowList::Exposed : RowList::Fields;
				clipped.Row(rowKey(component, field.Name, list), [&] {
					drawFieldCells(component, componentType, field, componentValue, qualified);
				});
			};

			if (listed.HasExposedFields) {
				// Exposed fields stay above the folded component headers. This is the
				// quick-tuning surface the exposure bit promises rather than another
				// label on the same field inside the component.
				ImGui::SeparatorText("Exposed Configs");
				if (ImGui::BeginTable(
						"##exposed-component-fields",
						2,
						ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg
					)) {
					ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.42f);
					ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.58f);
					for (const ComponentId component : listed.Attached) {
						const Schema *schema = Schemas::Of(component);
						const void *componentValue = store.GetComponent(instance, component);
						if (schema == nullptr || componentValue == nullptr) {
							continue;
						}
						for (const FieldDescriptor &field : schema->Fields()) {
							if (field.Exposed) {
								drawFieldRow(
									component, Components::Describe(component), field, componentValue, true
								);
							}
						}
					}
					ImGui::EndTable();
				}
			}

			const std::span<const PropertyDescriptor> properties = store.PropertiesOf(instance);
			for (size_t place = 0; place < listed.Attached.size(); place++) {
				const ComponentId component = listed.Attached[place];
				if (!ShowHiddenComponents && Components::Hidden(component)) {
					continue;
				}
				const TypeDescriptor &descriptor = Components::Describe(component);
				int score = 0;
				if (!ComponentFilter.empty() && !FuzzyMatch(ComponentFilter, Label(descriptor.Name), score)) {
					continue;
				}

				ImGui::PushID(component.Index);
				const bool open =
					ImGui::CollapsingHeader(Label(descriptor.Name), ImGuiTreeNodeFlags_DefaultOpen);
				if (ImGui::IsItemHovered()) DescriptionTooltip(Components::Description(component));
				const auto drawBody = [&] {
					const void *componentValue = store.GetComponent(instance, component);
					ImGui::TextDisabled(
						"%s, %u bytes",
						descriptor.Kind == ComponentKind::Tag ? "tag" : "data",
						descriptor.Size
					);

					if (const Schema *schema = Schemas::Of(component); schema != nullptr) {
						uint32_t logicalBytes = 0;
						for (const FieldDescriptor &field : schema->Fields()) {
							logicalBytes += Schemas::SizeOf(field.Type);
						}
						if (logicalBytes != schema->Size()) {
							ImGui::TextDisabled(
								"packing: %u logical bytes -> %u resident bytes", logicalBytes, schema->Size()
							);
						}
						const std::vector<std::string> tags = schema->Tags();
						if (!tags.empty()) {
							ImGui::TextDisabled("tags:");
							for (const std::string &tag : tags) {
								ImGui::SameLine();
								ImGui::TextDisabled("[%s]", tag.c_str());
							}
						}
						if (ImGui::BeginTable(
								"##component-fields",
								2,
								ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg
							)) {
							ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.42f);
							ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.58f);
							for (const FieldDescriptor &field : schema->Fields()) {
								drawFieldRow(component, descriptor, field, componentValue, false);
							}
							ImGui::EndTable();
						}
					}

					if (ImGui::BeginTable(
							"##native-properties",
							2,
							ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg
						)) {
						ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.42f);
						ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.58f);
						const bool lodSettings = component == Components::Of<engine::scene::LODSettings>();
						const std::array<float, 3> lodDistanceBands =
							lodSettings ? EffectiveLodDistanceBands(
											  store.Get<engine::scene::LODSettings>(instance),
											  LodMinimumDistances(Prefs)
										  )
										: std::array<float, 3>{};
						const auto drawPropertyCells = [&](const PropertyDescriptor &property) {
							ImGui::TableSetColumnIndex(0);
							ImGui::AlignTextToFramePadding();
							ImGui::TextUnformatted(Label(property.Name));
							DescriptionTooltip(property.Description);
							ImGui::TableSetColumnIndex(1);
							PropertyValue value;
							if (!ReadProperty(store, instance, property, value)) {
								ImGui::TextDisabled("unavailable");
								return;
							}
							if (lodSettings && property.Type == PropertyType::Float) {
								if (property.Spelling == "Lod1Distance") {
									value.Float = lodDistanceBands[0];
								} else if (property.Spelling == "Lod2Distance") {
									value.Float = lodDistanceBands[1];
								} else if (property.Spelling == "Lod3Distance") {
									value.Float = lodDistanceBands[2];
								}
							}
							ImGui::PushID(static_cast<int>(SelectionWorld.Index));
							ImGui::PushID(static_cast<int>(instance.Id));
							ImGui::PushID(static_cast<int>(instance.Id >> 32U));
							ImGui::PushID(static_cast<int>(ComponentDraftEpoch));
							ImGui::PushID(property.Name.Id());
							ImGui::SetNextItemWidth(-1.0f);
							ImGui::BeginDisabled(!property.Writable);
							FieldDescriptor field{};
							field.Type = property.Type;
							field.Enum = property.EnumName;
							const std::string key = "property:" + std::string(property.Spelling);
							const std::optional<RenderEffectStage> effectStage =
								RenderEffectStageOf(property.Name);
							const bool changed =
								effectStage ? DrawRenderEffectNode(
												  value.Name,
												  *effectStage == RenderEffectStage::Compute
													  ? effectChoices.Compute
													  : effectChoices.PostProcess
											  )
								: NamesFrame(property)
									? DrawRenderingProfile(property, value.Name, RenderingProfiles)
									: DrawSchemaValue(store, field, value, ComponentConfigDrafts[key]);
							if (changed && property.Writable) {
								propertyEdit = PropertyEdit{
									property.Name,
									DeclaringPropertyClass(store.ClassOf(instance), property.Name),
									std::move(value)
								};
							}
							if (lodSettings && ImGui::IsItemHovered()) {
								ImGui::SetTooltip(
									"Defaults apply until all three per-item distances are positive and "
									"ordered."
								);
							}
							ImGui::EndDisabled();
							ImGui::PopID();
							ImGui::PopID();
							ImGui::PopID();
							ImGui::PopID();
							ImGui::PopID();
						};
						for (const uint32_t index : listed.Properties[place]) {
							const PropertyDescriptor &property = properties[index];
							clipped.Row(rowKey(component, property.Name, RowList::Properties), [&] {
								drawPropertyCells(property);
							});
						}
						const bool automaticLod = component == Components::Of<engine::scene::LODAuto>();
						const bool customLod = component == Components::Of<engine::scene::LODCustom>();
						if (automaticLod ||
							(customLod && store.Get<engine::scene::LODAuto>(instance) == nullptr)) {
							ImGui::TableNextRow();
							ImGui::TableSetColumnIndex(0);
							ImGui::AlignTextToFramePadding();
							ImGui::TextUnformatted("ActiveLOD");
							ImGui::TableSetColumnIndex(1);
							if (!focusedProjection) {
								ImGui::TextDisabled("unavailable");
							} else {
								const auto active = ActiveLodForViewport(
									store, instance, *focusedProjection, LodMinimumDistances(Prefs)
								);
								if (active) {
									ImGui::TextDisabled("%u", static_cast<unsigned>(*active));
								} else {
									ImGui::TextDisabled("unavailable");
								}
							}
						}
						ImGui::EndTable();
					}
				};
				// No field has the empty name, so the body's key is no row's.
				if (open) clipped.Block(rowKey(component, Name{}, RowList::Fields), drawBody);
				ImGui::PopID();
			}

			// The headers above show attached storage only. Storage this instance's
			// structural properties can attach, such as `LODAuto` on a fresh
			// `MeshPart` or a `Model`, is offered here so it can be added and then
			// edited in place like any other component.
			if (!listed.Attachable.empty()) {
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::BeginCombo("##attach-component", "Add component")) {
					for (const ComponentId component : listed.Attachable) {
						if (ImGui::Selectable(Label(Components::Describe(component).Name))) {
							attachComponent = component;
						}
					}
					ImGui::EndCombo();
				}
			}
		});

		bool modified = false;
		if (attachComponent) {
			std::optional<CommandLog::Batch> batch;
			if (Commands != nullptr) batch.emplace(*Commands, authoritative);
			Universe->Enter(SelectionWorld, [&](Store &store) {
				modified |= AttachComponent(
					store,
					SelectionWorld,
					Selection,
					*attachComponent,
					authoritative ? Commands.get() : nullptr
				);
			});
			if (batch) batch->Finish();
		}
		if (propertyEdit) {
			std::optional<CommandLog::Batch> batch;
			if (Commands != nullptr) batch.emplace(*Commands, authoritative);
			Universe->Enter(SelectionWorld, [&](Store &store) {
				for (const Entity instance : Selection) {
					if (!store.Alive(instance) || !SelectionPropertyApplies(
													  store.ClassOf(instance),
													  propertyEdit->Owner,
													  propertyEdit->Property,
													  propertyEdit->Value.Type
												  ))
						continue;
					const auto writeProperty = [&](const PropertyDescriptor &property,
												   const PropertyValue &value) {
						if (!WriteRecorded(
								store,
								SelectionWorld,
								instance,
								property,
								value,
								"Set " + std::string(property.Spelling),
								authoritative ? Commands.get() : nullptr
							))
							return;
						if (authoritative) MarkModified();
						modified = true;
					};

					if (propertyEdit->Value.Type == PropertyType::Float) {
						if (const std::optional<size_t> level = LodDistanceLevel(propertyEdit->Property)) {
							const std::array<float, 3> bands = EditedLodDistanceBands(
								store.Get<engine::scene::LODSettings>(instance),
								LodMinimumDistances(Prefs),
								*level,
								propertyEdit->Value.Float
							);
							for (const PropertyDescriptor &property : store.PropertiesOf(instance)) {
								const std::optional<size_t> propertyLevel = LodDistanceLevel(property.Name);
								if (!propertyLevel || property.Type != PropertyType::Float) {
									continue;
								}
								PropertyValue value;
								value.Type = PropertyType::Float;
								value.Float = bands[*propertyLevel];
								writeProperty(property, value);
							}
							continue;
						}
					}
					for (const auto &property : store.PropertiesOf(instance)) {
						if (property.Name != propertyEdit->Property) continue;
						writeProperty(property, propertyEdit->Value);
						break;
					}
				}
			});
			if (batch) batch->Finish();
		}
		if (componentEdit.Wanted) {
			Universe->Enter(SelectionWorld, [&](Store &store) {
				const Schema *schema = Schemas::Of(componentEdit.Component);
				if (schema == nullptr) {
					return;
				}
				const auto field = std::find_if(
					schema->Fields().begin(), schema->Fields().end(), [&](const FieldDescriptor &candidate) {
						return candidate.Name == componentEdit.Field;
					}
				);
				if (field == schema->Fields().end()) {
					return;
				}
				for (const Entity instance : Selection) {
					void *component = store.GetComponentMutable(instance, componentEdit.Component);
					modified |=
						component != nullptr && WriteSchemaValue(component, *field, componentEdit.Value);
				}
			});
		}
		if (modified && authoritative) {
			MarkModified();
		}

		ImGui::End();
	}
}
