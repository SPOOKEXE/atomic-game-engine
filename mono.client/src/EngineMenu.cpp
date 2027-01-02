#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Controller.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <array>
#include <client/EngineMenu.hpp>
#include <cmath>
#include <span>
#include <utility>

namespace client {

	namespace {
		using engine::scene::ControllerAxis;
		using engine::scene::ControllerButton;
		using engine::scene::KeyCode;
		using engine::script::HostArguments;
		using engine::script::HostTag;
		using engine::script::HostValue;

		// A held arrow moves again after this long, and then each time.
		constexpr double REPEAT_AFTER = 0.4;
		constexpr double REPEAT_EVERY = 0.07;
		// How far a stick has to lean to be a press, and how far back to be none.
		constexpr float STICK_OUT = 0.6f;
		constexpr float STICK_BACK = 0.4f;
		constexpr size_t FALLBACK_ROWS = 3;

		HostValue Map(std::vector<std::pair<std::string, HostValue>> entries) {
			HostValue map(HostTag::Map);
			map.Entries = std::move(entries);
			return map;
		}

		HostValue Text(std::string_view text) {
			return HostValue::Of(text);
		}

		std::string_view KindText(SettingKind kind) {
			switch (kind) {
			case SettingKind::Choice:
				return "choice";
			case SettingKind::Range:
				return "range";
			case SettingKind::Toggle:
				return "toggle";
			case SettingKind::Press:
				return "press";
			case SettingKind::Text:
				break;
			}
			return "text";
		}

		HostValue RowValue(const SettingRow &row) {
			std::vector<HostValue> choices;
			choices.reserve(row.Choices.size());
			for (const SettingChoice &choice : row.Choices)
				choices.push_back(Map(
					{{"Value", Text(choice.Value)},
					 {"Label", Text(choice.Label)},
					 {"Refusal", Text(choice.Refusal)}}
				));
			return Map(
				{{"Id", Text(row.Id)},
				 {"Page", Text(row.Page)},
				 {"Label", Text(row.Label)},
				 {"Kind", Text(KindText(row.Kind))},
				 {"Value", Text(row.Value)},
				 {"Shown", Text(row.Shown)},
				 {"Note", Text(row.Note)},
				 {"Refusal", Text(row.Refusal)},
				 {"Changed", HostValue::Of(row.Changed)},
				 {"Minimum", HostValue::Of(double(row.Minimum))},
				 {"Maximum", HostValue::Of(double(row.Maximum))},
				 {"Step", HostValue::Of(double(row.Step))},
				 {"Choices", HostValue::List(std::move(choices))}}
			);
		}
	}

	// What the script may ask for. It reads nothing here: rows are told to it.
	class EngineMenu::Surface final : public engine::script::HostSurface {
	  public:
		explicit Surface(EngineMenu &menu) : Menu(menu) {}

		std::string_view GlobalName() const override {
			return "menu";
		}

		std::vector<std::string> Names() const override {
			return {"Listen", "Set", "Reset", "Press", "Leave", "Resume"};
		}

		bool Call(
			std::string_view name, HostArguments arguments, HostValue &result, std::string &failure
		) override {
			(void)result;
			if (name == "Listen") {
				if (arguments.empty() || arguments[0].Tag != HostTag::Callback) {
					failure = "Listen takes a function";
					return false;
				}
				Listener = arguments[0].Callback;
				return true;
			}
			const auto text = [&](size_t at) {
				return std::string(at < arguments.size() ? arguments[at].AsText() : std::string_view{});
			};
			using Kind = Wish::Kind;
			if (name == "Resume" || name == "Leave") {
				Menu.Wishes.push_back({name == "Leave" ? Kind::Leave : Kind::Resume, {}, {}});
				return true;
			}
			const Kind kind = name == "Set" ? Kind::Set : name == "Reset" ? Kind::Reset : Kind::Press;
			Wish wish{kind, text(0), text(1)};
			if (wish.Id.empty()) {
				failure = "a row's id is missing";
				return false;
			}
			// A dragged slider says the same row many times a frame, and the last one counts.
			if (kind == Kind::Set && !Menu.Wishes.empty() && Menu.Wishes.back().What == Kind::Set &&
				Menu.Wishes.back().Id == wish.Id)
				Menu.Wishes.back() = std::move(wish);
			else
				Menu.Wishes.push_back(std::move(wish));
			return true;
		}

