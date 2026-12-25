#pragma once

// `InputActionService` in both languages, over `script/src/InputActionService.cpp`.
// The two say the same thing, line for line where the languages allow it.

inline constexpr const char *LUAU_INPUT_DECLARATION =
	R"LUAU(-- What an input action or a control holds.
export type InputValueType = "Boolean" | "Scalar" | "Vector2" | "Vector3" | "Pose"

-- A `CFrame` for a `Pose`, and nil when nobody knows the pose.
export type InputValue = boolean | number | Vector2 | Vector3 | CFrame

export type InputActionTransition = "Started" | "Performed" | "Changed" | "Completed" | "Cancelled"

-- The definitions below are spelt as in an `InputActionMap`'s JSON, and
-- docs/engine/INPUT_ACTIONS.md explains each field. A control is a path such as
-- "keyboard/w", "gamepad/stick/left" or "virtual/Pedals/Left/Force".
export type InputProcessorDefinition = {
	type: string,
	min: number?,
	max: number?,
	x: (number | boolean)?,
	y: (number | boolean)?,
	z: (number | boolean)?,
	power: number?,
	rescale: boolean?,
	points: { { number } }?,
}
export type InputInteractionDefinition = {
	type: string,
	ticks: number?,
	interval: number?,
	count: number?,
}
export type InputBindingDefinition = {
	id: string?,
	scheme: string?,
	control: string?,
	action: string?,
	sequence: { string }?,
	stepTicks: number?,
	positive: string?,
	negative: string?,
	up: string?,
	down: string?,
	left: string?,
	right: string?,
	forward: string?,
	backward: string?,
	opposing: string?,
	normalize: boolean?,
	modifiers: { string }?,
	exact: boolean?,
	whileProcessed: boolean?,
	processors: { InputProcessorDefinition }?,
	interaction: InputInteractionDefinition?,
}
export type InputContextDefinition = {
	name: string,
	priority: number?,
	active: boolean?,
	modal: boolean?,
}
export type InputActionDefinition = {
	name: string,
	type: InputValueType?,
	aggregation: ("Highest" | "Latest" | "Sum")?,
	consume: ("Never" | "Performed" | "Active")?,
	contexts: { string }?,
	aliases: { string }?,
	displayName: string?,
	category: string?,
	rebindable: boolean?,
	toggleable: boolean?,
	bindings: { string | InputBindingDefinition }?,
}
-- How a pad without a player joins: by a button of `action`, up to `players` of them.
export type InputJoinDefinition = { action: string, players: number?, firstPadWaits: boolean? }
-- Where a touch control is, in points of the safe area: its centre is `offset` from the
-- point `anchor` names as a fraction. `area` is where a thumb brings a stick up, as
-- fractions: x, y, width, height.
export type InputTouchPlacement = {
	anchor: { number }?,
	offset: { number }?,
	size: number?,
	area: { number }?,
}
-- One button or stick of the screen. A row changes what it says of the row an earlier
-- map has by its name.
export type InputTouchControlDefinition = InputTouchPlacement & {
	name: string,
	type: ("Button" | "Stick")?,
	action: string?,
	label: string?,
	icon: string?,
	large: InputTouchPlacement?,
	portrait: InputTouchPlacement?,
	hidden: boolean?,
}
export type InputMapDefinition = {
	version: number?,
	name: string?,
	join: InputJoinDefinition?,
	contexts: { InputContextDefinition }?,
	actions: { InputActionDefinition }?,
	touch: { InputTouchControlDefinition }?,
}

