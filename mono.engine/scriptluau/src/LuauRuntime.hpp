#pragma once

// The Luau half of the two-VM surface.
//
// Private to this module. Nothing outside constructs one - `MakeRuntime` picks
// an implementation and hands back a `Runtime`, which is what keeps a
// `lua_State` from ever reaching a public header.

#include <engine/script/Runtime.hpp>

struct lua_State;

namespace Luau::CodeGen {
	struct HostIrHooks;
}

namespace engine::script {

	// What the code generator may compute in place of a call of a `Vector3`'s
	// member. See `LuauNativeVector.cpp`.
	Luau::CodeGen::HostIrHooks NativeVectorHooks();

	class LuauRuntime final : public Runtime {
	  public:
		LuauRuntime(ecs::Store &store, const RuntimeLimits &limits);
		~LuauRuntime() override;

		bool Run(std::string_view source, std::string_view name) override;
		DataScriptPackageRunResult RunDataScriptPackage(
			const DataScriptPackageContext &context, std::string_view source, std::string_view entry
		) override;

		bool RunInstance(ecs::Entity instance) override;
		void StopScript(ecs::Entity instance) override;

		bool Heartbeat(float delta) override;
		bool RenderStepped(float delta) override;
		void FireOriginMoved(const core::Vector3 &shift) override;
		void CompileAhead(std::span<const std::string_view> programs) override;

		Language Which() const override {
			return Language::Luau;
		}

		bool NativeCode() const override;

		Debugger TakeDebugger() override;

		ScriptSurface Surface() const override;

		// The interrupt counter the step budget already maintains.
		//
		// **Nothing is added to the hot path to produce this.** `Interrupt` runs
		// at every loop back-edge, call and return because the budget needs it
		// to; this is the number it was already incrementing.
		//
		// @return Cumulative steps since this runtime was made.
		uint64_t StepsTaken() const override;
		VmMemorySnapshot MemorySnapshot() const override;
		void BeginMemoryWindow() override;

		// --- the host seam ---------------------------------------------------

		void SetHost(HostSurface *host) override;
		bool Invoke(HostCallback callback, HostArguments arguments) override;
		bool Invoke(HostCallback callback, HostArguments arguments, HostValue &result) override;
		bool ResolveHostCall(uint64_t token, bool succeeded, HostValue value, std::string failure) override;
		bool FireHostEvent(ecs::Entity subject, std::string_view event, HostArguments arguments) override;
		void Release(HostCallback callback) override;

		// --- the character controller (`LuauCharacterController.cpp`) -------

		bool BindCharacterController(
			ecs::Entity module, std::span<const ecs::Entity> reload, std::string &error
		) override;
		void UnbindCharacterController() override;
		bool StepCharacter(CharacterStepFrame &frame, std::string &error) override;
		bool AnimateCharacter(const CharacterAnimateFrame &frame, std::string &error) override;
		void ReleaseCharacter(ecs::Entity humanoid) override;

	  private:
		// Runs one host entry under `GuardLuauHost`, leaving what it threw in
		// `Error`.
		template <class Work> bool Guarded(Work &&work);

		// The entries of the same names, inside their guard.
		bool RunChunk(std::string_view source, std::string_view name);
		bool Beat(float delta);
		bool RenderBeat(float delta);
		void OriginMoved(const core::Vector3 &shift);

		// Both `Invoke`s; a null `result` lets the handler run as a coroutine.
		bool InvokeCallback(HostCallback callback, HostArguments arguments, HostValue *result);

		lua_State *State = nullptr;
		bool PackageUsed = false;
	};
}
