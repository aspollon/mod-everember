-- For game masters: everything that was ever made on this realm, who has it, and a way to take it back.
-- /reliquary gm, or the key beside the reliquary. The realm decides who may look and who may remove.
local E = Everember
local ROWS, HEIGHT = 18, 22
local KINDS = { [0] = "Older find", "Relic", "One of a kind", "Recipe" }
local PLACES = { "wears it", "in bags or bank", "in the mail", "in the auction house", "guild bank", "stored in a vault, a chest or a shop", "sold or thrown away", "still in a veiled relic" }
local things, shown, chosen = {}, {}, {}
local sortBy, up, view, days, now, waiting = "born", false, "all", 14, 0, false

local b = CreateFrame("Frame", "EveremberCensus", UIParent)
b:SetSize(880, 560)
b:SetPoint("CENTER", 0, 20)
b:SetFrameStrata("HIGH")
b:SetToplevel(true)
b:EnableMouse(true)
b:SetMovable(true)
b:SetClampedToScreen(true)
b:RegisterForDrag("LeftButton")
b:SetScript("OnDragStart", b.StartMoving)
b:SetScript("OnDragStop", b.StopMovingOrSizing)
b:SetBackdrop({ bgFile = "Interface\\DialogFrame\\UI-DialogBox-Background-Dark", edgeFile = "Interface\\DialogFrame\\UI-DialogBox-Gold-Border",
  tile = true, tileSize = 32, edgeSize = 24, insets = { left = 6, right = 6, top = 6, bottom = 6 } })
b:SetBackdropColor(0.45, 0.3, 0.2, 1)
b:Hide()
tinsert(UISpecialFrames, "EveremberCensus")
local close = CreateFrame("Button", nil, b, "UIPanelCloseButton")
close:SetPoint("TOPRIGHT", -6, -6)
local head = E.Text(b, 20)
head:SetPoint("TOP", 0, -16)
head:SetText("Everything the embers made")

local search = CreateFrame("EditBox", "EveremberCensusSearch", b, "InputBoxTemplate")
search:SetSize(200, 20)
search:SetPoint("TOPLEFT", 26, -46)
search:SetAutoFocus(false)
search:SetScript("OnEscapePressed", function(self) self:SetText("") self:ClearFocus() end)
local hint = search:CreateFontString(nil, "ARTWORK", "GameFontDisableSmall")
hint:SetPoint("LEFT", 2, 0)
hint:SetText("Search a thing or a hero")

local scroll = CreateFrame("ScrollFrame", "EveremberCensusScroll", b, "FauxScrollFrameTemplate")
scroll:SetPoint("TOPLEFT", 16, -98)
scroll:SetPoint("BOTTOMRIGHT", -38, 62)
local foot = b:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
foot:SetPoint("BOTTOMLEFT", 22, 46)
foot:SetJustifyH("LEFT")
local none = E.Text(b, 15, 0.9, 0.8, 0.65)
none:SetPoint("CENTER")
none:SetWidth(500)

-- what the buttons at the top leave in the list
local VIEWS = {
  { "all", "Everything", function() return true end },
  { "gone", "Nobody has it", function(t) return t.copies == 0 end, "No copy is left with anyone. What no recipe makes will never come up again." },
  { "idle", "Nobody wears it", function(t) return t.worn == 0 and t.kind ~= 3 end, "Finds that lie in bags, banks, mail or auctions, or nowhere at all. Recipes are left out." },
  { "recipe", "Recipes", function(t) return t.kind == 3 end, "What the gentle flame makes again and again." },
}
local function In(t)
  for _, v in ipairs(VIEWS) do if v[1] == view then return v[3](t) end end
end

