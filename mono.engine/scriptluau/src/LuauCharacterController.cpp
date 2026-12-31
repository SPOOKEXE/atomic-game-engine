// The Luau half of the character controller binding (`CharacterController.hpp`).
//
// **`ctx` is one reused, read-only table per runtime.** Each `Step` refills it
// from the frame and locks it again, so a step allocates the few vectors it
// shows and nothing for the table itself. Read-only is the purity contract the
// VM can enforce: a `Step` that writes `ctx` raises. Its methods (`Move`,
// `SetState`, `Face`) live on its metatable and act on the frame the engine is
// stepping, which is only set while `Step` runs.
//
// **No JavaScript twin, and that is a scope rather than a binding gap.** A
// JavaScript world runs the Luau defaults in its companion runtime, which is
// this file; a JavaScript controller module is not bound yet.

#include "LuauBindings.hpp"
#include "LuauRuntime.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/script/CharacterController.hpp>

#include <cmath>
#include <lua.h>
#include <lualib.h>

namespace engine::script {

	namespace {
		using CharacterBinding = LuauContext::CharacterController;

		CharacterStepFrame &CurrentFrame(lua_State *state) {
			LuauContext &context = ContextOf(state);
			if (context.Character.Frame == nullptr) luaL_errorL(state, "ctx is only usable while Step runs");
			return *context.Character.Frame;
		}

		// `ctx.Tier`: the tier's script name.
		void PushTier(lua_State *state, scene::SimulationTier tier) {
			const std::string_view name = scene::DescribeTier(tier);
			lua_pushlstring(state, name.data(), name.size());
		}

		// A state name, or nil for none.
		void PushName(lua_State *state, core::Name name) {
			if (!name.IsValid()) {
				lua_pushnil(state);
				return;
			}
			const std::string_view text = name.Text();
			lua_pushlstring(state, text.data(), text.size());
		}

		void SetVector(lua_State *state, int table, const char *field, const core::Vector3 &value) {
			PushVector3(state, value);
			lua_setfield(state, table, field);
		}

		void SetNumber(lua_State *state, int table, const char *field, double value) {
			lua_pushnumber(state, value);
			lua_setfield(state, table, field);
		}

		void SetBoolean(lua_State *state, int table, const char *field, bool value) {
			lua_pushboolean(state, value);
			lua_setfield(state, table, field);
		}

		// Writes the fields a `ctx:Move` changes. Everything `ctx` says is told with +Y up
		// (`CharacterStepFrame::Told`), and `Upright` turns it into the world.
		void FillMotion(lua_State *state, int table, const CharacterStepFrame &frame) {
			*PushCFrame(state) = frame.ToldFrame();
			lua_setfield(state, table, "CFrame");
			SetVector(state, table, "Velocity", frame.Told(frame.Velocity));
			SetBoolean(state, table, "Grounded", frame.Grounded);
			SetVector(state, table, "GroundNormal", frame.Told(frame.GroundNormal));
		}

