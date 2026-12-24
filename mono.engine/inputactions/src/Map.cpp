#include "Json.hpp"
#include "Text.hpp"

#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Device.hpp>
#include <engine/inputactions/Map.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <utility>

namespace engine::inputactions {

	using namespace json;

	namespace {
		constexpr Names<static_cast<size_t>(Aggregation::Count)> AGGREGATION_NAMES{
			"Highest", "Latest", "Sum"
		};
		constexpr Names<static_cast<size_t>(ConsumeMode::Count)> CONSUME_NAMES{
			"Never", "Performed", "Active"
		};
		constexpr Names<static_cast<size_t>(ProcessorKind::Count)> PROCESSOR_NAMES{
			"Deadzone",
			"RadialDeadzone",
			"Normalize",
			"Invert",
			"Scale",
			"Clamp",
			"Exponent",
			"Curve",
			"Threshold",
			"SwapAxes"
		};
		constexpr Names<static_cast<size_t>(InteractionKind::Count)> INTERACTION_NAMES{
			"Press", "Release", "Hold", "Tap", "MultiTap", "Repeat", "SlowPress"
		};
		constexpr Names<static_cast<size_t>(BindingShape::Count)> SHAPE_NAMES{
			"Control", "Axis", "Composite2D", "Composite3D", "Sequence", "Action"
		};

		constexpr Names<2> AXIS_PARTS{"positive", "negative"};
		constexpr Names<4> PLANE_PARTS{"up", "down", "left", "right"};
		constexpr Names<6> SPACE_PARTS{"right", "left", "up", "down", "backward", "forward"};

		template <typename E, size_t N> std::string_view NameOf(const Names<N> &names, E value) {
			const auto index = static_cast<size_t>(value);
			return index < N ? names[index] : std::string_view{};
		}

		// A row's path with its name, so a message survives a reorder.
		std::string Named(std::string_view list, std::string_view name, size_t index) {
			return IsValidName(name) ? std::string(list) + "." + std::string(name) : Indexed(list, index);
		}

		bool UsesMinimum(ProcessorKind kind) {
			return kind == ProcessorKind::Deadzone || kind == ProcessorKind::RadialDeadzone ||
				   kind == ProcessorKind::Clamp || kind == ProcessorKind::Threshold;
		}

		std::optional<ProcessorDefinition>
		ReadProcessor(const Json &value, const std::string &where, Reporter &report) {
			ProcessorDefinition processor;
			if (!value.is_object()) {
				report.Fail(where, "must be an object with a type");
				return std::nullopt;
			}
			Fields fields(value, where, report);
			processor.Kind = ProcessorKind::Count;
			fields.Choice("type", PROCESSOR_NAMES, processor.Kind);
			if (processor.Kind == ProcessorKind::Count) {
				if (!value.contains("type")) report.Fail(fields.At("type"), "is missing");
				return std::nullopt;
			}
			if (UsesMinimum(processor.Kind)) {
				if (processor.Kind == ProcessorKind::Threshold) {
					processor.Maximum = 0.5f;
					fields.Number("press", processor.Maximum);
					processor.Minimum = processor.Maximum;
					fields.Number("release", processor.Minimum);
				} else {
					if (processor.Kind == ProcessorKind::Clamp) processor.Minimum = -1.0f;
					fields.Number("min", processor.Minimum);
					fields.Number("max", processor.Maximum);
				}
			}
			switch (processor.Kind) {
			case ProcessorKind::RadialDeadzone:
			case ProcessorKind::Deadzone: {
				bool rescale = true;
				fields.Flag("rescale", rescale);
				processor.Amount.X = rescale ? 1.0f : 0.0f;
				break;
			}
			case ProcessorKind::Scale: {
				float all = 1.0f;
				fields.Number("factor", all);
				processor.Amount = {all, all, all};
				fields.Number("x", processor.Amount.X);
				fields.Number("y", processor.Amount.Y);
				fields.Number("z", processor.Amount.Z);
				break;
			}
			case ProcessorKind::Invert: {
				std::array<bool, 3> axes{};
				const bool named = value.contains("x") || value.contains("y") || value.contains("z");
				fields.Flag("x", axes[0]);
				fields.Flag("y", axes[1]);
				fields.Flag("z", axes[2]);
				// Inverting with no axis named inverts them all.
				if (!named) axes = {true, true, true};
				processor.Amount = {axes[0] ? 1.0f : 0.0f, axes[1] ? 1.0f : 0.0f, axes[2] ? 1.0f : 0.0f};
				break;
			}
			case ProcessorKind::Exponent: {
				processor.Amount.X = 2.0f;
				fields.Number("power", processor.Amount.X);
				break;
			}
			case ProcessorKind::Curve: {
				fields.Rows("points", MAXIMUM_CURVE_POINTS, [&](const Json &point, size_t index) {
					if (!point.is_array() || point.size() != 2 || !point[0].is_number() ||
						!point[1].is_number())
						return report.Fail(Indexed(fields.At("points"), index), "must be [input, output]");
					processor.Points.push_back({point[0].get<float>(), point[1].get<float>()});
				});
				break;
			}
			default:
				break;
			}
			fields.RefuseTheRest();
			return processor;
		}

		InteractionDefinition ReadInteraction(const Json &value, const std::string &where, Reporter &report) {
			InteractionDefinition interaction;
			if (value.is_string()) {
				const auto found = std::ranges::find(INTERACTION_NAMES, value.get_ref<const std::string &>());
				if (found == INTERACTION_NAMES.end())
					report.Fail(where, "is not an interaction");
				else
					interaction.Kind = static_cast<InteractionKind>(found - INTERACTION_NAMES.begin());
				return interaction;
			}
			if (!value.is_object()) {
				report.Fail(where, "must be an interaction's name or an object");
				return interaction;
			}
			Fields fields(value, where, report);
			fields.Choice("type", INTERACTION_NAMES, interaction.Kind);
			fields.Whole("ticks", interaction.Ticks, 1, MAXIMUM_INTERACTION_TICKS);
			if (interaction.Kind == InteractionKind::Repeat)
				fields.Whole("interval", interaction.IntervalTicks, 1, MAXIMUM_INTERACTION_TICKS);
			if (interaction.Kind == InteractionKind::MultiTap) fields.Whole("count", interaction.Count, 2, 8);
			fields.RefuseTheRest();
			return interaction;
		}