		engine::script::HostCallback Listener;

	  private:
		EngineMenu &Menu;
	};

	EngineMenu::EngineMenu(std::string_view source) : Source(source) {}

	EngineMenu::~EngineMenu() {
		Shutdown();
	}

	bool EngineMenu::Initialise(EngineMenuHost &host, engine::render::Renderer *renderer, float pixelSize) {
		Host = &host;
		Renderer = renderer;
		PixelSize = pixelSize;
		if (renderer == nullptr) return true;
		Interface = std::make_unique<engine::render::InterfacePass>();
		if (renderer->OpenInterface(*Interface, pixelSize)) return true;
		Interface.reset();
		Renderer = nullptr;
		return false;
	}

	void EngineMenu::Shutdown() {
		Close();
		// The machine writes to its world, so it goes first.
		Vm.reset();
		Offered.reset();
		Universe.reset();
		Menu = {};
		if (Interface != nullptr) Interface->Shutdown();
		Interface.reset();
		Renderer = nullptr;
	}

	void EngineMenu::Warm() {
		if (Vm == nullptr && !Failed) (void)Start();
	}

	bool EngineMenu::Start() {
		ENGINE_PROFILE_CAT("engine menu start", engine::core::ProfileCategory::Interface);
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		engine::scene::RegisterSceneClasses();
		engine::gui::RegisterGuiClasses();

		Universe = std::make_unique<engine::world::Universe>();
		engine::world::WorldSettings settings;
		settings.Name = engine::core::Name("menu");
		Menu = Universe->Create(settings);
		Offered = std::make_unique<Surface>(*this);
		Compiled.Invalidate();
		Router = {};
		RowsTold = false;
		TouchTold = false;

		std::string failure = "its world could not be made";
		bool ran = false;
		(void)Universe->Enter(Menu, [&](engine::ecs::Store &store) {
			if (engine::scene::InstallServices(store) == engine::ecs::NULL_ENTITY ||
				engine::gui::InstallGuiServices(store) == engine::ecs::NULL_ENTITY ||
				engine::scene::AddPlayer(store, "Player", true, 1) == engine::ecs::NULL_ENTITY)
				return;
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfClient();
			limits.Origin = engine::script::ScriptOrigin::Engine;
			limits.BareChunkNames = true;
			limits.MemoryBytes = 32u * 1024u * 1024u;
			// A loop without an end gives the person the fallback in a fraction of a second.
			limits.StepBudget = 20u * 1000u * 1000u;
			Vm = engine::script::MakeRuntime(store, engine::script::Language::Luau, limits);
			Vm->SetHost(Offered.get());
			ran = Vm->Run(Source, "EngineMenu");
			failure = ran ? "it listens to nothing" : Vm->LastError();
		});
		if (ran && Offered->Listener.Valid()) return true;
		Fail(failure);
		return false;
	}

	// The script is gone for good until the menu is opened again. What the person needs is in
	// three rows that need no script.
	void EngineMenu::Fail(std::string_view why) {
		ENGINE_ERROR("engine menu: {}", why);
		Vm.reset();
		Offered.reset();
		Universe.reset();
		Menu = {};
		Wishes.clear();
		Failed = true;
		Instead = {
			"MENU",
			{"RESUME", "RESET GRAPHICS", Host != nullptr ? Host->LeaveLabel() : std::string("Quit")},
			0,
			"UP/DOWN  ENTER  ESC"
		};
		for (char &letter : Instead.Rows.back())
			if (letter >= 'a' && letter <= 'z') letter = static_cast<char>(letter - 'a' + 'A');
	}

	void EngineMenu::Open() {
		if (Shown || Host == nullptr) return;
		Shown = true;
		Opened++;
		GameEscape.reset();
		HeldStep.reset();
		Pending.clear();
		PointerWasDown = false;
		Contacts.clear();
		Router.Forget();
		// Another try: what broke it may have been one row's value.
		Failed = false;
		if (Vm == nullptr && !Start()) return;
		RowsTold = false;
		if (!Tell("open", {})) Fail("it could not open");
	}

	void EngineMenu::Close() {
		if (!Shown) return;
		Shown = false;
		Wishes.clear();
		Pending.clear();
	}