export type InputActionInfo = {
	Name: string,
	Type: InputValueType,
	DisplayName: string,
	Category: string,
	Contexts: { string },
	Rebindable: boolean,
	Toggleable: boolean,
}
export type InputActionState = {
	Type: InputValueType,
	Phase: "Waiting" | "Started" | "Performed",
	Value: InputValue?,
	-- How often it turned on and off this tick.
	Performed: number,
	Completed: number,
	-- The control and the binding behind the value, empty without one.
	Control: string,
	Binding: string,
	-- A `Pose` only.
	PositionValid: boolean?,
	OrientationValid: boolean?,
}
export type InputBindingInfo = {
	Id: string,
	Scheme: string,
	Controls: { string },
	-- What each control is for: "up", "down", "left" and "right", say.
	Parts: { string },
	Modifiers: { string },
	-- What a prompt shows, such as "Left Shift + E".
	Display: string,
	-- Whether the player changed it.
	Changed: boolean,
}
export type InputActiveContext = { Name: string, Priority: number, Owner: string, Token: number? }
export type InputDevice = {
	-- This connection of the device. A pad plugged in again has another.
	Id: number,
	Kind: "Keyboard" | "Mouse" | "Touch" | "Gamepad" | "Joystick" | "Pen" | "Virtual",
	Name: string,
	-- The same for every pad of one model, such as "045e:0b13", and empty for what is
	-- no pad. Bindings and settings can be kept for it.
	Model: string,
	Player: number?,
	Buttons: number,
	Axes: number,
	Hats: number,
	-- Whether it has motors, and motors in its triggers.
	Rumble: boolean,
	TriggerRumble: boolean,
	Battery: number?,
}
export type InputBindingConflict = {
	Control: string,
	Action: string,
	Binding: string,
	OtherAction: string,
	OtherBinding: string,
	-- Whether one press would do both.
	Hard: boolean,
}
export type InputRebind = {
	State: "None" | "Capturing" | "Conflicted" | "Committed" | "Cancelled" | "TimedOut",
	Action: string,
	Binding: string,
	Part: number,
	Control: string,
	Modifiers: { string },
	-- The model of pad it is kept for, empty for every device.
	Model: string,
	Conflicts: { { Control: string, Action: string, Binding: string } },
}
export type InputAccessibility = {
	Toggles: { string }?,
	SwapSticks: boolean?,
	StickDeadzone: number?,
	StickSensitivity: number?,
	MouseSensitivity: number?,
	InvertStickY: boolean?,
	InvertMouseY: boolean?,
	HoldScale: number?,
	RepeatScale: number?,
	StickyModifiers: boolean?,
	ChordSeconds: number?,
	RumbleStrength: number?,
	TouchScale: number?,
	TouchOpacity: number?,
	TouchMirrored: boolean?,
}
-- A touch control as it is now, for whoever draws it. Lengths are in points.
export type InputTouchControl = {
	Name: string,
	Type: "Button" | "Stick",
	Action: string,
	Label: string,
	Icon: string,
	-- Its centre on the screen. A floating stick's is under the thumb while it is held.
	Position: Vector2,
	Size: number,
	-- Whether a finger can use it: its action is live and nobody hides it.
	Shown: boolean,
	Floating: boolean,
	Held: boolean,
	-- How far a stick is pushed, up positive.
	Value: Vector2,
	Opacity: number,
}
-- How hard each motor runs, from 0 to 1, and for how long, up to 5 seconds.
export type InputRumble = {
	Low: number?,
	High: number?,
	LeftTrigger: number?,
	RightTrigger: number?,
	Seconds: number,
	Player: number?,
	-- Which pad, instead of the one the player used last.
	Device: number?,
}

declare extern type InputActionSignal with
	function Connect(self, handler: (action: string, value: any, player: number) -> ()): RBXScriptConnection
	function Once(self, handler: (action: string, value: any, player: number) -> ()): RBXScriptConnection
end
declare extern type InputValueSignal with
	function Connect(self, handler: (value: any, player: number) -> ()): RBXScriptConnection
	function Once(self, handler: (value: any, player: number) -> ()): RBXScriptConnection
end
declare extern type InputDeviceSignal with
	function Connect(self, handler: (device: InputDevice, player: number?) -> ()): RBXScriptConnection
	function Once(self, handler: (device: InputDevice, player: number?) -> ()): RBXScriptConnection
end
declare extern type InputBindingsSignal with
	function Connect(self, handler: () -> ()): RBXScriptConnection
	function Once(self, handler: () -> ()): RBXScriptConnection
end
declare extern type InputRebindSignal with
	function Connect(self, handler: (rebind: InputRebind, player: number) -> ()): RBXScriptConnection
	function Once(self, handler: (rebind: InputRebind, player: number) -> ()): RBXScriptConnection
end

)LUAU"
	R"LUAU(-- A client's named, typed actions. Client scripts only.