		std::optional<BindingDefinition>
		ReadBinding(const Json &value, const std::string &where, Reporter &report) {
			BindingDefinition binding;
			if (value.is_string()) {
				binding.Controls.push_back(value.get<std::string>());
				return binding;
			}
			if (!value.is_object()) {
				report.Fail(where, "must be a control path or an object");
				return std::nullopt;
			}
			Fields fields(value, where, report);
			fields.Text("id", binding.Id);
			fields.Text("scheme", binding.Scheme);
			fields.Texts("modifiers", binding.Modifiers, MAXIMUM_MODIFIERS);
			fields.Flag("exact", binding.Exact);
			fields.Flag("whileProcessed", binding.WhileProcessed);
			if (const Json *interaction = fields.Find("interaction"))
				binding.Interaction = ReadInteraction(*interaction, fields.At("interaction"), report);
			fields.Rows("processors", MAXIMUM_PROCESSORS, [&](const Json &row, size_t index) {
				if (auto processor = ReadProcessor(row, Indexed(fields.At("processors"), index), report))
					binding.Processors.push_back(std::move(*processor));
			});

			// Which fields are there says which shape it is.
			const auto parts = [&](BindingShape shape, std::span<const std::string_view> names) {
				binding.Shape = shape;
				for (const std::string_view name : names)
					fields.Text(name, binding.Controls.emplace_back());
			};
			const auto any = [&](std::span<const std::string_view> names) {
				return std::ranges::any_of(names, [&](std::string_view name) {
					return value.contains(name);
				});
			};
			if (value.contains("control")) {
				fields.Text("control", binding.Controls.emplace_back());
			} else if (value.contains("action")) {
				binding.Shape = BindingShape::Action;
				fields.Text("action", binding.Controls.emplace_back());
			} else if (value.contains("sequence")) {
				binding.Shape = BindingShape::Sequence;
				fields.Texts("sequence", binding.Controls, MAXIMUM_SEQUENCE_STEPS);
				fields.Whole("stepTicks", binding.StepTicks, 1, MAXIMUM_INTERACTION_TICKS);
			} else if (any(AXIS_PARTS)) {
				parts(BindingShape::Axis, AXIS_PARTS);
			} else if (value.contains("backward") || value.contains("forward")) {
				parts(BindingShape::Composite3D, SPACE_PARTS);
			} else if (any(PLANE_PARTS)) {
				parts(BindingShape::Composite2D, PLANE_PARTS);
			} else {
				report.Fail(where, "names no control");
			}
			if (PartCountOf(binding.Shape) > 1) {
				std::string opposing = "Cancel";
				fields.Text("opposing", opposing);
				if (opposing != "Cancel" && opposing != "Latest")
					report.Fail(fields.At("opposing"), "must be Cancel or Latest");
				binding.LatestWins = opposing == "Latest";
				bool normalized = true;
				if (binding.Shape != BindingShape::Axis) fields.Flag("normalize", normalized);
				binding.Unbounded = !normalized;
			}
			fields.RefuseTheRest();
			return binding;
		}

		ActionDefinition ReadAction(const Json &value, const std::string &where, Reporter &report) {
			ActionDefinition action;
			Fields fields(value, where, report);
			fields.Text("name", action.Name);
			std::string type = "Boolean";
			fields.Text("type", type);
			if (const auto kind = ValueKindFromName(type))
				action.Kind = *kind;
			else
				report.Fail(fields.At("type"), "must be Boolean, Scalar, Vector2, Vector3 or Pose");
			fields.Choice("aggregation", AGGREGATION_NAMES, action.Combine);
			fields.Choice("consume", CONSUME_NAMES, action.Consume);
			fields.Texts("contexts", action.Contexts, MAXIMUM_CONTEXTS_PER_ACTION);
			fields.Texts("aliases", action.Aliases, MAXIMUM_ALIASES);
			fields.Text("displayName", action.DisplayName);
			fields.Text("category", action.Category);
			fields.Flag("rebindable", action.Rebindable);
			fields.Flag("toggleable", action.Toggleable);
			fields.Rows("bindings", MAXIMUM_BINDINGS_PER_ACTION, [&](const Json &row, size_t index) {
				if (auto binding = ReadBinding(row, Indexed(fields.At("bindings"), index), report))
					action.Bindings.push_back(std::move(*binding));
			});
			fields.RefuseTheRest();
			return action;
		}

		constexpr Names<static_cast<size_t>(TouchControlKind::Count)> TOUCH_KIND_NAMES{"Button", "Stick"};

		// Reads a list of exactly N numbers.
		//
		// @return False when the field is missing or is something else.
		template <size_t N>
		bool ReadNumbers(Fields &fields, std::string_view name, std::array<float, N> &out, Reporter &report) {
			const Json *value = fields.Find(name);
			if (value == nullptr) return false;
			bool sound = value->is_array() && value->size() == N;
			for (size_t index = 0; sound && index < N; index++) {
				const Json &entry = (*value)[index];
				const double number = entry.is_number() ? entry.get<double>() : NAN;
				sound = std::isfinite(number) && std::abs(number) <= 1e6;
				if (sound) out[index] = static_cast<float>(number);
			}
			if (!sound) report.Fail(fields.At(name), "must be a list of " + std::to_string(N) + " numbers");
			return sound;
		}

		void ReadPlacement(Fields &fields, TouchPlacement &place, Reporter &report) {
			std::array<float, 2> pair{};
			if (ReadNumbers(fields, "anchor", pair, report)) place.Anchor = core::Vector2{pair[0], pair[1]};
			if (ReadNumbers(fields, "offset", pair, report)) place.Offset = core::Vector2{pair[0], pair[1]};
			if (fields.Find("size") != nullptr) fields.Number("size", place.Size.emplace());
			std::array<float, 4> area{};
			if (ReadNumbers(fields, "area", area, report))
				place.Area = TouchArea{{area[0], area[1]}, {area[2], area[3]}};
		}

		TouchControlDefinition ReadTouch(const Json &value, const std::string &where, Reporter &report) {
			TouchControlDefinition control;
			Fields fields(value, where, report);
			fields.Text("name", control.Name);
			fields.Choice("type", TOUCH_KIND_NAMES, control.Kind);
			fields.Text("action", control.Action);
			fields.Text("label", control.Label);
			fields.Text("icon", control.Icon, MAXIMUM_ICON_BYTES);
			fields.Flag("hidden", control.Hidden);
			ReadPlacement(fields, control.Place, report);
			const auto part = [&](std::string_view name, TouchPlacement &place) {
				const Json *row = fields.Find(name);
				if (row == nullptr) return;
				if (!row->is_object()) return report.Fail(fields.At(name), "must be an object");
				Fields entry(*row, fields.At(name), report);
				ReadPlacement(entry, place, report);
				entry.RefuseTheRest();
			};
			part("large", control.Large);
			part("portrait", control.Portrait);
			fields.RefuseTheRest();
			return control;
		}

		void WritePlacement(Json &row, const TouchPlacement &place) {
			const auto pair = [](const core::Vector2 &value) {
				return Json::array({Shortest(value.X), Shortest(value.Y)});
			};
			if (place.Anchor) row["anchor"] = pair(*place.Anchor);
			if (place.Offset) row["offset"] = pair(*place.Offset);
			if (place.Size) row["size"] = Shortest(*place.Size);
			if (place.Area)
				row["area"] = Json::array(
					{Shortest(place.Area->Low.X),
					 Shortest(place.Area->Low.Y),
					 Shortest(place.Area->Size.X),
					 Shortest(place.Area->Size.Y)}
				);
		}

