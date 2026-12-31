-- The book beside the reliquary: what this hero found, as a tree. Weapons > Daggers > Rusty Dagger + Copper Ore, and
-- below it, further in, every recipe that takes the same things and one or two more.
local E = Everember
local recipes, open = {}, {}
local ROWS, HEIGHT = 22, 22

local b = CreateFrame("Frame", "EveremberBook", E.frame)
b:SetSize(370, 1000 * E.scale - 70)
b:SetPoint("TOPLEFT", E.frame, "TOPRIGHT", -4, -48)
b:EnableMouse(true)
b:SetBackdrop({ bgFile = "Interface\\DialogFrame\\UI-DialogBox-Background-Dark", edgeFile = "Interface\\DialogFrame\\UI-DialogBox-Gold-Border",
  tile = true, tileSize = 32, edgeSize = 24, insets = { left = 6, right = 6, top = 6, bottom = 6 } })
b:SetBackdropColor(0.45, 0.3, 0.2, 1)
b:Hide()

local head = E.Text(b, 18)
head:SetPoint("TOP", 0, -16)
head:SetText("Book of Embers")
local none = E.Text(b, 14, 0.9, 0.8, 0.65)
none:SetPoint("CENTER")
none:SetWidth(280)

local search = CreateFrame("EditBox", "EveremberSearch", b, "InputBoxTemplate")
search:SetSize(300, 20)
search:SetPoint("TOP", 4, -42)
search:SetAutoFocus(false)
search:SetScript("OnEscapePressed", function(self) self:SetText("") self:ClearFocus() end)
local hint = search:CreateFontString(nil, "ARTWORK", "GameFontDisableSmall")
hint:SetPoint("LEFT", 2, 0)
hint:SetText("Search a result or an ingredient")

local scroll = CreateFrame("ScrollFrame", "EveremberBookScroll", b, "FauxScrollFrameTemplate")
scroll:SetPoint("TOPLEFT", 14, -68)
scroll:SetPoint("BOTTOMRIGHT", -36, 16)