		// Refills the reused `ctx` and its tables from `frame`, leaving them
		// read-only. Leaves nothing on the stack.
		void FillContext(lua_State *state, const CharacterBinding &binding, const CharacterStepFrame &frame) {
			lua_getref(state, binding.Context);
			const int ctx = lua_gettop(state);
			lua_setreadonly(state, ctx, false);
			FillMotion(state, ctx, frame);
			SetVector(state, ctx, "ExternalVelocity", frame.Told(frame.ExternalVelocity));
			PushName(state, frame.State.Name);
			lua_setfield(state, ctx, "State");
			PushName(state, frame.State.Previous);
			lua_setfield(state, ctx, "Previous");
			SetNumber(state, ctx, "StateElapsed", frame.State.Elapsed);
			SetNumber(state, ctx, "DeltaTime", frame.DeltaTime);
			SetBoolean(state, ctx, "Predicting", frame.Predicting);
			PushTier(state, frame.Tier);
			lua_setfield(state, ctx, "Tier");
			SetVector(state, ctx, "Gravity", frame.Told(frame.Gravity));
			*PushCFrame(state) = frame.Upright;
			lua_setfield(state, ctx, "Upright");
			SetVector(state, ctx, "RootMotion", frame.Told(frame.RootMotion));
			SetNumber(state, ctx, "RootMotionYaw", frame.RootMotionYaw);

			lua_getref(state, binding.Intent);
			const int intent = lua_gettop(state);
			lua_setreadonly(state, intent, false);
			SetVector(state, intent, "MoveDirection", frame.Told(frame.Intent.Move));
			SetVector(state, intent, "FacingDirection", frame.Told(frame.Intent.Facing));
			SetBoolean(state, intent, "Jump", frame.Intent.Jump);
			lua_setreadonly(state, intent, true);
			lua_setfield(state, ctx, "Intent");

			const scene::Humanoid &tuning = frame.Tuning;
			lua_getref(state, binding.Tuning);
			const int humanoid = lua_gettop(state);
			lua_setreadonly(state, humanoid, false);
			SetNumber(state, humanoid, "WalkSpeed", tuning.WalkSpeed);
			SetNumber(state, humanoid, "SwimSpeed", scene::SwimSpeedOf(tuning));
			SetNumber(state, humanoid, "JumpPower", tuning.JumpSpeed);
			const float gravity = std::max(frame.Gravity.Magnitude(), 1e-3f);
			SetNumber(state, humanoid, "JumpHeight", tuning.JumpSpeed * tuning.JumpSpeed / (2.0f * gravity));
			SetBoolean(state, humanoid, "UseJumpPower", true);
			SetBoolean(state, humanoid, "AutoRotate", tuning.AutoRotate);
			SetNumber(state, humanoid, "StepHeight", tuning.StepHeight);
			SetNumber(state, humanoid, "MaxSlopeAngle", tuning.MaxSlopeAngle);
			SetNumber(state, humanoid, "GroundSnapDistance", tuning.GroundSnapDistance);
			SetNumber(state, humanoid, "HipHeight", tuning.HipHeight);
			SetNumber(state, humanoid, "Health", tuning.Health);
			SetNumber(state, humanoid, "MaxHealth", tuning.MaxHealth);
			lua_setreadonly(state, humanoid, true);
			lua_setfield(state, ctx, "Humanoid");

			if (frame.Water) {
				const CharacterWater &around = *frame.Water;
				lua_getref(state, binding.Water);
				const int water = lua_gettop(state);
				lua_setreadonly(state, water, false);
				SetNumber(state, water, "Height", around.Height);
				SetNumber(state, water, "Depth", around.Depth);
				SetVector(state, water, "Velocity", frame.Told(around.Velocity));
				SetVector(state, water, "Normal", frame.Told(around.Normal));
				SetNumber(state, water, "HalfHeight", frame.HalfHeight());
				SetNumber(state, water, "Radius", frame.Radius());
				lua_setreadonly(state, water, true);
			} else {
				lua_pushnil(state);
			}
			lua_setfield(state, ctx, "Water");

			lua_getref(state, binding.Requests);
			const int requests = lua_gettop(state);
			lua_setreadonly(state, requests, false);
			lua_cleartable(state, requests);
			for (int index = 0; index < frame.State.RequestCount; ++index) {
				PushName(state, frame.State.Requests[index]);
				lua_rawseti(state, requests, index + 1);
			}
			lua_setreadonly(state, requests, true);
			lua_setfield(state, ctx, "Requests");

			lua_getref(state, binding.Disabled);
			const int disabled = lua_gettop(state);
			lua_setreadonly(state, disabled, false);
			lua_cleartable(state, disabled);
			for (int index = 0; index < frame.State.DisabledCount; ++index) {
				PushName(state, frame.State.Disabled[index]);
				lua_pushboolean(state, true);
				lua_rawset(state, disabled);
			}
			lua_setreadonly(state, disabled, true);
			lua_setfield(state, ctx, "Disabled");

			lua_setreadonly(state, ctx, true);
			lua_pop(state, 1);
		}

		// `ctx:Move(velocity)` -> hits: `{ { Instance, Normal, Climbable } }`.
		int ContextMove(lua_State *state) {
			CharacterStepFrame &frame = CurrentFrame(state);
			const core::Vector3 velocity = CheckVector3(state, 2);
			if (!std::isfinite(velocity.X) || !std::isfinite(velocity.Y) || !std::isfinite(velocity.Z))
				luaL_errorL(state, "ctx:Move needs a finite velocity");
			const physics::CharacterMoveResult &moved = frame.Move(frame.Meant(velocity));

			luaL_checktype(state, 1, LUA_TTABLE);
			lua_setreadonly(state, 1, false);
			FillMotion(state, 1, frame);
			lua_setreadonly(state, 1, true);

			lua_createtable(state, static_cast<int>(moved.HitCount), 0);
			for (size_t index = 0; index < moved.HitCount; ++index) {
				const physics::CharacterHit &hit = moved.Hits[index];
				lua_createtable(state, 0, 3);
				PushInstanceValue(state, hit.Entity);
				lua_setfield(state, -2, "Instance");
				PushVector3(state, frame.Told(hit.Normal));
				lua_setfield(state, -2, "Normal");
				lua_pushboolean(state, hit.Climbable);
				lua_setfield(state, -2, "Climbable");
				lua_rawseti(state, -2, static_cast<int>(index + 1));
			}
			return 1;
		}

