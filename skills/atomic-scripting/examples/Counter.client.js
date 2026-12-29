// The client half: waits for what the server made and reports each change.
const RunService = game.GetService('RunService');
const coins = game.GetService('ReplicatedStorage').WaitForChild('Coins', 5);

if (coins !== null) {
  coins.GetPropertyChangedSignal('Value').Connect(() => {
    print(`client: coins ${coins.Value}, replica ${RunService.IsReplica()}`);
  });
}