local function Split(text)
  local t = {}
  for part in (text .. " + "):gmatch("(.-) %+ ") do t[#t + 1] = part end
  return t
end

-- whether every thing of a is also in b, and b has more
local function Within(a, c)
  if #a >= #c then return false end
  local left = {}
  for _, x in ipairs(c) do left[x] = (left[x] or 0) + 1 end
  for _, x in ipairs(a) do
    if (left[x] or 0) == 0 then return false end
    left[x] = left[x] - 1
  end
  return true
end

local lines = {}
-- a list of recipes as branches: the shorter first, each below the longest one it grew out of; and below a find
-- whatever it went into itself
local function Hang(list, depth, above, grown)
  table.sort(list, function(x, y) if #x.parts ~= #y.parts then return #x.parts < #y.parts end return x.text < y.text end)
  local children, roots = {}, {}
  for i, r in ipairs(list) do
    local parent
    for k = i - 1, 1, -1 do if Within(list[k].parts, r.parts) then parent = list[k] break end end
    if parent then children[parent] = children[parent] or {} tinsert(children[parent], r) else roots[#roots + 1] = r end
  end
  local function Add(r, d, parent)
    lines[#lines + 1] = { depth = math.min(d, 9), recipe = r, parent = parent }
    for _, c in ipairs(children[r] or {}) do Add(c, d + 1, r) end
    if grown[r] then Hang(grown[r], d + 1, r, grown) end
  end
  for _, r in ipairs(roots) do Add(r, depth, above) end
end

local function Build()
  wipe(lines)
  local want = search:GetText():lower()
  local tree, tops, hit, made, grown = {}, {}, {}, {}, {}
  for _, r in pairs(recipes) do
    if want == "" or r.name:lower():find(want, 1, true) or r.text:lower():find(want, 1, true) then hit[r] = true end
    if not made[r.entry] or r.key < made[r.entry].key then made[r.entry] = r end
  end
  -- what a find went into again hangs below that find
  for r in pairs(hit) do
    r.from = nil
    for id in r.key:gmatch("%d+") do
      local from = made[tonumber(id)]
      if from and from ~= r and hit[from] then
        r.from = from
        grown[from] = grown[from] or {}
        tinsert(grown[from], r)
        break
      end
    end
  end
  for r in pairs(hit) do
    if not r.from then
      if not tree[r.branch] then tree[r.branch] = {} tops[#tops + 1] = r.branch end
      tree[r.branch][r.twig] = tree[r.branch][r.twig] or {}
      tinsert(tree[r.branch][r.twig], r)
    end
  end
  table.sort(tops)
  for _, top in ipairs(tops) do
    local twigs, n = {}, 0
    for name, list in pairs(tree[top]) do twigs[#twigs + 1] = name n = n + #list end
    table.sort(twigs)
    local shut = open[top] == false and want == ""
    lines[#lines + 1] = { depth = 0, label = top .. " |cffb09a78(" .. n .. ")|r", key = top, shut = shut }
    if not shut then
      for _, twig in ipairs(twigs) do
        local list, key = tree[top][twig], top .. "/" .. twig
        local closed = open[key] == false and want == ""
        lines[#lines + 1] = { depth = 1, label = twig .. " |cffb09a78(" .. #list .. ")|r", key = key, shut = closed }
        if not closed then
          Hang(list, 2, nil, grown)
        end
      end
    end
  end
end

-- what a grown recipe has that the one above it has not
local function More(r, parent)
  local left, out = {}, {}
  if r.from == parent then left[parent.name] = 1 else
  for _, x in ipairs(parent.parts) do left[x] = (left[x] or 0) + 1 end
  end
  for _, x in ipairs(r.parts) do
    if (left[x] or 0) > 0 then left[x] = left[x] - 1 else out[#out + 1] = x end
  end
  return "+ " .. table.concat(out, " + ")
end

local rows = {}
local function Draw()
  local from = FauxScrollFrame_GetOffset(scroll)
  FauxScrollFrame_Update(scroll, #lines, ROWS, HEIGHT)
  for i, row in ipairs(rows) do
    local l = lines[from + i]
    row.line = l
    if l then
      local x = 4 + l.depth * 14
      row.icon:ClearAllPoints()
      row.icon:SetPoint("LEFT", x, 0)
      if l.recipe then
        local r = l.recipe
        local _, _, _, hex = GetItemQualityColor(r.quality)
        row.icon:SetTexture(GetItemIcon(r.entry) or "Interface\\Icons\\INV_Misc_QuestionMark")
        row.text:SetText(hex .. r.name .. "|r |cffd8c39a" .. (l.parent and More(r, l.parent) or r.text) .. "|r")
      else
        row.icon:SetTexture(l.shut and "Interface\\Buttons\\UI-PlusButton-Up" or "Interface\\Buttons\\UI-MinusButton-Up")
        row.text:SetText("|cffffdf8e" .. l.label .. "|r")
      end
      row.text:SetWidth(row:GetWidth() - x - 24)
      row:Show()
    else
      row:Hide()
    end
  end
  none:SetText(next(recipes) == nil and "Still empty.\n\nLay two to four things into the fire. With the gentle flame, whatever comes of them is written down here."
    or #lines == 0 and "Nothing in the book sounds like that." or "")
end
local function Fresh() Build() Draw() end
scroll:SetScript("OnVerticalScroll", function(self, offset) FauxScrollFrame_OnVerticalScroll(self, offset, HEIGHT, Draw) end)
search:SetScript("OnTextChanged", function(self) if self:GetText() == "" then hint:Show() else hint:Hide() end Fresh() end)

for i = 1, ROWS do
  local row = CreateFrame("Button", nil, b)
  row:SetSize(316, HEIGHT)
  row:SetPoint("TOPLEFT", 14, -68 - (i - 1) * HEIGHT)
  row.icon = row:CreateTexture(nil, "ARTWORK")
  row.icon:SetSize(18, 18)
  row.text = row:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall")
  row.text:SetPoint("LEFT", row.icon, "RIGHT", 4, 0)
  row.text:SetJustifyH("LEFT")
  row.text:SetHeight(HEIGHT)
  row:SetHighlightTexture("Interface\\QuestFrame\\UI-QuestTitleHighlight", "ADD")
  row:SetScript("OnClick", function(self)
    local l = self.line
    if not l then return end
    if l.recipe then
      if IsShiftKeyDown() then
        local _, link = GetItemInfo(l.recipe.entry)
        if link then ChatEdit_InsertLink(link) end
      else
        E.Ask("LAY " .. l.recipe.key)
      end
    else
      open[l.key] = l.shut and true or false
      Fresh()
    end
  end)
  row:SetScript("OnEnter", function(self)
    local r = self.line and self.line.recipe
    if not r then return end
    GameTooltip:SetOwner(self, "ANCHOR_RIGHT")
    GameTooltip:SetHyperlink("item:" .. r.entry)
    GameTooltip:AddLine(" ")
    for _, part in ipairs(r.parts) do GameTooltip:AddLine(part, 0.85, 0.76, 0.6) end
    if r.by ~= "" then GameTooltip:AddLine("First found by " .. r.by, 1, 0.6, 0.25) end
    GameTooltip:AddLine("Click to lay these things in. Shift-click to link it.", 0.7, 0.7, 0.7)
    GameTooltip:Show()
  end)
  row:SetScript("OnLeave", function() GameTooltip:Hide() end)
  rows[i] = row
end

function E.on.BOOK(key, entry, quality, branch, twig, name, by, text)
  recipes[key] = { key = key, entry = tonumber(entry), quality = tonumber(quality) or 1, branch = branch, twig = twig, name = name, by = by or "", text = text or "", parts = Split(text or "") }
  if b:IsShown() then Fresh() end
end
function E.on.FORGET() wipe(recipes) if b:IsShown() then Fresh() end end

local tab = CreateFrame("Button", nil, E.frame)
tab:SetSize(34, 34)
E.At(tab, 690, 210)
tab:SetNormalTexture("Interface\\Icons\\INV_Misc_Book_09")
tab:SetHighlightTexture("Interface\\Buttons\\ButtonHilight-Square", "ADD")
tab:SetScript("OnClick", function() if b:IsShown() then b:Hide() else b:Show() Fresh() end PlaySound("igSpellBookOpen") end)
tab:SetScript("OnEnter", function(self) GameTooltip:SetOwner(self, "ANCHOR_RIGHT") GameTooltip:AddLine("Book of Embers") GameTooltip:AddLine("Every recipe you have found.", 1, 1, 1) GameTooltip:Show() end)
tab:SetScript("OnLeave", function() GameTooltip:Hide() end)
E.Build = function() Build() return lines end   -- for the tests
