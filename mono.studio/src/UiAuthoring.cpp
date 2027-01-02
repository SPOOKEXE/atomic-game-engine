// The UI Authoring panel edits what the Properties panel cannot show well: a
// GUI instance's style classes and theme, the modifier children that style,
// bind and animate it, its localization arguments and its accessibility.
//
// It follows the selection. A GuiObject or ScreenGui shows its style, its
// modifiers and its compiled accessibility; a modifier (UIStyle, UIBinding,
// UIAnimation) or a UITheme shows that modifier's own editor with a link back
// to its parent. Every edit goes through the command log, so undo is shared
// with Properties.

#include "UiDocumentFile.hpp"
#include "UiExternalImport.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Chars.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Values.hpp>
#include <engine/gui/Accessibility.hpp>
#include <engine/gui/Animation.hpp>
#include <engine/gui/Binding.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Document.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Style.hpp>
#include <engine/ui/Prompts.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <imgui.h>
#include <optional>
#include <span>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <unordered_map>
#include <vector>

namespace studio {

	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;

	namespace {
		const char *BindingFailureName(engine::gui::BindingFailure failure) {
			using Failure = engine::gui::BindingFailure;
			switch (failure) {
			case Failure::None:
				return "none";
			case Failure::InvalidSourcePath:
				return "invalid source path";
			case Failure::MissingSource:
				return "missing source";
			case Failure::MissingAttribute:
				return "missing attribute";
			case Failure::TypeMismatch:
				return "type mismatch";
			case Failure::UnsupportedTarget:
				return "unsupported target";
			case Failure::OutputTooLong:
				return "output too long";
			}
			return "unknown";
		}

		const char *SemanticRoleName(engine::gui::SemanticRole role) {
			using Role = engine::gui::SemanticRole;
			switch (role) {
			case Role::Text:
				return "text";
			case Role::Button:
				return "button";
			case Role::TextField:
				return "text field";
			case Role::Image:
				return "image";
			case Role::Group:
				return "group";
			}
			return "unknown";
		}

		const char *SemanticIssueName(engine::gui::SemanticIssueKind kind) {
			using Kind = engine::gui::SemanticIssueKind;
			switch (kind) {
			case Kind::MissingName:
				return "missing name";
			case Kind::SmallTarget:
				return "small interaction target";
			case Kind::DuplicateControlName:
				return "duplicate control name";
			}
			return "unknown";
		}

		const char *StyleSourceName(engine::gui::StyleSource source) {
			switch (source) {
			case engine::gui::StyleSource::Theme:
				return "theme";
			case engine::gui::StyleSource::ClassRule:
				return "class rule";
			case engine::gui::StyleSource::LocalRule:
				return "local rule";
			case engine::gui::StyleSource::Direct:
				return "direct property";
			}
			return "unknown";
		}

		const char *PresentationPropertyName(engine::gui::PresentationProperty property) {
			using Property = engine::gui::PresentationProperty;
			switch (property) {
			case Property::BackgroundColor:
				return "BackgroundColor3";
			case Property::BackgroundTransparency:
				return "BackgroundTransparency";
			case Property::ImageColor:
				return "ImageColor3";
			case Property::ImageTransparency:
				return "ImageTransparency";
			case Property::TextColor:
				return "TextColor3";
			case Property::TextTransparency:
				return "TextTransparency";
			case Property::Rotation:
				return "Rotation";
			case Property::Position:
				return "Position";
			case Property::Size:
				return "Size";
			}
			return "unknown";
		}

		constexpr std::array ANIMATED_PROPERTIES{
			engine::gui::PresentationProperty::BackgroundColor,
			engine::gui::PresentationProperty::BackgroundTransparency,
			engine::gui::PresentationProperty::ImageColor,
			engine::gui::PresentationProperty::ImageTransparency,
			engine::gui::PresentationProperty::TextColor,
			engine::gui::PresentationProperty::TextTransparency,
			engine::gui::PresentationProperty::Rotation,
			engine::gui::PresentationProperty::Position,
			engine::gui::PresentationProperty::Size,
		};

		// The interaction states a style rule can match, in `StyleState` bit order.
		constexpr std::array STYLE_STATES{
			std::pair{"Hovered", engine::gui::StyleState::Hovered},
			std::pair{"Pressed", engine::gui::StyleState::Pressed},
			std::pair{"Focused", engine::gui::StyleState::Focused},
			std::pair{"Selected", engine::gui::StyleState::Selected},
			std::pair{"Disabled", engine::gui::StyleState::Disabled},
			std::pair{"Invalid", engine::gui::StyleState::Invalid},
		};

		// The modifier classes a GuiObject can carry as children, with the label
		// of the button that adds one.
		constexpr std::array MODIFIER_CLASSES{
			std::pair{"UIStyle", "Style rule"},
			std::pair{"UIBinding", "Binding"},
			std::pair{"UIAnimation", "Animation"},
		};

		bool StyleValuesMatch(const engine::gui::StyleSet &left, const engine::gui::StyleSet &right) {
			if (left.Declarations().size() != right.Declarations().size()) return false;
			for (const auto &declaration : left.Declarations()) {
				const auto *other = right.Find(declaration.Name);
				if (other == nullptr || other->Type != declaration.Value.Type) return false;
				if (other->Type == engine::gui::StyleValueType::Color) {
					if (!(other->Color == declaration.Value.Color)) return false;
				} else if (other->Number != declaration.Value.Number) {
					return false;
				}
			}
			return true;
		}

		bool SameStyleValue(const engine::gui::StyleValue &left, const engine::gui::StyleValue &right) {
			return left.Type == right.Type &&
				   (left.Type == engine::gui::StyleValueType::Color ? left.Color == right.Color
																	: left.Number == right.Number);
		}

		struct ThemeExtraction {
			Name Token;
			engine::gui::StyleValue Value;
			engine::gui::StyleDirectProperty Property;
		};

		constexpr std::array EXTRACTION_PROPERTIES{
			std::pair{"BackgroundColor3", engine::gui::StyleDirectProperty::BackgroundColor},
			std::pair{"BackgroundTransparency", engine::gui::StyleDirectProperty::BackgroundTransparency},
			std::pair{"TextColor3", engine::gui::StyleDirectProperty::TextColor},
			std::pair{"TextTransparency", engine::gui::StyleDirectProperty::TextTransparency},
			std::pair{"ImageColor3", engine::gui::StyleDirectProperty::ImageColor},
			std::pair{"ImageTransparency", engine::gui::StyleDirectProperty::ImageTransparency},
		};

		bool
		OwnsStyleProperty(const Store &store, Entity instance, engine::gui::StyleDirectProperty property) {
			switch (property) {
			case engine::gui::StyleDirectProperty::BackgroundColor:
			case engine::gui::StyleDirectProperty::BackgroundTransparency:
				return store.Get<engine::gui::Background>(instance) != nullptr;
			case engine::gui::StyleDirectProperty::TextColor:
			case engine::gui::StyleDirectProperty::TextTransparency:
				return store.Get<engine::gui::Label>(instance) != nullptr;
			case engine::gui::StyleDirectProperty::ImageColor:
			case engine::gui::StyleDirectProperty::ImageTransparency:
				return store.Get<engine::gui::Picture>(instance) != nullptr;
			}
			return false;
		}

		struct NamedInstance {
			Entity Instance;
			Name InstanceName;
			Name ClassName;
		};

		// Everything the panel draws for one selected instance, copied out of the
		// store so drawing happens outside `Universe::Enter`.
		struct UiSummary {
			Name InstanceName;
			Name ClassName;
			NamedInstance Parent;
			bool IsGui = false;
			bool IsCollector = false;
			bool HasStyle = false;
			bool HasTheme = false;
			bool HasBinding = false;
			bool HasAnimation = false;
			bool HasLabel = false;
			engine::gui::StyleClass StyleClass;
			engine::gui::UIStyle Style;
			engine::gui::UITheme Theme;
			engine::gui::ThemeBinding ThemeBinding;
			engine::gui::Binding Binding;
			engine::gui::BindingOutput BindingOutput;
			engine::gui::AnimationPlayback Animation;
			engine::gui::LabelPresentation LabelPresentation;
			engine::gui::LabelLocalizationArguments LocalizedArguments;
			engine::gui::ResolvedStyle ResolvedStyle;
			engine::gui::StyleResolution StyleTrace;
			std::array<Name, engine::gui::MAXIMUM_STYLE_RULES> StyleRuleNames{};
			Name StyleThemeName;
			bool HasResolvedStyle = false;
			bool HasStyleTrace = false;
			std::vector<NamedInstance> Modifiers;
			std::vector<NamedInstance> Themes;
			std::vector<engine::gui::SemanticNode> SemanticNodes;
			bool SemanticTruncated = false;
			engine::gui::SemanticAudit SemanticAudit;
		};

		// Whether the panel has anything to author on the summarised instance.
		bool IsUi(const UiSummary &summary) {
			return summary.IsGui || summary.HasStyle || summary.HasTheme || summary.HasBinding ||
				   summary.HasAnimation;
		}