		// The scheme a control suggests.
		std::string_view SchemeOf(std::string_view path) {
			const size_t slash = path.find('/');
			const std::string_view device = path.substr(0, slash);
			const auto is = [device](std::string_view name) {
				return std::ranges::equal(device, name, [](char left, char right) {
					return (left >= 'A' && left <= 'Z' ? left - 'A' + 'a' : left) == right;
				});
			};
			if (is("gamepad") || is("joystick")) return "Gamepad";
			if (is("touch")) return "Touch";
			if (is("pen")) return "Pen";
			if (is("virtual")) return "Virtual";
			return "KeyboardMouse";
		}

		// Whether a value of one kind can become another.
		bool Converts(ValueKind from, ValueKind to) {
			if (from == to || to == ValueKind::Boolean) return true;
			return from == ValueKind::Boolean && to == ValueKind::Scalar;
		}

		// What an action that names no context is in.
		ContextDefinition ImplicitContext() {
			return {std::string(DEFAULT_CONTEXT), 0, true, false};
		}

		class Normalizer {
		  public:
			Normalizer(MapDefinition &map, std::vector<MapIssue> &issues) : Map(map), Report(issues) {}

			bool Run() {
				if (!Map.Name.empty() && !IsValidName(Map.Name)) Report.Fail("name", "is not a valid name");
				if (Map.Contexts.size() > MAXIMUM_CONTEXTS)
					Report.Fail("contexts", "holds more than " + std::to_string(MAXIMUM_CONTEXTS));
				if (Map.Actions.size() > MAXIMUM_ACTIONS)
					Report.Fail("actions", "holds more than " + std::to_string(MAXIMUM_ACTIONS));
				if (Report.Fatal) return false;

				for (ActionDefinition &action : Map.Actions) {
					if (action.Contexts.empty()) action.Contexts.emplace_back(DEFAULT_CONTEXT);
				}
				Contexts();
				Actions();
				Join();
				Touch();
				if (!Report.Fatal) Cycles();
				if (Report.Fatal) return false;
				std::ranges::sort(Map.Contexts, {}, &ContextDefinition::Name);
				std::ranges::sort(Map.Actions, {}, &ActionDefinition::Name);
				std::ranges::sort(Map.Touch, {}, &TouchControlDefinition::Name);
				return true;
			}

			void Binding(BindingDefinition &binding, const std::string &where) {
				ValueKind kind = ValueKind::Boolean;
				if (binding.Shape >= BindingShape::Count) return Report.Fail(where, "has no known shape");
				const size_t wanted = PartCountOf(binding.Shape);
				if (binding.Controls.empty() || (wanted != 0 && binding.Controls.size() != wanted))
					return Report.Fail(where, "has the wrong number of controls");
				if (binding.Shape == BindingShape::Sequence &&
					(binding.Controls.size() < 2 || binding.Controls.size() > MAXIMUM_SEQUENCE_STEPS))
					return Report.Fail(where + ".sequence", "must have 2 to 16 steps");
				if (binding.StepTicks == 0 || binding.StepTicks > MAXIMUM_INTERACTION_TICKS)
					return Report.Fail(where + ".stepTicks", "is out of range");
				if (binding.Shape == BindingShape::Sequence && binding.Interaction != InteractionDefinition{})
					return Report.Fail(where + ".interaction", "is for a control, not a sequence");
				// As in a processor: a field the shape does not read says nothing.
				const bool composite =
					binding.Shape == BindingShape::Composite2D || binding.Shape == BindingShape::Composite3D;
				if (binding.Shape != BindingShape::Sequence)
					binding.StepTicks = BindingDefinition{}.StepTicks;
				if (!composite && binding.Shape != BindingShape::Axis) binding.LatestWins = false;
				if (!composite) binding.Unbounded = false;

				if (binding.Shape == BindingShape::Action) {
					const ActionDefinition *source = Map.FindActionUnsorted(binding.Controls[0]);
					if (source == nullptr)
						return Report.Fail(
							where + ".action", "names no action '" + binding.Controls[0] + "'"
						);
					kind = source->Kind;
				} else {
					kind = Parts(binding, where);
				}
				if (binding.Modifiers.size() > MAXIMUM_MODIFIERS)
					return Report.Fail(where + ".modifiers", "holds more than 4");
				for (size_t index = 0; index < binding.Modifiers.size(); index++) {
					std::string &path = binding.Modifiers[index];
					const std::string at = Indexed(where + ".modifiers", index);
					if (!Control(path, at, true)) continue;
					if (std::ranges::count(binding.Modifiers, path) > 1) Report.Fail(at, "is listed twice");
				}
				std::ranges::sort(binding.Modifiers);

				if (binding.Scheme.empty()) {
					binding.Scheme = "KeyboardMouse";
					for (const std::string &path : binding.Controls) {
						if (path.empty() || binding.Shape == BindingShape::Action) continue;
						binding.Scheme = SchemeOf(path);
						break;
					}
				}
				if (!IsValidName(binding.Scheme)) Report.Fail(where + ".scheme", "is not a valid name");

				OutputKind = Processors(binding, kind, where);
				Interaction(binding.Interaction, where + ".interaction");
			}

			ValueKind OutputKind = ValueKind::Boolean;

		  private:
			// The canonical path of a control, or an issue.
			bool Control(std::string &path, const std::string &where, bool digital) {
				const ControlId control = FindControl(path);
				if (!control.IsValid()) {
					Report.Fail(where, "'" + path + "' is not a control");
					return false;
				}
				path = PathOf(control);
				const ControlDescription *row = DescriptionOf(control);
				if (digital && row != nullptr && row->Kind != ValueKind::Boolean &&
					row->Kind != ValueKind::Scalar) {
					Report.Fail(where, "'" + path + "' cannot be pressed");
					return false;
				}
				return true;
			}

			// What the shape gives before processors.
			ValueKind Parts(BindingDefinition &binding, const std::string &where) {
				const auto names = PartNamesOf(binding.Shape);
				const bool single = binding.Shape == BindingShape::Control;
				size_t present = 0;
				for (size_t index = 0; index < binding.Controls.size(); index++) {
					std::string &path = binding.Controls[index];
					// A composite may leave a direction out, for a signed axis on the
					// other side of it.
					if (path.empty() && names.size() > 1) continue;
					present++;
					const std::string at = names.empty() ? Indexed(where + ".sequence", index)
														 : where + "." + std::string(names[index]);
					(void)Control(path, at, !single);
				}
				if (present == 0) Report.Fail(where, "names no control");
				switch (binding.Shape) {
				case BindingShape::Axis:
					return ValueKind::Scalar;
				case BindingShape::Composite2D:
					return ValueKind::Vector2;
				case BindingShape::Composite3D:
					return ValueKind::Vector3;
				case BindingShape::Control: {
					const ControlId control = FindControl(binding.Controls[0]);
					// A virtual control's kind is its source's to say, so it is
					// checked against the action when the value arrives.
					if (control.IsVirtual()) return ValueKind::Count;
					const ControlDescription *row = DescriptionOf(control);
					return row == nullptr ? ValueKind::Boolean : row->Kind;
				}
				default:
					return ValueKind::Boolean;
				}
			}