	bool EngineMenu::PressEscape(double now, bool gameHasFocus) {
		if (Shown) {
			Pending.push_back(Step::Back);
			return true;
		}
		const bool again = GameEscape && now - *GameEscape <= ESCAPE_SECONDS && now >= *GameEscape;
		if (gameHasFocus && !again) {
			GameEscape = now;
			return false;
		}
		Open();
		return Shown;
	}

	bool EngineMenu::Tell(std::string_view what, HostValue value) {
		if (Vm == nullptr || Offered == nullptr) return false;
		bool told = false;
		const std::array<HostValue, 2> arguments{Text(what), std::move(value)};
		(void)Universe->Enter(Menu, [&](engine::ecs::Store &) {
			told = Vm->Invoke(Offered->Listener, arguments);
			if (!told) ENGINE_ERROR("engine menu: {}: {}", what, Vm->LastError());
		});
		return told;
	}

	// Tells the script the rows when any of them differs from what it was told.
	bool EngineMenu::TellRows() {
		std::vector<SettingRow> rows = Host->Rows();
		std::vector<engine::gui::SettingsMenuAction> game = Host->GameRows();
		std::string leave = Host->LeaveLabel();
		if (RowsTold && rows == Rows && game == GameRows && leave == LeaveText) return true;
		Rows = std::move(rows);
		GameRows = std::move(game);
		LeaveText = std::move(leave);
		RowsTold = true;

		std::vector<HostValue> values;
		values.reserve(Rows.size());
		for (const SettingRow &row : Rows)
			values.push_back(RowValue(row));
		std::vector<HostValue> actions;
		actions.reserve(GameRows.size());
		for (const engine::gui::SettingsMenuAction &action : GameRows)
			actions.push_back(Map({{"Id", Text(action.Id.Text())}, {"Label", Text(action.Label)}}));
		return Tell(
			"rows",
			Map(
				{{"Rows", HostValue::List(std::move(values))},
				 {"Game", HostValue::List(std::move(actions))},
				 {"Leave", Text(LeaveText)}}
			)
		);
	}

	// Adds this frame's keys and pad presses to what Escape left.
	void EngineMenu::CollectSteps(const EngineMenuFrame &frame) {
		using engine::scene::ControllerSlot;
		for (const KeyCode key : frame.Input.KeyPresses) {
			switch (key) {
			case KeyCode::Up:
				Pending.push_back(Step::Up);
				break;
			case KeyCode::Down:
				Pending.push_back(Step::Down);
				break;
			case KeyCode::Left:
				Pending.push_back(Step::Left);
				break;
			case KeyCode::Right:
				Pending.push_back(Step::Right);
				break;
			case KeyCode::Return:
			case KeyCode::Space:
				Pending.push_back(Step::Accept);
				break;
			case KeyCode::Backspace:
			case KeyCode::Delete:
				Pending.push_back(Step::Reset);
				break;
			case KeyCode::Q:
			case KeyCode::PageUp:
				Pending.push_back(Step::Previous);
				break;
			case KeyCode::E:
			case KeyCode::PageDown:
				Pending.push_back(Step::Next);
				break;
			case KeyCode::Tab:
				Pending.push_back(frame.Input.Pointer.Shift ? Step::Previous : Step::Next);
				break;
			default:
				break;
			}
		}

		std::optional<Step> held;
		const auto hold = [&](bool down, Step step) {
			if (down) held = step;
		};
		hold(frame.Held.Has(KeyCode::Up), Step::Up);
		hold(frame.Held.Has(KeyCode::Down), Step::Down);
		hold(frame.Held.Has(KeyCode::Left), Step::Left);
		hold(frame.Held.Has(KeyCode::Right), Step::Right);

		bool stickOut = false;
		for (const ControllerSlot &pad : frame.Input.Controllers.Slots) {
			if (!pad.Connected) continue;
			constexpr std::array BUTTONS{
				std::pair{ControllerButton::DPadUp, Step::Up},
				std::pair{ControllerButton::DPadDown, Step::Down},
				std::pair{ControllerButton::DPadLeft, Step::Left},
				std::pair{ControllerButton::DPadRight, Step::Right},
				std::pair{ControllerButton::A, Step::Accept},
				std::pair{ControllerButton::B, Step::Back},
				std::pair{ControllerButton::X, Step::Reset},
				std::pair{ControllerButton::LeftShoulder, Step::Previous},
				std::pair{ControllerButton::RightShoulder, Step::Next},
			};
			for (const auto &[button, step] : BUTTONS) {
				if (pad.WasPressed(button)) Pending.push_back(step);
				if (step <= Step::Right) hold(pad.IsDown(button), step);
			}
			if (pad.WasPressed(ControllerButton::Start)) Wishes.push_back({Wish::Kind::Resume, {}, {}});

			const float x = pad.Axes[static_cast<size_t>(ControllerAxis::LeftX)];
			const float y = pad.Axes[static_cast<size_t>(ControllerAxis::LeftY)];
			const float lean = std::max(std::abs(x), std::abs(y));
			if (lean < (StickWasOut ? STICK_BACK : STICK_OUT)) continue;
			stickOut = true;
			const Step step = std::abs(y) >= std::abs(x) ? (y < 0.0f ? Step::Up : Step::Down)
														 : (x < 0.0f ? Step::Left : Step::Right);
			if (!StickWasOut) Pending.push_back(step);
			hold(true, step);
		}
		StickWasOut = stickOut;

		if (held != HeldStep) {
			HeldStep = held;
			RepeatAt = frame.Seconds + REPEAT_AFTER;
		} else if (held && frame.Seconds >= RepeatAt) {
			Pending.push_back(*held);
			RepeatAt = frame.Seconds + REPEAT_EVERY;
		}
	}

