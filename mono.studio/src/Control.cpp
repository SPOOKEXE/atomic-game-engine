// The editor's own rows in the control table.
//
// **`engine::control` already answers the protocol and the worlds**, so what is
// here is only what an editor has and a server does not: a selection, an output
// panel, a notion of which scene is active, and Play. Everything else - the
// handshake, `world_list`, `instance_set` - is the shared surface, registered
// first and then added to.
//
// **`engine_info` is replaced rather than extended.** The shared one knows about
// worlds; this one also knows which game file is open and how many frames have
// been drawn, and a client should get one answer to one question rather than two
// tools that overlap. The Studio product hook owns that row.
//
// Every tool here runs on the editor thread, called from `PumpControl` in the
// frame loop, because `Universe::Enter` aborts on a foreign one.

#include "AssetImportTools.hpp"
#include "ControlAutomation.hpp"
#include "DataFactoryHost.hpp"
#include "EditorState.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <imgui.h>
#include <nlohmann/json.hpp>
#include <string>
#include <studio/Editor.hpp>
#include <vector>

namespace studio {

	using engine::control::Tool;
	using nlohmann::json;

	namespace {
		constexpr int MINIMUM_WINDOW_SIZE = 64;
		constexpr int MAXIMUM_WINDOW_SIZE = 16384;

		json WindowGeometry(SDL_Window *window) {
			int x = 0;
			int y = 0;
			int width = 0;
			int height = 0;
			(void)SDL_GetWindowPosition(window, &x, &y);
			(void)SDL_GetWindowSize(window, &width, &height);
			return json{{"x", x}, {"y", y}, {"width", width}, {"height", height}};
		}

		std::filesystem::path ScreenshotDirectory(std::string &failure) {
			std::error_code error;
			const std::filesystem::path directory =
				std::filesystem::temp_directory_path(error) / "atomic-game-engine" / "screenshots";
			if (error) {
				failure = "could not find the system temporary directory: " + error.message();
				return {};
			}

			std::filesystem::create_directories(directory, error);
			if (error) {
				failure = "could not create the screenshot directory: " + error.message();
				return {};
			}
			return directory;
		}

		json CameraPose(const engine::core::CFrame &frame) {
			return {
				{"position", {frame.Position.X, frame.Position.Y, frame.Position.Z}},
				{"rotation", {frame.QuaternionX, frame.QuaternionY, frame.QuaternionZ, frame.QuaternionW}},
			};
		}

		// Where `mcpbridge` is, spelled the way somebody would have to type it.
		//
		// **A guess that is checked.** The bridge stages beside this program -
		// `<stage>/studio/studio` and `<stage>/tools/mcpbridge` - so the path is
		// derivable, and a derived path that turns out not to exist is worse
		// than no path at all in a block somebody is about to paste into a
		// config file. When it is not there the bare name is offered instead,
		// which is right for anyone who installed the tools on their PATH.
		std::string BridgePath() {
			const std::filesystem::path staged = engine::core::Paths::Base().parent_path() / "tools" /
												 engine::core::Paths::Program("mcpbridge");

			std::error_code failed;
			if (std::filesystem::exists(staged, failed)) {
				return std::filesystem::absolute(staged, failed).string();
			}
			return engine::core::Paths::Program("mcpbridge").string();
		}

		// A path as it has to appear inside a quoted JSON or TOML string.
		//
		// **Windows is the whole reason.** A staged path there is
		// `C:\...\tools\mcpbridge.exe`, and a backslash inside a JSON string
		// starts an escape - pasted as it stands it is not valid JSON, and the
		// client reports a parse error rather than anything about this editor.
		// TOML basic strings take the same doubling, so one function covers both.
		std::string Quoted(const std::string &path) {
			std::string escaped;
			escaped.reserve(path.size());
			for (const char letter : path) {
				if (letter == '\\' || letter == '"') {
					escaped.push_back('\\');
				}
				escaped.push_back(letter);
			}
			return escaped;
		}

		// A block of text somebody is meant to copy.
		//
		// An input rather than `TextUnformatted` because the job is selecting
		// it: imgui text cannot be dragged over, and a config block that has to
		// be retyped by hand is one that gets retyped wrong. Read-only, so the
		// buffer is never written and `text` may be a temporary this frame.
		//
		// @param id    The imgui identity, and half of the copy button's.
		// @param text  What to show.
		// @param lines How tall to draw it.
		void Snippet(const char *id, std::string text, int lines) {
			const ImVec2 size(
				-FLT_MIN,
				ImGui::GetTextLineHeight() * static_cast<float>(lines) +
					ImGui::GetStyle().FramePadding.y * 2.0f
			);
			ImGui::InputTextMultiline(id, text.data(), text.size() + 1, size, ImGuiInputTextFlags_ReadOnly);

			const std::string button = std::string("Copy##") + id;
			if (ImGui::Button(button.c_str())) {
				ImGui::SetClipboardText(text.c_str());
			}
		}
	}

	bool Editor::StartControl() {
		// **The port field is seeded whether or not the server starts**, because
		// the panel's Start button has to offer something sensible in the case
		// this function returns early - an editor launched without `--control`
		// is exactly the one somebody turns the surface on from the panel.
		if (Settings.ControlPort >= 0) {
			ControlPortField = Settings.ControlPort;
		}

		if (Settings.ControlPort < 0) {
			return true;
		}

		// The shared tools first, then the editor's - so a replacement of one of
		// them is written after the thing it replaces.
		//
		// Guarded, because `ToggleControl` registers them too: the surface is
		// filled once per process and the socket is opened and closed as often
		// as somebody likes.
		if (ControlSurface.Count() == 0) {
			EnableControlFeatures();
		}

		if (!ControlServer.Start(static_cast<uint16_t>(Settings.ControlPort))) {
			Say("control: could not listen - is another program already on that port?",
				engine::core::LogLevel::Error);
			return false;
		}

		Say("control: listening on 127.0.0.1:" + std::to_string(ControlServer.Port()) + " - " +
			std::to_string(ControlSurface.Count()) + " tools");
		return true;
	}