			ValueKind Processors(BindingDefinition &binding, ValueKind kind, const std::string &where) {
				if (binding.Processors.size() > MAXIMUM_PROCESSORS)
					Report.Fail(
						where + ".processors", "holds more than " + std::to_string(MAXIMUM_PROCESSORS)
					);
				for (size_t index = 0; index < binding.Processors.size(); index++) {
					ProcessorDefinition &processor = binding.Processors[index];
					const std::string at = Indexed(where + ".processors", index);
					if (kind == ValueKind::Pose) {
						Report.Fail(at, "cannot change a Pose");
						continue;
					}
					if (kind == ValueKind::Boolean) Report.Fail(at, "cannot change a Boolean");
					if (processor.Kind >= ProcessorKind::Count) {
						Report.Fail(at, "is not a known processor");
						continue;
					}
					if (processor.Kind != ProcessorKind::Curve && !processor.Points.empty())
						Report.Fail(at, "takes no points");
					ClearUnused(processor);
					const bool finite =
						std::isfinite(processor.Minimum) && std::isfinite(processor.Maximum) &&
						std::isfinite(processor.Amount.X) && std::isfinite(processor.Amount.Y) &&
						std::isfinite(processor.Amount.Z);
					if (!finite) Report.Fail(at, "must hold finite numbers");
					switch (processor.Kind) {
					case ProcessorKind::Deadzone:
					case ProcessorKind::RadialDeadzone:
						if (processor.Minimum < 0.0f || processor.Minimum >= processor.Maximum)
							Report.Fail(at, "needs 0 <= min < max");
						break;
					case ProcessorKind::Clamp:
						if (processor.Minimum > processor.Maximum) Report.Fail(at, "needs min <= max");
						break;
					case ProcessorKind::Threshold:
						if (processor.Maximum <= 0.0f || processor.Minimum < 0.0f ||
							processor.Minimum > processor.Maximum)
							Report.Fail(at, "needs 0 <= release <= press and press above 0");
						kind = ValueKind::Boolean;
						break;
					case ProcessorKind::Exponent:
						if (processor.Amount.X < 0.1f || processor.Amount.X > 10.0f)
							Report.Fail(at, "needs a power from 0.1 to 10");
						break;
					case ProcessorKind::SwapAxes:
						if (kind == ValueKind::Scalar) Report.Fail(at, "needs two axes");
						break;
					case ProcessorKind::Curve:
						Curve(processor, at);
						break;
					default:
						break;
					}
				}
				return kind;
			}

			// Puts the fields a kind does not read back to their defaults, so they
			// cannot make two maps of one meaning differ.
			static void ClearUnused(ProcessorDefinition &processor) {
				const ProcessorKind kind = processor.Kind;
				const bool deadzone =
					kind == ProcessorKind::Deadzone || kind == ProcessorKind::RadialDeadzone;
				if (!UsesMinimum(kind)) {
					processor.Minimum = 0.0f;
					processor.Maximum = 1.0f;
				}
				if (kind == ProcessorKind::Scale) return;
				if (kind == ProcessorKind::Invert) {
					const auto flag = [](float value) { return value != 0.0f ? 1.0f : 0.0f; };
					processor.Amount = {
						flag(processor.Amount.X), flag(processor.Amount.Y), flag(processor.Amount.Z)
					};
					return;
				}
				const float kept = kind == ProcessorKind::Exponent			? processor.Amount.X
								   : deadzone && processor.Amount.X == 0.0f ? 0.0f
																			: 1.0f;
				processor.Amount = {kept, 1.0f, 1.0f};
			}

			void Curve(const ProcessorDefinition &processor, const std::string &where) {
				const auto &points = processor.Points;
				if (points.size() < 2 || points.size() > MAXIMUM_CURVE_POINTS)
					return Report.Fail(where + ".points", "must hold 2 to 16 points");
				for (size_t index = 0; index < points.size(); index++) {
					const core::Vector2 &point = points[index];
					const bool inside = point.X >= 0.0f && point.X <= 1e6f && std::abs(point.Y) <= 1e6f;
					if (!inside || (index > 0 && point.X <= points[index - 1].X))
						return Report.Fail(Indexed(where + ".points", index), "must rise along the input");
				}
			}

			void Interaction(InteractionDefinition &interaction, const std::string &where) {
				uint32_t ticks = 0;
				uint32_t interval = 0;
				uint32_t count = 2;
				switch (interaction.Kind) {
				case InteractionKind::Hold:
				case InteractionKind::SlowPress:
					ticks = 30;
					break;
				case InteractionKind::Tap:
					ticks = 12;
					break;
				case InteractionKind::MultiTap:
					ticks = 18;
					break;
				case InteractionKind::Repeat:
					ticks = 24;
					interval = 6;
					break;
				case InteractionKind::Press:
				case InteractionKind::Release:
					break;
				default:
					return Report.Fail(where, "is not a known interaction");
				}
				// A field the rule does not use says nothing, so it is not kept.
				interaction.Ticks = ticks == 0 ? 0 : interaction.Ticks == 0 ? ticks : interaction.Ticks;
				interaction.IntervalTicks = interval == 0					 ? 0
											: interaction.IntervalTicks == 0 ? interval
																			 : interaction.IntervalTicks;
				if (interaction.Kind != InteractionKind::MultiTap) interaction.Count = count;
				if (interaction.Ticks > MAXIMUM_INTERACTION_TICKS ||
					interaction.IntervalTicks > MAXIMUM_INTERACTION_TICKS)
					Report.Fail(
						where, "waits longer than " + std::to_string(MAXIMUM_INTERACTION_TICKS) + " ticks"
					);
				if (interaction.Count < 2 || interaction.Count > 8) Report.Fail(where, "needs 2 to 8 taps");
			}

			void Join() {
				if (!Map.Join) return;
				if (Map.Join->Players < 2 || Map.Join->Players > MAXIMUM_SLOTS)
					Report.Fail("join.players", "must be 2 to " + std::to_string(MAXIMUM_SLOTS));
				const ActionDefinition *action = Map.FindActionUnsorted(Map.Join->Action);
				if (action == nullptr)
					Report.Fail("join.action", "names no action '" + Map.Join->Action + "'");
				else if (std::ranges::none_of(action->Bindings, IsJoinBinding))
					Report.Fail(
						"join.action",
						"needs a binding of one pad button, without a modifier, in '" + Map.Join->Action + "'"
					);
			}