		// `ctx:SetState(name)`: the last call in a step wins.
		int ContextSetState(lua_State *state) {
			CharacterStepFrame &frame = CurrentFrame(state);
			size_t length = 0;
			const char *name = luaL_checklstring(state, 2, &length);
			if (length == 0) luaL_errorL(state, "ctx:SetState needs a state name");
			frame.StagedState = core::Name(std::string_view(name, length));
			return 0;
		}

		// `ctx:Face(direction)`: stages the root's yaw toward a level direction.
		int ContextFace(lua_State *state) {
			CurrentFrame(state).Face(CheckVector3(state, 2));
			return 0;
		}

		int NewTable(lua_State *state) {
			lua_newtable(state);
			return lua_ref(state, -1);
		}

		// Makes the reused `ctx` table, its sub-tables and its method
		// metatable, once per runtime.
		void PrepareContext(lua_State *state, CharacterBinding &binding) {
			if (binding.Context != LUA_NOREF) return;
			binding.Intent = NewTable(state);
			lua_pop(state, 1);
			binding.Tuning = NewTable(state);
			lua_pop(state, 1);
			binding.Water = NewTable(state);
			lua_pop(state, 1);
			binding.Requests = NewTable(state);
			lua_pop(state, 1);
			binding.Disabled = NewTable(state);
			lua_pop(state, 1);
			binding.Graphs = NewTable(state);
			lua_pop(state, 1);

			lua_newtable(state);
			lua_newtable(state);
			lua_newtable(state);
			lua_pushcfunction(state, ContextMove, "Move");
			lua_setfield(state, -2, "Move");
			lua_pushcfunction(state, ContextSetState, "SetState");
			lua_setfield(state, -2, "SetState");
			lua_pushcfunction(state, ContextFace, "Face");
			lua_setfield(state, -2, "Face");
			lua_setreadonly(state, -1, true);
			lua_setfield(state, -2, "__index");
			lua_setreadonly(state, -1, true);
			lua_setmetatable(state, -2);
			binding.Context = lua_ref(state, -1);
			lua_pop(state, 1);
		}

		void Unref(lua_State *state, int &ref) {
			if (ref != LUA_NOREF) lua_unref(state, ref);
			ref = LUA_NOREF;
		}

		// The message a failed protected call left on the stack, popped.
		std::string PopError(lua_State *state) {
			const char *message = ErrorText(state, -1);
			std::string error = message != nullptr ? message : "the controller raised";
			lua_pop(state, 1);
			return error;
		}
	}

	bool LuauRuntime::BindCharacterController(
		ecs::Entity module, std::span<const ecs::Entity> reload, std::string &error
	) {
		MarkWorldSwapUsed();
		Runtime::StackGuard guard(*this);
		if (!guard || State == nullptr) {
			error = "the runtime is not running";
			return false;
		}
		LuauContext &context = ContextOf(State);
		UnbindCharacterController();
		for (const ecs::Entity stale : reload) {
			for (auto *modules : {&context.Modules, &context.ClientModules}) {
				if (const auto found = modules->find(stale.Id); found != modules->end()) {
					lua_unref(State, found->second);
					modules->erase(found);
				}
			}
		}

		GrantHostEntryBudget(State);
		const int top = lua_gettop(State);
		lua_getglobal(State, "require");
		PushInstanceValue(State, module);
		if (lua_pcall(State, 1, 1, 0) != LUA_OK) {
			error = PopError(State);
			lua_settop(State, top);
			return false;
		}
		if (!lua_istable(State, -1)) {
			error = "the CharacterController module must return a table with Step and Animate";
			lua_settop(State, top);
			return false;
		}
		lua_getfield(State, -1, "Step");
		if (lua_isfunction(State, -1)) {
			context.Character.Step = lua_ref(State, -1);
		}
		lua_pop(State, 1);
		lua_getfield(State, -1, "Animate");
		if (lua_isfunction(State, -1)) {
			context.Character.Animate = lua_ref(State, -1);
		}
		lua_settop(State, top);
		if (context.Character.Step == LUA_NOREF) {
			error = "the CharacterController module returned no Step function";
			return false;
		}
		PrepareContext(State, context.Character);
		return true;
	}

