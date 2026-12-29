#include "Dlss.hpp"

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>

#include <glm/vec2.hpp>
#include <glm/vector_relational.hpp>

#ifdef MONO_DLSS_SDK_LIBRARIES
#include "AtomicGpuQueues.h"

#include <nvsdk_ngx_vk.h>
// The helpers of Vulkan use names the common ones define.
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace engine::render {
#ifndef MONO_DLSS_SDK_LIBRARIES
	// `TemporalView` holds one by pointer.
	struct DlssView {};

	bool DlssBuilt() {
		return false;
	}
	void AskForDlss(SDL_PropertiesID) {}
	void OpenDlss(SDL_GPUDevice *) {}
	std::string WhyNoDlss(SDL_GPUDevice *) {
		return "this build was made without NVIDIA's DLSS SDK";
	}
	bool ViewRecording::RecordDlss(const graph::RunContext &, const Impl::NamedTexture &, SDL_GPUTexture *&) {
		return false;
	}
#else
	namespace {
		// Names this engine to NVIDIA's library, which asks for a number that never changes.
		constexpr const char *PROJECT = "7b1f2c54-3d0a-4a55-9f0b-2f9a6d1c8e37";
		constexpr const char *DEVICE_PROPERTY = "engine.render.dlss";

		// The modes that tell how large a picture may be drawn, the nearest to native first.
		constexpr std::array MODES{
			NVSDK_NGX_PerfQuality_Value_DLAA,
			NVSDK_NGX_PerfQuality_Value_MaxQuality,
			NVSDK_NGX_PerfQuality_Value_Balanced,
			NVSDK_NGX_PerfQuality_Value_MaxPerf,
			NVSDK_NGX_PerfQuality_Value_UltraPerformance,
		};

		void NVSDK_CONV Heard(const char *message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature) {
			std::string_view text(message);
			while (text.ends_with('\n'))
				text.remove_suffix(1);
			ENGINE_DEBUG("ngx: {}", text);
		}

		std::string Code(NVSDK_NGX_Result result) {
			return std::format("{:#x}", static_cast<uint32_t>(result));
		}

		// NVIDIA's runtime on one device. It is not made for several threads.
		struct DlssDevice {
			SDL_GPUDevice *Device = nullptr;
			const AtomicGpuNativeV1 *Native = nullptr;
			std::mutex Mutex;
			NVSDK_NGX_Parameter *Capabilities = nullptr;
			std::string Why;
			bool Tried = false, Started = false;
			// Whether a network once did not start, as on a card with no room. NVIDIA's cleanup
			// crashes after that. Left alone it does so once the program has returned, and not
			// while the renderer closes.
			bool Failed = false;

			// Loads the runtime the first time, and says in `Why` and the log what stood in the way.
			void Start();

		  private:
			void Load();
		};

		DlssDevice *DeviceOf(SDL_GPUDevice *device) {
			if (device == nullptr) return nullptr;
			return static_cast<DlssDevice *>(
				SDL_GetPointerProperty(SDL_GetGPUDeviceProperties(device), DEVICE_PROPERTY, nullptr)
			);
		}

		void DlssDevice::Start() {
			if (Tried) return;
			Tried = true;
			Load();
			if (!Why.empty()) ENGINE_INFO("no DLSS here: {}", Why);
		}

		void DlssDevice::Load() {
			if (Native == nullptr || !Native->OptionalExtensions) {
				Why = "the graphics card or its driver lacks the Vulkan extensions DLSS needs";
				return;
			}
			// On Linux the runtime opens its libraries under names that come round again, so a
			// second start is handed the wrong one and crashes. Each program makes one device.
			static std::atomic_flag started;
			if (started.test_and_set()) {
				Why = "NVIDIA's runtime starts once in a process, and another graphics device has it";
				return;
			}
			const std::wstring beside = core::Paths::Base().wstring();
			const std::wstring sdk = std::filesystem::path(MONO_DLSS_SDK_LIBRARIES).wstring();
			const std::array<const wchar_t *, 2> folders{beside.c_str(), sdk.c_str()};
			std::error_code failed;
			const std::wstring scratch = std::filesystem::temp_directory_path(failed).wstring();
			NVSDK_NGX_FeatureCommonInfo info{};
			info.PathListInfo = {folders.data(), static_cast<unsigned int>(folders.size())};
			info.LoggingInfo = {&Heard, NVSDK_NGX_LOGGING_LEVEL_ON, true};
			NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_Init_with_ProjectID(
				PROJECT,
				NVSDK_NGX_ENGINE_TYPE_CUSTOM,
				"1.0",
				scratch.c_str(),
				Native->Instance,
				Native->PhysicalDevice,
				Native->Device,
				Native->GetInstanceProcAddr,
				Native->GetDeviceProcAddr,
				&info
			);
			if (NVSDK_NGX_FAILED(result)) {
				Why = "NVIDIA's runtime does not start on this driver (" + Code(result) + ")";
				return;
			}
			Started = true;
			result = NVSDK_NGX_VULKAN_GetCapabilityParameters(&Capabilities);
			if (NVSDK_NGX_FAILED(result) || Capabilities == nullptr) {
				Why = "the driver is too old for DLSS (" + Code(result) + ")";
				return;
			}
			const auto number = [&](const char *name) {
				int value = 0;
				Capabilities->Get(name, &value);
				return value;
			};
			if (number(NVSDK_NGX_Parameter_SuperSampling_Available) != 0) return;
			if (number(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver) != 0)
				Why = std::format(
					"DLSS needs driver {}.{} or later",
					number(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor),
					number(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor)
				);
			else
				Why = "no DLSS library beside the program, or none for this card (" +
					  Code(
						  static_cast<NVSDK_NGX_Result>(
							  number(NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult)
						  )
					  ) +
					  ")";
		}

		void SDLCALL Close(void *held, bool retired) {
			const std::unique_ptr<DlssDevice> device(static_cast<DlssDevice *>(held));
			// Work that may still run must keep what it uses.
			if (!device->Started || device->Failed || !retired) return;
			if (device->Capabilities != nullptr) NVSDK_NGX_VULKAN_DestroyParameters(device->Capabilities);
			NVSDK_NGX_VULKAN_Shutdown1(device->Native->Device);
		}

		// The mode that draws a picture this size, or nothing when none does.
		//
		// @param takes Filled with the sizes the modes draw best, for the refusal.
		std::optional<NVSDK_NGX_PerfQuality_Value>
		ModeFor(NVSDK_NGX_Parameter *capabilities, glm::uvec2 drawn, glm::uvec2 target, std::string &takes) {
			std::optional<NVSDK_NGX_PerfQuality_Value> nearest;
			uint32_t least = UINT32_MAX;
			for (const auto mode : MODES) {
				glm::uvec2 best(0), high(0), low(0);
				float sharpness = 0.0f;
				const NVSDK_NGX_Result asked = NGX_DLSS_GET_OPTIMAL_SETTINGS(
					capabilities,
					target.x,
					target.y,
					mode,
					&best.x,
					&best.y,
					&high.x,
					&high.y,
					&low.x,
					&low.y,
					&sharpness
				);
				if (NVSDK_NGX_FAILED(asked) || best.x == 0 || best.y == 0) continue;
				// A mode of one size gives no range. A pixel either way is only how the
				// two of us round.
				low = glm::min(low.x == 0 ? best : low, best) - 1u;
				high = glm::max(high, best) + 1u;
				takes += std::format("{}{}x{}", takes.empty() ? "" : ", ", best.x, best.y);
				if (glm::any(glm::lessThan(drawn, low)) || glm::any(glm::greaterThan(drawn, high))) continue;
				const uint32_t apart = best.x > drawn.x ? best.x - drawn.x : drawn.x - best.x;
				if (apart >= least) continue;
				least = apart;
				nearest = mode;
			}
			return nearest;
		}
	}

	struct DlssView {
		DlssDevice &Owner;
		glm::uvec2 Drawn{0}, Target{0};
		NVSDK_NGX_Parameter *Parameters = nullptr;
		NVSDK_NGX_Handle *Feature = nullptr;
		// Whether the library refused this size, which it would again.
		bool Refused = false;

		explicit DlssView(DlssDevice &owner) : Owner(owner) {}
		DlssView(const DlssView &) = delete;
		DlssView &operator=(const DlssView &) = delete;
		~DlssView() {
			const std::scoped_lock lock(Owner.Mutex);
			// The library asks that no frame in flight uses it any more.
			if (Feature != nullptr) {
				SDL_WaitForGPUIdle(Owner.Device);
				NVSDK_NGX_VULKAN_ReleaseFeature(Feature);
			}
			if (Parameters != nullptr) NVSDK_NGX_VULKAN_DestroyParameters(Parameters);
		}

		// Makes the network for a size, into an open command buffer.
		bool Make(VkCommandBuffer command) {
			std::string takes;
			const auto mode = ModeFor(Owner.Capabilities, Drawn, Target, takes);
			if (!mode) {
				ENGINE_WARN(
					"DLSS does not build {}x{} up to {}x{}, only {}; this view is upscaled without it",
					Drawn.x,
					Drawn.y,
					Target.x,
					Target.y,
					takes.empty() ? "no size at all" : takes
				);
				return false;
			}
			NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_AllocateParameters(&Parameters);
			if (NVSDK_NGX_SUCCEED(result)) {
				NVSDK_NGX_DLSS_Create_Params wanted{};
				wanted.Feature = {Drawn.x, Drawn.y, Target.x, Target.y, *mode};
				// Depth is 1 at the eye, and the picture is light before the exposure.
				wanted.InFeatureCreateFlags =
					NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
					NVSDK_NGX_DLSS_Feature_Flags_DepthInverted | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
				result = NGX_VULKAN_CREATE_DLSS_EXT1(
					Owner.Native->Device, command, 1, 1, &Feature, Parameters, &wanted
				);
			}
			if (NVSDK_NGX_SUCCEED(result)) return true;
			ENGINE_WARN(
				"DLSS did not start for {}x{} up to {}x{} ({}); this view is upscaled without it",
				Drawn.x,
				Drawn.y,
				Target.x,
				Target.y,
				Code(result)
			);
			Feature = nullptr;
			Owner.Failed = true;
			return false;
		}
	};

	bool DlssBuilt() {
		return true;
	}

	void AskForDlss(SDL_PropertiesID deviceProperties) {
		// What NVIDIA's SDK 310.9 answers when asked, which it only does with an instance. The
		// addresses of buffers rest on device groups below Vulkan 1.1.
		static constexpr std::array NAMES{
			VK_NVX_BINARY_IMPORT_EXTENSION_NAME,
			VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME,
			VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
			VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME,
			VK_KHR_DEVICE_GROUP_EXTENSION_NAME,
		};
		// SDL links the feature into its own list, so each thread that makes a device has one.
		thread_local VkPhysicalDeviceBufferDeviceAddressFeaturesKHR addresses{};
		addresses.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR;
		addresses.bufferDeviceAddress = VK_TRUE;
		thread_local AtomicGpuOptionalExtensions wanted{};
		wanted = {
			static_cast<uint32_t>(NAMES.size()),
			NAMES.data(),
			VK_KHR_DEVICE_GROUP_CREATION_EXTENSION_NAME,
			&addresses
		};
		SDL_SetPointerProperty(deviceProperties, ATOMIC_GPU_OPTIONAL_EXTENSIONS_PROPERTY, &wanted);
	}

	void OpenDlss(SDL_GPUDevice *device) {
		const SDL_PropertiesID properties = SDL_GetGPUDeviceProperties(device);
		const auto *native = static_cast<const AtomicGpuNativeV1 *>(
			SDL_GetPointerProperty(properties, ATOMIC_GPU_NATIVE_DEVICE_PROPERTY, nullptr)
		);
		if (native == nullptr || native->StructSize < sizeof(AtomicGpuNativeV1) ||
			native->AbiVersion != ATOMIC_GPU_QUEUES_ABI_VERSION)
			return;
		auto held = std::make_unique<DlssDevice>();
		held->Device = device;
		held->Native = native;
		if (!native->DeferDeviceCleanup(device, &Close, held.get())) {
			ENGINE_WARN("no DLSS: {}", SDL_GetError());
			return;
		}
		SDL_SetPointerProperty(properties, DEVICE_PROPERTY, held.release());
	}

	std::string WhyNoDlss(SDL_GPUDevice *device) {
		DlssDevice *const held = DeviceOf(device);
		if (held == nullptr) return "the graphics device does not run on Vulkan";
		const std::scoped_lock lock(held->Mutex);
		held->Start();
		return held->Why;
	}

	bool ViewRecording::RecordDlss(
		const graph::RunContext &context, const Impl::NamedTexture &source, SDL_GPUTexture *&result
	) {
		const auto depth = ReadPort(context, core::Name("depth"));
		const auto velocity = ReadPort(context, core::Name("velocity"));
		if (Prepared.Temporal == nullptr || !depth.IsValid() || !velocity.IsValid()) return false;
		TemporalView &view = *Prepared.Temporal;
		TemporalImage &built = view.Colour[0];
		const glm::uvec2 drawn(Prepared.SceneWidth, Prepared.SceneHeight);
		const glm::uvec2 target(Prepared.UpscaledWidth, Prepared.UpscaledHeight);
		if (!WhyNoDlss(State->Device).empty()) return false;
		DlssDevice &device = *DeviceOf(State->Device);
		if (!view.Dlss || view.Dlss->Drawn != drawn || view.Dlss->Target != target) {
			view.Dlss = std::make_shared<DlssView>(device);
			view.Dlss->Drawn = drawn;
			view.Dlss->Target = target;
		}
		DlssView &dlss = *view.Dlss;
		// The upscaler that stands in may not take DLSS's picture for its own history.
		const bool history = view.Ready && view.KeptPhase + 1 == view.Phase && dlss.Feature != nullptr;
		if (dlss.Refused) return false;
		const auto refuse = [&](std::string_view why = {}) {
			if (!why.empty())
				ENGINE_WARN("DLSS {}: {}; this view is upscaled without it", why, SDL_GetError());
			dlss.Refused = true;
			view.KeptPhase = view.Phase;
			return false;
		};
		if (!State->Temporal->Ensure(built, target.x, target.y, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT))
			return refuse("has no picture to draw into");

		const std::scoped_lock lock(device.Mutex);
		const VkCommandBuffer command = device.Native->CommandBuffer(Live.Command);
		if (command == VK_NULL_HANDLE) return refuse("cannot reach the command buffer");
		if (dlss.Feature == nullptr && !dlss.Make(command)) return refuse();

		const std::array<SDL_GPUTexture *, 4> textures{
			source.Texture, depth.Texture, velocity.Texture, built.Texture
		};
		std::array<NVSDK_NGX_Resource_VK, 4> resources{};
		for (size_t index = 0; index < textures.size(); ++index) {
			const bool written = index == 3;
			AtomicGpuNativeTexture native{};
			if (!device.Native->OpenTexture(Live.Command, textures[index], written, &native))
				return refuse("cannot take this frame's images");
			resources[index] = NVSDK_NGX_Create_ImageView_Resource_VK(
				native.View,
				native.Image,
				{native.AspectFlags, 0, 1, 0, 1},
				native.Format,
				native.Width,
				native.Height,
				written
			);
		}
		NVSDK_NGX_VK_DLSS_Eval_Params frame{};
		frame.Feature.pInColor = &resources[0];
		frame.Feature.pInOutput = &resources[3];
		frame.pInDepth = &resources[1];
		frame.pInMotionVectors = &resources[2];
		frame.InJitterOffsetX = view.Jitter.x;
		frame.InJitterOffsetY = view.Jitter.y;
		frame.InRenderSubrectDimensions = {drawn.x, drawn.y};
		frame.InReset = history ? 0 : 1;
		// Ours say how far a surface came, as a part of the picture. NVIDIA asks how far back it
		// was, in drawn pixels.
		frame.InMVScaleX = -float(drawn.x);
		frame.InMVScaleY = -float(drawn.y);
		frame.InFrameTimeDeltaInMsec = view.SinceLast * 1000.0f;
		const NVSDK_NGX_Result evaluated =
			NGX_VULKAN_EVALUATE_DLSS_EXT(command, dlss.Feature, dlss.Parameters, &frame);
		device.Native->CloseTexture(Live.Command, built.Texture);
		if (NVSDK_NGX_FAILED(evaluated)) {
			ENGINE_WARN("DLSS stopped ({}); this view is upscaled without it", Code(evaluated));
			return refuse();
		}
		Result.ComputeDispatches++;
		view.KeptPhase = view.Phase;
		result = built.Texture;
		return true;
	}
#endif
}
