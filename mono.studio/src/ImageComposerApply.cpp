#include "EditorState.hpp"
#include "ImageComposer.hpp"

#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/editable/ImageGraph.hpp>

#include <algorithm>
#include <chrono>
#include <imgui.h>
#include <studio/Assets.hpp>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <type_traits>

namespace studio {
	namespace {
		// Reads the current value of one image slot on every instance, refusing a
		// locked, missing or non-image slot so nothing is written unless all can be.
		bool CollectImageSlotWrites(
			engine::ecs::Store &store,
			std::span<const engine::ecs::Entity> instances,
			engine::core::Name property,
			bool authoritative,
			std::vector<ImageComposerWrite> &candidate,
			std::string &failure
		) {
			using namespace engine;
			if (!authoritative || instances.empty()) {
				failure = "select images in an editable scene";
				return false;
			}
			candidate.clear();
			for (const auto instance : instances) {
				if (!store.Alive(instance)) {
					failure = "selection no longer exists";
					return false;
				}
				const auto klass = store.ClassOf(instance);
				if (!klass.IsValid()) {
					failure = "selection has no image class";
					return false;
				}
				const auto &properties = ecs::Classes::Describe(klass).Properties;
				const auto descriptor =
					std::find_if(properties.begin(), properties.end(), [&](const auto &field) {
						return field.Name == property;
					});
				const auto *visual = store.Get<scene::Visual>(instance);
				if (descriptor == properties.end() || !descriptor->Writable ||
					descriptor->Type != ecs::PropertyType::Name ||
					ContentKindOfProperty(klass, descriptor->Spelling) != assets::AssetKind::Texture ||
					(visual != nullptr && visual->Locked)) {
					failure = "selection has no editable image slot";
					return false;
				}
				ImageComposerWrite write{.Instance = instance};
				if (!game::ReadProperty(store, instance, *descriptor, write.Before)) {
					failure = "could not read the selected image";
					return false;
				}
				candidate.push_back(std::move(write));
			}
			return true;
		}
		// Writes each After value, putting back the ones already written when one fails.
		bool WriteImageSlots(
			engine::ecs::Store &store, engine::core::Name property, std::vector<ImageComposerWrite> &candidate
		) {
			using namespace engine;
			const auto descriptorOf = [&](engine::ecs::Entity instance) {
				const auto &properties = ecs::Classes::Describe(store.ClassOf(instance)).Properties;
				return std::find_if(properties.begin(), properties.end(), [&](const auto &field) {
					return field.Name == property;
				});
			};
			for (size_t index = 0; index < candidate.size(); ++index) {
				if (game::WriteAuthoredProperty(
						store,
						candidate[index].Instance,
						*descriptorOf(candidate[index].Instance),
						candidate[index].After
					))
					continue;
				for (size_t prior = 0; prior < index; ++prior)
					(void)game::WriteAuthoredProperty(
						store,
						candidate[prior].Instance,
						*descriptorOf(candidate[prior].Instance),
						candidate[prior].Before
					);
				return false;
			}
			return true;
		}
	}

	bool ImageComposerNumericSlot(std::string_view property) {
		for (const std::string_view slot :
			 {"NormalMap", "RoughnessMap", "MetalnessMap", "OcclusionMap", "HeightMap", "PackedPbrMap"})
			if (property == slot) return true;
		return false;
	}

	bool ApplyImageComposerStatic(
		engine::ecs::Store &store,
		std::span<const engine::ecs::Entity> instances,
		engine::core::Name property,
		engine::core::Name texture,
		bool authoritative,
		std::vector<ImageComposerWrite> &writes,
		std::string &failure
	) {
		std::vector<ImageComposerWrite> candidate;
		if (!CollectImageSlotWrites(store, instances, property, authoritative, candidate, failure))
			return false;
		for (auto &write : candidate)
			write.After = ChosenContentValue(engine::ecs::PropertyType::Name, texture.Text());
		if (!WriteImageSlots(store, property, candidate)) {
			failure = "could not assign the texture";
			return false;
		}
		writes = std::move(candidate);
		failure.clear();
		return true;
	}

