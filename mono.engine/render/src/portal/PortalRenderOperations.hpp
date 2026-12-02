#pragma once

#include "portal/PortalResidentImages.hpp"

#include <engine/render/Renderer.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/portal/PortalCaptureTreeComposition.hpp>
#include <engine/render/portal/PortalCaptureTreeQueue.hpp>
#include <engine/render/portal/PortalImageQueue.hpp>
#include <engine/render/portal/PortalImageRuntime.hpp>
#include <engine/render/resources/ResourceImageQueue.hpp>

#include <cstdint>
#include <memory>
#include <utility>

namespace engine::render {
#if ENGINE_ASSERTS_ENABLED
	namespace test_support {
		enum class PortalTerminalKind { ReleaseImage, CancelComposition, CancelPreparation };
		struct PortalTerminalCall {
			const Renderer *Owner = nullptr;
			PortalTerminalKind Kind = PortalTerminalKind::ReleaseImage;
			uint64_t Token = 0;
			bool Released = false;
		};
		struct PortalTerminalObserver {
			void *Context = nullptr;
			void (*Record)(void *, PortalTerminalCall) = nullptr;
		};
		inline thread_local PortalTerminalObserver PortalTerminalObserverForTests;
	}
#endif
	// The portal coordinator only needs this bounded set of renderer operations.
	// Keeping it here stops transport and retirement state from depending on the
	// renderer's general frame and resource APIs.
	class PortalRenderOperations {
	  public:
		explicit PortalRenderOperations(Renderer &renderer) : Render(renderer) {}

		std::unique_ptr<PortalImageProducer> CreateProducer(
			world::Universe &universe,
			world::WorldId world,
			world::PresentationAddress requests,
			PortalResidentImages *resident,
			ShaderLibrary *shaders,
			bool postProcessing
		) {
			return std::make_unique<PortalImageProducer>(
				universe, Render, world, std::move(requests), resident, shaders, postProcessing
			);
		}
		std::unique_ptr<PortalImageSource> CreateSource(
			world::Universe &universe,
			world::WorldId world,
			world::PresentationAddress replies,
			PortalInboxLimits limits,
			PortalResidentImages *resident
		) {
			return std::make_unique<PortalImageSource>(
				universe, Render, world, std::move(replies), limits, resident
			);
		}
		bool InstallPipeline(core::Name name, const graph::RenderGraph &pipeline) {
			return Render.SetPipeline(name, pipeline);
		}
		bool SetPipeline(core::Name name, const graph::RenderGraph &pipeline) {
			return InstallPipeline(name, pipeline);
		}
		Renderer &RendererRef() {
			return Render;
		}
		const Renderer &RendererRef() const {
			return Render;
		}
		bool OwnsResident(const PortalResidentImages &resident) const {
			return resident.Owns(Render);
		}
		// Source and producer state own portal work. These are the complete GPU
		// operations that state may request, so neither role reaches the renderer's
		// general frame state directly.
		bool HasDevice() const {
			return Render.Backend().Device != nullptr;
		}
		bool InitialiseInterface(InterfacePass &interface) const {
			const auto backend = Render.Backend();
			return backend.Device != nullptr && interface.Initialise(backend.Device, backend.ColourFormat);
		}