--
-- `player` is a local player, counted from 1, and the first when it is left out.
-- A changed map, binding or context counts from the next tick.
declare extern type InputActionServiceType with
	-- The value now: a boolean, a number, a `Vector2`, a `Vector3`, or a `CFrame`,
	-- by the action's type. In a render step this is the newest input, and
	-- everywhere else the tick's sample.
	function GetActionValue(self, action: string, player: number?): any
	function GetActionState(self, action: string, player: number?): InputActionState
	-- Whether it is on.
	function IsActionActive(self, action: string, player: number?): boolean

	-- One action's transitions, with the value and the player.
	function GetActionSignal(self, action: string, transition: InputActionTransition): InputValueSignal
	-- Every action's transitions, with its name first.
	read ActionStarted: InputActionSignal
	read ActionPerformed: InputActionSignal
	read ActionChanged: InputActionSignal
	read ActionCompleted: InputActionSignal
	read ActionCancelled: InputActionSignal

	-- What a script makes lasts as long as the scripts do, and lies over the
	-- project's own maps. An action or context of a name that exists replaces it.
	function GetActions(self): { InputActionInfo }
	function AddMap(self, map: InputMapDefinition): ()
	function CreateAction(self, action: InputActionDefinition): ()
	-- False when no script made it: a project's own action cannot be removed.
	function RemoveAction(self, action: string): boolean
	function CreateContext(self, context: InputContextDefinition): ()
	function RemoveContext(self, context: string): boolean
	-- Adds one more way to ask for an action, and returns the binding's id.
	function AddBinding(self, action: string, binding: string | InputBindingDefinition): string
	function RemoveBinding(self, action: string, binding: string): boolean

	-- Makes a context live until its token is popped, or until `owner` is
	-- destroyed.
	function PushContext(
		self,
		context: string,
		options: { Priority: number?, Player: number? }?,
		owner: Instance?
	): number
	function PopContext(self, token: number): boolean
	-- Turns a context on or off without a token.
	function EnableContext(self, context: string, enabled: boolean, player: number?): ()
	-- Highest first.
	function GetActiveContexts(self, player: number?): { InputActiveContext }

	function GetLocalPlayers(self): { number }
	-- Up to 8. A device drives the new player once it is assigned.
	function AddLocalPlayer(self): number
	function RemoveLocalPlayer(self, player: number): ()
	function GetDevices(self): { InputDevice }
	-- Nil gives it to nobody.
	function AssignDevice(self, device: number, player: number?): boolean
	read DeviceAssigned: InputDeviceSignal
	read DeviceUnassigned: InputDeviceSignal
	-- Something was pressed on a device that nobody has.
	read DeviceActivated: InputDeviceSignal

	-- An action's bindings as the player has them on the pad they used last, on a
	-- `model` of pad, or on every other one when that is "".
	function GetBindings(self, action: string, player: number?, model: string?): { InputBindingInfo }
	-- What to show for an action: for "KeyboardMouse", "Gamepad" or "Touch", or
	-- for whatever the player used last. Nil when nothing is bound there.
	function GetBindingDisplay(self, action: string, scheme: string?, player: number?): string?
	-- A binding or the map changed, so prompts are out of date.
	read BindingsChanged: InputBindingsSignal

	-- The player's own bindings, which stay on their machine. Empty controls
	-- unbind. With a `Model` it is kept for that model of pad, over the one for every
	-- device.
	function SetBinding(
		self,
		action: string,
		binding: string,
		changed: { Controls: { string }?, Modifiers: { string }?, Player: number?, Model: string? }
	): ()
	-- One binding, one action's, or all of them, back to the game's. With a `model`
	-- only what is kept for it, and with "" only what is kept for every device.
	function ResetBindings(self, action: string?, binding: string?, player: number?, model: string?): ()
	function GetConflicts(self, action: string?, player: number?): { InputBindingConflict }

	-- Waits for the player to press what they want. Their actions are quiet until
	-- it ends, and the press performs nothing. `Timeout` is in seconds.
	function BeginRebind(
		self,
		action: string,
		options: {
			Binding: string?,
			Part: (string | number)?,
			Timeout: number?,
			Devices: { string }?,
			EscapeCancels: boolean?,
			Player: number?,
			-- Kept for this model of pad, which alone may then answer.
			Model: string?,
		}?
	): ()
	function GetRebind(self, player: number?): InputRebind
	-- Answers a `Conflicted` rebind.
	function ResolveRebind(self, policy: "Replace" | "Swap" | "KeepBoth" | "Cancel", player: number?): boolean
	function CancelRebind(self, player: number?): boolean
	read RebindChanged: InputRebindSignal

	-- The settings for every device, or as they count on one model of pad.
	function GetAccessibility(self, player: number?, model: string?): InputAccessibility
	-- Changes what it names and leaves the rest. A `Player` field picks the player.
	-- With a `Model`, what is kept for that model of pad: `SwapSticks`, `InvertStickY`,
	-- `StickDeadzone`, `StickSensitivity` and `RumbleStrength`. `Reset` names the ones
	-- that go back to the setting for every pad.
	function SetAccessibility(
		self,
		changed: InputAccessibility & { Player: number?, Model: string?, Reset: { string }? }
	): ()

	-- Runs the motors of the pad the player used last, and returns a token. Nil when
	-- that has none, or was no pad. Effects that overlap do not add up: each motor runs
	-- as hard as the strongest asks. `RumbleStrength` is the player's own setting.
	function PlayRumble(self, effect: InputRumble): number?
	-- One effect, or all of the player's.
	function StopRumble(self, token: number?, player: number?): ()

	-- The input map's buttons and sticks for a touch screen. The default player scripts
	-- draw them and bring them up; a game with an interface of its own does both itself.
	function GetTouchControls(self): { InputTouchControl }
	-- Changes what it names. `FixedSticks` keeps every stick in its place, and `Hidden`
	-- names the controls that are not there for now.
	function SetTouchControls(
		self,
		changed: { Enabled: boolean?, FixedSticks: boolean?, Hidden: { string }? }
	): ()
	-- Whether a finger is a touch control's, so that a camera leaves it alone.
	function IsTouchControl(self, input: InputObject): boolean

	-- On-screen controls. Each field is the control
	-- "virtual/<definition>/<instance>/<field>".
	function OpenControls(
		self,
		definition: string,
		instance: string,
		fields: { [string]: InputValueType },
		options: { Player: number? }?
	): number
	-- Nil loses a `Pose`.
	function SetControl(self, controls: number, field: string, value: InputValue?): ()
	-- Lets go of everything they hold.
	function ReleaseControls(self, controls: number): ()
	function CloseControls(self, controls: number): ()