	bool ApplyImageComposerSelection(
		engine::ecs::Store &store,
		std::span<const engine::ecs::Entity> instances,
		engine::core::Name property,
		engine::core::Name graph,
		engine::core::Name output,
		engine::core::Name key,
		bool authoritative,
		engine::ecs::Entity &created,
		std::vector<ImageComposerWrite> &writes,
		std::string &failure
	) {
		using namespace engine;
		std::vector<ImageComposerWrite> candidate;
		if (!CollectImageSlotWrites(store, instances, property, authoritative, candidate, failure))
			return false;
		const auto controller = store.CreateInstance(scene::ImageGraphClass(), "ImageGraph");
		if (controller == ecs::NULL_ENTITY) {
			failure = "could not create an ImageGraph instance";
			return false;
		}
		if (!scene::SetImageGraphInstanceKey(store, controller, key) ||
			!scene::SetImageGraphAsset(store, controller, graph) ||
			!scene::SetImageGraphOutput(store, controller, output)) {
			store.DestroyInstance(controller);
			failure = "invalid ImageGraph reference";
			return false;
		}
		store.SetParent(controller, scene::WorkspaceOf(store));
		const auto reference = scene::ImageGraphContentName(store, controller);
		if (!reference.IsValid()) {
			store.DestroyInstance(controller);
			failure = "invalid ImageGraph identity";
			return false;
		}
		for (auto &write : candidate)
			write.After = ChosenContentValue(ecs::PropertyType::Name, reference.Text());
		if (!WriteImageSlots(store, property, candidate)) {
			store.DestroyInstance(controller);
			failure = "could not assign the live image";
			return false;
		}
		created = controller;
		writes = std::move(candidate);
		failure.clear();
		return true;
	}

	bool EditImageGraphInstanceInput(
		engine::ecs::Store &store,
		engine::ecs::Entity instance,
		const engine::imagegraph::InputOverride &input,
		bool reset,
		bool authoritative,
		const engine::imagegraph::Document *document,
		engine::game::PropertyValue &before,
		engine::game::PropertyValue &after,
		std::string &failure
	) {
		using namespace engine;
		if (!authoritative || store.Get<scene::ImageGraph>(instance) == nullptr) {
			failure = "select an editable ImageGraph instance";
			return false;
		}
		if (document != nullptr && !reset) {
			imagegraph::Document resolved;
			imagegraph::Diagnostic diagnostic;
			if (!imagegraph::ResolveInputs(*document, std::span(&input, 1), resolved, diagnostic)) {
				failure = diagnostic.Message;
				return false;
			}
		}
		const auto &properties = ecs::Classes::Describe(store.ClassOf(instance)).Properties;
		const auto descriptor = std::find_if(properties.begin(), properties.end(), [](const auto &field) {
			return field.Name == core::Name("Inputs");
		});
		game::PropertyValue prior, accepted;
		if (descriptor == properties.end() || !game::ReadProperty(store, instance, *descriptor, prior)) {
			failure = "could not read ImageGraph inputs";
			return false;
		}
		scene::ImageGraphInput value;
		value.Name = core::Name(input.Name);
		value.Kind = static_cast<scene::ImageGraphInputKind>(input.Value.index());
		std::visit(
			[&](const auto &item) {
				using T = std::decay_t<decltype(item)>;
				if constexpr (std::is_same_v<T, double>)
					value.Number = item;
				else if constexpr (std::is_same_v<T, bool>)
					value.Boolean = item;
				else if constexpr (std::is_same_v<T, std::string>)
					value.String = item;
				else
					value.Colour = item;
			},
			input.Value
		);
		const bool applied = reset ? scene::ResetImageGraphInput(store, instance, value.Name)
								   : scene::SetImageGraphInput(store, instance, value);
		if (!applied || !game::ReadProperty(store, instance, *descriptor, accepted)) {
			failure = "ImageGraph input was refused";
			return false;
		}
		before = std::move(prior);
		after = std::move(accepted);
		failure.clear();
		return true;
	}