	bool EngineMenu::RunWishes() {
		if (Wishes.empty()) return true;
		const uint64_t opened = Opened;
		for (const Wish &wish : std::exchange(Wishes, {})) {
			std::string failure;
			bool done = true;
			switch (wish.What) {
			case Wish::Kind::Set:
				done = Host->Set(wish.Id, wish.Value, failure);
				break;
			case Wish::Kind::Reset:
				done = Host->Reset(wish.Id, failure);
				break;
			case Wish::Kind::Press:
				// By the rows it was shown, so a script cannot name anything else.
				for (const engine::gui::SettingsMenuAction &action : GameRows)
					if (action.Id.Text() == wish.Id) Host->PressGameRow(action.Id);
				break;
			case Wish::Kind::Leave:
				Close();
				Host->Leave();
				break;
			case Wish::Kind::Resume:
				Close();
				break;
			}
			if (!Shown || opened != Opened) return true;
			if (done) continue;
			ENGINE_WARN("engine menu: '{}' refused '{}': {}", wish.Id, wish.Value, failure);
			if (!Tell("refused", Map({{"Id", Text(wish.Id)}, {"Why", Text(failure)}}))) return false;
		}
		return TellRows();
	}

	bool EngineMenu::Update(const EngineMenuFrame &frame) {
		if (!Shown) return false;
		ENGINE_PROFILE_CAT("engine menu", engine::core::ProfileCategory::Interface);
		const double delta = std::clamp(frame.Seconds - LastSeconds, 0.0, 0.1);
		LastSeconds = frame.Seconds;
		CollectSteps(frame);
		if (Failed) return UpdateFallback();

		const auto run = [&] {
			if (frame.Touch != TouchTold) {
				TouchTold = frame.Touch;
				if (!Tell("touch", HostValue::Of(frame.Touch))) return false;
			}
			if (!TellRows()) return false;
			for (const Step step : std::exchange(Pending, {})) {
				constexpr std::array<std::string_view, 9> NAMES{
					"up", "down", "left", "right", "accept", "back", "reset", "previous", "next"
				};
				if (!Tell("step", Text(NAMES[static_cast<size_t>(step)]))) return false;
			}

			// A press that was held as the menu opened is the game's, until it is lifted.
			GuiFrameInput input = frame.Input;
			std::vector<engine::input::PrimaryPointerSample> samples;
			for (const auto &sample : frame.Input.Samples) {
				const auto contact = std::ranges::find(Contacts, sample.Finger);
				const bool known = contact != Contacts.end();
				if (sample.Motion && !known) continue;
				if (!sample.Down && known) Contacts.erase(contact);
				if (sample.Down && !known) Contacts.push_back(sample.Finger);
				samples.push_back(sample);
			}
			input.Samples = samples;
			if (std::ranges::find(Contacts, 0u) == Contacts.end()) input.Pointer.Down = false;

			const float scale = std::max(frame.Display.InterfaceScale, 0.01f);
			const auto point = [&](const engine::core::Vector2 &at, bool down, bool touch) {
				if (!down && !PointerWasDown) return true;
				PointerWasDown = down;
				return Tell(
					"pointer",
					Map(
						{{"X", HostValue::Of(double(at.X / scale))},
						 {"Y", HostValue::Of(double(at.Y / scale))},
						 {"Down", HostValue::Of(down)},
						 {"Touch", HostValue::Of(touch)}}
					)
				);
			};
			bool stepped = true;
			(void)Universe->Enter(Menu, [&](engine::ecs::Store &store) {
				// Against the list of the frame before, which is the one the person saw.
				GuiFrameEvents events;
				RouteGuiPointerFrame(store, Compiled.Commands(), frame.Display, Router, input, events);
				Vm->DeliverGuiEvents(events.Pointer);
				store.FlushSignals();
				stepped = Vm->Heartbeat(static_cast<float>(delta));
				Stepped++;
				if (!stepped) ENGINE_ERROR("engine menu: {}", Vm->LastError());
			});
			if (!stepped) return false;
			for (const auto &sample : samples)
				if (!point(sample.Position, sample.Down && !sample.Cancelled, sample.Finger != 0))
					return false;
			if (input.Pointer.Down && !point(input.Pointer.Position, true, false)) return false;
			return RunWishes();
		};
		if (!run()) {
			Fail("its script stopped");
			return true;
		}
		// Gone by what the person did.
		if (!Shown) return true;
		return Draw(frame);
	}

