# BreakGroup

The pieces are the parts below the group. The links are the enabled `WeldConstraint`s below
it. A weld to a part outside the group is a support. Anchored standing pieces cost the solver
nothing.

| Call or property | Does |
|---|---|
| `BakePieces(part, divisions, foundation?)` | Replaces a box part with a welded grid. At most 64 along an axis and 512 in all, else 0 and no change. Pieces facing `foundation` are welded to it. |
| `BreakPiece(piece)` | Lets one piece go, and whatever it held up. |
| `Break()` | Cuts the whole group loose. Welded pieces fall together. |
| `AutoBreak` | Whether a piece over `BreakImpulse` or `BreakStress` breaks with no script. On by default. |
| `DebrisLifetime` | Seconds a fallen piece stays. 0 keeps it. |
| `MaximumDebris` | Fallen pieces at once, 256 by default. Past it a piece is removed instead. |

A group with no weld to the outside has no supports, so each piece stands by itself.

`PhysicsService:SetDestructionLimits` bounds a whole world. A field left out keeps its value.

| Limit | Default | Host maximum |
|---|---|---|
| `PiecesPerTick` | 256 | 4096 |
| `FallenPieces` | 1024 | 16384 |
| `GroupPieces` | 4096 | 16384 |
| `GroupLinks` | 16384 | 65536 |

A group over `GroupPieces` or `GroupLinks` does not break. Set the limits of a part before
`BakePieces`: every piece gets them.
