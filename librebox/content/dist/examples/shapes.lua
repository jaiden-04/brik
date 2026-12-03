--!strict
-- Drops one of each part shape onto the baseplate, then reports where they rest.

local SHAPES: { string } = { "Block", "Ball", "Cylinder", "Wedge" }
local COLORS: { Color3 } = {
	Color3.new(0.9, 0.3, 0.3),
	Color3.new(0.3, 0.8, 0.4),
	Color3.new(0.3, 0.5, 0.9),
	Color3.new(0.95, 0.8, 0.3),
}

-- Anchored examples to look at
for index = 1, #SHAPES do
	local part = Instance.new("Part")
	part.Name = `Static{SHAPES[index]}`
	part.Shape = SHAPES[index]
	part.Anchored = true
	part.Size = Vector3.new(4, 4, 4)
	part.Color = COLORS[index]
	part.Position = Vector3.new((index - 2.5) * 8, 2.5, -12)
	part.Parent = workspace
end

-- Falling ones that use the physics shapes
local dropped: { Part } = {}
for index = 1, #SHAPES do
	local part = Instance.new("Part")
	part.Name = `Dropped{SHAPES[index]}`
	part.Shape = SHAPES[index]
	part.Size = Vector3.new(4, 4, 4)
	part.Color = COLORS[index]
	part.Position = Vector3.new((index - 2.5) * 8, 20, 0)
	part.Parent = workspace
	table.insert(dropped, part)
end

task.wait(4)
for _, part in dropped do
	local position = part.Position
	print(`{part.Name} rests at y = {math.floor(position.Y * 100 + 0.5) / 100}`)
end