	bool EngineMenu::Draw(const EngineMenuFrame &frame) {
		engine::gui::CompileRequest request;
		request.Display = frame.Display;
		request.Seconds = frame.Seconds;
		request.Hovered = Router.Hovered();
		request.Pressed = Router.Pressed();
		if (Interface != nullptr) {
			if (Interface->FontPackageForCompile() == nullptr)
				Interface->SetFontPackage(engine::gui::BundledFontPackage());
			request.Fonts = Interface->FontPackageForCompile();
		}
		const bool resized = frame.PixelWidth != DrawnWidth || frame.PixelHeight != DrawnHeight;
		DrawnWidth = frame.PixelWidth;
		DrawnHeight = frame.PixelHeight;
		bool rebuilt = false;
		(void)Universe->Enter(Menu, [&](engine::ecs::Store &store) {
			rebuilt = Compiled.Rebuild(store, request);
			if (Interface == nullptr || !(rebuilt || resized)) return;
			Interface->Submit(
				Compiled.Commands(),
				engine::core::Vector2{frame.Display.Width, frame.Display.Height},
				engine::core::Vector2{static_cast<float>(DrawnWidth), static_cast<float>(DrawnHeight)},
				store,
				Compiled.Signature(),
				!resized && Compiled.DamageValid(),
				Compiled.Damage()
			);
		});
		return rebuilt || resized;
	}

	bool EngineMenu::UpdateFallback() {
		const std::vector<Step> steps = std::exchange(Pending, {});
		for (const Step step : steps) {
			if (step == Step::Up) Instead.Selected = (Instead.Selected + FALLBACK_ROWS - 1) % FALLBACK_ROWS;
			if (step == Step::Down) Instead.Selected = (Instead.Selected + 1) % FALLBACK_ROWS;
			if (step == Step::Back) {
				Close();
				return true;
			}
			if (step != Step::Accept) continue;
			if (Instead.Selected == 1) {
				for (const SettingRow &row : Host->Rows()) {
					std::string failure;
					if (row.Page == "Graphics" && row.Changed && !Host->Reset(row.Id, failure))
						ENGINE_WARN("engine menu: '{}' was not reset: {}", row.Id, failure);
				}
				continue;
			}
			const bool leave = Instead.Selected == 2;
			Close();
			if (leave) Host->Leave();
			return true;
		}
		// The pad's start button.
		if (!Wishes.empty()) Close();
		return !steps.empty() || !Shown;
	}

	engine::render::FrameOverlayHook *EngineMenu::Hook() {
		return Shown && !Failed ? Interface.get() : nullptr;
	}

	uint64_t EngineMenu::Signature() const {
		if (!Shown) return 0;
		if (Failed) return ~uint64_t(0) - Instead.Selected;
		return Compiled.Signature() ^ (uint64_t(DrawnWidth) << 32 | DrawnHeight);
	}
}