			// The rows of a touch screen. An action that is not here may be another
			// layer's, so only its name is checked.
			void Touch() {
				if (Map.Touch.size() > MAXIMUM_TOUCH_CONTROLS)
					return Report.Fail("touch", "holds more than " + std::to_string(MAXIMUM_TOUCH_CONTROLS));
				std::set<std::string_view> names;
				for (size_t index = 0; index < Map.Touch.size(); index++) {
					const TouchControlDefinition &control = Map.Touch[index];
					const std::string where = Named("touch", control.Name, index);
					if (!IsValidName(control.Name))
						Report.Fail(where + ".name", "is missing or not a valid name");
					else if (!names.insert(control.Name).second)
						Report.Fail(where, "is declared twice");
					if (control.Kind >= TouchControlKind::Count) Report.Fail(where, "has an unknown type");
					if (!control.Action.empty() && !IsValidName(control.Action))
						Report.Fail(where + ".action", "is not a valid name");
					if (control.Label.size() > MAXIMUM_PATH_BYTES || control.Icon.size() > MAXIMUM_ICON_BYTES)
						Report.Fail(where, "has too long a label or icon");
					if (!IsUtf8(control.Label) || !IsUtf8(control.Icon))
						Report.Fail(where, "has a label or icon that is not UTF-8");
					Placement(control.Place, where);
					Placement(control.Large, where + ".large");
					Placement(control.Portrait, where + ".portrait");

					const ActionDefinition *action = Map.FindActionUnsorted(control.Action);
					if (action == nullptr || control.Hidden) continue;
					const bool stick = control.Kind == TouchControlKind::Stick;
					if (stick != (action->Kind == ValueKind::Vector2))
						Report.Warn(
							where + ".action",
							stick ? "is not a Vector2 action, which a stick is for"
								  : "is a Vector2 action, which a stick is for"
						);
				}
			}

			void Placement(const TouchPlacement &place, const std::string &where) {
				const auto within = [](const core::Vector2 &value, float low, float high) {
					return value.X >= low && value.X <= high && value.Y >= low && value.Y <= high;
				};
				if (place.Anchor && !within(*place.Anchor, 0.0f, 1.0f))
					Report.Fail(where + ".anchor", "must be from 0 to 1");
				if (place.Offset && !within(*place.Offset, -10000.0f, 10000.0f))
					Report.Fail(where + ".offset", "must be from -10000 to 10000");
				if (place.Size && !(*place.Size >= 16.0f && *place.Size <= 1000.0f))
					Report.Fail(where + ".size", "must be from 16 to 1000");
				else if (place.Size && *place.Size < MINIMUM_TOUCH_TARGET)
					Report.Warn(
						where + ".size",
						"is drawn smaller than the " +
							std::to_string(static_cast<int>(MINIMUM_TOUCH_TARGET)) + " points a finger hits"
					);
				// A little over one, for a third and two thirds that do not add up.
				constexpr float WHOLE = 1.001f;
				if (place.Area &&
					!(within(place.Area->Low, 0.0f, 1.0f) && within(place.Area->Size, 0.01f, 1.0f) &&
					  within(place.Area->Low + place.Area->Size, 0.0f, WHOLE)))
					Report.Fail(where + ".area", "must be [x, y, width, height] inside 0 to 1");
			}

			void Contexts() {
				std::set<std::string_view> names;
				for (size_t index = 0; index < Map.Contexts.size(); index++) {
					const ContextDefinition &context = Map.Contexts[index];
					const std::string where = Named("contexts", context.Name, index);
					if (!IsValidName(context.Name))
						Report.Fail(where + ".name", "is missing or not a valid name");
					else if (!names.insert(context.Name).second)
						Report.Fail(where, "is declared twice");
					if (context.Priority < -1000000 || context.Priority > 1000000)
						Report.Fail(where + ".priority", "is out of range");
				}
				const bool wants = std::ranges::any_of(Map.Actions, [](const ActionDefinition &action) {
					return std::ranges::count(action.Contexts, DEFAULT_CONTEXT) > 0;
				});
				if (wants && !names.contains(DEFAULT_CONTEXT)) {
					names.clear();
					Map.Contexts.push_back(ImplicitContext());
				}
			}

			void Actions() {
				std::set<std::string, std::less<>> contexts;
				for (const ContextDefinition &context : Map.Contexts)
					contexts.insert(context.Name);
				std::map<std::string, std::string, std::less<>> names;
				size_t bindings = 0;
				size_t parts = 0;
				for (size_t index = 0; index < Map.Actions.size(); index++) {
					ActionDefinition &action = Map.Actions[index];
					const std::string where = Named("actions", action.Name, index);
					if (!IsValidName(action.Name))
						Report.Fail(where + ".name", "is missing or not a valid name");
					else if (!names.emplace(action.Name, action.Name).second)
						Report.Fail(where, "is declared twice");
					if (action.Kind >= ValueKind::Count || action.Combine >= Aggregation::Count ||
						action.Consume >= ConsumeMode::Count)
						Report.Fail(where, "has an unknown type or policy");
					if (action.Contexts.size() > MAXIMUM_CONTEXTS_PER_ACTION)
						Report.Fail(where + ".contexts", "holds too many");
					std::ranges::sort(action.Contexts);
					if (std::ranges::adjacent_find(action.Contexts) != action.Contexts.end())
						Report.Fail(where + ".contexts", "names one context twice");
					for (const std::string &context : action.Contexts) {
						if (!contexts.contains(context))
							Report.Fail(where + ".contexts", "names no context '" + context + "'");
					}
					if (action.Toggleable && action.Kind != ValueKind::Boolean)
						Report.Fail(where + ".toggleable", "is for a Boolean action");
					if (action.DisplayName.size() > MAXIMUM_PATH_BYTES ||
						action.Category.size() > MAXIMUM_PATH_BYTES)
						Report.Fail(where, "has too long a displayName or category");
					if (!IsUtf8(action.DisplayName) || !IsUtf8(action.Category))
						Report.Fail(where, "has a displayName or category that is not UTF-8");
					Bindings(action, where);
					bindings += action.Bindings.size();
					for (const BindingDefinition &binding : action.Bindings)
						parts += binding.Controls.size() + binding.Modifiers.size();
				}
				if (bindings > MAXIMUM_BINDINGS)
					Report.Fail(
						"actions", "hold more than " + std::to_string(MAXIMUM_BINDINGS) + " bindings"
					);
				if (parts > MAXIMUM_PARTS)
					Report.Fail("actions", "name more than " + std::to_string(MAXIMUM_PARTS) + " controls");
				// An alias may not be a live name, or an old override would have two
				// homes.
				for (size_t index = 0; index < Map.Actions.size(); index++) {
					ActionDefinition &action = Map.Actions[index];
					const std::string where = Named("actions", action.Name, index) + ".aliases";
					if (action.Aliases.size() > MAXIMUM_ALIASES) Report.Fail(where, "holds too many");
					std::ranges::sort(action.Aliases);
					for (const std::string &alias : action.Aliases) {
						if (!IsValidName(alias)) {
							Report.Fail(where, "holds an invalid name");
							continue;
						}
						const auto [found, fresh] = names.emplace(alias, action.Name);
						if (!fresh) Report.Fail(where, "'" + alias + "' already belongs to " + found->second);
					}
				}
			}