	void Editor::PumpControl() {
		ENGINE_PROFILE("control");

		if (!ControlServer.IsRunning()) {
			return;
		}

		ControlServer.Pump([this](const std::string &line) { return ControlSurface.Answer(line); });
		if (ControlHookClient.Follow(ControlServer.IsConnected(), *Universe))
			engine::render::AskRenderHooks(Renderer, engine::core::HookConsumer::Control, {});
	}

	void Editor::RegisterControlTools(engine::control::HookRegistration &registration) {
		Editor *editor = this;

		registration.Add(
			Tool{
				"engine_info",
				"The editor's own state: which game is open, whether it has unsaved changes, how many "
				"frames have been drawn, which scene is active and what is selected.",
				[] { return json{{"type", "object"}}; },
				[editor](const json &, std::string &) {
					json worlds = json::array();
					for (const WorldId id : editor->Universe->Worlds()) {
						worlds.push_back(std::string(editor->Universe->NameOf(id).Text()));
					}

					return json{
						{"game",
						 json{
							 {"name", std::string(editor->GameName.Text())},
							 {"path", editor->GamePath.string()},
							 {"modified", editor->Modified},
						 }},
						{"editor",
						 json{
							 {"headless", editor->Settings.Headless},
							 {"framesDrawn", editor->FramesDrawn},
							 {"activeWorld", std::string(editor->Universe->NameOf(editor->Active).Text())},
							 {"selection", editor->Selection.size()},
						 }},
						{"universe",
						 json{{"worlds", std::move(worlds)}, {"count", editor->Universe->Count()}}},
						{"control",
						 json{
							 {"port", editor->ControlServer.Port()},
							 {"served", editor->ControlServer.Served()},
						 }},
					};
				},
			}
		);

		registration.Add(
			Tool{
				"viewport_behavior_diagnostics",
				"One completed focused viewport's virtual behavior pose and bounded culling, LOD, light, "
				"particle, and portal evidence. This is a read-only product diagnostic for capture gates.",
				[] { return json{{"type", "object"}, {"additionalProperties", false}}; },
				[editor](const json &, std::string &) {
					// The scene texture and this result publish at the same fence. The UI's
					// ViewportResults mirror is refreshed only while its panel is drawn, so
					// it can still describe a cached redraw after an MCP screenshot request.
					// Match the View menu's focused panel so this read-only tool reports the
					// same lock state the user just changed.
					const size_t viewport = editor->FocusedViewport;
					const ViewportState *diagnosticViewport = editor->ExtraAt(viewport);
					const ViewportDiagnostics &diagnostics = diagnosticViewport != nullptr
																 ? diagnosticViewport->Diagnostics
																 : editor->MainViewportDiagnostics;
					engine::core::CFrame inspection =
						diagnosticViewport != nullptr ? diagnosticViewport->Frame : editor->CameraFrame;
					if (viewport < editor->Overlays.size() && editor->Overlays[viewport].Presented &&
						editor->Overlays[viewport].PresentedWorld == editor->ViewportWorld(viewport)) {
						inspection = editor->Overlays[viewport].PresentedFrame;
					}
					const engine::render::FrameResult frame = editor->Renderer.SceneFrameResult(viewport);
					const engine::core::CFrame behaviour = diagnostics.EffectiveFrustum(inspection);

					return json{
						{"completed", frame.Submitted},
						{"viewport", viewport},
						{"frustum_locked", diagnostics.FrustumLocked},
						{"inspection_pose", CameraPose(inspection)},
						{"behavior_pose", CameraPose(behaviour)},
						{"culling",
						 json{
							 {"visible_draw_calls", frame.DrawCalls},
							 {"frustum_rejected", frame.Culled},
							 {"submitted_draw_calls", frame.DrawCalls},
							 {"submitted_triangles", frame.Triangles}
						 }},
						{"lod",
						 json{
							 {"enabled", editor->Prefs.EnableLODCulling},
							 {"submitted_triangles", frame.Triangles}
						 }},
						{"lighting", json{{"selected_lights", editor->Lights.size()}}},
						{"particles",
						 json{
							 {"batches", editor->DrawnParticles ? editor->DrawnParticles->Batches.size() : 0},
							 {"blocks", editor->DrawnParticles ? editor->DrawnParticles->BlockCount : 0},
							 {"layout_revision",
							  editor->DrawnParticles ? editor->DrawnParticles->LayoutRevision : 0}
						 }},
						{"surface_budget_exceeded", frame.SurfaceBudgetExceeded},
						{"wormholes", json{{"drawn", editor->Renderer.ViewPassActivity(viewport).Wormholes}}},
					};
				},
			}
		);

		registration.Add(
			Tool{
				"world_run",
				"Starts or stops one scene. `play` runs both halves in this process, `server` runs only "
				"Script instances, and `edit` stops it and restores the snapshot taken when it started - "
				"which is what makes running a scene non-destructive. Stopping rebuilds the scene "
				"from that snapshot, so instance ids and the store identity change: call world_tree again.",
				[] {
					return json{
						{"type", "object"},
						{"properties",
						 json{
							 {"world",
							  json{
								  {"type", "string"},
								  {"description", "Which scene. Defaults to the active one."}
							  }},
							 {"mode",
							  json{{"type", "string"}, {"enum", json::array({"edit", "server", "play"})}}},
						 }},
						{"required", json::array({"mode"})},
					};
				},
				[editor](const json &arguments, std::string &failure) -> json {
					const WorldId world = editor->ControlWorld(arguments, failure);
					if (!failure.empty()) {
						return nullptr;
					}

					const std::string mode = arguments.value("mode", std::string("edit"));
					RunMode wanted = RunMode::Edit;
					if (mode == "play") {
						wanted = RunMode::Play;
					} else if (mode == "server") {
						wanted = RunMode::Server;
					} else if (mode != "edit") {
						failure = "mode must be edit, server or play";
						return nullptr;
					}

					editor->SetRunMode(world, wanted);
					return json{
						{"world", std::string(editor->Universe->NameOf(world).Text())},
						{"mode", Describe(editor->ModeOf(world))},
					};
				},
			}
		);

		for (Tool &tool : AssetImportTools(State->Imports, Content))
			registration.Add(std::move(tool));

		registration.Add(
			Tool{
				"selection_get",
				"What is selected in the editor right now.",
				[] { return json{{"type", "object"}}; },
				[editor](const json &, std::string &) {
					json ids = json::array();
					for (const Entity instance : editor->Selection) {
						ids.push_back(instance.Id);
					}
					return json{
						{"world", std::string(editor->Universe->NameOf(editor->SelectionWorld).Text())},
						{"instances", std::move(ids)},
					};
				},
			}
		);

		registration.Add(
			Tool{
				"select",
				"Selects instances in a scene, replacing whatever was selected.",
				[] {
					return json{
						{"type", "object"},
						{"properties",
						 json{
							 {"world", json{{"type", "string"}}},
							 {"ids", json{{"type", "array"}, {"items", json{{"type", "integer"}}}}},
						 }},
					};
				},
				[editor](const json &arguments, std::string &failure) -> json {
					const WorldId world = editor->ControlWorld(arguments, failure);
					if (!failure.empty()) {
						return nullptr;
					}

					editor->ClearSelection();
					if (arguments.contains("ids") && arguments["ids"].is_array()) {
						for (const json &id : arguments["ids"]) {
							editor->Select(world, Entity(id.get<uint64_t>()), true);
						}
					}

					json ids = json::array();
					for (const Entity instance : editor->Selection) {
						ids.push_back(instance.Id);
					}
					return json{{"instances", std::move(ids)}};
				},
			}
		);

		registration.Add(
			Tool{
				"log_tail",
				"The tail of the output panel: the engine log and everything scripts have printed.",
				[] {
					return json{
						{"type", "object"},
						{"properties",
						 json{
							 {"lines",
							  json{{"type", "integer"}, {"description", "From the end. Default 50."}}}
						 }},
					};
				},
				[editor](const json &arguments, std::string &) {
					const auto wanted = static_cast<size_t>(std::max(1, arguments.value("lines", 50)));
					const size_t from = editor->Output.size() > wanted ? editor->Output.size() - wanted : 0;

					json lines = json::array();
					for (size_t index = from; index < editor->Output.size(); index++) {
						lines.push_back(
							json{
								{"text", editor->Output[index].Text},
								{"level", static_cast<int>(editor->Output[index].Level)},
							}
						);
					}
					return json{{"lines", std::move(lines)}, {"total", editor->Output.size()}};
				},
			}
		);

		registration.Add(
			Tool{
				"list_command_palette",
				"Lists Studio command-palette entries: every operator, panel, plugin widget and view toggle, "
				"with stable ids, "
				"shortcuts, availability and refusal reasons.",
				[] {
					return json{
						{"type", "object"},
						{"properties",
						 json{
							 {"query",
							  json{
								  {"type", "string"},
								  {"description", "Optional fuzzy filter, ranked exactly like the palette."}
							  }}
						 }},
					};
				},
				[editor](const json &arguments, std::string &failure) -> json {
					if (arguments.contains("query") && !arguments["query"].is_string()) {
						failure = "query must be a string";
						return nullptr;
					}

					const std::string query = arguments.value("query", std::string());
					json commands = json::array();
					const std::vector<EditorCommand> palette = editor->PaletteCommands();
					for (const CommandMatch &match : RankCommands(palette, query, editor->PaletteRecent)) {
						const EditorCommand &command = palette[match.Index];
						const Keybind *binding = Keybinds::Find(command.Id);
						const Availability state = CommandAvailability(command, editor->Operators);
						json entry{
							{"id", command.Id},
							{"name", CommandLabel(command)},
							{"description", command.Description},
							{"shortcut", binding != nullptr ? binding->Keys.Text() : std::string()},
							{"ready", state.Ready},
							{"reason", state.Reason},
						};
						if (IsToggle(command)) {
							entry["checked"] = IsChecked(command);
						}
						commands.push_back(std::move(entry));
					}
					return json{{"commands", std::move(commands)}, {"query", query}};
				},
			}
		);

		registration.Add(
			Tool{
				"run_palette_command",
				"Runs one Studio command-palette entry by the stable id returned by list_command_palette. "
				"The same live availability poll used by menus and the palette can refuse it.",
				[] {
					return json{
						{"type", "object"},
						{"properties", json{{"id", json{{"type", "string"}}}}},
						{"required", json::array({"id"})},
					};
				},
				[editor](const json &arguments, std::string &failure) -> json {
					if (!arguments.contains("id") || !arguments["id"].is_string()) {
						failure = "id must be a string";
						return nullptr;
					}

					const std::string id = arguments["id"].get<std::string>();
					const std::vector<EditorCommand> palette = editor->PaletteCommands();
					const auto found =
						std::find_if(palette.begin(), palette.end(), [&](const EditorCommand &command) {
							return command.Id == id;
						});
					if (found == palette.end()) {
						failure = "no palette command has id '" + id + "'";
						return nullptr;
					}
					const Availability state = CommandAvailability(*found, editor->Operators);
					if (!state.Ready) {
						failure = state.Reason;
						return nullptr;
					}
					if (!studio::RunCommand(*found, editor->Operators)) {
						failure = "palette command became unavailable before it ran";
						return nullptr;
					}
					RememberCommand(editor->PaletteRecent, id);
					return json{{"ran", true}, {"id", id}, {"name", CommandLabel(*found)}};
				},
			}
		);

		registration.Add(
			Tool{
				"screenshot",
				"Queues BMP screenshots under the system temporary directory. `scene` captures visible "
				"scene views separately, `studio` captures the complete Studio window, and `all` does both. "
				"A whole window is large to view: crop to the panel or region in question and save that as "
				"PNG, and view each image once.",
				[] {
					return json{
						{"type", "object"},
						{"properties",
						 json{
							 {"target",
							  json{
								  {"type", "string"},
								  {"enum", json::array({"scene", "studio", "all"})},
								  {"description", "What to capture. Defaults to all."},
							  }},
							 {"scene",
							  json{
								  {"type", "string"},
								  {"description", "An exact visible scene name to capture."},
							  }},
						 }},
					};
				},
				[editor](const json &arguments, std::string &failure) -> json {
					if (!editor->ControlScreenshots.empty() || editor->ControlScreenshotIssued ||
						engine::render::CapturePending(editor->Renderer)) {
						failure = "a screenshot batch is already in progress";
						return nullptr;
					}

					automation::ScreenshotTarget target;
					const std::string targetName = arguments.value("target", std::string("all"));
					if (!automation::ParseScreenshotTarget(targetName, target)) {
						failure = "target must be scene, studio or all";
						return nullptr;
					}

					if ((target == automation::ScreenshotTarget::Studio ||
						 target == automation::ScreenshotTarget::All) &&
						editor->Window == nullptr) {
						failure = "Studio has no window in headless mode; use target scene";
						return nullptr;
					}

					std::vector<automation::VisibleScene> visible;
					if (editor->ShowViewport && editor->WorldTarget.IsValid()) {
						const WorldId world = editor->ViewportWorld(0);
						if (world.IsValid()) {
							visible.push_back(
								automation::VisibleScene{
									std::string(editor->Universe->NameOf(world).Text()),
									0,
								}
							);
						}
					}
					for (size_t index = 0; index < editor->Extras.size(); index++) {
						const Editor::ViewportState &viewport = editor->Extras[index];
						if (!viewport.Open || !viewport.Target.IsValid()) {
							continue;
						}
						const WorldId world = editor->ViewportWorld(index + 1);
						if (world.IsValid()) {
							visible.push_back(
								automation::VisibleScene{
									std::string(editor->Universe->NameOf(world).Text()),
									index + 1,
								}
							);
						}
					}

					const std::filesystem::path directory = ScreenshotDirectory(failure);
					if (!failure.empty()) {
						return nullptr;
					}
					const std::string scene = arguments.value("scene", std::string());
					const std::vector<automation::ScreenshotTask> tasks =
						automation::PlanScreenshots(directory, target, visible, scene, failure);
					if (!failure.empty()) {
						return nullptr;
					}

					json captures = json::array();
					for (const automation::ScreenshotTask &task : tasks) {
						editor->ControlScreenshots.push_back(
							Editor::ControlScreenshot{task.Path, task.Slot, task.Studio}
						);
						json capture{
							{"kind", task.Studio ? "studio" : "scene"}, {"path", task.Path.string()}
						};
						if (!task.Studio) {
							capture["scene"] = task.Scene;
						}
						captures.push_back(std::move(capture));
					}

					return json{
						{"queued", true},
						{"directory", directory.string()},
						{"captures", std::move(captures)},
					};
				},
			}
		);

		registration.Add(
			Tool{
				"bake_light_probes",
				"Bakes the light of the LightProbeVolumes of an edited world, a little each frame while a "
				"viewport shows that world. `start` asks for all of them, `status` tells how far they are "
				"and `cancel` stops. A finished volume names its picture in Baked, as one undo step.",
				[] {
					return json{
						{"type", "object"},
						{"additionalProperties", false},
						{"properties",
						 json{
							 {"action", json{{"type", "string"}, {"enum", {"start", "status", "cancel"}}}},
							 {"world",
							  json{
								  {"type", "string"},
								  {"description", "A world's name; default the active one."}
							  }},
						 }},
					};
				},
				[editor](const json &arguments, std::string &failure) -> json {
					LightProbeBaking &baking = editor->State->LightProbes;
					const std::string action = arguments.value("action", "status");
					WorldId world = editor->Active;
					if (arguments.contains("world")) {
						const engine::core::Name name(arguments["world"].get<std::string>());
						world = {};
						for (const WorldId id : editor->Universe->Worlds())
							if (editor->Universe->NameOf(id) == name) world = id;
					}
					if (!world.IsValid() || editor->Universe->IsRemote(world)) {
						failure = "no such world here";
						return nullptr;
					}
					if (action == "cancel") baking.Cancel();
					if (action == "start") {
						if (editor->IsRunning(world)) {
							failure = "stop the world first: a bake is of the world as it is edited";
							return nullptr;
						}
						size_t volumes = 0;
						editor->Universe->Enter(world, [&](engine::ecs::Store &store) {
							volumes = baking.AskAll(world, store);
						});
						if (volumes == 0) {
							failure = "the world has no LightProbeVolume";
							return nullptr;
						}
					}
					return json{
						{"waiting", baking.Queue.size()},
						{"progress", baking.Progress()},
						{"finished", baking.Finished},
						{"failed", baking.Failed},
						{"status", baking.Status},
					};
				},
			}
		);

		registration.Add(
			Tool{
				"open_window",
				"Shows, restores and raises the Studio window, then reports its client geometry.",
				[] { return json{{"type", "object"}}; },
				[editor](const json &, std::string &failure) -> json {
					if (editor->Window == nullptr) {
						failure = "Studio has no window in headless mode";
						return nullptr;
					}
					if (!SDL_ShowWindow(editor->Window)) {
						failure = std::string("could not show Studio: ") + SDL_GetError();
						return nullptr;
					}
					const SDL_WindowFlags flags = SDL_GetWindowFlags(editor->Window);
					if ((flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED)) != 0 &&
						!SDL_RestoreWindow(editor->Window)) {
						failure = std::string("could not restore Studio: ") + SDL_GetError();
						return nullptr;
					}
					if (!SDL_RaiseWindow(editor->Window)) {
						failure = std::string("could not raise Studio: ") + SDL_GetError();
						return nullptr;
					}
					(void)SDL_SyncWindow(editor->Window);
					return json{{"open", true}, {"geometry", WindowGeometry(editor->Window)}};
				},
			}
		);

