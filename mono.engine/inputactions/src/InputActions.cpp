#include <engine/core/Log.hpp>
#include <engine/inputactions/InputActions.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::inputactions {

	namespace {
		using scene::KeyCode;

		constexpr size_t KEYBOARD_KEYS = static_cast<size_t>(KeyCode::KeyboardCount);
		static_assert(
			KEYBOARD_KEYS * 2 <= 256, "the keyboard's logical and physical keys fit DeviceLevels::Digital"
		);

		// Marks a generation worked out from a world row, which no adapter makes.
		constexpr uint32_t DERIVED_GENERATION = 0x80000000u;
		// How far a stick or trigger travels before a rebinding takes it.
		constexpr float CAPTURE_LEVEL = 0.7f;
		// How far one travels before its pad is the one its player uses.
		constexpr float USED_LEVEL = 0.25f;

		constexpr std::array<std::string_view, 3> PHASE_NAMES{"Waiting", "Started", "Performed"};
		constexpr std::array<std::string_view, static_cast<size_t>(TransitionKind::Count)> TRANSITION_NAMES{
			"Started", "Performed", "Changed", "Completed", "Cancelled"
		};
		constexpr std::array<std::string_view, 6> REBIND_NAMES{
			"None", "Capturing", "Conflicted", "Committed", "Cancelled", "TimedOut"
		};

		constexpr uint8_t DeviceBit(DeviceKind kind) {
			return static_cast<uint8_t>(1u << static_cast<uint8_t>(kind));
		}

		size_t WidthOf(ControlStorage storage) {
			return storage == ControlStorage::AnalogPair || storage == ControlStorage::RelativePair ? 2 : 1;
		}

		float ComponentOf(const ActionValue &value, size_t axis) {
			return axis == 0 ? value.Frame.Position.X : value.Frame.Position.Y;
		}

		// The digital bit of a logical key, and of the key at a place on the board.
		uint8_t KeyBit(size_t key) {
			return static_cast<uint8_t>(key);
		}

		bool IsModifier(ControlId control) {
			for (const KeyCode key :
				 {KeyCode::LeftShift,
				  KeyCode::RightShift,
				  KeyCode::LeftControl,
				  KeyCode::RightControl,
				  KeyCode::LeftAlt,
				  KeyCode::RightAlt}) {
				if (control == KeyControl(key)) return true;
			}
			return false;
		}

		void ClearLevels(DeviceLevels &levels) {
			levels.Digital = {};
			levels.Analog = {};
			for (ActionValue &field : levels.Fields)
				field = ActionValue::Neutral(field.Kind);
		}
	}

	std::string_view Describe(ActionPhase phase) {
		return PHASE_NAMES[static_cast<size_t>(phase)];
	}
	std::string_view Describe(TransitionKind kind) {
		return kind < TransitionKind::Count ? TRANSITION_NAMES[static_cast<size_t>(kind)]
											: std::string_view{};
	}
	std::string_view Describe(RebindPhase phase) {
		return REBIND_NAMES[static_cast<size_t>(phase)];
	}

	InputActions::InputActions() : Merged(DefaultMap()), Queue(EVENT_CAPACITY) {
		for (uint8_t index = 0; index < FIRST_PAD_DEVICE; index++) {
			Registry.At(index).Slot = 0;
			TickLevels[index].Generation = Registry.At(index).Handle.Generation;
			FrameLevels[index].Generation = Registry.At(index).Handle.Generation;
		}
		Slots[0].Active = true;
		TakeTouchRows();
		Commit();
	}

	// --- the map ---------------------------------------------------------------

	bool InputActions::SetLayer(
		std::string_view owner, int32_t order, MapDefinition map, std::vector<MapIssue> &issues
	) {
		std::vector<NamedLayer> layers = Layers;
		std::erase_if(layers, [owner](const NamedLayer &layer) { return layer.Owner == owner; });
		// The engine's default map is a layer of its own.
		if (layers.size() + 1 >= MAXIMUM_LAYERS) {
			issues.push_back(
				{"", "is one map more than the " + std::to_string(MAXIMUM_LAYERS) + " allowed", true}
			);
			return false;
		}
		layers.push_back({std::string(owner), order, std::move(map)});
		std::ranges::sort(layers, [](const NamedLayer &left, const NamedLayer &right) {
			return left.Order != right.Order ? left.Order < right.Order : left.Owner < right.Owner;
		});
		std::vector<MapDefinition> stack{DefaultMap()};
		for (const NamedLayer &layer : layers)
			stack.push_back(layer.Map);
		MapDefinition merged = MergeMaps(stack);
		if (!NormalizeMap(merged, issues)) return false;
		Layers = std::move(layers);
		if (merged != Merged) Install(std::move(merged));
		return true;
	}

	void InputActions::Install(MapDefinition merged) {
		const std::optional<JoinDefinition> before = std::exchange(Merged, std::move(merged)).Join;
		Revision++;
		for (SlotState &slot : Slots)
			slot.PlanDirty = true;
		if (before != Merged.Join) SeatPads(!Merged.Join);
		TakeTouchRows();
	}

	void InputActions::TakeTouchRows() {
		std::vector<TouchControlDefinition> rows = Merged.Touch;
		std::erase_if(rows, [](const TouchControlDefinition &row) { return row.Hidden; });
		if (std::ranges::equal(rows, Surface.Controls(), {}, {}, &TouchControlState::Definition)) return;
		Surface.ReleaseAll();
		DrainTouch();
		// Its fields are the rows, so other rows are another device.
		(void)CloseSource(std::exchange(TouchSource, DeviceHandle{}));
		Surface.SetControls(rows);
		SettleTouchSource();
	}

	bool InputActions::RemoveLayer(std::string_view owner) {
		if (std::erase_if(Layers, [owner](const NamedLayer &layer) { return layer.Owner == owner; }) == 0)
			return false;
		std::vector<MapDefinition> stack{DefaultMap()};
		for (const NamedLayer &layer : Layers)
			stack.push_back(layer.Map);
		MapDefinition merged = MergeMaps(stack);
		std::vector<MapIssue> issues;
		// What is left may have leaned on the layer that went. The default alone
		// always stands.
		if (!NormalizeMap(merged, issues)) {
			ENGINE_WARN(
				"the input maps left without '{}' do not fit together: {}", owner, issues.front().Message
			);
			Layers.clear();
			merged = DefaultMap();
		}
		Install(std::move(merged));
		return true;
	}

	const MapDefinition *InputActions::Layer(std::string_view owner) const {
		const auto found = std::ranges::find(Layers, owner, &NamedLayer::Owner);
		return found == Layers.end() ? nullptr : &found->Map;
	}

	// --- players ---------------------------------------------------------------

	const SlotState *InputActions::Slot(uint8_t slot) const {
		return slot < Slots.size() && Slots[slot].Active ? &Slots[slot] : nullptr;
	}

	bool InputActions::ActivateSlot(uint8_t slot) {
		if (!Activate(slot)) return false;
		TakeSeatsOf(slot);
		return true;
	}

	bool InputActions::Activate(uint8_t slot) {
		if (slot >= Slots.size() || Slots[slot].Active) return false;
		Slots[slot] = {};
		Slots[slot].Active = true;
		InstallPlan(slot);
		RebuildOrder(slot);
		return true;
	}

	bool InputActions::DeactivateSlot(uint8_t slot) {
		if (slot == 0 || slot >= Slots.size() || !Slots[slot].Active) return false;
		Silence(slot);
		for (DeviceRecord &record : std::span(&Registry.At(0), MAXIMUM_DEVICES)) {
			if (record.Slot != slot) continue;
			record.Slot = NO_SLOT;
			// It waits for somebody, and is not the first player's by default.
			Settled.set(record.Handle.Index);
			if (record.Connected) Noticed.Push({record.Handle, DeviceChange::Unassigned, slot});
		}
		std::erase_if(Reserved, [slot](const Reservation &kept) { return kept.Slot == slot; });
		ForgetSeatsOf(slot);
		StopRumbles(slot);
		LastUsed[slot] = {};
		Slots[slot] = {};
		if (Session && Registry.Find(Session->Device()) != nullptr &&
			Registry.Find(Session->Device())->Slot == NO_SLOT)
			Session.reset();
		TunePads();
		// The next player here counts profile revisions from the start again.
		Bound[slot] = {};
		return true;
	}

	bool InputActions::MoveDevice(DeviceHandle device, uint8_t slot) {
		DeviceRecord *record = Registry.Find(device);
		if (record == nullptr || (slot != NO_SLOT && Slot(slot) == nullptr)) return false;
		const uint8_t before = record->Slot;
		if (before == slot) return true;
		if (Session && Session->Device() == device) (void)EndCalibration(false);
		record->Slot = slot;
		TunePads();
		if (before != NO_SLOT) {
			Refresh(before, true);
			Refresh(before, false);
			Pass(before, false, {NO_INDEX, true});
			Noticed.Push({device, DeviceChange::Unassigned, before});
		}
		if (slot != NO_SLOT) {
			Refresh(slot, true);
			Refresh(slot, false);
			Gate(Slots[slot]);
			Noticed.Push({device, DeviceChange::Assigned, slot});
			if (Slots[slot].Model.empty()) FollowModel(device.Index);
		}
		return true;
	}

	bool InputActions::SetProfile(uint8_t slot, InputProfile profile) {
		if (Slot(slot) == nullptr) return false;
		SlotState &state = Slots[slot];
		profile.Access = ClampAccessibility(std::move(profile.Access));
		if (profile == state.Profile) return true;
		state.Profile = std::move(profile);
		state.ProfileRevision++;
		state.PlanDirty = true;
		TunePads();
		return true;
	}

	// --- calibration -----------------------------------------------------------

	void InputActions::TunePads() {
		for (size_t pad = 0; pad < Tunings.size(); pad++) {
			PadTuning &tuning = Tunings[pad];
			tuning = {};
			const DeviceRecord &record = Registry.At(static_cast<uint8_t>(FIRST_PAD_DEVICE + pad));
			if (!record.Connected) continue;
			const std::string model = ModelOf(record);
			if (const SlotState *slot = Slot(record.Slot); slot != nullptr) {
				tuning.Rumble = slot->Profile.Access.RumbleStrength;
				if (const PadProfile *own = slot->Profile.PadOf(model); own != nullptr)
					tuning.Rumble = own->Settings.RumbleStrength.value_or(tuning.Rumble);
			}
			const auto known = std::ranges::find(Calibrated, model, &PadCalibration::Model);
			if (model.empty() || known == Calibrated.end()) continue;
			for (const AxisCalibration &axis : known->Axes) {
				const ControlDescription *control = DescriptionOf(FindControl(axis.Control));
				if (control->Device != record.Kind) continue;
				tuning.Axes[control->Index] = axis.Reach;
				tuning.Corrected.set(control->Index);
			}
		}
	}

	float InputActions::Corrected(uint8_t device, size_t index, float reported) const {
		if (device < FIRST_PAD_DEVICE || device >= END_PAD_DEVICE) return reported;
		const PadTuning &tuning = Tunings[device - FIRST_PAD_DEVICE];
		return tuning.Corrected.test(index) ? tuning.Axes[index].Correct(reported) : reported;
	}

	float InputActions::LevelIn(const PhysicalEvent &event) const {
		const ControlDescription *row = DescriptionOf(event.Control);
		if (row == nullptr || row->Storage == ControlStorage::Digital || row->IsRelative())
			return event.Value.Magnitude();
		float level = 0.0f;
		for (size_t axis = 0; axis < WidthOf(row->Storage); axis++)
			level = std::hypot(
				level, Corrected(event.Device.Index, row->Index + axis, ComponentOf(event.Value, axis))
			);
		return level;
	}

	bool InputActions::IsUse(const PhysicalEvent &event) const {
		// A pen that only lies on the tablet is not being used.
		if (event.Control == PenControl(PenButton::Near)) return false;
		return event.Kind == PhysicalEventKind::Press ||
			   (event.Kind == PhysicalEventKind::Value && LevelIn(event) >= USED_LEVEL);
	}

	void InputActions::FollowModel(uint8_t device) {
		const DeviceRecord &record = Registry.At(device);
		if (record.Kind != DeviceKind::Gamepad && record.Kind != DeviceKind::Joystick) return;
		if (Slot(record.Slot) == nullptr) return;
		SlotState &slot = Slots[record.Slot];
		if (slot.UsedPad == record.Handle) return;
		slot.UsedPad = record.Handle;
		std::string model = ModelOf(record);
		if (model == slot.Model) return;
		const bool differs =
			slot.Profile.PadOf(model) != nullptr || slot.Profile.PadOf(slot.Model) != nullptr;
		slot.Model = std::move(model);
		if (!differs) return;
		slot.PlanDirty = true;
		slot.ModelRevision++;
	}

	std::string InputActions::NameOfModel(std::string_view model) const {
		for (const DeviceRecord &record : Registry.All()) {
			if (record.Connected && !model.empty() && ModelOf(record) == model) return record.DisplayName;
		}
		return {};
	}

	bool InputActions::IsAnswering(uint8_t slot) const {
		if (Slots[slot].Rebind.Phase == RebindPhase::Capturing) return true;
		const DeviceRecord *pad = Session ? Registry.Find(Session->Device()) : nullptr;
		return pad != nullptr && pad->Slot == slot;
	}

	void InputActions::SetCalibrations(std::vector<PadCalibration> calibrations) {
		ClampCalibrations(calibrations);
		if (calibrations == Calibrated) return;
		Calibrated = std::move(calibrations);
		CalibratedRevision++;
		TunePads();
		for (uint8_t slot = 0; slot < Slots.size(); slot++) {
			if (!Slots[slot].Active) continue;
			Refresh(slot, false);
			Refresh(slot, true);
		}
	}

	bool InputActions::BeginCalibration(DeviceHandle device, std::string &reason) {
		const DeviceRecord *record = Registry.Find(device);
		if (record == nullptr) {
			reason = "the pad is not there";
			return false;
		}
		if (ModelOf(*record).empty()) {
			reason = "the device is no pad that says which model it is";
			return false;
		}
		if (Slot(record->Slot) == nullptr) {
			reason = "nobody plays with it";
			return false;
		}
		(void)EndCalibration(false);
		Session.emplace(*record, TickLevels[device.Index], TickNumber);
		if (Session->AxisCount() == 0) {
			Session.reset();
			reason = "it has nothing to calibrate";
			return false;
		}
		(void)CancelRebind(record->Slot);
		Silence(record->Slot);
		Slots[record->Slot].Frame.Settled = false;
		return true;
	}

	bool InputActions::EndCalibration(bool keep) {
		if (!Session) return false;
		const PadCalibration found = Session->Result();
		const DeviceRecord *record = Registry.Find(Session->Device());
		const bool rested = Session->Stage() == CalibrationSession::Phase::Moving;
		Session.reset();
		if (record != nullptr && Slot(record->Slot) != nullptr) {
			// A stick still pushed must be let go before it plays.
			Gate(Slots[record->Slot]);
			Slots[record->Slot].Frame.Settled = false;
		}
		if (keep && rested) {
			std::vector<PadCalibration> next = Calibrated;
			std::erase_if(next, [&found](const PadCalibration &row) { return row.Model == found.Model; });
			// The newest last, and the oldest gives way.
			if (next.size() >= MAXIMUM_PAD_MODELS) next.erase(next.begin());
			next.push_back(found);
			SetCalibrations(std::move(next));
		}
		return true;
	}

	// --- contexts --------------------------------------------------------------

	uint64_t InputActions::PushContext(
		uint8_t slot,
		std::string_view name,
		std::optional<int32_t> priority,
		uint64_t owner,
		std::string_view ownerName
	) {
		const ContextDefinition *context = Merged.FindContext(name);
		if (Slot(slot) == nullptr || context == nullptr) return 0;
		SlotState &state = Slots[slot];
		if (state.Pushed.size() >= MAXIMUM_PUSHED_CONTEXTS) {
			if (Counts.OverLimit++ == 0)
				ENGINE_WARN("input context '{}' refused: {} are pushed", name, MAXIMUM_PUSHED_CONTEXTS);
			return 0;
		}
		state.Pushed.push_back(
			{core::Name(name),
			 priority.value_or(context->Priority),
			 NextToken++,
			 owner,
			 std::string(ownerName.substr(0, MAXIMUM_NAME_BYTES)),
			 0}
		);
		state.ContextsDirty = true;
		return state.Pushed.back().Token;
	}

	bool InputActions::PopContext(uint64_t token) {
		if (token == 0) return false;
		for (SlotState &slot : Slots) {
			if (std::erase_if(slot.Pushed, [token](const ContextEntry &entry) {
					return entry.Token == token;
				}) == 0)
				continue;
			slot.ContextsDirty = true;
			return true;
		}
		return false;
	}

	bool InputActions::EnableContext(uint8_t slot, std::string_view name, bool enabled) {
		if (Slot(slot) == nullptr || Merged.FindContext(name) == nullptr) return false;
		SlotState &state = Slots[slot];
		const core::Name wanted(name);
		const auto found = std::ranges::find(state.Switched, wanted, &std::pair<core::Name, bool>::first);
		if (found != state.Switched.end()) {
			if (found->second == enabled) return true;
			found->second = enabled;
		} else {
			state.Switched.emplace_back(wanted, enabled);
		}
		state.ContextsDirty = true;
		return true;
	}

	void InputActions::ReleaseOwner(uint64_t owner) {
		if (owner == 0) return;
		for (SlotState &slot : Slots) {
			const size_t gone = std::erase_if(slot.Pushed, [owner](const ContextEntry &entry) {
				return entry.Owner == owner;
			});
			if (gone == 0) continue;
			slot.ContextsDirty = true;
			Counts.Released += static_cast<uint32_t>(gone);
		}
		for (uint8_t index = FIRST_FREE_DEVICE; index < MAXIMUM_DEVICES; index++) {
			if (Sources[index].Owner != owner || !Registry.At(index).Connected) continue;
			(void)CloseSource(Registry.At(index).Handle);
			Counts.Released++;
		}
		std::erase_if(Rumbles, [owner](const PlayedRumble &played) { return played.Owner == owner; });
		if (TouchOwner == owner) SetTouchOptions({});
	}

	// --- touch controls --------------------------------------------------------

	void InputActions::SetTouchOptions(TouchOptions options, uint64_t owner) {
		TouchOwner = owner;
		Surface.SetOptions(std::move(options));
		SettleTouchSource();
		DrainTouch();
	}

	void InputActions::SettleTouchSource() {
		const DeviceRecord *open = Registry.Find(TouchSource);
		if (!Surface.Options().Enabled || Surface.Controls().empty()) {
			if (open != nullptr) (void)CloseSource(TouchSource);
			TouchSource = {};
			return;
		}
		const uint8_t slot = Registry.At(TOUCH_DEVICE).Slot;
		if (open != nullptr) {
			if (open->Slot != slot) (void)MoveDevice(TouchSource, slot);
			return;
		}
		SourceDescription source;
		source.Definition = TOUCH_DEFINITION;
		source.Instance = TOUCH_INSTANCE;
		source.Slot = slot;
		source.Origin = EventOrigin::Hardware;
		for (const TouchControlState &row : Surface.Controls())
			source.Fields.push_back(
				{row.Definition.Name,
				 row.Definition.Kind == TouchControlKind::Stick ? ValueKind::Vector2 : ValueKind::Boolean}
			);
		TouchSource = OpenSource(source);
	}

	void InputActions::DrainTouch() {
		for (const TouchChange &change : Surface.TakeChanges()) {
			if (change.Control == TouchSurface::NO_CONTROL)
				Derive(TOUCH_DEVICE, change.Gesture, change.Kind, change.Value, false);
			else if (TouchSource.IsValid())
				(void)Publish(TouchSource, change.Control, change.Value);
		}
	}

	void InputActions::UpdateTouch(const TouchScreen &screen) {
		const SlotState *slot = Slot(Registry.At(TOUCH_DEVICE).Slot);
		TouchScreen wanted = screen;
		if (slot != nullptr) {
			wanted.Scale = slot->Profile.Access.TouchScale;
			wanted.Mirrored = slot->Profile.Access.TouchMirrored;
		}
		Surface.Update(wanted, [slot](core::Name action) {
			const uint16_t index = slot == nullptr ? NO_INDEX : slot->Compiled->FindAction(action);
			return index != NO_INDEX && slot->Tick.Actions[index].Live;
		});
		SettleTouchSource();
		DrainTouch();
	}

	// --- rumble ----------------------------------------------------------------

	uint64_t
	InputActions::PlayRumble(uint8_t slot, const RumbleEffect &effect, DeviceHandle device, uint64_t owner) {
		if (Slot(slot) == nullptr) return 0;
		if (!device.IsValid()) device = LastUsed[slot];
		const DeviceRecord *pad = Registry.Find(device);
		if (pad == nullptr || pad->Slot != slot ||
			!(pad->Can(DeviceCapability::Rumble) || pad->Can(DeviceCapability::TriggerRumble)))
			return 0;
		const auto strength = [](float asked) {
			return std::isfinite(asked) ? std::clamp(asked, 0.0f, 1.0f) : 0.0f;
		};
		PlayedRumble played;
		played.Levels = {
			strength(effect.Levels.Low),
			strength(effect.Levels.High),
			strength(effect.Levels.LeftTrigger),
			strength(effect.Levels.RightTrigger)
		};
		if (!played.Levels.Any() || !std::isfinite(effect.Seconds) || effect.Seconds <= 0.0f) return 0;
		played.Token = NextToken++;
		played.Owner = owner;
		played.Slot = slot;
		played.Device = device;
		played.Began = TickEnd;
		played.Ends = TickEnd + static_cast<double>(std::min(effect.Seconds, MAXIMUM_RUMBLE_SECONDS));

		if (std::ranges::count(Rumbles, slot, &PlayedRumble::Slot) >=
			static_cast<ptrdiff_t>(MAXIMUM_RUMBLES)) {
			auto soonest = Rumbles.end();
			for (auto row = Rumbles.begin(); row != Rumbles.end(); ++row)
				if (row->Slot == slot && (soonest == Rumbles.end() || row->Ends < soonest->Ends))
					soonest = row;
			Rumbles.erase(soonest);
			Counts.OverLimit++;
		}
		Rumbles.push_back(played);
		return played.Token;
	}

	bool InputActions::StopRumble(uint64_t token) {
		return std::erase_if(Rumbles, [token](const PlayedRumble &played) {
				   return played.Token == token;
			   }) != 0;
	}

	void InputActions::StopRumbles(uint8_t slot) {
		std::erase_if(Rumbles, [slot](const PlayedRumble &played) {
			return slot == NO_SLOT || played.Slot == slot;
		});
	}

	bool InputActions::StillPlays(const PlayedRumble &played) const {
		const DeviceRecord *pad = Registry.Find(played.Device);
		// A clock before the effect began is a world put back to an earlier state.
		return pad != nullptr && pad->Slot == played.Slot && TickEnd < played.Ends && TickEnd >= played.Began;
	}

	RumbleOrder InputActions::Rumble() const {
		RumbleOrder order;
		order.Tick = TickNumber;
		for (const PlayedRumble &played : Rumbles) {
			if (!StillPlays(played)) continue;
			const size_t place = played.Device.Index - FIRST_PAD_DEVICE;
			const float gain = Tunings[place].Rumble;
			RumbleLevels &pad = order.Pads[place];
			pad.Low = std::max(pad.Low, played.Levels.Low * gain);
			pad.High = std::max(pad.High, played.Levels.High * gain);
			pad.LeftTrigger = std::max(pad.LeftTrigger, played.Levels.LeftTrigger * gain);
			pad.RightTrigger = std::max(pad.RightTrigger, played.Levels.RightTrigger * gain);
		}
		return order;
	}

	// --- virtual controls ------------------------------------------------------

	DeviceHandle InputActions::OpenSource(const SourceDescription &source, uint64_t owner) {
		if (source.Fields.empty() || source.Fields.size() > MAXIMUM_SOURCE_FIELDS) return {};
		if (source.Slot != NO_SLOT && Slot(source.Slot) == nullptr) return {};
		Source opened;
		opened.Owner = owner;
		opened.Origin = source.Origin;
		uint16_t capabilities = 0;
		for (const SourceField &field : source.Fields) {
			const ControlId control = VirtualControl(source.Definition, source.Instance, field.Name);
			if (!control.IsValid() || field.Kind >= ValueKind::Count) return {};
			if (std::ranges::count(opened.Controls, control) > 0) return {};
			opened.Controls.push_back(control);
			opened.Kinds.push_back(field.Kind);
			opened.Names.push_back(field.Name);
			const DeviceCapability can = field.Kind == ValueKind::Boolean ? DeviceCapability::Buttons
										 : field.Kind == ValueKind::Pose  ? DeviceCapability::Poses
																		  : DeviceCapability::Axes;
			capabilities = static_cast<uint16_t>(capabilities | static_cast<uint16_t>(can));
		}
		// One path has one source for a player, or which of them a binding hears would
		// depend on the order they opened in. Two players may have one each.
		for (uint8_t index = FIRST_FREE_DEVICE; index < MAXIMUM_DEVICES; index++) {
			if (!Registry.At(index).Connected || Registry.At(index).Slot != source.Slot) continue;
			for (const ControlId control : Sources[index].Controls) {
				if (std::ranges::count(opened.Controls, control) > 0) return {};
			}
		}
		DeviceRecord record;
		record.Kind = DeviceKind::Virtual;
		record.Capabilities = capabilities;
		record.DisplayName = source.Definition + " " + source.Instance;
		record.Slot = source.Slot;
		const DeviceHandle handle = Registry.Connect(std::move(record));
		if (!handle.IsValid()) {
			Counts.OverLimit++;
			return {};
		}
		Sources[handle.Index] = std::move(opened);
		PhysicalEvent event;
		event.Device = handle;
		event.Kind = PhysicalEventKind::Connected;
		event.Origin = source.Origin;
		Enqueue(event, 0.0, false);
		if (source.Slot != NO_SLOT) Noticed.Push({handle, DeviceChange::Assigned, source.Slot});
		return handle;
	}

	bool InputActions::Publish(
		DeviceHandle source, uint8_t field, const ActionValue &value, uint64_t nanoseconds
	) {
		const DeviceRecord *record = Registry.Find(source);
		if (record == nullptr || record->Kind != DeviceKind::Virtual) {
			Counts.Stale++;
			return false;
		}
		const Source &open = Sources[source.Index];
		if (field >= open.Controls.size() || open.Kinds[field] != value.Kind || !value.Finite()) {
			Counts.Refused++;
			return false;
		}
		PhysicalEvent event;
		event.Nanoseconds = nanoseconds;
		event.Device = source;
		event.Control = open.Controls[field];
		event.Origin = open.Origin;
		event.Value = value;
		event.Kind = PhysicalEventKind::Value;
		if (value.Kind == ValueKind::Boolean)
			event.Kind = value.AsBoolean() ? PhysicalEventKind::Press : PhysicalEventKind::Release;
		Enqueue(event, DueOf(nanoseconds), false);
		return true;
	}

	std::optional<uint8_t> InputActions::FieldOf(DeviceHandle source, std::string_view name) const {
		if (Registry.Find(source) == nullptr) return std::nullopt;
		const auto &names = Sources[source.Index].Names;
		const auto found = std::ranges::find(names, name);
		if (found == names.end()) return std::nullopt;
		return static_cast<uint8_t>(found - names.begin());
	}

	bool InputActions::CancelSource(DeviceHandle source) {
		const DeviceRecord *record = Registry.Find(source);
		if (record == nullptr || record->Kind != DeviceKind::Virtual) return false;
		PhysicalEvent event;
		event.Device = source;
		event.Kind = PhysicalEventKind::Cancel;
		event.Origin = Sources[source.Index].Origin;
		Enqueue(event, 0.0, false);
		return true;
	}

	bool InputActions::CloseSource(DeviceHandle source) {
		const DeviceRecord *record = Registry.Find(source);
		if (record == nullptr || record->Kind != DeviceKind::Virtual) return false;
		PhysicalEvent event;
		event.Device = source;
		event.Kind = PhysicalEventKind::Disconnected;
		event.Origin = Sources[source.Index].Origin;
		Enqueue(event, 0.0, false);
		Retire(source.Index);
		return true;
	}

	// --- feeding ---------------------------------------------------------------

	double InputActions::DueOf(uint64_t nanoseconds) const {
		// Nothing to place it by, so it is due at once.
		if (nanoseconds == 0 || PreviousNanoseconds == 0 || nanoseconds < PreviousNanoseconds) return 0.0;
		return PresentSeconds + static_cast<double>(nanoseconds - PreviousNanoseconds) * 1e-9;
	}

	void InputActions::Enqueue(const PhysicalEvent &event, double due, bool processed) {
		Queued queued{event, due, processed};
		if (IsUse(event) && Registry.Find(event.Device) != nullptr) FollowModel(event.Device.Index);
		Apply(queued, true);
		if (QueueCount == 0) LastDue = 0.0;
		// Order is the promise: an event never overtakes the one before it.
		LastDue = std::max(LastDue, due);
		queued.Due = LastDue;
		if (QueueCount > EVENT_CAPACITY / 2) {
			// A long frame of pointer or stick motion must not cost anybody a press.
			Queued &last = Queue[(QueueFirst + QueueCount - 1) % EVENT_CAPACITY];
			const bool same = last.Event.Kind == event.Kind && last.Event.Device == event.Device &&
							  last.Event.Control == event.Control && last.Processed == processed;
			if (same && event.Kind == PhysicalEventKind::Motion) {
				last.Event.Value.Frame.Position =
					last.Event.Value.Frame.Position + event.Value.Frame.Position;
				last.Due = queued.Due;
				return;
			}
			if (same && event.Kind == PhysicalEventKind::Value) {
				last = queued;
				return;
			}
		}
		if (QueueCount == EVENT_CAPACITY) {
			ReleaseEverything();
			return;
		}
		Queue[(QueueFirst + QueueCount) % EVENT_CAPACITY] = queued;
		QueueCount++;
		Counts.HighWater = std::max(Counts.HighWater, static_cast<uint32_t>(QueueCount));
	}

	void InputActions::ReleaseEverything() {
		if (Counts.Overflows++ == 0)
			ENGINE_WARN("{} input events waited for a tick, so every control was released", EVENT_CAPACITY);
		QueueFirst = 0;
		QueueCount = 0;
		for (size_t index = 0; index < TickLevels.size(); index++) {
			// The events that would have connected or removed a device are gone too.
			const DeviceRecord &record = Registry.At(static_cast<uint8_t>(index));
			TickLevels[index].Fields.resize(Sources[index].Controls.size());
			for (size_t field = 0; field < TickLevels[index].Fields.size(); field++)
				TickLevels[index].Fields[field].Kind = Sources[index].Kinds[field];
			ClearLevels(TickLevels[index]);
			TickLevels[index].Generation = record.Connected ? record.Handle.Generation : 0;
		}
		for (uint8_t slot = 0; slot < Slots.size(); slot++) {
			if (!Slots[slot].Active) continue;
			std::ranges::fill(Slots[slot].Tick.Modifiers, ModifierState{});
			Refresh(slot, false);
			Pass(slot, false, {NO_INDEX, true});
			Gate(Slots[slot]);
		}
	}

	uint8_t InputActions::SlotForNew(const DeviceRecord &record) {
		// It moves the pointer, so it is whoever's the mouse is.
		if (record.Kind == DeviceKind::Pen) return Registry.At(MOUSE_DEVICE).Slot;
		for (auto kept = Reserved.begin(); kept != Reserved.end(); ++kept) {
			const bool same = record.Fingerprint != 0 && kept->Fingerprint != 0
								  ? record.Fingerprint == kept->Fingerprint
								  : record.MappingGuid == kept->Guid && record.Vendor == kept->Vendor &&
										record.Product == kept->Product;
			if (!same || Slot(kept->Slot) == nullptr) continue;
			const uint8_t slot = kept->Slot;
			Reserved.erase(kept);
			Settled.set(record.Handle.Index);
			return slot;
		}
		// `SeatPads` has a pad's place once it is here.
		const bool pad = record.Kind == DeviceKind::Gamepad || record.Kind == DeviceKind::Joystick;
		if (pad && Merged.Join) return NO_SLOT;
		if (const uint8_t slot = pad ? SeatOf(record, true) : NO_SLOT; slot != NO_SLOT) {
			Settled.set(record.Handle.Index);
			Recalled.set(record.Handle.Index);
			return slot;
		}
		const bool alone = std::ranges::count_if(Slots, &SlotState::Active) == 1;
		return alone || !pad ? uint8_t{0} : NO_SLOT;
	}

	void InputActions::Retire(uint8_t index) {
		DeviceRecord &record = Registry.At(index);
		if (!record.Connected) return;
		const uint8_t slot = record.Slot;
		if (slot != NO_SLOT) {
			Noticed.Push({record.Handle, DeviceChange::Unassigned, slot});
			if (record.Kind != DeviceKind::Virtual && record.Kind != DeviceKind::Pen) {
				if (Reserved.size() >= MAXIMUM_DEVICES) Reserved.erase(Reserved.begin());
				Reserved.push_back(
					{record.Fingerprint, record.MappingGuid, record.Vendor, record.Product, slot}
				);
			}
		}
		if (Session && Session->Device() == record.Handle) (void)EndCalibration(false);
		(void)Registry.Disconnect(record.Handle);
		TunePads();
	}

	void InputActions::Arrive(uint8_t index, DeviceRecord record, EventOrigin origin) {
		Settled.reset(index);
		Recalled.reset(index);
		record.Slot = SlotForNew(record);
		record.Connected = true;
		Registry.At(index) = std::move(record);
		const DeviceRecord &held = Registry.At(index);
		TunePads();
		// Until one is used, the first to come is the one the player will want.
		if (Slot(held.Slot) != nullptr && Slots[held.Slot].Model.empty()) FollowModel(index);
		PhysicalEvent event;
		event.Device = held.Handle;
		event.Kind = PhysicalEventKind::Connected;
		event.Origin = origin;
		Enqueue(event, 0.0, false);
		if (held.Slot != NO_SLOT) Noticed.Push({held.Handle, DeviceChange::Assigned, held.Slot});
		if (Merged.Join) SeatPads();
	}

	void InputActions::Depart(uint8_t index, EventOrigin origin, double due) {
		if (!Registry.At(index).Connected) return;
		PhysicalEvent event;
		event.Device = Registry.At(index).Handle;
		event.Kind = PhysicalEventKind::Disconnected;
		event.Origin = origin;
		Enqueue(event, due, false);
		Retire(index);
	}

	void InputActions::MirrorDevices(const HostInput &host) {
		const DeviceRegistry *devices = host.Sources[0].Devices;
		if (devices == nullptr) return;
		for (uint8_t index = FIRST_PAD_DEVICE; index < FIRST_FREE_DEVICE; index++) {
			const DeviceRecord &theirs = devices->At(index);
			DeviceRecord &ours = Registry.At(index);
			if (!theirs.Connected) {
				// A pad only a world row shows is not the adapter's to remove.
				if ((ours.Handle.Generation & DERIVED_GENERATION) == 0)
					Depart(index, EventOrigin::Hardware, 0.0);
				continue;
			}
			if (ours.Connected && ours.Handle == theirs.Handle) {
				// The charge and the name may have changed. The player has not.
				const uint8_t slot = ours.Slot;
				if (ours.BatteryPercent != theirs.BatteryPercent || ours.DisplayName != theirs.DisplayName) {
					ours = theirs;
					ours.Slot = slot;
				}
				continue;
			}
			Depart(index, EventOrigin::Hardware, 0.0);
			Arrive(index, theirs, EventOrigin::Hardware);
		}
	}

	void InputActions::Derive(
		uint8_t device, ControlId control, PhysicalEventKind kind, const ActionValue &value, bool processed
	) {
		PhysicalEvent event;
		event.Device = Registry.At(device).Handle;
		event.Control = control;
		event.Kind = kind;
		event.Origin = EventOrigin::Derived;
		event.Value = value;
		Enqueue(event, 0.0, processed);
	}

	void InputActions::RowSays(uint8_t device, size_t bit, bool down) {
		if (down) {
			// Nobody said who, so it is the person's.
			Heard[0].Held[device].set(bit);
			return;
		}
		for (SourceProgress &heard : Heard)
			heard.Held[device].reset(bit);
	}

	void InputActions::ReconcileKeys(const HostInput &host) {
		const scene::InputState &input = *host.Input;
		const auto set = [&](size_t bit, ControlId control, bool down, bool processed) {
			if (FrameLevels[KEYBOARD_DEVICE].Has(KeyBit(bit)) == down) return;
			RowSays(KEYBOARD_DEVICE, bit, down);
			Derive(
				KEYBOARD_DEVICE,
				control,
				down ? PhysicalEventKind::Press : PhysicalEventKind::Release,
				ActionValue::Of(down),
				processed
			);
		};
		std::array<uint64_t, 4> wanted{};
		for (size_t word = 0; word < std::size(input.Down.Words); word++)
			wanted[word] = (input.Down.Words[word] | input.Typing.Words[word]) & ~host.Tapped.Words[word];
		for (size_t key = 1; key < KEYBOARD_KEYS; key++) {
			const bool down = (wanted[key / 64] >> (key % 64) & 1u) != 0;
			if (FrameLevels[KEYBOARD_DEVICE].Has(KeyBit(key)) == down) continue;
			const auto code = static_cast<KeyCode>(key);
			const bool processed = input.Typing.Has(code) || host.Typing;
			set(key, KeyControl(code), down, processed);
			// The place it has on this person's board, as their keyboard last said.
			const size_t place = PlaceOfKey[key] == 0 ? key : PlaceOfKey[key];
			set(KEYBOARD_KEYS + place, ScancodeControl(static_cast<KeyCode>(place)), down, processed);
		}
		if (host.Keyboard && input.Focused) return;
		// A place with no letter has no row to be corrected by.
		for (size_t key = 1; key < KEYBOARD_KEYS; key++)
			set(KEYBOARD_KEYS + key, ScancodeControl(static_cast<KeyCode>(key)), false, false);
	}

	void InputActions::ReconcilePointer(const HostInput &host) {
		const scene::InputState &input = *host.Input;
		const DeviceLevels &levels = FrameLevels[MOUSE_DEVICE];
		static const ControlId POSITION = FindControl("mouse/position");
		static const ControlId MOTION = FindControl("mouse/delta");
		static const ControlId WHEEL = FindControl("mouse/wheel/y");
		if (levels.Analog[0] != input.MousePosition.X || levels.Analog[1] != input.MousePosition.Y)
			Derive(
				MOUSE_DEVICE, POSITION, PhysicalEventKind::Value, ActionValue::Of(input.MousePosition), false
			);
		for (uint8_t button = 0; button < static_cast<uint8_t>(PointerButton::Count); button++) {
			const bool rowed = button < static_cast<uint8_t>(scene::MouseButton::Count);
			const bool held = levels.Has(button);
			const bool down =
				rowed ? (input.Buttons & (1u << button)) != 0 : held && host.Pointer && input.Focused;
			if (held == down) continue;
			RowSays(MOUSE_DEVICE, button, down);
			Derive(
				MOUSE_DEVICE,
				PointerControl(static_cast<PointerButton>(button)),
				down ? PhysicalEventKind::Press : PhysicalEventKind::Release,
				ActionValue::Of(down),
				down && PointerTaken(host)
			);
		}
		if (!host.RowMotion) return;
		if (input.MouseDelta.X != 0.0f || input.MouseDelta.Y != 0.0f)
			Derive(MOUSE_DEVICE, MOTION, PhysicalEventKind::Motion, ActionValue::Of(input.MouseDelta), false);
		if (input.WheelDelta != 0.0f)
			Derive(
				MOUSE_DEVICE,
				WHEEL,
				PhysicalEventKind::Motion,
				ActionValue::Of(input.WheelDelta),
				PointerTaken(host)
			);
	}

	void InputActions::ReconcilePen(const HostInput &host) {
		if (!Registry.At(PEN_DEVICE).Connected) return;
		static const ControlId POSITION = FindControl("pen/position");
		const DeviceLevels &levels = FrameLevels[PEN_DEVICE];
		const bool held = std::ranges::any_of(levels.Digital, [](uint64_t word) { return word != 0; });
		if (!held) return;
		if (!host.Pointer) {
			PhysicalEvent event;
			event.Device = Registry.At(PEN_DEVICE).Handle;
			event.Kind = PhysicalEventKind::Cancel;
			event.Origin = EventOrigin::Derived;
			return Enqueue(event, 0.0, false);
		}
		// The platform moves the pointer with the pen, and the row has that in this
		// world's own view.
		const core::Vector2 &at = host.Input->MousePosition;
		if (levels.Analog[0] != at.X || levels.Analog[1] != at.Y)
			Derive(PEN_DEVICE, POSITION, PhysicalEventKind::Value, ActionValue::Of(at), false);
	}

	bool InputActions::PenSaid(ControlId control) const {
		const uint8_t index = Registry.At(MOUSE_DEVICE).Slot;
		if (Slot(index) == nullptr || Registry.At(PEN_DEVICE).Slot != index) return false;
		static const ControlId MOTION = FindControl("mouse/delta");
		static const ControlId PEN_MOTION = FindControl("pen/delta");
		static const ControlId PRESSURE = FindControl("pen/pressure");
		if (control == MOTION) return IsRead(Slots[index], PEN_MOTION);
		if (control == PointerControl(PointerButton::Primary))
			return IsRead(Slots[index], PRESSURE) ||
				   IsRead(
					   Slots[index],
					   PenControl(
						   FrameLevels[PEN_DEVICE].Has(static_cast<uint8_t>(PenButton::Eraser))
							   ? PenButton::Eraser
							   : PenButton::Tip
					   )
				   );
		// The platform's first four barrel buttons are the mouse's other ones, in order.
		for (uint8_t button = 1; button < static_cast<uint8_t>(PointerButton::Count); button++) {
			if (control != PointerControl(static_cast<PointerButton>(button))) continue;
			return IsRead(
				Slots[index],
				PenControl(static_cast<PenButton>(static_cast<uint8_t>(PenButton::Barrel) + button - 1))
			);
		}
		return false;
	}

	bool InputActions::IsRead(const SlotState &slot, ControlId control) const {
		const Plan &plan = *slot.Compiled;
		const ControlDescription &row = *DescriptionOf(control);
		bool read = false;
		plan.EachControlAt(row.Device, row.Storage, row.Index, [&](uint16_t dense) {
			read = read || std::ranges::any_of(slot.Order, [&](uint16_t action) {
					   const PlanAction &one = plan.Actions[action];
					   return std::ranges::any_of(
						   std::span(plan.Bindings).subspan(one.FirstBinding, one.BindingCount),
						   [&](const PlanBinding &binding) {
							   return binding.Source == NO_INDEX &&
									  std::ranges::count(
										  std::span(plan.Parts).subspan(binding.FirstPart, binding.PartCount),
										  dense
									  ) != 0;
						   }
					   );
				   });
		});
		return read;
	}

	void InputActions::ReconcilePads(const HostInput &host) {
		static const std::array<ControlId, 4> PAD_AXES{
			FindControl("gamepad/stick/left"),
			FindControl("gamepad/stick/right"),
			FindControl("gamepad/trigger/left"),
			FindControl("gamepad/trigger/right")
		};
		static const size_t FIRST_BUTTON = FindControl("joystick/button/0").Value - 1;
		static const size_t FIRST_AXIS = FindControl("joystick/axis/0").Value - 1;
		static const ControlId HAT = FindControl("joystick/hat/0");
		static const size_t HAT_LEVEL = DescriptionOf(HAT)->Index;
		constexpr auto HAT_BUTTON = static_cast<uint8_t>(scene::ControllerButton::DPadUp);
		constexpr uint32_t HAT_BITS = 0xfu << HAT_BUTTON;

		for (uint8_t pad = 0; pad < scene::MAX_CONTROLLERS; pad++) {
			const scene::ControllerSlot &row = host.Controllers->Slots[pad];
			const auto place = static_cast<uint8_t>(FIRST_PAD_DEVICE + pad);
			const DeviceRecord &record = Registry.At(place);
			const DeviceKind kind = row.Mapped ? DeviceKind::Gamepad : DeviceKind::Joystick;
			const bool derived = (record.Handle.Generation & DERIVED_GENERATION) != 0;
			if (record.Connected && derived && (!row.Connected || record.Kind != kind))
				Depart(place, EventOrigin::Derived, 0.0);
			if (row.Connected && !record.Connected) {
				DeviceRecord fresh;
				fresh.Kind = kind;
				fresh.Capabilities = static_cast<uint16_t>(DeviceCapability::Buttons) |
									 static_cast<uint16_t>(DeviceCapability::Axes);
				fresh.DisplayName = "Gamepad " + std::to_string(pad + 1);
				fresh.ButtonCount = static_cast<uint8_t>(scene::ControllerButton::Count);
				fresh.AxisCount = static_cast<uint8_t>(scene::ControllerAxis::Count);
				fresh.Handle = {place, DERIVED_GENERATION | (record.Handle.Generation + 1)};
				Arrive(place, std::move(fresh), EventOrigin::Derived);
			}
			if (!record.Connected) continue;

			const DeviceLevels &levels = FrameLevels[place];
			const bool mapped = record.Kind == DeviceKind::Gamepad;
			for (uint8_t button = 0; button < static_cast<uint8_t>(scene::ControllerButton::Count);
				 button++) {
				const bool down = row.Connected && (row.Buttons & (1u << button)) != 0;
				if (levels.Has(button) == down) continue;
				// The row shows a joystick's hat as four buttons it does not have.
				if (down && button >= HAT_BUTTON && record.HatCount != 0) continue;
				Derive(
					place,
					mapped ? GamepadControl(static_cast<scene::ControllerButton>(button))
						   : ControlAt(FIRST_BUTTON + button),
					down ? PhysicalEventKind::Press : PhysicalEventKind::Release,
					ActionValue::Of(down),
					false
				);
			}
			const auto axis = [&](scene::ControllerAxis which) {
				const float value = row.Connected ? row.Axes[static_cast<size_t>(which)] : 0.0f;
				return std::isfinite(value) ? value : 0.0f;
			};
			using enum scene::ControllerAxis;
			if (!mapped) {
				const bool hatted = levels.Analog[HAT_LEVEL] != 0.0f || levels.Analog[HAT_LEVEL + 1] != 0.0f;
				if (hatted && (row.Buttons & HAT_BITS) == 0)
					Derive(place, HAT, PhysicalEventKind::Value, ActionValue::Of(core::Vector2{}), false);
				for (uint8_t index = 0; index < static_cast<uint8_t>(Count); index++) {
					const float value = axis(static_cast<scene::ControllerAxis>(index));
					if (levels.Analog[index] != value)
						Derive(
							place,
							ControlAt(FIRST_AXIS + index),
							PhysicalEventKind::Value,
							ActionValue::Of(value),
							false
						);
				}
				continue;
			}
			// The rows count down as positive and an action counts up. The zero is
			// added so an idle stick reads 0 and not -0.
			const std::array<core::Vector2, 2> sticks{
				core::Vector2{axis(LeftX), 0.0f - axis(LeftY)},
				core::Vector2{axis(RightX), 0.0f - axis(RightY)}
			};
			for (size_t stick = 0; stick < sticks.size(); stick++) {
				if (levels.Analog[stick * 2] == sticks[stick].X &&
					levels.Analog[stick * 2 + 1] == sticks[stick].Y)
					continue;
				Derive(
					place, PAD_AXES[stick], PhysicalEventKind::Value, ActionValue::Of(sticks[stick]), false
				);
			}
			const std::array<float, 2> triggers{axis(LeftTrigger), axis(RightTrigger)};
			for (size_t trigger = 0; trigger < triggers.size(); trigger++) {
				if (levels.Analog[4 + trigger] == triggers[trigger]) continue;
				Derive(
					place,
					PAD_AXES[2 + trigger],
					PhysicalEventKind::Value,
					ActionValue::Of(triggers[trigger]),
					false
				);
			}
		}
	}

	void InputActions::ReconcileTouches(const HostInput &host) {
		static const ControlId CONTACT = FindControl("touch/primary/contact");
		static const ControlId POSITION = FindControl("touch/primary/position");
		static const ControlId MOTION = FindControl("touch/primary/delta");
		static const ControlId COUNT = FindControl("touch/count");
		const scene::TouchState &touches = *host.Touches;
		// Touches from before this world began listening are somebody else's.
		if (!TouchesPrimed) TouchesRead = touches.Written;
		TouchesPrimed = true;
		UpdateTouch(host.Screen);
		// A lift may be among the events a whole ring ago.
		if (TouchesRead < touches.Oldest()) Surface.ForgetFingers();
		if (!Focused) Surface.ReleaseAll();
		DrainTouch();
		for (uint64_t at = std::max(TouchesRead, touches.Oldest()); at < touches.Written; at++) {
			const scene::TouchEvent &event = touches.At(at);
			Surface.Take(event, host.TouchFront, TickNumber);
			DrainTouch();
			if (event.Kind == scene::TouchEventKind::Started && PrimaryContact == 0) {
				PrimaryContact = event.Contact;
				const bool taken = host.InterfaceTakes && host.InterfaceTakes(event.Position);
				Derive(
					TOUCH_DEVICE, POSITION, PhysicalEventKind::Value, ActionValue::Of(event.Position), false
				);
				Derive(TOUCH_DEVICE, CONTACT, PhysicalEventKind::Press, ActionValue::Of(true), taken);
			}
			if (event.Contact != PrimaryContact) continue;
			if (event.Kind == scene::TouchEventKind::Moved) {
				Derive(
					TOUCH_DEVICE, POSITION, PhysicalEventKind::Value, ActionValue::Of(event.Position), false
				);
				Derive(TOUCH_DEVICE, MOTION, PhysicalEventKind::Motion, ActionValue::Of(event.Delta), false);
			}
			if (event.Kind == scene::TouchEventKind::Ended) {
				PrimaryContact = 0;
				Derive(TOUCH_DEVICE, CONTACT, PhysicalEventKind::Release, ActionValue::Of(false), false);
			}
		}
		TouchesRead = touches.Written;
		if (touches.Active == 0) {
			Surface.ForgetFingers();
			DrainTouch();
		}
		// A reader that fell a whole ring behind may have missed the lift.
		if (touches.Active == 0 && PrimaryContact != 0) {
			PrimaryContact = 0;
			Derive(TOUCH_DEVICE, CONTACT, PhysicalEventKind::Release, ActionValue::Of(false), false);
		}
		const auto active = static_cast<float>(touches.Active);
		if (FrameLevels[TOUCH_DEVICE].Analog[2] != active)
			Derive(TOUCH_DEVICE, COUNT, PhysicalEventKind::Value, ActionValue::Of(active), false);
	}

	bool InputActions::PointerTaken(const HostInput &host) const {
		if (host.Input == nullptr) return false;
		if (host.Input->PointerElsewhere) return true;
		// A pointer held at the centre points at nothing.
		if (host.Input->Behaviour == scene::MouseBehavior::LockCenter) return false;
		return host.InterfaceTakes && host.InterfaceTakes(host.Input->MousePosition);
	}

	void InputActions::CancelHeld(size_t source, uint8_t device, double due) {
		std::bitset<256> &mine = Heard[source].Held[device];
		std::bitset<256> others;
		for (size_t other = 0; other < Heard.size(); other++)
			if (other != source) others |= Heard[other].Held[device];

		PhysicalEvent event;
		event.Device = Registry.At(device).Handle;
		event.Kind = PhysicalEventKind::Cancel;
		event.Origin = source == 0 ? EventOrigin::Hardware : EventOrigin::Automation;
		// The hardware also answers for its motion, and for what no event explained.
		if (source == 0 && others.none()) {
			mine.reset();
			return Enqueue(event, due, false);
		}
		for (size_t bit = 0; bit < mine.size(); bit++) {
			const bool held =
				source == 0 ? FrameLevels[device].Has(static_cast<uint8_t>(bit)) : mine.test(bit);
			if (!held || others.test(bit)) continue;
			event.Control = device == MOUSE_DEVICE ? PointerControl(static_cast<PointerButton>(bit))
							: bit < KEYBOARD_KEYS
								? KeyControl(static_cast<KeyCode>(bit))
								: ScancodeControl(static_cast<KeyCode>(bit - KEYBOARD_KEYS));
			Enqueue(event, due, false);
		}
		mine.reset();
	}

	void InputActions::TakeEvents(const HostInput &host, size_t source) {
		const InputSource &from = host.Sources[source];
		SourceProgress &heard = Heard[source];
		// Losing the window has cancelled everything already.
		if (!Focused) heard.Held = {};
		// A write with no source at all only reads the rows again, for a second tick of
		// one frame, and says nothing about who is here.
		if (source != 0 && from.Devices == nullptr && host.Sources[0].Devices != nullptr) {
			for (uint8_t device = 0; device < heard.Held.size(); device++)
				CancelHeld(source, device, 0.0);
		}
		uint8_t lastKey = 0;
		for (PhysicalEvent event : from.Events) {
			// A host may write one frame's input twice.
			if (event.Sequence != 0) {
				if (event.Sequence <= heard.Sequence) continue;
				heard.Sequence = event.Sequence;
			}
			const uint8_t index = event.Device.Index;
			if (index >= FIRST_FREE_DEVICE || !event.Value.Finite()) {
				Counts.Refused++;
				continue;
			}
			if (source != 0) {
				// Its pads are the controller row's to say, and it has no pen.
				if (index >= FIRST_PAD_DEVICE || event.Kind == PhysicalEventKind::Connected ||
					event.Kind == PhysicalEventKind::Disconnected)
					continue;
				event.Device = Registry.At(index).Handle;
			}
			const double due = DueOf(event.Nanoseconds);
			if (event.Kind == PhysicalEventKind::Disconnected) {
				if (Registry.At(index).Handle == event.Device) Depart(index, EventOrigin::Hardware, due);
				continue;
			}
			if (event.Kind == PhysicalEventKind::Connected) {
				if (from.Devices == nullptr || Registry.Find(event.Device) != nullptr) continue;
				DeviceRecord record = from.Devices->At(index);
				record.Handle = event.Device;
				Depart(index, EventOrigin::Hardware, due);
				Arrive(index, std::move(record), EventOrigin::Hardware);
				continue;
			}
			// With a control, it is one that comes up below like any other.
			if (event.Kind == PhysicalEventKind::Cancel && !event.Control.IsValid()) {
				if (index < heard.Held.size())
					CancelHeld(source, index, due);
				else
					Enqueue(event, due, false);
				continue;
			}
			// Focus is the row's to say.
			if (!event.Control.IsValid()) continue;
			const ControlDescription *row = DescriptionOf(event.Control);
			if (row == nullptr || row->Device != Registry.At(index).Kind) {
				Counts.Refused++;
				continue;
			}
			const bool shared = index < heard.Held.size() && row->Storage == ControlStorage::Digital;
			// Before the masks, so that a key let go behind one is not held for good.
			const bool up =
				event.Kind == PhysicalEventKind::Release || event.Kind == PhysicalEventKind::Cancel;
			if (shared && up) heard.Held[index].reset(row->Index);
			if (index == KEYBOARD_DEVICE && !host.Keyboard) continue;
			if (index == MOUSE_DEVICE && !host.Pointer) continue;
			// What is held behind the mask is let go of by `ReconcilePen`.
			if (index == PEN_DEVICE && !host.Pointer) continue;
			if (index >= FIRST_PAD_DEVICE && index < END_PAD_DEVICE && !host.Gamepads) continue;
			if (shared) {
				if (up) {
					if (std::ranges::any_of(Heard, [&](const SourceProgress &other) {
							return other.Held[index].test(row->Index);
						}))
						continue;
				} else {
					heard.Held[index].set(row->Index);
				}
			}
			bool processed = false;
			if (index == KEYBOARD_DEVICE) {
				processed = host.Typing;
				if (row->Index < KEYBOARD_KEYS)
					lastKey = event.Kind == PhysicalEventKind::Press ? row->Index : uint8_t{0};
				else if (lastKey != 0 && event.Kind == PhysicalEventKind::Press)
					PlaceOfKey[std::exchange(lastKey, uint8_t{0})] =
						static_cast<uint8_t>(row->Index - KEYBOARD_KEYS);
			}
			if (index == MOUSE_DEVICE) {
				// The row holds the position in this world's own view.
				if (row->Storage == ControlStorage::Analog || row->Storage == ControlStorage::AnalogPair)
					continue;
				const bool wheel = row->IsRelative() && row->Index >= 2;
				const bool press = event.Kind == PhysicalEventKind::Press;
				processed = (wheel || press) && PointerTaken(host);
				if (event.FromPen && !processed && (press || row->IsRelative()))
					processed = PenSaid(event.Control);
			}
			if (index == PEN_DEVICE) {
				// It came over the surface before this world heard the pointer.
				constexpr auto NEAR_BUTTON = static_cast<uint8_t>(PenButton::Near);
				if (!up && row->Index != NEAR_BUTTON && !FrameLevels[PEN_DEVICE].Has(NEAR_BUTTON)) {
					PhysicalEvent near = event;
					near.Control = PenControl(PenButton::Near);
					near.Kind = PhysicalEventKind::Press;
					near.Value = ActionValue::Of(true);
					Enqueue(near, due, false);
				}
				processed =
					event.Kind == PhysicalEventKind::Press && row->Index != NEAR_BUTTON && PointerTaken(host);
			}
			Enqueue(event, due, processed);
		}
	}

	void InputActions::Feed(const HostInput &host) {
		PresentSeconds = host.PresentSeconds;
		const bool focused = host.Input == nullptr || host.Input->Focused;
		if (focused != Focused) {
			Focused = focused;
			if (!focused) StopRumbles();
			PhysicalEvent event;
			event.Kind = focused ? PhysicalEventKind::FocusGained : PhysicalEventKind::FocusLost;
			Enqueue(event, 0.0, false);
		}

		// Events first, then whatever of them the world's rows do not agree with.
		for (size_t source = 0; source < host.Sources.size(); source++)
			TakeEvents(host, source);
		MirrorDevices(host);
		if (host.Input != nullptr) {
			ReconcileKeys(host);
			ReconcilePointer(host);
			ReconcilePen(host);
		}
		if (host.Controllers != nullptr) ReconcilePads(host);
		if (host.Touches != nullptr) ReconcileTouches(host);
		if (host.Nanoseconds != 0) PreviousNanoseconds = host.Nanoseconds;
	}

	// --- applying events -------------------------------------------------------

	ActionValue InputActions::LevelOf(uint8_t slot, const PlanControl &control, const Levels &levels) const {
		const ControlDescription *row = control.Row;
		ActionValue best;
		if (row != nullptr) best = ActionValue::Neutral(row->Kind);
		for (uint8_t index = 0; index < MAXIMUM_DEVICES; index++) {
			const DeviceRecord &record = Registry.At(index);
			const DeviceLevels &held = levels[index];
			if (record.Slot != slot || held.Generation == 0) continue;
			ActionValue value;
			if (row == nullptr) {
				const auto &controls = Sources[index].Controls;
				const auto found = std::ranges::find(controls, control.Id);
				const auto field = static_cast<size_t>(found - controls.begin());
				if (found == controls.end() || field >= held.Fields.size()) continue;
				value = held.Fields[field];
			} else {
				if (record.Kind != row->Device) continue;
				switch (row->Storage) {
				case ControlStorage::Digital:
					value = ActionValue::Of(held.Has(row->Index));
					break;
				case ControlStorage::Analog:
					value = ActionValue::Of(Corrected(index, row->Index, held.Analog[row->Index]));
					break;
				case ControlStorage::AnalogPair:
					value = ActionValue::Of(
						core::Vector2{
							Corrected(index, row->Index, held.Analog[row->Index]),
							Corrected(index, size_t{row->Index} + 1, held.Analog[size_t{row->Index} + 1])
						}
					);
					break;
				default:
					continue;
				}
			}
			if (value.Kind != best.Kind || value.Magnitude() > best.Magnitude()) best = value;
		}
		return best;
	}

	void InputActions::Refresh(uint8_t index, bool frame) {
		SlotState &slot = Slots[index];
		ActionView &view = frame ? slot.Frame : slot.Tick;
		const Plan &plan = *slot.Compiled;
		const Levels &levels = frame ? FrameLevels : TickLevels;
		for (size_t control = 0; control < plan.Controls.size(); control++) {
			view.Levels[control] = LevelOf(index, plan.Controls[control], levels);
			if (view.Levels[control].Magnitude() == 0.0f) view.Processed[control] = 0;
		}
		view.Settled = false;
	}

	void InputActions::Apply(const Queued &queued, bool frame) {
		const PhysicalEvent &event = queued.Event;
		Levels &levels = frame ? FrameLevels : TickLevels;
		if (!frame) {
			Counts.Events++;
			if (TraceOn) Record(queued);
		}

		const auto cancel = [&](auto &&concerns) {
			for (uint8_t slot = 0; slot < Slots.size(); slot++) {
				if (!Slots[slot].Active || !concerns(slot)) continue;
				ActionView &view = frame ? Slots[slot].Frame : Slots[slot].Tick;
				std::ranges::fill(view.Tapped, uint8_t{0});
				std::ranges::fill(view.Modifiers, ModifierState{});
				Refresh(slot, frame);
				if (!frame) Pass(slot, false, {NO_INDEX, true});
				// The tick has still to say what became of it.
				view.Settled = false;
			}
		};
		if (event.Kind == PhysicalEventKind::FocusGained) return;
		if (event.Kind == PhysicalEventKind::FocusLost) {
			for (uint8_t index = 0; index < FIRST_FREE_DEVICE; index++)
				ClearLevels(levels[index]);
			return cancel([](uint8_t) { return true; });
		}

		const uint8_t index = event.Device.Index;
		DeviceLevels &held = levels[index];
		const uint8_t owner = Registry.At(index).Slot;
		if (event.Kind == PhysicalEventKind::Connected) {
			held.Generation = event.Device.Generation;
			held.Fields.resize(Sources[index].Controls.size());
			for (size_t field = 0; field < held.Fields.size(); field++)
				held.Fields[field].Kind = Sources[index].Kinds[field];
			ClearLevels(held);
			if (owner != NO_SLOT) Refresh(owner, frame);
			return;
		}
		if (held.Generation != event.Device.Generation) {
			if (!frame) Counts.Stale++;
			return;
		}
		if (event.Kind == PhysicalEventKind::Disconnected ||
			(event.Kind == PhysicalEventKind::Cancel && !event.Control.IsValid())) {
			ClearLevels(held);
			if (event.Kind == PhysicalEventKind::Disconnected) held.Generation = 0;
			return cancel([owner](uint8_t slot) { return slot == owner; });
		}

		const ControlDescription *row = DescriptionOf(event.Control);
		if (row == nullptr) {
			const auto &controls = Sources[index].Controls;
			const auto field =
				static_cast<size_t>(std::ranges::find(controls, event.Control) - controls.begin());
			if (field >= held.Fields.size()) return;
			held.Fields[field] = event.Value;
		} else if (row->Storage == ControlStorage::Digital) {
			held.Set(row->Index, event.Kind == PhysicalEventKind::Press);
		} else if (!row->IsRelative()) {
			for (size_t axis = 0; axis < WidthOf(row->Storage); axis++)
				held.Analog[row->Index + axis] = ComponentOf(event.Value, axis);
		}
		if (!frame && Session && Session->Device() == event.Device) Session->Take(held);
		if (owner == NO_SLOT) {
			if (!frame && event.Kind == PhysicalEventKind::Press) {
				Noticed.Push({event.Device, DeviceChange::Activated, NO_SLOT});
				if (AsksToJoin(event.Control) && std::ranges::count(Joining, event.Device) == 0)
					Joining.push_back(event.Device);
			}
			return;
		}
		if (!Slots[owner].Active) return;
		if (!frame && IsUse(event)) {
			LastUsed[owner] = event.Device;
			Recalled.reset(index);
		}
		if (!frame && Capture(owner, queued)) return;
		ApplyToSlot(owner, queued, frame);
	}

	void InputActions::ApplyToSlot(uint8_t index, const Queued &queued, bool frame) {
		const PhysicalEvent &event = queued.Event;
		SlotState &slot = Slots[index];
		ActionView &view = frame ? slot.Frame : slot.Tick;
		const Plan &plan = *slot.Compiled;
		const ControlDescription *row = DescriptionOf(event.Control);
		uint16_t changed = NO_INDEX;
		uint16_t released = NO_INDEX;
		const auto visit = [&](uint16_t control) {
			const ControlDescription *mine = plan.Controls[control].Row;
			if (mine != nullptr && mine->IsRelative()) {
				ActionValue &motion = view.Motion[control];
				for (size_t axis = 0; axis < WidthOf(row->Storage); axis++) {
					const size_t at = row->Index + axis;
					if (at < mine->Index || at >= mine->Index + WidthOf(mine->Storage)) continue;
					float &sum = at == mine->Index ? motion.Frame.Position.X : motion.Frame.Position.Y;
					sum += ComponentOf(event.Value, axis);
				}
				view.Processed[control] = queued.Processed ? 1 : 0;
				view.Settled = false;
				return;
			}
			const ActionValue level =
				LevelOf(index, plan.Controls[control], frame ? FrameLevels : TickLevels);
			if (level == view.Levels[control]) return;
			if (!frame && plan.Controls[control].Modifier != NO_INDEX)
				FollowModifier(view, plan, control, level, event.Kind == PhysicalEventKind::Cancel);
			view.Levels[control] = level;
			view.Settled = false;
			changed = control;
			if (event.Kind == PhysicalEventKind::Press) {
				view.PressOrder[control] = NextOrder++;
				view.Processed[control] = queued.Processed ? 1 : 0;
				if (frame) view.Tapped[control] = 1;
			} else if (event.Kind == PhysicalEventKind::Release || event.Kind == PhysicalEventKind::Cancel) {
				released = control;
				if (event.Kind == PhysicalEventKind::Cancel) view.Tapped[control] = 0;
			}
		};
		if (row == nullptr) {
			if (const uint16_t control = plan.FindControl(event.Control); control != NO_INDEX) visit(control);
		} else {
			plan.EachControlAt(row->Device, row->Storage, row->Index, visit);
		}
		if (changed == NO_INDEX) return;
		if (!frame) {
			const bool press = event.Kind == PhysicalEventKind::Press;
			Pass(index, false, {press ? changed : NO_INDEX, event.Kind == PhysicalEventKind::Cancel});
			// The tick has still to say what became of it.
			view.Settled = false;
		}
		// The interface's hold on a press ends with it.
		if (released != NO_INDEX && (!frame || view.Tapped[released] == 0)) view.Processed[released] = 0;
	}

	void InputActions::Record(const Queued &queued) {
		const PhysicalEvent &event = queued.Event;
		TracedEvent traced{event, TickNumber, NO_SLOT, false, queued.Processed};
		if (queued.Due > 0.0) traced.WaitedSeconds = TickEnd - queued.Due;
		if (event.Nanoseconds != 0 && PreviousNanoseconds >= event.Nanoseconds)
			traced.ReachedSeconds = static_cast<double>(PreviousNanoseconds - event.Nanoseconds) * 1e-9;
		if (event.Kind != PhysicalEventKind::FocusLost && event.Kind != PhysicalEventKind::FocusGained)
			traced.Slot = Registry.At(event.Device.Index).Slot;
		if (const SlotState *slot = Slot(traced.Slot); slot != nullptr && event.Control.IsValid()) {
			const ControlDescription *row = DescriptionOf(event.Control);
			if (row == nullptr)
				traced.Bound = slot->Compiled->FindControl(event.Control) != NO_INDEX;
			else
				slot->Compiled->EachControlAt(row->Device, row->Storage, row->Index, [&](uint16_t) {
					traced.Bound = true;
				});
		}
		Traced[TracedCount % TRACE_CAPACITY] = traced;
		TracedCount++;
	}

	void InputActions::SetTracing(bool on) {
		if (on == TraceOn) return;
		TraceOn = on;
		TracedCount = 0;
		// Held only while somebody looks.
		Traced = on ? std::vector<TracedEvent>(TRACE_CAPACITY) : std::vector<TracedEvent>();
	}

	TracedWaits InputActions::TraceWaits() const {
		const size_t held = std::min<size_t>(Traced.size(), TracedCount);
		std::vector<double> waits;
		waits.reserve(held);
		const auto spread = [&](double TracedEvent::*wait) {
			waits.clear();
			for (const TracedEvent &event : std::span(Traced).first(held)) {
				// A tick's grace may put an event a hair past its end.
				if (event.*wait > -1e-4) waits.push_back(std::max(event.*wait, 0.0));
			}
			WaitSpread out;
			if (waits.empty()) return out;
			std::ranges::sort(waits);
			const auto rank = [&](size_t percent) { return waits[(waits.size() * percent + 99) / 100 - 1]; };
			out = {waits.size(), rank(50), rank(95), rank(99), waits.back()};
			return out;
		};
		return {spread(&TracedEvent::ReachedSeconds), spread(&TracedEvent::WaitedSeconds)};
	}

	// --- committing ------------------------------------------------------------

	void InputActions::Commit() {
		for (uint8_t index = 0; index < Slots.size(); index++) {
			SlotState &slot = Slots[index];
			if (!slot.Active) continue;
			const bool fresh = slot.PlanDirty;
			if (slot.PlanDirty) InstallPlan(index);
			if (slot.ContextsDirty) RebuildOrder(index);
			// A new binding listens once it was seen let go. This pass sees that before the
			// tick's events, such as the press that made another model of pad count.
			if (fresh && !IsAnswering(index)) Pass(index, false, {});
		}
	}

	void InputActions::InstallPlan(uint8_t index) {
		SlotState &slot = Slots[index];
		slot.PlanDirty = false;
		slot.ContextsDirty = true;
		slot.Orphans.clear();
		const InputProfile profile = slot.Profile.For(slot.Model);
		MapDefinition applied = ApplyProfile(Merged, profile, slot.Orphans);
		const std::shared_ptr<const Plan> before = std::move(slot.Compiled);
		slot.Compiled = std::make_shared<const Plan>(std::move(applied), profile.Access);
		const Plan &plan = *slot.Compiled;

		ActionView old = std::move(slot.Tick);
		const size_t controls = plan.Controls.size();
		for (ActionView *view : {&slot.Tick, &slot.Frame}) {
			view->Levels.assign(controls, {});
			view->Motion.assign(controls, {});
			view->PressOrder.assign(controls, 0);
			view->Tapped.assign(controls, 0);
			view->Processed.assign(controls, 0);
			view->Consumed.assign(controls, 0);
			view->Bindings.assign(plan.Bindings.size(), {});
			view->Actions.assign(plan.Actions.size(), {});
			view->Modifiers.assign(plan.Modifiers.size(), {});
			for (size_t control = 0; control < controls; control++) {
				if (const ControlDescription *row = plan.Controls[control].Row; row != nullptr)
					view->Motion[control].Kind = row->Kind;
			}
			for (size_t action = 0; action < plan.Actions.size(); action++) {
				view->Actions[action].Value.Kind = plan.Actions[action].Kind;
				view->Actions[action].Reported.Kind = plan.Actions[action].Kind;
			}
			for (BindingState &binding : view->Bindings)
				binding.Gated = true;
		}
		slot.Order.clear();
		slot.Order.reserve(plan.Actions.size());
		slot.Entry.assign(plan.Actions.size(), 0);
		Refresh(index, false);
		Refresh(index, true);
		if (before == nullptr) return;

		for (size_t modifier = 0; modifier < before->Modifiers.size(); modifier++) {
			const uint16_t now = plan.FindControl(before->Controls[before->Modifiers[modifier]].Id);
			if (now == NO_INDEX || plan.Controls[now].Modifier == NO_INDEX) continue;
			ModifierState &state = slot.Tick.Modifiers[plan.Controls[now].Modifier];
			state = old.Modifiers[modifier];
			state.Stuck = state.Stuck && plan.StickyModifiers;
		}
		// An action whose definition did not change goes on as it was, so adding one
		// does not stop somebody walking.
		for (size_t action = 0; action < before->Actions.size(); action++) {
			const PlanAction &was = before->Actions[action];
			ActionState &state = old.Actions[action];
			const uint16_t now = plan.FindAction(was.Name);
			const bool same = now != NO_INDEX &&
							  before->Source().Actions[action] == plan.Source().Actions[now] &&
							  was.Toggled == plan.Actions[now].Toggled;
			if (!same) {
				if (state.Phase == ActionPhase::Waiting) continue;
				state.Phase = ActionPhase::Waiting;
				state.Value = ActionValue::Neutral(was.Kind);
				Emit(index, was, state, TransitionKind::Cancelled);
				continue;
			}
			const PlanAction &row = plan.Actions[now];
			slot.Tick.Actions[now] = state;
			slot.Tick.Actions[now].Binding = NO_INDEX;
			std::copy_n(
				old.Bindings.begin() + was.FirstBinding,
				was.BindingCount,
				slot.Tick.Bindings.begin() + row.FirstBinding
			);
		}
	}

	void InputActions::RebuildOrder(uint8_t index) {
		SlotState &slot = Slots[index];
		const Plan &plan = *slot.Compiled;
		slot.ContextsDirty = false;
		slot.Live.clear();
		for (const PlanContext &context : plan.Contexts) {
			const auto switched =
				std::ranges::find(slot.Switched, context.Name, &std::pair<core::Name, bool>::first);
			if (switched == slot.Switched.end() ? context.Active : switched->second)
				slot.Live.push_back({context.Name, context.Priority, 0, 0, {}, TickNumber});
		}
		for (ContextEntry &entry : slot.Pushed) {
			if (entry.SinceTick == 0) entry.SinceTick = std::max<uint64_t>(TickNumber, 1);
			if (plan.FindContext(entry.Name) != NO_INDEX) slot.Live.push_back(entry);
		}
		std::ranges::stable_sort(slot.Live, [](const ContextEntry &left, const ContextEntry &right) {
			return left.Priority != right.Priority ? left.Priority > right.Priority
												   : left.Token > right.Token;
		});
		const auto modal = std::ranges::find_if(slot.Live, [&plan](const ContextEntry &entry) {
			return plan.Contexts[plan.FindContext(entry.Name)].Modal;
		});
		// Nothing under a modal context is live, so nothing there is looked at.
		if (modal != slot.Live.end()) slot.Live.erase(modal + 1, slot.Live.end());

		constexpr uint8_t NOT_LIVE = 0xff;
		std::ranges::fill(slot.Entry, NOT_LIVE);
		for (size_t action = 0; action < plan.Actions.size(); action++) {
			const PlanAction &row = plan.Actions[action];
			const auto contexts = std::span(plan.ActionContexts).subspan(row.FirstContext, row.ContextCount);
			for (size_t entry = 0; entry < slot.Live.size(); entry++) {
				if (std::ranges::count(contexts, plan.FindContext(slot.Live[entry].Name)) == 0) continue;
				slot.Entry[action] = static_cast<uint8_t>(entry);
				break;
			}
		}

		// Highest context first, and whatever an action reads before it.
		slot.Order.clear();
		std::vector<bool> placed(plan.Actions.size(), false);
		const auto place = [&](auto &self, uint16_t action) -> void {
			if (placed[action] || slot.Entry[action] == NOT_LIVE) return;
			placed[action] = true;
			const PlanAction &row = plan.Actions[action];
			for (const PlanBinding &binding :
				 std::span(plan.Bindings).subspan(row.FirstBinding, row.BindingCount)) {
				if (binding.Source != NO_INDEX) self(self, binding.Source);
			}
			slot.Order.push_back(action);
		};
		for (size_t entry = 0; entry < slot.Live.size(); entry++) {
			for (size_t action = 0; action < plan.Actions.size(); action++) {
				if (slot.Entry[action] == entry) place(place, static_cast<uint16_t>(action));
			}
		}

		for (size_t action = 0; action < plan.Actions.size(); action++) {
			const PlanAction &row = plan.Actions[action];
			ActionState &state = slot.Tick.Actions[action];
			const bool live = slot.Entry[action] != NOT_LIVE;
			if (live == state.Live) continue;
			const auto bindings = std::span(slot.Tick.Bindings).subspan(row.FirstBinding, row.BindingCount);
			for (size_t offset = 0; offset < bindings.size(); offset++) {
				if (bindings[offset].Down)
					SpendModifiers(slot.Tick, plan, plan.Bindings[row.FirstBinding + offset]);
				bindings[offset] = {};
				bindings[offset].Gated = true;
			}
			const ActionState was = state;
			state = {};
			state.Value.Kind = row.Kind;
			state.Reported = was.Reported;
			state.Live = live;
			if (!live && was.Phase != ActionPhase::Waiting)
				Emit(index, row, state, TransitionKind::Cancelled);
			slot.Frame.Actions[action] = state;
		}
		slot.Tick.Settled = false;
		slot.Frame.Settled = false;
	}

	void InputActions::Gate(SlotState &slot) {
		for (BindingState &binding : slot.Tick.Bindings)
			binding.Gated = true;
		slot.Tick.Settled = false;
	}

	void InputActions::Silence(uint8_t index) {
		SlotState &slot = Slots[index];
		const Plan &plan = *slot.Compiled;
		for (size_t action = 0; action < plan.Actions.size(); action++) {
			ActionState &state = slot.Tick.Actions[action];
			const bool was = state.Phase != ActionPhase::Waiting;
			state.Value = ActionValue::Neutral(plan.Actions[action].Kind);
			state.Phase = ActionPhase::Waiting;
			state.Latched = false;
			state.Asked = false;
			state.Control = {};
			state.Binding = NO_INDEX;
			if (was) Emit(index, plan.Actions[action], state, TransitionKind::Cancelled);
		}
		for (BindingState &binding : slot.Tick.Bindings) {
			binding = {};
			binding.Gated = true;
		}
		std::ranges::fill(slot.Tick.Modifiers, ModifierState{});
		slot.Tick.Settled = false;
	}

	void InputActions::Emit(
		uint8_t index, const PlanAction &action, const ActionState &state, TransitionKind kind
	) {
		Happened.Push({TickNumber, action.Name, state.Control, kind, index, state.Value});
	}

	// --- evaluation ------------------------------------------------------------

	void InputActions::AdvanceTick(double elapsedSeconds) {
		TickNumber++;
		TickEnd = elapsedSeconds;
		InFrame = false;
		if (!Joining.empty()) LetJoin();
		if (!Rumbles.empty())
			std::erase_if(Rumbles, [this](const PlayedRumble &played) { return !StillPlays(played); });
		for (SlotState &slot : Slots) {
			if (!slot.Active || slot.Tick.Settled) continue;
			for (ActionState &state : slot.Tick.Actions) {
				state.Performed = 0;
				state.Completed = 0;
			}
		}
		Commit();

		// A thousandth of a tick's grace, because the two clocks meet in a double.
		const double horizon = elapsedSeconds + 1e-5;
		while (QueueCount > 0 && Queue[QueueFirst].Due <= horizon) {
			const Queued next = Queue[QueueFirst];
			QueueFirst = (QueueFirst + 1) % EVENT_CAPACITY;
			QueueCount--;
			Apply(next, false);
		}

		if (Session) Session->Advance(TickNumber);

		for (uint8_t index = 0; index < Slots.size(); index++) {
			SlotState &slot = Slots[index];
			if (!slot.Active) continue;
			if (slot.Rebind.Phase == RebindPhase::Capturing && TickNumber >= slot.Rebind.DeadlineTick)
				EndRebind(slot, RebindPhase::TimedOut);
			ActionView &view = slot.Tick;
			if (view.Settled) continue;
			if (!IsAnswering(index)) Pass(index, false, {});

			const Plan &plan = *slot.Compiled;
			bool quiet = view.Settled;
			for (size_t action = 0; action < plan.Actions.size(); action++) {
				ActionState &state = view.Actions[action];
				quiet = quiet && state.Performed == 0 && state.Completed == 0;
				ActionValue sample = state.Value;
				if (sample.Kind == ValueKind::Boolean && state.Performed > 0) sample = ActionValue::Of(true);
				if (sample == state.Reported) continue;
				state.Reported = sample;
				Happened.Push(
					{TickNumber,
					 plan.Actions[action].Name,
					 state.Control,
					 TransitionKind::Changed,
					 index,
					 sample}
				);
			}
			for (size_t control = 0; control < plan.Controls.size(); control++) {
				ActionValue &motion = view.Motion[control];
				if (motion.Magnitude() == 0.0f) continue;
				motion = ActionValue::Neutral(motion.Kind);
				quiet = false;
			}
			view.Settled = quiet;
		}
	}

	void InputActions::AdvanceFrame(std::optional<core::Vector2> pointerMotion) {
		static const ControlId MOTION = FindControl("mouse/delta");
		InFrame = true;
		for (uint8_t index = 0; index < Slots.size(); index++) {
			SlotState &slot = Slots[index];
			if (!slot.Active) continue;
			ActionView &view = slot.Frame;
			const Plan &plan = *slot.Compiled;
			if (pointerMotion && Registry.At(MOUSE_DEVICE).Slot == index) {
				const ControlDescription &row = *DescriptionOf(MOTION);
				plan.EachControlAt(DeviceKind::Mouse, row.Storage, row.Index, [&](uint16_t control) {
					const ControlDescription &mine = *plan.Controls[control].Row;
					const ActionValue wanted = mine.Kind == ValueKind::Vector2
												   ? ActionValue::Of(*pointerMotion)
											   : mine.Index == row.Index ? ActionValue::Of(pointerMotion->X)
																		 : ActionValue::Of(pointerMotion->Y);
					if (wanted == view.Motion[control]) return;
					view.Motion[control] = wanted;
					view.Settled = false;
				});
			}
			if (view.Settled) continue;
			// Same sizes, so the copy reuses what is there.
			view.Bindings = slot.Tick.Bindings;
			view.Actions = slot.Tick.Actions;
			view.Modifiers = slot.Tick.Modifiers;
			if (!IsAnswering(index)) Pass(index, true, {});
			bool quiet = view.Settled;
			for (size_t control = 0; control < plan.Controls.size(); control++) {
				if (view.Tapped[control] != 0) {
					view.Tapped[control] = 0;
					quiet = false;
					if (view.Levels[control].Magnitude() == 0.0f) view.Processed[control] = 0;
				}
				ActionValue &motion = view.Motion[control];
				if (motion.Magnitude() == 0.0f) continue;
				motion = ActionValue::Neutral(motion.Kind);
				quiet = false;
			}
			view.Settled = quiet;
		}
	}

	// --- reading ---------------------------------------------------------------

	ActionReading InputActions::ReadView(
		const SlotState &slot, const ActionView &view, core::Name action, bool sampled
	) const {
		ActionReading reading;
		const uint16_t index = slot.Compiled->FindAction(action);
		if (index == NO_INDEX) return reading;
		const ActionState &state = view.Actions[index];
		reading.Known = true;
		reading.Value = state.Value;
		reading.Phase = state.Phase;
		reading.Performed = state.Performed;
		reading.Completed = state.Completed;
		reading.Control = state.Control;
		if (sampled && reading.Value.Kind == ValueKind::Boolean && state.Performed > 0) {
			reading.Value = ActionValue::Of(true);
			reading.Phase = ActionPhase::Performed;
		}
		if (state.Binding != NO_INDEX) {
			const PlanAction &row = slot.Compiled->Actions[index];
			// The plan drops emptied bindings, so the id is found by counting past
			// them.
			size_t wanted = state.Binding - row.FirstBinding;
			for (const BindingDefinition &binding : slot.Compiled->Source().Actions[index].Bindings) {
				if (std::ranges::all_of(binding.Controls, &std::string::empty)) continue;
				if (wanted-- != 0) continue;
				reading.Binding = binding.Id;
				break;
			}
		}
		return reading;
	}

	ActionReading InputActions::Read(uint8_t slot, core::Name action) const {
		const SlotState *state = Slot(slot);
		if (state == nullptr) return {};
		return InFrame ? ReadView(*state, state->Frame, action, false)
					   : ReadView(*state, state->Tick, action, true);
	}

	ActionReading InputActions::ReadTick(uint8_t slot, core::Name action) const {
		const SlotState *state = Slot(slot);
		return state == nullptr ? ActionReading{} : ReadView(*state, state->Tick, action, true);
	}

	// --- rebinding -------------------------------------------------------------

	namespace {
		// The map with a person's bindings, on the stick each is really on, and none of
		// their other settings. It is what prompts show and a new binding is laid over.
		MapDefinition WithBindings(const MapDefinition &map, const InputProfile &profile) {
			InputProfile bindings = profile;
			bindings.Access = {};
			bindings.Access.SwapSticks = profile.Access.SwapSticks;
			std::vector<OrphanedOverride> orphans;
			return ApplyProfile(map, bindings, orphans);
		}

		const BindingDefinition *
		FindBinding(const MapDefinition &map, std::string_view action, std::string_view id) {
			const ActionDefinition *row = map.FindAction(action);
			if (row == nullptr) return nullptr;
			const auto found = std::ranges::find(row->Bindings, id, &BindingDefinition::Id);
			return found == row->Bindings.end() ? nullptr : &*found;
		}

		// A profile with one binding changed, or why it cannot be. The controls are the
		// ones the person uses: with the sticks swapped, the other one is what is kept.
		std::optional<InputProfile> WithOverride(
			const MapDefinition &map,
			InputProfile profile,
			std::string_view model,
			std::string_view modelName,
			BindingOverride changed,
			std::string &reason
		) {
			const std::string action = changed.Action;
			const std::string binding = changed.Binding;
			const bool swapped = profile.For(model).Access.SwapSticks;
			for (auto *paths : {&changed.Controls, &changed.Modifiers}) {
				for (std::string &path : *paths) {
					if (path.empty()) continue;
					const ControlId control = FindControl(path);
					if (!control.IsValid()) {
						reason = "'" + path + "' is not a control";
						return std::nullopt;
					}
					path = PathOf(control);
					if (swapped) SwapStick(path);
				}
			}
			if (!model.empty()) {
				if (!IsForPads(changed)) {
					reason = "only a pad's own controls are kept for a model of pad";
					return std::nullopt;
				}
				if (profile.EditPad(model, modelName) == nullptr) {
					reason = "there is no such model of pad, or too many have their own controls";
					return std::nullopt;
				}
			}
			profile.Set(std::move(changed), model);
			const InputProfile counts = profile.For(model);
			std::vector<OrphanedOverride> orphans;
			(void)ApplyProfile(map, counts, orphans);
			for (const OrphanedOverride &orphan : orphans) {
				const BindingOverride &row = counts.Overrides[orphan.Index];
				if (row.Action != action || row.Binding != binding) continue;
				reason = orphan.Reason;
				return std::nullopt;
			}
			return profile;
		}
	}

	const MapDefinition &InputActions::MapOf(uint8_t slot) {
		const SlotState *state = Slot(slot);
		if (state == nullptr || (state->Profile.Overrides.empty() && !state->Profile.Access.SwapSticks &&
								 state->Profile.PadOf(state->Model) == nullptr))
			return Merged;
		BoundMap &bound = Bound[slot];
		// Revisions of the map start at one, so an empty entry never matches.
		if (bound.Map != Revision || bound.Profile != state->ProfileRevision || bound.Model != state->Model) {
			bound.Definition = MapFor(slot, state->Model);
			bound.Model = state->Model;
			bound.Map = Revision;
			bound.Profile = state->ProfileRevision;
		}
		return bound.Definition;
	}

	MapDefinition InputActions::MapFor(uint8_t slot, std::string_view model) const {
		const SlotState *state = Slot(slot);
		return state == nullptr ? Merged : WithBindings(Merged, state->Profile.For(model));
	}

	bool InputActions::BeginRebind(
		uint8_t index,
		std::string_view action,
		std::string_view binding,
		const RebindOptions &options,
		std::string &reason
	) {
		if (Slot(index) == nullptr) {
			reason = "nobody plays there";
			return false;
		}
		SlotState &slot = Slots[index];
		const ActionDefinition *row = Merged.FindAction(action);
		if (row == nullptr) {
			reason = "there is no action " + std::string(action);
			return false;
		}
		if (!row->Rebindable) {
			reason = "the game does not let this action be rebound";
			return false;
		}
		const auto found = binding.empty()
							   ? row->Bindings.begin()
							   : std::ranges::find(row->Bindings, binding, &BindingDefinition::Id);
		if (found == row->Bindings.end()) {
			reason = "the action has no such binding";
			return false;
		}
		const size_t parts =
			found->Shape == BindingShape::Sequence ? found->Controls.size() : PartCountOf(found->Shape);
		if (found->Shape == BindingShape::Action || options.Part >= parts) {
			reason = "the binding has no such control";
			return false;
		}
		if (!options.Model.empty() && !IsModel(options.Model)) {
			reason = "there is no such model of pad";
			return false;
		}
		constexpr uint8_t PADS = DeviceBit(DeviceKind::Gamepad) | DeviceBit(DeviceKind::Joystick);
		uint8_t devices = options.Devices;
		if (!options.Model.empty()) {
			// A binding of the keyboard would not be the pad's to change.
			if (found->Scheme != "Gamepad" && !found->Scheme.empty()) {
				reason = "the binding is not one of a pad";
				return false;
			}
			devices = PADS;
		} else if (devices == 0) {
			devices =
				found->Scheme == "Gamepad" ? PADS
				: found->Scheme == "Pen"   ? DeviceBit(DeviceKind::Pen)
				: found->Scheme == "KeyboardMouse"
					? static_cast<uint8_t>(DeviceBit(DeviceKind::Keyboard) | DeviceBit(DeviceKind::Mouse))
					: uint8_t{0xff};
		}
		const uint32_t revision = slot.Rebind.Revision;
		slot.Rebind = {};
		slot.Rebind.Revision = revision + 1;
		slot.Rebind.Action = row->Name;
		slot.Rebind.Binding = found->Id;
		slot.Rebind.Part = options.Part;
		slot.Rebind.Phase = RebindPhase::Capturing;
		slot.Rebind.DeadlineTick = TickNumber + std::max<uint32_t>(options.TimeoutTicks, 1);
		slot.Rebind.Devices = devices;
		slot.Rebind.EscapeCancels = options.EscapeCancels;
		slot.Rebind.Model = options.Model;
		Silence(index);
		slot.Frame.Settled = false;
		return true;
	}

	void InputActions::EndRebind(SlotState &slot, RebindPhase phase) {
		slot.Rebind.Phase = phase;
		slot.Rebind.Revision++;
		// Whatever is still held chose the control. It must not also play it.
		Gate(slot);
		slot.Frame.Settled = false;
	}

	bool InputActions::Capture(uint8_t index, const Queued &queued) {
		SlotState &slot = Slots[index];
		RebindSession &session = slot.Rebind;
		const PhysicalEvent &event = queued.Event;
		if (session.Phase != RebindPhase::Capturing) {
			if (!IsAnswering(index)) return false;
			if (event.Kind != PhysicalEventKind::Motion) Refresh(index, false);
			return true;
		}
		const ControlDescription *row = DescriptionOf(event.Control);
		const DeviceKind kind = row == nullptr ? DeviceKind::Virtual : row->Device;
		// Everything is swallowed, whether or not it is an answer. The levels are
		// followed all the same, for when the capture ends.
		if (event.Kind != PhysicalEventKind::Motion) Refresh(index, false);
		const bool escape = event.Kind == PhysicalEventKind::Press && session.EscapeCancels &&
							event.Control == KeyControl(KeyCode::Escape);
		if (escape) {
			EndRebind(slot, RebindPhase::Cancelled);
			return true;
		}
		if ((session.Devices & DeviceBit(kind)) == 0) return true;
		if (!session.Model.empty() && ModelOf(Registry.At(event.Device.Index)) != session.Model) return true;
		// Every press of a pen begins with this one.
		if (event.Control == PenControl(PenButton::Near)) return true;
		// A key is captured by its letter. Its place on the board is the same press.
		if (kind == DeviceKind::Keyboard && row->Index >= KEYBOARD_KEYS) return true;

		const std::string path = PathOf(event.Control);
		const bool modifier = IsModifier(event.Control);
		if (event.Kind == PhysicalEventKind::Press) {
			if (modifier) {
				if (session.Modifiers.size() < MAXIMUM_MODIFIERS) session.Modifiers.push_back(path);
				return true;
			}
		} else if (event.Kind == PhysicalEventKind::Release) {
			// A modifier let go with nothing pressed meanwhile is the answer itself.
			if (!modifier || std::erase(session.Modifiers, path) == 0) return true;
		} else if (event.Kind != PhysicalEventKind::Value || LevelIn(event) < CAPTURE_LEVEL ||
				   kind == DeviceKind::Mouse || kind == DeviceKind::Touch || kind == DeviceKind::Pen) {
			return true;
		}
		const ActionDefinition *action = Merged.FindAction(session.Action);
		if (action == nullptr) {
			EndRebind(slot, RebindPhase::Cancelled);
			return true;
		}
		// Pushing a stick is not pressing a button.
		const bool wide = event.Value.Kind != ValueKind::Boolean && event.Value.Kind != ValueKind::Scalar;
		if (wide && action->Kind == ValueKind::Boolean) return true;
		session.Captured = path;
		(void)CommitCapture(index);
		return true;
	}

	bool InputActions::CommitCapture(uint8_t index) {
		SlotState &slot = Slots[index];
		RebindSession &session = slot.Rebind;
		const MapDefinition current = MapFor(index, session.Model);
		const BindingDefinition *binding = FindBinding(current, session.Action, session.Binding);
		if (binding == nullptr) {
			EndRebind(slot, RebindPhase::Cancelled);
			return false;
		}
		BindingOverride changed{session.Action, session.Binding, binding->Controls, binding->Modifiers};
		if (binding->Shape == BindingShape::Control) changed.Modifiers = session.Modifiers;
		const BindingDefinition *authored = FindBinding(Merged, session.Action, session.Binding);
		changed.Controls.resize(authored->Controls.size());
		changed.Controls[session.Part] = session.Captured;
		std::string reason;
		std::optional<InputProfile> profile = WithOverride(
			Merged, slot.Profile, session.Model, NameOfModel(session.Model), std::move(changed), reason
		);
		if (!profile) {
			// It does not fit, a trigger for a stick say. Keep listening.
			session.Captured.clear();
			return false;
		}
		session.Conflicts = FindConflicts(WithBindings(Merged, profile->For(session.Model)), session.Action);
		std::erase_if(session.Conflicts, [&session](const BindingConflict &conflict) {
			return !conflict.Hard || conflict.Control != session.Captured;
		});
		if (!session.Conflicts.empty()) {
			EndRebind(slot, RebindPhase::Conflicted);
			return false;
		}
		(void)SetProfile(index, std::move(*profile));
		EndRebind(slot, RebindPhase::Committed);
		return true;
	}

	bool InputActions::ResolveRebind(uint8_t index, ConflictPolicy policy) {
		if (Slot(index) == nullptr || Slots[index].Rebind.Phase != RebindPhase::Conflicted) return false;
		SlotState &slot = Slots[index];
		RebindSession &session = slot.Rebind;
		if (policy == ConflictPolicy::Cancel) {
			EndRebind(slot, RebindPhase::Cancelled);
			return true;
		}
		const MapDefinition current = MapFor(index, session.Model);
		const BindingDefinition *binding = FindBinding(current, session.Action, session.Binding);
		if (binding == nullptr) {
			EndRebind(slot, RebindPhase::Cancelled);
			return true;
		}
		InputProfile profile = slot.Profile;
		std::string freed =
			binding->Controls.size() > session.Part ? binding->Controls[session.Part] : std::string();
		std::string reason;
		if (policy != ConflictPolicy::KeepBoth) {
			for (const BindingConflict &conflict : session.Conflicts) {
				const std::string &action = conflict.OtherAction;
				const std::string &id = conflict.OtherBinding;
				const BindingDefinition *other = FindBinding(current, action, id);
				if (other == nullptr) continue;
				BindingOverride changed{action, id, other->Controls, other->Modifiers};
				// One control has one new home, so only the first is given it.
				const std::string gives =
					policy == ConflictPolicy::Swap ? std::exchange(freed, {}) : std::string();
				for (std::string &path : changed.Controls) {
					if (path == conflict.Control) path = gives;
				}
				// An action the game fixed keeps its control, and the two share it.
				if (auto next = WithOverride(
						Merged, profile, session.Model, NameOfModel(session.Model), std::move(changed), reason
					))
					profile = std::move(*next);
			}
		}
		BindingOverride changed{session.Action, session.Binding, binding->Controls, binding->Modifiers};
		if (binding->Shape == BindingShape::Control) changed.Modifiers = session.Modifiers;
		changed.Controls.resize(std::max<size_t>(changed.Controls.size(), size_t{session.Part} + 1));
		changed.Controls[session.Part] = session.Captured;
		if (auto next = WithOverride(
				Merged,
				std::move(profile),
				session.Model,
				NameOfModel(session.Model),
				std::move(changed),
				reason
			)) {
			(void)SetProfile(index, std::move(*next));
			EndRebind(slot, RebindPhase::Committed);
		} else {
			EndRebind(slot, RebindPhase::Cancelled);
		}
		return true;
	}

	bool InputActions::CancelRebind(uint8_t slot) {
		if (Slot(slot) == nullptr) return false;
		const RebindPhase phase = Slots[slot].Rebind.Phase;
		if (phase != RebindPhase::Capturing && phase != RebindPhase::Conflicted) return false;
		EndRebind(Slots[slot], RebindPhase::Cancelled);
		return true;
	}

	bool InputActions::SetBinding(
		uint8_t slot, BindingOverride changed, std::string &reason, std::string_view model
	) {
		if (Slot(slot) == nullptr) {
			reason = "nobody plays there";
			return false;
		}
		auto profile =
			WithOverride(Merged, Slots[slot].Profile, model, NameOfModel(model), std::move(changed), reason);
		return profile && SetProfile(slot, std::move(*profile));
	}
}
