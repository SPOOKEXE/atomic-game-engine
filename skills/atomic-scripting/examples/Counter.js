// The server half in JavaScript: the same API, with `.Connect` closures,
// `await task.wait` and `null` for a miss.
const RunService = game.GetService('RunService');

const coins = Instance.new('IntValue');
coins.Name = 'Coins';
coins.Value = 0;
coins.Parent = game.GetService('ReplicatedStorage');

let beats = 0;
const connection = RunService.Heartbeat.Connect((delta) => {
  beats += 1;
  if (beats % 10 === 0) coins.Value += 1;
  if (beats === 30) {
    connection.Disconnect();
    print(`server: ${coins.Value} coins after ${beats} beats`);
  }
});

const hit = math.raycast.sphere(Vector3.zero, Vector3.zAxis, Vector3.new(0, 0, 10), 2);
print(`server: ray hits at ${hit === null ? 'nothing' : hit[0]}`);
