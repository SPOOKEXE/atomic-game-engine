#include "AccessibilityRouting.hpp"
#include "ControlHooks.hpp"
#include "DataCaptureDriver.hpp"
#include "DataFactoryPausedPresentation.hpp"
#include "DisplayedSceneView.hpp"
#include "FrameObservation.hpp"
#include "NamedCaptureView.hpp"
#include "PlayKey.hpp"
#include "PortalReadiness.hpp"
#include "PresentationFrameMetadata.hpp"
#include "PresentationPacing.hpp"
#include "RouteEndpoint.hpp"
#include "WorldSystems.hpp"

#include <engine/assets/Bundle.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/assets/LocalStore.hpp>
#include <engine/audio/Wav.hpp>
#include <engine/control/Surface.hpp>
#include <engine/core/Assert.hpp>
#include <engine/core/BenchmarkReport.hpp>
#include <engine/core/CoreWait.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/GpuTraffic.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/SystemSpans.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/LimbPose.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/game/Project.hpp>
#include <engine/game/TeleportFollow.hpp>
#include <engine/game/TextChat.hpp>
#include <engine/game/ToolActivation.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/ImageLoads.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/SettingsMenu.hpp>
#include <engine/gui/Typing.hpp>
#include <engine/gui/WorldLocalization.hpp>
#include <engine/input/Translate.hpp>
#include <engine/inputactions/Names.hpp>
#include <engine/inputactions/ProfileKeeper.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/net/ConditionOptions.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/ProcessChannel.hpp>
#include <engine/parallel/Settings.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/OwnedStep.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/compute/MeshDeform.hpp>
#include <engine/render/diagnostics/GpuMemoryGraph.hpp>
#include <engine/render/interface/DebugText.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>
#include <engine/render/presentation/DeviceLoss.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/render/resources/TextureStreaming.hpp>
#include <engine/render/resources/TextureTable.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/render/weather/SurfaceWetness.hpp>
#include <engine/replication/Submission.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Device.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/DataSceneService.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/PlayerGui.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/TeleportRequest.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/world/HostLink.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <client/Client.hpp>
#include <client/GuiInput.hpp>
#include <client/MemorySources.hpp>
#include <client/Replicated.hpp>
#include <client/Screenshot.hpp>
#include <cmath>
#include <cstddef>
#include <exception>
#include <format>
#include <fstream>
#include <map>
#include <network/SessionKey.hpp>
#include <new>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace client {

	using engine::core::FrameGraph;
	using engine::core::HeapProfile;
	using engine::core::Metrics;
	using engine::render::ProfilerTab;

	namespace {
		std::string AuthoredPathSegment(std::string_view name) {
			std::string segment;
			constexpr char digits[] = "0123456789ABCDEF";
			for (const unsigned char byte : name) {
				if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
					(byte >= '0' && byte <= '9') || byte == '-' || byte == '_' || byte == '.') {
					segment += static_cast<char>(byte);
				} else {
					segment += '%';
					segment += digits[byte >> 4];
					segment += digits[byte & 15];
				}
			}
			return segment.empty() ? "unnamed" : segment;
		}

		bool IdentifyAuthoredInstances(engine::ecs::Store &store) {
			const engine::core::Name key(engine::script::DATA_SCENE_ID_ATTRIBUTE);
			struct NamedInstance {
				engine::ecs::Entity Entity;
				engine::ecs::Entity Parent;
				std::string Segment;
				bool Missing = false;
			};
			std::vector<NamedInstance> instances;
			std::unordered_set<std::string> used;
			store.Each<const engine::ecs::InstanceName>([&](engine::ecs::Entity entity, const auto &) {
				engine::ecs::AttributeValue value;
				const bool identified = engine::ecs::GetAttribute(store, entity, key, value) &&
										value.Type == engine::ecs::PropertyType::String &&
										!value.String.empty();
				if (identified) used.insert(value.String);
				instances.push_back(
					{entity,
					 store.ParentOf(entity),
					 AuthoredPathSegment(store.InstanceNameOf(entity).Text()),
					 !identified}
				);
			});
			std::sort(instances.begin(), instances.end(), [](const auto &left, const auto &right) {
				return left.Entity.Id < right.Entity.Id;
			});
			std::map<std::pair<uint64_t, std::string>, size_t> siblingCounts;
			for (const auto &instance : instances)
				++siblingCounts[{instance.Parent.Id, instance.Segment}];
			std::unordered_map<uint64_t, size_t> byEntity;
			for (size_t index = 0; index < instances.size(); ++index)
				byEntity.emplace(instances[index].Entity.Id, index);
			std::map<std::pair<uint64_t, std::string>, size_t> siblingOrdinals;
			// Same-name siblings use creation order. Scripts needing persistent identity
			// across reordered creation should set DataFactoryId explicitly.
			for (auto &instance : instances) {
				const auto sibling = std::pair{instance.Parent.Id, instance.Segment};
				const size_t ordinal = siblingOrdinals[sibling]++;
				if (siblingCounts[sibling] > 1) instance.Segment += "~" + std::to_string(ordinal);
			}
			for (const auto &instance : instances) {
				if (!instance.Missing) continue;
				std::vector<std::string_view> ancestry;
				ancestry.push_back(instance.Segment);
				auto parent = byEntity.find(instance.Parent.Id);
				while (parent != byEntity.end()) {
					const auto &ancestor = instances[parent->second];
					ancestry.push_back(ancestor.Segment);
					parent = byEntity.find(ancestor.Parent.Id);
				}
				std::string id = "authored";
				for (auto segment = ancestry.rbegin(); segment != ancestry.rend(); ++segment) {
					id += '/';
					id += *segment;
				}
				if (id.size() > engine::script::MAX_DATA_SCENE_ID_BYTES || used.contains(id)) {
					const std::string path = id;
					for (size_t collision = 0;; ++collision) {
						const std::string salted =
							collision == 0 ? path : path + "#" + std::to_string(collision);
						const auto bytes = std::as_bytes(std::span(salted.data(), salted.size()));
						id = "authored/hash/" + engine::assets::Hasher::Of(bytes).ToHex();
						if (!used.contains(id)) break;
					}
				}
				used.insert(id);
				engine::ecs::AttributeValue value;
				value.Type = engine::ecs::PropertyType::String;
				value.String = std::move(id);
				if (!engine::ecs::SetAttribute(store, instance.Entity, key, value)) return false;
			}
			return true;
		}

		// Parses an exact-length hexadecimal value into `out`.
		bool ParseHex(std::string_view text, std::span<std::byte> out) {
			if (text.size() != out.size() * 2) {
				return false;
			}
			for (size_t index = 0; index < out.size(); index++) {
				const auto digit = [](char character) -> int {
					if (character >= '0' && character <= '9') return character - '0';
					if (character >= 'a' && character <= 'f') return character - 'a' + 10;
					if (character >= 'A' && character <= 'F') return character - 'A' + 10;
					return -1;
				};
				const int high = digit(text[index * 2]);
				const int low = digit(text[index * 2 + 1]);
				if (high < 0 || low < 0) {
					return false;
				}
				out[index] = static_cast<std::byte>((high << 4) | low);
			}
			return true;
		}

		// What a `MouseBehavior` is called in a log line.
		//
		// Roblox's own spelling of each, so a line and the property a script
		// wrote say the same word.
		std::string_view MouseBehaviorName(engine::scene::MouseBehavior behaviour) {
			switch (behaviour) {
			case engine::scene::MouseBehavior::LockCenter:
				return "LockCenter";
			case engine::scene::MouseBehavior::LockCurrentPosition:
				return "LockCurrentPosition";
			case engine::scene::MouseBehavior::Default:
				break;
			}
			return "Default";
		}

		// The SDL event kinds worth telling apart in a frame graph.
		//
		// **A switch and not a table, because SDL exposes no name API.** Every
		// string here is a literal with static storage, which is what
		// `ENGINE_PROFILE_DYNAMIC_STABLE` needs: it keeps the pointer rather
		// than copying, so a name built per event would dangle before the frame
		// was published.
		//
		// Anything unnamed falls into one bucket. The list is the kinds a person
		// can cause, and therefore the ones a lag report is ever about; growing
		// it is a line each.
		std::string_view EventName(uint32_t type) {
			switch (type) {
			case SDL_EVENT_QUIT:
				return "quit";
			case SDL_EVENT_KEY_DOWN:
				return "key down";
			case SDL_EVENT_KEY_UP:
				return "key up";
			case SDL_EVENT_TEXT_INPUT:
				return "text input";
			case SDL_EVENT_TEXT_EDITING:
				return "text editing";
			case SDL_EVENT_MOUSE_MOTION:
				return "mouse motion";
			case SDL_EVENT_MOUSE_BUTTON_DOWN:
				return "mouse down";
			case SDL_EVENT_MOUSE_BUTTON_UP:
				return "mouse up";
			case SDL_EVENT_MOUSE_WHEEL:
				return "mouse wheel";
			case SDL_EVENT_WINDOW_RESIZED:
				return "window resized";
			case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
				return "window pixel size";
			case SDL_EVENT_WINDOW_MINIMIZED:
			case SDL_EVENT_WINDOW_MAXIMIZED:
			case SDL_EVENT_WINDOW_RESTORED:
				return "window state";
			case SDL_EVENT_WINDOW_FOCUS_GAINED:
			case SDL_EVENT_WINDOW_FOCUS_LOST:
				return "window focus";
			case SDL_EVENT_DROP_FILE:
			case SDL_EVENT_DROP_TEXT:
				return "drop";
			case SDL_EVENT_LOCALE_CHANGED:
				return "locale";
			case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
			case SDL_EVENT_GAMEPAD_BUTTON_UP:
			case SDL_EVENT_GAMEPAD_AXIS_MOTION:
				return "gamepad";
			default:
				return "other event";
			}
		}

	}

	namespace {
		// Whether a world has text to shape: a non-empty label or
		// text box placeholder that its element, its ancestors and its screen
		// leave visible. Empty or hidden text lays out the same with or without fonts,
		// so it does not pay for loading the package. Called each interface
		// frame until fonts load.
		bool WantsInterfaceFonts(engine::ecs::Store &store) {
			const auto shown = [&](engine::ecs::Entity entity) {
				while (entity != engine::ecs::NULL_ENTITY) {
					const auto *element = store.Get<engine::gui::Element>(entity);
					if (element != nullptr && !element->Visible) return false;
					const auto *layer = store.Get<engine::gui::Layer>(entity);
					if (layer != nullptr && !layer->Enabled) return false;
					const auto *node = store.Get<engine::ecs::Hierarchy>(entity);
					entity = node != nullptr ? node->Parent : engine::ecs::NULL_ENTITY;
				}
				return true;
			};
			bool wanted = false;
			store.Each<const engine::gui::Label>([&](engine::ecs::Entity entity,
													 const engine::gui::Label &label) {
				if (wanted) return;
				const auto *entry = store.Get<engine::gui::Entry>(entity);
				const bool text =
					!label.Text.empty() || (entry != nullptr && !entry->PlaceholderText.empty());
				wanted = text && shown(entity);
			});
			return wanted;
		}
	}

	Client::Client() = default;

	Client::~Client() {
		// Destroying the owner from its own callback would invalidate the active call.
		if (InterfaceDeliveryDepth != 0) std::terminate();
		Shutdown();
		// Member destruction must not release the interface before a failed queue drain.
		if (InterfaceShutdownPending) std::terminate();
	}

	void Client::LoadInterfaceFontsFor(engine::ecs::Store &store) {
		if (BundledFontsAttempted || !WantsInterfaceFonts(store)) return;
		BundledFontsAttempted = true;

		engine::gui::FontPackage interfaceFonts;
		{
			ENGINE_PROFILE_CAT("client.font package", engine::core::ProfileCategory::Assets);
			interfaceFonts = engine::gui::BundledFontPackage();
		}
		if (interfaceFonts.Faces().empty()) {
			ENGINE_WARN("no GUI font package; text shaping uses the fallback path");
		}
		Interface.SetFontPackage(std::move(interfaceFonts));
	}

	bool Client::Initialise(const Options &options) {
		ENGINE_PROFILE("client.initialise");
		if (!BeginClientFrameObservation(*this)) return false;
		BundledFontsAttempted = false;
		Settings = options;
		ScriptInput.Allowed = Settings.AllowScriptInput;
		ScriptInput.Key = GetActionBinding(Action::ToggleScriptInput);
		if (Settings.ParentProcess != 0 && !engine::parallel::WatchParent(Settings.ParentProcess)) {
			ENGINE_ERROR("the process this client was told to follow has already ended");
			return false;
		}
		if (!Settings.InputProfiles.empty()) {
			InputProfiles = std::make_unique<engine::inputactions::ProfileKeeper>(Settings.InputProfiles);
			// Before SDL names the first pad, so that the machine knows it again.
			Input.SaltDevices(InputProfiles->Salt());
		}
		Input.EnablePresentationInput();
		SubmittedMoveTick = SubmittedPoseTick = 0;
		InputLocalEpoch = InputSequenceEpoch = 0;
		if (!std::isfinite(Settings.InterfaceScale) || Settings.InterfaceScale <= 0.0f ||
			!std::isfinite(Settings.TextScale) || Settings.TextScale <= 0.0f) {
			ENGINE_ERROR("interface and text scales must be finite and positive");
			return false;
		}
		if (!Settings.Device.empty()) {
			std::string failure;
			if (!EmulateDevice(Settings.Device, Settings.DeviceLandscape, failure)) {
				ENGINE_ERROR("--device: {}", failure);
				return false;
			}
		}
		if (!Settings.RenderPipelineFile.empty()) {
			if (!Settings.GameFile.empty()) {
				ENGINE_ERROR("--render-pipeline applies to demo worlds; --game owns its rendering profiles");
				return false;
			}
			std::string error;
			if (!LoadRenderPipelineFile(
					Settings.RenderPipelineFile, RenderingProfiles, PipelineSelected, error
				)) {
				ENGINE_ERROR(
					"--render-pipeline '{}' failed: {}", Settings.RenderPipelineFile.string(), error
				);
				return false;
			}
			ENGINE_INFO("render pipeline from {}", Settings.RenderPipelineFile.string());
		}
		if (!Settings.CaptureSequence.empty()) {
			if (Settings.MaximumFrames <= 0 || !Settings.Capture.empty()) {
				ENGINE_ERROR(
					"capture-sequence needs a positive frame budget and cannot be combined with capture"
				);
				return false;
			}
			std::error_code error;
			std::filesystem::create_directories(Settings.CaptureSequence, error);
			if (error) {
				ENGINE_ERROR(
					"cannot create capture directory '{}': {}",
					Settings.CaptureSequence.string(),
					error.message()
				);
				return false;
			}
		}
		Presentations.SetRate(PresentationRateOf(Settings));

		// **Said at startup rather than at the first refusal**, so "my texture
		// never arrives" and "this client was told not to fetch GIFs" are one
		// line apart in the same log. `main` has already applied and frozen the
		// settings, so this is the complete answer.
		if (const std::string refused =
				engine::assets::ContentPolicy::Process(engine::assets::ContentVerb::Handle).RefusedText();
			!refused.empty()) {
			ENGINE_INFO("content: turned off - {}", refused);
		}

		// Before anything reads a file. Changing it later would leave whatever
		// had already loaded pointing at the old tree.
		if (!Settings.AssetsDirectory.empty()) {
			engine::core::Paths::SetAssetsOverride(Settings.AssetsDirectory);
			ENGINE_INFO("assets from {}", Settings.AssetsDirectory.string());
		} else {
			(void)engine::assets::OpenBundle(engine::assets::LinkedBundle());
		}

		// After the bundle, which a program that ships as one file has its demos in.
		if (Settings.Demo) {
			auto demo = engine::examples::DemosLoader().Find(*Settings.Demo);
			if (!demo) {
				ENGINE_ERROR("--demo: no built-in demo called '{}'", *Settings.Demo);
				return false;
			}
			if (demo->Kind == engine::examples::DemoKind::World) {
				Settings.GameFile = std::move(demo->Path);
			} else {
				Settings.ScriptPath = demo->Path.string();
				DemoWorlds = std::move(demo->Worlds);
				// Worlds joined by doorways share one coordinate frame.
				if (!DemoWorlds.empty()) Settings.ViewSpacing = 0.0f;
			}
		}

		if (!Settings.ScriptPath.empty()) {
			ENGINE_INFO("scene from {}", Settings.ScriptPath);
		}

		if (!SDL_SetAppMetadata("Atomic Client", nullptr, "io.github.spookexe.atomicgameengine.client")) {
			ENGINE_WARN("SDL_SetAppMetadata: {}", SDL_GetError());
		}

		if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK)) {
			ENGINE_ERROR("SDL_Init: {}", SDL_GetError());
			return false;
		}
		// A data factory's output may not depend on the machine it ran on.
		SystemLocale = Settings.DataFactory ? std::string(engine::scene::DEFAULT_LOCALE) : PlatformLocale();

		// A touch screen makes `UserInputService.TouchEnabled` true before the
		// first finger lands, so the default controls can draw their stick.
		{
			int touchDevices = 0;
			SDL_TouchID *devices = SDL_GetTouchDevices(&touchDevices);
			Input.SetTouchPresent(touchDevices > 0);
			SDL_free(devices);
		}

		if (!Settings.Headless) {
			Window = SDL_CreateWindow(
				"atomic",
				Settings.Width,
				Settings.Height,
				SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN
			);
			if (!Window) {
				ENGINE_ERROR("SDL_CreateWindow: {}", SDL_GetError());
				return false;
			}
			NativeAccessibility = std::make_unique<AccessibilityAdapter>(Window);

			SDL_Surface *icon = SDL_LoadPNG((engine::core::Paths::Assets() / "icon.png").string().c_str());
			if (icon == nullptr) {
				ENGINE_WARN("SDL_LoadPNG icon: {}", SDL_GetError());
			} else {
				if (!SDL_SetWindowIcon(Window, icon)) {
					ENGINE_WARN("SDL_SetWindowIcon: {}", SDL_GetError());
				}
				SDL_DestroySurface(icon);
			}
		}

		// Before the renderer, whose pipelines the pool builds side by side.
		//
		// **The configured count wins, and zero means work it out.** A machine
		// running a client beside something else is the case that wants to say
		// so, and `WorkersPerHost(1)` cannot know about the something else.
		const unsigned configured = engine::parallel::ConfiguredWorkers();
		engine::parallel::Jobs::Start(configured != 0 ? configured : engine::parallel::WorkersPerHost(1));

		// Null when headless, which is what puts the renderer in that mode - the
		// same call the editor makes, for the same reason.
		if (Settings.TextureBudgetBytes != 0) {
			ENGINE_INFO(
				"texture table: {} MiB capacity requested", Settings.TextureBudgetBytes / (1024u * 1024u)
			);
		}
		if (!Renderer.Initialise(
				Window,
				static_cast<uint32_t>(Settings.FramesInFlight),
				Settings.DataFactory,
				Settings.TextureBudgetBytes
			)) {
			return false;
		}

		if (Settings.TextureAnisotropy != 0)
			engine::render::SetTextureAnisotropy(Renderer, Settings.TextureAnisotropy);

		// **Mips stream to what the views need.** Every view already requests
		// detail each frame; this is the switch that makes those requests
		// govern residency instead of holding every chain whole.
		if (Settings.TextureStreamingBytes != 0) {
			// A smaller table than the default keeps a quarter for what does
			// not stream.
			const size_t streaming =
				Settings.TextureBudgetBytes != 0
					? std::min(Settings.TextureStreamingBytes, Settings.TextureBudgetBytes / 4 * 3)
					: Settings.TextureStreamingBytes;
			engine::render::SetTextureStreaming(
				Renderer,
				streaming,
				Settings.TextureStreamingUploadBytes,
				client::Options::TEXTURE_STREAMING_BASE_SIDE
			);
			ENGINE_INFO(
				"texture streaming: {} MiB, {} MiB a frame",
				streaming / (1024u * 1024u),
				Settings.TextureStreamingUploadBytes / (1024u * 1024u)
			);
		}

		// **Said once here and applied every frame, beside the sun.** The depth
		// is the world's - `workspace.SurfaceBounces`, or the renderer's own
		// when nothing says - so a value pushed once at startup would
		// be overwritten by the first world drawn. What this line is for is the
		// log: a run that pins the number has done something the scene did not
		// ask for, and that is worth one line rather than a silent override.
		if (Settings.SurfaceBounces > 0) {
			ENGINE_INFO(
				"surfaces: {} bounce(s), overriding whatever the world asks for", Settings.SurfaceBounces
			);
		}

		// **The interface pass, built against the renderer's own device.** A
		// failure here is not fatal and must not be: a client that refused to
		// start because a shader or a typeface was missing would be worse than
		// one that draws a world with no interface over it, and the log says
		// which happened.
		{
			ENGINE_PROFILE_CAT("client.interface", engine::core::ProfileCategory::Interface);
			if (!Renderer.OpenInterface(Interface)) {
				ENGINE_WARN("no interface pass; a ScreenGui will not be drawn");
			}
		}

		if (Window != nullptr && !SDL_ShowWindow(Window)) {
			ENGINE_WARN("SDL_ShowWindow: {}", SDL_GetError());
		}

		// **Only with a window**, because a present mode belongs to a swapchain
		// and a headless run has none.
		if (Window != nullptr) {
			ENGINE_INFO("presentation: {} mode requested", Settings.Uncapped ? "immediate" : "vsync");
			if (!Renderer.SetVerticalSync(!Settings.Uncapped)) {
				ENGINE_WARN(
					"client could not select {} present mode", Settings.Uncapped ? "immediate" : "vsync"
				);
			}
		}
		if (Presentations.Rate() != 0) {
			ENGINE_INFO("presentation: {} FPS cap", Presentations.Rate());
		} else {
			ENGINE_INFO(
				"presentation: {}", Window != nullptr && !Settings.Uncapped ? "display paced" : "no FPS cap"
			);
		}

		ENGINE_INFO("simulation at {:.0f} Hz, rendering unlocked from it", Settings.TickRate);

		engine::world::UniverseSettings interactiveWorlds;
		interactiveWorlds.CatchUpShare = engine::world::INTERACTIVE_CATCH_UP_SHARE;
		Universe_ = std::make_unique<engine::world::Universe>(interactiveWorlds);
		(void)Universe_->OnState([](engine::world::WorldId,
									engine::ecs::Store &store,
									engine::world::WorldState state) {
			(void)engine::weather::SetWeatherWorldPaused(
				store,
				state == engine::world::WorldState::Suspended || state == engine::world::WorldState::Faulted
			);
		});
		if (Settings.DataFactory) {
			if (Settings.Worlds != 1 || !Settings.ConnectAddress.empty() ||
				Settings.PresentationSession != 0 || !Settings.PresentationWorld.empty()) {
				ENGINE_ERROR("--data-factory requires one local world with no replica or presentation host");
				return false;
			}
			DataFactory = std::make_unique<engine::world::DataFactorySession>(*Universe_);
			DataAudio = std::make_shared<DataAudioObservationHost>([this](std::string_view instanceId) {
				return DataFactory ? DataFactory->Inspect(instanceId) : engine::world::DataFactoryReply{};
			});
			DataCapture = std::make_shared<engine::render::ScriptDataCaptureBridge>(*DataFactory, Renderer);
			ControlSurface.SetRenderGraphProvider([this](
													  const nlohmann::json &arguments, std::string &failure
												  ) {
				const std::string instance = arguments.at("instance_id").get<std::string>();
				const auto current = DataFactory->Inspect(instance);
				if (current.Status != engine::world::DataFactoryStatus::Ok) {
					failure = "unavailable: " + current.Detail;
					return nlohmann::json(nullptr);
				}
				if (current.WorldEpoch != arguments.at("expected_world_epoch").get<uint64_t>() ||
					current.WorldVersion != arguments.at("expected_world_version").get<uint64_t>()) {
					failure = "version_conflict: world revision changed";
					return nlohmann::json(nullptr);
				}
				const uint64_t viewWidth = arguments.at("view_width").get<uint64_t>();
				const uint64_t viewHeight = arguments.at("view_height").get<uint64_t>();
				if (viewWidth == 0 || viewHeight == 0 || viewWidth > 16384 || viewHeight > 16384) {
					failure = "validation_failed: view dimensions are outside the bounded view size";
					return nlohmann::json(nullptr);
				}
				const engine::world::WorldId instanceWorld = Universe_->Find(engine::core::Name(instance));
				if (!DataFactoryWorld.IsValid() || instanceWorld != DataFactoryWorld ||
					Universe_->NameOf(instanceWorld).Text() != instance) {
					failure = "unavailable: the validated factory world has no current presentation pipeline";
					return nlohmann::json(nullptr);
				}
				const engine::core::Name requested(arguments.at("pipeline").get<std::string>());
				const engine::core::Name runtime =
					engine::render::WorldPipelineKey(requested, instanceWorld.Index);
				const auto graph = Renderer.DescribePipeline(
					runtime, static_cast<uint32_t>(viewWidth), static_cast<uint32_t>(viewHeight)
				);
				if (!graph) {
					const engine::graph::PipelineDocument *document = RenderingProfiles.Find(requested);
					if (document != nullptr &&
						RenderGraphAdmissionFailure(Renderer, *document, RenderingProfiles, failure)) {
						return nlohmann::json(nullptr);
					}
					failure = "unavailable: pipeline is not installed";
					return nlohmann::json(nullptr);
				}
				const auto resourceName = [&](engine::graph::ResourceId id) -> nlohmann::json {
					const auto *resource = graph->Graph.FindResourceDesc(id);
					return resource == nullptr ? nlohmann::json(nullptr)
											   : nlohmann::json(resource->Name.Text());
				};
				const auto bindings = [&](const std::vector<engine::graph::ResourceId> &resources,
										  const std::vector<engine::core::Name> &ports) {
					nlohmann::json values = nlohmann::json::array();
					for (size_t index = 0; index < resources.size(); ++index) {
						values.push_back(
							{{"resource", resourceName(resources[index])},
							 {"port",
							  index < ports.size() && ports[index].IsValid()
								  ? nlohmann::json(ports[index].Text())
								  : nlohmann::json(nullptr)}}
						);
					}
					return values;
				};
				const auto profileFor =
					[&](engine::graph::ResourceId id) -> const engine::graph::ProfileResource * {
					const auto found = std::find_if(
						graph->Profile.Resources.begin(),
						graph->Profile.Resources.end(),
						[id](const auto &row) { return row.Id == id; }
					);
					return found == graph->Profile.Resources.end() ? nullptr : &*found;
				};
				nlohmann::json nodes = nlohmann::json::array();
				for (uint32_t value = 1; value <= graph->Graph.Count(); ++value) {
					const auto *node = graph->Graph.Find(engine::graph::NodeId{value});
					if (node != nullptr) {
						std::vector<std::string> dependencies;
						const auto passRow = std::find_if(
							graph->Profile.Passes.begin(),
							graph->Profile.Passes.end(),
							[value](const auto &pass) { return pass.Node.Value == value; }
						);
						if (passRow != graph->Profile.Passes.end()) {
							for (const engine::graph::ResourceId read : node->Reads) {
								const engine::graph::Node *producer = nullptr;
								for (auto pass = graph->Profile.Passes.begin(); pass != passRow; ++pass) {
									const auto *candidate = graph->Graph.Find(pass->Node);
									if (candidate != nullptr &&
										std::find(candidate->Writes.begin(), candidate->Writes.end(), read) !=
											candidate->Writes.end()) {
										producer = candidate;
									}
								}
								if (producer != nullptr &&
									std::find(
										dependencies.begin(), dependencies.end(), producer->Name.Text()
									) == dependencies.end()) {
									dependencies.emplace_back(producer->Name.Text());
								}
							}
						}
						nodes.push_back(
							{{"name", node->Name.Text()},
							 {"kind", node->Kind.Text()},
							 {"scope", engine::graph::Describe(node->Scope)},
							 {"enabled", node->Enabled},
							 {"reads", bindings(node->Reads, node->ReadPorts)},
							 {"writes", bindings(node->Writes, node->WritePorts)},
							 {"depends_on", dependencies}}
						);
					}
				}
				nlohmann::json resources = nlohmann::json::array();
				for (uint32_t value = 1; value <= graph->Graph.ResourceCount(); ++value) {
					const engine::graph::ResourceId id{value};
					const auto *resource = graph->Graph.FindResourceDesc(id);
					const auto *profile = profileFor(id);
					if (resource != nullptr && profile != nullptr) {
						const engine::graph::ResourceId allocation = graph->Aliases.AllocationOf(id);
						const char *lifetime = engine::graph::Describe(resource->Lifetime);
						resources.push_back(
							{{"name", resource->Name.Text()},
							 {"kind", engine::graph::Describe(resource->Kind)},
							 {"format", engine::graph::Describe(resource->Format)},
							 {"external", resource->External},
							 {"width", profile->Width},
							 {"height", profile->Height},
							 {"logical_bytes", profile->Bytes},
							 {"declared_width", resource->Width},
							 {"declared_height", resource->Height},
							 {"divisor", resource->Divisor},
							 {"access", engine::graph::Describe(resource->Access)},
							 {"samples", resource->Samples},
							 {"depth", resource->Depth},
							 {"layers", resource->Layers},
							 {"first_mip", resource->FirstMip},
							 {"mip_count", resource->MipCount},
							 {"colour_space", engine::graph::Describe(resource->ColourSpace)},
							 {"alpha_space", engine::graph::Describe(resource->AlphaSpace)},
							 {"buffer_stride", resource->BufferStride},
							 {"lifetime",
							  std::string_view(lifetime) == "?" ? nlohmann::json(nullptr)
																: nlohmann::json(lifetime)},
							 {"owner",
							  resource->Owner.IsValid() ? nlohmann::json(resource->Owner.Text())
														: nlohmann::json(nullptr)},
							 {"history_generation", resource->HistoryGeneration},
							 {"first_write",
							  profile->FirstWrite == engine::graph::ProfileResource::NEVER
								  ? nlohmann::json(nullptr)
								  : nlohmann::json(profile->FirstWrite)},
							 {"last_read",
							  profile->LastRead == engine::graph::ProfileResource::NEVER
								  ? nlohmann::json(nullptr)
								  : nlohmann::json(profile->LastRead)},
							 {"alias_owner",
							  allocation.IsValid() ? resourceName(allocation) : nlohmann::json(nullptr)}}
						);
					}
				}
				nlohmann::json compiled = nlohmann::json::array();
				for (size_t index = 0; index < graph->Profile.Passes.size(); ++index) {
					const auto &pass = graph->Profile.Passes[index];
					compiled.push_back(
						{{"index", index},
						 {"name", pass.Name.Text()},
						 {"kind", pass.Kind.Text()},
						 {"band", engine::graph::Describe(pass.Where)}}
					);
				}
				nlohmann::json waves = nlohmann::json::array();
				for (const auto &wave : graph->Schedule.Waves) {
					nlohmann::json entries = nlohmann::json::array();
					for (const auto &scheduled : wave.Nodes) {
						const auto *node = graph->Graph.Find(scheduled.Node);
						if (node != nullptr)
							entries.push_back(
								{{"node", node->Name.Text()},
								 {"queue", engine::graph::Describe(scheduled.Queue)},
								 {"async_eligible", scheduled.AsyncEligible},
								 {"dispatch", {scheduled.GroupsX, scheduled.GroupsY, scheduled.GroupsZ}}}
							);
					}
					waves.push_back({{"concurrent", wave.Concurrent}, {"nodes", std::move(entries)}});
				}
				return nlohmann::json{
					{"schema", "render_graph/v1"},
					{"status", "ok"},
					{"instance_id", instance},
					{"world_epoch", current.WorldEpoch},
					{"world_version", current.WorldVersion},
					{"lifecycle",
					 {{"tick", current.Clock.Tick},
					  {"time_ns", current.Clock.TimeNanoseconds},
					  {"rational_time_available", current.Clock.RationalTimeAvailable}}},
					{"pipeline", graph->Pipeline.Text()},
					{"pipeline_revision", graph->Revision},
					{"provenance", "installed_graph_static_description"},
					{"dimensions",
					 {{"width", arguments.at("view_width")}, {"height", arguments.at("view_height")}}},
					{"nodes", std::move(nodes)},
					{"resources", std::move(resources)},
					{"compiled_passes", std::move(compiled)},
					{"schedule", std::move(waves)},
					{"budget_estimates",
					 {{"total_logical_bytes", graph->Profile.TotalBytes},
					  {"allocated_logical_bytes", graph->Profile.AllocatedBytes},
					  {"peak_live_bytes", graph->Profile.PeakBytes}}},
					{"unavailable",
					 {{"actual_timings", "not measured by the installed graph"},
					  {"driver_residency", "logical bytes do not report driver heap residency"},
					  {"physical_overlap", "async eligibility does not prove device overlap"},
					  {"historical_snapshot_identity", "the graph carries no captured snapshot identity"}}}
				};
			});
			DataLifecycle = std::make_shared<engine::script::QueuedDataLifecycleBridge>(*DataFactory);
			FactoryRehydrator = std::make_unique<DataFactoryRehydrator>(
				*Universe_,
				Runtimes,
				Settings.Entities,
				static_cast<uint32_t>(Settings.Width),
				static_cast<uint32_t>(Settings.Height),
				DataCapture,
				DataLifecycle,
				[this](std::string world) { return Renderer.ComputeForWorld(std::move(world)); }
			);
			DataFactory->SetRehydrator({
				.Prepare = [this](
							   auto &candidate, auto world, auto &detail
						   ) { return FactoryRehydrator->Prepare(candidate, world, detail); },
				.Commit = [this]() noexcept { FactoryRehydrator->Commit(); },
				.Abort = [this]() noexcept { FactoryRehydrator->Abort(); },
			});
			DataFactory->SetForkRehydrator({
				.Prepare = [this](
							   std::string_view branchId,
							   engine::world::Universe &branch,
							   engine::world::WorldId world,
							   std::string &detail
						   ) { return FactoryRehydrator->PrepareFork(branchId, branch, world, detail); },
				.Commit = [this](std::string_view branchId) { FactoryRehydrator->CommitFork(branchId); },
				.Abort =
					[this](std::string_view branchId) noexcept { FactoryRehydrator->AbortFork(branchId); },
				.Retire =
					[this](std::string_view branchId) noexcept { FactoryRehydrator->RetireFork(branchId); },
			});
			DataFactory->SetPauseParticipant([this](
												 engine::world::WorldId world,
												 engine::world::DataFactoryPauseScope scope,
												 bool paused,
												 std::string &detail
											 ) {
				if (!Settings.DataFactory || !world.IsValid() || (Rendered.IsValid() && world != Rendered)) {
					detail = "client data-factory mode supports only its local world";
					return false;
				}
				if (scope == engine::world::DataFactoryPauseScope::PhysicsOnly) {
					Universe_->Enter(world, [paused](engine::ecs::Store &store) {
						engine::physics::SetPhysicsPaused(store, paused);
					});
					return true;
				}
				if (paused && !Settings.ScriptPath.empty()) {
					bool identified = false;
					if (Universe_->Enter(
							world,
							[&identified](engine::ecs::Store &store) {
								identified = IdentifyAuthoredInstances(store);
							}
						) != engine::world::WorldStatus::Ok ||
						!identified) {
						detail = "client could not identify authored scene instances";
						return false;
					}
				}
				if (Sound == nullptr) return true;
				const bool before = Sound->Paused();
				if (Sound->SetPaused(paused)) return true;
				(void)Sound->SetPaused(before);
				detail = "audio device could not establish the pause barrier";
				return false;
			});
			DataFactory->SetActionExecutor([this](
											   engine::world::Universe &universe,
											   engine::world::WorldId world,
											   std::span<const engine::world::DataFactoryAction> actions,
											   engine::world::DataFactoryActionCommit &commit,
											   std::string &detail
										   ) {
				if (!Settings.DataFactory || !world.IsValid() || (Rendered.IsValid() && world != Rendered)) {
					detail = "client data-factory mode supports only its local world";
					return false;
				}
				const auto found = std::ranges::find_if(Runtimes, [world](const auto &entry) {
					return entry.first == world;
				});
				if (found == Runtimes.end() || found->second == nullptr) {
					detail = "the factory world has no script runtime";
					return false;
				}

				std::vector<engine::core::Name> accepted;
				accepted.reserve(actions.size());
				bool valid = true;
				if (universe.Enter(
						world,
						[&](const engine::ecs::Store &store) {
							const auto available = engine::gui::SettingsMenuActionsOf(store);
							for (const engine::world::DataFactoryAction &action : actions) {
								const engine::core::Name id(action.Name);
								if (std::ranges::find(available, id, &engine::gui::SettingsMenuAction::Id) ==
									available.end()) {
									detail = "unsupported action: " + action.Name;
									valid = false;
									return;
								}
								accepted.push_back(id);
							}
						}
					) != engine::world::WorldStatus::Ok ||
					!valid)
					return false;
				if (!found->second->PrepareSettingsMenuActions(accepted)) {
					detail = "the script runtime cannot reserve the action batch";
					return false;
				}

				// The universe calls this only after its paused-world revalidation,
				// immediately before the fixed tick that drains the script barrier.
				commit = [runtime = found->second, actions = std::move(accepted)]() noexcept {
					runtime->CommitSettingsMenuActions(actions);
				};
				return true;
			});
			DataFactory->SetWorldLifecycle([this](
											   engine::world::DataFactoryWorldOperation operation,
											   engine::world::Universe &universe,
											   engine::world::WorldId world,
											   bool committed,
											   std::string &detail
										   ) {
				if (committed) {
					if (operation == engine::world::DataFactoryWorldOperation::Reset && DataCapture &&
						world.IsValid()) {
						std::string ignored;
						(void)DataCapture->TeardownInstance(universe.NameOf(world).Text(), ignored);
					}
					(void)ReconcileDataFactoryWorlds();
					return true;
				}
				if (operation == engine::world::DataFactoryWorldOperation::Retire) {
					if (!world.IsValid()) {
						detail = "client could not identify factory world for retirement";
						return false;
					}
					const std::string instance(universe.NameOf(world).Text());
					if (DataCapture && !DataCapture->TeardownInstance(instance, detail)) return false;
					if (DataCaptureDriverWorld == world) {
						DataCaptureDriverCallback = {};
						DataCaptureDriverTicket.reset();
						DataCaptureDriverSnapshot.clear();
						DataCaptureDriverWorld = {};
						DataCaptureDriverRuntime = nullptr;
					}
					return true;
				}
				if (!world.IsValid()) {
					detail = "client could not prepare factory world state";
					return false;
				}
				const engine::world::WorldSettings settings = universe.SettingsOf(world);
				bool installed = false;
				if (universe.Enter(
						world,
						[this,
						 &installed,
						 &settings](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
							InstallPresentation(store, systems, Settings.Entities);
							InstallClientWorldSystems(store, systems, settings.PhysicsTickRate);
							if (EnsureLocalPlayer(store) == engine::ecs::NULL_ENTITY) return;
							(void)RestoreDefaultCameraMovement(store, systems);
							(void)InstallDefaultCamera(store, systems);
							if (!engine::scene::SetViewportSize(
									store,
									static_cast<uint32_t>(Settings.Width),
									static_cast<uint32_t>(Settings.Height)
								))
								return;
							installed = true;
						}
					) != engine::world::WorldStatus::Ok ||
					!installed) {
					detail = "client could not prepare factory world state";
					return false;
				}
				return true;
			});
			DataFactory->SetRenderOnlyPresenter(
				[this](const engine::world::DataFactoryRenderOnlyRequest &request, std::string &detail) {
					if (!Settings.DataFactory || !Rendered.IsValid() ||
						request.InstanceId != Universe_->NameOf(Rendered).Text()) {
						detail = "client data-factory mode supports only its rendered local world";
						return false;
					}
					return DataFactoryRenderOnly.Enqueue(request, detail);
				}
			);
			RenderingProfiles.Set(
				engine::world::FrameName(engine::world::RenderingProfile::DefaultPBR),
				engine::graph::DefaultPbrDataCaptureDocument()
			);
		}
		if (!Universe_->ConfigurePresentation(
				Settings.PresentationSession == 0 ? 1 : Settings.PresentationSession
			)) {
			ENGINE_ERROR("could not configure portal image transport");
			return false;
		}
		PortalImages = std::make_unique<engine::render::PortalImageHost>(
			*Universe_, Renderer, &Shaders, Settings.EnablePostProcessing
		);

		const bool replicaProducer = Settings.PresentationSession != 0 && !Settings.ConnectAddress.empty();
		// A live producer owns only its received replica, without a local demo.
		if (!replicaProducer) {
			if (!Settings.GameFile.empty()) {
				if (!LoadGameFile()) return false;
			} else if (!(Settings.DataFactory && Settings.ScriptPath.empty()) && !BuildDemoWorlds()) {
				return false;
			}
		}
		if (Settings.RenderingProfile.IsValid() &&
			engine::graph::FindFrame(RenderingProfiles, Settings.RenderingProfile) == nullptr) {
			ENGINE_ERROR(
				"--rendering-profile '{}' is not one of {}",
				Settings.RenderingProfile.Text(),
				FrameChoices(RenderingProfiles)
			);
			return false;
		}

		// The first is the one the panels report on and the one the composed
		// camera comes from. A client draws one world's worth of camera however
		// many it composites.
		if (!Simulated.empty()) Rendered = Simulated.front();
		if (Settings.DataFactory && !Settings.ScriptPath.empty()) {
			const auto adopted = DataFactory->AdoptWorld(Universe_->NameOf(Rendered).Text());
			if (adopted.Status != engine::world::DataFactoryStatus::Ok) {
				ENGINE_ERROR("could not adopt authored data-factory world: {}", adopted.Detail);
				return false;
			}
		}

		if (!BeginConnecting()) {
			return false;
		}
		if (replicaProducer) Rendered = Replicated;

		if (Simulated.size() > 1) {
			ENGINE_INFO("compositing {} worlds, {:.0f} units apart", Simulated.size(), Settings.ViewSpacing);
		}

		// **A snapshot asks for the recording too.** Collecting every span is real
		// work, so it is off unless something wants it - and a run given
		// `--profile-snapshot` and nothing else recorded nothing, then reported
		// that it could not write the document.
		if (Settings.ShowDebugPanel && Window != nullptr) (void)Debug.Toggle(Renderer, Window);
		FrameGraph::SetEnabled(Settings.ShowFrameGraph || Debug.RecordsCpu() || Settings.RecordsSpans());
		FrameGraph::SetRecentKept(Settings.ShowFrameGraph);

		// **Sampled from the start of the run rather than from when the panel
		// opens, whenever a report was asked for.** A slope is only as good as
		// the window under it, and a leak's first minute is the one that says
		// whether it starts at zero or at whatever the level load left behind.
		HeapProfile::SetSamplingEnabled(Settings.ShowFrameGraph || Debug.IsOpen() || Settings.SamplesHeap());
		if (!HeapProfile::IsCompiledIn() &&
			(!Settings.HeapReport.empty() || Settings.HeapGrowthLimit > 0.0)) {
			ENGINE_WARN(
				"--heap-report was given and this build has no allocator hooks. Configure with "
				"MONO_HEAP_PROFILE=ON, the dev preset, or the -dev archive of this release."
			);
		}
		return FinishStartup() && InitialisePresentationHost();
	}

	bool Client::InitialisePresentationHost() {
		if (Settings.PresentationSession == 0 && Settings.PresentationWorld.empty()) return true;
		const bool replica = !Settings.ConnectAddress.empty();
		if (Settings.PresentationSession == 0 || Settings.PresentationWorld.empty() || !Settings.Headless ||
			(replica ? !Settings.GameFile.empty() || Settings.ServerKey.empty()
					 : Settings.GameFile.empty())) {
			ENGINE_ERROR(
				"presentation hosting requires a session, world and --headless with either --game "
				"or a pinned --connect and --server-key"
			);
			return false;
		}
		auto channel = engine::parallel::AdoptInheritedChannel();
		if (!channel) {
			ENGINE_ERROR("presentation hosting requires an inherited driver channel");
			return false;
		}
		PresentationLink = std::make_unique<engine::world::HostLink>(std::move(channel));
		PresentationHostReady = false;
		return true;
	}

	bool Client::PumpPresentationHost() {
		if (!PresentationLink) return true;
		if (Connection && (Connection->Rejected() || (Connection->Admitted() && !Connection->Live()))) {
			PortalImages->Clear();
			(void)PresentationLink->PublishPresentationDirectory(Universe_->LocalPresentationDirectory());
			return false;
		}
		if (!PresentationHostReady && (!Connection || Connection->Joined())) {
			const auto world = Universe_->Find(engine::core::Name(Settings.PresentationWorld));
			if (PortalImages->Serve(world).Session == 0) return false;
			engine::world::HostFrame ready;
			ready.Signal = engine::world::HostSignal::Ready;
			PresentationHostReady = PresentationLink->Send(ready);
		}
		return PortalImages->PumpDriverLink(*PresentationLink);
	}

	bool Client::LoadGameFile() {
		engine::game::GameInfo info;
		std::string error;

		const engine::game::ProjectKind kind = engine::game::ClassifyProject(Settings.GameFile);
		if (kind == engine::game::ProjectKind::WorldFile) {
			const engine::world::WorldId imported =
				engine::game::ImportWorld(*Universe_, Settings.GameFile, engine::core::Name{}, error);
			if (!imported.IsValid()) {
				ENGINE_ERROR("--game '{}' failed: {}", Settings.GameFile.string(), error);
				return false;
			}
			info.Name = Universe_->NameOf(imported);
		} else if (!engine::game::LoadGame(*Universe_, Settings.GameFile, info, error)) {
			ENGINE_ERROR("--game '{}' failed: {}", Settings.GameFile.string(), error);
			return false;
		}
		RenderingProfiles = std::move(info.RenderingProfiles);
		if (Settings.DataFactory) {
			RenderingProfiles.Set(
				engine::world::FrameName(engine::world::RenderingProfile::DefaultPBR),
				engine::graph::DefaultPbrDataCaptureDocument()
			);
		}

		auto worlds = Universe_->Worlds();
		if (worlds.empty()) {
			ENGINE_ERROR("--game '{}' holds no worlds", Settings.GameFile.string());
			return false;
		}
		if (Settings.DataFactory && worlds.size() != 1) {
			ENGINE_ERROR("--data-factory requires a game with exactly one local world");
			return false;
		}
		if (!Settings.PresentationWorld.empty()) {
			const auto selected = Universe_->Find(engine::core::Name(Settings.PresentationWorld));
			if (!selected.IsValid()) {
				ENGINE_ERROR("presentation world '{}' is absent from the game", Settings.PresentationWorld);
				return false;
			}
			for (const auto id : worlds) {
				if (id == selected) continue;
				const auto settings = Universe_->SettingsOf(id);
				Universe_->Destroy(id);
				if (!Universe_->CreateRemote(settings, engine::core::Name("presentation-driver")).IsValid())
					return false;
			}
			worlds = {selected};
		}
		if (!OpenStreamedWorlds(worlds)) return false;

		// **Both halves, in one process.** A single-player run is a server and
		// a client at once - `HostRole::OfBoth` says so and `RunService.hpp`
		// argues that both being true is a legal answer rather than a bug - so
		// a game's `Script` and its `LocalScript` both run here.
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		limits.NodeGraphs = PipelineGraphHost(RenderingProfiles);
		limits.DataCapture = DataCapture;
		limits.DataLifecycle = DataLifecycle;

		for (const engine::world::WorldId id : worlds) {
			const engine::world::WorldSettings worldSettings = Universe_->SettingsOf(id);
			limits.Compute = Renderer.ComputeForWorld(std::string(worldSettings.Name.Text()));
			std::string failure;
			bool selectedRuntime = false;

			Universe_->Enter(id, [&](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
				InstallPresentation(store, systems, Settings.Entities);
				InstallClientWorldSystems(store, systems, worldSettings.PhysicsTickRate);
				// The engine's default player scripts first, so the join copies
				// them into `PlayerScripts`.
				(void)engine::scene::InstallServices(store);
				(void)engine::script::InstallDefaultPlayerScripts(store);
				const engine::ecs::Entity localPlayer = EnsureLocalPlayer(store);
				if (localPlayer == engine::ecs::NULL_ENTITY) {
					failure = "could not establish the single-player client";
					return;
				}

				// Startup source can control the local eye or replace CurrentCamera.
				InstallDefaultCamera(store, systems);
				auto runtime = engine::game::StartWorldScripts(
					store, systems, limits, failure, nullptr, worldSettings.ScriptTickRate
				);
				if (!runtime) return;
				selectedRuntime = true;
				Runtimes.emplace_back(id, std::move(runtime));
				(void)engine::script::ResetPlayerGui(store, localPlayer);

				// Startup scripts get the first say over `Players.CharacterAutoLoads`.
				// Match the server join path, but only for this local authority world;
				// a replica learns its character from the snapshot instead.
				if (!engine::world::Postbox(store).IsReplica()) {
					const engine::ecs::Entity players = engine::scene::PlayersOf(store);
					const auto *settings = store.Get<engine::scene::PlayersServiceComponent>(players);
					const bool autoLoads = settings == nullptr || settings->CharacterAutoLoads;
					if (autoLoads &&
						engine::scene::CharacterOf(store, localPlayer) == engine::ecs::NULL_ENTITY) {
						(void)engine::scene::LoadCharacter(store, localPlayer);
					}
				}
			});

			if (!failure.empty()) {
				ENGINE_ERROR("world '{}': {}", Universe_->NameOf(id).Text(), failure);
			}
			if (!selectedRuntime) return false;

			Views.Track(id, Universe_->NameOf(id), Settings.Entities);
			Simulated.push_back(id);
		}

		ENGINE_INFO(
			"playing '{}' - {} world(s)", info.Name.IsValid() ? info.Name.Text() : "game", worlds.size()
		);
		return true;
	}

	bool Client::BuildDemoWorlds() {
		ENGINE_PROFILE("client.demo worlds");
		if (Settings.DataFactory) {
			RenderingProfiles.Set(
				engine::world::FrameName(engine::world::RenderingProfile::DefaultPBR),
				engine::graph::DefaultPbrDataCaptureDocument()
			);
		}
		const uint32_t worlds =
			DemoWorlds.empty() ? std::max(1u, Settings.Worlds) : static_cast<uint32_t>(DemoWorlds.size());
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		limits.NodeGraphs = PipelineGraphHost(RenderingProfiles);
		limits.DataCapture = DataCapture;
		limits.DataLifecycle = DataLifecycle;
		for (uint32_t index = 0; index < worlds; index++) {
			engine::world::WorldSettings world;

			// Named rather than numbered, because a name is what a bus
			// envelope, a snapshot and a view header all carry. The first keeps
			// the name it has always had, so nothing that referred to it has to
			// learn a new one.
			// A demo of several worlds finds its place by the names it was written with.
			world.Name = engine::core::Name(
				!DemoWorlds.empty() ? DemoWorlds[index]
				: index == 0		? std::string("client.world")
									: "client.world." + std::to_string(index)
			);
			world.TickRate = Settings.TickRate;
			world.RenderingProfile = PipelineSelected;
			limits.Compute = Renderer.ComputeForWorld(std::string(world.Name.Text()));

			const engine::world::WorldId id = Universe_->Create(world);
			if (!id.IsValid()) {
				ENGINE_ERROR("could not create the world to render");
				return false;
			}

			// The scripted path is the only demo-world implementation.
			const engine::examples::DemosLoader demos;
			const std::filesystem::path defaultDemo = demos.Folder("Rings") / "Rings.luau";
			const std::string scenePath =
				Settings.ScriptPath.empty() ? defaultDemo.string() : Settings.ScriptPath;

			bool scripted = true;
			std::shared_ptr<engine::script::Runtime> runtime;
			Universe_->Enter(
				id,
				[this, &scripted, &scenePath, &runtime, &limits](
					engine::ecs::Store &store, engine::ecs::Scheduler &systems
				) {
					// Do not present a partially built world.
					scripted =
						BuildScriptedWorld(store, systems, scenePath, Settings.Entities, &runtime, &limits);
				}
			);

			if (!scripted) {
				ENGINE_ERROR("the scene script failed, so there is nothing to render");
				return false;
			}

			// **Recorded against the world, which is what `DeliverGuiEvents`
			// needs and what this path never did.** The scheduler holds the last
			// reference and drops it with the world - that is still true and is
			// still the lifetime - but nothing could *name* the VM, so a
			// `TextButton` in a `--script` scene fired nothing in a shipped
			// client while the same tree worked in the editor. The `--game` path
			// has filled this vector since v0.7; the demo path had not.
			if (runtime != nullptr) {
				Runtimes.emplace_back(id, std::move(runtime));
			}

			// Size once so publishing does not allocate per frame.
			Views.Track(id, world.Name, Settings.Entities);
			Simulated.push_back(id);
		}

		return true;
	}

	bool Client::PublishDataFactoryWorld(engine::world::WorldId world) {
		if (!world.IsValid()) return false;
		uint64_t identity = 0;
		bool viewportReady = false;
		if (Universe_->Enter(
				world,
				[this, &identity, &viewportReady](engine::ecs::Store &store) {
					identity = store.Identity();
					viewportReady = engine::scene::SetViewportSize(
						store, static_cast<uint32_t>(Settings.Width), static_cast<uint32_t>(Settings.Height)
					);
				}
			) != engine::world::WorldStatus::Ok ||
			!viewportReady)
			return false;
		Views.Track(world, Universe_->NameOf(world), Settings.Entities);
		Simulated.push_back(world);
		Rendered = world;
		DataFactoryWorld = world;
		DataFactoryStoreIdentity = identity;
		return true;
	}

	void Client::ForgetWorldPipeline(engine::world::WorldId world) {
		const auto installed = std::find_if(
			InstalledWorldPipelines.begin(),
			InstalledWorldPipelines.end(),
			[world](const InstalledWorldPipeline &entry) { return entry.World == world; }
		);
		if (installed == InstalledWorldPipelines.end()) return;
		(void)Renderer.RemovePipeline(installed->Runtime);
		InstalledWorldPipelines.erase(installed);
	}

	void Client::RemoveDataFactoryWorld(engine::world::WorldId world) {
		if (!DataFactoryWorld.IsValid() || world != DataFactoryWorld) return;
		Views.Untrack(world);
		std::erase(Simulated, world);
		std::erase_if(Runtimes, [world](const auto &entry) { return entry.first == world; });
		ForgetWorldPipeline(world);
		if (Rendered == world) Rendered = {};
		DataFactoryStoreIdentity = 0;
		DataFactoryWorld = {};
		if (DataCaptureDriverWorld == world) {
			DataCaptureDriverCallback = {};
			DataCaptureDriverTicket.reset();
			DataCaptureDriverSnapshot.clear();
			DataCaptureDriverWorld = {};
			DataCaptureDriverRuntime = nullptr;
		}
	}

	bool Client::ReconcileDataFactoryWorlds() {
		if (!DataFactory) return true;
		engine::world::WorldId owned;
		for (const engine::world::WorldId world : Universe_->Worlds()) {
			if (DataFactory->OwnsWorld(Universe_->NameOf(world).Text())) {
				owned = world;
				break;
			}
		}
		if (!owned.IsValid()) {
			if (DataFactoryWorld.IsValid()) RemoveDataFactoryWorld(DataFactoryWorld);
			return true;
		}
		uint64_t identity = 0;
		if (Universe_->Enter(owned, [&identity](engine::ecs::Store &store) {
				identity = store.Identity();
			}) != engine::world::WorldStatus::Ok)
			return false;
		if (DataFactoryWorld == owned && identity == DataFactoryStoreIdentity) return true;
		if (DataFactoryWorld.IsValid()) RemoveDataFactoryWorld(DataFactoryWorld);
		return PublishDataFactoryWorld(owned);
	}

	bool Client::FinishStartup() {
		// Tracy is on-demand: it collects nothing until a profiler attaches, so
		// a short run with nothing listening produces an empty capture. Waiting
		// makes that an explicit choice rather than a surprise.
		if (Settings.ProfilerWaitSeconds > 0.0 && !ENGINE_PROFILE_ATTACHED()) {
			ENGINE_INFO("waiting up to {:.1f}s for a Tracy profiler", Settings.ProfilerWaitSeconds);

			const uint64_t started = engine::core::Clock::Nanoseconds();
			while (!ENGINE_PROFILE_ATTACHED()) {
				const double waited = static_cast<double>(engine::core::Clock::Nanoseconds() - started) / 1e9;
				if (waited >= Settings.ProfilerWaitSeconds) {
					ENGINE_INFO("no profiler attached; continuing without one");
					break;
				}
				SDL_Delay(50);
			}
			if (ENGINE_PROFILE_ATTACHED()) {
				ENGINE_INFO("profiler attached");
			}
		}

		if (!BeginContentDelivery()) {
			return false;
		}

		if (Settings.DataFactory) Videos.DecodeInline();
		if (!BeginAudio()) {
			return false;
		}

		if (Settings.ControlPort >= 0) {
			ConfigureControlHooks();
			if (ControlServer.Start(static_cast<uint16_t>(Settings.ControlPort))) {
				ENGINE_INFO(
					"control: listening on 127.0.0.1:{} - {} tools",
					ControlServer.Port(),
					ControlSurface.Count()
				);
			}
		}

		if (Settings.DashboardPort >= 0)
			(void)Web.Start(
				{.Port = static_cast<uint16_t>(Settings.DashboardPort),
				 .Program = "client",
				 .Unit = "frame",
				 .BudgetMilliseconds = 1000.0f / 60.0f}
			);

		if (Settings.DeviceBridgePort >= 0) {
			std::string failure;
			if (!Devices.Start(
					{static_cast<uint16_t>(Settings.DeviceBridgePort), Settings.DeviceBridgeToken}, failure
				))
				ENGINE_ERROR("devices: {}", failure);
		}

		Running = true;
		return true;
	}

	bool Client::BeginContentDelivery() {
		if (Settings.ContentSources.empty() && Settings.ContentPublisherKey.empty()) {
			// Nothing was asked for. Not a failure - a game with its content
			// beside it in a game file needs no origin at all, and a server may
			// still say where content is once this client has connected, which is
			// what `AdoptContentDirectory` builds one for.
			return true;
		}

		// **A client about to connect may be told its root of trust**, so a
		// missing key here is "not yet" rather than "never". Refusing to start
		// would make redirect mode unreachable for exactly the deployment it is
		// for: a player who was given an address and nothing else. Nothing is
		// fetched in the meantime - `PumpContent` makes a client with no source, which
		// reads only what ships with the program - so the trust boundary is unchanged.
		if (Settings.ContentPublisherKey.empty() && ExpectsServerContent()) {
			ENGINE_INFO("content: waiting for the server to name a publisher key");
			return true;
		}

		return BuildContentClient(*ContentState);
	}

	bool Client::ExpectsServerContent() const {
		return !Settings.ConnectAddress.empty() || Settings.Browse || !Settings.RendezvousAddress.empty();
	}

	void Client::PressNamedElement(engine::ecs::Store &store) {
		if (ClickFrames == 0) {
			// Done. Nothing further is synthesised, so a run may carry on and a
			// person may still use the mouse.
			return;
		}

		if (ClickFrames > 0) {
			// **The release, two frames after the press.** `gui::Router` turns a
			// press into an `Activated` on the *release* over the same element,
			// which is what a button is - so a synthetic click that never let go
			// would light the button and never fire it.
			if (--ClickFrames == 0) {
				SDL_Event released{};
				released.type = SDL_EVENT_MOUSE_BUTTON_UP;
				released.button.button = SDL_BUTTON_LEFT;
				released.button.down = false;
				released.button.x = Input.State().MousePosition.X;
				released.button.y = Input.State().MousePosition.Y;
				Input.HandleEvent(released);
				ENGINE_INFO("click: released on frame {}", FramesDrawn);
			}
			return;
		}

		// **`gui::Resolved` and not a coordinate somebody wrote down.** The
		// layout pass is what decides where an element is, and asking anything
		// else would be a second answer that goes stale the first time a padding
		// moves.
		const engine::core::Name wanted(Settings.ClickElement);
		engine::core::Vector2 centre;
		engine::gui::CanvasTransform transform;
		bool screenCollector = false;
		bool found = false;

		store.Each<const engine::gui::Resolved>([&](engine::ecs::Entity element,
													const engine::gui::Resolved &resolved) {
			if (found || store.InstanceNameOf(element) != wanted) {
				return;
			}
			if (resolved.AbsoluteSize.X <= 0.0f || resolved.AbsoluteSize.Y <= 0.0f) {
				// Laid out to nothing. Pressing its centre would press
				// whatever is behind it and report a success that is not one.
				return;
			}
			centre = engine::core::Vector2{
				resolved.AbsolutePosition.X + resolved.AbsoluteSize.X * 0.5f,
				resolved.AbsolutePosition.Y + resolved.AbsoluteSize.Y * 0.5f,
			};
			static const engine::ecs::ClassId screenGui =
				engine::ecs::Classes::Find(engine::core::Name("ScreenGui"));
			for (engine::ecs::Entity above = element; above != engine::ecs::NULL_ENTITY;
				 above = store.ParentOf(above)) {
				if (store.Get<engine::gui::Layer>(above) != nullptr) {
					screenCollector = store.IsA(above, screenGui);
					if (const auto *foundTransform = store.Get<engine::gui::CanvasTransform>(above);
						foundTransform != nullptr) {
						transform = *foundTransform;
					}
					break;
				}
			}
			found = true;
		});

		if (!found) {
			return;
		}
		if (screenCollector) {
			// `Resolved` uses collector logical pixels while SDL receives window
			// coordinates. The collector transform is the sole conversion.
			centre = transform.Origin + centre * transform.Scale;
		}

		// Moved and then pressed, as a real pointer is: the router admits a
		// press on the element it is already over, so a press with no motion
		// before it is a press at wherever the pointer happened to be.
		SDL_Event moved{};
		moved.type = SDL_EVENT_MOUSE_MOTION;
		moved.motion.x = centre.X;
		moved.motion.y = centre.Y;
		Input.HandleEvent(moved);

		SDL_Event pressed{};
		pressed.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
		pressed.button.button = SDL_BUTTON_LEFT;
		pressed.button.down = true;
		pressed.button.x = centre.X;
		pressed.button.y = centre.Y;
		Input.HandleEvent(pressed);

		ENGINE_INFO(
			"click: pressed '{}' at {}, {} on frame {}",
			Settings.ClickElement,
			centre.X,
			centre.Y,
			FramesDrawn
		);
		ClickFrames = 2;
	}

	void Client::PumpSounds() {
		// **Every world learns the lengths, heard or not.** A sound's position and
		// its end are read by scripts on a machine with no device as well.
		const auto learn = [&](engine::world::WorldId id) {
			Universe_->Enter(id, [&](engine::ecs::Store &store) {
				engine::scene::PublishSoundLengths(store, Audible.Lengths());
			});
		};
		for (const engine::world::WorldId id : Simulated)
			learn(id);
		if (ReportedJoin) learn(Replicated);

		// **Runs with or without a device.** A null device drains the queue like
		// a real one, so a machine with no output still exercises every hop but
		// the last - which is the property that keeps this path from only working
		// on the developer's laptop.
		if (Sound == nullptr) {
			return;
		}
		if (Settings.DataFactory && DataAudio && DataFactory && Rendered.IsValid()) {
			const engine::world::DataFactoryReply clock =
				DataFactory->Inspect(Universe_->NameOf(Rendered).Text());
			if (DataAudioEpoch != 0 && DataAudioEpoch != clock.WorldEpoch) {
				// A restored universe has no matching mixer snapshot. Rebuild the
				// null device and stages before it may publish another observation.
				DataAudio->Clear(clock.InstanceId);
				Stages.clear();
				WeatherStages.clear();
				VideoStages.clear();
				Sound = std::unique_ptr<engine::audio::Device>(engine::audio::OpenNullDevice({}));
				if (Sound == nullptr) return;
				DataAudio->ResetTickClock(clock, Sound->Format().SampleRate);
			}
			if (DataAudioEpoch == 0) DataAudio->ResetTickClock(clock, Sound->Format().SampleRate);
			DataAudioEpoch = clock.WorldEpoch;
		}
		std::erase_if(Stages, [&](auto &entry) {
			const engine::world::WorldId world{entry.first};
			if (world == Replicated ||
				std::find(Simulated.begin(), Simulated.end(), world) != Simulated.end())
				return false;
			entry.second.Clear(Sound->Mixer());
			return entry.second.PendingCloses() == 0;
		});
		std::erase_if(WeatherStages, [&](auto &entry) {
			const engine::world::WorldId world{entry.first};
			if (world == Replicated ||
				std::find(Simulated.begin(), Simulated.end(), world) != Simulated.end())
				return false;
			return entry.second.Clear(Sound->Mixer());
		});

		// The listener is the composed camera's position, which is **last
		// frame's**. One frame of latency on an ear is inaudible; reading a live
		// camera out of a store here would be reading something a world is
		// writing, which is the whole reason the compositor exists.
		engine::core::Vector3 ear = Views.CameraFrame().Position;
		const engine::core::Vector3 right = Views.CameraFrame().RightVector();
		if (Settings.DataFactory && Rendered.IsValid()) {
			Universe_->Enter(Rendered, [&](engine::ecs::Store &store) {
				ear = DataFactoryListener(store, ear);
			});
		}
		if (const engine::world::WorldId heard = InterfaceWorld(); heard.IsValid())
			Universe_->Enter(heard, [&](engine::ecs::Store &store) { ear = ResolveListener(store, ear); });
		const uint32_t rate = Sound->Format().SampleRate;

		const auto sync = [&](engine::world::WorldId id) {
			if (!id.IsValid()) {
				return;
			}
			SoundStage &stage = Stages[id.Index];
			Universe_->Enter(id, [&](engine::ecs::Store &store) {
				stage.Sync(store, Sound->Mixer(), Audible, ear, rate, right);
				WeatherStages[id.Index].Sync(store, Sound->Mixer(), ear, Audible);
			});
		};

		for (const engine::world::WorldId id : Simulated) {
			sync(id);
		}

		// The server's world too, so a `Sound` the authority replicated is heard
		// on the client that received it. Nothing here distinguishes the two -
		// a replicated `Sound` row and a locally created one are the same rows,
		// which is what makes "made by a LocalScript, heard by that player alone"
		// fall out of replication rather than out of an audio rule.
		if (ReportedJoin) {
			sync(Replicated);
		}

		// Data-factory capture owns a null device. The client thread both posts
		// commands and advances its mixer, so copying this block cannot race an
		// SDL callback. The regular output path intentionally has no capture.
		if (!Settings.DataFactory || !DataAudio || !DataFactory || !Rendered.IsValid()) return;
		auto *nullDevice = dynamic_cast<engine::audio::NullDevice *>(Sound.get());
		if (nullDevice == nullptr) return;
		const engine::world::DataFactoryReply clock =
			DataFactory->Inspect(Universe_->NameOf(Rendered).Text());
		DataAudio->InvalidateUnless(clock);
		const std::vector<size_t> slices = DataAudio->AdvanceFrames(clock, nullDevice->Format().SampleRate);
		std::vector<AudioObservationSourceBinding> sources;
		std::string detail;
		bool labelled = false;
		Universe_->Enter(Rendered, [&](engine::ecs::Store &store) {
			const auto stage = Stages.find(Rendered.Index);
			labelled =
				stage != Stages.end() && stage->second.CollectObservationSources(store, sources, detail);
		});
		if (!labelled) {
			DataAudio->Clear(clock.InstanceId);
		}
		bool rendered = false;
		for (size_t index = 0; index < slices.size(); ++index) {
			const size_t frames = slices[index];
			engine::audio::SampleBuffer waveform(nullDevice->Format(), frames);
			const engine::audio::MixReport report = nullDevice->Mixer().Render(waveform);
			rendered = true;
			if (labelled &&
				!DataAudio->Publish(
					clock, nullDevice->Mixer(), waveform, report, sources, detail, index + 1 == slices.size()
				)) {
				ENGINE_WARN("data-factory audio observation unavailable: {}", detail);
			}
		}
		if (rendered) {
			Universe_->Enter(Rendered, [this](engine::ecs::Store &) {
				if (const auto stage = Stages.find(Rendered.Index); stage != Stages.end())
					stage->second.ConsumeObservationSources();
			});
		}
	}

	bool Client::BeginAudio() {
		// Image producers have no audio consumer or player mixer.
		if (Settings.PresentationSession != 0) return true;
		// Validate before opening the device so headless runs report file errors.
		std::shared_ptr<const engine::audio::SampleBuffer> decoded;
		if (!Settings.SoundPath.empty()) {
			std::ifstream file(Settings.SoundPath, std::ios::binary | std::ios::ate);
			if (!file) {
				ENGINE_ERROR("audio: cannot read {}", Settings.SoundPath.string());
				return false;
			}
			const std::streamoff size = file.tellg();
			file.seekg(0);
			std::vector<std::byte> bytes(static_cast<size_t>(std::max<std::streamoff>(0, size)));
			if (!bytes.empty()) {
				file.read(reinterpret_cast<char *>(bytes.data()), size);
			}

			// **The same decoder the delivery path uses**, picked from the
			// bytes rather than from the extension. A second decode path here
			// would be a second opinion about what a file is, and the two would
			// disagree the day one of them learned a format.
			const auto samples = DecodeAudio(bytes);
			if (!samples) {
				ENGINE_ERROR("audio: {} is not audio this engine decodes", Settings.SoundPath.string());
				return false;
			}
			decoded = std::make_shared<const engine::audio::SampleBuffer>(*samples);
		}

		// A window opens one whether or not a sound was asked for: a world's own
		// scripts will want it. Nobody listens to a headless run, and SDL waits
		// without a limit for a sound server that does not answer, so only
		// `--sound` opens one there.
		if (Settings.DataFactory)
			Sound = engine::audio::OpenNullDevice({});
		else if (!Settings.Headless || decoded)
			Sound = engine::audio::OpenDevice({});
		if (Sound == nullptr) {
			// Not a failure. A CI container has no sound server and a laptop
			// may have its output disabled; a game that refused to start
			// because it could not make a noise would be worse than a quiet
			// one.
			if (decoded) {
				ENGINE_WARN(
					"audio: '{}' decoded ({:.2f}s) but there is no output on this machine",
					Settings.SoundPath.string(),
					decoded->Seconds()
				);
			}
			return true;
		}
		if (Settings.DataFactory && DataAudio && DataFactory && Rendered.IsValid()) {
			const engine::world::DataFactoryReply clock =
				DataFactory->Inspect(Universe_->NameOf(Rendered).Text());
			DataAudio->ResetTickClock(clock, Sound->Format().SampleRate);
			DataAudioEpoch = clock.WorldEpoch;
		}
		if (!decoded) {
			return true;
		}

		// Convert once at load time, never on the device thread.
		auto &mixer = Sound->Mixer();
		const auto sample =
			std::make_shared<const engine::audio::SampleBuffer>(decoded->ConvertTo(Sound->Format()));

		// Keep a fader node for future master-volume control.
		const engine::audio::NodeId player = mixer.Commands().Allocate();
		const engine::audio::NodeId fader = mixer.Commands().Allocate();

		engine::audio::Command command;
		command.Kind = engine::audio::CommandKind::AddNode;
		command.Target = player;
		command.Node = engine::audio::NodeKind::Player;
		mixer.Commands().Post(command);

		command.Target = fader;
		command.Node = engine::audio::NodeKind::Fader;
		mixer.Commands().Post(command);

		command = {};
		command.Kind = engine::audio::CommandKind::Connect;
		command.Target = player;
		command.Second = fader;
		mixer.Commands().Post(command);

		command.Target = fader;
		command.Second = mixer.Graph().Output();
		mixer.Commands().Post(command);

		command = {};
		command.Kind = engine::audio::CommandKind::SetSound;
		command.Target = player;
		command.Sound = sample;
		mixer.Commands().Post(command);

		command = {};
		command.Kind = engine::audio::CommandKind::SetLooping;
		command.Target = player;
		command.Flag = true;
		mixer.Commands().Post(command);

		command = {};
		command.Kind = engine::audio::CommandKind::Play;
		command.Target = player;
		// Schedule against the sample clock for deterministic start timing.
		command.AtSample = mixer.Clock() + Sound->Format().SampleRate / 10;
		mixer.Commands().Post(command);

		ENGINE_INFO("audio: playing {} ({:.2f}s, looping)", Settings.SoundPath.string(), sample->Seconds());
		return true;
	}

	void Client::Shutdown() {
		if (InterfaceDeliveryDepth != 0) {
			InterfaceShutdownPending = true;
			return;
		}
		if (!InterfaceInput.DiscardBorrowed()) {
			InterfaceShutdownPending = true;
			return;
		}
		if (!InterfaceInput.Reset(Renderer)) {
			InterfaceShutdownPending = true;
			return;
		}
		InterfaceShutdownPending = false;
		InputProfiles.reset();
		CloseClientFrameObservation(*this, Renderer);
		// Stop dependants before renderer and SDL teardown.
		ControlServer.Stop();
		Devices.Stop();
		InputControlHook.reset();
		VisibilityObservationHook.reset();
		PhysicsObservationHook.reset();
		TemporalSampleHook.reset();
		RigExportHook.reset();
		DataAudioObservationHook.reset();
		SceneRenderingHook.reset();
		DataSceneHook.reset();
		DataScriptPackageHook.reset();
		DataCaptureHook.reset();
		ControlSurface.SetDataCaptureAvailabilityProvider({});
		if (DataCapture) {
			// The hook drain normally owns cancellation. Keep this fallback for work
			// admitted without an active capture hook.
			if (DataCapture->HasPending()) {
				DataCapture->CancelPending();
				DataCapture->Pump();
			}
			ENGINE_ASSERT(!DataCapture->HasPending());
		}
		DataFactoryLifecycleHook.reset();
		RenderGraphHook.reset();
		PermanentControlHooks.clear();
		ControlSurface.SetRenderGraphProvider({});
		if (DataCapture && DataCaptureDriverWorld.IsValid() && DataCaptureDriverTicket) {
			const std::string instance(Universe_->NameOf(DataCaptureDriverWorld).Text());
			DataCapture->Cancel(instance, *DataCaptureDriverTicket);
			for (size_t attempt = 0; attempt < 4 && DataCaptureDriverTicket; attempt++) {
				DataCapture->Pump();
				engine::script::DataCaptureBridgePoll poll;
				std::string detail;
				if (DataCapture->Poll(instance, *DataCaptureDriverTicket, poll, detail) &&
					client::data_capture_driver::Terminal(poll.Status) &&
					DataCapture->Release(instance, *DataCaptureDriverTicket, detail))
					DataCaptureDriverTicket.reset();
			}
		}
		for (const auto &[world, runtime] : Runtimes) {
			if (!runtime) continue;
			engine::script::HostCallback callback;
			Universe_->Enter(world, [&](engine::ecs::Store &store) {
				if (const auto *driver = store.Resource<engine::script::DataCaptureDriver>())
					callback = driver->Callback;
				store.RemoveResource<engine::script::DataCaptureDriver>();
			});
			if (callback.Valid()) runtime->Release(callback);
		}
		DataCaptureDriverCallback = {};
		if (DataCapture) {
			const bool discarded = DataCapture->DiscardTerminal();
			ENGINE_ASSERT(discarded);
			ControlSurface.PumpHooks();
			const auto hooks = ControlSurface.Hooks().Active();
			ENGINE_ASSERT(std::none_of(hooks.begin(), hooks.end(), [](const auto &hook) {
				return hook.Descriptor.Id == "client.data-capture";
			}));
			ENGINE_ASSERT(!DataCapture->HasOutstanding());
		}
		// The bridge owns renderer capture tickets. Tear it down while the renderer
		// still exists so a ticket that remained pending after the bounded drain is
		// cancelled by its one owner before device teardown.
		DataCapture.reset();
		Sound.reset();
		ContentState->Client.reset();

		PortalDrawing = nullptr;
		PortalNext.reset();
		DropPortalObservation();
		ContentState->Relay.reset();
		// A goodbye, so the server frees this slot now rather than at its timeout.
		if (Connection != nullptr) Connection->Disconnect(engine::core::Clock::Seconds());
		Connection.reset();
		if (Socket != nullptr) {
			Socket->Close();
			Socket.reset();
		}

		// **Every borrower of the device before the device.** `InterfacePass`
		// keeps a raw `SDL_GPUDevice *` it does not own and releases its atlas,
		// its buffers and its pipeline through it. Members are destroyed *after*
		// this body has run, so a teardown that took the device down here left
		// `~InterfacePass` releasing through a freed device - which is not a
		// crash but a lock taken on a mutex that no longer exists, and the
		// process hangs having already run, reported and returned 0.
		Interface.Shutdown();
		Interface.SetFontPackage({});
		DoorwayPackets.clear();
		AwayEye.reset();
		DoorwayImages.Clear(Renderer);
		if (PresentationLink && PortalImages) {
			PortalImages->Clear();
			(void)PresentationLink->PublishPresentationDirectory(Universe_->LocalPresentationDirectory());
		}
		PresentationLink.reset();
		PortalImages.reset();

		// **Not guarded by the window, and that guard was the reason nothing
		// caught the above.** Tearing the renderer down only when there was a
		// window gave headless a second teardown path that skipped the device
		// entirely, so `just client-smoke` exercised an order the shipped
		// windowed run never takes. One path, whether or not anybody is
		// watching it.
		DisplayedInterfaceSnapshot = 0;
		DisplayedInterfaceStatus = engine::render::SpatialSnapshotStatus::NotRequested;
		Debug.Shutdown();
		Renderer.Shutdown();
		Rumble.Stop();
		for (SDL_Gamepad *gamepad : Gamepads) {
			SDL_CloseGamepad(gamepad);
		}
		Gamepads.clear();
		for (SDL_Joystick *joystick : Joysticks) {
			SDL_CloseJoystick(joystick);
		}
		Joysticks.clear();
		NativeAccessibility.reset();
		if (Window) {
			SDL_DestroyWindow(Window);
			Window = nullptr;
		}

		// Paired with the unconditional `SDL_Init` in `Initialise`, which a
		// headless run also makes.
		SDL_Quit();

		FinishScreenshots();
		engine::parallel::Jobs::Stop();
	}

	bool Client::FindSession() {
		std::optional<network::SessionKey> key;
		if (!Settings.SessionSecret.empty()) {
			key = network::SessionKey::FromText(Settings.SessionSecret);
			if (!key) {
				key = network::SessionKey::FromPassphrase(Settings.SessionSecret);
			}
			if (!key) {
				ENGINE_ERROR("--session-key is neither 64 hex characters nor a passphrase");
				return false;
			}
		}

		std::optional<network::SessionId> wanted;
		if (!Settings.SessionIdText.empty()) {
			wanted = network::SessionId::Parse(Settings.SessionIdText);
			if (!wanted) {
				ENGINE_ERROR("--session-id is not 32 hex characters");
				return false;
			}
		}

		network::PresenceSettings presence;
		presence.Announce = false;
		presence.Discover = Settings.Browse;
		presence.RendezvousAddress = Settings.RendezvousAddress;
		presence.Protocol = engine::replication::PROTOCOL_VERSION;
		presence.Use = network::Purpose::Game;

		// The connector's socket, handed over so the punch lands on the port
		// the session will use. See `FindSession`'s declaration.
		Discovery = network::Presence::Open(presence, {}, std::nullopt, Socket.get());
		if (Discovery->Fault() != network::PresenceFault::None) {
			ENGINE_WARN("discovery: {}", network::Describe(Discovery->Fault()));
		}
		if (key) {
			// The directory holds the key so a private session on the subnet
			// verifies and lists as joinable; the reach below takes its own
			// copy for the poke.
			auto forTable = network::SessionKey::FromText(key->Text());
			if (forTable) {
				Discovery->Seen().Trust(std::move(*forTable));
			}
		}

		const bool reaching = Discovery->Rendezvousing() && wanted.has_value();
		if (reaching) {
			Discovery->Reach(*wanted, std::move(key), engine::core::Clock::Seconds());
		} else if (Discovery->Rendezvousing()) {
			// No id, so ask the point what it has. A private session is never
			// in that answer - reaching one needs its id, which is what the
			// host handed over with the key.
			Discovery->Browse(engine::core::Clock::Seconds());
		}
		if (!Settings.Browse && !Discovery->Rendezvousing()) {
			ENGINE_ERROR("--browse needs a subnet or --rendezvous needs an address; neither is usable");
			return false;
		}

		// The one blocking wait in this program, before the loop rather than
		// inside it. The connector does not exist yet, so nothing else is
		// draining the socket and the presence may take it whole.
		const double startedAt = engine::core::Clock::Seconds();
		const double deadline = startedAt + std::max(Settings.BrowseSeconds, 0.25);
		std::vector<std::byte> datagram;

		while (engine::core::Clock::Seconds() < deadline) {
			const double now = engine::core::Clock::Seconds();

			for (;;) {
				const engine::net::Transport::Inbound inbound = Socket->Receive(datagram);
				if (inbound.Status != engine::net::TransportStatus::Ok) {
					break;
				}
				// Anything that is not the discovery module's is dropped. There
				// is no server yet to have sent one, so a packet here is a
				// stray from a previous run or somebody probing the port.
				Discovery->Deliver(datagram, inbound.From, now);
			}
			Discovery->Pump(now);

			if (reaching) {
				if (Discovery->Reaching() == network::ReachState::Reached) {
					Settings.ConnectAddress = Discovery->Reached().Text();
					ENGINE_INFO("reached session {} at {}", wanted->Text(), Settings.ConnectAddress);
					return true;
				}
				if (Discovery->Reaching() == network::ReachState::Failed) {
					ENGINE_ERROR(
						"could not reach session {} through {}", wanted->Text(), Settings.RendezvousAddress
					);
					return false;
				}
			} else {
				for (const network::Listing &row : Discovery->Seen().Listings()) {
					if (!row.Joinable() || !row.Dial().IsValid()) {
						continue;
					}
					// Given a key, only a session that proves it holds the same
					// one. A public advert under the same name costs a stranger
					// one datagram and would otherwise be joined instead.
					if (!Settings.SessionSecret.empty() && !row.Authenticated) {
						continue;
					}
					if (wanted && row.Session.Session != *wanted) {
						continue;
					}
					if (!Settings.SessionName.empty() && row.Session.Name != Settings.SessionName) {
						continue;
					}
					Settings.ConnectAddress = row.Dial().Text();
					Advertised = row.Session.Transports;
					ENGINE_INFO(
						"found \"{}\" ({}, {}) at {}",
						row.Session.Name,
						network::Describe(row.Via),
						network::Describe(row.Session.Admits),
						Settings.ConnectAddress
					);
					return true;
				}
			}

			// A tenth of the beacon's interval: short enough that the first
			// announcement is acted on without waiting out a poll, long enough
			// that this is not a spin.
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}

		// Said out loud rather than falling through to single-player. A client
		// that meant to join and quietly ran the demo alone looks exactly like
		// a server that is broken.
		if (Discovery->Seen().Listings().empty()) {
			ENGINE_ERROR("no session found in {:.1f}s", Settings.BrowseSeconds);
		} else {
			ENGINE_ERROR(
				"{} session(s) found in {:.1f}s and none was joinable",
				Discovery->Seen().Listings().size(),
				Settings.BrowseSeconds
			);
		}
		return false;
	}

	bool Client::BeginConnecting() {
		InitialPortalViewsReady = false;
		const bool searching =
			Settings.ConnectAddress.empty() && (Settings.Browse || !Settings.RendezvousAddress.empty());
		if (Settings.ConnectAddress.empty() && !searching) {
			return true;
		}

		// Let the OS choose the client port so multiple clients can coexist.
		//
		// **Opened before the search, not after it.** The search punches on
		// this socket, and a hole punched on any other one is a hole to a port
		// the server will never send to.
		Socket = OpenSocket(0);
		if (Socket == nullptr) {
			ENGINE_ERROR("could not open a socket to connect from");
			return false;
		}

		if (searching && !FindSession()) {
			return false;
		}

		const std::optional<engine::net::Endpoint> server =
			engine::net::Endpoint::Parse(Settings.ConnectAddress);
		if (!server.has_value()) {
			ENGINE_ERROR("--connect '{}' is not a host:port", Settings.ConnectAddress);
			return false;
		}
		if (!Home) Home = HomeServer{*server, Settings.ServerKey};

		engine::world::WorldSettings world;
		world.Name = engine::core::Name(
			Settings.PresentationSession != 0 ? Settings.PresentationWorld : "client.replica"
		);
		world.TickRate = Settings.TickRate;

		Replicated = Universe_->Create(world);
		if (!Replicated.IsValid()) {
			ENGINE_ERROR("could not create the replicated world");
			return false;
		}

		std::shared_ptr<engine::script::Runtime> replicaScripts;
		const auto compute = Renderer.ComputeForWorld(std::string(world.Name.Text()));

		Universe_->Enter(
			Replicated,
			[this, &replicaScripts, &compute](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
				// The v0.2 refusal, used for what it was reserved for. A replica
				// that published to a bus would be telling the universe
				// something the server never said; the inbox still delivers,
				// which is how it receives.
				// **The two names are left empty and that is the answer here.**
				// A `--connect` client mirrors a world in another process, so
				// there is no local world for `Of` to name and one view for
				// `View` to tell apart - `client::SurveyWorlds` reads an empty
				// pair as "this world's own name is the one its panes carry",
				// which is what a single-replica process wants.
				store.SetResource(engine::world::Replica{});

				// **Said here rather than left to the first `Connector::Poll`,
				// because something now builds instances between the two.**
				// `BuildReplicatedWorld` opens a VM and installs `GuiService`,
				// and both of those ask the store whether minting is legal - an
				// authoritative index taken in the window before the connector
				// spoke would be one the server is also handing out. The
				// connector still sets it, idempotently, for a store it was
				// handed by some other route.
				store.SetAdoptOnly(true);

				// A replicated world simulates nothing: everything in it
				// arrived, and stepping it here would be this process
				// disagreeing with the authority once per tick. What this
				// installs is the `PreRender` half - the draw list and the
				// system that fills it - and, since v0.15, a VM whose scripts
				// are the ones this client may run out of somebody else's
				// world.
				//
				// **The rate the snapshot buffer measures its delay against is
				// the server's, and nothing on the wire carries it.** What is
				// passed is the rate this process was told to run at, which is
				// the same default both programs take. A disagreement is
				// absorbed by the buffer's own correction up to a few percent,
				// and past that shows as `replica.stalls` rather than as
				// something mysterious.
				engine::replication::InterpolationSettings interpolation;
				interpolation.TickRate = Settings.TickRate;
				engine::script::RuntimeLimits limits;
				limits.NodeGraphs = PipelineGraphHost(RenderingProfiles);
				limits.Compute = compute;

				replicaScripts = BuildReplicatedWorld(store, systems, interpolation, limits);
				if (replicaScripts) PendingReplicaLanguages.push_back({Replicated, limits});
			}
		);

		// **Named here, which is the whole of what `DeliverGuiEvents` needs.**
		// The scheduler holds a reference and drops it with the world - that is
		// the lifetime and it has not changed - but a VM nothing can *name* is
		// one no press can be handed to, which is the shape the demo path had
		// until v0.14 and the replicated path had until now.
		if (replicaScripts != nullptr) {
			Runtimes.emplace_back(Replicated, std::move(replicaScripts));
		}

		// **No transport flag, and there is not going to be one.** The connector
		// opens with QUIC and falls back if the server refuses; what a browse
		// heard is passed along so a datagram-only server costs no refusal at
		// all. `replication::ConnectorSettings::Advertised` carries the argument.
		engine::replication::ConnectorSettings connector;
		connector.Advertised = Advertised;
		connector.Quic.BytesPerTick = connector.Session.Link.BytesPerTick;
		if (!ClientIdentity) {
			std::array<std::byte, engine::assets::SigningKey::SEED_BYTES> seed{};
			if (Settings.PlayKey.empty()) {
				PlayKey key;
				if (!TakePlayKey(Settings.PlayKeyFolder, key)) return false;
				seed = key.Seed;
				ClientSeat = std::move(key.Seat);
			} else if (!ParseHex(Settings.PlayKey, seed)) {
				ENGINE_ERROR("client: --play-key is not {} hex characters", seed.size() * 2);
				return false;
			}
			ClientIdentity = engine::assets::SigningKey::FromSeed(seed);
			if (!ClientIdentity.has_value()) {
				ENGINE_ERROR("client: --play-key is not a usable Ed25519 seed");
				return false;
			}
			ENGINE_INFO("client play identity {}", ClientIdentity->Public().ToHex());
		}
		connector.ClientIdentity = &*ClientIdentity;
		if (!Settings.ServerKey.empty()) {
			connector.ServerIdentity = engine::assets::PublicKey::FromHex(Settings.ServerKey);
			if (!connector.ServerIdentity.has_value()) {
				ENGINE_ERROR("client: --server-key is not 64 hex characters");
				return false;
			}
		}

		Connection = std::make_unique<engine::replication::Connector>(
			*Socket, *server, engine::core::Clock::Seconds(), connector
		);
		Connection->OnTiming(engine::scene::SynchronizeWeatherClocks);
		Connection->OnUserState(engine::scene::AcceptWeatherClockUpdate);
		ResetPlayPresentation();

		// **Which player is this client's, which nothing else can tell it.**
		// `scene::LocalPlayer` cannot be replicated - a resource is one row and
		// the answer differs per client - so the host says it once over the user
		// channel. `game/Play.hpp` carries the whole argument.
		// **The relay is built with the connection and outlives every delivery
		// client made over it.** A rebuild replaces the fetcher; the routes
		// already in flight belong to the link, and replacing the thing they are
		// being assembled in would lose them mid-transfer.
		ContentState->RelayName = Settings.ConnectAddress;
		ContentState->Directories = 0;
		ContentState->Relay =
			std::make_unique<ContentLink>([connection =
											   Connection.get()](std::span<const std::byte> payload) {
				return connection->SendUser(payload, engine::core::Clock::Seconds());
			});

		ConnectedServer = *server;
		Connection->OnUserMessage([this](std::span<const std::byte> message) {
			ReceiveServerMessage(message);
		});

		if (Discovery != nullptr) {
			// The connector owns the drain from here. Rendezvous traffic keeps
			// arriving on this socket - the registration this client's peer is
			// repeating, and the pokes that keep the mapping alive - so it is
			// routed back rather than counted as a refusal.
			Connection->SetForeign(
				[this](std::span<const std::byte> datagram, const engine::net::Endpoint &from) {
					return Discovery != nullptr && Discovery->Deliver(datagram, from, DiscoveryNow);
				}
			);
		}

		ENGINE_INFO("connecting to {} from {}", server->Text(), Socket->Local().Text());
		return true;
	}

	bool Client::PumpTeleportFollow(double nowSeconds) {
		if (PendingHandoff) {
			const engine::game::TeleportHandoff handoff = std::move(*PendingHandoff);
			PendingHandoff.reset();
			const engine::net::Endpoint destination =
				RouteEndpoint(ConnectedServer, handoff.Address, handoff.Port);
			ENGINE_INFO("client: teleporting to '{}' at {}", handoff.Place, destination.Text());
			Teleport.Offer(
				handoff,
				{destination.Text(), handoff.Identity.ToHex()},
				{Settings.ConnectAddress, Settings.ServerKey},
				nowSeconds
			);
		}
		const std::optional<engine::game::PlayRoute> route = Teleport.Next(nowSeconds);
		if (!route) return false;
		Settings.ServerKey = route->ServerKey;
		PlayerOwed = true;
		if (Dial(route->Address)) return true;
		Teleport.Fail("the server could not be dialled");
		// The way back failed too, so this is now an ordinary lost session.
		if (!Teleport.Active()) PlanRedial(nowSeconds);
		return true;
	}

	size_t Client::WorldCount() const {
		return Universe_ ? Universe_->Worlds().size() : 0;
	}

	void Client::ReceiveServerMessage(std::span<const std::byte> message) {
		if (ReceivePlayPresentation(message)) return;
		if (Settings.PresentationSession == 0 && Shards.Hear(message, engine::core::Clock::Seconds())) return;
		engine::game::PlayerMotion motion;
		if (engine::game::DecodePlayerMotion(message, motion)) {
			Universe_->Enter(Replicated, [&](engine::ecs::Store &store) {
				(void)AcceptNativePlayerMotion(store, motion, SubmittedMoveTick);
			});
			return;
		}
		engine::game::PortalSessionMessage admission;
		if (engine::game::DecodePortalSession(message, admission) &&
			(Settings.PresentationSession != 0 || ReceivePortalSession(admission)))
			return;
		if (PlayerOwed && engine::game::DecodePortalSession(message, admission) &&
			admission.Kind == engine::game::PortalSessionKind::Refused && admission.Attempt == 1) {
			Teleport.Fail("the claim was refused: " + admission.Diagnostic);
			// Its place in the server it came from was taken meanwhile. Released
			// from the poll, because this runs inside the connection's own.
			if (!Teleport.Active()) AdmissionRefused = true;
			return;
		}
		const bool fresh = FreshAdmissionSent && engine::game::DecodePortalSession(message, admission) &&
						   admission.Kind == engine::game::PortalSessionKind::Ready && admission.Attempt == 1;
		engine::game::JoinNotice notice;
		if (fresh) notice.Player = admission.Player;
		if (fresh) {
			Teleport.Admitted();
			PlayerOwed = false;
		}
		if (fresh || engine::game::DecodeJoinNotice(message, notice)) {
			Universe_->Enter(Replicated, [notice, fresh, &admission](engine::ecs::Store &store) {
				store.SetResource(engine::scene::LocalPlayer{notice.Player});
				if (fresh) {
					if (const auto *replica = store.Resource<engine::world::Replica>()) {
						auto identity = *replica;
						identity.Of = engine::core::Name(admission.World);
						store.SetResource(identity);
					}
				}
			});

			ENGINE_INFO("client: this is player {}", notice.Player.Id);
			return;
		}

		bool remote = false;
		Universe_->Enter(Replicated, [&](engine::ecs::Store &store) {
			remote = engine::script::AcceptRemoteEvent(store, message);
		});
		if (remote) return;

		engine::script::TextChatMessage chat;
		if (engine::game::DecodeTextChatMessage(message, chat)) {
			Universe_->Enter(Replicated, [&chat](engine::ecs::Store &store) {
				engine::script::AcceptTextChatMessage(store, std::move(chat));
			});
			return;
		}

		engine::game::TeleportHandoff handoff;
		if (engine::game::DecodeTeleportHandoff(message, handoff)) {
			PendingHandoff = std::move(handoff);
			return;
		}

		bool teleport = false;
		Universe_->Enter(Replicated, [&](engine::ecs::Store &store) {
			teleport = engine::game::AcceptTeleportMessage(RuntimeOf(Replicated), store, message);
		});
		if (teleport) return;

		// **Where content is, said once at admission.** It cannot be
		// replicated for `LocalPlayer`'s reason and one more: the grant in it
		// names this session, so it is per client by construction.
		engine::game::ContentDirectory directory;
		if (engine::game::DecodeContentDirectory(message, directory)) {
			AdoptContentDirectory(*ContentState, directory);
			return;
		}

		// A relayed route, or somebody else's message on a shared channel.
		// Either way this is the last reader, so an unrecognised payload is
		// ignored rather than counted: the tag exists so that it is a
		// non-event.
		if (ContentState->Relay != nullptr) {
			(void)ContentState->Relay->Receive(message);
		}
	}

	engine::world::WorldId Client::InterfaceWorld() const {
		// Gated on the join rather than on the connection, because a `PlayerGui`
		// is a subtree of a `Player` and neither exists until the world has
		// arrived. Before that there is nothing there to lay out, and the local
		// scene's own interface is still the only one a person can press.
		if (ReportedJoin && Replicated.IsValid()) {
			return Replicated;
		}
		return Rendered;
	}

	void Client::AdoptReplicaLanguages() {
		std::erase_if(PendingReplicaLanguages, [this](const PendingReplicaLanguage &pending) {
			const auto entry =
				std::ranges::find_if(Runtimes, [&](const auto &item) { return item.first == pending.World; });
			if (entry == Runtimes.end() || !entry->second) return true;
			bool settled = false;
			std::shared_ptr<engine::script::Runtime> fresh;
			Universe_->Enter(pending.World, [&](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
				fresh = AdoptReplicaScriptLanguage(store, systems, pending.Limits, *entry->second, settled);
			});
			if (fresh) entry->second = std::move(fresh);
			return settled;
		});
	}

	engine::script::Runtime *Client::RuntimeOf(engine::world::WorldId world) {
		for (const auto &[id, runtime] : Runtimes) {
			if (id == world) {
				return runtime.get();
			}
		}
		return nullptr;
	}

	bool Client::EmulateDevice(std::string_view id, bool landscape, std::string &failure) {
		// Whatever the mouse held was on the screen this one replaces.
		if (!Device.Select(id, landscape, failure)) return false;
		Input.CancelSyntheticInput();
		Device.Mouse = {};
		Device.MouseHeld = false;
		if (Device.Active()) {
			const glm::vec2 size = Device.Size();
			Settings.Width = static_cast<int>(size.x);
			Settings.Height = static_cast<int>(size.y);
			if (Window != nullptr && !SDL_SetWindowSize(Window, Settings.Width, Settings.Height))
				ENGINE_WARN("device {}: could not size the window: {}", id, SDL_GetError());
		}
		PresentationInvalidated = true;
		return true;
	}

	void Client::SyncControls(const engine::world::WorldId world, const bool navigates) {
		const bool shown = Controls.IsOpen();
		if (!shown && InputProfiles == nullptr) return;
		bool found = false;
		if (world.IsValid()) {
			Universe_->Enter(world, [&](engine::ecs::Store &store) {
				auto *actions = engine::inputactions::ActionsOf(store);
				if (actions == nullptr) return;
				found = true;
				if (shown) {
					Controls.Speak(engine::inputactions::InputNames(store));
					if (navigates) {
						if (Actions.Fired(Action::ToggleSettings)) Controls.Leave(*actions);
						if (Actions.Fired(Action::SettingsUp)) Controls.Move(-1);
						if (Actions.Fired(Action::SettingsDown)) Controls.Move(1);
						if (Actions.Fired(Action::SettingsActivate)) Controls.Activate(*actions);
						if (Actions.Fired(Action::SettingsClear)) Controls.Reset(*actions);
					}
					Controls.Follow(*actions, !Input.State().Down.Any());
				}
				if (InputProfiles != nullptr)
					InputProfiles->Follow(store.Identity(), *actions, engine::core::Clock::Seconds());
			});
		}
		// The world went while its page was open.
		if (shown && !found) Controls.Close();
		if (shown) PresentationInvalidated = true;
	}

	void Client::WriteInput(engine::ecs::Store &store) {
		ENGINE_PROFILE_CAT("write input", engine::core::ProfileCategory::Engine);
		// Before the input, so a script that asks on its first frame reads the
		// emulated device.
		if (Device.Active()) {
			store.SetResource(Device.Profile());
		} else if (store.HasResource<engine::scene::DeviceProfile>()) {
			store.RemoveResource<engine::scene::DeviceProfile>();
		}

		auto *state = store.ResourceMutable<engine::scene::InputState>();
		if (state == nullptr) {
			return;
		}

		// **The behaviour is read back, not overwritten.** A script sets
		// `UserInputService.MouseBehavior` and the client applies it to the
		// window; copying the whole translator over the resource would throw
		// that away every frame. `scene::InputState` is the seam in both
		// directions - and since v0.19 it is the *only* place either field
		// lives. This used to mirror the pointer pair onto the client as it
		// passed, and it runs once per world per frame, so the window obeyed
		// whichever world was entered last. `PumpEvents` reads them from
		// `InterfaceWorld()` at the point of use instead.
		//
		// **Four values survive the overwrite, for two different reasons.** The
		// pointer mode and whether the cursor is drawn travel the other way - a
		// script writes them and the window obeys - and the two tap latches are
		// *older than this frame* by design: they are what a key or a button
		// pressed between two ticks is remembered in, and `Input.State()` only
		// knows about the frame it just read.
		const engine::scene::MouseBehavior wanted = state->Behaviour;
		const bool wantedIcon = state->MouseIconEnabled;
		const engine::scene::KeyBits taps = state->Pressed;

		// **The button latch survives for the key latch's reason**, and it was
		// the half that did not exist until something fired a shot: the
		// translator builds a state from the frame it just read, so a click
		// latched two frames ago and not yet consumed by a tick is in the
		// resource and nowhere else.
		const uint8_t buttonTaps = state->PressedButtons;
		const engine::scene::KeyBits typing = state->Typing;

		// A script's sensitivity, and the motion the frame's scripts have not
		// read yet, survive for the pointer mode's reason.
		const float sensitivity = state->MouseDeltaSensitivity;
		const engine::core::Vector2 unread = state->FrameMouseDelta;

		*state = Input.State();
		// While a TextBox has the keyboard, keys are typing: nobody moves, and
		// `InputBegan` reports them as taken.
		if (TextInputActive) state->TypeKeys(typing, Input.State().Previous);
		state->Behaviour = wanted;
		state->MouseIconEnabled = wantedIcon;
		state->Pressed = taps;
		state->PressedButtons = buttonTaps;
		state->MouseDeltaSensitivity = sensitivity;
		state->FrameMouseDelta = unread;

		// Latched here, where every frame is seen. This used to set a private
		// `PendingJump` on the client, which `SubmitMove` then had to merge back
		// in by hand - jump was the one key that did not travel through
		// `scene::InputState`. `LatchPresses` is that latch for every key, in
		// the state both the client and the studio already share.
		state->LatchPresses();

		if (auto *controllers = store.ResourceMutable<engine::scene::ControllerState>();
			controllers != nullptr) {
			uint32_t latched[engine::scene::MAX_CONTROLLERS] = {};
			for (size_t index = 0; index < engine::scene::MAX_CONTROLLERS; index++) {
				latched[index] = controllers->Slots[index].PressedButtons;
			}
			*controllers = Input.Controllers();
			for (size_t index = 0; index < engine::scene::MAX_CONTROLLERS; index++) {
				controllers->Slots[index].PressedButtons |= latched[index];
			}
			controllers->LatchPresses();
		}
		// The touch ring carries its own read counts, so a whole copy loses
		// nothing a script has not read.
		if (auto *touches = store.ResourceMutable<engine::scene::TouchState>(); touches != nullptr) {
			*touches = Input.Touches();
		}
		bool movable = true;
		if (WaitingForPortalViews() && store.Resource<engine::world::Replica>()) {
			// Both prediction and network input read this state. Camera look and zoom remain live.
			using engine::scene::KeyCode;
			for (const auto key :
				 {KeyCode::W,
				  KeyCode::A,
				  KeyCode::S,
				  KeyCode::D,
				  KeyCode::Up,
				  KeyCode::Down,
				  KeyCode::Left,
				  KeyCode::Right,
				  KeyCode::Space}) {
				state->Down.Set(key, false);
				state->Pressed.Set(key, false);
			}
			if (auto *controllers = store.ResourceMutable<engine::scene::ControllerState>()) {
				for (auto &slot : controllers->Slots) {
					slot.Axes[static_cast<size_t>(engine::scene::ControllerAxis::LeftX)] = 0;
					slot.Axes[static_cast<size_t>(engine::scene::ControllerAxis::LeftY)] = 0;
					slot.PressedButtons &= ~(1u << static_cast<uint8_t>(engine::scene::ControllerButton::A));
				}
			}
			// The rows above are what may be held, so nothing else may say otherwise.
			movable = false;
		}

		engine::inputactions::HardwareInput hardware;
		hardware.Sources[0].Devices = &Input.Devices().Devices();
		hardware.Sources[0].Events = Input.Devices().Events();
		hardware.Keyboard = movable;
		hardware.Gamepads = movable;
		hardware.Nanoseconds = SDL_GetTicksNS();
		engine::inputactions::FeedInputActions(store, hardware);
	}

	void Client::DriveRumble() {
		engine::inputactions::RumbleOrder order;
		if (const engine::world::WorldId world = InterfaceWorld(); world.IsValid()) {
			Universe_->Enter(world, [&](engine::ecs::Store &store) {
				auto *actions = engine::inputactions::ActionsOf(store);
				if (actions == nullptr) return;
				// Nobody plays behind the menu.
				if (Menu.IsOpen()) actions->StopRumbles();
				order = actions->Rumble();
			});
		}
		Rumble.Drive(Input.Devices(), order, SDL_GetTicksNS());
	}

	std::optional<uint64_t> Client::InputTickAt(uint64_t localTick) const {
		if (localTick < InputLocalEpoch) return {};
		const uint64_t elapsedTicks = localTick - InputLocalEpoch;
		if (elapsedTicks > std::numeric_limits<uint64_t>::max() - InputSequenceEpoch) return {};
		return InputSequenceEpoch + elapsedTicks;
	}

	void Client::SubmitMove(double nowSeconds) {
		if (Settings.PresentationSession != 0) return;
		if (Connection == nullptr || !Connection->Admitted()) {
			return;
		}

		engine::game::MoveInput move;
		uint64_t tick = 0;

		Universe_->Enter(Replicated, [this, &move, &tick](engine::ecs::Store &store) {
			// The authenticated source host forwards movement by transfer receipt
			// after its Player has retired, until native destination input takes over.
			const auto *local = store.Resource<engine::scene::LocalPlayer>();
			if (local == nullptr) return;
			const bool transferring = PortalNext && PortalNext->ProceedSent && !PortalNext->Refused;
			if (!transferring &&
				engine::scene::CharacterOf(store, local->Instance) == engine::ecs::NULL_ENTITY)
				return;

			// What the control script asked for this tick (`Player:Move`,
			// `Player:SetFacingDirection`, `Humanoid.Jump`), stamped with the
			// possession this view holds and the crossing it read the direction
			// against.
			move = engine::game::ReadLocalMove(store, local->Instance);

			tick = store.Time().Tick;
		});

		if (tick == 0) return;
		const auto inputTick = InputTickAt(tick);
		if (!inputTick) return;
		tick = *inputTick;

		// Send once per observed simulation tick, including still states. A client
		// that only spoke when its keys changed would leave a character walking for ever
		// after a dropped release - an input channel is unreliable by design,
		// and "still walking" is the failure a state-change protocol produces.
		if (tick != SubmittedMoveTick &&
			Connection->Submit(tick, engine::game::EncodeMoveInput(move), nowSeconds)) {
			// A frame of several ticks sends one move for them all.
			const uint64_t ticks =
				SubmittedMoveTick != 0 && tick > SubmittedMoveTick ? tick - SubmittedMoveTick : 1;
			SubmittedMoveTick = tick;
			if (ObservationEnabled(*this, Settings.CaptureSequence))
				CapturedSubmittedMoveDirection = {move.Direction.X, move.Direction.Y, move.Direction.Z};
			ENGINE_TRACE("move submitted at tick {}", tick);
			Universe_->Enter(Replicated, [&move, tick, ticks](engine::ecs::Store &store) {
				(void)RecordPortalPredictionInput(store, tick, move, store.Time().Delta);
				PredictLocalPlayerMove(store, move, store.Time().Delta, ticks);
			});
			SubmitOwned(move, tick, nowSeconds);
			SubmitLimbPose(tick, nowSeconds);

			// **Cleared once the tap is actually on the wire**, and not when it
			// was read. A submission that failed has not told the server
			// anything, and forgetting the jump there is the dropped press this
			// latch exists to prevent.
			Universe_->Enter(Replicated, [tick](engine::ecs::Store &store) {
				engine::scene::ConsumeLocalJump(store);
				engine::scene::NoteLocalEditsSent(store, tick);
				if (auto *input = store.ResourceMutable<engine::scene::InputState>(); input != nullptr) {
					input->ConsumeKeyTaps();
				}
				if (auto *controllers = store.ResourceMutable<engine::scene::ControllerState>();
					controllers != nullptr) {
					controllers->ConsumeTaps();
				}
			});
		}
	}

	void Client::SubmitOwned(const engine::game::MoveInput &move, uint64_t tick, double nowSeconds) {
		engine::replication::Delta claim;
		Universe_->Enter(Replicated, [&](engine::ecs::Store &store) {
			const auto *local = store.Resource<engine::scene::LocalPlayer>();
			const engine::ecs::Entity player = local == nullptr ? engine::ecs::NULL_ENTITY : local->Instance;
			if (!store.HasResource<engine::physics::OwnedStep>())
				store.SetResource(engine::physics::OwnedStep{});
			const std::span<const engine::ecs::Entity> stepped = engine::physics::StepOwned(
				store, *store.ResourceMutable<engine::physics::OwnedStep>(), player, move.Direction
			);
			if (stepped.empty()) return;
			const std::array<engine::core::Name, 2> state{
				engine::core::Name("scene.Transform"), engine::core::Name("scene.Motion")
			};
			claim = engine::replication::BuildSubmission(store, tick, stepped, state);
		});
		if (!claim.Components.empty()) (void)Connection->SubmitState(claim, nowSeconds);
	}

	void Client::SubmitLimbPose(uint64_t tick, double nowSeconds) {
		if (tick < SubmittedPoseTick + engine::game::LIMB_POSE_TICKS) return;
		std::vector<engine::physics::LimbPose> pose;
		Universe_->Enter(Replicated, [&pose](engine::ecs::Store &store) {
			if (const auto *local = store.Resource<engine::scene::LocalPlayer>())
				pose = engine::game::ReadLimbPose(store, local->Instance);
		});
		if (!pose.empty() && Connection->SendUser(engine::game::EncodeLimbPose(pose), nowSeconds))
			SubmittedPoseTick = tick;
	}

	void Client::PollServer(double nowSeconds, bool presentationReady) {
		PumpPortalObservation(nowSeconds);
		if (Discovery != nullptr) {
			// Before the connector's drain, so a rendezvous message routed out
			// of it is stamped with this tick rather than the previous one.
			DiscoveryNow = nowSeconds;
			Discovery->Pump(nowSeconds);
		}

		if (PumpTeleportFollow(nowSeconds)) return;
		if (Connection == nullptr) {
			if (ReconnectAt != 0.0 && nowSeconds >= ReconnectAt) {
				ReconnectAt = 0.0;
				const std::string address = Settings.ConnectAddress;
				ENGINE_INFO("client: redialling {} ({} attempt(s) left)", address, ReconnectsLeft);
				if (!Dial(address)) PlanRedial(nowSeconds);
			}
			return;
		}

		Universe_->Enter(Replicated, [this, nowSeconds](engine::ecs::Store &store) {
			std::optional<LocalPlayerPrediction> retainedPrediction;
			if (PortalNext && PortalNext->ProceedSent && !PortalNext->Refused) {
				const auto *local = store.Resource<engine::scene::LocalPlayer>();
				const auto *prediction = store.Resource<LocalPlayerPrediction>();
				if (local && prediction && prediction->Active &&
					engine::scene::PrepareCameraCharacterHold(store, local->Instance, prediction->Frame))
					retainedPrediction = *prediction;
			}
			Connection->Poll(store, nowSeconds);
			if (PortalNext && PortalNext->ProceedSent && !PortalNext->Refused && retainedPrediction &&
				engine::scene::ActivateCameraCharacterHold(store)) {
				const auto &held = *store.Resource<engine::scene::CameraCharacterHold>();
				retainedPrediction->Player = held.Player;
				retainedPrediction->Root = held.Root;
				store.SetResource(*retainedPrediction);
				if (auto *buffer = store.ResourceMutable<engine::replication::SnapshotBuffer>())
					buffer->Predict(held.Root);
			}

			ForgetReplicatedRows(store, Connection->Forgotten());
			Connection->ClearForgotten();

			// **Here, not in the render pass.** This instant is the one where
			// the store holds the tick the server described; a pass that only
			// ran when a frame was drawn would miss a received tick whenever
			// the frame rate dipped below the tick rate, and the buffer would
			// then be interpolating across gaps the network never produced.
			LandInShard(store);
			const uint64_t applied = Connection->Applied();
			RecordReplicatedTick(store, applied, Connection->PublicationRevision());
			if (const auto *native = store.Resource<NativePlayerPrediction>();
				native && native->Incarnation != 0) {
				if (const auto inputTick = ReconcileNativePlayerPrediction(
						store, Connection->Unconfirmed(), Connection->PredictionCoverage()
					))
					(void)Connection->AcknowledgePrediction(*inputTick);
			} else {
				ReconcileLocalPlayerPrediction(store, applied, Connection->Unconfirmed());
			}
			RecordLink(store, nowSeconds);
		});

		if (Settings.PresentationSession == 0 && !FreshAdmissionSent && Connection->Admitted()) {
			// A teleported client claims the player the destination holds for it;
			// the reply is the same `Ready` a fresh admission gets.
			FreshAdmissionSent = Connection->SendUser(Teleport.Admission(), nowSeconds);
		}

		// The exchange, before the world. A client that sat there with an empty
		// scene used to have one explanation; it now has two, and the log has to
		// say which - the handshake never finished, or it finished and the
		// snapshot has not arrived.
		if (!ReportedAdmission && (Connection->Admitted() || Connection->Rejected())) {
			ReportedAdmission = true;
			if (Connection->Admitted()) {
				ENGINE_INFO("admitted by {}, waiting for the world", Settings.ConnectAddress);
			} else {
				ENGINE_ERROR("the server at {} did not admit this client", Settings.ConnectAddress);
			}
		}

		// Once, on the tick it becomes true. A client that logged this every
		// frame would write six hundred lines a second saying the same thing.
		//
		// This is also where the replicated world starts being drawn, and the
		// reason it waits for the join is the channel's size: a view channel
		// allocates its slots once so that publishing never allocates, and the
		// only number this process has to size one with is what actually
		// arrived. Doubled, so a world that grows a little afterwards still
		// publishes; past that `Compositor::Publish` refuses and says so, which
		// beats a frame with holes in it.
		if (!ReportedJoin && Connection->Joined()) {
			ReportedJoin = true;
			ReconnectsLeft = Settings.ReconnectAttempts;

			size_t entities = 0;
			Universe_->Enter(Replicated, [this, &entities](engine::ecs::Store &store) {
				store.EachEntity([&entities](engine::ecs::Entity) { entities++; });
				engine::game::UnpackTeleportLuggage(store, Luggage);
			});
			// Shown once: a later redial of this server is not an arrival.
			Luggage.Gui.clear();

			Views.Track(Replicated, engine::core::Name("client.replica"), entities * 2);

			ENGINE_INFO("joined: {} entities at tick {}", entities, Connection->Applied());
			// What was said about the way here is soon old news.
			ToastUntil = std::min(ToastUntil, Clock.Now() + 5.0);
		}

		if (ReportedJoin)
			Universe_->Enter(Replicated, [this](engine::ecs::Store &store) {
				// Back where a failed teleport started, once its player has
				// replicated and there is somebody to tell.
				const auto *local = store.Resource<engine::scene::LocalPlayer>();
				if (local == nullptr || !store.Alive(local->Instance)) return;
				if (auto failure = Teleport.TakeFailure()) {
					failure->Player = local->Instance;
					engine::script::LogTeleportNotice(store, std::move(*failure));
				}
			});

		if (PumpShards(nowSeconds)) return;
		PumpPortalSuccessor(nowSeconds, presentationReady);
		PumpPortalCopies(nowSeconds);

		// **A lost session is released here, not left frozen.** A presentation
		// host is the exception: `PumpPresentationHost` ends that process on loss.
		// A refusal is final, and a server that never answers counts as one; a
		// session that was admitted and then died is redialled a bounded number of
		// times, each from a clean slate. Past either, only home is left to try.
		if (PresentationLink == nullptr && Connection != nullptr) {
			const bool refused = Connection->Rejected();
			const bool lost = Connection->Admitted() && !Connection->Live();
			if (AdmissionRefused) {
				// Watching a world with no player in it is not being back. Home may
				// have room; a full home is tried again.
				ENGINE_WARN("client: {} has no room to come back to", Settings.ConnectAddress);
				ReleaseSession();
				GoHome(nowSeconds);
				if (ReconnectAt == 0.0) PlanRedial(nowSeconds);
			} else if (refused || lost) {
				ENGINE_WARN(
					"client: session with {} {}",
					Settings.ConnectAddress,
					refused ? "was refused" : "was lost"
				);
				// Long enough to be read by somebody who looks up when no world comes, and
				// longer when nothing else will happen.
				constexpr double ADVICE_SECONDS = 20.0, LAST_WORD_SECONDS = 600.0;
				if (refused)
					ShowToast(
						Connection->Advice().empty() ? "The server did not answer, or did not let you in."
													 : Connection->Advice(),
						LAST_WORD_SECONDS
					);
				else if (ReconnectsLeft > 0)
					ShowToast("The connection to the server was lost. Trying again.", ADVICE_SECONDS);
				else
					ShowToast("The connection to the server was lost.", LAST_WORD_SECONDS);
				// A running teleport has its own way back.
				Teleport.Fail("the connection was lost");
				if (Teleport.Active()) return;
				ReleaseSession();
				if (lost)
					PlanRedial(nowSeconds);
				else
					GoHome(nowSeconds);
			}
		}
	}

	void Client::SubmitTeleportRequests(double nowSeconds) {
		if (Settings.PresentationSession != 0) return;
		if (Connection == nullptr || !ReportedJoin) {
			return;
		}

		Universe_->Enter(Replicated, [this, nowSeconds](engine::ecs::Store &store) {
			engine::game::SubmitTeleportRequests(store, [&](std::span<const std::byte> message) {
				return Connection->SendUser(message, nowSeconds);
			});
		});
	}

	void Client::SubmitRemoteEvents(double nowSeconds) {
		if (Settings.PresentationSession != 0) return;
		if (Connection == nullptr || !ReportedJoin) return;

		Universe_->Enter(Replicated, [this, nowSeconds](engine::ecs::Store &store) {
			engine::script::SubmitRemoteEvents(store, [&](std::span<const std::byte> message) {
				return Connection->SendUser(message, nowSeconds);
			});
		});
	}

	void Client::SubmitTextChat(double nowSeconds) {
		if (Settings.PresentationSession != 0) return;
		if (Connection == nullptr || !ReportedJoin) return;

		Universe_->Enter(Replicated, [this, nowSeconds](engine::ecs::Store &store) {
			std::vector<engine::script::TextChatSendRequest> sends =
				engine::script::TakeTextChatOutbox(store);
			for (size_t index = 0; index < sends.size(); index++) {
				const std::vector<std::byte> message = engine::game::EncodeTextChatSend(sends[index]);
				if (message.empty() || Connection->SendUser(message, nowSeconds)) continue;
				// No room on the link: the rest wait, in order, for the next frame.
				auto &outbox = engine::script::ReachTextChat(store).Outbox;
				outbox.insert(
					outbox.begin(), sends.begin() + static_cast<std::ptrdiff_t>(index), sends.end()
				);
				return;
			}
		});
	}

	void Client::SubmitToolActivations(double nowSeconds) {
		if (Settings.PresentationSession != 0) return;
		if (Connection == nullptr || !ReportedJoin) return;

		Universe_->Enter(Replicated, [this, nowSeconds](engine::ecs::Store &store) {
			const std::vector<engine::scene::ToolActivationRequest> uses =
				engine::scene::TakeToolActivationOutbox(store);
			for (size_t index = 0; index < uses.size(); index++) {
				if (Connection->SendUser(engine::game::EncodeToolActivation(uses[index]), nowSeconds))
					continue;
				// No room on the link: the rest wait, in order, for the next frame.
				auto &outbox = store.ResourceMutable<engine::scene::ToolActivationState>()->Outbox;
				outbox.insert(outbox.begin(), uses.begin() + static_cast<std::ptrdiff_t>(index), uses.end());
				return;
			}
		});
	}

	void Client::PumpEvents() {
		ENGINE_PROFILE("pump events");

		// Cleared before the pump, not after: an action fired during this
		// frame's events has to survive until something reads it.
		Actions.BeginFrame();

		// **The raw state beside the action layer, not instead of it.** `Actions`
		// maps a key to an *intent* the client acts on - F5 toggles the frame
		// graph - and this records what is *held*, which is what a game's own
		// scripts read. Two questions about one keyboard, and both want every
		// event.
		Input.BeginFrame();
		{
			// Finger positions arrive normalized; scale them into the window
			// units the mouse uses.
			int touchWidth = Settings.Width;
			int touchHeight = Settings.Height;
			if (Window != nullptr) (void)SDL_GetWindowSize(Window, &touchWidth, &touchHeight);
			Input.SetTouchSurface(
				engine::core::Vector2{static_cast<float>(touchWidth), static_cast<float>(touchHeight)}
			);
			Input.Advance(SDL_GetTicksNS());
		}

		// Control requests arrive after the previous event pump. Feed them into
		// this pump before the world reads input, including in headless mode.
		std::vector<engine::control::InputAutomationEvent> automated;
		automated.swap(DeferredControlRelease);
		std::vector<engine::control::InputAutomationEvent> fresh;
		fresh.swap(PendingControlInput);
		for (auto &event : fresh)
			automated.push_back(std::move(event));
		const engine::input::AutomationSurface surface = AutomationSurface();
		struct ClickPress {
			engine::control::InputAutomationKind Kind;
			std::string Name;
			SDL_Event Event;
		};
		std::vector<ClickPress> clicksThisPump;
		for (const auto &input : automated) {
			SDL_Event event{};
			engine::core::Vector2 pointer = ControlPointer.value_or(engine::core::Vector2{input.X, input.Y});
			if (!engine::input::BuildAutomationEvent(input, surface, pointer, event)) continue;
			if (input.Kind == engine::control::InputAutomationKind::MouseMove) ControlPointer = pointer;
			const bool click = input.State == engine::control::InputAutomationState::Click &&
							   (input.Kind == engine::control::InputAutomationKind::MouseButton ||
								input.Kind == engine::control::InputAutomationKind::Key);
			const std::string_view clickName =
				input.Kind == engine::control::InputAutomationKind::MouseButton ? input.Button : input.Key;
			auto previousClick =
				std::find_if(clicksThisPump.begin(), clicksThisPump.end(), [&](const ClickPress &prior) {
					return prior.Kind == input.Kind && prior.Name == clickName;
				});
			if (click && previousClick != clicksThisPump.end()) {
				// Two Click requests for one control in a pump need an up between
				// their downs. Keep the final up deferred for tick consumers.
				SDL_Event released = previousClick->Event;
				released.common.timestamp = SDL_GetTicksNS();
				if (input.Kind == engine::control::InputAutomationKind::MouseButton) {
					released.type = SDL_EVENT_MOUSE_BUTTON_UP;
					released.button.down = false;
				} else {
					released.type = SDL_EVENT_KEY_UP;
					released.key.down = false;
					released.key.mod = SDL_KMOD_NONE;
				}
				if (!SDL_PushEvent(&released)) {
					ENGINE_ERROR("control: could not queue input: {}", SDL_GetError());
					continue;
				}
			}
			const bool queued = SDL_PushEvent(&event);
			if (!queued) {
				ENGINE_ERROR("control: could not queue input: {}", SDL_GetError());
			}
			if (queued && click) {
				if (previousClick != clicksThisPump.end()) {
					std::erase_if(
						DeferredControlRelease, [&](const engine::control::InputAutomationEvent &pending) {
							return pending.Kind == input.Kind &&
								   (input.Kind == engine::control::InputAutomationKind::MouseButton
										? pending.Button == clickName
										: pending.Key == clickName);
						}
					);
					previousClick->Event = event;
				} else {
					clicksThisPump.push_back(ClickPress{input.Kind, std::string(clickName), event});
				}
				auto release = input;
				release.State = engine::control::InputAutomationState::Up;
				DeferredControlRelease.push_back(std::move(release));
			}
		}

		{
			// Emulated fingers, as the SDL events a touch screen sends: positions
			// normalized to the window, one touch device, the finger number as
			// its id. A tap lifts on the next input frame.
			std::vector<engine::control::TouchAutomationEvent> touches;
			touches.swap(DeferredControlLift);
			for (auto &touch : PendingControlTouch)
				touches.push_back(touch);
			PendingControlTouch.clear();
			for (const auto &touch : touches) {
				SDL_Event event{};
				engine::input::BuildAutomationTouch(touch, surface, event);
				if (!SDL_PushEvent(&event)) {
					ENGINE_ERROR("control: could not queue touch: {}", SDL_GetError());
					continue;
				}
				if (touch.Phase == engine::control::TouchAutomationPhase::Tap) {
					auto lift = touch;
					lift.Phase = engine::control::TouchAutomationPhase::Up;
					DeferredControlLift.push_back(lift);
				}
			}
		}

		const auto refreshFrameGraphCollection = [this]() {
			FrameGraph::SetEnabled(Settings.ShowFrameGraph || Debug.RecordsCpu() || Settings.RecordsSpans());
			HeapProfile::SetSamplingEnabled(
				Settings.ShowFrameGraph || Debug.IsOpen() || Settings.SamplesHeap()
			);
			FrameGraph::SetRecentKept(Settings.ShowFrameGraph);
			SystemWindow.Clear();
			CounterWindow.Clear();
			HeapSamples.Clear();
			ProfilerScroll = 0;
		};

		{
			// **The pump on its own.** `pump events` covered the poll and every
			// key it then acted on, and the poll is the half that can block on
			// the compositor - so a frame stalled by the window system and a
			// frame stalled by a keybinding doing work read as one number.
			// There is nothing worth a span inside `input` itself: `Actions` is
			// a bitset and a switch, and this is the cost of reaching it.
			ENGINE_PROFILE("poll events");

			SDL_Event event;
			while (SDL_PollEvent(&event)) {
				if (event.type == SDL_EVENT_LOCALE_CHANGED && !Settings.DataFactory)
					SystemLocale = PlatformLocale();
				if (event.type == SDL_EVENT_JOYSTICK_ADDED) {
					if (SDL_IsGamepad(event.jdevice.which)) {
						if (SDL_Gamepad *gamepad = SDL_OpenGamepad(event.jdevice.which); gamepad != nullptr) {
							Gamepads.push_back(gamepad);
							SDL_Event mapped = event;
							mapped.type = SDL_EVENT_GAMEPAD_ADDED;
							mapped.gdevice.which = event.jdevice.which;
							Input.HandleEvent(mapped);
						} else {
							ENGINE_WARN("could not open gamepad {}: {}", event.jdevice.which, SDL_GetError());
						}
					} else if (SDL_Joystick *joystick = SDL_OpenJoystick(event.jdevice.which);
							   joystick != nullptr) {
						Joysticks.push_back(joystick);
					} else {
						ENGINE_WARN("could not open joystick {}: {}", event.jdevice.which, SDL_GetError());
					}
				}
				if (event.type == SDL_EVENT_JOYSTICK_REMOVED) {
					std::erase_if(Gamepads, [&event](SDL_Gamepad *gamepad) {
						if (SDL_GetGamepadID(gamepad) != event.jdevice.which) return false;
						SDL_CloseGamepad(gamepad);
						return true;
					});
					std::erase_if(Joysticks, [&event](SDL_Joystick *joystick) {
						if (SDL_GetJoystickID(joystick) != event.jdevice.which) return false;
						SDL_CloseJoystick(joystick);
						return true;
					});
				}
				if (event.type == SDL_EVENT_WINDOW_EXPOSED || event.type == SDL_EVENT_WINDOW_SHOWN ||
					event.type == SDL_EVENT_WINDOW_RESTORED || event.type == SDL_EVENT_WINDOW_RESIZED ||
					event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
					PresentationInvalidated = true;
				}
				// **A span per event kind, because "poll events" being slow says
				// nothing about why.** The report is that this lags on user
				// input and on a window resize, and those are two different
				// mechanisms - a resize is a synchronous round trip to the
				// window system and a keystroke is not. One bar covering both
				// cannot tell them apart; naming each kind makes the expensive
				// one say its own name.
				//
				// `_STABLE`, so the name reaches the graph rather than the
				// fallback: the point is to read `window resized` in the bar and
				// not `event`.
				ENGINE_PROFILE_DYNAMIC_STABLE(
					"event", EventName(event.type), engine::core::ProfileCategory::Engine
				);

				bool debugPanelConsumedEvent = false;
				if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
					DebugPanelMouseCaptured = false;
				}
				if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT &&
					DebugPanelMouseCaptured) {
					DebugPanelMouseCaptured = false;
					debugPanelConsumedEvent = true;
				}
				if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT &&
					Window != nullptr && !Overlay.IsEmpty()) {
					int windowWidth = 0;
					int windowHeight = 0;
					(void)SDL_GetWindowSize(Window, &windowWidth, &windowHeight);
					if (windowWidth > 0 && windowHeight > 0) {
						engine::render::DebugPanelData visiblePanels;
						visiblePanels.ShowStatistics = Settings.ShowStatistics;
						visiblePanels.ShowNetwork = Settings.ShowNetwork;
						visiblePanels.Network.Connected = Connection != nullptr;
						visiblePanels.ShowFrameGraph = Settings.ShowFrameGraph;
						visiblePanels.TickRate = Settings.TickRate;
						visiblePanels.Scale = Overlay.GetWidth() >= 2400 ? 3 : 2;

						const int pixelX = static_cast<int>(
							event.button.x * static_cast<float>(Overlay.GetWidth()) /
							static_cast<float>(windowWidth)
						);
						const int pixelY = static_cast<int>(
							event.button.y * static_cast<float>(Overlay.GetHeight()) /
							static_cast<float>(windowHeight)
						);
						const engine::render::DebugPanelCloseAction action =
							engine::render::DebugPanelCloseAt(
								visiblePanels, Overlay.GetWidth(), Overlay.GetHeight(), pixelX, pixelY
							);
						switch (action) {
						case engine::render::DebugPanelCloseAction::Statistics:
							Settings.ShowStatistics = false;
							break;
						case engine::render::DebugPanelCloseAction::Network:
							Settings.ShowNetwork = false;
							break;
						case engine::render::DebugPanelCloseAction::FrameGraph:
							Settings.ShowFrameGraph = false;
							refreshFrameGraphCollection();
							break;
						case engine::render::DebugPanelCloseAction::None:
							break;
						}
						if (action != engine::render::DebugPanelCloseAction::None) {
							DebugPanelMouseCaptured = true;
							debugPanelConsumedEvent = true;
							PresentationInvalidated = true;
						}
					}
				}
				if (DebugPanelMouseCaptured &&
					(event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_WHEEL ||
					 event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)) {
					debugPanelConsumedEvent = true;
				}

				// The F9 panel takes what ImGui wants (a click on its window,
				// typing in its filters) before the game sees it.
				if (Debug.ProcessEvent(event)) debugPanelConsumedEvent = true;

				// A focused TextBox owns Escape: it releases the box, through the
				// gui router, rather than opening the menu.
				if (!debugPanelConsumedEvent && TextInputActive && event.type == SDL_EVENT_KEY_DOWN &&
					event.key.key == SDLK_ESCAPE && !Menu.IsOpen()) {
					Input.HandleEvent(event);
					continue;
				}

				// A chat line, a filter of the debug panel and a control that waits
				// for its new key all own the letters.
				Actions.SetTyping(TextInputActive || Debug.IsTypedIn() || Controls.Listening());
				Actions.SetProfilerKeys(
					Settings.ShowFrameGraph && !TextInputActive && !debugPanelConsumedEvent
				);
				Actions.HandleEvent(event);

				// Host close controls own their pointer gesture. Every other event
				// still reaches game input, even when Actions handled the same key,
				// unless the emulated device has no such input.
				if (!debugPanelConsumedEvent) {
					int width = Settings.Width;
					int height = Settings.Height;
					if (Window != nullptr && Device.Active())
						(void)SDL_GetWindowSize(Window, &width, &height);
					std::vector<SDL_Event> fingers;
					const bool taken = Device.Take(
						event, static_cast<float>(width), static_cast<float>(height), TextInputActive, fingers
					);
					for (const SDL_Event &finger : fingers)
						(void)Input.HandleSyntheticEvent(finger);
					if (!taken) Input.HandleEvent(event);
				}
			}
		}

		// **The pointer mode a script asked for, applied once it changes.**
		// `SDL_SetWindowRelativeMouseMode` is a system call and a window-manager
		// round trip on some platforms, so setting it every frame is a per-frame
		// cost to say what it already says. The compare is what makes it free.
		//
		// **Read out of the world that holds the input focus, not off a member.**
		// There is one window and one pointer, and `scene::InputState` is a
		// per-world resource - so the question "what does a script want the
		// pointer to do" only has an answer once somebody says *which* script.
		// `InterfaceWorld()` is that answer and is the same one the interface
		// layout, the router and `gui::Type` already use. A copy on the client
		// could not express it: `WriteInput` runs once per world per frame, so
		// `--worlds 2` and `--connect` both ended up obeying whichever world was
		// entered last. Root `AGENTS.md` rule 2.
		engine::scene::MouseBehavior pointerMode = engine::scene::MouseBehavior::Default;
		bool pointerIcon = true;
		std::string focusName;
		if (Window != nullptr && Universe_ != nullptr) {
			const engine::world::WorldId focus = InterfaceWorld();
			if (focus.IsValid()) {
				Universe_->Enter(focus, [&](engine::ecs::Store &store) {
					focusName = store.Name();
					if (const auto *state = store.Resource<engine::scene::InputState>(); state != nullptr) {
						pointerMode = state->Behaviour;
						pointerIcon = state->MouseIconEnabled;
						if (pointerMode != engine::scene::MouseBehavior::Default &&
							!state->IsButtonDown(engine::scene::MouseButton::Right) &&
							engine::gui::FreesMouse(store, InterfaceList.Commands()))
							pointerMode = engine::scene::MouseBehavior::Default;
					}
				});
			}
		}

		if (Window != nullptr && (pointerMode != AppliedPointerMode || pointerIcon != AppliedPointerIcon)) {
			// **Which world asked, not only what it asked for.** There is one
			// window and one pointer against a `scene::InputState` per world, so
			// the interesting half of this line is the name: a client obeying a
			// world the player is not standing in is what this used to do, and
			// nothing said so. `--type`'s toggle line is here for the same
			// reason - a system call nothing can observe afterwards needs a line
			// where it was made.
			ENGINE_INFO(
				"pointer: {} icon {} (asked by world '{}')",
				MouseBehaviorName(pointerMode),
				pointerIcon ? "on" : "off",
				focusName.empty() ? "none" : focusName
			);
			const bool relative = pointerMode == engine::scene::MouseBehavior::LockCenter;
			SDL_SetWindowRelativeMouseMode(Window, relative);

			// **`LockCurrentPosition` hides the pointer whatever
			// `MouseIconEnabled` says, and relative mode owns it outright.** The
			// two properties overlap and the mode is the stronger claim: a
			// drag-to-rotate wants the pointer gone and back where it started when
			// the drag ends, which is why it hides without warping where relative
			// mode would warp to the centre. `MouseIconEnabled` is what decides
			// every other case, which is the one Roblox uses it for - a cutscene
			// with the pointer free and invisible.
			const bool hidden =
				relative || pointerMode == engine::scene::MouseBehavior::LockCurrentPosition || !pointerIcon;
			if (hidden) {
				SDL_HideCursor();
			} else {
				SDL_ShowCursor();
			}

			AppliedPointerMode = pointerMode;
			AppliedPointerIcon = pointerIcon;
		}

		// The controls page has the menu's keys while it is shown.
		const bool controlsShown = Controls.IsOpen();
		if (!controlsShown && Actions.Fired(Action::ToggleSettings)) {
			Menu.Toggle();
			PresentationInvalidated = true;
		}

		MenuActions.clear();
		const engine::world::WorldId menuWorld = InterfaceWorld();
		if (Menu.IsOpen() && menuWorld.IsValid()) {
			Universe_->Enter(menuWorld, [this](engine::ecs::Store &store) {
				const auto actions = engine::gui::SettingsMenuActionsOf(store);
				MenuActions.assign(actions.begin(), actions.end());
				const auto locales = engine::gui::WorldLocalization(store).Locales();
				Menu.SetLocales({locales.begin(), locales.end()}, SystemLocale);
			});
			int width = Settings.Width, height = Settings.Height;
			if (Window != nullptr) SDL_GetWindowSizeInPixels(Window, &width, &height);
			Menu.SetUpscalers(
				UpscalerChoicesOf(Renderer),
				{static_cast<uint32_t>(std::max(width, 0)), static_cast<uint32_t>(std::max(height, 0))}
			);
		}

		if (Menu.IsOpen() && !controlsShown && Actions.Fired(Action::SettingsUp)) {
			Menu.Move(-1, MenuActions.size());
			PresentationInvalidated = true;
		}
		if (Menu.IsOpen() && !controlsShown && Actions.Fired(Action::SettingsDown)) {
			Menu.Move(1, MenuActions.size());
			PresentationInvalidated = true;
		}
		if (Menu.IsOpen() && !controlsShown && Actions.Fired(Action::SettingsActivate)) {
			const SettingsMenuActivation activated = Menu.Activate(Settings, MenuActions);
			if (activated.Result == SettingsMenuResult::Action) {
				if (engine::script::Runtime *runtime = RuntimeOf(menuWorld); runtime != nullptr) {
					runtime->DeliverSettingsMenuAction(activated.Action);
				}
			} else if (activated.Result == SettingsMenuResult::Controls) {
				Controls.Open();
			} else if (activated.Result == SettingsMenuResult::Quit) {
				Running = false;
			}
			PresentationInvalidated = true;
		}
		SyncControls(menuWorld, controlsShown);

		SyncLocale(engine::core::Clock::Seconds());

		// Scripts see the menu through `GuiService.MenuIsOpen`. Written when the
		// menu or the interface world changes, so each open and close is one
		// property change.
		if (menuWorld.IsValid() && (MenuOpenWorld != menuWorld || MenuOpenApplied != Menu.IsOpen())) {
			const bool open = Menu.IsOpen();
			Universe_->Enter(menuWorld, [open](engine::ecs::Store &store) {
				(void)engine::gui::SetMenuOpen(store, open);
			});
			MenuOpenWorld = menuWorld;
			MenuOpenApplied = open;
		}

		// A settings key is a host command, not game input. Releasing the raw
		// state also prevents a key held before opening the menu from continuing
		// to drive a character behind it. The page that waits for a new control has to
		// hear it.
		if (Menu.IsOpen() && !Controls.Listening()) {
			Input.ReleaseAll();
		}

		if (Actions.Fired(Action::ToggleScriptInput)) ScriptInput.Toggle(Clock.Now());
		DriveScriptInput();
		Devices.Serve(*Universe_, InterfaceWorld(), Clock.Now());

		if (Actions.Fired(Action::Quit)) {
			Running = false;
		}

		if (Actions.Fired(Action::ToggleStatistics)) {
			Settings.ShowStatistics = !Settings.ShowStatistics;
		}

		if (Actions.Fired(Action::ToggleNetwork)) {
			// **Refused rather than toggled when there is nothing to show.**
			// A client run without `--connect` has no link, and a network panel
			// full of zeroes reads as a link that is up and idle. Saying so once
			// beats a key that silently does nothing, which reads as a broken
			// binding.
			if (Connection == nullptr) {
				if (!ReportedNoNetwork) {
					ReportedNoNetwork = true;
					ENGINE_INFO(
						"{}: no network panel - this client was not given --connect",
						GetActionBinding(Action::ToggleNetwork)
					);
				}
			} else {
				Settings.ShowNetwork = !Settings.ShowNetwork;
			}
		}

		if (Actions.Fired(Action::ToggleFrameGraph)) {
			Settings.ShowFrameGraph = !Settings.ShowFrameGraph;
			refreshFrameGraphCollection();
		}

		// One at a time: a second F2 while the first is still in flight is
		// dropped rather than queued.
		if (Actions.Fired(Action::TakeScreenshot) && ScreenshotToken == 0) {
			ScreenshotRequested = true;
			PresentationInvalidated = true;
		}

		if (Actions.Fired(Action::ToggleDebugPanel)) {
			(void)Debug.Toggle(Renderer, Window);
			refreshFrameGraphCollection();
		}

		if (Actions.Fired(Action::ToggleWireframe)) {
			// **The renderer holds the one bit of state**, not `Settings` -
			// `Renderer::Wireframe()` is what the next `Render` call actually
			// reads, so asking it back here rather than keeping a second flag
			// in step is what keeps a panel that showed one from ever lying.
			Renderer.SetWireframe(!Renderer.Wireframe());
		}

		const auto tabCount = static_cast<int>(ProfilerTab::Count);
		if (Actions.Fired(Action::NextProfilerTab)) {
			Settings.Tab = static_cast<ProfilerTab>((static_cast<int>(Settings.Tab) + 1) % tabCount);
			ProfilerScroll = 0;
		}
		if (Actions.Fired(Action::PreviousProfilerTab)) {
			Settings.Tab =
				static_cast<ProfilerTab>((static_cast<int>(Settings.Tab) + tabCount - 1) % tabCount);
			ProfilerScroll = 0;
		}

		if (Actions.Fired(Action::ScrollProfilerUp)) {
			ProfilerScroll = std::max(0, ProfilerScroll - 4);
		}
		if (Actions.Fired(Action::ScrollProfilerDown)) {
			ProfilerScroll += 4;
		}

		// Clamped to what was recorded. Offering a depth past MAXIMUM_DEPTH
		// would suggest there is something deeper to reveal, and there is not:
		// nothing below it was ever stored.
		if (Actions.Fired(Action::DecreaseProfilerDepth) && ProfilerDepth > 0) {
			ProfilerDepth--;
		}
		if (Actions.Fired(Action::IncreaseProfilerDepth) && ProfilerDepth < FrameGraph::MAXIMUM_DEPTH) {
			ProfilerDepth++;
		}

		if (Actions.Fired(Action::NextProfilerStatistic)) {
			ProfilerStatistic = engine::core::StepFrameStatistic(ProfilerStatistic, 1);
		}
		if (Actions.Fired(Action::PreviousProfilerStatistic)) {
			ProfilerStatistic = engine::core::StepFrameStatistic(ProfilerStatistic, -1);
		}

		if (Actions.Fired(Action::WriteProfilerSnapshot)) {
			WriteSnapshot();
		}
		if (Actions.Fired(Action::WriteProfilerReport)) {
			WriteProfilerReport();
		}
	}

	int Client::CheckHeapGrowth() {
		if (Settings.HeapGrowthLimit <= 0.0) {
			return 0;
		}

		if (!HeapProfile::IsCompiledIn()) {
			// **Not silently passing.** A soak that cannot measure anything and
			// exits 0 is the worst outcome available: the check goes green
			// forever and nobody looks at it again.
			ENGINE_ERROR("--heap-growth-limit needs the allocator hooks. Configure MONO_HEAP_PROFILE=ON.");
			return EXIT_RUNAWAY_HEAP;
		}

		const double retained = HeapProfile::HistorySeconds();
		const double window = retained - Settings.HeapWarmupSeconds;
		if (window < MINIMUM_GROWTH_WINDOW_SECONDS) {
			ENGINE_ERROR(
				"heap: {:.0f}s of readings less a {:.0f}s warm-up leaves nothing to fit a slope to. Run "
				"for longer than {:.0f}s.",
				retained,
				Settings.HeapWarmupSeconds,
				Settings.HeapWarmupSeconds + MINIMUM_GROWTH_WINDOW_SECONDS
			);
			return EXIT_RUNAWAY_HEAP;
		}

		const std::vector<engine::core::HeapGrowth> runaway =
			HeapProfile::Runaway(Settings.HeapGrowthLimit, window);
		if (runaway.empty()) {
			ENGINE_INFO(
				"heap: steady over {:.0f}s - nothing climbing faster than {:.0f} B/s",
				window,
				Settings.HeapGrowthLimit
			);
			return 0;
		}

		for (const engine::core::HeapGrowth &entry : runaway) {
			ENGINE_ERROR(
				"heap: '{}' climbed {:.0f} B/s (fit {:.2f}) from {:.2f} MiB to {:.2f} MiB",
				entry.Path,
				entry.BytesPerSecond,
				entry.Fit,
				static_cast<double>(entry.FirstBytes) / (1024.0 * 1024.0),
				static_cast<double>(entry.LastBytes) / (1024.0 * 1024.0)
			);
		}
		ENGINE_ERROR("heap: {} tag(s) over the growth limit", runaway.size());
		return EXIT_RUNAWAY_HEAP;
	}

	void Client::RefreshHeapReport() {
		HeapTotals = HeapProfile::Totals();
		GpuHeapTotals = Renderer.MemoryStatistics();

		// A floor, so the tree is the subsystems worth a row rather than every
		// tag that ever held a string. The growth report keeps its own, higher
		// floor: a tag that never reaches a megabyte cannot be the leak that
		// matters, however convincing its slope.
		constexpr int64_t TREE_FLOOR = 16 * 1024;
		constexpr int64_t GROWTH_FLOOR = 256 * 1024;

		HeapRows = HeapProfile::TreeRows(TREE_FLOOR);
		HeapGrowth = HeapProfile::Growth(0.0, GROWTH_FLOOR);
		HeapHistory = HeapProfile::History();
		GpuHeapHistory.push_back(GpuHeapTotals.LiveBytes);
		if (GpuHeapHistory.size() > HeapHistory.size()) {
			GpuHeapHistory.erase(
				GpuHeapHistory.begin(), GpuHeapHistory.begin() + (GpuHeapHistory.size() - HeapHistory.size())
			);
		}
		if (Settings.ShowFrameGraph) {
			HeapSamples.Add({HeapTotals, engine::render::HeapFiguresOf(GpuHeapTotals), HeapRows});
		}
	}

	std::unique_ptr<engine::net::Transport> Client::OpenSocket(uint32_t salt) {
		return engine::net::Condition(
			engine::net::MakeUdpTransport(0), Settings.Network, engine::net::LinkEnd::Client, salt
		);
	}

	void Client::EachSocket(const std::function<void(engine::net::Transport *)> &visit) {
		visit(Socket.get());
		if (PortalNext) visit(PortalNext->Socket.get());
		if (PortalPrevious) visit(PortalPrevious->Socket.get());
		for (const auto &copy : PortalCopies)
			visit(copy->Socket.get());
		for (const auto &beside : ShardsBeside)
			visit(beside.Connection->Wire());
	}

	void Client::SimulateNetwork(const engine::net::NetworkProfile &profile) {
		Settings.Network.Profile = profile;
		ENGINE_INFO(
			"simulated network '{}': up {}; down {}",
			profile.Name,
			engine::net::Summarise(profile.Up),
			engine::net::Summarise(profile.Down)
		);
		EachSocket([&](engine::net::Transport *socket) {
			if (auto *conditions = engine::net::ConditionsOf(socket))
				conditions->SetProfile(profile, engine::net::LinkEnd::Client);
		});
	}

	void Client::InterruptNetwork(double seconds) {
		EachSocket([&](engine::net::Transport *socket) {
			if (auto *conditions = engine::net::ConditionsOf(socket)) conditions->Interrupt(seconds);
		});
	}

	void Client::RecordLink(const engine::ecs::Store &store, double nowSeconds) {
		if (!LinkRecord.Due(nowSeconds)) return;
		engine::replication::LinkSample sample = engine::replication::SampleOf(*Connection, nowSeconds);
		if (const auto *conditions = engine::net::ConditionsOf(Socket.get())) {
			sample.Arriving = conditions->Stats();
			sample.Leaving = conditions->OutboundStats();
		}
		if (const auto *prediction = store.Resource<LocalPlayerPrediction>())
			sample.Prediction = prediction->Totals;
		LinkRecord.Add(sample);
	}

	void Client::RecordFrameTiming(engine::render::PresentationSchedule::TimePoint stepStarted) {
		using Milliseconds = std::chrono::duration<double, std::milli>;
		if (!FrameTimingFile.is_open()) {
			FrameTimingFile.open(Settings.FrameTimings, std::ios::trunc);
			if (!FrameTimingFile) {
				ENGINE_ERROR("could not write frame timings to {}", Settings.FrameTimings.string());
				Settings.FrameTimings.clear();
				return;
			}
			FrameTimingFile << "frame,interval_ms,cpu_ms,gpu_ms,core_wait_ms\n";
			CoreWaitTimed = engine::core::CoreWaitNanoseconds();
			// The device time of each pass, beside the totals, so a run with no
			// panel open can still say which pass the GPU spent its frame on.
			std::filesystem::path passes = Settings.FrameTimings;
			passes += ".passes.csv";
			FramePassTimingFile.open(passes, std::ios::trunc);
			if (FramePassTimingFile)
				FramePassTimingFile << "frame,pass,gpu_ms\n";
			else
				ENGINE_ERROR("could not write pass timings to {}", passes.string());
		}
		const auto now = engine::render::PresentationSchedule::Clock::now();
		FrameTimingFile << FramesDrawn << ',';
		if (LastTimedFrame) FrameTimingFile << Milliseconds(now - *LastTimedFrame).count();
		FrameTimingFile << ',' << Milliseconds(now - stepStarted).count() << ',';
		if (!FramePassTimes) FramePassTimes.emplace(Renderer);
		if (FramePassTimes->Update()) {
			double milliseconds = 0.0;
			for (const auto &[pass, time] : FramePassTimes->Gpu()) {
				milliseconds += time;
				// Pass names, not ids: the file outlives the process.
				if (FramePassTimingFile)
					FramePassTimingFile << FramesDrawn << ',' << engine::core::Name::FromId(pass).Text()
										<< ',' << time << '\n';
			}
			FrameTimingFile << milliseconds;
		}
		// What other programs took of the interval, so a busy machine does not pass for a slow frame.
		const uint64_t waited = engine::core::CoreWaitNanoseconds();
		FrameTimingFile << ',' << static_cast<double>(waited - CoreWaitTimed) / 1e6 << '\n';
		CoreWaitTimed = waited;
		LastTimedFrame = now;
	}

	void Client::WriteSnapshot() {
		// Beside the binary rather than in the working directory, which is
		// wherever the launcher happened to be.
		const auto path = engine::core::Paths::Base() / "frame-graph-snapshot.txt";

		if (!FrameGraph::WriteSnapshot(path)) {
			// The overwhelmingly likely reason, and the one worth naming:
			// collection only retains while the panel is open, so F8 with F5
			// closed has nothing to write.
			ENGINE_WARN(
				"no snapshot written to {} - nothing retained. The frame graph only records "
				"while it is open, so press {} first.",
				path.string(),
				GetActionBinding(Action::ToggleFrameGraph)
			);
			return;
		}

		ENGINE_INFO(
			"snapshot: {} frame(s) over {:.2f}s written to {}",
			FrameGraph::HistoryFrames(),
			FrameGraph::HistorySeconds(),
			path.string()
		);
	}

	void Client::ShowToast(std::string text, double seconds) {
		ToastText = std::move(text);
		ToastUntil = Clock.Now() + seconds;
	}

	void Client::KeepFrameRows(std::span<const engine::core::Counter> counters) {
		Web.KeepCounters(counters);
		SystemWindow.Begin();
		Universe_->Enter(Rendered, [this](engine::ecs::Store &, engine::ecs::Scheduler &scheduler) {
			for (const auto &timing : scheduler.Timings())
				SystemWindow.Put(timing.Name, timing.Milliseconds, 1, true);
		});
		CounterWindow.Add(counters);
	}

	void Client::FollowUpdates(bool benchmarking) {
		using engine::core::DeltaProfile;
		const bool begins =
			!Settings.UpdatesReport.empty() && !UpdatesReporting && Clock.Now() >= Settings.UpdatesAfter;
		UpdatesReporting = UpdatesReporting || begins;
		DeltaProfile::SetEnabled(
			Settings.ShowFrameGraph || Debug.RecordsUpdates() || Web.IsRunning() || UpdatesReporting ||
			benchmarking || UpdatesAsked
		);
		// Another reader may have collected since the start, and the report leaves that out.
		if (begins) {
			UpdatesFrom = Clock.Now();
			DeltaProfile::Reset();
		}
	}

	void Client::WriteProfilerReport() {
		FrameGraph::Flush();
		engine::core::DeltaSample updates;
		engine::core::DeltaProfile::Read(updates);
		const engine::core::FrameWindow frames = FrameGraph::CopyRecent();
		const std::filesystem::path path = engine::core::NextFrameReportPath(
			engine::assets::ProfileDirectory(), "client", std::chrono::system_clock::now()
		);
		std::string failure;
		const bool saved = engine::core::WriteFrameReport(
			path,
			{.Program = "client",
			 .Frames = &frames,
			 .Systems = &SystemWindow,
			 .Counters = &CounterWindow,
			 .Heap = HeapProfile::IsCompiledIn() ? &HeapSamples : nullptr,
			 .Deltas = engine::core::DeltaProfile::IsEnabled() ? &updates : nullptr},
			failure
		);
		if (saved) {
			ENGINE_INFO("frame report of {} frame(s) written to {}", frames.Frames(), path.string());
			ShowToast("Saved " + path.string());
		} else {
			ENGINE_ERROR("frame report not saved: {}", failure);
			ShowToast("Frame report not saved, see the log");
		}
	}

	float Client::PresentationAlpha(engine::world::WorldId world) const {
		if (ObservationEnabled(*this, Settings.CaptureSequence) && Settings.CaptureAlpha)
			return *Settings.CaptureAlpha;
		return Universe_->AlphaOf(world);
	}

	void Client::PumpControl(std::chrono::nanoseconds patience) {
		ControlServer.Pump(
			[this](const std::string &line) {
				if (!Settings.DataFactory || !DataFactory || !Rendered.IsValid())
					return ControlSurface.Answer(line);
				const std::string answer = AnswerDataFactoryControlLine(
					*DataFactory,
					Universe_->NameOf(Rendered).Text(),
					[this, &line] { return ControlSurface.Answer(line); },
					[this](const engine::world::DataFactoryReply &) { PumpSounds(); }
				);
				(void)ReconcileDataFactoryWorlds();
				return answer;
			},
			patience
		);
	}

	void Client::Step() {
		if (InterfaceDeliveryDepth != 0) return;
		if (InterfaceShutdownPending) {
			Shutdown();
			return;
		}
		Renderer.PumpCompute();
		UpdateIterations++;
		const engine::render::PresentationSchedule::TimePoint presentationNow =
			engine::render::PresentationSchedule::Clock::now();
		const bool presentationDue = Presentations.Due(presentationNow);

		// Everything from here to EndFrame is one update's worth of spans. An
		// update that reaches presentation includes its preparation and submit;
		// the others show the simulation work that continued between images.
		//
		// **Opened before the wait rather than after it, which is what puts the
		// wait on the graph.** `Editor::Run` has done it this way since the
		// editor's own frame was found to be mostly invisible; the client kept
		// the older order and had the same hole. `WaitForFrame` blocks on the
		// display, so with vertical sync on it is the largest single thing in a
		// frame - and opening the frame after it meant the span was recorded
		// into no frame at all and dropped. A snapshot of a spinning cube
		// reported an 8.4 ms mean frame with `acquire swapchain` nowhere in it.
		//
		// `Idle` is the honest category for a thread that is asleep, which is
		// what lets the panel keep leading with busy time while the graph
		// accounts for the whole frame.
		FrameGraph::BeginFrame();

		// **A heap tag over the whole frame, and it is not a profiling scope.**
		// The frame is not a span - `BeginFrame`/`EndFrame` bound it instead -
		// so without this every allocation in the loop that no finer scope
		// covers lands in the same untagged pile as the process's static
		// initialisers. Separating "the loop is holding something" from "startup
		// held something" is most of what makes the tree readable.
		ENGINE_HEAP_SCOPE("client.frame");

		// **The display is waited for before the input is read**, for the reason
		// `Editor::Run` gives at length: the swapchain wait is most of a frame
		// with vertical sync on, and doing it after the pump means every frame is
		// drawn from input that is already a frame old. The client has the same
		// shape as the studio and had the same frame of delay in it.
		//
		// A failure means minimised or mid-resize. The result gates presentation
		// below after simulation and external services have continued.
		bool renderingActive = true;
		if (!Settings.Uncapped) {
			ENGINE_PROFILE_CAT("frame deadline", engine::core::ProfileCategory::Idle);
			renderingActive = Renderer.WaitForFrame();
		}

		const float wallDelta = Clock.Tick();
		// Reference sequences sample one declared simulation interval per due image.
		// Wall-driven catch-up would give separately captured scenes different ticks
		// whenever their render cost differs, even with a fixed presentation alpha.
		// A frame schedule replays the same variable intervals and stalls.
		float delta = wallDelta;
		if (ObservationEnabled(*this, Settings.CaptureSequence)) {
			delta = 0.0f;
			if (presentationDue && !Settings.CaptureFrameSchedule.empty()) {
				const auto &schedule = Settings.CaptureFrameSchedule;
				delta = schedule[CaptureScheduleIndex++ % schedule.size()];
			} else if (presentationDue) {
				delta = 1.0f / float(Settings.MaximumFrameRate == 0 ? 60 : Settings.MaximumFrameRate);
			}
		}

		{
			ENGINE_HEAP_SCOPE("client.events");
			PumpEvents();
		}

		if (ControlServer.IsRunning()) {
			PumpControl({});
			if (ControlHookClient.Follow(ControlServer.IsConnected(), *Universe_))
				engine::render::AskRenderHooks(Renderer, engine::core::HookConsumer::Control, {});
		}
		if (Settings.DataFactory) (void)ReconcileDataFactoryWorlds();
		auto allSystemsPaused = [this] {
			return DataFactory && Rendered.IsValid() &&
				   DataFactory->AllSystemsPaused(Universe_->NameOf(Rendered).Text());
		};
		bool factoryPaused = allSystemsPaused();
		const bool renderOnlyPending = DataFactoryRenderOnly.Pending();
		const bool capturePending = DataCapture != nullptr && DataCapture->HasPending();
		// Somebody waits for this frame, so it does not wait for the cadence.
		const bool frameWanted = renderOnlyPending || (capturePending && DataCapture->WantsFrame());
		ControlSurface.PumpHooks();
		auto failRenderOnly = [this](std::string detail) {
			const auto *request = DataFactoryRenderOnly.Request();
			if (request == nullptr || !DataFactory) return;
			(void)DataFactory->CompleteRenderOnly({
				.InstanceId = request->InstanceId,
				.OperationId = request->OperationId,
				.Submitted = false,
				.Detail = std::move(detail),
			});
			DataFactoryRenderOnly.Consume();
		};
		// A pending render-only operation owns exactly one static visual state.
		// Drop time accumulated before the pause even if the renderer later
		// refuses submission, rather than carrying it into a later normal frame.
		if (renderOnlyPending) ParticleDeltaSeconds = 0.0f;
		if (Sound != nullptr) (void)Sound->SetPaused(factoryPaused);
		if (!factoryPaused) {
			AnimationSeconds += delta;
			ParticleDeltaSeconds += delta;
			PresentationDeltaSeconds += delta;
		}

		// Input belongs to the update clock. Presentation used to write it just
		// before PreRender, which made an independently paced client leave every
		// intervening simulation tick reading the last presented state.
		const engine::world::WorldId inputReplica = ReportedJoin ? Replicated : engine::world::WorldId{};
		for (const engine::world::WorldId id : Simulated) {
			if (factoryPaused && id == Rendered) continue;
			Universe_->Enter(id, [this](engine::ecs::Store &store) { WriteInput(store); });
		}
		if (ReportedJoin) {
			Universe_->Enter(Replicated, [this](engine::ecs::Store &store) { WriteInput(store); });
		}

		// **Before the simulation and outside every pass.** Content becoming
		// visible mid-tick is `AGENTS.md` rule 5's desync, and content
		// registering mid-frame is an upload into a buffer a render pass may be
		// reading.
		{
			ENGINE_HEAP_SCOPE("client.content");
			PumpContent();
		}

		// Simulation and rendering advance at different rates, and this is
		// where they separate. The frame runs as fast as the display and the
		// GPU allow; the simulation runs a whole number of fixed steps, which
		// is often zero on a fast machine and several after a stall.
		//
		// A system therefore never sees a variable delta, so the same scene
		// behaves identically at 30 fps and 600 - and a recorded run replays.
		// RENDER_PIPELINE.md §14.
		{
			// The universe owns the accumulator now, so the world runs however
			// many fixed ticks it owes and the client no longer keeps a second
			// copy of the rate it is running at.
			ENGINE_PROFILE_CAT("simulation", engine::core::ProfileCategory::Simulation);
			Universe_->Tick(delta);
		}
		DriveRumble();
		// A replica's runtime starts before the server's scripts say which
		// language they are in; switch it, between ticks, once they have.
		AdoptReplicaLanguages();
		// Camera arms that left last frame through a mouth into another world
		// are cast there now, between ticks, for this frame's camera to read.
		ServeWormholeFarCasts(*Universe_);
		// A normal data-factory tick is a completed world boundary before queued
		// lifecycle work. Capture it now so a following pause or manual Step cannot
		// relabel its audio with a later scene state.
		if (!factoryPaused) AdvanceVideos(delta);
		if (Settings.DataFactory) PumpSounds();
		if (DataLifecycle) {
			for (;;) {
				const engine::script::DataLifecyclePumpResult lifecycle = DataLifecycle->PumpOne();
				if (!lifecycle.Processed) break;
				// A paused Step owns one completed world tick. Capture it before the
				// next queued request can mutate the same scene, so every waveform
				// record retains that exact tick's source state and clock.
				if (lifecycle.CompletedTick && Rendered.IsValid())
					AdvanceVideos(1.0 / std::max(1.0, Universe_->SettingsOf(Rendered).TickRate));
				if (lifecycle.CompletedTick || lifecycle.Restored) PumpSounds();
				if (lifecycle.PendingRenderOnly) break;
			}
		}
		if (DataCapture) DataCapture->Pump();
		factoryPaused = allSystemsPaused();
		if (DataAudio && DataFactory && Rendered.IsValid()) {
			DataAudio->InvalidateUnless(DataFactory->Inspect(Universe_->NameOf(Rendered).Text()));
		}
		// A ticket belongs to the world and VM which created it. Keep that owner
		// until the renderer accepts its terminal release, even if presentation
		// switches worlds while the cancellation is in flight.
		auto finishCaptureCancellation = [this] {
			if (!DataCaptureDriverCancelling || !DataCapture || !DataCaptureDriverTicket ||
				!DataCaptureDriverWorld.IsValid())
				return;
			const std::string instance(Universe_->NameOf(DataCaptureDriverWorld).Text());
			client::data_capture_driver::State state{
				DataCaptureDriverCallback,
				DataCaptureDriverTicket,
				DataCaptureDriverCancelling,
				DataCaptureDriverRuntime
			};
			const bool released = client::data_capture_driver::AdvanceCancellation(
				state,
				DataCaptureDriverCancelSent,
				[&](uint64_t ticket) { DataCapture->Cancel(instance, ticket); },
				[this] { DataCapture->Pump(); },
				[&](uint64_t ticket) {
					engine::script::DataCaptureBridgePoll poll;
					std::string detail;
					return DataCapture->Poll(instance, ticket, poll, detail) ? poll.Status : std::string{};
				},
				[&](uint64_t ticket) {
					std::string detail;
					return DataCapture->Release(instance, ticket, detail);
				}
			);
			DataCaptureDriverTicket = state.Ticket;
			DataCaptureDriverCancelling = state.Cancelling;
			if (!released) return;
			DataCaptureDriverCallback = {};
			DataCaptureDriverSnapshot.clear();
			DataCaptureDriverWorld = {};
			DataCaptureDriverRuntime = nullptr;
		};
		if (!factoryPaused && DataCaptureDriverTicket) DataCaptureDriverCancelling = true;
		finishCaptureCancellation();
		if (factoryPaused && DataFactory && DataCapture && Rendered.IsValid() &&
			!DataCaptureDriverCancelling) {
			engine::script::DataCaptureDriver driver;
			bool registered = false;
			Universe_->Enter(Rendered, [&](engine::ecs::Store &store) {
				if (const auto *stored = store.Resource<engine::script::DataCaptureDriver>();
					stored != nullptr) {
					driver = *stored;
					registered = driver.Callback.Valid();
				}
			});
			std::optional<engine::script::HostCallback> callback;
			if (registered) callback.emplace(driver.Callback);
			engine::script::Runtime *ownerRuntime = RuntimeOf(Rendered);
			client::data_capture_driver::State state;
			bool ownerCleanupPending = false;
			if (DataCaptureDriverWorld.IsValid() &&
				(DataCaptureDriverWorld != Rendered || DataCaptureDriverRuntime != ownerRuntime)) {
				if (DataCaptureDriverTicket) {
					DataCaptureDriverCancelling = true;
					finishCaptureCancellation();
					ownerCleanupPending = true;
				} else {
					DataCaptureDriverCallback = {};
					DataCaptureDriverWorld = {};
					DataCaptureDriverRuntime = nullptr;
				}
			}
			if (!ownerCleanupPending && !DataCaptureDriverCancelling) {
				DataCaptureDriverWorld = Rendered;
				DataCaptureDriverRuntime = ownerRuntime;
				state = {
					DataCaptureDriverCallback,
					DataCaptureDriverTicket,
					DataCaptureDriverCancelling,
					DataCaptureDriverRuntime
				};
				const std::optional<uint64_t> retainedTicket = state.Ticket;
				const auto registration =
					client::data_capture_driver::Transition(state, true, callback, nullptr, ownerRuntime);
				DataCaptureDriverCallback = state.Callback;
				DataCaptureDriverTicket = state.Ticket;
				DataCaptureDriverCancelling = state.Cancelling;
				if (registration == client::data_capture_driver::Action::Release && retainedTicket) {
					std::string detail;
					if (DataCapture->Release(Universe_->NameOf(Rendered).Text(), *retainedTicket, detail)) {
						DataCaptureDriverTicket.reset();
						DataCaptureDriverCancelling = false;
						DataCaptureDriverSnapshot.clear();
					} else {
						DataCaptureDriverTicket = retainedTicket;
						DataCaptureDriverCancelling = true;
						DataCaptureDriverCancelSent = false;
					}
				}
			}
			if (registered && !ownerCleanupPending && !DataCaptureDriverCancelling) {
				if (!DataCaptureDriverTicket) {
					const auto saved =
						DataFactory->Snapshot(Universe_->NameOf(Rendered).Text(), DataCaptureDriverSnapshot);
					if (saved.Status != engine::world::DataFactoryStatus::Ok)
						DataCaptureDriverSnapshot.clear();
				}
				if (!DataCaptureDriverSnapshot.empty()) {
					if (engine::script::Runtime *runtime = RuntimeOf(Rendered); runtime != nullptr) {
						engine::script::HostValue returned;
						engine::script::HostValue snapshotValue(engine::script::HostTag::String);
						snapshotValue.Text = DataCaptureDriverSnapshot;
						engine::script::HostValue ticketValue(engine::script::HostTag::Nil);
						if (DataCaptureDriverTicket) {
							ticketValue.Tag = engine::script::HostTag::String;
							ticketValue.Text = std::to_string(*DataCaptureDriverTicket);
						}
						const std::array arguments{std::move(snapshotValue), std::move(ticketValue)};
						const bool invoked = runtime->Invoke(driver.Callback, arguments, returned);
						engine::script::HostValue failed;
						state = {
							DataCaptureDriverCallback,
							DataCaptureDriverTicket,
							DataCaptureDriverCancelling,
							DataCaptureDriverRuntime
						};
						const std::optional<uint64_t> ticketBefore = state.Ticket;
						const auto action = client::data_capture_driver::Transition(
							state, true, callback, invoked ? &returned : &failed, ownerRuntime
						);
						DataCaptureDriverCallback = state.Callback;
						DataCaptureDriverTicket = state.Ticket;
						DataCaptureDriverCancelling = state.Cancelling;
						if (action == client::data_capture_driver::Action::Release && ticketBefore) {
							std::string detail;
							if (DataCapture->Release(
									Universe_->NameOf(Rendered).Text(), *ticketBefore, detail
								)) {
								DataCaptureDriverTicket.reset();
								DataCaptureDriverCancelling = false;
								DataCaptureDriverSnapshot.clear();
							} else {
								DataCaptureDriverTicket = ticketBefore;
								DataCaptureDriverCancelling = true;
								DataCaptureDriverCancelSent = false;
							}
						}
						if (action == client::data_capture_driver::Action::Invalid)
							ENGINE_WARN("data capture driver returned an invalid structured result");
					}
				}
			}
		}
		finishCaptureCancellation();
		if (Sound != nullptr) (void)Sound->SetPaused(factoryPaused);

		{
			// After the tick and before presentation, the same place the server
			// publishes from - so what the replica applied this frame is what
			// the frame draws, rather than being one frame stale for no reason.
			//
			// `Network` and not `ECS`: this is the socket being drained and
			// what came out of it being applied. It was ECS time because it
			// writes to a store, which put the link's cost in the same bar as
			// the systems and made a bad connection read as a slow game.
			ENGINE_PROFILE_CAT("replication", engine::core::ProfileCategory::Network);
			{
				ENGINE_PROFILE_CAT("replication.poll", engine::core::ProfileCategory::Network);
				PollServer(engine::core::Clock::Seconds(), renderingActive && presentationDue);
			}
			{
				ENGINE_PROFILE_CAT("replication.input", engine::core::ProfileCategory::Network);
				if (ReportedJoin && Replicated != inputReplica)
					Universe_->Enter(Replicated, [this](engine::ecs::Store &store) { WriteInput(store); });
			}

			// **After the poll, so a move is stamped with the tick this client
			// has just finished receiving** - a submission tagged with a tick
			// the server has not reached is one it rewinds against nothing.
			{
				ENGINE_PROFILE_CAT("replication.submit", engine::core::ProfileCategory::Network);
				SubmitMove(engine::core::Clock::Seconds());
				SubmitTeleportRequests(engine::core::Clock::Seconds());
				SubmitRemoteEvents(engine::core::Clock::Seconds());
				SubmitTextChat(engine::core::Clock::Seconds());
				SubmitToolActivations(engine::core::Clock::Seconds());
			}
			// Last, so that all of this frame leaves in this frame.
			if (Connection != nullptr) Connection->Advance(engine::core::Clock::Seconds());
		}

		// After the tick and the replica's apply, so what a script set this
		// frame is heard this frame rather than next. Before presentation
		// because presentation is where the frame stops being about state.
		{
			ENGINE_HEAP_SCOPE("client.sounds");
			if (!factoryPaused || Settings.DataFactory) PumpSounds();
		}

		// Beside the audio pump: neither is part of the tick, and a presence
		// update that landed a frame later on a slower machine changes nothing
		// a recorded run has to reproduce.
		{
			ENGINE_HEAP_SCOPE("client.discord");
			PumpDiscord(engine::core::Clock::Seconds());
		}

		// A hidden, minimised, or resizing window has no frame to consume. The
		// simulation, replication, content delivery, and audio above continue,
		// while PreRender and every GPU allocation below remain demand driven.
		// Headless rendering still returns true so captures and bounded runs keep
		// their existing behaviour.
		if (!renderingActive || (!presentationDue && !frameWanted)) {
			if (!renderingActive && renderOnlyPending)
				failRenderOnly("renderer did not provide a presentation frame");
			if (renderingActive && !presentationDue && !frameWanted &&
				(Settings.Uncapped || PresentationLink || (Settings.DataFactory && Settings.Headless)) &&
				Presentations.Rate() > 0) {
				// Keep simulation and services independent from a lower presentation
				// rate, but do not poll a future image deadline millions of times a
				// second. The short ceiling preserves sub-frame input and network
				// service while removing the busy spin.
				constexpr engine::render::PresentationSchedule::Clock::duration MAXIMUM_PRESENTATION_IDLE =
					std::chrono::milliseconds(1);
				const auto remaining =
					Presentations.Remaining(engine::render::PresentationSchedule::Clock::now());
				if (remaining > engine::render::PresentationSchedule::Clock::duration{}) {
					ENGINE_PROFILE_CAT("wait for presentation", engine::core::ProfileCategory::Idle);
					const auto idle = std::min(remaining, MAXIMUM_PRESENTATION_IDLE);
					// A request ends the sleep, or each one would cost its caller
					// up to a whole idle period.
					if (ControlServer.IsConnected())
						PumpControl(idle);
					else
						std::this_thread::sleep_for(idle);
				}
			}
			// While images are shown this pass is part of the next one, and so are
			// its counters where F5 lists them.
			FrameGraph::EndFrame(!renderingActive);
			ENGINE_PROFILE_FRAME();
			if (!renderingActive || !Settings.ShowFrameGraph) ClearCounters();
			return;
		}
		const float presentationDelta = PresentationDeltaSeconds;
		PresentationDeltaSeconds = 0.0f;
		PresentationOpportunities++;

		// **The requested size when there is no window to ask.** A headless run
		// still lays the panels out and still renders into an offscreen target
		// of this size, so the numbers have to come from somewhere - and
		// `--width`/`--height` is what a caller asked for.
		//
		// **Read before `PreRender` rather than after it**, which is where it
		// used to be. The debug panels are the obvious consumer and they are
		// resized below; `scene::SetViewportSize` is the one that made the
		// ordering matter, because `aim-surface-cameras` runs inside `PreRender`
		// and clamps every mirror's fit against a frustum built from it.
		int pixelWidth = Settings.Width;
		int pixelHeight = Settings.Height;
		if (Window != nullptr) {
			SDL_GetWindowSizeInPixels(Window, &pixelWidth, &pixelHeight);
		} else if (Device.Active()) {
			// With no monitor to bound it, the picture has the device's own pixels.
			const float ratio = Device.Selected().PixelRatio;
			pixelWidth = static_cast<int>(std::lround(static_cast<float>(pixelWidth) * ratio));
			pixelHeight = static_cast<int>(std::lround(static_cast<float>(pixelHeight) * ratio));
		}

		// **The window's logical size as well as its pixel one, because the
		// interface needs the first and the attachment is the second.** SDL
		// reports the pointer in logical units, so a canvas laid out in anything
		// else hit-tests one place and draws another; the texture the interface
		// lands in is pixels. On a display whose density is one they are the
		// same number, which is exactly why the difference went unnoticed.
		//
		// **Read every frame rather than taken from `Options`.** `Settings.Width`
		// is what the window was *asked* for at start-up and is never written
		// again - so every `UDim2` offset in the game, and every hit test, was
		// against the launch size for the rest of the session. The world has
		// always been drawn at the live size, so resizing the window stretched
		// the interface against a scene that had not stretched.
		int windowWidth = Settings.Width;
		int windowHeight = Settings.Height;
		if (Window != nullptr) {
			SDL_GetWindowSize(Window, &windowWidth, &windowHeight);
		}
		const engine::core::Vector2 points{static_cast<float>(windowWidth), static_cast<float>(windowHeight)};
		const ActiveScene *displayedActiveScene = nullptr;
		std::string displayedCameraTemporalId;
		std::vector<engine::render::DataCaptureObjectLabel> drawnObjectLabels;
		std::vector<engine::render::DataCaptureSemanticLabel> drawnSemanticLabels;
		std::vector<engine::render::DataCapturePartLabel> drawnPartLabels;
		bool drawnObjectLabelsValid = true;
		bool drawnSemanticLabelsValid = true;
		bool drawnPartLabelsValid = true;

		{
			// Once per frame, and separate from the tick because a client draws
			// one world while the rest keep simulating. This is the phase that
			// turns simulation state into something to draw, so it is the one
			// that interpolates.
			ENGINE_PROFILE_CAT("pre-render", engine::core::ProfileCategory::Simulation);

			// Every world, not only the one whose camera is used. A world that
			// is composited but not presented would publish the frame it built
			// last time it was, which is a world that appears frozen for a
			// reason nothing reports.
			// **Cleared once, before any world is asked.** `CollectSurfaceViews`
			// clears as well, but only the drawn world reaches it - a world that
			// returns early for want of a camera would otherwise leave the
			// previous frame's mirrors in the list, and the surface pass would
			// go on rendering a camera that is no longer in the scene.
			Surfaces.clear();
			Windowed = false;

			// Collection keys the snapshot by world and simulation revision. Keep
			// it until the rendered world either replaces it or fails to publish,
			// so render-rate frames between ticks reuse the same device inputs.
			bool particleFrameCollected = false;
			Lights.clear();
			RibbonVertices = {};
			RibbonRuns = {};
			RibbonFaces = nullptr;

			const auto installWorldPipeline = [&](engine::world::WorldId id) {
				// The command line's goes before anything the world says.
				engine::render::WorldFrame selected{Settings.RenderingProfile, {}, {}};
				if (Settings.Upscale.Method != engine::scene::Upscaler::Default)
					selected.Upscale = engine::scene::ClampedUpscaleOptions(Settings.Upscale);
				if (!selected.Profile.IsValid()) {
					const engine::core::Name setting = Universe_->SettingsOf(id).RenderingProfile;
					Universe_->Enter(id, [&](engine::ecs::Store &store) {
						selected = engine::render::WorldFrameOf(store, setting, Settings.Upscale);
					});
				}
				auto installed = std::find_if(
					InstalledWorldPipelines.begin(),
					InstalledWorldPipelines.end(),
					[id](const InstalledWorldPipeline &entry) { return entry.World == id; }
				);
				if (installed != InstalledWorldPipelines.end() && installed->Selection == selected) {
					return installed->Runtime;
				}
				const engine::core::Name runtime =
					engine::render::InstallWorldFrame(RenderingProfiles, Renderer, id.Index, selected);
				// Another frame may have the last one's name, and nothing else in the world moved.
				PresentationInvalidated = true;
				if (installed == InstalledWorldPipelines.end()) {
					InstalledWorldPipelines.push_back({id, selected, runtime});
				} else {
					*installed = {id, selected, runtime};
				}
				return runtime;
			};

			std::vector<ActiveSceneDemand> presentationDemand;
			presentationDemand.reserve(Simulated.size());
			for (const engine::world::WorldId id : Simulated) {
				if (factoryPaused && id == Rendered && !renderOnlyPending && !capturePending) continue;
				// **The size of what it is being drawn into has to arrive before
				// `Present`, for the same reason and in the same breath.**
				// `aim-surface-cameras` clamps
				// every mirror's fit against a frustum built from it, so a world
				// told after `Present` is a world whose mirrors were fitted to
				// last frame's window - and a world never told at all, which is
				// what this was, fits every mirror to a square screen and cuts
				// the reflection off left and right. See `scene::SetViewportSize`.
				//
				// **Every simulated world for the same reason input is**: a
				// world nobody is looking at still aims its mirrors, and one
				// that works only while it happens to be the drawn one is the
				// kind of difference nothing reports.
				// A frozen factory snapshot is byte-compared at the capture barrier.
				// Resizing it here would turn a read-only capture into a stale snapshot.
				if (!(factoryPaused && id == Rendered)) {
					Universe_->Enter(id, [pixelWidth, pixelHeight, points](engine::ecs::Store &store) {
						(void)engine::scene::SetViewportSize(
							store,
							static_cast<uint32_t>(pixelWidth),
							static_cast<uint32_t>(pixelHeight),
							points
						);
					});
				}
				if (!(factoryPaused && id == Rendered && !renderOnlyPending && !capturePending)) {
					presentationDemand.push_back({
						engine::world::Presentation{id, presentationDelta, PresentationAlpha(id)},
						installWorldPipeline(id),
					});
				}
			}

			// The one presentation barrier copies each active world's completed
			// packet on its stable lane. Nothing below reaches back into those
			// stores to rebuild a camera or a draw list.
			(void)ActiveScenes.Collect(
				*Universe_,
				presentationDemand,
				engine::core::Vector2{static_cast<float>(pixelWidth), static_cast<float>(pixelHeight)},
				factoryPaused && (renderOnlyPending || capturePending),
				&Views
			);

			const auto collectPresentation =
				[&](engine::world::WorldId id, engine::ecs::Store &store, const engine::core::Vector3 &eye) {
					// **The surface cameras, read from the world that owns
					// them.** All of them: the pipeline renders one offscreen
					// view per surface index since v0.8, so a room of
					// mirrored walls gets a working mirror per wall rather
					// than one wall's image projected across all four.
					(void)CollectSurfaceViews(store, Surfaces);

					// **Whether a wormhole mouth here leads to another world**,
					// asked while the world is open because that is the only
					// place it is cheap. It gates the far worlds' cube faces.
					std::vector<engine::scene::WormholeRoute> routes;
					engine::scene::GatherWormholeRoutes(store, routes);
					Windowed = !routes.empty();

					PipelineSelected = installWorldPipeline(id);

					// **The particles, from the world being drawn and only
					// that one.** A batch is a span into this world's pool;
					// see `Client.hpp` for why a second world's cannot be
					// appended to the same list.
					(void)engine::render::CollectParticleBatches(store, Particles);
					particleFrameCollected = true;

					// **The ribbons are taken as spans rather than copied**,
					// which is safe for the frame and only for the frame:
					// the next frame that comes by here refills the buffer, and
					// `Render` is called before that.
					(void)engine::effects::BuildRibbons(store, eye, float(store.Time().Elapsed));
					RibbonVertices = engine::effects::RibbonStream(store);
					RibbonRuns = engine::effects::RibbonRuns(store);
					RibbonFaces = engine::effects::RibbonFaces(store);

					// **Ordered from the eye, which is why this needs the
					// camera and the two above do not.** The renderer takes
					// sixteen lights and a world may hold any number; which
					// sixteen is a scene question and distance is the answer
					// that is right more often than it is wrong.
					(void)engine::render::CollectLights(store, eye, Lights);
				};

			// Makes one collected packet the displayed game view.
			const auto showScene = [&](const ActiveScene &scene) {
				displayedActiveScene = &scene;
				drawnObjectLabels = scene.Frame->ObjectLabels;
				drawnSemanticLabels = scene.Frame->SemanticLabels;
				drawnPartLabels = scene.Frame->PartLabels;
				drawnObjectLabelsValid = scene.Frame->ObjectLabelsValid;
				drawnSemanticLabelsValid = scene.Frame->SemanticLabelsValid;
				drawnPartLabelsValid = scene.Frame->PartLabelsValid;
				Surfaces.assign(scene.View.Surfaces.begin(), scene.View.Surfaces.end());
				Windowed = scene.Frame->CrossWorld;
				RibbonVertices = scene.View.RibbonVertices;
				RibbonRuns = scene.View.RibbonRuns;
				RibbonFaces = scene.View.RibbonFaces;
				Lights.assign(scene.View.Lights.begin(), scene.View.Lights.end());
				particleFrameCollected = true;
				PipelineSelected = installWorldPipeline(scene.World);
			};

			for (const auto &scene : ActiveScenes.Scenes()) {
				if (scene.World == Rendered) {
					// Kept for the replicated view below, which has no camera of its own.
					ComposedFrame = scene.View.CameraFrame;
					ComposedCamera = scene.View.Camera;
					displayedCameraTemporalId = scene.View.CameraTemporalId;
					if (!ReportedJoin) {
						showScene(scene);
					}
				}
				// A scene whose rows the collect already copied into its channel.
				if (scene.Published) continue;
				Views.Publish(
					scene.World,
					scene.View.CameraFrame,
					scene.View.Camera,
					scene.Frame->Rows,
					scene.Frame->Tick,
					PresentationAlpha(scene.World),
					scene.Frame->Joints,
					scene.Frame->InstanceRevision,
					&scene.Frame->Written
				);
			}
			// A paused data-factory world deliberately skips PreRender. Keep its
			// current-tick fallback without reopening ordinary presented worlds.
			if (!ReportedJoin && displayedActiveScene == nullptr) {
				Universe_->Enter(Rendered, [&](engine::ecs::Store &store) {
					engine::core::CFrame frame = ComposedFrame;
					engine::scene::Camera camera = ComposedCamera;
					bool hasCamera = false;
					std::optional<engine::scene::PictureAtTick> still;
					if (factoryPaused) still.emplace(store);
					const std::optional<PausedDataFactoryPresentation> paused =
						factoryPaused ? PublishPausedDataFactoryPresentation(store, Views, Rendered)
									  : std::nullopt;
					if (paused) {
						frame = paused->Frame;
						camera = paused->Camera;
						hasCamera = true;
						drawnObjectLabels = paused->ObjectLabels;
						drawnSemanticLabels = paused->SemanticLabels;
						drawnPartLabels = paused->PartLabels;
						drawnObjectLabelsValid = paused->ObjectLabelsValid;
						drawnSemanticLabelsValid = paused->SemanticLabelsValid;
						drawnPartLabelsValid = paused->PartLabelsValid;
					} else if (const auto *active = store.Resource<engine::scene::ActiveCamera>();
							   active != nullptr && store.Alive(active->Entity)) {
						const auto *placement = store.Get<engine::scene::Transform>(active->Entity);
						const auto *lens = store.Get<engine::scene::Camera>(active->Entity);
						if (placement != nullptr && lens != nullptr) {
							frame = placement->Frame;
							camera = *lens;
							hasCamera = true;
						}
					}
					if (hasCamera) {
						ComposedFrame = frame;
						ComposedCamera = camera;
						if (const auto *active = store.Resource<engine::scene::ActiveCamera>();
							active != nullptr && store.Alive(active->Entity))
							displayedCameraTemporalId =
								CameraTemporalId(Universe_->NameOf(Rendered), store, active->Entity);
					}
					collectPresentation(Rendered, store, frame.Position);
				});
			}
			if (!particleFrameCollected) {
				Particles.Clear();
			}

			// The replicated world, once it has joined and been given a
			// channel. Presented like any other world - `PreRender` is where
			// deriving what to draw belongs, whoever owns the simulation.
			//
			// **It is looked at through this client's own camera**, because a
			// replica has none: a camera is an entity, and an authoritative
			// entity minted in a replica collides exactly with one the server
			// minted, which is what `Store::SetAdoptOnly` refuses. A local row
			// in a replicated world is safe - `Store::CreatePredicted` mints
			// from a range the server never allocates from - and since v0.8
			// something does own it: `AimReplicaViewer` puts a predicted camera
			// in the replica and names it `ActiveCamera`.
			//
			// **Before `Present`, because `PreRender` is where the mirrors are
			// aimed.** `aim-surface-cameras` reads `ActiveCamera` and reflects
			// through it, so setting the eye afterwards would aim every mirror
			// at where the client stood last frame.
			if (ReportedJoin) {
				Universe_->Enter(
					Replicated, [this, pixelWidth, pixelHeight, points](engine::ecs::Store &store) {
						// The source rig can retire before destination admission finishes.
						// Keep its last eye in that gap instead of borrowing the local demo's.
						if (!PortalNext || !PortalNext->Camera)
							// The local demo fits its far plane to its own bounds. That lens
							// must not become the network character's persistent camera lens.
							(void)AimReplicaViewer(store, ComposedFrame, engine::scene::Camera{});

						// **After `AimReplicaViewer` and not before it**, because
						// that call writes a whole `ActiveCamera` out when it mints
						// the viewer, and `SetResource` replaces rather than merges.
						// See `scene::SetViewportSize`.
						(void)engine::scene::SetViewportSize(
							store,
							static_cast<uint32_t>(pixelWidth),
							static_cast<uint32_t>(pixelHeight),
							points
						);
					}
				);

				Universe_->Present(Replicated, presentationDelta, PresentationAlpha(Replicated));

				Universe_->Enter(Replicated, [&](engine::ecs::Store &store) {
					const auto *list = store.Resource<engine::render::DrawList>();
					if (list == nullptr) {
						return;
					}

					// **Read back rather than assumed**, which folds two cases
					// into one: with no character the replica's camera *is*
					// `ComposedFrame`, because that is what `AimReplicaViewer`
					// just put there, and with one it is where the player is
					// standing. Publishing the composed frame unconditionally
					// was the version that showed the local scene's viewpoint
					// over the server's world.
					engine::core::CFrame frame = ComposedFrame;
					engine::scene::Camera lens = ComposedCamera;

					if (const auto *active = store.Resource<engine::scene::ActiveCamera>()) {
						const auto *placement = store.Get<engine::scene::Transform>(active->Entity);
						const auto *found = store.Get<engine::scene::Camera>(active->Entity);
						if (placement != nullptr && found != nullptr) {
							frame = placement->Frame;
							lens = *found;
						}
					}

					// The replica takes the packet the local world takes, so its
					// particle fields, weather and lights reach the view too.
					if (const ActiveScene *scene = ActiveScenes.CollectSeparate(
							store,
							Replicated,
							Universe_->NameOf(Replicated),
							installWorldPipeline(Replicated),
							engine::core::Vector2{
								static_cast<float>(pixelWidth), static_cast<float>(pixelHeight)
							}
						)) {
						displayedCameraTemporalId = scene->View.CameraTemporalId;
						showScene(*scene);
						Views.Publish(
							Replicated,
							scene->View.CameraFrame,
							scene->View.Camera,
							scene->Frame->Rows,
							scene->Frame->Tick,
							store.Time().Alpha,
							scene->Frame->Joints,
							scene->Frame->InstanceRevision,
							&scene->Frame->Written
						);
						return;
					}

					collectPresentation(Replicated, store, frame.Position);
					drawnObjectLabels = list->ObjectLabels;
					drawnSemanticLabels = list->SemanticLabels;
					drawnPartLabels = list->PartLabels;
					drawnObjectLabelsValid = list->ObjectLabelsValid;
					drawnSemanticLabelsValid = list->SemanticLabelsValid;
					drawnPartLabelsValid = list->PartLabelsValid;
					Views.Publish(
						Replicated,
						frame,
						lens,
						list->Instances,
						store.Time().Tick,
						store.Time().Alpha,
						list->JointFrames,
						list->RowsRevision,
						&list->Written
					);
				});
			}
		}

		if (PresentationLink && Particles.Batches.empty()) {
			// Captures consume the prepared world directly. GPU particles still need their normal step.
			Renderer.SetAnimationTime(AnimationSeconds);
			const auto progress = PortalImages->Pump(
				0,
				1,
				std::chrono::steady_clock::now(),
				ReportedJoin ? Replicated : Rendered,
				ReportedJoin ? Rendered : engine::world::WorldId{}
			);
			Metrics::Count("render.portal-producer.captures", progress.Rendered);
			Metrics::Count("render.portal-producer.replies", progress.Sent);
			Statistics.Record(Clock.Now(), presentationDelta);
			Presentations.Consume(engine::render::PresentationSchedule::Clock::now());
			ParticleDeltaSeconds = 0.0f;
			FramesDrawn++;
			FrameGraph::EndFrame();
			ENGINE_PROFILE_FRAME();
			if (HeapProfile::SampleIfDue()) RefreshHeapReport();
			return;
		}

		// Ticks actually achieved, over a one-second window. It matches the
		// configured rate until the machine cannot keep up, and the gap is the
		// number worth seeing.
		SimulationRate.Sample(Clock.Now(), Universe_->StatisticsOf(Rendered).Ticks, Rendered.Index);

		{
			ENGINE_PROFILE_CAT("debug panels", engine::core::ProfileCategory::Render);

			// The panels are redrawn on a clock of their own, and presented on
			// every frame from the texture they were last drawn into.
			//
			// They are read by a person, and a person cannot read a number that
			// changes a thousand times a second - past about twenty updates a
			// second the extra work buys a blur. Rasterising the glyphs and
			// pushing the image across were together the largest thing in the
			// frame, and at 1000 fps this is fifty times less of both.
			//
			// The *collection* is untouched: FrameGraph and Metrics still record
			// every frame, so nothing is missed. Only the drawing is throttled,
			// and RMAX still reports the worst frame in the window rather than
			// the worst frame that happened to be drawn.
			constexpr double PANEL_UPDATE_SECONDS = 1.0 / 20.0;

			// Anything a key press changed has to appear at once, or the panel
			// feels broken: pressing F6 and waiting fifty milliseconds for the
			// tab to change reads as a dropped input.
			const bool settingsChanged =
				PanelsShown != (Settings.ShowStatistics || Settings.ShowNetwork || Settings.ShowFrameGraph) ||
				SettingsMenuDrawn != Menu.IsOpen() || PanelTab != Settings.Tab ||
				PanelScroll != ProfilerScroll || PanelDepth != ProfilerDepth ||
				PanelStatistic != ProfilerStatistic || PanelWidth != pixelWidth ||
				PanelHeight != pixelHeight || ToastDrawn != (Clock.Now() < ToastUntil) ||
				ScriptInputDrawn != ScriptInput.Text();

			const bool redraw =
				Menu.IsOpen() || settingsChanged || Clock.Now() - PanelsDrawn >= PANEL_UPDATE_SECONDS;

			if (redraw) {
				PanelsDrawn = Clock.Now();
				PanelsShown = Settings.ShowStatistics || Settings.ShowNetwork || Settings.ShowFrameGraph;
				SettingsMenuDrawn = Menu.IsOpen();
				PanelTab = Settings.Tab;
				PanelScroll = ProfilerScroll;
				PanelDepth = ProfilerDepth;
				PanelStatistic = ProfilerStatistic;
				PanelWidth = pixelWidth;
				PanelHeight = pixelHeight;
				ToastDrawn = Clock.Now() < ToastUntil;
				ScriptInputDrawn = ScriptInput.Text();
			}

			// Counters accumulate whether or not anyone is looking, and a frame
			// that does not draw them still has to drain them or the next panel
			// shows several frames added together.
			if (Settings.ShowFrameGraph)
				KeepFrameRows(Metrics::Drain());
			else
				ClearCounters();

			if (!redraw) {
				// The last drawing is still on show.
			} else if (Settings.ShowStatistics || Settings.ShowNetwork || Settings.ShowFrameGraph ||
					   Menu.IsOpen()) {
				// Everything F5 shows is one statistic over the last ten drawn
				// frames, and the newest of them for `Raw`.
				engine::core::FrameReading reading;
				std::vector<engine::core::FrameRow> systemRows;
				std::vector<engine::core::Counter> counterRows;
				engine::core::HeapFigures heap;
				SystemTimings.clear();
				if (Settings.ShowFrameGraph) {
					ENGINE_PROFILE_CAT("frame statistic", engine::core::ProfileCategory::Render);
					reading = FrameGraph::ReadRecent(ProfilerStatistic);
					// The heading of every tab is the frame's, and of the rest one tab shows each.
					using Tab = engine::render::ProfilerTab;
					if (Settings.Tab == Tab::Systems) systemRows = SystemWindow.Read(ProfilerStatistic);
					for (const engine::core::FrameRow &row : systemRows)
						SystemTimings.push_back({row.Name, static_cast<float>(row.Value)});
					if (Settings.Tab == Tab::Counters)
						for (const engine::core::FrameRow &row : CounterWindow.Read(ProfilerStatistic))
							counterRows.push_back(
								{engine::core::Name(row.Name),
								 row.IsTime ? row.Value * 1'000'000.0 : row.Value,
								 row.Samples,
								 row.IsTime}
							);
					if (Settings.Tab == Tab::Heap) heap = HeapSamples.Read(ProfilerStatistic);
				}

				engine::render::DebugPanelData panels;
				panels.ShowStatistics = Settings.ShowStatistics;
				panels.ShowNetwork = Settings.ShowNetwork;
				panels.ShowFrameGraph = Settings.ShowFrameGraph;
				static const std::string tabKeys = std::format(
					"{}/{} TAB  PGUP/PGDN  -/= DEPTH  {} SNAP",
					GetActionBinding(Action::NextProfilerTab),
					GetActionBinding(Action::PreviousProfilerTab),
					GetActionBinding(Action::WriteProfilerSnapshot)
				);
				static const std::string statisticKeys =
					std::format("Q/E PICK  {} SAVE ALL", GetActionBinding(Action::WriteProfilerReport));
				panels.TabKeys = tabKeys;
				panels.StatisticKeys = statisticKeys;
				panels.Tab = Settings.Tab;
				panels.Scroll = ProfilerScroll;
				panels.DepthLimit = ProfilerDepth;
				panels.HistorySeconds = FrameGraph::HistorySeconds();
				panels.TracyAttached = ENGINE_PROFILE_ATTACHED();
				panels.Statistics = &Statistics;
				panels.Statistic = ProfilerStatistic;
				panels.Reading = &reading;
				panels.Spans = reading.Spans;
				panels.FrameMilliseconds = reading.FrameMilliseconds;
				panels.UnmarkedMilliseconds = reading.UnmarkedMilliseconds;
				panels.IdleMilliseconds = reading.IdleMilliseconds;
				panels.DroppedSpans = reading.Dropped;
				panels.DroppedGpuMarks = Renderer.DroppedProfileMarks();
				panels.Systems = SystemTimings;
				panels.Counters = counterRows;
				panels.HeapCompiledIn = HeapProfile::IsCompiledIn();
				panels.Heap = heap.Totals;
				panels.HeapRows = heap.Rows;
				panels.HeapGrowth = HeapGrowth;
				panels.HeapHistory = HeapHistory;
				panels.HeapHistorySeconds = HeapProfile::HistorySeconds();
				panels.GpuHeapLiveBytes = heap.Gpu.LiveBytes;
				panels.GpuHeapPeakBytes = heap.Gpu.PeakBytes;
				panels.GpuAllocatedBytes = heap.Gpu.AllocatedBytes;
				panels.GpuReleasedBytes = heap.Gpu.ReleasedBytes;
				panels.GpuBufferAllocations = heap.Gpu.BufferAllocations;
				panels.GpuTransferBufferAllocations = heap.Gpu.TransferBufferAllocations;
				panels.GpuTextureAllocations = heap.Gpu.TextureAllocations;
				panels.GpuBufferBytes = heap.Gpu.BufferBytes;
				panels.GpuTransferBufferBytes = heap.Gpu.TransferBufferBytes;
				panels.GpuTextureBytes = heap.Gpu.TextureBytes;
				panels.GpuHeapHistory = GpuHeapHistory;
				// Asked of the world, not read back off the command line. The
				// number that matters is what the world actually holds, and
				// the day something spawns or destroys an entity those two
				// stop being the same.
				panels.Entities = 0;
				for (const engine::world::WorldId id : Simulated) {
					Universe_->Enter(id, [&panels](engine::ecs::Store &store) {
						panels.Entities +=
							store.CountMatching<engine::scene::Transform, engine::scene::Visual>();
					});
				}
				if (ReportedJoin) {
					// The replica counts too. A number that ignored it would
					// say the client is drawing fewer things than it is.
					Universe_->Enter(Replicated, [&panels](engine::ecs::Store &store) {
						panels.Entities +=
							store.CountMatching<engine::scene::Transform, engine::scene::Visual>();
					});
				}
				panels.TickRate = Settings.TickRate;
				panels.TicksPerSecond = SimulationRate.Rate;
				panels.DroppedTicks = Universe_->StatisticsOf(Rendered).DroppedTicks;
				panels.DrawCalls = LastFrame.DrawCalls;
				panels.Triangles = LastFrame.Triangles;
				panels.Backend = Renderer.BackendName();
				panels.Network = SampleNetwork();
				// One logical pixel of the font per two physical, so the panels
				// stay the same apparent size on a high-DPI display.
				panels.Scale = pixelWidth >= 2400 ? 3 : 2;

				Overlay.Resize(pixelWidth, pixelHeight);
				engine::render::DrawDebugPanels(Overlay, panels);
				if (Menu.IsOpen()) {
					if (Controls.IsOpen())
						DrawControlsMenu(Overlay, Controls);
					else
						DrawSettingsMenu(Overlay, Settings, Menu, MenuActions);
				}
			} else {
				// Nothing drawn means nothing uploaded and no overlay pass.
				Overlay.Clear();
			}
			if (redraw && WaitingForPortalViews()) {
				Overlay.Resize(pixelWidth, pixelHeight);
				Overlay.Fill(0, 0, pixelWidth, 16, 0, 0, 0, 255);
				engine::render::DebugText::Draw(Overlay, 4, 4, "Loading portals", 255, 255, 255, 1);
			}

			// Said for as long as a script plays, whatever the game draws.
			if (redraw && !ScriptInputDrawn.empty() && pixelWidth > 0 && pixelHeight > 0) {
				const int scale = pixelWidth >= 2400 ? 3 : 2;
				const int pad = 4 * scale;
				const int width = engine::render::DebugText::Measure(ScriptInputDrawn, scale) + pad * 2;
				const int height = engine::render::DebugText::LineHeight(scale) + pad * 2;
				const int y = pixelHeight - height - pad;
				Overlay.Resize(pixelWidth, pixelHeight);
				Overlay.Fill(pad, y, width, height, 0, 0, 0, 255);
				engine::render::DebugText::Draw(
					Overlay, pad * 2, y + pad, ScriptInputDrawn, 255, 255, 255, scale
				);
			}

			// The toast is host overlay, drawn after the scene capture reads
			// its target, so it never appears in a screenshot.
			if (redraw && ToastDrawn && pixelWidth > 0 && pixelHeight > 0) {
				const int scale = pixelWidth >= 2400 ? 3 : 2;
				const int pad = 4 * scale;
				const int width = engine::render::DebugText::Measure(ToastText, scale) + pad * 2;
				const int height = engine::render::DebugText::LineHeight(scale) + pad * 2;
				const int x = pixelWidth - width - pad;
				const int y = pixelHeight - height - pad;
				Overlay.Resize(pixelWidth, pixelHeight);
				Overlay.Fill(x, y, width, height, 0, 0, 0, 255);
				engine::render::DebugText::Draw(Overlay, x + pad, y + pad, ToastText, 255, 255, 255, scale);
			}
		}

		// Drawn from what the compositor took off the view channels, not from a
		// store. The camera was placed by a system and the draw list was filled
		// by one in PreRender - but the renderer runs at the display's rate and
		// the worlds run at their own, so reaching into a store here would be
		// reading something somebody else is writing. Between them sits three
		// slots and an atomic index, which is what lets a slow frame drop
		// rather than throttle a simulation.
		// Counted rather than read off the option, because `--connect` adds a
		// view the option does not know about. Two views drawn on top of each
		// other is two scenes inside one, which reads as a rendering fault.
		{
			ENGINE_HEAP_SCOPE("client.compose");
			Views.Compose(
				Views.Count() > 1 ? Settings.ViewSpacing : 0.0f,
				ReportedJoin ? Replicated : engine::world::WorldId{}
			);
		}
		// **The world's own interface, compiled here.** The studio does this
		// per viewport panel because a panel *is* a canvas; a client has one
		// canvas, which is the window.
		//
		// **An instance is an entity and a class is a set of components**, so
		// the `ScreenGui` this walks is the same storage a system iterates -
		// there is no second tree to keep in step, which is what makes one
		// `Layout` pass over the store the whole of it.
		// **The image resolver, set once and never unset.** `InterfacePass` takes
		// a hook rather than a texture table because `render` has no business
		// resolving a game's content names - `gui::DrawCommand::Image` is a name
		// precisely so that whoever owns the textures decides. Nothing supplied
		// one, so every `ImageLabel` in the engine drew the atlas's white texel
		// and read as a missing image whatever had loaded. The seam was right and
		// one end of it was never connected.
		//
		// Set here rather than at start-up because the renderer's table is what
		// answers, and a lambda capturing `this` outlives the frame it is set in.
		if (!InterfaceImagesReady) {
			InterfaceImagesReady = true;
			Interface.SetImageSource([this](const engine::core::Name &name) {
				const auto owner = Universe_->NameOf(InterfaceWorld());
				engine::render::InterfaceImage image;
				image.Texture = Renderer.TextureHandle(name, owner);
				image.SampledSRGB = Renderer.TextureSamplesSRGB(name, owner);
				if (image.Texture == nullptr) {
					return image;
				}

				image.Cell = Renderer.TextureCell(name, AnimationSeconds, owner);
				(void)Renderer.TextureSize(name, image.Width, image.Height, owner);
				return image;
			});
			Interface.SetViewportSource([this](engine::ecs::Entity instance) {
				return ViewportImages.Resolve(instance);
			});
		}

		if (Debug.IsOpen()) {
			SampleMemoryGraphs();
			const NetworkPanelChoice choice = Debug.Draw(SampleDebugPanel());
			if (choice.Change) SimulateNetwork(*choice.Change);
			if (choice.InterruptSeconds > 0.0) InterruptNetwork(choice.InterruptSeconds);
		}

		// **Recording follows what F9 shows, frame by frame.** The CPU graph
		// records while its tab (or F5, or a report) reads it; the GPU graph,
		// and with it every renderer timestamp, only while its tab is on show
		// and enabled. A frame-timings file still needs device totals.
		FrameGraph::SetEnabled(Settings.ShowFrameGraph || Debug.RecordsCpu() || Settings.RecordsSpans());
		FrameGraph::SetRecentKept(Settings.ShowFrameGraph);
		const bool recordsGpu = Debug.RecordsGpu() || Web.IsRunning();
		engine::core::GpuFrameGraph::SetEnabled(recordsGpu);
		engine::core::GpuFrameGraph::SetPrecise(Debug.GpuPrecise());
		Renderer.SetProfiling(
			recordsGpu || !Settings.FrameTimings.empty() ? engine::render::ProfilingTier::Full
			: FrameGraph::IsEnabled()					 ? engine::render::ProfilingTier::Cpu
														 : engine::render::ProfilingTier::Off
		);

		engine::render::FrameOverlayHook *hook = nullptr;
		bool interfaceContinuous = false;

		// **Whether the window should be listening for text, decided from the
		// world.** Read inside the `Enter` below and applied outside it, because
		// the answer is the world's and the call is the window's.
		bool wantsTextInput = false;

		// **Whose interface this is, which is not always the world in front.** A
		// connected client draws its local scene *and* the server's; the
		// `PlayerGui` a person can press lives under their own `Player`, which is
		// a row in the replica. Compiling the local world and routing the press
		// into it is what made every button in a replicated world silent - the
		// press was picked correctly, produced the right event, and was handed to
		// a VM that was not the one the button's script was in.
		const engine::world::WorldId interfaceWorld = InterfaceWorld();
		const auto publishSelectedAccessibility = [&](uint64_t sequence) {
			if (NativeAccessibility == nullptr) return true;
			const auto bytes = InterfaceInput.PublishedMetadata(sequence);
			if (!bytes) return false;
			auto metadata = DecodePresentationFrameMetadata(*bytes, 8 * 1024 * 1024);
			if (!metadata || !metadata->Semantics || !interfaceWorld.IsValid()) return false;
			bool currentStore = false;
			Universe_->Enter(interfaceWorld, [&](engine::ecs::Store &store) {
				currentStore = store.Identity() == metadata->Store;
			});
			const auto *runtime = RuntimeOf(interfaceWorld);
			if (!currentStore || (runtime != nullptr ? runtime->Identity() : 0) != metadata->Runtime)
				return false;
			return NativeAccessibility->Update(*metadata->Semantics, metadata->Store, sequence, false);
		};
		const auto clearSelectedAccessibility = [&] {
			if (NativeAccessibility != nullptr) NativeAccessibility->Retire();
		};
		uint64_t stagedInterfaceSnapshot = 0;
		uint64_t stagedInterfaceStore = 0;
		bool retainPendingInterfaceSnapshot = false;
		struct StagedInterfaceCleanup {
			engine::render::SpatialInputQueue &Queue;
			uint64_t &Sequence;
			bool &Retain;
			~StagedInterfaceCleanup() {
				if (Sequence != 0 && !Retain) (void)Queue.DiscardStage(Sequence);
			}
		} stagedInterfaceCleanup{InterfaceInput, stagedInterfaceSnapshot, retainPendingInterfaceSnapshot};
		if (Settings.Headless) {
			const auto selected = Renderer.SceneFrameResult(0);
			if (selected.SpatialSnapshot == engine::render::SpatialSnapshotStatus::Ready &&
				selected.SpatialSnapshotSequence != 0 &&
				selected.SpatialSnapshotSequence != DisplayedInterfaceSnapshot) {
				if (InterfaceInput.Publish(selected, 0) &&
					publishSelectedAccessibility(selected.SpatialSnapshotSequence)) {
					DisplayedInterfaceSnapshot = selected.SpatialSnapshotSequence;
					DisplayedInterfaceStatus = engine::render::SpatialSnapshotStatus::Ready;
				} else {
					DisplayedInterfaceStatus = engine::render::SpatialSnapshotStatus::Unavailable;
					clearSelectedAccessibility();
					(void)InterfaceInput.RequestCancel();
				}
			} else if (Renderer.SceneTexture(0) != nullptr &&
					   (selected.SpatialSnapshot == engine::render::SpatialSnapshotStatus::Unsupported ||
						selected.SpatialSnapshot == engine::render::SpatialSnapshotStatus::Unavailable) &&
					   selected.SpatialSnapshot != DisplayedInterfaceStatus) {
				DisplayedInterfaceStatus = selected.SpatialSnapshot;
				if (selected.SpatialSnapshot == engine::render::SpatialSnapshotStatus::Unavailable)
					clearSelectedAccessibility();
				(void)InterfaceInput.RequestCancel();
			} else if (Renderer.SceneTexture(0) != nullptr &&
					   selected.SpatialSnapshot == engine::render::SpatialSnapshotStatus::NotRequested &&
					   DisplayedInterfaceStatus == engine::render::SpatialSnapshotStatus::Ready) {
				DisplayedInterfaceStatus = engine::render::SpatialSnapshotStatus::Unavailable;
				clearSelectedAccessibility();
				(void)InterfaceInput.RequestCancel();
			}
		}
		bool editableImagesChanged = false;
		// Who plays sees a script-built mesh some frames after it was made. A picture
		// somebody asked for has every mesh in it.
		std::optional<engine::render::EditableMeshPacing> meshPacing;
		if (ShaderEditsOf(*this, Settings) == engine::render::ShaderEdits::Behind)
			meshPacing.emplace(engine::render::EditableMeshPacing{.Eye = Views.CameraFrame().Position});
		const auto prepareEditable = [&](engine::world::WorldId world) {
			const auto owner = Universe_->NameOf(world);
			Universe_->Enter(world, [&](engine::ecs::Store &store) {
				LoadInterfaceFontsFor(store);
				size_t meshes = 0;
				{
					ENGINE_PROFILE_CAT("editable meshes", engine::core::ProfileCategory::Assets);
					meshes = Settings.EnableEditableMeshes
								 ? EditableMeshes.Refresh(
									   store, Renderer, owner, meshPacing ? &*meshPacing : nullptr
								   )
								 : EditableMeshes.RefreshLods(store, Renderer, owner);
				}
				size_t images = 0;
				if (Settings.EnableEditableImages) {
					ENGINE_PROFILE_CAT("editable images", engine::core::ProfileCategory::Images);
					images = EditableImages.Refresh(store, Renderer, owner);
				}
				editableImagesChanged = images > 0 || editableImagesChanged;
				engine::render::PublishMeshDeformReadbacks(Renderer, store, owner);
				const bool videos = UploadVideos(world, owner);
				VisualResourcesChanged = meshes > 0 || images > 0 || videos || VisualResourcesChanged;
				engine::render::SyncSurfaceWetness(Renderer, store, owner);
				engine::render::SyncWater(Renderer, store, owner);
			});
		};
		{
			ENGINE_HEAP_SCOPE("client.editable");
			for (const auto world : Simulated)
				prepareEditable(world);
			if (ReportedJoin) prepareEditable(Replicated);
		}
		if (editableImagesChanged) RefreshImageGraphs(*ContentState, ContentWorlds);

		if (interfaceWorld.IsValid() && DataFactoryRenderOnly.AllowsInteractiveGui(factoryPaused)) {
			ENGINE_HEAP_SCOPE("client.interface");

			engine::gui::CompileRequest request;
			std::vector<engine::gui::GuiEvent> interfaceEvents;
			std::span<const engine::gui::GuiEvent> adornmentEvents;

			// **What Return did, which the router cannot produce.** Releasing the
			// focus with a key is not a press, so nothing is picked and
			// `Router::Update` names no element - `gui::TypeResult::Released` is
			// the only record of it, and a script's `FocusLost` is owed one
			// however the focus went away.
			std::vector<engine::gui::GuiEvent> typedEvents;
			std::vector<engine::gui::GuiEvent> semanticEvents;

			// **The clock a page slide and a rubber band are measured against.**
			// Passed in rather than read inside `gui`, which is the standing
			// rule `render::FlipbookFrameAt` and `assets::Grant` both keep -
			// see `CompileRequest::Seconds`.
			request.Seconds = engine::core::Clock::Seconds();

			request.Display.Width = static_cast<float>(windowWidth);
			request.Display.Height = static_cast<float>(windowHeight);
			const float framebufferScale =
				windowWidth > 0 && windowHeight > 0
					? std::min(
						  static_cast<float>(pixelWidth) / static_cast<float>(windowWidth),
						  static_cast<float>(pixelHeight) / static_cast<float>(windowHeight)
					  )
					: 1.0f;
			request.Display.FramebufferScale =
				std::isfinite(framebufferScale) && framebufferScale > 0.0f ? framebufferScale : 1.0f;
			// SDL reports logical window coordinates and device framebuffer pixels,
			// but no independent display-density value. They describe the same
			// ratio here and must not be multiplied together.
			request.Display.DevicePixelRatio = request.Display.FramebufferScale;
			request.Display.Orientation = windowWidth >= windowHeight
											  ? engine::gui::DisplayOrientation::Landscape
											  : engine::gui::DisplayOrientation::Portrait;
			if (Device.Active())
				request.Display.SafeArea = Device.SafeArea(request.Display.Width, request.Display.Height);
			request.Display.InterfaceScale = Settings.InterfaceScale;
			request.Display.TextScale = Settings.TextScale;
			request.ScreenGuis = engine::gui::ScreenGuiSource::PlayerGui;

			// Fed back from the previous frame's routing, deliberately: the
			// hover comes from the list a compile produced, so a compile
			// reading this frame's hover would depend on its own output.
			request.Hovered = InterfaceRouter.Hovered();
			request.Pressed = InterfaceRouter.Pressed();
			request.Wire = InterfaceRouter.NodeWire();
			request.Drag = InterfaceRouter.NodeDrag();
			request.Menu = InterfaceRouter.NodeMenu();
			{
				const auto selection = InterfaceRouter.NodeSelection();
				request.NodeSelection.assign(selection.begin(), selection.end());
			}

			Universe_->Enter(interfaceWorld, [&](engine::ecs::Store &store) {
				LoadInterfaceFontsFor(store);
				request.Fonts = Interface.FontPackageForCompile();
				request.Catalogue = &engine::gui::WorldLocalization(store);
				request.Locale = engine::scene::ViewerLocale(store);
				// **Before the layout, and that order is the whole of it.** A
				// `SurfaceGui` sized in pixels-per-stud and a `BillboardGui`
				// sized in studs both need numbers `gui` cannot reach - the
				// adornee's stud extent and the live camera's distance - so
				// this resolves them into `gui::SpatialCanvas` and the layout
				// reads that instead of the authored pixels. Running it *after*
				// would draw every billboard at the previous frame's size,
				// which on one a player is walking towards is a visible lag on
				// everything inside it.
				std::optional<engine::render::SpatialInputQueue::ResolverView> resolver;
				if (const auto *active = store.Resource<engine::scene::ActiveCamera>();
					active != nullptr && active->Entity != engine::ecs::NULL_ENTITY) {
					const auto *camera = store.Get<engine::scene::Camera>(active->Entity);
					const auto *transform = store.Get<engine::scene::Transform>(active->Entity);
					if (camera != nullptr && transform != nullptr)
						resolver = engine::render::SpatialInputQueue::ResolverView{*camera, transform->Frame};
				}
				engine::render::ResolveSpatialCanvases(store, request.Display);

				// **Whose eyes this list is for**, which only
				// `BillboardGui.PlayerToHideFrom` reads and which only this
				// caller can answer: a world is compiled once per viewer and the
				// viewer is a resource in the world being drawn. A studio or a
				// test leaves it null and hides nothing, which is right - there
				// is nobody for a billboard to be hidden from.
				if (const auto *local = store.Resource<engine::scene::LocalPlayer>()) {
					request.Viewer = local->Instance;
				}

				engine::gui::RefreshLoadedImages(
					store,
					Renderer.TextureRevision(),
					[this, owner = Universe_->NameOf(interfaceWorld)](engine::core::Name image) {
						return Renderer.TextureHandle(image, owner) != nullptr;
					}
				);

				const bool interfaceRebuilt = InterfaceList.Rebuild(store, request);
				if (NextInterfaceSnapshot != 0 && (DisplayedInterfaceSnapshot != 0 ||
												   store.CountMatching<engine::gui::SpatialCanvas>() != 0)) {
					auto snapshot = InterfaceRouter.CapturePointerFrameWithContinuity(
						store, InterfaceList.Commands(), InterfaceHostToken
					);
					const uint64_t sequence = NextInterfaceSnapshot++;
					const auto *runtime = RuntimeOf(interfaceWorld);
					const uint64_t runtimeIdentity = runtime != nullptr ? runtime->Identity() : 0;
					std::optional<std::vector<std::byte>> frameMetadata;
					try {
						std::optional<engine::gui::SemanticSnapshot> semantics;
						if (NativeAccessibility != nullptr) {
							semantics = ProjectAccessibilitySnapshot(
								engine::gui::CompileSemantics(store, InterfaceList.Commands()),
								InterfaceList.Commands()
							);
						}
						frameMetadata = EncodePresentationFrameMetadata(
							runtimeIdentity,
							store.Identity(),
							semantics ? &*semantics : nullptr,
							engine::render::SpatialInputQueue::MAX_FRAME_METADATA_BYTES
						);
					} catch (const std::bad_alloc &) {
						frameMetadata.reset();
					}
					if (snapshot.Valid() && snapshot.InitialInputContinuity() != nullptr &&
						snapshot.InitialRouterContinuity() != nullptr && frameMetadata &&
						InterfaceInput.Stage(
							sequence,
							std::move(snapshot),
							0,
							InterfaceHostToken,
							request.Display,
							resolver,
							*frameMetadata
						)) {
						stagedInterfaceSnapshot = sequence;
						stagedInterfaceStore = store.Identity();
						retainPendingInterfaceSnapshot = Settings.Headless;
					}
				}
				if (NativeAccessibility != nullptr) {
					NativeAccessibility->SetWindowFocused(
						(SDL_GetWindowFlags(Window) & SDL_WINDOW_INPUT_FOCUS) != 0
					);
					const bool legacyAccessibility =
						DisplayedInterfaceStatus == engine::render::SpatialSnapshotStatus::Unsupported ||
						(DisplayedInterfaceStatus == engine::render::SpatialSnapshotStatus::NotRequested &&
						 DisplayedInterfaceSnapshot == 0 &&
						 store.CountMatching<engine::gui::SpatialCanvas>() == 0);
					if (legacyAccessibility &&
						(interfaceRebuilt || !NativeAccessibility->HasLegacyTree(store.Identity()))) {
						NativeAccessibility->Update(
							ProjectAccessibilitySnapshot(
								engine::gui::CompileSemantics(store, InterfaceList.Commands()),
								InterfaceList.Commands()
							),
							store.Identity()
						);
					}
					const auto actions = NativeAccessibility->Drain();
					const engine::gui::PointerFrame *displayedFrame = nullptr;
					std::optional<PresentationFrameMetadata> displayedMetadata;
					if (!actions.empty() &&
						DisplayedInterfaceStatus == engine::render::SpatialSnapshotStatus::Ready) {
						displayedFrame = InterfaceInput.PublishedFrame(DisplayedInterfaceSnapshot);
						if (const auto bytes = InterfaceInput.PublishedMetadata(DisplayedInterfaceSnapshot))
							displayedMetadata = DecodePresentationFrameMetadata(*bytes, 8 * 1024 * 1024);
					}
					for (const AccessibilityAction &action : actions) {
						const auto *runtime = RuntimeOf(interfaceWorld);
						if (!MatchesAccessibilityOrigin(
								action,
								store,
								InterfaceList.Commands(),
								InterfaceRouter,
								InterfaceHostToken,
								runtime ? runtime->Identity() : 0,
								DisplayedInterfaceStatus,
								DisplayedInterfaceSnapshot,
								legacyAccessibility,
								displayedFrame,
								displayedMetadata ? &*displayedMetadata : nullptr
							)) {
							ReportAccessibilityRejection(action, "target or origin is no longer current");
							continue;
						}
						const std::span<const engine::gui::GuiEvent> events = InterfaceRouter.UpdateSemantic(
							store, InterfaceList.Commands(), action.Target, action.Action
						);
						semanticEvents.insert(semanticEvents.end(), events.begin(), events.end());
					}
				}

				// **This frame's characters, and before the press that may move
				// the focus.** They were produced by a keyboard aimed at whichever
				// box held it when they arrived; routing first would post them
				// into the box the person is only now clicking on.
				//
				// **The synthetic keystroke, and it goes in before the frame reads
				// what was typed.** `--type` is `--click`'s diagnostic for the
				// keyboard and needs it to have run first, because only a press
				// moves the focus. It enters as an SDL event so the translator
				// stays the only thing in the engine that decodes one -
				// `Options::TypedText` says what this does and does not cover.
				if (!Settings.TypedText.empty() && !TypedTextSent &&
					engine::gui::FocusedTextBox(store) != engine::ecs::NULL_ENTITY) {
					TypedTextSent = true;

					SDL_Event typedEvent{};
					typedEvent.type = SDL_EVENT_TEXT_INPUT;
					typedEvent.text.text = Settings.TypedText.c_str();
					Input.HandleEvent(typedEvent);

					ENGINE_INFO("type: sent '{}' on frame {}", Settings.TypedText, FramesDrawn);
				}

				// The pointer is tested against the list just compiled; the hover
				// that compile used is the previous frame's (see `Router::Hovered`).
				engine::core::Vector2 windowPointer = Input.State().MousePosition;
				engine::gui::Pointer pointer;
				pointer.Position = windowPointer;
				pointer.Down = Input.PrimaryDownForPresentation();
				// What a NodeCanvas reads besides the primary button: the
				// secondary button pans it and asks for its insert menu, and the
				// modifiers widen a selection.
				pointer.SecondaryDown = Input.State().IsButtonDown(engine::scene::MouseButton::Right);
				pointer.Shift = Input.State().IsKeyDown(engine::scene::KeyCode::LeftShift) ||
								Input.State().IsKeyDown(engine::scene::KeyCode::RightShift);
				pointer.Control = Input.State().IsKeyDown(engine::scene::KeyCode::LeftControl) ||
								  Input.State().IsKeyDown(engine::scene::KeyCode::RightControl);
				pointer.Alt = Input.State().IsKeyDown(engine::scene::KeyCode::LeftAlt) ||
							  Input.State().IsKeyDown(engine::scene::KeyCode::RightAlt);

				// **Focus and not a rectangle test.** The position is already in
				// window pixels, and a pointer that has left the window stops
				// producing motion - what it does *not* do is end the hover,
				// which is what this flag is for.
				//
				// After a touch the mouse is nowhere: its position is the first
				// finger's, which has samples of its own.
				pointer.Inside = Input.State().Focused && Device.Offers(engine::scene::DeviceInput::Mouse) &&
								 Input.State().LastSource != engine::scene::InputSource::Touch;
				pointer.ScreenOnly = true;

				// **The wheel, in notches, straight from the translator.** How
				// many pixels a notch moves a canvas is `gui::Router`'s decision
				// and not this one - a list has to move the same distance in the
				// client and in the editor, and scaling here would be the second
				// answer.
				pointer.Wheel = Input.PendingPresentation().WheelDelta;

				// **Before the router reads the pointer, so the press is this
				// frame's.** Synthesising after would put the click one frame
				// behind the hover that admits it, which is the one-frame loop
				// `Router::Hovered` already warns about arriving from the other
				// direction.
				if (!Settings.ClickElement.empty() && !InterfaceList.Commands().Commands.empty()) {
					PressNamedElement(store);
					windowPointer = Input.State().MousePosition;
					pointer.Position = windowPointer;
					pointer.Down = Input.PrimaryDownForPresentation();
				}

				// Navigation, typing, then every pointer edge and the level, in the
				// order `RouteGuiFrame` documents. Studio viewports call the same.
				GuiFrameInput frameInput;
				frameInput.Pointer = pointer;
				frameInput.Samples = Input.PendingPresentation().PrimarySamples;
				frameInput.KeyPresses = Input.PendingPresentation().KeyPresses;
				frameInput.Controllers = Input.ControllersForPresentation();
				frameInput.Edits = Input.PendingPresentation().Edits;
				frameInput.Composition = Input.Composition();
				GuiFrameEvents routed = RouteGuiFrame(
					store, InterfaceList.Commands(), request.Display, InterfaceRouter, frameInput
				);
				semanticEvents.insert(semanticEvents.end(), routed.Semantic.begin(), routed.Semantic.end());
				typedEvents.insert(typedEvents.end(), routed.Typed.begin(), routed.Typed.end());
				interfaceEvents.insert(interfaceEvents.end(), routed.Pointer.begin(), routed.Pointer.end());

				// World adornments use the same window pointer after screen and spatial
				// UI have had first refusal. Their hit geometry is resolved against the
				// camera that will draw this frame, so a press and its visible outline
				// agree at every window size.
				if ((interfaceEvents.empty() ||
					 (!Input.State().IsButtonDown(engine::scene::MouseButton::Left) &&
					  !Input.State().IsButtonDown(engine::scene::MouseButton::Right))) &&
					request.Display.Width > 0.0f && request.Display.Height > 0.0f) {
					const float aspect = request.Display.Width / request.Display.Height;
					const engine::core::Vector2 point{
						2.0f * Input.State().MousePosition.X / request.Display.Width - 1.0f,
						1.0f - 2.0f * Input.State().MousePosition.Y / request.Display.Height
					};
					engine::render::AdornmentPointer adornment;
					adornment.Ray =
						engine::scene::CameraRay(Views.CameraFrame(), Views.Camera(), aspect, point);
					adornment.Position = Input.State().MousePosition;
					adornment.PrimaryDown = Input.State().IsButtonDown(engine::scene::MouseButton::Left);
					adornment.SecondaryDown = Input.State().IsButtonDown(engine::scene::MouseButton::Right);
					adornment.Moved = Input.State().MouseDelta != engine::core::Vector2::Zero;
					adornment.Inside = pointer.Inside;
					adornmentEvents = AdornmentRouter.Update(store, adornment, 0.1f);
				}

				// **After the router, because this frame's press is what may have
				// changed it.** A click that lands on a box has to reach the
				// window on the frame it happened, or the first character somebody
				// types is the one SDL was never asked for.
				wantsTextInput = engine::gui::FocusedTextBox(store) != engine::ecs::NULL_ENTITY;

				const bool hasInterfaceCommands = !InterfaceList.Commands().Commands.empty();
				// The compiler signature includes its store, so a world switch always
				// rebuilds. Keep the viewport answer beside that list and only walk its
				// commands when either source changes.
				if (interfaceRebuilt || InterfaceViewportWorld != interfaceWorld) {
					InterfaceViewportWorld = interfaceWorld;
					InterfaceHasViewport = hasInterfaceCommands &&
										   std::any_of(
											   InterfaceList.Commands().Commands.begin(),
											   InterfaceList.Commands().Commands.end(),
											   [](const engine::gui::DrawCommand &command) {
												   return command.Kind == engine::gui::DrawKind::Viewport;
											   }
										   );
				}
				interfaceContinuous = InterfaceHasViewport;
				// The frame after the last particle draws too, to be rid of it.
				if (engine::effects::AdvanceInterfaceParticles(
						store,
						InterfaceList.Commands(),
						InterfaceList.Signature(),
						request.Seconds,
						InterfaceParticles
					)) {
					Interface.SubmitParticles(InterfaceParticles);
					interfaceContinuous = true;
				}
				if (hasInterfaceCommands) {
					// A retained viewport still observes its scene and update policy on
					// a list cache hit. Its renderer owns that narrower cache, while the
					// outer interface submission only changes with the compiled list.
					(void)ViewportImages.Render(
						Renderer,
						store,
						InterfaceList.Commands(),
						engine::render::VIEWPORT_FRAME_SLOT,
						Universe_->NameOf(interfaceWorld)
					);
					if (interfaceRebuilt) {
						Interface.Submit(
							InterfaceList.Commands(),
							engine::core::Vector2{request.Display.Width, request.Display.Height},
							engine::core::Vector2{
								static_cast<float>(pixelWidth), static_cast<float>(pixelHeight)
							},
							store,
							InterfaceList.Signature(),
							InterfaceList.DamageValid(),
							InterfaceList.Damage()
						);
					} else if (Interface.PlaceCanvases(store)) {
						// A name over a body that walks is the same list in another place, and what it
						// hangs on may be a part that nobody sees move.
						interfaceContinuous = true;
					}
					hook = &Interface;
				}
			});

			// Deliver after leaving the world: dispatch can reach the VM. Pointer
			// events were copied after each router update because a later update
			// replaces its event buffer.
			if (!typedEvents.empty() || !semanticEvents.empty() || !interfaceEvents.empty() ||
				!adornmentEvents.empty()) {
				ENGINE_PROFILE_CAT("deliver gui events", engine::core::ProfileCategory::Script);
				if (engine::script::Runtime *runtime = RuntimeOf(interfaceWorld); runtime != nullptr) {
					// Typing first, because it happened first - the keystroke is
					// applied above the routing for the reason stated there.
					if (!typedEvents.empty()) {
						runtime->DeliverGuiEvents(typedEvents);
					}
					if (!semanticEvents.empty()) {
						runtime->DeliverGuiEvents(semanticEvents);
					}
					if (!interfaceEvents.empty()) {
						runtime->DeliverGuiEvents(interfaceEvents);
					}
					if (!adornmentEvents.empty()) {
						runtime->DeliverGuiEvents(adornmentEvents);
					}
				}
			}
		} else if (interfaceWorld.IsValid()) {
			// The retained interface buffer is part of the snapshot's visual state.
			// Do not relayout, route, or deliver events while submitting it.
			hook = &Interface;
		}
		Input.ConsumePresentation();

		// **SDL is asked for text only while a `TextBox` has the keyboard, and
		// that is a decision rather than a saving.** Text input is not a stream
		// somebody switches on to receive characters - it is what raises the
		// on-screen keyboard on a phone and opens an input method's composition
		// window on a desktop, and both of those cover the game. A client that
		// started it once and left it on would be a game with a keyboard over it
		// on every platform that has one, which is why SDL makes a host ask at
		// all.
		//
		// **`gui::FocusedTextBox` is the switch, and being a lookup is exactly
		// what makes it usable as one.** The fact rests in the world, one module
		// decides it and this reads it - no flag here mirrors it, which is the
		// same refusal `WriteInput`'s three surviving fields are about.
		//
		// **Compared before it is called**, for the reason the pointer mode above
		// is: this is a window-manager round trip on some platforms and a client
		// that made it every frame would pay for it every frame to say what it
		// already said.
		//
		// A headless client has no window to ask and still tracks the answer: typed
		// keys must not walk there either.
		if (wantsTextInput != TextInputActive) {
			TextInputActive = wantsTextInput;
			if (Window != nullptr) {
				// **Logged because nothing else can see it.** Whether the platform
				// accepted the request is SDL's answer and there is no test that can
				// ask - a headless run has no input method to raise - so the one
				// record that the call was made on the frame the focus changed is
				// this line. `--type` synthesises the event SDL would have sent and
				// therefore proves the hop after this one, never this one.
				const bool accepted = wantsTextInput ? SDL_StartTextInput(Window) : SDL_StopTextInput(Window);
				ENGINE_INFO(
					"text input: {} - SDL {}", wantsTextInput ? "on" : "off", accepted ? "ok" : SDL_GetError()
				);
			}
		}

		// **A capture needs an offscreen target, so asking for one turns the
		// client into a two-step render.** The scene goes into a texture, the
		// texture is what gets copied back, and the window is presented from
		// it. A game does not want that cost, which is why it happens only when
		// `--capture` was passed - and why the flag is a diagnostic rather than
		// a feature.
		engine::render::SceneTarget target{};
		const engine::render::SceneTarget *sceneTarget = nullptr;
		if (!Settings.Capture.empty() || ObservationEnabled(*this, Settings.CaptureSequence)) {
			// The window's real size rather than the one it was asked for, so a
			// capture taken after a resize is the picture on screen.
			target.Width = static_cast<uint32_t>(pixelWidth);
			target.Height = static_cast<uint32_t>(pixelHeight);
			sceneTarget = &target;
		}

		// **Accumulated from the frame's own delta rather than read from a
		// clock**, so a paused editor or a stopped run holds its animations
		// where they were and a recorded session replays them identically -
		// `Renderer::SetAnimationTime` carries the rule.
		Renderer.SetAnimationTime(AnimationSeconds);

		const auto presentationWorld = InterfaceWorld();
		// Portal images arrive separately through the portal image host.
		ENGINE_HEAP_SCOPE("client.draw list");

		std::span<const engine::scene::DrawInstance> drawn = Views.Instances();
		uint64_t drawnRevision = Views.InstanceRevision();
		std::vector<engine::core::CFrame> drawnJoints(Views.JointFrames().begin(), Views.JointFrames().end());

		// **The world's lighting, pushed before the frame that shades with it.** It
		// is a knob rather than an argument, so this is where the Lighting service reaches the renderer every
		// frame. A property a script may write is one it may write at any time, and resolving this small
		// value is cheaper than maintaining a second dirty-state system.
		//
		// **`LightingOf` rather than the component**, so the legacy `Sun` resource
		// remains an explicit override and a world without either still receives
		// the renderer's established defaults.
		// **And how deep its mirrors go, for the sun's reason exactly.** It is a
		// property of the world being drawn rather than of the process, so it
		// arrives here rather than at startup: two worlds in one session are two
		// different scenes, and the corridor of facing panes that wants three
		// levels is not the room with one mirror in it that wants one.
		//
		// **`--surface-bounces` wins where it was given.** A session pinning the
		// number is somebody measuring or comparing, and a world quietly taking
		// it back on the next frame is the shape of an afternoon lost.
		ENGINE_HEAP_SCOPE("client.lighting");
		engine::scene::WorldLighting visualLighting;
		uint32_t visualSurfaceBounces = 0;
		uint32_t visualSurfaceLimit = 0;
		Universe_->Enter(
			presentationWorld,
			[this, factoryPaused, &visualLighting, &visualSurfaceBounces, &visualSurfaceLimit](
				engine::ecs::Store &lit, engine::ecs::Scheduler &
			) {
				std::optional<engine::scene::PictureAtTick> still;
				if (factoryPaused) still.emplace(lit);
				visualLighting = engine::scene::LightingOf(lit);
				Renderer.SetLighting(visualLighting);

				const int32_t bounces = Settings.SurfaceBounces > 0
											? static_cast<int32_t>(Settings.SurfaceBounces)
											: engine::scene::SurfaceBouncesOf(lit);
				visualSurfaceBounces = static_cast<uint32_t>(std::max(bounces, 0));
				Renderer.SetSurfaceBounces(visualSurfaceBounces);

				// **And how many panes it draws at once**, which is the other half of
				// what a hall of mirrors costs: the depth above says how deep a chain
				// resolves and this says how many chains there are. Read from the
				// world every frame for the bounce setting's reason - a script may
				// change it at any time, and once at startup would let the first
				// world drawn set it for every world after.
				//
				// **No session override beside it, deliberately.** `--surface-bounces`
				// exists because somebody comparing two depths needs the world to stop
				// arguing; there is no equivalent measurement for the count, and a
				// flag with no use is a flag that goes stale.
				visualSurfaceLimit = static_cast<uint32_t>(std::max(engine::scene::SurfaceLimitOf(lit), 0));
				Renderer.SetSurfaceLimit(visualSurfaceLimit);
			}
		);

		// The post-skin deformers of the displayed world, and the drawn rows they
		// change (no stand-in levels, a WrinkleMesh's split mesh).
		engine::scene::MeshDeformRows deformRows;
		double deformSeconds = 0.0;
		std::vector<engine::scene::DrawInstance> deformedDrawn;
		Universe_->Enter(presentationWorld, [&](engine::ecs::Store &store) {
			const auto owner = Universe_->NameOf(presentationWorld);
			VisualResourcesChanged = engine::render::PrepareWorldShaders(
										 store,
										 owner,
										 Shaders,
										 Renderer,
										 &Interface,
										 Settings.EnablePostProcessing,
										 ShaderEditsOf(*this, Settings)
									 ) ||
									 VisualResourcesChanged;
			LastPostProcessShader = Renderer.PostProcessShaderName(owner);
			engine::scene::CollectMeshDeformers(store, deformRows);
			deformSeconds = store.Time().Elapsed;
			// Rows of this world carry no `SourceWorld`, so the sources name none.
			engine::gui::CollectHighlights(store, {}, Highlights);
			engine::effects::CollectDecals(store, Decals);
			ClientAdornments.Build(store);
		});
		if (!deformRows.Rows.empty()) {
			deformedDrawn.assign(drawn.begin(), drawn.end());
			const uint64_t changed = engine::render::ApplyMeshDeformers(deformedDrawn, deformRows);
			if (drawnRevision != 0)
				drawnRevision =
					engine::scene::NonzeroSignature(engine::scene::MixSignature(drawnRevision, changed));
			drawn = deformedDrawn;
		}

		engine::render::View view;
		view.SpatialStoreIdentity = stagedInterfaceStore;
		view.SpatialSnapshotSequence = stagedInterfaceSnapshot;
		view.CaptureSpatialDepth = stagedInterfaceSnapshot != 0;
		view.CameraFrame = Views.CameraFrame();
		view.Camera = Views.Camera();
		view.CameraTemporalId = displayedCameraTemporalId;
		view.Instances = drawn;
		view.InstanceRevision = drawnRevision;
		view.Written = &Views.Written();
		view.ObjectLabels = drawnObjectLabels;
		view.SemanticLabels = drawnSemanticLabels;
		view.PartLabels = drawnPartLabels;
		view.ObjectLabelsValid = drawnObjectLabelsValid;
		view.SemanticLabelsValid = drawnSemanticLabelsValid;
		view.PartLabelsValid = drawnPartLabelsValid;
		view.JointFrames = drawnJoints;
		view.Surfaces = Surfaces;
		view.Target = sceneTarget;
		view.MeshDeformers = deformRows.Rows;
		view.ContactBricks = deformRows.Bricks;
		view.DeformSeconds = deformSeconds;
		view.Highlights = Highlights.Styles;
		view.HighlightSources = Highlights.Sources;
		view.Decals = &Decals;
		view.Adornments = &ClientAdornments;
		if (Settings.EnableParticles) {
			const auto &particles =
				displayedActiveScene == nullptr ? Particles : displayedActiveScene->Frame->Particles;
			view.Particles = particles.Batches;
			view.ParticleRevision = particles.Revision;
			view.ParticleLayoutRevision = particles.LayoutRevision;
			view.ParticleResidentRevision = particles.ResidentRevision;
			view.ParticlePool = particles.Pool;
			view.ParticleBlocks = particles.BlockCount;
			view.ParticleOrigin = particles.Origin;
			view.ParticleBirths = particles.Births;
		}
		// The collected scene packet owns the storm's device-local field request.
		// Omitting it here leaves the normal game view with only authored puffs.
		BindDisplayedSceneFields(displayedActiveScene, view);

		// The time since the last device step. Presentation may be slower than the
		// update loop, and using only this update's delta would slow resident
		// particles by exactly that ratio.
		// A render-only frame intentionally discards accumulated presentation time.
		// Advancing particles between the snapshot and its capture would make the
		// image name a state the checkpoint never contained.
		const float particleDelta = DataFactoryRenderOnly.ParticleDelta(ParticleDeltaSeconds);
		view.ParticleDelta = particleDelta;
		view.RibbonVertices = RibbonVertices;
		view.RibbonRuns = RibbonRuns;
		view.RibbonFaces = RibbonFaces;
		view.Lights = Lights;
		view.Pipeline = PipelineSelected;
		view.World = presentationWorld.IsValid() ? presentationWorld.Index : 0;
		view.WorldName =
			presentationWorld.IsValid() ? Universe_->NameOf(presentationWorld) : engine::core::Name{};
		view.ContentOwner = view.WorldName;
		view.ForeignContentOwners = ContentBindings;
		std::optional<engine::render::WorldViewFrame> namedCaptureFrame;
		std::optional<engine::render::WorldCameraFrame> namedCaptureCamera;
		bool namedCaptureBound = false;
		std::vector<engine::render::View> captureViews;
		engine::render::ScriptDataCaptureBridge::PreparedBatch preparedCaptureBatch;
		const bool sameFrameCapture =
			capturePending && DataCapture->PrepareBatch(view, captureViews, &preparedCaptureBatch);
		std::vector<engine::render::WorldViewFrame> captureFrames(captureViews.size());
		std::vector<engine::render::WorldCameraFrame> captureCameras(captureViews.size());
		std::vector<engine::render::InterfacePass> captureInterfaces(captureViews.size());
		std::vector<engine::render::ScriptDataCaptureBridge::PreparedView> preparedCaptureViews(
			captureViews.size()
		);
		if (capturePending && !sameFrameCapture) {
			const engine::render::View normalView = view;
			engine::render::ScriptDataCaptureBridge::PreparedView prepared;
			const bool namedCapture = DataCapture->PrepareView(view, &prepared);
			if (namedCapture) {
				namedCaptureFrame.emplace();
				namedCaptureCamera.emplace();
				namedCaptureBound = BindNamedCapturePresentation(
					*Universe_,
					presentationWorld,
					{.World = presentationWorld.Index,
					 .Name = view.WorldName,
					 .Identity = 0,
					 .ContentOwner = view.ContentOwner,
					 .ForeignContentOwners = view.ForeignContentOwners,
					 .Pipeline = view.Pipeline},
					{static_cast<float>(std::max(pixelWidth, 0)),
					 static_cast<float>(std::max(pixelHeight, 0))},
					view,
					*namedCaptureFrame,
					*namedCaptureCamera,
					Interface,
					[this, &prepared] { DataCapture->AbortPreparedView(prepared); }
				);
				if (namedCaptureBound) {
					visualLighting = view.Lighting;
					hook = &Interface;
					// The bridge selected the named camera's own temporal identity.
					// Keep it across this presentation bind for history validation.
				} else {
					view = normalView;
				}
			}
		}

		const uint32_t targetWidth = static_cast<uint32_t>(std::max(pixelWidth, 0));
		const uint32_t targetHeight = static_cast<uint32_t>(std::max(pixelHeight, 0));
		// After the interface is submitted, so a SurfaceGui is in a camera's picture,
		// and before the displayed frame, which shows the pictures. A capture keeps
		// its frame to itself.
		if (presentationWorld.IsValid() && !namedCaptureBound && !capturePending && !renderOnlyPending &&
			!PresentationLink) {
			Universe_->Enter(presentationWorld, [&](engine::ecs::Store &store) {
				(void)RenderCameras.Render(
					Renderer,
					store,
					{.Displayed = view,
					 .Lighting = visualLighting,
					 .Extent = {static_cast<float>(targetWidth), static_cast<float>(targetHeight)},
					 .Seconds = AnimationSeconds,
					 .Owners = std::span(&view.WorldName, 1),
					 .Spatial = hook}
				);
			});
		}
		PortalDrawing = nullptr;
		PortalPresented.clear();
		// Delegated producers answer requested cameras and own no viewer endpoints.
		if (!namedCaptureBound && !PresentationLink &&
			(PreparePortalEye(view, presentationWorld, targetWidth, targetHeight, true, true, true) ||
			 PrepareAwayEye(view, presentationWorld, targetWidth, targetHeight))) {
			// This eye may be copied through a portal or taken from another world.
			// The active-camera source no longer proves its temporal lineage.
			view.CameraTemporalId.clear();
			Renderer.SetAnimationTime(AnimationSeconds);
		} else if (!namedCaptureBound && !PresentationLink && PortalImages && Windowed) {
			// Sequence capture already prepared this native eye before returning to the displayed view.
			if (!ReportedJoin && !ObservationEnabled(*this, Settings.CaptureSequence)) {
				auto sourceView = view;
				sourceView.Instances = Views.Instances();
				sourceView.JointFrames = Views.JointFrames();
				// Keep the authenticated local producer through route discovery and
				// preparation. Switching to a newly published remote endpoint would
				// discard its visible capture while the replacement is still in flight.
				const auto admittedPortalDestination =
					AdmittedPortalCaptureWorld(engine::core::Clock::Seconds());
				UpdatePortalImages(
					*Universe_,
					*PortalImages,
					presentationWorld,
					sourceView,
					{.Width = targetWidth, .Height = targetHeight},
					PresentationAlpha(presentationWorld),
					std::chrono::steady_clock::now(),
					{.AdmittedDestination = admittedPortalDestination,
					 .PresentedDestination = ReportedJoin ? Rendered : engine::world::WorldId{}},
					&WormholeFaces
				);
			}
			Renderer.SetAnimationTime(AnimationSeconds);
			view.Surfaces = Surfaces;
			view.WormholeFaces = WormholeFaces;
		} else if (!namedCaptureBound && PortalImages) {
			PortalImages->RemoveViewport(view.Slot);
		}
		DisplayedWorld = view.WorldName;

		const bool observedEye = PortalDrawing != nullptr;
		engine::render::WorldViewInterface observedInterface(
			observedEye ? &PortalDrawing->Interface : nullptr, hook
		);
		double visualSeconds = AnimationSeconds;
		uint64_t spatialSignature = 0;
		if (observedEye) {
			hook = &observedInterface;
			visualLighting = PortalDrawing->Frame.Lighting;
			visualSeconds = PortalDrawing->Frame.Seconds;
			visualSurfaceBounces = PortalDrawing->SurfaceBounces;
			visualSurfaceLimit = PortalDrawing->SurfaceLimit;
			spatialSignature = PortalDrawing->Camera.Compiled.Signature();
			Renderer.SetAnimationTime(visualSeconds);
			Renderer.SetSurfaceBounces(visualSurfaceBounces);
			Renderer.SetSurfaceLimit(visualSurfaceLimit);
		}
		if (namedCaptureBound) spatialSignature = namedCaptureCamera->Compiled.Signature();
		// A retained frame shows the pictures it was drawn with.
		if (!PresentationLink && !renderOnlyPending) {
			DrawDoorways(
				view,
				observedEye ? Universe_->Find(view.WorldName) : presentationWorld,
				targetWidth,
				targetHeight
			);
			Renderer.SetAnimationTime(visualSeconds);
		}

		// The pictures for doors, mirrors and captures are made by now and keep their own sizes.
		const auto drawnWith =
			std::ranges::find(InstalledWorldPipelines, view.Pipeline, &InstalledWorldPipeline::Runtime);
		if (!namedCaptureBound && drawnWith != InstalledWorldPipelines.end() && drawnWith->Selection.Upscale)
			view.UpscaledLines = static_cast<uint32_t>(drawnWith->Selection.Upscale->TargetLines);

		const uint64_t viewportSignature =
			engine::render::ViewportPresentationSignature(targetWidth, targetHeight);
		engine::render::ScenePresentationSignatures scenePresentationSignatures;
		{
			ENGINE_PROFILE_CAT("presentation signature", engine::core::ProfileCategory::Render);
			scenePresentationSignatures = engine::render::ScenePresentationSignaturesOf(
				view,
				engine::render::ScenePresentationState{
					.Lighting = visualLighting,
					.Animation = Renderer.DrawnAnimationSignature(visualSeconds),
					.Resources = spatialSignature ^ Renderer.ResourceRevision(),
					.SurfaceBounces = visualSurfaceBounces,
					.SurfaceLimit = visualSurfaceLimit,
					.PostProcess = LastPostProcessShader,
					.Untextured = false,
					.Wireframe = Renderer.Wireframe(),
					.LastBesideRows = &SignedBesideRows,
				}
			);
		}
		const bool gameInterfacePresent = hook != nullptr && !InterfaceList.Commands().Commands.empty();
		const engine::render::PresentationSignatures presentationSignatures{
			.Scene = scenePresentationSignatures,
			.GameInterface =
				gameInterfacePresent ? InterfaceList.Signature() ^ Renderer.ResourceRevision() : 0,
			.HostInterface = 0,
			.Viewport = viewportSignature,
		};
		engine::render::PresentationDamage damage = PresentationDamage.Inspect(presentationSignatures);
		const bool particleLayerPresent = !view.Particles.empty();
		const bool ribbonLayerPresent = !view.RibbonRuns.empty();
		const uint64_t particleVisibilitySignature = engine::render::ParticleVisibilitySignature(view);
		const bool diagnosticFrame =
			Settings.Headless || Settings.MaximumFrames >= 0 || !Settings.Capture.empty();
		ParticleVisibility.Refine(
			damage,
			particleLayerPresent,
			ribbonLayerPresent,
			engine::render::RibbonsFollowClock(view),
			particleVisibilitySignature
		);
		damage.Objects = damage.Objects || VisualResourcesChanged;
		const bool portalUploadsPending = PortalImages && PortalImages->HasPendingUploads();
		const bool weatherWorkPending = Renderer.HasPendingWeatherWork(view.World);
		const bool waterMoving = engine::render::WaterMoving(Renderer, view.WorldName);
		damage.Environment = damage.Environment || weatherWorkPending || waterMoving;
		damage.Portals = damage.Portals || portalUploadsPending;
		damage.Scene = damage.Scene || damage.Objects || portalUploadsPending || weatherWorkPending ||
					   waterMoving || diagnosticFrame || PresentedImages < 2;
		damage.GameInterface =
			damage.GameInterface || diagnosticFrame || interfaceContinuous || PresentedImages < 2;
		damage.Overlay = Overlay.IsDirty();
		const engine::render::PresentationCacheApplicability cacheApplicability{
			.Objects = !view.Instances.empty() || view.Grid.Enabled,
			.Particles = !view.Particles.empty() || !view.RibbonRuns.empty(),
			.Environment = engine::render::EnvironmentLayerPresent(visualLighting),
			.Portals = !view.Surfaces.empty(),
			.GameInterface = gameInterfacePresent,
			.HostInterface = false,
			.ViewportGeometry = true,
			.ViewportOverlay = true,
		};
		view.Damage = damage;
		const bool visualChanged =
			damage.Any() || PresentationInvalidated || capturePending || renderOnlyPending;
		const bool particleDeviceStep = particleLayerPresent && particleDelta > 0.0f;
		if (!visualChanged) {
			PresentationDamage.CacheProfile().Record(damage, false, false, cacheApplicability);
			UnchangedPresentationsSkipped++;
		}
		if (!visualChanged && !particleDeviceStep) {
			Presentations.Consume(engine::render::PresentationSchedule::Clock::now());
			ParticleDeltaSeconds = 0.0f;
			FrameGraph::EndFrame();
			ENGINE_PROFILE_FRAME();
			ClearCounters();
			return;
		}

		// The update loop has done all work needed to decide that pixels changed.
		// Only now claim a swapchain image. Waiting here is deliberate in immediate
		// mode: polling used to acquire and cancel a command buffer on every miss,
		// then redo the entire update before trying again. One frame in flight fell
		// from the old blocking path's throughput to roughly one third of it.
		if (!Renderer.WaitForFrame()) {
			if (sameFrameCapture) DataCapture->AbortPreparedBatch(preparedCaptureBatch);
			if (renderOnlyPending) failRenderOnly("renderer refused the render-only presentation frame");
			FrameGraph::EndFrame();
			ENGINE_PROFILE_FRAME();
			ClearCounters();
			return;
		}
		{
			ENGINE_HEAP_SCOPE("client.submit");
			if (renderOnlyPending) {
				const auto *request = DataFactoryRenderOnly.Request();
				const auto ready = DataFactory->ValidateRenderOnlySubmission(
					request == nullptr ? std::string_view{} : request->InstanceId,
					request == nullptr ? 0 : request->OperationId
				);
				if (ready.Status != engine::world::DataFactoryStatus::Pending) {
					if (sameFrameCapture) DataCapture->AbortPreparedBatch(preparedCaptureBatch);
					DataFactoryRenderOnly.Consume();
					FrameGraph::EndFrame();
					ENGINE_PROFILE_FRAME();
					ClearCounters();
					return;
				}
			}
			CaptureFrame(view, presentationWorld);
			if (ScreenshotRequested) {
				ScreenshotRequested = false;
				// A picture of an emulated device has that device's own shape.
				if (Device.Active())
					ActiveScenes.RequestScreenshotView(
						static_cast<uint32_t>(std::max(pixelWidth, 1)),
						static_cast<uint32_t>(std::max(pixelHeight, 1))
					);
				else
					ActiveScenes.RequestScreenshotView(SCREENSHOT_WIDTH, SCREENSHOT_HEIGHT);
			}
			// Capture cameras are separate from the displayed camera. Each active
			// world gets an offscreen target and the selected display view stays
			// last, which is the only view allowed to present to the swapchain.
			LastFrame = ActiveScenes.SubmitBatch(
				presentationWorld,
				view,
				captureViews,
				static_cast<uint32_t>(std::max(pixelWidth, 1)),
				static_cast<uint32_t>(std::max(pixelHeight, 1)),
				Settings.Headless,
				ContentBindings,
				[this,
				 presentationWorld,
				 &captureFrames,
				 &captureCameras,
				 &captureInterfaces,
				 &preparedCaptureBatch,
				 &preparedCaptureViews](std::span<engine::render::View> captures) {
					if (captures.empty()) return true;
					for (size_t index = 0; index < captures.size(); ++index) {
						const std::string temporalId = captures[index].CameraTemporalId;
						const bool bound = BindNamedCapturePresentation(
							*Universe_,
							presentationWorld,
							{.World = captures[index].World,
							 .Name = captures[index].WorldName,
							 .Identity = 0,
							 .ContentOwner = captures[index].ContentOwner,
							 .ForeignContentOwners = captures[index].ForeignContentOwners,
							 .Pipeline = captures[index].Pipeline},
							{static_cast<float>(captures[index].Target->Width),
							 static_cast<float>(captures[index].Target->Height)},
							captures[index],
							captureFrames[index],
							captureCameras[index],
							captureInterfaces[index],
							[] {}
						);
						if (!bound) {
							DataCapture->AbortPreparedBatch(preparedCaptureBatch);
							return false;
						}
						captures[index].CameraTemporalId = temporalId;
						(void)DataCapture->PrepareView(captures[index], &preparedCaptureViews[index]);
					}
					return true;
				},
				[&](std::span<engine::render::View> cameraBatch) {
					CameraSamples.Stamp(cameraBatch, [this](engine::core::Name world) -> uint64_t {
						if (!DataFactory) return 0;
						const auto current = DataFactory->Inspect(world.Text());
						return current.Status == engine::world::DataFactoryStatus::Ok ? current.WorldEpoch
																					  : 0;
					});
					if (const size_t slot = ActiveScenes.ScreenshotSlot(); slot != 0) {
						ScreenshotToken = engine::render::RequestSceneCapture(
							Renderer, engine::render::SceneCaptureRequest{.ViewSlot = slot}
						);
						if (ScreenshotToken == 0) ENGINE_ERROR("screenshot refused: no capture slot free");
					}
					return Renderer.Render(cameraBatch, Overlay, hook, true, Debug.Hook());
				}
			);
			if (LastFrame.Presented) {
				using Status = engine::render::SpatialSnapshotStatus;
				if (LastFrame.SpatialSnapshot == Status::Ready) {
					if (InterfaceInput.Publish(LastFrame, view.Slot) &&
						publishSelectedAccessibility(LastFrame.SpatialSnapshotSequence)) {
						DisplayedInterfaceSnapshot = LastFrame.SpatialSnapshotSequence;
						DisplayedInterfaceStatus = Status::Ready;
					} else {
						DisplayedInterfaceStatus = Status::Unavailable;
						clearSelectedAccessibility();
						(void)InterfaceInput.RequestCancel();
					}
				} else if (LastFrame.SpatialSnapshot == Status::Unsupported ||
						   LastFrame.SpatialSnapshot == Status::Unavailable) {
					if (DisplayedInterfaceStatus != LastFrame.SpatialSnapshot) {
						DisplayedInterfaceStatus = LastFrame.SpatialSnapshot;
						if (LastFrame.SpatialSnapshot == Status::Unavailable) clearSelectedAccessibility();
						(void)InterfaceInput.RequestCancel();
					}
				} else if (LastFrame.SpatialSnapshot == Status::NotRequested &&
						   DisplayedInterfaceStatus == Status::Ready) {
					DisplayedInterfaceStatus = Status::Unavailable;
					clearSelectedAccessibility();
					(void)InterfaceInput.RequestCancel();
				}
			}
			CompleteClientFrameObservation(*this, Renderer, LastFrame.Submitted);
			if (ScreenshotToken != 0) {
				if (auto shot = engine::render::TakeSceneCapture(Renderer, ScreenshotToken)) {
					ScreenshotToken = 0;
					std::string failure;
					if (SaveScreenshot(std::move(*shot), failure)) {
						ShowToast(std::string(SCREENSHOT_TOAST_TEXT));
					} else {
						ENGINE_ERROR("screenshot not saved: {}", failure);
					}
				}
			}
			if (sameFrameCapture && !LastFrame.Submitted)
				DataCapture->AbortPreparedBatch(preparedCaptureBatch);
			if (renderOnlyPending) {
				const auto *request = DataFactoryRenderOnly.Request();
				const bool submitted = LastFrame.Submitted;
				(void)DataFactory->CompleteRenderOnly({
					.InstanceId = request == nullptr ? std::string{} : request->InstanceId,
					.OperationId = request == nullptr ? 0 : request->OperationId,
					.Submitted = submitted,
					.Detail = submitted ? std::string{} : "renderer did not submit the render-only frame",
				});
				DataFactoryRenderOnly.Consume();
			}
			if (PresentationLink)
				(void)PortalImages->Pump(
					0,
					1,
					std::chrono::steady_clock::now(),
					ReportedJoin ? Replicated : Rendered,
					ReportedJoin ? Rendered : engine::world::WorldId{}
				);
		}
		{
			ENGINE_HEAP_SCOPE("client.statistics");
			Statistics.Record(Clock.Now(), ParticleDeltaSeconds);
		}
		Presentations.Consume(engine::render::PresentationSchedule::Clock::now());
		if ((LastFrame.Presented || Settings.Headless) && visualChanged) {
			PresentationDamage.CacheProfile().Record(
				damage, false, LastFrame.SurfaceCapturePlanWrite, cacheApplicability
			);
			PresentationDamage.Commit(presentationSignatures);
			if (damage.Scene) {
				ParticleVisibility.Commit(particleVisibilitySignature, LastFrame.ParticlesDrawn > 0);
			}
			PresentedImages++;
			VisualResourcesChanged = false;
			PresentationInvalidated = false;
		}
		ParticleDeltaSeconds = 0.0f;

		// **After the frame rather than before it**, so the capture is of a
		// frame whose scene texture exists - the studio's own capture states
		// the same thing for the same reason. One frame before the last, so the
		// request is made on one frame and written by the next while the run
		// still ends when it was told to.
		if (!Settings.Capture.empty() && Settings.MaximumFrames > 1 &&
			FramesDrawn == Settings.MaximumFrames - 2) {
			engine::render::RequestSceneCapture(Renderer, Settings.Capture);
		}

		{
			ENGINE_HEAP_SCOPE("client.endframe");
			FrameGraph::EndFrame();
		}
		ENGINE_PROFILE_FRAME();

		// **After the frame's work rather than before it**, so a reading covers
		// whole frames. Sampling between the simulation and the draw would catch
		// every scratch buffer the renderer holds for the length of one frame
		// and report the sawtooth as the shape of the heap.
		{
			ENGINE_HEAP_SCOPE("client.heap sample");
			if (HeapProfile::SampleIfDue()) {
				RefreshHeapReport();
			}
		}

		// **Presented, or simply drawn when there is nowhere to present.** A
		// headless renderer never presents by design, so counting presents alone
		// would leave `--frames` unreachable and a run that nobody is watching
		// would never end - which is the one failure mode a build server cannot
		// recover from. The editor makes the same allowance for the same reason.
		if (LastFrame.Presented || Settings.Headless) {
			if (!Settings.FrameTimings.empty()) RecordFrameTiming(presentationNow);
			FramesDrawn++;
		}

		// **What was actually drawn, as counters.** Both are per frame and both
		// are the numbers that say whether the mesh path is doing anything: a
		// world of cubes is twelve triangles an instance and a world of imported
		// meshes is thousands, so a run whose triangle count did not move is one
		// where every `MeshId` resolved to the fallback.
		using engine::core::Metrics;
		ENGINE_HEAP_SCOPE("client.counters");
		Metrics::Count("render.triangles", static_cast<double>(LastFrame.Triangles));
		Metrics::Count("render.draw-calls", static_cast<double>(LastFrame.DrawCalls));
		Metrics::Count("render.upload-bytes", static_cast<double>(LastFrame.UploadedBytes));
		Metrics::Count("render.upload-command-buffers", static_cast<double>(LastFrame.UploadCommandBuffers));
		Metrics::Count("render.compute-dispatches", static_cast<double>(LastFrame.ComputeDispatches));
		Metrics::Count(
			"render.async-compute-command-buffers", static_cast<double>(LastFrame.AsyncComputeCommandBuffers)
		);
		Metrics::Count(
			"render.download-command-buffers", static_cast<double>(LastFrame.DownloadCommandBuffers)
		);
		Metrics::Count(
			"render.traffic-command-buffers", static_cast<double>(LastFrame.TrafficCommandBuffers)
		);

		// **The three that only mean anything as a series.** A batch count says
		// whether the interface is being rebuilt into more draws than it needs;
		// the two compositor figures are the ones that say a run is heading for
		// trouble rather than in it - drops climbing is a compositor behind its
		// producers, and growths climbing is a draw list with no upper edge.
		// Counted rather than merely available, because a number nobody reads
		// answers no question.
		Metrics::Count("ui.batches", static_cast<double>(Interface.LastBatchCount()));
		Metrics::Count("view.drops", static_cast<double>(Views.Dropped()));
		Metrics::Count("view.growths", static_cast<double>(Views.Growths()));

		// **The peak rather than the latest.** The frame a run exits on is
		// often one that presented nothing - the window is going away - so the
		// last frame's counters are zero on almost every bounded run, which
		// makes them useless as the one number a log can carry.
		PeakTriangles = std::max(PeakTriangles, LastFrame.Triangles);
		PeakDrawCalls = std::max<uint32_t>(PeakDrawCalls, LastFrame.DrawCalls);
		TotalInstanceChunks += LastFrame.InstanceChunks;
		DirtyInstanceChunks += LastFrame.InstanceChunksDirty;
		TotalInstanceRows += LastFrame.InstanceRows;
		DirtyInstanceRows += LastFrame.InstanceRowsDirty;
	}

	void Client::ClearCounters() {
		if (!Settings.BenchmarkReport.empty()) return;
		// The page reads levels and distributions too, so those stay for it.
		if (Web.IsRunning())
			Web.KeepCounters(Metrics::Drain());
		else
			Metrics::Clear();
	}

	int Client::Run() {
		if (!Running) {
			return 1;
		}

		// Once, and after startup rather than in the constructor: the game file
		// and the connect address are settled by now, and they are what the
		// first card says.
		StartDiscord();

		const bool benchmarking = !Settings.BenchmarkReport.empty();
		if (benchmarking && (!HeapProfile::IsCompiledIn() || !std::isfinite(Settings.ProfileSeconds) ||
							 Settings.ProfileSeconds <= 0.0)) {
			ENGINE_ERROR("benchmark report requires allocator hooks and positive profile-seconds");
			return EXIT_PROFILE_ARTIFACT;
		}
		if (Settings.BenchmarkWaitForJoin &&
			(!benchmarking || Settings.ConnectAddress.empty() || Settings.DataFactory ||
			 Settings.PresentationSession != 0 || !Settings.PresentationWorld.empty())) {
			ENGINE_ERROR(
				"benchmark-wait-for-join requires a connected benchmark without a data-factory or "
				"presentation host"
			);
			return EXIT_PROFILE_ARTIFACT;
		}
		using engine::core::BenchmarkSchedule;
		using engine::core::BenchmarkState;
		engine::core::BenchmarkReport benchmark;
		BenchmarkSchedule schedule(Settings.BenchmarkWarmup);
		const auto benchmarkRunStarted = std::chrono::steady_clock::now();
		bool measuring = false;
		engine::render::GpuMemoryStatistics initialGpu;
		const auto linkNow = [this] {
			return Connection ? Connection->LinkStats() : engine::net::ConnectionStats{};
		};
		engine::net::ConnectionStats initialLink;
		int64_t benchmarkFirstFrame = 0;
		uint64_t benchmarkDrawCalls = 0, benchmarkTriangles = 0, benchmarkDispatches = 0;
		if (benchmarking || Web.IsRunning()) engine::core::GpuTraffic::SetEnabled(true);
		// `--profile-snapshot-interval`: the next interval snapshot's number and due time.
		int intervalSnapshot = 1;
		double nextIntervalSnapshot = Settings.ProfileSnapshotInterval;
		// The frames drawn when folding began, for `--profile-folded`.
		int64_t foldedFrom = -1;

		while (Running) {
			if (Settings.ParentProcess != 0 && engine::parallel::ParentGone()) {
				ENGINE_INFO("client: the process that started this one has ended; stopping");
				break;
			}
			if (!PumpPresentationHost()) break;
			if (benchmarking) LastFrame = {};
			// A turn that draws nothing leaves the last frame's figures, for the panels.
			LastFrame.Submitted = false;
			if (!Settings.ProfileFolded.empty() && foldedFrom < 0 &&
				FramesDrawn >= Settings.ProfileFoldedFrom) {
				foldedFrom = FramesDrawn;
				FrameGraph::SetFoldingEnabled(true);
			}
			Step();
			Renderer.EndTurn();
			// A refused frame is only skipped. A lost device refuses every later one.
			if (const auto loss = engine::render::DeviceLossOf(Renderer); !loss.empty()) {
				ENGINE_ERROR("the graphics device is lost, so the client closes: {}", loss);
				return 1;
			}
			// Most turns draw nothing, and what they did belongs to the next that draws.
			if (LastFrame.Submitted) {
				engine::core::DeltaProfile::EndFrame();
				if (engine::core::GpuTraffic::IsEnabled()) engine::core::GpuTraffic::EndFrame();
			}
			if (Web.Due()) SampleDashboard();
			if (benchmarking) {
				const bool ready = !Settings.BenchmarkWaitForJoin ||
								   (Connection && Connection->Joined() && Connection->Live());
				const auto phase = schedule.Advance(
					std::chrono::duration<double>(std::chrono::steady_clock::now() - benchmarkRunStarted)
						.count(),
					ready
				);
				if (phase == BenchmarkSchedule::Phase::Failed) {
					ENGINE_ERROR(
						"benchmark connected world did not join within {:.0f} seconds or left again",
						BenchmarkSchedule::LONGEST_WAIT_SECONDS
					);
					return EXIT_PROFILE_ARTIFACT;
				}
				if (measuring) {
					benchmark.AddTurn(
						FrameGraph::Spans(),
						FrameGraph::FrameMilliseconds(),
						FrameGraph::Dropped(),
						FrameGraph::OffThreadDropped()
					);
					if (LastFrame.Submitted) benchmark.EndFrame();
					benchmarkDrawCalls += LastFrame.DrawCalls;
					benchmarkTriangles += LastFrame.Triangles;
					benchmarkDispatches += LastFrame.ComputeDispatches;
				} else if (phase == BenchmarkSchedule::Phase::Measuring) {
					measuring = true;
					benchmarkFirstFrame = FramesDrawn;
					initialGpu = Renderer.MemoryStatistics();
					initialLink = linkNow();
					benchmark.Begin(BenchmarkState::Read(true));
				}
			}
			// After the benchmark took what was counted, and before it measures.
			FollowUpdates(benchmarking && schedule.CountsUpdates());
			PumpPlayPresentation();
			if (PresentationLink && !PumpPresentationHost()) break;

			if (Settings.MaximumFrames >= 0 && FramesDrawn >= Settings.MaximumFrames) {
				ENGINE_INFO("frame budget of {} reached", Settings.MaximumFrames);
				break;
			}

			if (Settings.ProfileSnapshotInterval > 0.0 && Clock.Now() >= nextIntervalSnapshot) {
				std::filesystem::path numbered = Settings.ProfileSnapshot;
				numbered.replace_filename(
					Settings.ProfileSnapshot.stem().string() + "-" + std::to_string(intervalSnapshot) +
					Settings.ProfileSnapshot.extension().string()
				);
				if (!FrameGraph::WriteSnapshot(numbered)) {
					ENGINE_ERROR("could not write {}", numbered.string());
				}
				FrameGraph::ResetHistory();
				intervalSnapshot++;
				nextIntervalSnapshot += Settings.ProfileSnapshotInterval;
			}

			// One frame of loading can outlast the start that a report leaves out, so its
			// seconds count from where it began.
			double profiled = Clock.Now();
			if (benchmarking)
				profiled = schedule.Measured();
			else if (!Settings.UpdatesReport.empty())
				profiled = UpdatesReporting ? profiled - UpdatesFrom : 0.0;
			if (Settings.ProfileSeconds > 0.0 && profiled >= Settings.ProfileSeconds) {
				// **The pass counts are here because nothing else can report
				// them.** A shadow pass or a surface pass that silently did not
				// run looks exactly like one that ran and changed nothing, and
				// neither has a unit test - `AGENTS.md` names the GPU exception
				// and refuses a mock renderer to close it. The last frame's
				// draw calls are the cheapest honest evidence that the passes
				// are being submitted at all.
				if (PresentationLink)
					ENGINE_INFO(
						"profiled producer for {:.1f}s over {} service frames", Clock.Now(), FramesDrawn
					);
				else
					ENGINE_INFO(
						"profiled for {:.1f}s over {} frames · {} draw call(s), {} culled, {} surfaced, "
						"{} surface pass(es)",
						Clock.Now(),
						FramesDrawn,
						LastFrame.DrawCalls,
						LastFrame.Culled,
						LastFrame.SurfaceInstances,
						LastFrame.SurfacePasses
					);
				break;
			}
		}

		if (Settings.Uncapped) {
			ENGINE_INFO(
				"{} update iteration(s), {} presentation opportunity(s), {} unchanged skipped",
				UpdateIterations,
				PresentationOpportunities,
				UnchangedPresentationsSkipped
			);
		}

		if (Statistics.HasSamples()) {
			ENGINE_INFO(
				"{} frames · {:.1f} avg · {:.1f} min · {:.1f} max render FPS",
				FramesDrawn,
				Statistics.Average(),
				Statistics.Minimum(),
				Statistics.Maximum()
			);

			// **What the last frame actually drew.** A world of cubes is twelve
			// triangles an instance; a world of imported meshes is tens of
			// thousands. A run whose triangle count did not move from the first
			// is one where every `MeshId` resolved to the fallback, and that is
			// the only cheap way to tell from a log.
			if (!PresentationLink)
				ENGINE_INFO(
					"{} triangle(s) in {} draw call(s) at the busiest frame", PeakTriangles, PeakDrawCalls
				);

			// What the resident-row delta actually rewrote. The draw-order index
			// stream is uploaded separately and is not counted here.
			if (TotalInstanceChunks > 0) {
				ENGINE_INFO(
					"{} of {} resident instance chunk(s), {} of {} row(s) rewritten "
					"({:.1f}% of rows changed per frame)",
					DirtyInstanceChunks,
					TotalInstanceChunks,
					DirtyInstanceRows,
					TotalInstanceRows,
					TotalInstanceRows > 0 ? 100.0 * static_cast<double>(DirtyInstanceRows) /
												static_cast<double>(TotalInstanceRows)
										  : 0.0
				);
			}
			if (Interface.UploadCount() + Interface.ReuseCount() > 0) {
				ENGINE_INFO(
					"interface geometry uploaded {} time(s), resident mesh reused {} time(s)",
					Interface.UploadCount(),
					Interface.ReuseCount()
				);
			}
			ENGINE_INFO(
				"{} tick(s) at {:.0f} Hz · {:.1f} achieved · {} dropped",
				Universe_->StatisticsOf(Rendered).Ticks,
				Settings.TickRate,
				Clock.Now() > 0.0 ? static_cast<double>(Universe_->StatisticsOf(Rendered).Ticks) / Clock.Now()
								  : 0.0,
				Universe_->StatisticsOf(Rendered).DroppedTicks
			);
		}

		ReportReplica();

		// **Before anything is torn down**, for the reason the editor's own
		// call gives: the graph's history is what is being written, and a
		// snapshot taken after the world has gone is a snapshot of the
		// shutdown.
		bool profileArtifactsWritten = true;
		if (benchmarking) {
			const double measured = schedule.Measured();
			const BenchmarkState final = BenchmarkState::Read(false, measured);
			const auto gpu = Renderer.MemoryStatistics();
			const engine::net::ConnectionStats link = linkNow();
			std::vector<engine::core::BenchmarkMetric> totals{
				{"gpu_allocated_bytes", static_cast<double>(gpu.AllocatedBytes - initialGpu.AllocatedBytes)},
				{"gpu_resources_created",
				 static_cast<double>(
					 (gpu.BufferAllocations - initialGpu.BufferAllocations) +
					 (gpu.TransferBufferAllocations - initialGpu.TransferBufferAllocations) +
					 (gpu.TextureAllocations - initialGpu.TextureAllocations)
				 )},
				{"draw_calls", static_cast<double>(benchmarkDrawCalls)},
				{"triangles", static_cast<double>(benchmarkTriangles)},
				{"compute_dispatches", static_cast<double>(benchmarkDispatches)},
			};
			if (Connection) {
				const auto since = [&](uint64_t engine::net::ConnectionStats::*total) {
					return static_cast<double>(link.*total - initialLink.*total);
				};
				totals.push_back({"net_sent_bytes", since(&engine::net::ConnectionStats::BytesSent)});
				totals.push_back({"net_sent_packets", since(&engine::net::ConnectionStats::PacketsSent)});
				totals.push_back({"net_received_bytes", since(&engine::net::ConnectionStats::BytesReceived)});
				totals.push_back(
					{"net_received_packets", since(&engine::net::ConnectionStats::PacketsReceived)}
				);
			}
			const std::array<engine::core::BenchmarkMetric, 5> levels = {
				{{"gpu_live_bytes", static_cast<double>(gpu.LiveBytes)},
				 {"gpu_peak_bytes", static_cast<double>(gpu.PeakBytes)},
				 {"gpu_buffer_bytes", static_cast<double>(gpu.BufferBytes)},
				 {"gpu_transfer_buffer_bytes", static_cast<double>(gpu.TransferBufferBytes)},
				 {"gpu_texture_bytes", static_cast<double>(gpu.TextureBytes)}}
			};
			const engine::core::BenchmarkRun run{
				.Program = "client",
				.WarmupSeconds = Settings.BenchmarkWarmup,
				.DurationSeconds = measured,
				.RequiredSeconds = Settings.ProfileSeconds,
				.FirstFrame = benchmarkFirstFrame,
				.Totals = totals,
				.Levels = levels,
			};
			if (!benchmark.Write(Settings.BenchmarkReport, run, final, HeapProfile::IsCompiledIn())) {
				ENGINE_ERROR(
					"benchmark run incomplete or could not write {}", Settings.BenchmarkReport.string()
				);
				profileArtifactsWritten = false;
			}
		}
		// An interval run whose last interval snapshot just emptied the window
		// has nothing left for the final one.
		const bool intervalWindowEmpty =
			Settings.ProfileSnapshotInterval > 0.0 && FrameGraph::HistoryFrames() == 0;
		if (!Settings.ProfileSnapshot.empty() && !intervalWindowEmpty) {
			if (FrameGraph::WriteSnapshot(Settings.ProfileSnapshot)) {
				ENGINE_INFO("frame graph written to {}", Settings.ProfileSnapshot.string());
			} else {
				ENGINE_ERROR("could not write {}", Settings.ProfileSnapshot.string());
				profileArtifactsWritten = false;
			}
		}

		if (!Settings.ProfileFolded.empty()) {
			if (foldedFrom >= 0 && FrameGraph::WriteFolded(Settings.ProfileFolded)) {
				ENGINE_INFO(
					"folded frame graph of {} drawn frames written to {}",
					FramesDrawn - foldedFrom,
					Settings.ProfileFolded.string()
				);
			} else {
				ENGINE_ERROR("could not write {}", Settings.ProfileFolded.string());
				profileArtifactsWritten = false;
			}
		}

		if (!Settings.UpdatesReport.empty()) {
			engine::core::DeltaSample updates;
			engine::core::DeltaProfile::Read(updates);
			std::string failure;
			if (engine::core::WriteDeltaReport(Settings.UpdatesReport, updates, "client", "frame", failure)) {
				ENGINE_INFO(
					"updates of {} drawn frames written to {}",
					updates.ClosedFrames,
					Settings.UpdatesReport.string()
				);
			} else {
				ENGINE_ERROR("updates report: {}", failure);
				profileArtifactsWritten = false;
			}
		}

		// Beside the frame graph and for the same reason: the tag tree describes
		// what the world was holding, and a report written after teardown
		// describes an empty one.
		if (!Settings.HeapReport.empty()) {
			const engine::core::HeapTotals heap = HeapProfile::Totals();
			const engine::render::GpuMemoryStatistics gpu = Renderer.MemoryStatistics();
			ENGINE_INFO(
				"heap: {:.1f} MiB live in {} block(s), {:.1f} MiB peak, {} tag(s)",
				static_cast<double>(heap.LiveBytes) / (1024.0 * 1024.0),
				heap.LiveBlocks,
				static_cast<double>(heap.PeakBytes) / (1024.0 * 1024.0),
				heap.Nodes
			);
			ENGINE_INFO(
				"gpu heap: {:.1f} MiB logical live, {:.1f} MiB peak",
				static_cast<double>(gpu.LiveBytes) / (1024.0 * 1024.0),
				static_cast<double>(gpu.PeakBytes) / (1024.0 * 1024.0)
			);
			if (HeapProfile::WriteReport(Settings.HeapReport) &&
				Renderer.AppendMemoryReport(Settings.HeapReport)) {
				ENGINE_INFO("heap report written to {}", Settings.HeapReport.string());
			} else {
				ENGINE_ERROR("could not write {}", Settings.HeapReport.string());
				profileArtifactsWritten = false;
			}
		}

		const int heapStatus = CheckHeapGrowth();
		return heapStatus != 0 ? heapStatus : profileArtifactsWritten ? 0 : EXIT_PROFILE_ARTIFACT;
	}

	void Client::AddCpuMemory(std::vector<engine::core::MemoryRow> &rows) {
		Universe_->EachWorld([&](engine::world::WorldId id) {
			const std::string_view name = Universe_->NameOf(id).Text();
			Universe_->Enter(id, [&](engine::ecs::Store &store) {
				if (!HeapTagsCountAll()) AddWorldMemory(store, name, rows);
				if (const engine::script::Runtime *runtime = RuntimeOf(id); runtime != nullptr)
					AddScriptMemory(*runtime, name, rows);
			});
		});
		engine::render::AddMeshCopies(Renderer, rows);
		if (HeapTagsCountAll()) return;
		AddSoundMemory(Audible, rows);
		AddVideoMemory(Videos.Catalogue(), rows);
	}

	void Client::SampleDashboard() {
		ENGINE_PROFILE("dashboard.sample");
		const engine::dashboard::Wants wants = Web.Wanted();
		engine::dashboard::HostSample sample;
		sample.Worlds = engine::dashboard::ReadWorlds(*Universe_, wants.WorldDetails);
		for (engine::dashboard::WorldRow &world : sample.Worlds) {
			if (Connection != nullptr && world.Name == Universe_->NameOf(Replicated).Text())
				world.Role = "replica";
			else if (world.Name == Universe_->NameOf(Rendered).Text())
				world.Role = "shown";
		}
		if (Connection != nullptr)
			sample.Links.push_back(engine::dashboard::ReadLink("server", Connection->LinkStats()));
		sample.ImagesShown = static_cast<uint64_t>(FramesDrawn);
		sample.HasGpu = true;
		const engine::render::GpuMemoryStatistics gpu = Renderer.MemoryStatistics();
		sample.Gpu = {
			.LiveBytes = gpu.LiveBytes,
			.BufferBytes = gpu.BufferBytes,
			.TransferBufferBytes = gpu.TransferBufferBytes,
			.TextureBytes = gpu.TextureBytes,
			.DrawCalls = LastFrame.DrawCalls,
			.Triangles = LastFrame.Triangles,
		};
		if (wants.Memory) {
			AddCpuMemory(sample.CpuMemory);
			engine::render::AddGpuMemory(Renderer, wants.PreciseMemory, sample.GpuMemory);
			sample.PreciseMemory = wants.PreciseMemory;
		}
		Web.Give(std::move(sample));
	}

	void Client::SampleMemoryGraphs() {
		const double now = engine::core::Clock::Seconds();
		if (Debug.CpuMemory.Due(now)) {
			ENGINE_PROFILE_CAT("memory graph.cpu", engine::core::ProfileCategory::Engine);
			std::vector<engine::core::MemoryRow> rows;
			AddCpuMemory(rows);
			Debug.CpuMemory.Model.Take(ReadCpuMemory("client", std::move(rows), Debug.CpuMemory.IsPrecise()));
		}
		if (Debug.GpuMemory.Due(now)) {
			ENGINE_PROFILE_CAT("memory graph.gpu", engine::core::ProfileCategory::Render);
			std::vector<engine::core::MemoryRow> rows;
			const bool precise = Debug.GpuMemory.IsPrecise();
			engine::render::AddGpuMemory(Renderer, precise, rows);
			Debug.GpuMemory.Model.Take(engine::core::BuildMemoryReading("graphics card", 0, rows, precise));
		}
	}

	DebugPanelSample Client::SampleDebugPanel() {
		DebugPanelSample sample;
		if (Debug.RecordsCpu()) {
			sample.FrameMilliseconds = FrameGraph::FrameMilliseconds();
			sample.UnmarkedMilliseconds = FrameGraph::UnmarkedMilliseconds();
			for (const engine::core::FrameSpan &span : FrameGraph::Spans())
				sample.Spans.push_back(
					{std::string(span.Name), span.Depth, span.Milliseconds, span.SelfMilliseconds}
				);
			std::vector<engine::core::FrameSpan> systems;
			engine::core::FoldToSystems(FrameGraph::Spans(), systems);
			for (const engine::core::FrameSpan &span : systems)
				sample.SystemSpans.push_back(
					{std::string(span.Name), span.Depth, span.Milliseconds, span.SelfMilliseconds}
				);
		}
		if (Debug.RecordsGpu()) {
			engine::core::GpuFrameGraph::Drain(GpuSample);
			sample.GpuFresh = GpuSample.Frames > 0;
			sample.GpuDropped = GpuSample.Dropped;
			const auto [first, last] = GpuSample.LastFrame;
			for (size_t index = first; index < last; index++) {
				const engine::core::FrameSpan &span = GpuSample.Spans[index];
				sample.GpuSpans.push_back({std::string(span.Name), 0, span.Milliseconds, span.Milliseconds});
				sample.GpuMilliseconds += span.Milliseconds;
			}
		}
		if (Debug.RecordsUpdates()) {
			engine::core::DeltaSample updates;
			engine::core::DeltaProfile::Read(updates);
			sample.Updates = engine::core::BuildDeltaTree(updates);
			sample.UpdateFrames = updates.ClosedFrames;
		}
		sample.ResidentBytes = engine::parallel::ResidentBytes();
		sample.Connected = Connection != nullptr;
		if (Connection != nullptr) {
			sample.Link = SampleNetwork();
			sample.Network = NetworkPanelSampleOf(LinkRecord);
		}
		DescribeNetwork(sample.Network, Settings.Network, engine::core::TEST_HOOKS_COMPILED);
		sample.Profiles = Settings.Network.Extra;
		sample.HeapCompiledIn = HeapProfile::IsCompiledIn();
		sample.Heap = HeapProfile::Totals();
		sample.Gpu = Renderer.MemoryStatistics();
		if (Debug.GpuHeapPrecise()) sample.GpuTags = Renderer.MemoryByTag();
		Universe_->EachWorld([&](engine::world::WorldId id) {
			DebugWorldMemory world;
			world.Name = std::string(Universe_->NameOf(id).Text());
			Universe_->Enter(id, [&](engine::ecs::Store &store) {
				world.Entities = store.EntityCount();
				world.Tables = store.TableCount();
				world.ResidentBytes = store.ResidentStorageBytes();
				for (const auto &usage : store.ComponentUsages())
					world.Components.push_back(
						{std::string(engine::ecs::Components::Describe(usage.Component).Name.Text()),
						 usage.Rows,
						 usage.ResidentBytes}
					);
			});
			sample.Worlds.push_back(std::move(world));
		});
		return sample;
	}

	engine::render::NetworkStatistics Client::SampleNetwork() {
		engine::render::NetworkStatistics network;
		if (Connection == nullptr) {
			// Not connected stays not connected, and every field below stays
			// zero. `DrawDebugPanels` draws nothing at all for this.
			return network;
		}

		network.Connected = true;
		network.Joined = Connection->Joined();
		network.AppliedTick = Connection->Applied();

		const engine::net::ConnectionStats link = Connection->LinkStats();
		network.ReceivedBytes = link.BytesReceived;
		network.SentBytes = link.BytesSent;
		network.RoundTripMilliseconds = link.RoundTripMilliseconds;
		network.PacketsLost = link.PacketsLost + link.SendsLost;
		network.PacketsStale = link.PacketsStale;
		network.SendsOverBudget = link.SendsOverBudget;

		const engine::replication::LinkSample recent = LinkRecord.Over(1.0);
		if (recent.AtSeconds > 0.0) {
			const auto rate = [&](uint64_t change) { return static_cast<double>(change) / recent.AtSeconds; };
			network.ReceivedBytesPerSecond = rate(recent.Link.BytesReceived);
			network.SentBytesPerSecond = rate(recent.Link.BytesSent);
			network.ReceivedPacketsPerSecond = rate(recent.Link.PacketsReceived);
			network.SentPacketsPerSecond = rate(recent.Link.PacketsSent);
		}

		const engine::replication::Replica::Statistics &replica = Connection->ReplicaStats();
		network.Snapshots = replica.Snapshots;
		network.Deltas = replica.Deltas;
		network.Structures = replica.Structures;
		network.Malformed = replica.Malformed;
		network.Stale = replica.Stale;

		// The interpolation half, and the row count that says whether any of it
		// reached a draw list. Only once the world exists - before the join
		// there is no replicated store to enter.
		if (ReportedJoin) {
			Universe_->Enter(Replicated, [&network](engine::ecs::Store &store) {
				network.Entities = store.CountMatching<engine::scene::Transform>();

				if (const auto *drawList = store.Resource<engine::render::DrawList>()) {
					network.Drawn = drawList->Instances.size();
				}
				if (const auto *buffer = store.Resource<engine::replication::SnapshotBuffer>()) {
					network.TickRate = buffer->MeasuredTickRate();
					network.BehindTicks = buffer->Behind();
					network.Stalls = buffer->Stats().Stalls;
					network.Interpolated = buffer->Stats().Interpolated;
					network.Held = buffer->Stats().Held;
				}
			});
		}

		return network;
	}

	void Client::ReportReplica() {
		if (Connection == nullptr) {
			return;
		}

		// **A replica that joined and drew nothing reads from outside exactly
		// like a replica that never joined**, and the difference is four
		// numbers this process already has. Printed at exit rather than left in
		// the F3 panel, because the reported symptom - "nothing appears in the
		// scene" - is one somebody hits on a machine where they are looking at
		// the window rather than at a counter, and a run with `--frames`
		// produces no window to look at at all.
		//
		// Read in this order, and the first one that is wrong is the answer:
		// rows arrived, rows were drawn, the world moved between ticks.
		size_t entities = 0;
		size_t drawn = 0;
		double behind = 0.0;
		uint64_t stalls = 0;
		uint64_t interpolated = 0;
		uint64_t held = 0;
		double rate = 0.0;

		Universe_->Enter(Replicated, [&](engine::ecs::Store &store) {
			store.EachEntity([&entities](engine::ecs::Entity) { entities++; });

			if (const auto *drawList = store.Resource<engine::render::DrawList>()) {
				drawn = drawList->Instances.size();
			}
			if (const auto *buffer = store.Resource<engine::replication::SnapshotBuffer>()) {
				behind = buffer->Behind();
				stalls = buffer->Stats().Stalls;
				interpolated = buffer->Stats().Interpolated;
				held = buffer->Stats().Held;
				rate = buffer->MeasuredTickRate();
			}
		});

		ENGINE_INFO(
			"replica: {} entities · {} drawn · {:.2f} ticks behind · {} stall(s) · {} interpolated / {} held "
			"· {:.1f} Hz measured",
			entities,
			drawn,
			behind,
			stalls,
			interpolated,
			held,
			rate
		);
	}
}
