--!native
--!strict
--!optimize 2
-- Chance that is the same on every machine: whole numbers in, a share from 0 to just under 1 out.

local bxor, rshift = bit32.bxor, bit32.rshift

local function times(a: number, b: number): number
	return (a % 65536 * b + (rshift(a, 16) * b) % 65536 * 65536) % 4294967296
end

local function Chance(seed: number, index: number, salt: number): number
	local h = bxor(seed % 4294967296, times(index % 4294967296, 0x9E3779B1))
	h = bxor(h, times(salt, 0x85EBCA77))
	h = times(bxor(h, rshift(h, 15)), 0x2C1B3C6D)
	h = times(bxor(h, rshift(h, 12)), 0x297A2D39)
	return bxor(h, rshift(h, 15)) / 4294967296
end

return Chance