	void Editor::DrawImageGraphInstanceInputs(engine::ecs::Store &store, Entity instance) {
		const auto *component = store.Get<engine::scene::ImageGraph>(instance);
		if (component == nullptr || !ImGui::CollapsingHeader("Named inputs", ImGuiTreeNodeFlags_DefaultOpen))
			return;
		const auto *document = FindLiveImageGraph(component->Graph);
		std::vector<engine::imagegraph::Parameter> controls;
		if (document != nullptr) controls = document->Parameters;
		auto inputValue = [](const engine::scene::ImageGraphInput &input) -> engine::imagegraph::InputValue {
			switch (input.Kind) {
			case engine::scene::ImageGraphInputKind::Number:
				return input.Number;
			case engine::scene::ImageGraphInputKind::Boolean:
				return input.Boolean;
			case engine::scene::ImageGraphInputKind::Colour:
				return input.Colour;
			case engine::scene::ImageGraphInputKind::String:
				return input.String;
			}
			return 0.;
		};
		if (document == nullptr)
			for (const auto &input : component->Inputs)
				controls.push_back({std::string(input.Name.Text()), inputValue(input)});
		if (controls.empty()) {
			ImGui::TextUnformatted(document == nullptr ? "Graph content is loading" : "No named inputs");
			return;
		}
		ImGui::BeginDisabled(AuthorityOf(SelectionWorld) != EditAuthority::Authoritative);
		for (const auto &control : controls) {
			ImGui::PushID(control.Name.c_str());
			auto value = control.Default;
			engine::scene::ImageGraphInput override;
			const bool explicitValue = engine::scene::GetImageGraphInput(
				store, instance, engine::core::Name(control.Name), override
			);
			if (explicitValue) value = inputValue(override);
			ImGui::SetNextItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x - 70.f));
			if (DrawImageComposerInput(control.Name.c_str(), value))
				ImageGraphInputEdits.push_back({SelectionWorld, instance, {control.Name, value}, false});
			if (explicitValue) {
				ImGui::SameLine();
				if (ImGui::SmallButton("Reset"))
					ImageGraphInputEdits.push_back({SelectionWorld, instance, {control.Name, value}, true});
			}
			ImGui::PopID();
		}
		ImGui::EndDisabled();
	}

	void Editor::ApplyImageComposerPending() {
		const auto inputEdits = std::move(ImageGraphInputEdits);
		ImageGraphInputEdits.clear();
		for (const auto &edit : inputEdits) {
			if (Universe == nullptr || AuthorityOf(edit.World) != EditAuthority::Authoritative) continue;
			bool changed = false;
			Universe->Enter(edit.World, [&](engine::ecs::Store &store) {
				const auto *component = store.Get<engine::scene::ImageGraph>(edit.Instance);
				if (component == nullptr) return;
				engine::game::PropertyValue before, after;
				std::string failure;
				if (!EditImageGraphInstanceInput(
						store,
						edit.Instance,
						edit.Input,
						edit.Reset,
						true,
						FindLiveImageGraph(component->Graph),
						before,
						after,
						failure
					)) {
					ENGINE_WARN("ImageGraph input: {}", failure);
					return;
				}
				changed = !engine::game::ValuesEqual(before, after);
				if (changed && Commands != nullptr)
					Commands->RecordProperty(
						edit.World,
						edit.Instance,
						engine::core::Name("Inputs"),
						before,
						after,
						"Set ImageGraph input"
					);
			});
			if (changed) MarkModified();
		}
		if (ComposerExport) {
			const auto request = std::move(*ComposerExport);
			ComposerExport.reset();
			if (Universe != nullptr && AuthorityOf(request.World) == EditAuthority::Authoritative) {
				bool written = false;
				Universe->Enter(request.World, [&](engine::ecs::Store &store) {
					if (!store.Alive(request.Instance)) return;
					for (const auto &field : store.PropertiesOf(request.Instance)) {
						if (field.Name != engine::core::Name("GraphDocument")) continue;
						engine::game::PropertyValue before, after;
						if (!engine::game::ReadProperty(store, request.Instance, field, before)) return;
						after.Type = engine::ecs::PropertyType::String;
						after.String = request.Document;
						if (!engine::game::WriteAuthoredProperty(store, request.Instance, field, after))
							return;
						written = true;
						if (Commands != nullptr)
							Commands->RecordProperty(
								request.World,
								request.Instance,
								field.Name,
								before,
								after,
								"Export image graph"
							);
					}
				});
				if (written) MarkModified();
				if (ImageComposer != nullptr && !written)
					ImageComposer->Error = "the ImageGraph refused the document";
			}
		}
		if (ComposerApply.Assignments.empty()) return;
		const auto request = std::move(ComposerApply);
		ComposerApply = {};
		if (Universe == nullptr || AuthorityOf(request.World) != EditAuthority::Authoritative) return;
		std::optional<std::string> recording;
		if (Commands != nullptr) {
			recording = Commands->TryBeginRecording("composer.apply", "Apply composer image");
			if (!recording) return;
		}
		bool accepted = true;
		std::string failure;
		Universe->Enter(request.World, [&](engine::ecs::Store &store) {
			// Every assignment lands or none does: a later refusal puts back the
			// slots and removes the controllers the earlier ones made.
			struct Applied {
				engine::core::Name Property;
				engine::ecs::Entity Created = engine::ecs::NULL_ENTITY;
				std::vector<ImageComposerWrite> Writes{};
			};
			std::vector<Applied> applied;
			for (const auto &assignment : request.Assignments) {
				Applied step{.Property = assignment.Property};
				if (assignment.Static)
					accepted = ApplyImageComposerStatic(
						store,
						request.Instances,
						assignment.Property,
						assignment.Graph,
						true,
						step.Writes,
						failure
					);
				else {
					const auto key = engine::core::Name(
						"composer-" +
						std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
						std::to_string(++ComposerInstanceSerial)
					);
					accepted = ApplyImageComposerSelection(
						store,
						request.Instances,
						assignment.Property,
						assignment.Graph,
						assignment.Output,
						key,
						true,
						step.Created,
						step.Writes,
						failure
					);
				}
				if (!accepted) break;
				applied.push_back(std::move(step));
			}
			if (!accepted) {
				for (auto step = applied.rbegin(); step != applied.rend(); ++step) {
					for (const auto &write : step->Writes) {
						const auto &properties =
							engine::ecs::Classes::Describe(store.ClassOf(write.Instance)).Properties;
						const auto descriptor =
							std::find_if(properties.begin(), properties.end(), [&](const auto &field) {
								return field.Name == step->Property;
							});
						if (descriptor != properties.end())
							(void)engine::game::WriteAuthoredProperty(
								store, write.Instance, *descriptor, write.Before
							);
					}
					if (step->Created != engine::ecs::NULL_ENTITY) store.DestroyInstance(step->Created);
				}
				return;
			}
			if (Commands == nullptr) return;
			for (const auto &step : applied) {
				if (step.Created != engine::ecs::NULL_ENTITY)
					Commands->RecordCreate(store, request.World, step.Created, "Create ImageGraph");
				for (const auto &write : step.Writes)
					Commands->RecordProperty(
						request.World,
						write.Instance,
						step.Property,
						write.Before,
						write.After,
						"Apply composer image"
					);
			}
		});
		if (recording)
			FinishRecording(*recording, accepted ? FinishOperation::Commit : FinishOperation::Cancel);
		if (ImageComposer != nullptr) {
			ImageComposer->Error = failure;
			if (accepted)
				ImageComposer->Notice =
					request.Assignments.size() == 1
						? "Applied to " + std::string(request.Assignments[0].Property.Text())
						: "Applied " + std::to_string(request.Assignments.size()) + " maps";
		}
		if (accepted) {
			MarkModified();
			GalleryScanned = false;
		}
	}
}
