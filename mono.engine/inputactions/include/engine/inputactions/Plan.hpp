#pragma once

// A map compiled for evaluation: dense numbers, no strings compared and nothing
// allocated.
//
// Dense indices belong to one plan. Nothing outside this module keeps one
// across a commit; a file, a profile and a script use names.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Map.hpp>
#include <engine/inputactions/Profile.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::inputactions {

	// No control, action or binding.
	inline constexpr uint16_t NO_INDEX = 0xffff;

	// A control some binding reads.
	//
	// @since v0.28
	struct PlanControl {
		// Which control.
		ControlId Id;
		// Its catalogue row, or null for a virtual one.
		const ControlDescription *Row = nullptr;
		// Its place in `Plan::Modifiers`, or `NO_INDEX`.
		uint16_t Modifier = NO_INDEX;
	};

	// A processor with its curve points held by the plan.
	//
	// @since v0.28
	struct PlanProcessor {
		// Which transform, and its numbers.
		//@{
		ProcessorKind Kind = ProcessorKind::Normalize;
		float Minimum = 0.0f;
		float Maximum = 1.0f;
		core::Vector3 Amount{1.0f, 1.0f, 1.0f};
		//@}
		// `Curve` points, in `Plan::Points`.
		//@{
		uint32_t FirstPoint = 0;
		uint8_t PointCount = 0;
		//@}
	};

	// One compiled binding.
	//
	// @since v0.28
	struct PlanBinding {
		// The action it belongs to, and the action it reads if it reads one.
		//@{
		uint16_t Action = 0;
		uint16_t Source = NO_INDEX;
		//@}
		// Its controls and then its modifiers, in `Plan::Parts`.
		//@{
		uint32_t FirstPart = 0;
		uint8_t PartCount = 0;
		uint8_t ModifierCount = 0;
		//@}
		// Its transforms, in `Plan::Processors`.
		//@{
		uint8_t ProcessorCount = 0;
		uint32_t FirstProcessor = 0;
		//@}
		// How the parts combine, and when the result counts.
		//@{
		BindingShape Shape = BindingShape::Control;
		InteractionDefinition Interaction;
		uint32_t StepTicks = 0;
		//@}
		// The authored switches.
		//@{
		bool Exact = false;
		bool LatestWins = false;
		bool Unbounded = false;
		bool WhileProcessed = false;
		//@}
	};

	// One compiled action.
	//
	// @since v0.28
	struct PlanAction {
		// The stable name.
		core::Name Name;
		// The authored policy.
		//@{
		ValueKind Kind = ValueKind::Boolean;
		Aggregation Combine = Aggregation::Highest;
		ConsumeMode Consume = ConsumeMode::Active;
		//@}
		// Whether a press turns it on and the next one off.
		bool Toggled = false;
		// Its bindings, in `Plan::Bindings`.
		//@{
		uint16_t FirstBinding = 0;
		uint8_t BindingCount = 0;
		//@}
		// Its contexts, in `Plan::ActionContexts`.
		//@{
		uint8_t ContextCount = 0;
		uint32_t FirstContext = 0;
		//@}
	};

	// One compiled context.
	//
	// @since v0.28
	struct PlanContext {
		// The stable name.
		core::Name Name;
		// The authored policy.
		//@{
		int32_t Priority = 0;
		bool Active = false;
		bool Modal = false;
		//@}
	};

	// A compiled map. Immutable once made, and shared by the slots that use it.
	//
	// @since v0.28
	class Plan {
	  public:
		// Compiles a normalized map.
		//
		// @param access What a person asked for: the actions to toggle, honoured where
		//               allowed, and how a chord may be pressed. The rest of it is in
		//               the map already, by `ApplyProfile`.
		explicit Plan(MapDefinition map, const Accessibility &access = {});

		// The definition this was made from, overrides included.
		const MapDefinition &Source() const {
			return Definition;
		}

		// The tables, in map order.
		//@{
		std::vector<PlanControl> Controls;
		std::vector<PlanAction> Actions;
		std::vector<PlanBinding> Bindings;
		std::vector<PlanProcessor> Processors;
		std::vector<PlanContext> Contexts;
		std::vector<uint16_t> Parts;
		std::vector<uint16_t> ActionContexts;
		std::vector<core::Vector2> Points;
		//@}

		// The controls some binding wants held with it, when this person may let go of
		// one early. Empty for everybody else, who then pays nothing for it.
		std::vector<uint16_t> Modifiers;
		// `Accessibility`'s two ways to do that.
		//@{
		bool StickyModifiers = false;
		double ChordSeconds = 0.0;
		//@}

		// The keyboard modifiers an `Exact` binding looks at, or `NO_INDEX`.
		std::array<uint16_t, 6> KeyboardModifiers;

		// The index of an action or context, or `NO_INDEX`.
		//@{
		uint16_t FindAction(core::Name name) const;
		uint16_t FindContext(core::Name name) const;
		//@}

		// The index of a control some binding reads, or `NO_INDEX`.
		uint16_t FindControl(ControlId control) const;

		// The controls of one device kind that a change at a storage place moves,
		// called with each index.
		template <typename Visit>
		void EachControlAt(DeviceKind device, ControlStorage storage, uint8_t index, Visit &&visit) const {
			if (storage == ControlStorage::Digital) {
				const uint16_t found = Digital[static_cast<size_t>(device)][index];
				if (found != NO_INDEX) visit(found);
				return;
			}
			const bool relative =
				storage == ControlStorage::Relative || storage == ControlStorage::RelativePair;
			const auto width = [](ControlStorage kind) {
				return kind == ControlStorage::AnalogPair || kind == ControlStorage::RelativePair ? 2 : 1;
			};
			for (const uint16_t dense : Analog[static_cast<size_t>(device)]) {
				const ControlDescription &row = *Controls[dense].Row;
				if (row.IsRelative() != relative) continue;
				if (row.Index < index + width(storage) && index < row.Index + width(row.Storage))
					visit(dense);
			}
		}

	  private:
		uint16_t Intern(std::string_view path);

		MapDefinition Definition;
		std::unordered_map<uint32_t, uint16_t> ByControl;
		std::unordered_map<uint32_t, uint16_t> ByAction;
		std::unordered_map<uint32_t, uint16_t> ByContext;
		std::array<std::array<uint16_t, 256>, static_cast<size_t>(DeviceKind::Count)> Digital;
		std::array<std::vector<uint16_t>, static_cast<size_t>(DeviceKind::Count)> Analog;
	};
}