		template <typename... Args> decltype(auto) QueuePortalImage(Args &&...args) {
			return render::QueuePortalImage(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) QueuePortalImageLayerSet(Args &&...args) {
			return render::QueuePortalImageLayerSet(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) PortalImageLayerSetReady(Args &&...args) const {
			return render::PortalImageLayerSetReady(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) QueuePortalCaptureTree(Args &&...args) {
			return render::QueuePortalCaptureTree(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) FindPortalCaptureTree(Args &&...args) const {
			return render::FindPortalCaptureTree(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) AcquirePortalCaptureTreeLease(Args &&...args) {
			return render::AcquirePortalCaptureTreeLease(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) ReleasePortalCaptureTreeLease(Args &&...args) {
			return render::ReleasePortalCaptureTreeLease(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) ReleasePortalCaptureTree(Args &&...args) {
			return render::ReleasePortalCaptureTree(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) DropPortalCaptureTree(Args &&...args) {
			return render::DropPortalCaptureTree(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) RetainPortalLensPrograms(Args &&...args) {
			return render::RetainPortalLensPrograms(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) ReleasePortalLensPrograms(Args &&...args) {
			return render::ReleasePortalLensPrograms(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) QueueResourceImage(Args &&...args) {
			return render::QueueResourceImage(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) QueueResourceImages(Args &&...args) {
			return render::QueueResourceImages(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) TakeResourceImage(Args &&...args) {
			return render::TakeResourceImage(Render, std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) TakeResourceImages(Args &&...args) {
			return render::TakeResourceImages(Render, std::forward<Args>(args)...);
		}
		bool CancelResourceImage(uint64_t token) {
			return render::CancelResourceImage(Render, token);
		}
		uint64_t ResourceRevision() const {
			return Render.ResourceRevision();
		}
		template <typename... Args> decltype(auto) ForgetWorld(Args &&...args) {
			return Render.ForgetWorld(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) MeshExtentOf(Args &&...args) const {
			return Render.MeshExtentOf(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) TextureHandle(Args &&...args) const {
			return Render.TextureHandle(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) TextureCell(Args &&...args) const {
			return Render.TextureCell(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) TextureSize(Args &&...args) const {
			return Render.TextureSize(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) TextureAnimationSignature(Args &&...args) const {
			return Render.TextureAnimationSignature(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) PostProcessShaderName(Args &&...args) const {
			return Render.PostProcessShaderName(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) LensShaderHash(Args &&...args) const {
			return Render.LensShaderHash(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) SetAnimationTime(Args &&...args) {
			return Render.SetAnimationTime(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) RenderViews(Args &&...args) {
			return Render.Render(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) SunDirection(Args &&...args) const {
			return Render.SunDirection(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) SunAmbient(Args &&...args) const {
			return Render.SunAmbient(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) SunColor(Args &&...args) const {
			return Render.SunColor(std::forward<Args>(args)...);
		}
		template <typename... Args> decltype(auto) SetSun(Args &&...args) {
			return Render.SetSun(std::forward<Args>(args)...);
		}
		const ImportedPortalCaptureTree *FindCaptureTree(uint64_t token) const {
			return render::FindPortalCaptureTree(Render, token);
		}
		uint64_t ComposeBodyImage(const PortalImageCapture &capture, const View &body) {
			return render::ComposePortalBodyImage(Render, capture, body);
		}
		PortalTreeCompositionStatus BeginComposition(uint64_t tree, const View &body, uint64_t &job) {
			return render::BeginPortalCaptureTreeComposition(Render, tree, body, job);
		}
		PortalTreeCompositionStatus BeginPreparation(uint64_t tree, const View &body, uint64_t &preparation) {
			return render::BeginPortalCaptureTreePreparation(Render, tree, body, preparation);
		}
		PortalTreeCompositionStatus
		BeginPreparedComposition(uint64_t preparation, const View &body, uint64_t &job) {
			return render::BeginPreparedPortalCaptureTreeComposition(Render, preparation, body, job);
		}
		PortalTreeCompositionStatus
		BeginShadowAssembly(uint64_t job, const PortalShadowSnapshot &manifest, bool preparation) {
			return preparation
					   ? render::BeginPortalCaptureTreePreparationShadowAssembly(Render, job, manifest)
					   : render::BeginPortalCaptureTreeShadowAssembly(Render, job, manifest);
		}
		PortalTreeCompositionStatus
		UploadShadowTile(uint64_t job, uint32_t node, std::span<const std::byte> packet, bool preparation) {
			return preparation ? render::AcceptPortalPreparedShadowTile(Render, job, node, packet)
							   : render::AcceptPortalCaptureTreeShadowTile(Render, job, node, packet);
		}
		PortalTreeCompositionStatus CommitShadowAssembly(uint64_t job, uint32_t node, bool preparation) {
			return preparation ? render::CommitPortalPreparedShadowAssembly(Render, job, node)
							   : render::CommitPortalCaptureTreeShadowAssembly(Render, job, node);
		}
		PortalTreeCompositionProgress Poll(uint64_t job, bool preparation) {
			return preparation ? render::PollPortalCaptureTreePreparation(Render, job)
							   : render::PollPortalCaptureTreeComposition(Render, job);
		}
		void CancelComposition(uint64_t job) {
#if ENGINE_ASSERTS_ENABLED
			const auto observer = test_support::PortalTerminalObserverForTests;
			if (observer.Record)
				observer.Record(
					observer.Context, {&Render, test_support::PortalTerminalKind::CancelComposition, job}
				);
#endif
			render::CancelPortalCaptureTreeComposition(Render, job);
		}
		void CancelPreparation(uint64_t preparation) {
#if ENGINE_ASSERTS_ENABLED
			const auto observer = test_support::PortalTerminalObserverForTests;
			if (observer.Record)
				observer.Record(
					observer.Context,
					{&Render, test_support::PortalTerminalKind::CancelPreparation, preparation}
				);
#endif
			render::CancelPortalCaptureTreePreparation(Render, preparation);
		}
		void ReleaseImage(uint64_t image) {
#if ENGINE_ASSERTS_ENABLED
			const bool released = render::DropPortalImage(Render, image);
			const auto observer = test_support::PortalTerminalObserverForTests;
			if (observer.Record)
				observer.Record(
					observer.Context,
					{&Render, test_support::PortalTerminalKind::ReleaseImage, image, released}
				);
#else
			render::DropPortalImage(Render, image);
#endif
		}

	  private:
		Renderer &Render;
	};
}