end

declare InputActionService: InputActionServiceType

)LUAU";

inline constexpr const char *TS_INPUT_DECLARATION =
	R"TS(
// What an input action or a control holds.
declare type InputValueType = "Boolean" | "Scalar" | "Vector2" | "Vector3" | "Pose";

// A `CFrame` for a `Pose`, and null when nobody knows the pose.
declare type InputValue = boolean | number | Vector2 | Vector3 | CFrame;

declare type InputActionTransition = "Started" | "Performed" | "Changed" | "Completed" | "Cancelled";

// The definitions below are spelt as in an `InputActionMap`'s JSON, and
// docs/engine/INPUT_ACTIONS.md explains each field. A control is a path such as
// "keyboard/w", "gamepad/stick/left" or "virtual/Pedals/Left/Force".
declare interface InputProcessorDefinition {
	type: string;
	min?: number;
	max?: number;
	x?: number | boolean;
	y?: number | boolean;
	z?: number | boolean;
	power?: number;
	rescale?: boolean;
	points?: [number, number][];
}
declare interface InputInteractionDefinition {
	type: string;
	ticks?: number;
	interval?: number;
	count?: number;
}
declare interface InputBindingDefinition {
	id?: string;
	scheme?: string;
	control?: string;
	action?: string;
	sequence?: string[];
	stepTicks?: number;
	positive?: string;
	negative?: string;
	up?: string;
	down?: string;
	left?: string;
	right?: string;
	forward?: string;
	backward?: string;
	opposing?: string;
	normalize?: boolean;
	modifiers?: string[];
	exact?: boolean;
	whileProcessed?: boolean;
	processors?: InputProcessorDefinition[];
	interaction?: InputInteractionDefinition;
}
declare interface InputContextDefinition {
	name: string;
	priority?: number;
	active?: boolean;
	modal?: boolean;
}
declare interface InputActionDefinition {
	name: string;
	type?: InputValueType;
	aggregation?: "Highest" | "Latest" | "Sum";
	consume?: "Never" | "Performed" | "Active";
	contexts?: string[];
	aliases?: string[];
	displayName?: string;
	category?: string;
	rebindable?: boolean;
	toggleable?: boolean;
	bindings?: (string | InputBindingDefinition)[];
}
// How a pad without a player joins: by a button of `action`, up to `players` of them.
declare interface InputJoinDefinition {
	action: string;
	players?: number;
	firstPadWaits?: boolean;
}
// Where a touch control is, in points of the safe area: its centre is `offset` from the
// point `anchor` names as a fraction. `area` is where a thumb brings a stick up, as
// fractions: x, y, width, height.
declare interface InputTouchPlacement {
	anchor?: [number, number];
	offset?: [number, number];
	size?: number;
	area?: [number, number, number, number];
}
// One button or stick of the screen. A row changes what it says of the row an earlier
// map has by its name.
declare interface InputTouchControlDefinition extends InputTouchPlacement {
	name: string;
	type?: "Button" | "Stick";
	action?: string;
	label?: string;
	icon?: string;
	large?: InputTouchPlacement;
	portrait?: InputTouchPlacement;
	hidden?: boolean;
}
declare interface InputMapDefinition {
	version?: number;
	name?: string;
	join?: InputJoinDefinition;
	contexts?: InputContextDefinition[];
	actions?: InputActionDefinition[];
	touch?: InputTouchControlDefinition[];
}