			void Bindings(ActionDefinition &action, const std::string &where) {
				if (action.Bindings.size() > MAXIMUM_BINDINGS_PER_ACTION)
					return Report.Fail(where + ".bindings", "holds more than 32");
				std::map<std::string, size_t> perScheme;
				std::set<std::string> ids;
				for (size_t index = 0; index < action.Bindings.size(); index++) {
					BindingDefinition &binding = action.Bindings[index];
					const std::string at = Indexed(where + ".bindings", index);
					Binding(binding, at);
					const size_t nth = perScheme[binding.Scheme]++;
					if (binding.Id.empty()) binding.Id = binding.Scheme + "." + std::to_string(nth);
					// The generated id is longer than a name may be only when its
					// scheme already failed.
					if (!IsValidName(binding.Id))
						Report.Fail(at + ".id", "is not a valid name");
					else if (!ids.insert(binding.Id).second)
						Report.Fail(at + ".id", "'" + binding.Id + "' is used twice in one action");
					if (OutputKind != ValueKind::Count && !Converts(OutputKind, action.Kind))
						Report.Fail(
							at,
							"gives a " + std::string(Describe(OutputKind)) + " to a " +
								std::string(Describe(action.Kind)) + " action"
						);
				}
			}

			// Reports the first cycle of action bindings, with its names.
			void Cycles() {
				std::map<std::string_view, const ActionDefinition *> byName;
				for (const ActionDefinition &action : Map.Actions)
					byName.emplace(action.Name, &action);
				enum class Mark : uint8_t { New, Open, Done };
				std::map<const ActionDefinition *, Mark> marks;
				struct Step {
					const ActionDefinition *Action;
					size_t Next = 0;
				};
				// A loop rather than recursion: a chain may be a thousand long.
				for (const ActionDefinition &start : Map.Actions) {
					if (marks[&start] != Mark::New) continue;
					std::vector<Step> path{{&start}};
					marks[&start] = Mark::Open;
					while (!path.empty()) {
						Step &step = path.back();
						if (step.Next == step.Action->Bindings.size()) {
							marks[step.Action] = Mark::Done;
							path.pop_back();
							continue;
						}
						const BindingDefinition &binding = step.Action->Bindings[step.Next++];
						if (binding.Shape != BindingShape::Action) continue;
						const ActionDefinition *next = byName.at(binding.Controls[0]);
						if (marks[next] == Mark::Open) {
							std::string names;
							bool inside = false;
							for (const Step &on : path) {
								inside = inside || on.Action == next;
								if (inside) names += on.Action->Name + " -> ";
							}
							return Report.Fail(
								"actions." + next->Name, "reads itself: " + names + next->Name
							);
						}
						if (marks[next] == Mark::New) {
							marks[next] = Mark::Open;
							path.push_back({next});
						}
					}
				}
			}

			MapDefinition &Map;
			Reporter Report;
		};

		void WriteProcessor(Json &list, const ProcessorDefinition &processor) {
			Json row = Json::object();
			row["type"] = Describe(processor.Kind);
			switch (processor.Kind) {
			case ProcessorKind::Deadzone:
			case ProcessorKind::RadialDeadzone:
				row["min"] = Shortest(processor.Minimum);
				row["max"] = Shortest(processor.Maximum);
				if (processor.Amount.X == 0.0f) row["rescale"] = false;
				break;
			case ProcessorKind::Clamp:
				row["min"] = Shortest(processor.Minimum);
				row["max"] = Shortest(processor.Maximum);
				break;
			case ProcessorKind::Threshold:
				row["press"] = Shortest(processor.Maximum);
				row["release"] = Shortest(processor.Minimum);
				break;
			case ProcessorKind::Scale:
				row["x"] = Shortest(processor.Amount.X);
				row["y"] = Shortest(processor.Amount.Y);
				row["z"] = Shortest(processor.Amount.Z);
				break;
			case ProcessorKind::Invert:
				row["x"] = processor.Amount.X != 0.0f;
				row["y"] = processor.Amount.Y != 0.0f;
				row["z"] = processor.Amount.Z != 0.0f;
				break;
			case ProcessorKind::Exponent:
				row["power"] = Shortest(processor.Amount.X);
				break;
			case ProcessorKind::Curve:
				for (const core::Vector2 &point : processor.Points)
					row["points"].push_back(Json::array({Shortest(point.X), Shortest(point.Y)}));
				break;
			default:
				break;
			}
			list.push_back(std::move(row));
		}

		Json BindingJson(const BindingDefinition &binding) {
			Json row = Json::object();
			if (!binding.Id.empty()) row["id"] = binding.Id;
			if (!binding.Scheme.empty()) row["scheme"] = binding.Scheme;
			if (binding.Shape == BindingShape::Sequence) {
				row["sequence"] = binding.Controls;
				row["stepTicks"] = binding.StepTicks;
			} else {
				const auto names = PartNamesOf(binding.Shape);
				for (size_t index = 0; index < names.size() && index < binding.Controls.size(); index++) {
					if (!binding.Controls[index].empty()) row[names[index]] = binding.Controls[index];
				}
			}
			if (binding.LatestWins) row["opposing"] = "Latest";
			if (binding.Unbounded) row["normalize"] = false;
			if (!binding.Modifiers.empty()) row["modifiers"] = binding.Modifiers;
			if (binding.Exact) row["exact"] = true;
			if (binding.WhileProcessed) row["whileProcessed"] = true;
			for (const ProcessorDefinition &processor : binding.Processors)
				WriteProcessor(row["processors"], processor);
			const InteractionDefinition &rule = binding.Interaction;
			if (rule.Kind == InteractionKind::Release) {
				row["interaction"] = Describe(rule.Kind);
			} else if (rule.Kind != InteractionKind::Press) {
				Json &interaction = row["interaction"];
				interaction["type"] = Describe(rule.Kind);
				if (rule.Ticks != 0) interaction["ticks"] = rule.Ticks;
				if (rule.Kind == InteractionKind::Repeat && rule.IntervalTicks != 0)
					interaction["interval"] = rule.IntervalTicks;
				if (rule.Kind == InteractionKind::MultiTap) interaction["count"] = rule.Count;
			}
			return row;
		}

