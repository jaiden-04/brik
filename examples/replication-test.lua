--!strict
--[[
	Exercises replication end to end:
	- a folder and model hierarchy with attributes
	- signal box levers whose colour and attributes change every second
	- a part that is created and destroyed over and over
	- a three-car train running up and down a 4,000 stud track
	- scenery spread over 6,000 x 6,000 studs, so streaming has work to do

	Run it on a server, then join with players or LibreboxBot.
]]

local RunService = game:GetService("RunService")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local TRACK_LENGTH = 4000
local TRAIN_SPEED = 60
local CAR_LENGTH = 20
local CAR_GAP = 2
local CAR_COUNT = 3
local SCENERY_SPACING = 200
local SCENERY_EXTENT = 3000
local LEVER_COUNT = 10

local LEVER_NORMAL = Color3.new(0.8, 0.1, 0.1)
local LEVER_REVERSED = Color3.new(0.1, 0.1, 0.8)

local function makePart(name: string, size: Vector3, position: Vector3, parent: Instance): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = position
	part.Parent = parent
	return part
end

local function buildScenery()
	local scenery = Instance.new("Folder")
	scenery.Name = "Scenery"
	scenery.Parent = workspace

	local count = 0
	for x = -SCENERY_EXTENT, SCENERY_EXTENT, SCENERY_SPACING do
		for z = -SCENERY_EXTENT, SCENERY_EXTENT, SCENERY_SPACING do
			count += 1
			local tree = makePart(`Tree{count}`, Vector3.new(4, 16, 4), Vector3.new(x, 10, z), scenery)
			tree.Color = Color3.new(0.2, 0.5, 0.2)
		end
	end
	print(`Scenery: {count} parts`)
end

local function buildSignalBox(): { Part }
	local signalBox = Instance.new("Model")
	signalBox.Name = "SignalBox"
	signalBox.Parent = workspace

	local levers = Instance.new("Folder")
	levers.Name = "Levers"
	levers.Parent = signalBox

	makePart("Hut", Vector3.new(30, 12, 12), Vector3.new(0, 8, 40), signalBox)

	local leverParts: { Part } = {}
	for index = 1, LEVER_COUNT do
		local lever = makePart(
			`Lever{index}`,
			Vector3.new(0.6, 4, 0.6),
			Vector3.new(-12 + index * 2.2, 4, 34),
			levers
		)
		lever.Color = LEVER_NORMAL
		lever:SetAttribute("Number", index)
		lever:SetAttribute("Reversed", false)
		table.insert(leverParts, lever)
	end
	return leverParts
end

local function buildTrain(): { Part }
	local train = Instance.new("Model")
	train.Name = "Train"
	train.Parent = workspace

	local cars: { Part } = {}
	for index = 1, CAR_COUNT do
		local car = makePart(`Car{index}`, Vector3.new(8, 10, CAR_LENGTH), Vector3.new(60, 7, 0), train)
		car.Color = if index == 1 then Color3.new(0.1, 0.4, 0.1) else Color3.new(0.5, 0.2, 0.1)
		table.insert(cars, car)
	end
	return cars
end

local function runTrain(cars: { Part })
	local trackStart = -TRACK_LENGTH / 2
	local distance = 0
	local direction = 1

	RunService.Heartbeat:Connect(function(deltaTime: number)
		distance += TRAIN_SPEED * deltaTime * direction
		if distance > TRACK_LENGTH then
			distance = TRACK_LENGTH
			direction = -1
		elseif distance < 0 then
			distance = 0
			direction = 1
		end

		for index, car in cars do
			local offset = (index - 1) * (CAR_LENGTH + CAR_GAP)
			car.Position = Vector3.new(60, 7, trackStart + distance - offset)
		end
	end)
end

local function flipLevers(levers: { Part })
	local step = 0
	while true do
		task.wait(1)
		step += 1
		local lever = levers[(step - 1) % #levers + 1]
		local reversed = not lever:GetAttribute("Reversed")
		lever:SetAttribute("Reversed", reversed)
		lever.Color = if reversed then LEVER_REVERSED else LEVER_NORMAL
	end
end

local function blink()
	local generation = 0
	while true do
		generation += 1
		local blinker = makePart(`Blinker{generation}`, Vector3.new(2, 2, 2), Vector3.new(10, 3, 10), workspace)
		blinker.Color = Color3.new(1, 1, 0)
		task.wait(2)
		blinker:Destroy()
		task.wait(1)
	end
end

local shared = Instance.new("Folder")
shared.Name = "Shared"
shared.Parent = ReplicatedStorage
makePart("Template", Vector3.new(1, 1, 1), Vector3.new(0, 0, 0), shared)

buildScenery()
local levers = buildSignalBox()
runTrain(buildTrain())
task.spawn(flipLevers, levers)
task.spawn(blink)
print("Replication test running")