declare interface InputActionInfo {
	Name: string;
	Type: InputValueType;
	DisplayName: string;
	Category: string;
	Contexts: string[];
	Rebindable: boolean;
	Toggleable: boolean;
}
declare interface InputActionState {
	Type: InputValueType;
	Phase: "Waiting" | "Started" | "Performed";
	Value: InputValue | null;
	// How often it turned on and off this tick.
	Performed: number;
	Completed: number;
	// The control and the binding behind the value, empty without one.
	Control: string;
	Binding: string;
	// A `Pose` only.
	PositionValid?: boolean;
	OrientationValid?: boolean;
}
declare interface InputBindingInfo {
	Id: string;
	Scheme: string;
	Controls: string[];
	// What each control is for: "up", "down", "left" and "right", say.
	Parts: string[];
	Modifiers: string[];
	// What a prompt shows, such as "Left Shift + E".
	Display: string;
	// Whether the player changed it.
	Changed: boolean;
}
declare interface InputActiveContext {
	Name: string;
	Priority: number;
	Owner: string;
	Token?: number;
}
declare interface InputDevice {
	// This connection of the device. A pad plugged in again has another.
	Id: number;
	Kind: "Keyboard" | "Mouse" | "Touch" | "Gamepad" | "Joystick" | "Pen" | "Virtual";
	Name: string;
	// The same for every pad of one model, such as "045e:0b13", and empty for what is
	// no pad. Bindings and settings can be kept for it.
	Model: string;
	Player: number | null;
	Buttons: number;
	Axes: number;
	Hats: number;
	// Whether it has motors, and motors in its triggers.
	Rumble: boolean;
	TriggerRumble: boolean;
	Battery?: number;
}
declare interface InputBindingConflict {
	Control: string;
	Action: string;
	Binding: string;
	OtherAction: string;
	OtherBinding: string;
	// Whether one press would do both.
	Hard: boolean;
}
declare interface InputRebind {
	State: "None" | "Capturing" | "Conflicted" | "Committed" | "Cancelled" | "TimedOut";
	Action: string;
	Binding: string;
	Part: number;
	Control: string;
	Modifiers: string[];
	// The model of pad it is kept for, empty for every device.
	Model: string;
	Conflicts: { Control: string; Action: string; Binding: string }[];
}
declare interface InputAccessibility {
	Toggles?: string[];
	SwapSticks?: boolean;
	StickDeadzone?: number;
	StickSensitivity?: number;
	MouseSensitivity?: number;
	InvertStickY?: boolean;
	InvertMouseY?: boolean;
	HoldScale?: number;
	RepeatScale?: number;
	StickyModifiers?: boolean;
	ChordSeconds?: number;
	RumbleStrength?: number;
	TouchScale?: number;
	TouchOpacity?: number;
	TouchMirrored?: boolean;
}
// A touch control as it is now, for whoever draws it. Lengths are in points.
declare interface InputTouchControl {
	Name: string;
	Type: "Button" | "Stick";
	Action: string;
	Label: string;
	Icon: string;
	// Its centre on the screen. A floating stick's is under the thumb while it is held.
	Position: Vector2;
	Size: number;
	// Whether a finger can use it: its action is live and nobody hides it.
	Shown: boolean;
	Floating: boolean;
	Held: boolean;
	// How far a stick is pushed, up positive.
	Value: Vector2;
	Opacity: number;
}
// How hard each motor runs, from 0 to 1, and for how long, up to 5 seconds.
declare interface InputRumble {
	Low?: number;
	High?: number;
	LeftTrigger?: number;
	RightTrigger?: number;
	Seconds: number;
	Player?: number;
	// Which pad, instead of the one the player used last.
	Device?: number;
}