	void LuauRuntime::UnbindCharacterController() {
		if (State == nullptr) return;
		LuauContext &context = ContextOf(State);
		Unref(State, context.Character.Step);
		Unref(State, context.Character.Animate);
	}

	bool LuauRuntime::StepCharacter(CharacterStepFrame &frame, std::string &error) {
		MarkWorldSwapUsed();
		Runtime::StackGuard guard(*this);
		if (!guard || State == nullptr) {
			error = "the runtime is not running";
			return false;
		}
		LuauContext &context = ContextOf(State);
		if (context.Character.Step == LUA_NOREF) {
			error = "no character controller is bound";
			return false;
		}
		GrantHostEntryBudget(State);
		FillContext(State, context.Character, frame);
		const int top = lua_gettop(State);
		lua_getref(State, context.Character.Step);
		lua_getref(State, context.Character.Context);
		context.Character.Frame = &frame;
		const int status = lua_pcall(State, 1, 0, 0);
		context.Character.Frame = nullptr;
		if (status != LUA_OK) {
			error = "Step: " + PopError(State);
			lua_settop(State, top);
			return false;
		}
		lua_settop(State, top);
		return true;
	}

	bool LuauRuntime::AnimateCharacter(const CharacterAnimateFrame &frame, std::string &error) {
		if (State == nullptr) return true;
		LuauContext &context = ContextOf(State);
		if (context.Character.Animate == LUA_NOREF) return true;
		MarkWorldSwapUsed();
		Runtime::StackGuard guard(*this);
		if (!guard) return true;
		GrantHostEntryBudget(State);
		const int top = lua_gettop(State);
		lua_getref(State, context.Character.Animate);

		lua_createtable(State, 0, 12);
		const int ctx = lua_gettop(State);
		if (frame.Model != ecs::NULL_ENTITY) {
			PushInstanceValue(State, frame.Model);
			lua_setfield(State, ctx, "Character");
		}
		if (frame.Animator != ecs::NULL_ENTITY) {
			PushInstanceValue(State, frame.Animator);
			lua_setfield(State, ctx, "Animator");
		}
		// The per-character table `Animate` keeps across ticks.
		lua_getref(State, context.Character.Graphs);
		lua_pushnumber(State, static_cast<double>(frame.Humanoid.Id));
		lua_rawget(State, -2);
		if (lua_isnil(State, -1)) {
			lua_pop(State, 1);
			lua_newtable(State);
			lua_pushnumber(State, static_cast<double>(frame.Humanoid.Id));
			lua_pushvalue(State, -2);
			lua_rawset(State, -4);
		}
		lua_setfield(State, ctx, "Graph");
		lua_pop(State, 1);
		PushName(State, frame.State);
		lua_setfield(State, ctx, "State");
		SetNumber(State, ctx, "StateElapsed", frame.StateElapsed);
		if (frame.Frame) {
			*PushCFrame(State) = *frame.Frame;
			lua_setfield(State, ctx, "CFrame");
		}
		SetVector(State, ctx, "Velocity", frame.Velocity);
		if (frame.MoveDirection) SetVector(State, ctx, "MoveDirection", *frame.MoveDirection);
		SetBoolean(State, ctx, "Grounded", frame.Grounded);
		SetBoolean(State, ctx, "Predicting", frame.Predicting);
		SetNumber(State, ctx, "DeltaTime", frame.DeltaTime);
		PushTier(State, frame.Tier);
		lua_setfield(State, ctx, "Tier");

		if (lua_pcall(State, 1, 0, 0) != LUA_OK) {
			error = "Animate: " + PopError(State);
			lua_settop(State, top);
			return false;
		}
		lua_settop(State, top);
		return true;
	}

	void LuauRuntime::ReleaseCharacter(ecs::Entity humanoid) {
		if (State == nullptr) return;
		LuauContext &context = ContextOf(State);
		if (context.Character.Graphs == LUA_NOREF) return;
		lua_getref(State, context.Character.Graphs);
		lua_pushnumber(State, static_cast<double>(humanoid.Id));
		lua_pushnil(State);
		lua_rawset(State, -3);
		lua_pop(State, 1);
	}
}