		// Puts a later layer's touch control over an earlier one.
		void MergeTouch(TouchControlDefinition &under, const TouchControlDefinition &over) {
			if (over.Kind == TouchControlKind::Stick) under.Kind = over.Kind;
			if (!over.Action.empty()) under.Action = over.Action;
			if (!over.Label.empty()) under.Label = over.Label;
			if (!over.Icon.empty()) under.Icon = over.Icon;
			// What a layer says of every screen is so on every screen: an exception of an
			// earlier layer does not outlive it.
			const auto take = [&](auto TouchPlacement::*field) {
				if (over.Place.*field) {
					under.Place.*field = over.Place.*field;
					(under.Large.*field).reset();
					(under.Portrait.*field).reset();
				}
				if (over.Large.*field) under.Large.*field = over.Large.*field;
				if (over.Portrait.*field) under.Portrait.*field = over.Portrait.*field;
			};
			take(&TouchPlacement::Anchor);
			take(&TouchPlacement::Offset);
			take(&TouchPlacement::Size);
			take(&TouchPlacement::Area);
		}

		// Binds the action of a touch control to it, unless it has such a binding.
		void BindTouch(ActionDefinition &action, const TouchControlDefinition &control) {
			std::string path = TouchControlPath(control.Name);
			const ControlId wanted = FindControl(path);
			const bool bound = std::ranges::any_of(action.Bindings, [&](const BindingDefinition &binding) {
				return binding.Shape != BindingShape::Action &&
					   std::ranges::any_of(binding.Controls, [&](const std::string &control) {
						   return !control.empty() && FindControl(control) == wanted;
					   });
			});
			if (bound || action.Bindings.size() >= MAXIMUM_BINDINGS_PER_ACTION) return;
			BindingDefinition binding;
			binding.Scheme = "Touch";
			binding.Controls.push_back(std::move(path));
			action.Bindings.push_back(std::move(binding));
		}

		template <typename Row> const Row *FindSorted(const std::vector<Row> &rows, std::string_view name) {
			const auto found = std::ranges::lower_bound(rows, name, {}, &Row::Name);
			return found != rows.end() && found->Name == name ? &*found : nullptr;
		}
	}

	std::string_view Describe(Aggregation policy) {
		return NameOf(AGGREGATION_NAMES, policy);
	}
	std::string_view Describe(ConsumeMode mode) {
		return NameOf(CONSUME_NAMES, mode);
	}
	std::string_view Describe(ProcessorKind kind) {
		return NameOf(PROCESSOR_NAMES, kind);
	}
	std::string_view Describe(InteractionKind kind) {
		return NameOf(INTERACTION_NAMES, kind);
	}
	std::string_view Describe(BindingShape shape) {
		return NameOf(SHAPE_NAMES, shape);
	}

	std::string DisplayOf(const BindingDefinition &binding) {
		return DisplayOf(binding, [](ControlId control) { return DisplayOf(control); });
	}

	std::string
	DisplayOf(const BindingDefinition &binding, const std::function<std::string(ControlId)> &name) {
		if (binding.Shape == BindingShape::Action) return {};
		std::string parts;
		for (const std::string &path : binding.Controls) {
			const ControlId control = FindControl(path);
			if (!control.IsValid()) continue;
			// Steps follow one another, and directions stand side by side.
			if (!parts.empty()) parts += binding.Shape == BindingShape::Sequence ? ", " : " / ";
			parts += name(control);
		}
		if (parts.empty()) return {};
		std::string held;
		for (const std::string &path : binding.Modifiers) {
			if (const ControlId control = FindControl(path); control.IsValid()) held += name(control) + " + ";
		}
		return held + parts;
	}

	size_t PartCountOf(BindingShape shape) {
		return PartNamesOf(shape).size();
	}

	std::span<const std::string_view> PartNamesOf(BindingShape shape) {
		static constexpr Names<1> CONTROL{"control"};
		static constexpr Names<1> ACTION{"action"};
		switch (shape) {
		case BindingShape::Control:
			return CONTROL;
		case BindingShape::Axis:
			return AXIS_PARTS;
		case BindingShape::Composite2D:
			return PLANE_PARTS;
		case BindingShape::Composite3D:
			return SPACE_PARTS;
		case BindingShape::Action:
			return ACTION;
		default:
			return {};
		}
	}

	const ActionDefinition *MapDefinition::FindAction(std::string_view name) const {
		return FindSorted(Actions, name);
	}
	ActionDefinition *MapDefinition::FindAction(std::string_view name) {
		return const_cast<ActionDefinition *>(FindSorted(Actions, name));
	}
	const ContextDefinition *MapDefinition::FindContext(std::string_view name) const {
		return FindSorted(Contexts, name);
	}
	ContextDefinition *MapDefinition::FindContext(std::string_view name) {
		return const_cast<ContextDefinition *>(FindSorted(Contexts, name));
	}
	const ActionDefinition *MapDefinition::FindActionUnsorted(std::string_view name) const {
		const auto found = std::ranges::find(Actions, name, &ActionDefinition::Name);
		return found == Actions.end() ? nullptr : &*found;
	}

	bool IsJoinBinding(const BindingDefinition &binding) {
		if (binding.Shape != BindingShape::Control || !binding.Modifiers.empty() || binding.Controls.empty())
			return false;
		const ControlDescription *control = DescriptionOf(FindControl(binding.Controls[0]));
		return control != nullptr && control->Storage == ControlStorage::Digital &&
			   (control->Device == DeviceKind::Gamepad || control->Device == DeviceKind::Joystick);
	}

	bool NormalizeMap(MapDefinition &map, std::vector<MapIssue> &issues) {
		return Normalizer(map, issues).Run();
	}

	std::optional<MapDefinition> ParseMap(std::string_view source, std::vector<MapIssue> &issues) {
		Reporter report(issues);
		const std::optional<Json> root = ReadJson(source, report);
		if (!root) return std::nullopt;
		if (!root->is_object()) {
			report.Fail("", "must be an object");
			return std::nullopt;
		}
		MapDefinition map;
		Fields fields(*root, "", report);
		uint32_t version = 0;
		fields.Whole("version", version, 1, UINT32_MAX);
		if (version != MapDefinition::VERSION) {
			report.Fail(
				"version",
				version == 0 ? std::string("is missing")
							 : "is " + std::to_string(version) + " and this build reads " +
								   std::to_string(MapDefinition::VERSION)
			);
			return std::nullopt;
		}
		fields.Text("name", map.Name);
		const auto isRow = [&](const Json &row, const std::string &where) {
			if (!row.is_object()) report.Fail(where, "must be an object");
			return row.is_object();
		};
		const auto nameOf = [](const Json &row) {
			const auto found = row.find("name");
			return found != row.end() && found->is_string() ? found->get<std::string>() : std::string();
		};
		fields.Rows("contexts", MAXIMUM_CONTEXTS, [&](const Json &row, size_t index) {
			if (!isRow(row, Indexed("contexts", index))) return;
			ContextDefinition context;
			Fields entry(row, Named("contexts", nameOf(row), index), report);
			entry.Text("name", context.Name);
			entry.Whole("priority", context.Priority, -1000000, 1000000);
			entry.Flag("active", context.Active);
			entry.Flag("modal", context.Modal);
			entry.RefuseTheRest();
			map.Contexts.push_back(std::move(context));
		});
		fields.Rows("actions", MAXIMUM_ACTIONS, [&](const Json &row, size_t index) {
			if (isRow(row, Indexed("actions", index)))
				map.Actions.push_back(ReadAction(row, Named("actions", nameOf(row), index), report));
		});
		fields.Rows("touch", MAXIMUM_TOUCH_CONTROLS, [&](const Json &row, size_t index) {
			if (isRow(row, Indexed("touch", index)))
				map.Touch.push_back(ReadTouch(row, Named("touch", nameOf(row), index), report));
		});
		if (const Json *join = fields.Find("join")) {
			map.Join.emplace();
			if (join->is_object()) {
				Fields entry(*join, "join", report);
				uint32_t players = map.Join->Players;
				entry.Text("action", map.Join->Action);
				entry.Whole("players", players, 2, static_cast<uint32_t>(MAXIMUM_SLOTS));
				entry.Flag("firstPadWaits", map.Join->FirstPadWaits);
				entry.RefuseTheRest();
				map.Join->Players = static_cast<uint8_t>(players);
			} else {
				report.Fail("join", "must be an object");
			}
		}
		fields.RefuseTheRest();
		// The meaning is checked even when the reading failed, so an author sees
		// every issue at once, but only a clean read is returned.
		const bool sound = NormalizeMap(map, issues);
		if (report.Fatal || !sound) return std::nullopt;
		return map;
	}