declare interface InputActionSignal {
	Connect(handler: (action: string, value: any, player: number) => void): RBXScriptConnection;
	Once(handler: (action: string, value: any, player: number) => void): RBXScriptConnection;
}
declare interface InputValueSignal {
	Connect(handler: (value: any, player: number) => void): RBXScriptConnection;
	Once(handler: (value: any, player: number) => void): RBXScriptConnection;
}
declare interface InputDeviceSignal {
	Connect(handler: (device: InputDevice, player: number | null) => void): RBXScriptConnection;
	Once(handler: (device: InputDevice, player: number | null) => void): RBXScriptConnection;
}
declare interface InputBindingsSignal {
	Connect(handler: () => void): RBXScriptConnection;
	Once(handler: () => void): RBXScriptConnection;
}
declare interface InputRebindSignal {
	Connect(handler: (rebind: InputRebind, player: number) => void): RBXScriptConnection;
	Once(handler: (rebind: InputRebind, player: number) => void): RBXScriptConnection;
}
)TS"
	R"TS(
// A client's named, typed actions. Client scripts only.
//
// `player` is a local player, counted from 1, and the first when it is left out.
// A changed map, binding or context counts from the next tick.
declare interface InputActionService {
	// The value now: a boolean, a number, a `Vector2`, a `Vector3`, or a `CFrame`,
	// by the action's type. In a render step this is the newest input, and
	// everywhere else the tick's sample.
	GetActionValue(action: string, player?: number): any;
	GetActionState(action: string, player?: number): InputActionState;
	// Whether it is on.
	IsActionActive(action: string, player?: number): boolean;

	// One action's transitions, with the value and the player.
	GetActionSignal(action: string, transition: InputActionTransition): InputValueSignal;
	// Every action's transitions, with its name first.
	readonly ActionStarted: InputActionSignal;
	readonly ActionPerformed: InputActionSignal;
	readonly ActionChanged: InputActionSignal;
	readonly ActionCompleted: InputActionSignal;
	readonly ActionCancelled: InputActionSignal;

	// What a script makes lasts as long as the scripts do, and lies over the
	// project's own maps. An action or context of a name that exists replaces it.
	GetActions(): InputActionInfo[];
	AddMap(map: InputMapDefinition): void;
	CreateAction(action: InputActionDefinition): void;
	// False when no script made it: a project's own action cannot be removed.
	RemoveAction(action: string): boolean;
	CreateContext(context: InputContextDefinition): void;
	RemoveContext(context: string): boolean;
	// Adds one more way to ask for an action, and returns the binding's id.
	AddBinding(action: string, binding: string | InputBindingDefinition): string;
	RemoveBinding(action: string, binding: string): boolean;

	// Makes a context live until its token is popped, or until `owner` is
	// destroyed.
	PushContext(context: string, options?: { Priority?: number; Player?: number }, owner?: Instance): number;
	PopContext(token: number): boolean;
	// Turns a context on or off without a token.
	EnableContext(context: string, enabled: boolean, player?: number): void;
	// Highest first.
	GetActiveContexts(player?: number): InputActiveContext[];