local Draw
local function Fresh()
  wipe(shown)
  local want = search:GetText():lower()
  for _, t in pairs(things) do
    if In(t) and (want == "" or t.name:lower():find(want, 1, true) or t.hero:lower():find(want, 1, true) or t.holders:lower():find(want, 1, true)) then shown[#shown + 1] = t end
  end
  table.sort(shown, function(x, y)
    local p, q = x[sortBy], y[sortBy]
    if p == q then return x.entry < y.entry end
    if up then return p < q end
    return p > q
  end)
  Draw()
end

local COLUMNS = {   -- what it sorts by, its head, where it begins, how wide
  { "name", "Item", 46, 250, "LEFT" }, { "kind", "Kind", 300, 90, "LEFT" }, { "hero", "Made for", 394, 100, "LEFT" }, { "born", "When", 498, 76, "LEFT" },
  { "copies", "Copies", 578, 56, "CENTER", "How many exist: worn, in bags and banks, in the mail, in auctions, in vaults and chests." },
  { "worn", "Worn", 638, 50, "CENTER", "How many are worn right now." },
  { "sold", "Sold", 692, 50, "CENTER", "How many were sold or thrown away and can still be bought back." },
  { "known", "Book", 746, 50, "CENTER", "How many heroes have its recipe in their book." },
}
for _, c in ipairs(COLUMNS) do
  local h = CreateFrame("Button", nil, b)
  h:SetSize(c[4], 18)
  h:SetPoint("TOPLEFT", c[3], -76)
  h.text = h:CreateFontString(nil, "OVERLAY", "GameFontNormalSmall")
  h.text:SetPoint(c[5], 0, 0)
  h.text:SetText(c[2])
  h:SetHighlightTexture("Interface\\QuestFrame\\UI-QuestTitleHighlight", "ADD")
  h:SetScript("OnClick", function()
    if sortBy == c[1] then up = not up else sortBy, up = c[1], c[1] == "name" or c[1] == "hero" end
    PlaySound("igMainMenuOptionCheckBoxOn")
    Fresh()
  end)
  h:SetScript("OnEnter", function(self)
    if not c[6] then return end
    GameTooltip:SetOwner(self, "ANCHOR_TOP") GameTooltip:AddLine(c[2]) GameTooltip:AddLine(c[6], 1, 1, 1, 1) GameTooltip:Show()
  end)
  h:SetScript("OnLeave", function() GameTooltip:Hide() end)
end

local tabs = {}
for i, v in ipairs(VIEWS) do
  local t = CreateFrame("Button", "EveremberCensusView" .. i, b, "UIPanelButtonTemplate")
  t:SetSize(122, 22)
  t:SetPoint("TOPLEFT", 244 + (i - 1) * 126, -45)
  t:SetText(v[2])
  t:SetScript("OnClick", function() view = v[1] wipe(chosen) PlaySound("igMainMenuOptionCheckBoxOn") Fresh() end)
  t:SetScript("OnEnter", function(self)
    if not v[4] then return end
    GameTooltip:SetOwner(self, "ANCHOR_TOP") GameTooltip:AddLine(v[2]) GameTooltip:AddLine(v[4], 1, 1, 1, 1) GameTooltip:Show()
  end)
  t:SetScript("OnLeave", function() GameTooltip:Hide() end)
  tabs[i] = t
end

local function Chosen()
  local n, copies = 0, 0
  for entry in pairs(chosen) do if things[entry] then n, copies = n + 1, copies + things[entry].copies end end
  return n, copies
end

local every = CreateFrame("CheckButton", "EveremberCensusEvery", b, "UICheckButtonTemplate")
every:SetSize(22, 22)
every:SetPoint("TOPLEFT", 18, -74)
every:SetScript("OnClick", function(self)
  local all = self:GetChecked()
  wipe(chosen)
  if all then for _, t in ipairs(shown) do chosen[t.entry] = true end end
  Draw()
end)
every:SetScript("OnEnter", function(self) GameTooltip:SetOwner(self, "ANCHOR_RIGHT") GameTooltip:AddLine("Mark everything in this list") GameTooltip:Show() end)
every:SetScript("OnLeave", function() GameTooltip:Hide() end)

local function Holders(t)
  for who, place, count in t.holders:gmatch("([^:;]*):(%d+):(%d+)") do
    place, count = tonumber(place), tonumber(count)
    if who == "+" then
      GameTooltip:AddLine("and " .. count .. " more", 0.7, 0.7, 0.7)
    else
      GameTooltip:AddDoubleLine((who ~= "" and who or "Nobody in particular") .. (count > 1 and " x" .. count or ""), PLACES[place] or "", 1, 1, 1, place == 1 and 0.4 or 0.85, place == 1 and 1 or 0.76, place == 1 and 0.4 or 0.6)
    end
  end
end

local rows = {}
for i = 1, ROWS do
  local row = CreateFrame("Button", nil, b)
  row:SetSize(800, HEIGHT)
  row:SetPoint("TOPLEFT", 18, -98 - (i - 1) * HEIGHT)
  row:SetHighlightTexture("Interface\\QuestFrame\\UI-QuestTitleHighlight", "ADD")
  row.check = CreateFrame("CheckButton", "EveremberCensusRow" .. i, row, "UICheckButtonTemplate")
  row.check:SetSize(22, 22)
  row.check:SetPoint("LEFT")
  row.check:SetScript("OnClick", function(self) chosen[row.thing.entry] = self:GetChecked() and true or nil Draw() end)
  row.icon = row:CreateTexture(nil, "ARTWORK")
  row.icon:SetSize(18, 18)
  row.icon:SetPoint("LEFT", 28, 0)
  row.cells = {}
  for k, c in ipairs(COLUMNS) do
    local cell = row:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall")
    cell:SetPoint("LEFT", c[3] - 18 + (k == 1 and 4 or 0), 0)
    cell:SetSize(c[4] - 6, HEIGHT)
    cell:SetJustifyH(c[5])
    row.cells[k] = cell
  end
  row:SetScript("OnClick", function(self)
    local t = self.thing
    if IsShiftKeyDown() then
      local _, link = GetItemInfo(t.entry)
      if link then ChatEdit_InsertLink(link) end
    else
      chosen[t.entry] = not chosen[t.entry] or nil
      Draw()
    end
  end)
  row:SetScript("OnEnter", function(self)
    local t = self.thing
    GameTooltip:SetOwner(self, "ANCHOR_RIGHT")
    GameTooltip:SetHyperlink("item:" .. t.entry)
    GameTooltip:AddLine(" ")
    if t.holders == "" then GameTooltip:AddLine("Nobody has it.", 1, 0.5, 0.3) else Holders(t) end
    if t.used > 0 then GameTooltip:AddLine("Goes into " .. t.used .. (t.used == 1 and " other recipe." or " other recipes."), 0.85, 0.76, 0.6) end
    if t.lost > 0 and t.kind ~= 3 and days > 0 then
      GameTooltip:AddLine("Will be forgotten in " .. math.max(0, math.ceil((t.lost + days * 86400 - now) / 86400)) .. " days.", 1, 0.6, 0.25)
    end
    GameTooltip:AddLine("Number " .. t.entry .. ". Shift-click to link it.", 0.7, 0.7, 0.7)
    GameTooltip:Show()
  end)
  row:SetScript("OnLeave", function() GameTooltip:Hide() end)
  rows[i] = row
end

local remove = CreateFrame("Button", "EveremberCensusRemove", b, "UIPanelButtonTemplate")
remove:SetSize(170, 24)
remove:SetPoint("BOTTOMRIGHT", -20, 16)
local unused = CreateFrame("Button", "EveremberCensusUnused", b, "UIPanelButtonTemplate")
unused:SetSize(170, 24)
unused:SetPoint("RIGHT", remove, "LEFT", -6, 0)
unused:SetText("Remove all unused")
local again = CreateFrame("Button", "EveremberCensusAgain", b, "UIPanelButtonTemplate")
again:SetSize(100, 24)
again:SetPoint("BOTTOMLEFT", 20, 16)
again:SetText("Look again")

local function Unused()
  local list = {}
  for _, t in pairs(things) do if t.copies == 0 and t.kind ~= 3 then list[#list + 1] = t.entry end end
  return list
end

function Draw()
  local from = FauxScrollFrame_GetOffset(scroll)
  FauxScrollFrame_Update(scroll, #shown, ROWS, HEIGHT)
  for i, row in ipairs(rows) do
    local t = shown[from + i]
    row.thing = t
    if t then
      local _, _, _, hex = GetItemQualityColor(t.quality)
      row.icon:SetTexture(GetItemIcon(t.look) or "Interface\\Icons\\INV_Misc_QuestionMark")
      row.check:SetChecked(chosen[t.entry] and true or false)
      local cells = { hex .. t.name .. "|r", KINDS[t.kind] or "", t.hero ~= "" and t.hero or "|cff808080?|r", t.born > 0 and date("%d.%m.%y", t.born) or "|cff808080?|r",
        t.copies == 0 and "|cffff6040none|r" or t.copies, t.worn > 0 and "|cff66ff66" .. t.worn .. "|r" or "|cff808080-|r", t.sold > 0 and t.sold or "|cff808080-|r", t.known > 0 and t.known or "|cff808080-|r" }
      for k, cell in ipairs(row.cells) do cell:SetText(cells[k]) end
      row:Show()
    else
      row:Hide()
    end
  end
  for i, v in ipairs(VIEWS) do if v[1] == view then tabs[i]:LockHighlight() else tabs[i]:UnlockHighlight() end end
  local total, idle = 0, #Unused()
  for _ in pairs(things) do total = total + 1 end
  local n = Chosen()
  every:SetChecked(n > 0 and n == #shown)
  foot:SetText(total .. " things exist, " .. #shown .. " in this list. " .. idle .. " that nobody has and no recipe makes" ..
    (days > 0 and ": each is forgotten by itself " .. days .. " days after its last copy is gone." or "."))
  none:SetText(waiting and "Counting ..." or total == 0 and "Nothing was ever made here." or #shown == 0 and "Nothing like that." or "")
  remove:SetText(n > 0 and "Remove " .. n .. " marked" or "Remove marked")
  if n > 0 and (E.keeper or 0) >= 2 then remove:Enable() else remove:Disable() end
  if idle > 0 and (E.keeper or 0) >= 2 then unused:Enable() else unused:Disable() end
end
scroll:SetScript("OnVerticalScroll", function(self, offset) FauxScrollFrame_OnVerticalScroll(self, offset, HEIGHT, Draw) end)
search:SetScript("OnTextChanged", function(self) if self:GetText() == "" then hint:Show() else hint:Hide() end Fresh() end)

local function Look()
  waiting = true
  wipe(things)
  wipe(chosen)
  Fresh()
  E.Ask("GM LIST")
end
again:SetScript("OnClick", Look)

-- the line to the realm is short: twenty numbers at a time
local function Take(list)
  for i = 1, #list, 20 do E.Ask("GM DEL " .. table.concat(list, " ", i, math.min(i + 19, #list))) end
  Look()
end
local pending
StaticPopupDialogs["EVEREMBER_TAKE"] = { text = "%s", button1 = "Remove", button2 = CANCEL, timeout = 0, whileDead = 1, hideOnEscape = 1, showAlert = 1,
  OnAccept = function() if pending then Take(pending) pending = nil end end }
remove:SetScript("OnClick", function()
  local list, recipes = {}, 0
  for entry in pairs(chosen) do if things[entry] then list[#list + 1] = entry if things[entry].kind == 3 then recipes = recipes + 1 end end end
  if #list == 0 then return end
  local _, copies = Chosen()
  pending = list
  StaticPopup_Show("EVEREMBER_TAKE", "Remove " .. #list .. (#list == 1 and " thing" or " things") .. " from the realm for good?\n\n" ..
    (copies > 0 and "|cffff6040" .. copies .. (copies == 1 and " copy is" or " copies are") .. " taken from whoever has " .. (copies == 1 and "it" or "them") .. ".|r" or "Nobody has any of them.") ..
    (recipes > 0 and "\n" .. recipes .. (recipes == 1 and " recipe goes" or " recipes go") .. " out of every book; the same things will then make something new." or ""))
end)
unused:SetScript("OnClick", function()
  local list = Unused()
  if #list == 0 then return end
  pending = list
  StaticPopup_Show("EVEREMBER_TAKE", "Remove " .. #list .. (#list == 1 and " find that nobody has" or " finds that nobody has") .. " and no recipe makes?\n\nWhat was sold or thrown away can then not be bought back.")
end)
unused:SetScript("OnEnter", function(self) GameTooltip:SetOwner(self, "ANCHOR_TOP") GameTooltip:AddLine("Remove all unused") GameTooltip:AddLine("Every find without a single copy, at once, without waiting for the days to pass. Recipes stay.", 1, 1, 1, 1) GameTooltip:Show() end)
unused:SetScript("OnLeave", function() GameTooltip:Hide() end)

function E.on.GMSTART(count, keep, time) wipe(things) days, now = tonumber(keep) or 0, tonumber(time) or 0 end
function E.on.GMI(entry, look, quality, kind, hero, born, lost, copies, worn, sold, known, used, holders, name)
  entry = tonumber(entry)
  things[entry] = { entry = entry, look = tonumber(look), quality = tonumber(quality) or 1, kind = tonumber(kind) or 0, hero = hero or "", born = tonumber(born) or 0, lost = tonumber(lost) or 0,
    copies = tonumber(copies) or 0, worn = tonumber(worn) or 0, sold = tonumber(sold) or 0, known = tonumber(known) or 0, used = tonumber(used) or 0, holders = holders or "", name = name or "?" }
end
function E.on.GMEND() waiting = false Fresh() end
function E.on.GMGONE(count) DEFAULT_CHAT_FRAME:AddMessage("|cffff9a3cEverember:|r " .. count .. (count == "1" and " thing is" or " things are") .. " gone, with every copy and recipe.") end

local wanted = false
function E.Census()
  if b:IsShown() then b:Hide() return end
  if (E.keeper or 0) >= 1 then b:Show() Look() return end
  wanted = true
  E.Ask("HELLO")   -- perhaps the realm had not answered yet, or the rank is new
end

local key = CreateFrame("Button", "EveremberCensusKey", E.frame)
key:SetSize(34, 34)
E.At(key, 690, 270)
key:SetNormalTexture("Interface\\Icons\\INV_Misc_Key_14")
key:SetHighlightTexture("Interface\\Buttons\\ButtonHilight-Square", "ADD")
key:SetScript("OnClick", E.Census)
key:SetScript("OnEnter", function(self) GameTooltip:SetOwner(self, "ANCHOR_RIGHT") GameTooltip:AddLine("Everything the embers made") GameTooltip:AddLine("For game masters: who has what, and a way to tidy up.", 1, 1, 1) GameTooltip:Show() end)
key:SetScript("OnLeave", function() GameTooltip:Hide() end)
key:Hide()
function E.Keeper()
  if (E.keeper or 0) >= 1 then key:Show() else key:Hide() end
  if not wanted then return end
  wanted = false
  if (E.keeper or 0) >= 1 then b:Show() Look()
  elseif E.old then DEFAULT_CHAT_FRAME:AddMessage("|cffff9a3cEverember:|r this realm still runs an older Everember. Update the module and rebuild the server to see that window.")
  else DEFAULT_CHAT_FRAME:AddMessage("|cffff9a3cEverember:|r only game masters may see that.") end
end
E.Keeper()