		registration.Add(
			Tool{
				"set_window_geometry",
				"Sets the Studio client window position and size, then reports the geometry accepted by the "
				"window system.",
				[] {
					return json{
						{"type", "object"},
						{"properties",
						 json{
							 {"x", json{{"type", "integer"}}},
							 {"y", json{{"type", "integer"}}},
							 {"width", json{{"type", "integer"}}},
							 {"height", json{{"type", "integer"}}},
						 }},
						{"required", json::array({"x", "y", "width", "height"})},
					};
				},
				[editor](const json &arguments, std::string &failure) -> json {
					if (editor->Window == nullptr) {
						failure = "Studio has no window in headless mode";
						return nullptr;
					}
					for (const char *field : {"x", "y", "width", "height"}) {
						if (!arguments.contains(field) || !arguments[field].is_number_integer()) {
							failure = std::string(field) + " must be an integer";
							return nullptr;
						}
					}

					const int x = arguments["x"].get<int>();
					const int y = arguments["y"].get<int>();
					const int width = arguments["width"].get<int>();
					const int height = arguments["height"].get<int>();
					if (width < MINIMUM_WINDOW_SIZE || width > MAXIMUM_WINDOW_SIZE ||
						height < MINIMUM_WINDOW_SIZE || height > MAXIMUM_WINDOW_SIZE) {
						failure = "width and height must be between 64 and 16384";
						return nullptr;
					}

					const SDL_WindowFlags flags = SDL_GetWindowFlags(editor->Window);
					if ((flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED)) != 0 &&
						!SDL_RestoreWindow(editor->Window)) {
						failure = std::string("could not restore Studio: ") + SDL_GetError();
						return nullptr;
					}
					if (!SDL_SetWindowSize(editor->Window, width, height)) {
						failure = std::string("could not resize Studio: ") + SDL_GetError();
						return nullptr;
					}
					if (!SDL_SetWindowPosition(editor->Window, x, y)) {
						failure = std::string("could not move Studio: ") + SDL_GetError();
						return nullptr;
					}
					if (!SDL_SyncWindow(editor->Window)) {
						failure = std::string("could not synchronize Studio geometry: ") + SDL_GetError();
						return nullptr;
					}
					return json{{"geometry", WindowGeometry(editor->Window)}};
				},
			}
		);

		// The device emulator, for an agent that wants to look at a game as a
		// phone or a console sees it. Every field is optional: with none it only
		// reports, so a caller can read the presets before choosing one.
		registration.Add(
			Tool{
				"device_emulation",
				"Read or set the device one viewport emulates: a phone, tablet, console, PC or VR headset "
				"preset, its orientation, native resolution, guides and the input kinds a played world "
				"is told it has. Answers the panel's state, its emulated canvas and every preset id.",
				[] {
					const json bit =
						json{{"type", "string"}, {"enum", {"keyboard", "mouse", "touch", "gamepad", "vr"}}};
					return json{
						{"type", "object"},
						{"additionalProperties", false},
						{"properties",
						 json{
							 {"viewport",
							  json{
								  {"type", "integer"},
								  {"minimum", 0},
								  {"description", "Panel index; default the focused one."}
							  }},
							 {"device",
							  json{
								  {"type", "string"},
								  {"description", "A preset id; `panel` emulates nothing."}
							  }},
							 {"landscape", json{{"type", "boolean"}}},
							 {"native",
							  json{{"type", "boolean"}, {"description", "Render at the device's pixels."}}},
							 {"guides", json{{"type", "boolean"}}},
							 {"stereo",
							  json{{"type", "boolean"}, {"description", "Draw a headset's two eyes."}}},
							 {"inputs",
							  json{
								  {"type", "array"},
								  {"items", bit},
								  {"description", "Replaces the preset's input kinds."}
							  }},
						 }},
					};
				},
				[editor](const json &arguments, std::string &failure) -> json {
					using engine::scene::DeviceInput;
					static constexpr std::pair<const char *, DeviceInput> NAMES[] = {
						{"keyboard", DeviceInput::Keyboard},
						{"mouse", DeviceInput::Mouse},
						{"touch", DeviceInput::Touch},
						{"gamepad", DeviceInput::Gamepad},
						{"vr", DeviceInput::Headset},
					};

					const size_t index = arguments.contains("viewport")
											 ? arguments["viewport"].get<size_t>()
											 : (editor->FocusedIsViewport ? editor->FocusedViewport : 0);
					if (index > editor->Extras.size()) {
						failure = "no viewport " + std::to_string(index);
						return nullptr;
					}
					DeviceEmulation &device = editor->PanelPreview(index).Device;

					if (arguments.contains("device")) {
						const auto preset = FindDevicePreset(arguments["device"].get<std::string>());
						if (!preset.has_value()) {
							failure = "no device preset '" + arguments["device"].get<std::string>() + "'";
							return nullptr;
						}
						device.Select(*preset);
					}
					if (arguments.contains("landscape")) device.Rotated = arguments["landscape"].get<bool>();
					if (arguments.contains("native"))
						device.NativeResolution = arguments["native"].get<bool>();
					if (arguments.contains("guides")) device.ShowGuides = arguments["guides"].get<bool>();
					if (arguments.contains("stereo")) device.Stereo = arguments["stereo"].get<bool>();
					if (arguments.contains("inputs")) {
						uint8_t inputs = 0;
						for (const json &name : arguments["inputs"]) {
							for (const auto &[label, input] : NAMES) {
								if (name == label) inputs |= static_cast<uint8_t>(input);
							}
						}
						device.Inputs = inputs;
					}

					const DevicePreset &selected = device.Selected();
					const EmulatedDisplay display = ResolveEmulatedDisplay(device, 1.0f, 1.0f);
					json inputs = json::array();
					for (const auto &[label, input] : NAMES) {
						if (device.Active() && device.Offers(input)) inputs.push_back(label);
					}
					json presets = json::array();
					for (const DevicePreset &preset : DevicePresets()) {
						presets.push_back(
							json{
								{"id", std::string(preset.Id)},
								{"name", std::string(preset.Name)},
								{"family", std::string(DeviceFamilyName(preset.Family))},
							}
						);
					}
					const engine::gui::DisplayInsets &safe = display.Screen.SafeArea;
					return json{
						{"viewport", index},
						{"device", std::string(selected.Id)},
						{"name", std::string(selected.Name)},
						{"family", std::string(DeviceFamilyName(selected.Family))},
						{"landscape", device.Rotated},
						{"native", device.NativeResolution},
						{"guides", device.ShowGuides},
						{"stereo", device.StereoActive()},
						{"inputs", std::move(inputs)},
						{"canvas",
						 device.Active()
							 ? json{{"width", display.Screen.Width},
									{"height", display.Screen.Height},
									{"pixelRatio", display.Screen.DevicePixelRatio},
									{"safeArea", {safe.Left, safe.Top, safe.Right, safe.Bottom}}}
							 : json(nullptr)},
						{"presets", std::move(presets)},
					};
				},
			}
		);
	}

	void Editor::PrepareControlScreenshot() {
		if (ControlScreenshotIssued || ControlScreenshots.empty() ||
			engine::render::CapturePending(Renderer)) {
			return;
		}

		const ControlScreenshot &screenshot = ControlScreenshots.front();
		if (screenshot.Studio) {
			engine::render::RequestWindowCapture(Renderer, screenshot.Path);
		} else {
			engine::render::RequestSceneCapture(Renderer, screenshot.Path, screenshot.Slot);
		}
		ControlScreenshotIssued = true;
	}

	void Editor::FinishControlAutomationFrame() {
		const uint32_t window = Window == nullptr ? 0 : SDL_GetWindowID(Window);
		if (ControlScreenshotIssued && !engine::render::CapturePending(Renderer)) {
			ControlScreenshots.pop_front();
			ControlScreenshotIssued = false;
		}

		if (PendingControlClick.has_value()) {
			ControlClick &click = *PendingControlClick;
			int mouseButton = -1;
			if (click.Button == SDL_BUTTON_LEFT) mouseButton = 0;
			if (click.Button == SDL_BUTTON_RIGHT) mouseButton = 1;
			if (click.Button == SDL_BUTTON_MIDDLE) mouseButton = 2;
			if (mouseButton >= 0) {
				const ImGuiIO &io = ImGui::GetIO();
				float targetX = click.X;
				float targetY = click.Y;
				if ((io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0 && Window != nullptr) {
					int windowX = 0;
					int windowY = 0;
					(void)SDL_GetWindowPosition(Window, &windowX, &windowY);
					targetX += static_cast<float>(windowX);
					targetY += static_cast<float>(windowY);
				}
				const bool pointerAtTarget =
					io.MousePos.x == std::floor(targetX) && io.MousePos.y == std::floor(targetY);

				const auto queueMotion = [&] {
					SDL_Event motion{};
					motion.type = SDL_EVENT_MOUSE_MOTION;
					motion.motion.timestamp = SDL_GetTicksNS();
					motion.motion.windowID = window;
					motion.motion.x = click.X;
					motion.motion.y = click.Y;
					if (!SDL_PushEvent(&motion)) {
						Say(std::string("control: could not queue emulated click motion: ") + SDL_GetError(),
							engine::core::LogLevel::Error);
						return false;
					}
					Interface.QueueAutomationEvent(motion);
					return true;
				};
				const auto queuePointerButton = [&](bool down) {
					SDL_Event motion{};
					motion.type = SDL_EVENT_MOUSE_MOTION;
					motion.motion.timestamp = SDL_GetTicksNS();
					motion.motion.windowID = window;
					motion.motion.x = click.X;
					motion.motion.y = click.Y;
					SDL_Event button{};
					button.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
					button.button.timestamp = SDL_GetTicksNS();
					button.button.windowID = window;
					button.button.button = click.Button;
					button.button.down = down;
					button.button.clicks = 1;
					button.button.x = click.X;
					button.button.y = click.Y;
					if (!SDL_PushEvent(&motion) || !SDL_PushEvent(&button)) {
						Say(std::string("control: could not queue emulated click ") +
								(down ? "press: " : "release: ") + SDL_GetError(),
							engine::core::LogLevel::Error);
						return false;
					}
					Interface.QueueAutomationEvent(motion);
					Interface.QueueAutomationEvent(button);
					return true;
				};

				switch (click.Current) {
				case ControlClick::Phase::Hover:
					if (!pointerAtTarget) {
						(void)queueMotion();
					} else if (!io.MouseDown[mouseButton] && queuePointerButton(true)) {
						click.Current = ControlClick::Phase::Down;
						click.DownProcessed = false;
					}
					break;
				case ControlClick::Phase::Down:
					if (click.DownProcessed && pointerAtTarget && io.MouseDown[mouseButton] &&
						queuePointerButton(false)) {
						click.Current = ControlClick::Phase::Release;
					} else if (!pointerAtTarget) {
						(void)queueMotion();
					}
					break;
				case ControlClick::Phase::Release:
					if (pointerAtTarget && !io.MouseDown[mouseButton]) {
						PendingControlClick.reset();
					} else if (!pointerAtTarget) {
						(void)queueMotion();
					}
					break;
				}
			}
		}

		if (PendingControlKey.has_value() && PendingControlKey->DownProcessed) {
			SDL_Event release{};
			release.type = SDL_EVENT_KEY_UP;
			release.key.timestamp = SDL_GetTicksNS();
			release.key.windowID = window;
			release.key.scancode = static_cast<SDL_Scancode>(PendingControlKey->Scancode);
			release.key.key = static_cast<SDL_Keycode>(PendingControlKey->Key);
			// Modifiers are released with the key so a shortcut cannot leave ImGui
			// believing control, shift, alt or gui is still held.
			release.key.mod = SDL_KMOD_NONE;
			release.key.down = false;
			release.key.repeat = false;
			if (!SDL_PushEvent(&release)) {
				Say(std::string("control: could not release emulated key: ") + SDL_GetError(),
					engine::core::LogLevel::Error);
			} else {
				PendingControlKey.reset();
			}
		}

		if (PendingControlText.has_value() && PendingControlText->Processed) {
			PendingControlText.reset();
		}
	}

	WorldId Editor::ControlWorld(const json &arguments, std::string &failure) {
		// **No `world` means the active one**, which is the same default the
		// menus have: an author pressing Play with nothing chosen runs what they
		// are looking at. The shared surface defaults to the *first* world
		// instead, because a server has no notion of active.
		if (!arguments.contains("world") || !arguments["world"].is_string()) {
			return Active;
		}

		const std::string wanted = arguments["world"].get<std::string>();
		const WorldId found = Universe->Find(engine::core::Name(wanted.c_str()));
		if (!found.IsValid()) {
			failure = "no world called '" + wanted + "' - call world_list";
		}
		return found;
	}

	void Editor::ToggleControl() {
		if (ControlServer.IsRunning()) {
			ControlServer.Stop();
			if (ControlHookClient.Follow(false, *Universe))
				engine::render::AskRenderHooks(Renderer, engine::core::HookConsumer::Control, {});
			Say("control: stopped listening");
			return;
		}

		// **The tools are registered once, not once per start.** `Surface::Add`
		// replaces by name, so a second registration would be harmless and a
		// second feature pass would still be work nobody asked for, and
		// the count in the log line would go on saying the same number while
		// doing it twice.
		if (ControlSurface.Count() == 0) {
			EnableControlFeatures();
		}

		if (!ControlServer.Start(static_cast<uint16_t>(std::max(0, ControlPortField)))) {
			Say("control: could not listen on port " + std::to_string(ControlPortField) +
					" - is another program already there?",
				engine::core::LogLevel::Error);
			return;
		}

		// Read back rather than echoed: a zero asks the operating system to
		// pick, and the number somebody needs is the one it picked.
		ControlPortField = ControlServer.Port();
		Say("control: listening on 127.0.0.1:" + std::to_string(ControlServer.Port()) + " - " +
			std::to_string(ControlSurface.Count()) + " tools");
	}

	void Editor::DrawControl() {
		if (!ShowControl) {
			return;
		}

		if (!ImGui::Begin("Control (MCP)", &ShowControl)) {
			ImGui::End();
			return;
		}

		const bool running = ControlServer.IsRunning();

		// **The state before the button**, because the question that brings
		// somebody here is "is it on", and a button whose label is the *action*
		// answers the opposite question at a glance.
		ImGui::TextUnformatted("Status");
		ImGui::Separator();

		if (running) {
			ImGui::TextColored(ImVec4(0.4f, 0.8f, 0.4f, 1.0f), "listening");
			ImGui::SameLine();
			ImGui::Text("on 127.0.0.1:%u", ControlServer.Port());

			ImGui::Text("client: %s", ControlServer.IsConnected() ? "connected" : "none attached");
			ImGui::Text("requests answered: %zu", ControlServer.Served());
		} else {
			ImGui::TextDisabled("not listening");
		}

		ImGui::Spacing();

		// The port is only editable while the socket is closed. Changing it
		// under a live listener would show a number that is not the one bound,
		// which is the one fact this panel exists to be right about.
		ImGui::BeginDisabled(running);
		ImGui::SetNextItemWidth(120.0f);
		ImGui::InputInt("Port", &ControlPortField);
		if (ControlPortField < 0) {
			ControlPortField = 0;
		}
		if (ControlPortField > 65535) {
			ControlPortField = 65535;
		}
		ImGui::EndDisabled();

		ImGui::SameLine();
		ImGui::TextDisabled("(?)");
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
				"Zero asks the operating system to pick one.\n"
				"Loopback only - nothing off this machine can reach it."
			);
		}

		if (ImGui::Button(running ? "Stop" : "Start", ImVec2(120.0f, 0.0f))) {
			ToggleControl();
		}

		ImGui::Spacing();
		ImGui::Spacing();

		// **How to attach, in the window that knows the port.** The two facts a
		// config file needs are where the bridge is and which port it should
		// dial, and both are known here and nowhere in the documentation - a
		// page cannot say what port this editor bound when it was given zero.
		//
		// The port shown is the bound one while it is listening, and the field's
		// otherwise, so a block copied before pressing Start still says what
		// Start will open.
		ImGui::SeparatorText("Attach a model");

		const unsigned short port =
			running ? ControlServer.Port() : static_cast<unsigned short>(std::max(0, ControlPortField));
		const std::string bridge = BridgePath();

		ImGui::TextWrapped(
			"A model speaks stdio and this is a socket, so mcpbridge sits between them. "
			"It is started by the model's client, not from here."
		);

		if (port == 0) {
			// Zero is "the operating system picks", and it has not picked yet.
			// Writing 0 into somebody's config file would be a port that is
			// never listened on.
			ImGui::TextDisabled("Start the server to see the port it was given.");
		} else if (ImGui::BeginTabBar("##attach")) {
			if (ImGui::BeginTabItem("Claude")) {
				ImGui::TextWrapped("Once, from anywhere:");
				Snippet(
					"##claude-cli",
					"claude mcp add atomic-studio -- \"" + bridge + "\" --port " + std::to_string(port),
					1
				);

				ImGui::Spacing();
				ImGui::TextWrapped("Or per project, as .mcp.json beside the game file:");
				Snippet(
					"##claude-json",
					"{\n"
					"  \"mcpServers\": {\n"
					"    \"atomic-studio\": {\n"
					"      \"type\": \"stdio\",\n"
					"      \"command\": \"" +
						Quoted(bridge) +
						"\",\n"
						"      \"args\": [\"--port\", \"" +
						std::to_string(port) +
						"\"]\n"
						"    }\n"
						"  }\n"
						"}",
					10
				);
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Codex")) {
				ImGui::TextWrapped("In ~/.codex/config.toml:");
				Snippet(
					"##codex-toml",
					"[mcp_servers.atomic-studio]\n"
					"command = \"" +
						Quoted(bridge) +
						"\"\n"
						"args = [\"--port\", \"" +
						std::to_string(port) + "\"]",
					3
				);
				ImGui::EndTabItem();
			}

			// **For handing to a model rather than to a config file.** Somebody
			// whose client has no config they can reach still has a model in
			// front of them, and that model can run the command itself if it is
			// told what the thing is and where.
			if (ImGui::BeginTabItem("Prompt")) {
				ImGui::TextWrapped("Paste this to a model that can edit your MCP config:");
				Snippet(
					"##prompt",
					"The Atomic editor is running with a Model Context Protocol server on\n"
					"127.0.0.1:" +
						std::to_string(port) +
						". Add it to my MCP configuration as \"atomic-studio\": it is a\n"
						"stdio server, the command is \"" +
						bridge +
						"\" and its\n"
						"arguments are --port " +
						std::to_string(port) +
						". Do not start the editor yourself; it is\n"
						"already open, and the bridge exits when it cannot reach one. Once it is\n"
						"attached, call tools/list - it offers " +
						std::to_string(ControlSurface.Count()) +
						" tools for reading and editing\n"
						"the open worlds.",
					8
				);
				ImGui::EndTabItem();
			}

			ImGui::EndTabBar();
		}

		ImGui::Spacing();
		ImGui::Spacing();

		// **The table this program actually declares, read from the registry.**
		// A hand-kept list here would be the duplicate `control/Surface.hpp`
		// exists to prevent, and a panel claiming a tool that is not registered
		// is worse than no panel - it is the one place somebody would check
		// before concluding their client was at fault.
		ImGui::Text("Tools (%zu)", ControlSurface.Count());
		ImGui::Separator();

		if (ControlSurface.Count() == 0) {
			ImGui::TextDisabled("nothing registered yet - start the server");
			ImGui::End();
			return;
		}

		if (ImGui::BeginTable(
				"control-tools", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0.0f, 0.0f)
			)) {
			ImGui::TableSetupColumn("Tool", ImGuiTableColumnFlags_WidthFixed, 160.0f);
			ImGui::TableSetupColumn("What it does", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();

			for (const engine::control::Tool &tool : ControlSurface.Registered()) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(tool.Name.c_str());

				ImGui::TableNextColumn();

				// Wrapped rather than truncated: these descriptions are the only
				// documentation a client gets, so the panel showing them is the
				// place to read one in full.
				ImGui::TextWrapped("%s", tool.Description.c_str());
			}
			ImGui::EndTable();
		}

		ImGui::End();
	}
}
