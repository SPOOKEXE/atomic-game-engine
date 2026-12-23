#include <engine/inputactions/Plan.hpp>

#include <algorithm>

namespace engine::inputactions {

	namespace {
		using scene::KeyCode;
		constexpr std::array<KeyCode, 6> MODIFIER_KEYS{
			KeyCode::LeftShift,
			KeyCode::RightShift,
			KeyCode::LeftControl,
			KeyCode::RightControl,
			KeyCode::LeftAlt,
			KeyCode::RightAlt
		};

		uint16_t Lookup(const std::unordered_map<uint32_t, uint16_t> &table, uint32_t key) {
			const auto found = table.find(key);
			return found == table.end() ? NO_INDEX : found->second;
		}
	}

	Plan::Plan(MapDefinition map, const Accessibility &access)
		: StickyModifiers(access.StickyModifiers), ChordSeconds(static_cast<double>(access.ChordSeconds)),
		  Definition(std::move(map)) {
		for (auto &row : Digital)
			row.fill(NO_INDEX);
		KeyboardModifiers.fill(NO_INDEX);

		Contexts.reserve(Definition.Contexts.size());
		for (const ContextDefinition &context : Definition.Contexts) {
			const core::Name name(context.Name);
			ByContext.emplace(name.Id(), static_cast<uint16_t>(Contexts.size()));
			Contexts.push_back({name, context.Priority, context.Active, context.Modal});
		}
		// Named first, so a binding can point at an action listed after its own.
		Actions.reserve(Definition.Actions.size());
		for (const ActionDefinition &action : Definition.Actions) {
			const core::Name name(action.Name);
			ByAction.emplace(name.Id(), static_cast<uint16_t>(Actions.size()));
			PlanAction &row = Actions.emplace_back();
			row.Name = name;
			row.Kind = action.Kind;
			row.Combine = action.Combine;
			row.Consume = action.Consume;
			row.Toggled = action.Toggleable && std::ranges::count(access.Toggles, action.Name) > 0;
			row.FirstContext = static_cast<uint32_t>(ActionContexts.size());
			row.ContextCount = static_cast<uint8_t>(action.Contexts.size());
			for (const std::string &context : action.Contexts)
				ActionContexts.push_back(FindContext(core::Name(context)));
		}

		const bool early = StickyModifiers || ChordSeconds > 0.0;
		bool exact = false;
		for (size_t index = 0; index < Definition.Actions.size(); index++) {
			const ActionDefinition &action = Definition.Actions[index];
			Actions[index].FirstBinding = static_cast<uint16_t>(Bindings.size());
			for (const BindingDefinition &binding : action.Bindings) {
				// An override may have emptied it.
				if (std::ranges::all_of(binding.Controls, &std::string::empty)) continue;
				PlanBinding &row = Bindings.emplace_back();
				row.Action = static_cast<uint16_t>(index);
				row.Shape = binding.Shape;
				row.Interaction = binding.Interaction;
				row.StepTicks = binding.StepTicks;
				row.Exact = binding.Exact;
				row.LatestWins = binding.LatestWins;
				row.Unbounded = binding.Unbounded;
				row.WhileProcessed = binding.WhileProcessed;
				row.FirstPart = static_cast<uint32_t>(Parts.size());
				exact = exact || binding.Exact;
				if (binding.Shape == BindingShape::Action) {
					row.Source = FindAction(core::Name(binding.Controls[0]));
				} else {
					row.PartCount = static_cast<uint8_t>(binding.Controls.size());
					for (const std::string &path : binding.Controls)
						Parts.push_back(Intern(path));
				}
				row.ModifierCount = static_cast<uint8_t>(binding.Modifiers.size());
				for (const std::string &path : binding.Modifiers) {
					const uint16_t control = Intern(path);
					Parts.push_back(control);
					if (!early || control == NO_INDEX || Controls[control].Modifier != NO_INDEX) continue;
					Controls[control].Modifier = static_cast<uint16_t>(Modifiers.size());
					Modifiers.push_back(control);
				}
				row.FirstProcessor = static_cast<uint32_t>(Processors.size());
				row.ProcessorCount = static_cast<uint8_t>(binding.Processors.size());
				for (const ProcessorDefinition &processor : binding.Processors) {
					Processors.push_back(
						{processor.Kind,
						 processor.Minimum,
						 processor.Maximum,
						 processor.Amount,
						 static_cast<uint32_t>(Points.size()),
						 static_cast<uint8_t>(processor.Points.size())}
					);
					Points.insert(Points.end(), processor.Points.begin(), processor.Points.end());
				}
				Actions[index].BindingCount++;
			}
		}
		if (exact) {
			for (size_t key = 0; key < MODIFIER_KEYS.size(); key++)
				KeyboardModifiers[key] = Intern(PathOf(KeyControl(MODIFIER_KEYS[key])));
		}
	}

	uint16_t Plan::Intern(std::string_view path) {
		const ControlId control = inputactions::FindControl(path);
		if (!control.IsValid()) return NO_INDEX;
		const auto [found, fresh] = ByControl.emplace(control.Value, static_cast<uint16_t>(Controls.size()));
		if (!fresh) return found->second;
		const ControlDescription *row = DescriptionOf(control);
		Controls.push_back({control, row});
		if (row != nullptr) {
			const auto device = static_cast<size_t>(row->Device);
			if (row->Storage == ControlStorage::Digital)
				Digital[device][row->Index] = found->second;
			else
				Analog[device].push_back(found->second);
		}
		return found->second;
	}

	uint16_t Plan::FindAction(core::Name name) const {
		return Lookup(ByAction, name.Id());
	}
	uint16_t Plan::FindContext(core::Name name) const {
		return Lookup(ByContext, name.Id());
	}
	uint16_t Plan::FindControl(ControlId control) const {
		return Lookup(ByControl, control.Value);
	}
}