		struct PropertyEdit {
			Name Property;
			engine::game::PropertyValue Value;
			std::string Description;
		};

		// What one frame of the panel asked for. Applied after drawing, each
		// through its own Enter and command recording.
		struct AuthoringEdits {
			std::optional<PropertyEdit> Property;
			std::optional<engine::gui::UITheme> Theme;
			std::optional<engine::gui::AnimationPlayback> Animation;
			std::optional<engine::gui::StyleClass> StyleClass;
			std::optional<engine::gui::UIStyle> Style;
			std::optional<engine::gui::LabelLocalizationArguments> LocalizedArguments;
			std::optional<engine::ecs::ClassId> InsertModifier;
			Entity SelectInstance = NULL_ENTITY;
			bool ExtractToTheme = false;
		};

		void CopyText(char *destination, size_t capacity, std::string_view source) {
			const size_t copied = std::min(capacity - 1, source.size());
			std::memcpy(destination, source.data(), copied);
			destination[copied] = '\0';
		}

		const engine::ecs::PropertyDescriptor *PropertyOf(const Store &store, Entity instance, Name name) {
			for (const engine::ecs::PropertyDescriptor &property : store.PropertiesOf(instance))
				if (property.Name == name) return &property;
			return nullptr;
		}

		NamedInstance DescribeInstance(const Store &store, Entity instance) {
			return {
				instance,
				store.InstanceNameOf(instance),
				engine::ecs::Classes::Describe(store.ClassOf(instance)).Name,
			};
		}

		const char *TextOf(Name name, const char *fallback = "") {
			return name.IsValid() ? name.Text().data() : fallback;
		}

		constexpr ImGuiID DRAFT_ACTIVE = 0x41C0u;
		constexpr ImGuiID DRAFT_CANCELLED = 0x41C1u;
		constexpr ImGuiID DRAFT_VALUE = 0x41D0u;

		// Field drafts for one selected instance. A text field keeps its typed
		// text in `Text` and a numeric field keeps its in-flight value in ImGui
		// storage, so neither reaches the store until the field is released.
		// Escape abandons the draft. `Epoch` changes with the selection, which
		// is what discards a draft left on a previous instance.
		struct Drafts {
			std::unordered_map<std::string, std::string> &Text;
			std::string Prefix;
			Entity Selected;
			uint32_t Epoch = 0;

			ImGuiID Key(ImGuiID item, ImGuiID field) const {
				const uint64_t identity = Selected.Id;
				return item ^ field ^ Epoch ^ static_cast<ImGuiID>(identity) ^
					   static_cast<ImGuiID>(identity >> 32U);
			}

			float Load(ImGuiID item, size_t index, float current) const {
				ImGuiStorage &storage = *ImGui::GetStateStorage();
				if (!storage.GetBool(Key(item, DRAFT_ACTIVE), false)) return current;
				return storage.GetFloat(Key(item, DRAFT_VALUE + static_cast<ImGuiID>(index)), current);
			}

			// Called after the field's widget. True once it was released after an
			// edit that Escape did not cancel.
			bool Finish(ImGuiID item, std::span<const float> values) const {
				ImGuiStorage &storage = *ImGui::GetStateStorage();
				if (ImGui::IsItemActive()) {
					for (size_t index = 0; index < values.size(); ++index)
						storage.SetFloat(Key(item, DRAFT_VALUE + static_cast<ImGuiID>(index)), values[index]);
					storage.SetBool(Key(item, DRAFT_ACTIVE), true);
					if (ImGui::IsKeyPressed(ImGuiKey_Escape))
						storage.SetBool(Key(item, DRAFT_CANCELLED), true);
				}
				if (!ImGui::IsItemDeactivated()) return false;
				const bool cancelled = storage.GetBool(Key(item, DRAFT_CANCELLED), false);
				const bool edited = ImGui::IsItemDeactivatedAfterEdit();
				storage.SetBool(Key(item, DRAFT_ACTIVE), false);
				storage.SetBool(Key(item, DRAFT_CANCELLED), false);
				return edited && !cancelled;
			}

			std::optional<std::string>
			EditText(const char *label, std::string_view current, const char *hint = nullptr) {
				const std::string key = Prefix + std::to_string(ImGui::GetID(label));
				auto draft = Text.try_emplace(key, current).first;
				std::vector<char> text(std::max<size_t>(256, draft->second.size() + 256), '\0');
				CopyText(text.data(), text.size(), draft->second);
				if (hint != nullptr)
					ImGui::InputTextWithHint(label, hint, text.data(), text.size());
				else
					ImGui::InputText(label, text.data(), text.size());
				if (ImGui::IsItemActive()) {
					if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
						Text.erase(draft);
						return std::nullopt;
					}
					draft->second = text.data();
				}
				if (!ImGui::IsItemDeactivated()) {
					if (!ImGui::IsItemActive()) Text.erase(draft);
					return std::nullopt;
				}
				const bool commit = ImGui::IsItemDeactivatedAfterEdit();
				std::string completed = std::move(draft->second);
				Text.erase(draft);
				if (!commit) return std::nullopt;
				return completed;
			}

			std::optional<engine::core::Color3> Colour(const char *label, engine::core::Color3 current) {
				const ImGuiID item = ImGui::GetID(label);
				float colour[] = {
					Load(item, 0, current.R), Load(item, 1, current.G), Load(item, 2, current.B)
				};
				ImGui::ColorEdit3(label, colour, ImGuiColorEditFlags_Float);
				if (!Finish(item, colour)) return std::nullopt;
				return engine::core::Color3{colour[0], colour[1], colour[2]};
			}

			std::optional<float> Number(const char *label, float current) {
				const ImGuiID item = ImGui::GetID(label);
				float value = Load(item, 0, current);
				ImGui::DragFloat(label, &value, 0.01f);
				if (!Finish(item, {&value, 1})) return std::nullopt;
				return value;
			}

			std::optional<float> Slider(const char *label, float current, float low, float high) {
				const ImGuiID item = ImGui::GetID(label);
				float value = Load(item, 0, current);
				ImGui::SliderFloat(label, &value, low, high);
				if (!Finish(item, {&value, 1})) return std::nullopt;
				return value;
			}

			std::optional<engine::core::UDim2>
			Dimensions(const char *label, const engine::core::UDim2 &current) {
				const ImGuiID item = ImGui::GetID(label);
				float values[] = {
					Load(item, 0, current.X.Scale),
					Load(item, 1, current.X.Offset),
					Load(item, 2, current.Y.Scale),
					Load(item, 3, current.Y.Offset),
				};
				ImGui::DragFloat4(label, values, 0.01f);
				if (!Finish(item, values)) return std::nullopt;
				return engine::core::UDim2{values[0], values[1], values[2], values[3]};
			}

			// A style or theme value field. Colours and numbers keep their type.
			std::optional<engine::gui::StyleValue>
			StyleValue(const char *label, const engine::gui::StyleValue &value) {
				if (value.Type == engine::gui::StyleValueType::Color) {
					if (const auto colour = Colour(label, value.Color))
						return engine::gui::StyleValue::FromColor(*colour);
					return std::nullopt;
				}
				if (const auto number = Number(label, value.Number))
					return engine::gui::StyleValue::FromNumber(*number);
				return std::nullopt;
			}
		};