	GetLocalPlayers(): number[];
	// Up to 8. A device drives the new player once it is assigned.
	AddLocalPlayer(): number;
	RemoveLocalPlayer(player: number): void;
	GetDevices(): InputDevice[];
	// Null gives it to nobody.
	AssignDevice(device: number, player?: number | null): boolean;
	readonly DeviceAssigned: InputDeviceSignal;
	readonly DeviceUnassigned: InputDeviceSignal;
	// Something was pressed on a device that nobody has.
	readonly DeviceActivated: InputDeviceSignal;

	// An action's bindings as the player has them on the pad they used last, on a
	// `model` of pad, or on every other one when that is "".
	GetBindings(action: string, player?: number | null, model?: string): InputBindingInfo[];
	// What to show for an action: for "KeyboardMouse", "Gamepad" or "Touch", or
	// for whatever the player used last. Null when nothing is bound there.
	GetBindingDisplay(action: string, scheme?: string | null, player?: number): string | null;
	// A binding or the map changed, so prompts are out of date.
	readonly BindingsChanged: InputBindingsSignal;

	// The player's own bindings, which stay on their machine. Empty controls
	// unbind. With a `Model` it is kept for that model of pad, over the one for every
	// device.
	SetBinding(
		action: string,
		binding: string,
		changed: { Controls?: string[]; Modifiers?: string[]; Player?: number; Model?: string }
	): void;
	// One binding, one action's, or all of them, back to the game's. With a `model`
	// only what is kept for it, and with "" only what is kept for every device.
	ResetBindings(
		action?: string | null,
		binding?: string | null,
		player?: number | null,
		model?: string
	): void;
	GetConflicts(action?: string | null, player?: number): InputBindingConflict[];

	// Waits for the player to press what they want. Their actions are quiet until
	// it ends, and the press performs nothing. `Timeout` is in seconds.
	BeginRebind(
		action: string,
		options?: {
			Binding?: string;
			Part?: string | number;
			Timeout?: number;
			Devices?: string[];
			EscapeCancels?: boolean;
			Player?: number;
			// Kept for this model of pad, which alone may then answer.
			Model?: string;
		}
	): void;
	GetRebind(player?: number): InputRebind;
	// Answers a `Conflicted` rebind.
	ResolveRebind(policy: "Replace" | "Swap" | "KeepBoth" | "Cancel", player?: number): boolean;
	CancelRebind(player?: number): boolean;
	readonly RebindChanged: InputRebindSignal;

	// The settings for every device, or as they count on one model of pad.
	GetAccessibility(player?: number | null, model?: string): InputAccessibility;
	// Changes what it names and leaves the rest. A `Player` field picks the player.
	// With a `Model`, what is kept for that model of pad: `SwapSticks`, `InvertStickY`,
	// `StickDeadzone`, `StickSensitivity` and `RumbleStrength`. `Reset` names the ones
	// that go back to the setting for every pad.
	SetAccessibility(
		changed: InputAccessibility & { Player?: number; Model?: string; Reset?: string[] }
	): void;

	// Runs the motors of the pad the player used last, and returns a token. Null when
	// that has none, or was no pad. Effects that overlap do not add up: each motor runs
	// as hard as the strongest asks. `RumbleStrength` is the player's own setting.
	PlayRumble(effect: InputRumble): number | null;
	// One effect, or all of the player's.
	StopRumble(token?: number | null, player?: number): void;

	// The input map's buttons and sticks for a touch screen. The default player scripts
	// draw them and bring them up; a game with an interface of its own does both itself.
	GetTouchControls(): InputTouchControl[];
	// Changes what it names. `FixedSticks` keeps every stick in its place, and `Hidden`
	// names the controls that are not there for now.
	SetTouchControls(changed: { Enabled?: boolean; FixedSticks?: boolean; Hidden?: string[] }): void;
	// Whether a finger is a touch control's, so that a camera leaves it alone.
	IsTouchControl(input: InputObject): boolean;

	// On-screen controls. Each field is the control
	// "virtual/<definition>/<instance>/<field>".
	OpenControls(
		definition: string,
		instance: string,
		fields: Record<string, InputValueType>,
		options?: { Player?: number }
	): number;
	// Null loses a `Pose`.
	SetControl(controls: number, field: string, value: InputValue | null): void;
	// Lets go of everything they hold.
	ReleaseControls(controls: number): void;
	CloseControls(controls: number): void;
}

declare const InputActionService: InputActionService;

)TS";