	std::string WriteMap(const MapDefinition &map) {
		Json root = Json::object();
		root["version"] = MapDefinition::VERSION;
		if (!map.Name.empty()) root["name"] = map.Name;
		if (map.Join) {
			Json join = Json::object();
			join["action"] = map.Join->Action;
			join["players"] = map.Join->Players;
			if (map.Join->FirstPadWaits) join["firstPadWaits"] = true;
			root["join"] = std::move(join);
		}
		root["contexts"] = Json::array();
		for (const ContextDefinition &context : map.Contexts) {
			Json row = Json::object();
			row["name"] = context.Name;
			row["priority"] = context.Priority;
			if (context.Active) row["active"] = true;
			if (context.Modal) row["modal"] = true;
			root["contexts"].push_back(std::move(row));
		}
		root["actions"] = Json::array();
		for (const ActionDefinition &action : map.Actions) {
			Json row = Json::object();
			row["name"] = action.Name;
			row["type"] = Describe(action.Kind);
			if (action.Combine != Aggregation::Highest) row["aggregation"] = Describe(action.Combine);
			if (action.Consume != ConsumeMode::Active) row["consume"] = Describe(action.Consume);
			row["contexts"] = action.Contexts;
			if (!action.Aliases.empty()) row["aliases"] = action.Aliases;
			if (!action.DisplayName.empty()) row["displayName"] = action.DisplayName;
			if (!action.Category.empty()) row["category"] = action.Category;
			if (!action.Rebindable) row["rebindable"] = false;
			if (action.Toggleable) row["toggleable"] = true;
			row["bindings"] = Json::array();
			for (const BindingDefinition &binding : action.Bindings)
				row["bindings"].push_back(BindingJson(binding));
			root["actions"].push_back(std::move(row));
		}
		for (const TouchControlDefinition &control : map.Touch) {
			Json row = Json::object();
			row["name"] = control.Name;
			row["type"] = Describe(control.Kind);
			if (!control.Action.empty()) row["action"] = control.Action;
			if (!control.Label.empty()) row["label"] = control.Label;
			if (!control.Icon.empty()) row["icon"] = control.Icon;
			WritePlacement(row, control.Place);
			if (!control.Large.Empty()) WritePlacement(row["large"], control.Large);
			if (!control.Portrait.Empty()) WritePlacement(row["portrait"], control.Portrait);
			if (control.Hidden) row["hidden"] = true;
			root["touch"].push_back(std::move(row));
		}
		return root.dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
	}

	MapDefinition MergeMaps(std::span<const MapDefinition> layers) {
		std::map<std::string, ContextDefinition> contexts;
		std::map<std::string, ActionDefinition> actions;
		std::map<std::string, TouchControlDefinition> touch;
		MapDefinition merged;
		for (const MapDefinition &layer : layers) {
			if (!layer.Name.empty()) merged.Name = layer.Name;
			if (layer.Join) merged.Join = layer.Join;
			for (const ContextDefinition &context : layer.Contexts) {
				// The context a layer was given for naming none says nothing about
				// one an earlier layer wrote.
				if (context == ImplicitContext()) {
					contexts.try_emplace(context.Name, context);
				} else {
					contexts.insert_or_assign(context.Name, context);
				}
			}
			for (const ActionDefinition &action : layer.Actions) {
				// A later layer's action takes over whatever its aliases named.
				for (const std::string &alias : action.Aliases)
					actions.erase(alias);
				actions.insert_or_assign(action.Name, action);
			}
			for (const TouchControlDefinition &control : layer.Touch) {
				const auto [found, fresh] = touch.try_emplace(control.Name, control);
				if (fresh) continue;
				// A hidden row stays as one, because what is made here may be laid over
				// another map. It keeps nothing for a later layer that brings it back.
				if (control.Hidden || found->second.Hidden)
					found->second = control;
				else
					MergeTouch(found->second, control);
			}
		}
		for (auto &[name, control] : touch) {
			if (const auto action = actions.find(control.Action); action != actions.end() && !control.Hidden)
				BindTouch(action->second, control);
			merged.Touch.push_back(std::move(control));
		}
		for (auto &[name, context] : contexts)
			merged.Contexts.push_back(std::move(context));
		for (auto &[name, action] : actions)
			merged.Actions.push_back(std::move(action));
		return merged;
	}

	std::optional<BindingDefinition>
	ParseBinding(std::string_view source, std::string_view where, std::vector<MapIssue> &issues) {
		Reporter report(issues);
		// A bare path is the commonest thing to hand over and is not JSON.
		std::optional<BindingDefinition> binding;
		if (FindControl(source).IsValid()) {
			binding.emplace().Controls.emplace_back(source);
		} else {
			const std::optional<Json> root = ReadJson(source, report);
			if (!root) return std::nullopt;
			binding = ReadBinding(*root, std::string(where), report);
		}
		if (!binding || report.Fatal) return std::nullopt;
		if (binding->Shape == BindingShape::Action) {
			report.Fail(std::string(where), "must name controls");
			return std::nullopt;
		}
		MapDefinition empty;
		Normalizer normalizer(empty, issues);
		const size_t before = issues.size();
		normalizer.Binding(*binding, std::string(where));
		return issues.size() == before ? binding : std::nullopt;
	}

	std::string WriteBinding(const BindingDefinition &binding) {
		return BindingJson(binding).dump(-1, ' ', false, Json::error_handler_t::replace);
	}
}