		// The name field and add buttons under a list of named colour and number
		// values, shared by style declarations and theme tokens.
		std::optional<engine::gui::StyleDeclaration> AddNamedValueRow(std::string &draft) {
			std::array<char, 64> name{};
			CopyText(name.data(), name.size(), draft);
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.4f);
			if (ImGui::InputTextWithHint("##new name", "name", name.data(), name.size())) draft = name.data();
			const Name typed(draft);
			ImGui::BeginDisabled(!typed.IsValid());
			ImGui::SameLine();
			const bool colour = ImGui::Button("Add colour");
			ImGui::SameLine();
			const bool number = ImGui::Button("Add number");
			ImGui::EndDisabled();
			if (!colour && !number) return std::nullopt;
			draft.clear();
			return engine::gui::StyleDeclaration{
				typed,
				colour ? engine::gui::StyleValue::FromColor({}) : engine::gui::StyleValue::FromNumber(0.0f)
			};
		}

		engine::gui::PresentationTrack TrackWithKeys(
			engine::gui::PresentationProperty property, std::span<const engine::gui::PresentationKey> keys
		) {
			engine::gui::PresentationTrack track;
			track.Property = property;
			for (const auto &key : keys)
				(void)track.Add(key);
			return track;
		}

		// A copy of `clip` with its tween and markers and the given tracks.
		engine::gui::UIAnimation ClipWithTracks(
			const engine::gui::UIAnimation &clip, std::span<const engine::gui::PresentationTrack> tracks
		) {
			engine::gui::UIAnimation rebuilt;
			rebuilt.Tween = clip.Tween;
			for (const auto &track : tracks)
				(void)rebuilt.AddTrack(track);
			for (const auto marker : clip.Markers())
				(void)rebuilt.AddMarker(marker);
			return rebuilt;
		}

		// A copy of `clip` with its tween and tracks and the given markers,
		// sorted by time as the clip stores them.
		engine::gui::UIAnimation ClipWithMarkers(
			const engine::gui::UIAnimation &clip, std::vector<engine::gui::AnimationMarker> markers
		) {
			std::sort(markers.begin(), markers.end(), [](const auto &left, const auto &right) {
				return left.Time < right.Time;
			});
			engine::gui::UIAnimation rebuilt;
			rebuilt.Tween = clip.Tween;
			for (const auto &track : clip.Tracks())
				(void)rebuilt.AddTrack(track);
			for (const auto &marker : markers)
				(void)rebuilt.AddMarker(marker);
			return rebuilt;
		}

		// The middle of the widest gap between a track's keys, or nothing when
		// every gap is too narrow for another key.
		std::optional<float> FreeKeyTime(std::span<const engine::gui::PresentationKey> keys) {
			float largestGap = 0.0f;
			float insertTime = 0.0f;
			float previousTime = 0.0f;
			for (const auto key : keys) {
				if (key.Time - previousTime > largestGap) {
					largestGap = key.Time - previousTime;
					insertTime = (previousTime + key.Time) * 0.5f;
				}
				previousTime = key.Time;
			}
			if (1.0f - previousTime > largestGap) {
				largestGap = 1.0f - previousTime;
				insertTime = (previousTime + 1.0f) * 0.5f;
			}
			// Two of the 0.0001 key gaps the time slider keeps.
			if (largestGap <= 0.0002f) return std::nullopt;
			return insertTime;
		}

		// Replaces one component with a recorded before and after, so undo
		// restores the exact serialised bytes. False when the component cannot
		// be recorded; true also when nothing changed.
		template <typename Component>
		bool RecordComponentChange(
			Store &store,
			CommandLog &commands,
			engine::world::WorldId world,
			Entity entity,
			const Component &before,
			const Component &after,
			std::string_view description,
			bool &wrote
		) {
			const auto &type = engine::ecs::Components::Describe(engine::ecs::Components::Of<Component>());
			if (!type.Serialisable || type.Write == nullptr) return false;
			engine::core::ByteWriter beforeBytes;
			engine::core::ByteWriter afterBytes;
			type.Write(beforeBytes, &before, 1);
			type.Write(afterBytes, &after, 1);
			if (std::ranges::equal(beforeBytes.Bytes(), afterBytes.Bytes())) return true;
			std::vector<std::byte> beforeCopy(beforeBytes.Bytes().begin(), beforeBytes.Bytes().end());
			std::vector<std::byte> afterCopy(afterBytes.Bytes().begin(), afterBytes.Bytes().end());
			store.Set(entity, after);
			commands.RecordComponent(
				world,
				entity,
				type.Name,
				std::move(beforeCopy),
				std::move(afterCopy),
				std::string(description)
			);
			wrote = true;
			return true;
		}

		// Moves direct style values repeated across a collector's descendants
		// into its assigned theme as tokens, clearing the direct values. Refuses,
		// with the reason, whenever the move could change what any descendant
		// draws. Returns the status line to show.
		std::string ExtractRepeatedDirectValues(
			Store &store, CommandLog &commands, engine::world::WorldId world, Entity collector, bool &wrote
		) {
			const auto *binding = store.Get<engine::gui::ThemeBinding>(collector);
			if (binding == nullptr || !store.Alive(binding->Theme))
				return "assign a UI theme before extracting values";
			const Entity themeInstance = binding->Theme;
			const auto *theme = store.Get<engine::gui::UITheme>(themeInstance);
			if (theme == nullptr) return "the assigned UI theme is unavailable";
			bool sharedTheme = false;
			store.Each<const engine::gui::ThemeBinding>([&](Entity entity,
															const engine::gui::ThemeBinding &other) {
				if (entity != collector && other.Theme == themeInstance) sharedTheme = true;
			});
			if (sharedTheme) return "the assigned UI theme is also bound outside this collector";

			std::vector<Entity> descendants;
			store.Each<const engine::gui::Element>([&](Entity entity, const engine::gui::Element &) {
				if (entity != collector && !store.IsDescendantOf(entity, collector)) return;
				for (Entity parent = store.ParentOf(entity); parent != NULL_ENTITY && parent != collector;
					 parent = store.ParentOf(parent))
					if (store.IsA(parent, engine::gui::GuiClass("LayerCollector"))) return;
				descendants.push_back(entity);
			});

			std::vector<ThemeExtraction> extractions;
			for (const auto &[tokenText, property] : EXTRACTION_PROPERTIES) {
				const Name token(tokenText);
				std::vector<engine::gui::StyleValue> values;
				for (const Entity entity : descendants) {
					engine::gui::StyleSet direct;
					engine::gui::CollectDirectStyleValues(store, entity, direct);
					if (const auto *value = direct.Find(token); value != nullptr) values.push_back(*value);
				}
				for (const auto &candidate : values) {
					const auto matches = std::count_if(values.begin(), values.end(), [&](const auto &value) {
						return SameStyleValue(value, candidate);
					});
					if (matches < 2) continue;
					bool styleTypeConflict = false;
					for (const Entity entity : descendants) {
						store.EachChild(entity, [&](Entity child) {
							const auto *style = store.Get<engine::gui::UIStyle>(child);
							const auto *declaration =
								style != nullptr ? style->Rule.Declarations.Find(token) : nullptr;
							if (declaration != nullptr && declaration->Type != candidate.Type)
								styleTypeConflict = true;
						});
					}
					if (styleTypeConflict)
						return "a UIStyle declaration conflicts with the extracted token type";
					const auto *existing = theme->Tokens.Find(token);
					if (existing != nullptr && !SameStyleValue(*existing, candidate))
						return "theme token conflicts with repeated direct value";
					for (const Entity entity : descendants) {
						if (!OwnsStyleProperty(store, entity, property)) continue;
						bool authoredRule = false;
						store.EachChild(entity, [&](Entity child) {
							const auto *style = store.Get<engine::gui::UIStyle>(child);
							if (style != nullptr && style->Rule.Declarations.Find(token) != nullptr)
								authoredRule = true;
						});
						engine::gui::StyleSet direct;
						engine::gui::CollectDirectStyleValues(store, entity, direct);
						if (authoredRule || direct.Find(token) == nullptr)
							return "a descendant would inherit the extracted theme value";
					}
					extractions.push_back({token, candidate, property});
					break;
				}
			}
			if (extractions.empty()) return "no safe repeated direct values to extract";

			engine::gui::UITheme changedTheme = *theme;
			for (const auto &extraction : extractions)
				if (!changedTheme.Tokens.Set({extraction.Token, extraction.Value}))
					return "the theme has no room for the extracted tokens";
			constexpr std::string_view description = "Extract repeated UI style values";
			bool recorded = RecordComponentChange(
				store, commands, world, themeInstance, *theme, changedTheme, description, wrote
			);
			const auto reset =
				[&]<typename Component, typename Field>(Entity entity, Field Component::*field) {
					const auto *before = store.Get<Component>(entity);
					if (before == nullptr) return;
					Component after = *before;
					after.*field = Component{}.*field;
					recorded = RecordComponentChange(
								   store, commands, world, entity, *before, after, description, wrote
							   ) &&
							   recorded;
				};
			for (const Entity entity : descendants) {
				engine::gui::StyleSet direct;
				engine::gui::CollectDirectStyleValues(store, entity, direct);
				const auto *storedMask = store.Get<engine::gui::StyleDirect>(entity);
				engine::gui::StyleDirect mask =
					storedMask != nullptr ? *storedMask : engine::gui::StyleDirect{};
				bool changed = false;
				for (const auto &extraction : extractions) {
					const auto *value = direct.Find(extraction.Token);
					if (value == nullptr || !SameStyleValue(*value, extraction.Value)) continue;
					mask.Properties &= ~static_cast<uint8_t>(extraction.Property);
					changed = true;
					switch (extraction.Property) {
					case engine::gui::StyleDirectProperty::BackgroundColor:
						reset(entity, &engine::gui::Background::Color);
						break;
					case engine::gui::StyleDirectProperty::BackgroundTransparency:
						reset(entity, &engine::gui::Background::Transparency);
						break;
					case engine::gui::StyleDirectProperty::TextColor:
						reset(entity, &engine::gui::Label::Color);
						break;
					case engine::gui::StyleDirectProperty::TextTransparency:
						reset(entity, &engine::gui::Label::Transparency);
						break;
					case engine::gui::StyleDirectProperty::ImageColor:
						reset(entity, &engine::gui::Picture::Color);
						break;
					case engine::gui::StyleDirectProperty::ImageTransparency:
						reset(entity, &engine::gui::Picture::Transparency);
						break;
					}
				}
				if (changed && storedMask != nullptr) {
					const engine::gui::StyleDirect before = *storedMask;
					recorded = RecordComponentChange(
								   store, commands, world, entity, before, mask, description, wrote
							   ) &&
							   recorded;
				}
			}
			if (!recorded) {
				wrote = false;
				return "could not record every extracted style change";
			}
			return "repeated direct values extracted into the assigned theme";
		}

		// The selected instance's name and class, and for a modifier the parent
		// it modifies as a link.
		void DrawTarget(const UiSummary &summary, AuthoringEdits &edits) {
			ImGui::TextUnformatted(TextOf(summary.InstanceName, "(unnamed)"));
			ImGui::SameLine();
			ImGui::TextDisabled("%s", TextOf(summary.ClassName));
			const bool modifier =
				!summary.IsGui && (summary.HasStyle || summary.HasBinding || summary.HasAnimation);
			if (!modifier || summary.Parent.Instance == NULL_ENTITY) return;
			ImGui::SameLine();
			ImGui::TextDisabled("on");
			ImGui::SameLine();
			if (ImGui::SmallButton(TextOf(summary.Parent.InstanceName, "(unnamed)")))
				edits.SelectInstance = summary.Parent.Instance;
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Select %s", TextOf(summary.Parent.ClassName));
		}

		void DrawResolvedStyle(const UiSummary &summary) {
			if (!summary.HasResolvedStyle) {
				ImGui::TextDisabled("Show this UI in a viewport to see resolved values");
				return;
			}
			if (!summary.HasStyleTrace) {
				ImGui::TextDisabled("Style inputs could not be resolved");
				return;
			}
			const auto state = static_cast<uint8_t>(summary.ResolvedStyle.State);
			if (state != 0) {
				ImGui::TextDisabled("state");
				for (const auto &[label, flag] : STYLE_STATES) {
					if ((state & static_cast<uint8_t>(flag)) == 0) continue;
					ImGui::SameLine();
					ImGui::TextUnformatted(label);
				}
			}
			constexpr ImGuiTableFlags flags = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg;
			if (!ImGui::BeginTable("resolved", 3, flags)) return;
			for (const auto &source : summary.StyleTrace.Sources()) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(TextOf(source.Name));
				ImGui::TableNextColumn();
				if (source.Value.Type == engine::gui::StyleValueType::Color) {
					const auto &colour = source.Value.Color;
					const float side = ImGui::GetTextLineHeight();
					ImGui::PushID(TextOf(source.Name));
					ImGui::ColorButton(
						"##swatch",
						ImVec4(colour.R, colour.G, colour.B, 1.0f),
						ImGuiColorEditFlags_NoDragDrop,
						ImVec2(side, side)
					);
					ImGui::PopID();
					ImGui::SameLine();
					ImGui::Text("%.2f %.2f %.2f", colour.R, colour.G, colour.B);
				} else {
					ImGui::Text("%.3g", source.Value.Number);
				}
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(StyleSourceName(source.Source));
				if (source.Source == engine::gui::StyleSource::Theme && summary.StyleThemeName.IsValid()) {
					ImGui::SameLine();
					ImGui::TextDisabled("%s", summary.StyleThemeName.Text().data());
				} else if (source.RuleIndex != engine::gui::StyleProvenance::NO_RULE &&
						   source.RuleIndex < summary.StyleRuleNames.size()) {
					ImGui::SameLine();
					ImGui::TextDisabled(
						"%s%s%s",
						TextOf(summary.StyleRuleNames[source.RuleIndex], "UIStyle"),
						source.Class.IsValid() ? " ." : "",
						TextOf(source.Class)
					);
				}
			}
			ImGui::EndTable();
		}

		// A GuiObject's classes, its collector theme and the values that won.
		void DrawStyle(const UiSummary &summary, Drafts &drafts, AuthoringEdits &edits) {
			const auto classes = summary.StyleClass.Names.Names();
			for (size_t index = 0; index < classes.size(); index++) {
				ImGui::PushID(static_cast<int>(index));
				ImGui::BeginDisabled(index == 0);
				const bool up = ImGui::ArrowButton("up", ImGuiDir_Up);
				ImGui::EndDisabled();
				ImGui::SameLine();
				ImGui::BeginDisabled(index + 1 == classes.size());
				const bool down = ImGui::ArrowButton("down", ImGuiDir_Down);
				ImGui::EndDisabled();
				ImGui::SameLine();
				const bool remove = ImGui::SmallButton("Remove");
				ImGui::SameLine();
				ImGui::Text(".%s", classes[index].Text().data());
				if (remove || up || down) {
					std::vector<Name> rebuilt(classes.begin(), classes.end());
					if (remove)
						rebuilt.erase(rebuilt.begin() + static_cast<std::ptrdiff_t>(index));
					else
						std::swap(rebuilt[index], rebuilt[up ? index - 1 : index + 1]);
					engine::gui::StyleClass changed;
					for (const Name name : rebuilt)
						(void)changed.Names.Add(name);
					edits.StyleClass = changed;
				}
				ImGui::PopID();
			}
			if (const auto name = drafts.EditText("Add class", "", "class name")) {
				engine::gui::StyleClass changed = summary.StyleClass;
				if (changed.Names.Add(Name(*name))) edits.StyleClass = changed;
			}

			if (summary.IsCollector) {
				const char *current = "None";
				for (const NamedInstance &theme : summary.Themes)
					if (theme.Instance == summary.ThemeBinding.Theme)
						current = TextOf(theme.InstanceName, "(unnamed)");
				if (ImGui::BeginCombo("Theme", current)) {
					if (ImGui::Selectable("None", summary.ThemeBinding.Theme == NULL_ENTITY)) {
						engine::game::PropertyValue value;
						value.Type = engine::ecs::PropertyType::Reference;
						value.Reference = NULL_ENTITY;
						edits.Property = {Name("Theme"), std::move(value), "Clear UI theme"};
					}
					for (size_t index = 0; index < summary.Themes.size(); ++index) {
						const NamedInstance &theme = summary.Themes[index];
						ImGui::PushID(static_cast<int>(index));
						if (ImGui::Selectable(
								TextOf(theme.InstanceName, "(unnamed)"),
								theme.Instance == summary.ThemeBinding.Theme
							)) {
							engine::game::PropertyValue value;
							value.Type = engine::ecs::PropertyType::Reference;
							value.Reference = theme.Instance;
							edits.Property = {Name("Theme"), std::move(value), "Assign UI theme"};
						}
						ImGui::PopID();
					}
					ImGui::EndCombo();
				}
				if (summary.ThemeBinding.Theme != NULL_ENTITY) {
					if (ImGui::Button("Extract to theme")) edits.ExtractToTheme = true;
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip(
							"Move colours and transparencies repeated by descendants into theme tokens"
						);
				}
			}

			if (ImGui::TreeNodeEx("Resolved values", ImGuiTreeNodeFlags_DefaultOpen)) {
				DrawResolvedStyle(summary);
				ImGui::TreePop();
			}
		}

		// The style rules, bindings and animations parented to a GuiObject, each
		// a link to its own editor, and buttons that add one.
		void DrawModifiers(const UiSummary &summary, AuthoringEdits &edits) {
			for (size_t index = 0; index < summary.Modifiers.size(); ++index) {
				const NamedInstance &modifier = summary.Modifiers[index];
				ImGui::PushID(static_cast<int>(index));
				if (ImGui::Selectable(TextOf(modifier.InstanceName, "(unnamed)")))
					edits.SelectInstance = modifier.Instance;
				ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.5f);
				ImGui::TextDisabled("%s", TextOf(modifier.ClassName));
				ImGui::PopID();
			}
			if (summary.Modifiers.empty()) ImGui::TextDisabled("None");
			ImGui::TextUnformatted("Add");
			for (const auto &[className, label] : MODIFIER_CLASSES) {
				ImGui::SameLine();
				if (ImGui::SmallButton(label)) edits.InsertModifier = engine::gui::GuiClass(className);
			}
		}

		void DrawStyleRule(
			const UiSummary &summary, Drafts &drafts, std::string &nameDraft, AuthoringEdits &edits
		) {
			const engine::gui::StyleRule &rule = summary.Style.Rule;
			if (const auto name = drafts.EditText("Class", rule.Class.Text(), "every instance")) {
				engine::gui::UIStyle changed = summary.Style;
				changed.Rule.Class = Name(*name);
				edits.Style = changed;
			}
			// A rule with no state ticked applies in every state.
			ImGui::TextDisabled("when");
			ImGui::SameLine();
			ImGui::BeginGroup();
			auto state = static_cast<unsigned int>(rule.State);
			for (size_t index = 0; index < STYLE_STATES.size(); ++index) {
				const auto &[label, flag] = STYLE_STATES[index];
				if (index % 3 != 0) ImGui::SameLine();
				if (ImGui::CheckboxFlags(label, &state, static_cast<unsigned int>(flag))) {
					engine::gui::UIStyle changed = summary.Style;
					changed.Rule.State = static_cast<engine::gui::StyleState>(state);
					edits.Style = changed;
				}
			}
			ImGui::EndGroup();
			for (const auto &declaration : rule.Declarations.Declarations()) {
				ImGui::PushID(declaration.Name.Text().data());
				ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
				if (const auto value = drafts.StyleValue("##value", declaration.Value)) {
					engine::gui::UIStyle changed = summary.Style;
					(void)changed.Rule.Declarations.Set({declaration.Name, *value});
					edits.Style = changed;
				}
				ImGui::SameLine();
				const bool remove = ImGui::SmallButton("Remove");
				ImGui::SameLine();
				ImGui::TextUnformatted(declaration.Name.Text().data());
				if (remove) {
					engine::gui::UIStyle changed;
					changed.Rule.Class = rule.Class;
					changed.Rule.State = rule.State;
					for (const auto &other : rule.Declarations.Declarations())
						if (other.Name != declaration.Name) (void)changed.Rule.Declarations.Set(other);
					edits.Style = changed;
				}
				ImGui::PopID();
			}
			if (rule.Declarations.Declarations().empty()) ImGui::TextDisabled("No declarations");
			if (const auto added = AddNamedValueRow(nameDraft)) {
				engine::gui::UIStyle changed = summary.Style;
				if (changed.Rule.Declarations.Set(*added)) edits.Style = changed;
			}
		}

		void DrawThemeTokens(
			const UiSummary &summary, Drafts &drafts, std::string &nameDraft, AuthoringEdits &edits
		) {
			for (const auto &token : summary.Theme.Tokens.Declarations()) {
				ImGui::PushID(token.Name.Text().data());
				ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
				if (const auto value = drafts.StyleValue("##value", token.Value)) {
					engine::gui::UITheme changed = summary.Theme;
					(void)changed.Tokens.Set({token.Name, *value});
					edits.Theme = changed;
				}
				ImGui::SameLine();
				const bool remove = ImGui::SmallButton("Remove");
				ImGui::SameLine();
				ImGui::TextUnformatted(token.Name.Text().data());
				if (remove) {
					engine::gui::UITheme changed;
					for (const auto &kept : summary.Theme.Tokens.Declarations())
						if (kept.Name != token.Name) (void)changed.Tokens.Set(kept);
					edits.Theme = changed;
				}
				ImGui::PopID();
			}
			if (summary.Theme.Tokens.Declarations().empty()) ImGui::TextDisabled("No tokens");
			if (const auto added = AddNamedValueRow(nameDraft)) {
				engine::gui::UITheme changed = summary.Theme;
				if (changed.Tokens.Set(*added)) edits.Theme = changed;
			}
		}

		void DrawBinding(const UiSummary &summary, Drafts &drafts, AuthoringEdits &edits) {
			const auto text = [&](const char *property, std::string value, const char *description) {
				engine::game::PropertyValue edit;
				edit.Type = engine::ecs::PropertyType::String;
				edit.String = std::move(value);
				edits.Property = {Name(property), std::move(edit), description};
			};
			const auto name = [&](const char *property, std::string_view value, const char *description) {
				engine::game::PropertyValue edit;
				edit.Type = engine::ecs::PropertyType::Name;
				edit.Name = Name(value);
				edits.Property = {Name(property), std::move(edit), description};
			};
			if (const auto value = drafts.EditText("Source", summary.Binding.SourcePath, "instance path"))
				text("SourcePath", *value, "Set UI binding source");
			if (const auto value = drafts.EditText("Attribute", summary.Binding.Attribute.Text()))
				name("Attribute", *value, "Set UI binding attribute");
			if (const auto value = drafts.EditText("Target", summary.Binding.Target.Text(), "property"))
				name("Target", *value, "Set UI binding target");
			if (const auto value = drafts.EditText("Fallback", summary.Binding.Fallback))
				text("Fallback", *value, "Set UI binding fallback");
			if (summary.BindingOutput.Valid) {
				ImGui::TextUnformatted("Result: valid");
			} else {
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				ImGui::Text("Result: %s", BindingFailureName(summary.BindingOutput.Failure));
				ImGui::PopStyleColor();
			}
		}

		void DrawAnimation(
			const UiSummary &summary, Drafts &drafts, std::string &nameDraft, AuthoringEdits &edits
		) {
			const engine::gui::UIAnimation &clip = summary.Animation.Clip;
			const auto replaceClip = [&](engine::gui::UIAnimation rebuilt) {
				engine::gui::AnimationPlayback changed = summary.Animation;
				changed.Clip = std::move(rebuilt);
				edits.Animation = changed;
			};
			bool playing = summary.Animation.Playing;
			if (ImGui::Checkbox("Playing", &playing)) {
				engine::game::PropertyValue value;
				value.Type = engine::ecs::PropertyType::Bool;
				value.Bool = playing;
				edits.Property = {Name("Playing"), std::move(value), "Set UI animation playback"};
			}

			const auto tracks = clip.Tracks();
			std::vector<engine::gui::PresentationTrack> allTracks(tracks.begin(), tracks.end());
			for (size_t trackIndex = 0; trackIndex < tracks.size(); ++trackIndex) {
				const engine::gui::PresentationTrack &track = tracks[trackIndex];
				const auto keys = track.Keys();
				const auto withKeys = [&](std::vector<engine::gui::PresentationKey> changedKeys) {
					auto changedTracks = allTracks;
					changedTracks[trackIndex] = TrackWithKeys(track.Property, changedKeys);
					replaceClip(ClipWithTracks(clip, changedTracks));
				};
				ImGui::PushID(static_cast<int>(trackIndex));
				ImGui::SeparatorText(PresentationPropertyName(track.Property));
				for (size_t keyIndex = 0; keyIndex < keys.size(); ++keyIndex) {
					ImGui::PushID(static_cast<int>(keyIndex));
					std::vector<engine::gui::PresentationKey> changedKeys(keys.begin(), keys.end());
					// Keys stay strictly ordered, so a key's time ranges between its
					// neighbours.
					constexpr float minimumGap = 0.0001f;
					const float low = keyIndex == 0 ? 0.0f : keys[keyIndex - 1].Time + minimumGap;
					const float high =
						keyIndex + 1 == keys.size() ? 1.0f : keys[keyIndex + 1].Time - minimumGap;
					const float width = ImGui::GetContentRegionAvail().x;
					ImGui::SetNextItemWidth(width * 0.3f);
					if (low < high) {
						if (const auto time = drafts.Slider("##time", keys[keyIndex].Time, low, high)) {
							changedKeys[keyIndex].Time = *time;
							withKeys(changedKeys);
						}
					} else {
						ImGui::Text("%.4f", keys[keyIndex].Time);
					}
					ImGui::SameLine();
					ImGui::SetNextItemWidth(width * 0.45f);
					const engine::gui::PresentationValue &value = keys[keyIndex].Value;
					std::optional<engine::gui::PresentationValue> changedValue;
					switch (value.Type) {
					case engine::gui::PresentationValueType::Color:
						if (const auto colour = drafts.Colour("##value", value.Color))
							changedValue = engine::gui::PresentationValue::FromColor(*colour);
						break;
					case engine::gui::PresentationValueType::Number:
						if (const auto number = drafts.Number("##value", value.Number))
							changedValue = engine::gui::PresentationValue::FromNumber(*number);
						break;
					case engine::gui::PresentationValueType::UDim2:
						if (const auto dimensions = drafts.Dimensions("##value", value.UDim2))
							changedValue = engine::gui::PresentationValue::FromUDim2(*dimensions);
						break;
					}
					if (changedValue) {
						changedKeys[keyIndex].Value = *changedValue;
						withKeys(changedKeys);
					}
					if (keys.size() > 1) {
						ImGui::SameLine();
						if (ImGui::SmallButton("Remove")) {
							changedKeys.erase(changedKeys.begin() + static_cast<std::ptrdiff_t>(keyIndex));
							withKeys(changedKeys);
						}
					}
					ImGui::PopID();
				}
				if (ImGui::SmallButton("Add key")) {
					if (const auto time = FreeKeyTime(keys)) {
						std::vector<engine::gui::PresentationKey> changedKeys(keys.begin(), keys.end());
						engine::gui::PresentationKey key = keys.back();
						key.Time = *time;
						changedKeys.push_back(key);
						std::sort(
							changedKeys.begin(), changedKeys.end(), [](const auto &left, const auto &right) {
								return left.Time < right.Time;
							}
						);
						withKeys(changedKeys);
					}
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Remove track")) {
					auto changedTracks = allTracks;
					changedTracks.erase(changedTracks.begin() + static_cast<std::ptrdiff_t>(trackIndex));
					replaceClip(ClipWithTracks(clip, changedTracks));
				}
				ImGui::PopID();
			}
			if (tracks.empty()) ImGui::TextDisabled("No tracks");
			if (tracks.size() < engine::gui::UIAnimation::MAXIMUM_TRACKS &&
				ImGui::BeginCombo("##add track", "Add track", ImGuiComboFlags_WidthFitPreview)) {
				for (const auto property : ANIMATED_PROPERTIES) {
					const bool exists = std::any_of(tracks.begin(), tracks.end(), [&](const auto &existing) {
						return existing.Property == property;
					});
					if (exists || !ImGui::Selectable(PresentationPropertyName(property))) continue;
					using Property = engine::gui::PresentationProperty;
					const bool colour = property == Property::BackgroundColor ||
										property == Property::ImageColor || property == Property::TextColor;
					const bool layout = property == Property::Position || property == Property::Size;
					const engine::gui::PresentationKey key{
						0.0f,
						colour	 ? engine::gui::PresentationValue::FromColor({})
						: layout ? engine::gui::PresentationValue::FromUDim2({})
								 : engine::gui::PresentationValue::FromNumber(0.0f),
					};
					auto changedTracks = allTracks;
					changedTracks.push_back(TrackWithKeys(property, {&key, 1}));
					replaceClip(ClipWithTracks(clip, changedTracks));
				}
				ImGui::EndCombo();
			}

			const auto markers = clip.Markers();
			ImGui::SeparatorText("Markers");
			for (size_t markerIndex = 0; markerIndex < markers.size(); ++markerIndex) {
				ImGui::PushID(static_cast<int>(markerIndex));
				std::vector<engine::gui::AnimationMarker> edited(markers.begin(), markers.end());
				const float width = ImGui::GetContentRegionAvail().x;
				ImGui::SetNextItemWidth(width * 0.3f);
				if (const auto time = drafts.Slider("##time", markers[markerIndex].Time, 0.0f, 1.0f)) {
					edited[markerIndex].Time = *time;
					replaceClip(ClipWithMarkers(clip, edited));
				}
				ImGui::SameLine();
				ImGui::SetNextItemWidth(width * 0.45f);
				if (const auto markerName = drafts.EditText("##name", markers[markerIndex].Name.Text())) {
					const Name renamed(*markerName);
					const bool duplicate =
						std::any_of(markers.begin(), markers.end(), [&](const auto &marker) {
							return marker.Name == renamed;
						});
					if (renamed.IsValid() && !duplicate) {
						edited[markerIndex].Name = renamed;
						replaceClip(ClipWithMarkers(clip, edited));
					}
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Remove")) {
					edited.erase(edited.begin() + static_cast<std::ptrdiff_t>(markerIndex));
					replaceClip(ClipWithMarkers(clip, edited));
				}
				ImGui::PopID();
			}
			std::array<char, 64> markerName{};
			CopyText(markerName.data(), markerName.size(), nameDraft);
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.4f);
			if (ImGui::InputTextWithHint("##new marker", "name", markerName.data(), markerName.size()))
				nameDraft = markerName.data();
			const Name typed(nameDraft);
			const bool duplicate = std::any_of(markers.begin(), markers.end(), [&](const auto &marker) {
				return marker.Name == typed;
			});
			ImGui::SameLine();
			ImGui::BeginDisabled(
				!typed.IsValid() || duplicate || markers.size() >= engine::gui::UIAnimation::MAXIMUM_MARKERS
			);
			if (ImGui::Button("Add marker")) {
				std::vector<engine::gui::AnimationMarker> edited(markers.begin(), markers.end());
				const float time = edited.empty() ? 0.0f : std::min(1.0f, edited.back().Time + 0.1f);
				edited.push_back({typed, time});
				replaceClip(ClipWithMarkers(clip, edited));
				nameDraft.clear();
			}
			ImGui::EndDisabled();
		}

		void DrawLocalization(const UiSummary &summary, Drafts &drafts, AuthoringEdits &edits) {
			if (const auto key =
					drafts.EditText("Key", summary.LabelPresentation.LocalizationKey.Text(), "uses Text")) {
				engine::game::PropertyValue value;
				value.Type = engine::ecs::PropertyType::Name;
				value.Name = Name(*key);
				edits.Property = {Name("LocalizationKey"), std::move(value), "Set UI localization key"};
			}
			const engine::gui::LabelLocalizationArguments &arguments = summary.LocalizedArguments;
			const auto edited = [&]() -> engine::gui::LabelLocalizationArguments & {
				if (!edits.LocalizedArguments) edits.LocalizedArguments = arguments;
				return *edits.LocalizedArguments;
			};
			for (size_t index = 0; index < arguments.Count; index++) {
				const auto &argument = arguments.Values[index];
				ImGui::PushID(static_cast<int>(index));
				const float width = ImGui::GetContentRegionAvail().x;
				ImGui::SetNextItemWidth(width * 0.3f);
				if (const auto name = drafts.EditText("##name", argument.Name.Text(), "name")) {
					const Name next(*name);
					bool duplicate = !next.IsValid();
					for (size_t other = 0; other < arguments.Count; other++)
						duplicate = duplicate || (other != index && arguments.Values[other].Name == next);
					if (!duplicate) edited().Values[index].Name = next;
				}
				ImGui::SameLine();
				ImGui::SetNextItemWidth(width * 0.2f);
				int type = static_cast<int>(argument.Type);
				if (ImGui::Combo("##type", &type, "String\0Number\0Date\0"))
					edited().Values[index].Type = static_cast<engine::gui::LocalizedArgumentType>(type);
				ImGui::SameLine();
				ImGui::SetNextItemWidth(width * 0.3f);
				if (argument.Type == engine::gui::LocalizedArgumentType::String) {
					if (const auto value = drafts.EditText("##value", argument.String);
						value &&
						value->size() <= engine::gui::LabelLocalizationArguments::MAXIMUM_STRING_BYTES)
						edited().Values[index].String = *value;
				} else {
					const bool number = argument.Type == engine::gui::LocalizedArgumentType::Number;
					const std::string current =
						number ? std::to_string(argument.Number) : std::to_string(argument.UnixSeconds);
					if (const auto value =
							drafts.EditText("##value", current, number ? "" : "unix seconds")) {
						const char *end = value->data() + value->size();
						if (number) {
							double parsed = 0.0;
							const auto result = engine::core::FromChars(value->data(), end, parsed);
							if (result.ec == std::errc{} && result.ptr == end && std::isfinite(parsed))
								edited().Values[index].Number = parsed;
						} else {
							int64_t parsed = 0;
							const auto result = std::from_chars(value->data(), end, parsed);
							if (result.ec == std::errc{} && result.ptr == end)
								edited().Values[index].UnixSeconds = parsed;
						}
					}
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Remove")) {
					auto &values = edited();
					for (size_t next = index + 1; next < values.Count; next++)
						values.Values[next - 1] = std::move(values.Values[next]);
					values.Values[--values.Count] = {};
					ImGui::PopID();
					break;
				}
				ImGui::PopID();
			}
			if (arguments.Count < engine::gui::LabelLocalizationArguments::MAXIMUM_ARGUMENTS &&
				ImGui::Button("Add argument")) {
				auto &values = edited();
				const size_t index = values.Count++;
				values.Values[index] = {
					Name("argument" + std::to_string(index + 1)),
					engine::gui::LocalizedArgumentType::String,
					""
				};
			}
		}

		void DrawAccessibility(const UiSummary &summary, Entity selected, bool hasList, size_t commandCount) {
			if (!hasList) {
				ImGui::TextDisabled("Focus a viewport showing this world");
				return;
			}
			const auto node = std::find_if(
				summary.SemanticNodes.begin(), summary.SemanticNodes.end(), [&](const auto &value) {
					return value.Instance == selected;
				}
			);
			if (node != summary.SemanticNodes.end()) {
				ImGui::Text(
					"%s \"%s\"%s",
					SemanticRoleName(node->Role),
					node->Name.c_str(),
					node->Focused ? ", focused" : ""
				);
			} else {
				ImGui::TextDisabled("Not exposed to assistive technology");
			}
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
			for (const auto &issue : summary.SemanticAudit.Issues)
				if (issue.Instance == selected) ImGui::TextUnformatted(SemanticIssueName(issue.Kind));
			ImGui::PopStyleColor();
			ImGui::TextDisabled(
				"viewport: %zu draw commands, %zu nodes%s, %zu issues%s",
				commandCount,
				summary.SemanticNodes.size(),
				summary.SemanticTruncated ? "+" : "",
				summary.SemanticAudit.Issues.size(),
				summary.SemanticAudit.Truncated ? "+" : ""
			);
		}
	}

	// The import menu and export button, and the import or export result. They
	// work on the active world and the selection, not on the drawn target.
	void Editor::DrawUiAuthoringFiles() {
		const char *openPrompt = nullptr;
		if (ImGui::Button("Import")) ImGui::OpenPopup("Import UI");
		if (ImGui::BeginPopup("Import UI")) {
			if (ImGui::Selectable("UI document (.aui)")) openPrompt = "Import UI Document";
			if (ImGui::Selectable("Design tokens (.json)")) openPrompt = "Import design tokens";
			if (ImGui::Selectable("Localization table (.csv)")) openPrompt = "Import localization";
			ImGui::EndPopup();
		}
		ImGui::SameLine();
		if (ImGui::Button("Export")) openPrompt = "Export UI Document";
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save the selected UI subtree as a .aui document");
		// Opened here rather than inside the menu, so each prompt replaces the
		// menu instead of nesting in it.
		if (openPrompt != nullptr) ImGui::OpenPopup(openPrompt);
		if (!UiDocumentStatus.empty()) {
			ImGui::SameLine();
			ImGui::TextUnformatted(UiDocumentStatus.c_str());
		}

		const Entity singleSelected =
			SelectionWorld == Active && Selection.size() == 1 ? Selection.front() : NULL_ENTITY;
		const bool editable =
			Active.IsValid() && AuthorityOf(Active) == EditAuthority::Authoritative && Commands != nullptr;
		if (engine::ui::FilePrompt("Import UI Document", UiDocumentImportPath, "Import", {".aui"}, true)) {
			engine::gui::UiDocument document;
			engine::gui::DocumentReport report;
			if (!ReadUiDocumentFile(UiDocumentImportPath, document, report)) {
				UiDocumentStatus =
					report.Issues.empty() ? "invalid UI document" : report.Issues.front().Message;
			} else if (!editable) {
				UiDocumentStatus = "open an editable world to import";
			} else if (const auto recording = Commands->TryBeginRecording("Import UI document")) {
				std::vector<Entity> roots;
				bool imported = false;
				const auto status = Universe->Enter(Active, [&](Store &store) {
					imported = ImportUiDocumentEdit(
						store, Active, singleSelected, document, *Commands, roots, report
					);
				});
				FinishRecording(*recording, imported ? FinishOperation::Commit : FinishOperation::Cancel);
				if (status != engine::world::WorldStatus::Ok) {
					UiDocumentStatus = "the edit world is unavailable";
				} else if (!imported) {
					UiDocumentStatus = report.Issues.empty() ? "could not import UI document"
															 : report.Issues.front().Message;
				} else {
					MarkModified();
					UiDocumentStatus = std::to_string(roots.size()) + " UI root(s) imported";
					if (!roots.empty()) Select(Active, roots.front(), false);
				}
			} else {
				UiDocumentStatus = "finish the active edit before importing";
			}
		}
		if (engine::ui::FilePrompt(
				"Import design tokens", UiThemeTokenImportPath, "Import", {".json"}, true
			)) {
			if (!editable) {
				UiDocumentStatus = "open an editable world to import";
			} else if (const auto recording = Commands->TryBeginRecording("Import design tokens")) {
				std::vector<Entity> roots;
				engine::gui::DocumentReport report;
				bool imported = false;
				const auto status = Universe->Enter(Active, [&](Store &store) {
					imported = ImportUiDesignTokensFileEdit(
						store, Active, singleSelected, UiThemeTokenImportPath, *Commands, roots, report
					);
				});
				FinishRecording(*recording, imported ? FinishOperation::Commit : FinishOperation::Cancel);
				if (status != engine::world::WorldStatus::Ok) {
					UiDocumentStatus = "the edit world is unavailable";
				} else if (!imported) {
					UiDocumentStatus = report.Issues.empty() ? "could not import design tokens"
															 : report.Issues.front().Message;
				} else {
					MarkModified();
					UiDocumentStatus = "design token theme imported";
					if (!roots.empty()) Select(Active, roots.front(), false);
				}
			} else {
				UiDocumentStatus = "finish the active edit before importing";
			}
		}
		if (engine::ui::FilePrompt(
				"Import localization", UiLocalizationImportPath, "Import", {".csv"}, true
			)) {
			if (!editable) {
				UiDocumentStatus = "open an editable world to import";
			} else if (const auto recording = Commands->TryBeginRecording("Import localization")) {
				engine::gui::DocumentReport report;
				Entity table = NULL_ENTITY;
				bool imported = false;
				const auto status = Universe->Enter(Active, [&](Store &store) {
					imported = ImportUiLocalizationFileEdit(
						store, Active, UiLocalizationImportPath, *Commands, table, report
					);
				});
				FinishRecording(*recording, imported ? FinishOperation::Commit : FinishOperation::Cancel);
				if (status != engine::world::WorldStatus::Ok) {
					UiDocumentStatus = "the edit world is unavailable";
				} else if (!imported) {
					UiDocumentStatus = report.Issues.empty() ? "could not import localization"
															 : report.Issues.front().Message;
				} else {
					MarkModified();
					UiDocumentStatus = "localization table imported";
				}
			} else {
				UiDocumentStatus = "finish the active edit before importing";
			}
		}
		if (engine::ui::FilePrompt("Export UI Document", UiDocumentExportPath, "Export", {".aui"}, false)) {
			engine::gui::UiDocument document;
			engine::gui::DocumentReport report;
			bool exported = false;
			if (SelectionWorld.IsValid() && Selection.size() == 1) {
				const Entity selected = Selection.front();
				Universe->Enter(SelectionWorld, [&](Store &store) {
					exported = engine::gui::ExportDocument(store, selected, document, report);
				});
			}
			if (!exported) {
				UiDocumentStatus = report.Issues.empty() ? "select one GUI subtree to export"
														 : report.Issues.front().Message;
			} else if (!WriteUiDocumentFile(UiDocumentExportPath, document, report)) {
				UiDocumentStatus =
					report.Issues.empty() ? "could not write UI document" : report.Issues.front().Message;
			} else {
				UiDocumentStatus = "UI document exported";
			}
		}
	}

	void Editor::DrawUiAuthoring() {
		const auto discardDraft = [&] {
			if (!UiAuthoringDraftWorld.IsValid() && UiAuthoringTextDrafts.empty()) return;
			UiAuthoringDraftWorld = {};
			UiAuthoringDraftEntity = 0;
			UiAuthoringDraftStoreIdentity = 0;
			UiAuthoringDraftSelectionRevision = SelectionChangeRevision;
			UiAuthoringDraftEpoch++;
			UiAuthoringTextDrafts.clear();
		};
		const auto discardChangedHiddenSelection = [&] {
			if (UiAuthoringDraftWorld.IsValid() &&
				UiAuthoringDraftSelectionRevision != SelectionChangeRevision) {
				discardDraft();
			}
		};
		if (!ShowUiAuthoring) {
			discardChangedHiddenSelection();
			return;
		}
		if (!BeginPanel("UI Authoring", &ShowUiAuthoring)) {
			discardChangedHiddenSelection();
			ImGui::End();
			return;
		}
		DrawUiAuthoringFiles();
		ImGui::Separator();
		if (!SelectionWorld.IsValid() || Selection.size() != 1) {
			discardDraft();
			ImGui::TextDisabled(
				"%s",
				Selection.size() > 1 ? "Select one UI instance"
									 : "Select a ScreenGui, GuiObject or UI modifier in Explorer"
			);
			ImGui::End();
			return;
		}

		const Entity selected = Selection.front();
		uint64_t selectedStoreIdentity = 0;
		UiSummary summary;
		const bool hasList =
			FocusedViewport < GuiLists.size() && ViewportWorld(FocusedViewport) == SelectionWorld;
		const size_t commandCount = hasList ? GuiLists[FocusedViewport].Commands().Commands.size() : 0;

		Universe->Enter(SelectionWorld, [&](Store &store) {
			if (!store.Alive(selected)) return;
			selectedStoreIdentity = store.Identity();
			const NamedInstance self = DescribeInstance(store, selected);
			summary.InstanceName = self.InstanceName;
			summary.ClassName = self.ClassName;
			if (const Entity parent = store.ParentOf(selected); parent != NULL_ENTITY)
				summary.Parent = DescribeInstance(store, parent);
			summary.IsGui = store.IsA(selected, engine::gui::GuiClass("GuiBase"));
			summary.IsCollector = store.IsA(selected, engine::gui::GuiClass("LayerCollector"));
			if (const auto *value = store.Get<engine::gui::StyleClass>(selected)) summary.StyleClass = *value;
			if (const auto *value = store.Get<engine::gui::UIStyle>(selected)) {
				summary.HasStyle = true;
				summary.Style = *value;
			}
			if (const auto *value = store.Get<engine::gui::UITheme>(selected)) {
				summary.HasTheme = true;
				summary.Theme = *value;
			}
			if (const auto *value = store.Get<engine::gui::ThemeBinding>(selected))
				summary.ThemeBinding = *value;
			if (const auto *value = store.Get<engine::gui::Binding>(selected)) {
				summary.HasBinding = true;
				summary.Binding = *value;
				if (const auto *output = store.Get<engine::gui::BindingOutput>(selected))
					summary.BindingOutput = *output;
			}
			if (const auto *value = store.Get<engine::gui::AnimationPlayback>(selected)) {
				summary.HasAnimation = true;
				summary.Animation = *value;
			}
			if (const auto *value = store.Get<engine::gui::LabelPresentation>(selected)) {
				summary.LabelPresentation = *value;
				summary.HasLabel = true;
			}
			if (const auto *value = store.Get<engine::gui::LabelLocalizationArguments>(selected)) {
				summary.HasLabel = true;
				summary.LocalizedArguments = *value;
			}
			if (summary.IsGui) {
				store.EachChild(selected, [&](Entity child) {
					for (const auto &[className, label] : MODIFIER_CLASSES) {
						if (!store.IsA(child, engine::gui::GuiClass(className))) continue;
						summary.Modifiers.push_back(DescribeInstance(store, child));
						return;
					}
				});
			}
			if (summary.IsCollector) {
				store.Each<const engine::gui::UITheme>([&](Entity entity, const engine::gui::UITheme &) {
					summary.Themes.push_back(DescribeInstance(store, entity));
				});
			}
			if (const auto *value = store.Get<engine::gui::ResolvedStyle>(selected)) {
				summary.ResolvedStyle = *value;
				summary.HasResolvedStyle = true;
				Entity collector = selected;
				while (collector != NULL_ENTITY &&
					   !store.IsA(collector, engine::gui::GuiClass("LayerCollector")))
					collector = store.ParentOf(collector);
				if (collector != NULL_ENTITY) {
					engine::gui::StyleSet direct;
					engine::gui::CollectDirectStyleValues(store, selected, direct);
					std::array<engine::gui::StyleRule, engine::gui::MAXIMUM_STYLE_RULES> rules{};
					size_t count = 0;
					bool overflow = false;
					store.EachChild(selected, [&](Entity child) {
						const auto *style = store.Get<engine::gui::UIStyle>(child);
						if (style == nullptr) return;
						if (count == rules.size()) {
							overflow = true;
							return;
						}
						rules[count] = style->Rule;
						summary.StyleRuleNames[count++] = store.InstanceNameOf(child);
					});
					const engine::gui::StyleSet *theme = nullptr;
					if (const auto *binding = store.Get<engine::gui::ThemeBinding>(collector);
						binding != nullptr && store.Alive(binding->Theme)) {
						if (const auto *boundTheme = store.Get<engine::gui::UITheme>(binding->Theme)) {
							theme = &boundTheme->Tokens;
							summary.StyleThemeName = store.InstanceNameOf(binding->Theme);
						}
					}
					const engine::gui::StyleSet emptyTheme;
					summary.HasStyleTrace =
						!overflow &&
						engine::gui::ResolveStyleTrace(
							theme != nullptr ? *theme : emptyTheme,
							summary.StyleClass.Names,
							{rules.data(), count},
							direct,
							summary.ResolvedStyle.State,
							summary.StyleTrace
						) &&
						StyleValuesMatch(summary.ResolvedStyle.Values, summary.StyleTrace.Values);
				}
			}
			if (hasList && summary.IsGui) {
				const engine::gui::SemanticSnapshot snapshot =
					engine::gui::CompileSemantics(store, GuiLists[FocusedViewport].Commands());
				summary.SemanticNodes = snapshot.Nodes;
				summary.SemanticTruncated = snapshot.Truncated;
				summary.SemanticAudit = engine::gui::AuditSemantics(snapshot);
			}
		});

		if (!IsUi(summary)) {
			discardDraft();
			ImGui::TextDisabled(
				"%s is not UI. Select a ScreenGui, GuiObject or UI modifier",
				TextOf(summary.InstanceName, "This")
			);
			ImGui::End();
			return;
		}
		if (UiAuthoringDraftWorld != SelectionWorld || UiAuthoringDraftEntity != selected.Id ||
			UiAuthoringDraftStoreIdentity != selectedStoreIdentity ||
			UiAuthoringDraftSelectionRevision != SelectionChangeRevision) {
			UiAuthoringDraftWorld = SelectionWorld;
			UiAuthoringDraftEntity = selected.Id;
			UiAuthoringDraftStoreIdentity = selectedStoreIdentity;
			UiAuthoringDraftSelectionRevision = SelectionChangeRevision;
			UiAuthoringDraftEpoch++;
			UiAuthoringTextDrafts.clear();
			UiAuthoringNameDraft.clear();
		}
		// Widget state belongs to an instance in one world, not to an entity id alone.
		ImGui::PushID(static_cast<int>(SelectionWorld.Index));
		ImGui::PushID(static_cast<int>(selected.Id));
		ImGui::PushID(static_cast<int>(selected.Id >> 32U));
		ImGui::PushID(static_cast<int>(UiAuthoringDraftEpoch));
		Drafts drafts{
			UiAuthoringTextDrafts, std::to_string(selected.Id) + ":", selected, UiAuthoringDraftEpoch
		};
		AuthoringEdits edits;

		DrawTarget(summary, edits);
		constexpr ImGuiTreeNodeFlags open = ImGuiTreeNodeFlags_DefaultOpen;
		if (summary.IsGui) {
			if (ImGui::CollapsingHeader("Style", open)) DrawStyle(summary, drafts, edits);
			if (ImGui::CollapsingHeader("Modifiers", open)) DrawModifiers(summary, edits);
			if (summary.HasLabel && ImGui::CollapsingHeader("Localization", open))
				DrawLocalization(summary, drafts, edits);
			if (ImGui::CollapsingHeader("Accessibility", open))
				DrawAccessibility(summary, selected, hasList, commandCount);
		}
		if (summary.HasStyle && ImGui::CollapsingHeader("Style rule", open))
			DrawStyleRule(summary, drafts, UiAuthoringNameDraft, edits);
		if (summary.HasTheme && ImGui::CollapsingHeader("Theme tokens", open))
			DrawThemeTokens(summary, drafts, UiAuthoringNameDraft, edits);
		if (summary.HasBinding && ImGui::CollapsingHeader("Binding", open))
			DrawBinding(summary, drafts, edits);
		if (summary.HasAnimation && ImGui::CollapsingHeader("Animation", open))
			DrawAnimation(summary, drafts, UiAuthoringNameDraft, edits);

		ImGui::PopID();
		ImGui::PopID();
		ImGui::PopID();
		ImGui::PopID();
		ImGui::End();

		const bool authoritative =
			Commands != nullptr && AuthorityOf(SelectionWorld) == EditAuthority::Authoritative;
		if (edits.Property && authoritative) {
			bool wrote = false;
			Universe->Enter(SelectionWorld, [&](Store &store) {
				const auto *property = PropertyOf(store, selected, edits.Property->Property);
				engine::game::PropertyValue before;
				if (property == nullptr || !engine::game::ReadProperty(store, selected, *property, before) ||
					!engine::game::WriteAuthoredProperty(store, selected, *property, edits.Property->Value))
					return;
				engine::game::PropertyValue after;
				if (!engine::game::ReadProperty(store, selected, *property, after) ||
					engine::game::ValuesEqual(before, after))
					return;
				Commands->RecordProperty(
					SelectionWorld,
					selected,
					edits.Property->Property,
					before,
					after,
					edits.Property->Description
				);
				wrote = true;
			});
			if (wrote) MarkModified();
		}

		const auto replaceComponent = [&](const auto &component, std::string_view description) {
			if (!authoritative) return;
			const auto recording = Commands->TryBeginRecording(std::string(description));
			if (!recording) return;
			bool wrote = false;
			Universe->Enter(SelectionWorld, [&](Store &store) {
				using Component = std::decay_t<decltype(component)>;
				if (!store.Alive(selected)) return;
				const Component *before = store.Get<Component>(selected);
				if (before == nullptr) return;
				const Component copy = *before;
				(void)RecordComponentChange(
					store, *Commands, SelectionWorld, selected, copy, component, description, wrote
				);
			});
			FinishRecording(*recording, wrote ? FinishOperation::Commit : FinishOperation::Cancel);
			if (wrote) MarkModified();
		};
		if (edits.Theme) replaceComponent(*edits.Theme, "Edit UI theme token");
		if (edits.Animation) replaceComponent(*edits.Animation, "Edit UI animation keyframe");
		if (edits.StyleClass) replaceComponent(*edits.StyleClass, "Edit UI style classes");
		if (edits.Style) replaceComponent(*edits.Style, "Edit UI style rule");
		if (edits.LocalizedArguments)
			replaceComponent(*edits.LocalizedArguments, "Edit UI localized argument");
		if (edits.ExtractToTheme && authoritative) {
			if (const auto recording = Commands->TryBeginRecording("Extract repeated UI style values")) {
				bool wrote = false;
				Universe->Enter(SelectionWorld, [&](Store &store) {
					UiDocumentStatus =
						ExtractRepeatedDirectValues(store, *Commands, SelectionWorld, selected, wrote);
				});
				FinishRecording(*recording, wrote ? FinishOperation::Commit : FinishOperation::Cancel);
				if (wrote) MarkModified();
			}
		}
		if (edits.InsertModifier) InsertInstance(SelectionWorld, *edits.InsertModifier, selected);
		if (edits.SelectInstance != NULL_ENTITY) Select(SelectionWorld, edits.SelectInstance, false);
	}
}
