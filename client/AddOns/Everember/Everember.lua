-- The Everember Reliquary: four places round a fire, a gentle or a blazing flame, and ash to feed the blaze.
-- The realm decides everything; this window lays things in and shows what came out.
Everember = {}
local E = Everember
local PREFIX = "EVR"
local MEDIA = "Interface\\AddOns\\Everember\\Media\\"
local ASH, MAX_ASH = 9907001, 10
local SCALE = 0.62                       -- the picture is 788 x 1000

function E.Ask(text) SendAddonMessage(PREFIX, "Q~" .. text, "WHISPER", UnitName("player")) end

local f = CreateFrame("Frame", "EveremberFrame", UIParent)
E.frame = f
f:SetSize(788 * SCALE, 1000 * SCALE)
f:SetPoint("CENTER", -160, 30)
f:SetFrameStrata("HIGH")
f:SetToplevel(true)
f:EnableMouse(true)
f:SetMovable(true)
f:SetClampedToScreen(true)
f:RegisterForDrag("LeftButton")
f:SetScript("OnDragStart", f.StartMoving)
f:SetScript("OnDragStop", f.StopMovingOrSizing)
f:Hide()
tinsert(UISpecialFrames, "EveremberFrame")

local bg = f:CreateTexture(nil, "BACKGROUND")
bg:SetAllPoints()
bg:SetTexture(MEDIA .. "Window")
bg:SetTexCoord(0, 788 / 1024, 0, 1000 / 1024)

local function At(frame, x, y) frame:SetPoint("CENTER", f, "TOPLEFT", x * SCALE, -y * SCALE) end

local function Text(parent, size, r, g, b)
  local t = parent:CreateFontString(nil, "OVERLAY")
  t:SetFont("Fonts\\MORPHEUS.TTF", size)
  t:SetTextColor(r or 1, g or 0.87, b or 0.56)
  t:SetShadowOffset(1, -1)
  t:SetShadowColor(0.1, 0.05, 0.02, 1)
  return t
end

local title = Text(f, 19)
At(title, 394, 115)
title:SetText("Everember Reliquary")

local close = CreateFrame("Button", nil, f, "UIPanelCloseButton")
close:SetSize(28, 28)
At(close, 738, 116)

-- ---- the four places ----------------------------------------------------------------------------------------------
local places, burning = {}, false
local Redraw

local function Clear(p) p.bag, p.slot, p.id, p.link = nil, nil, nil, nil end

local function Lay(bag, slot, into)
  if burning then return end
  if bag < 0 or bag > 4 then UIErrorsFrame:AddMessage("Only things you carry.", 1, 0.5, 0.3) return end
  local link = GetContainerItemLink(bag, slot)
  if not link then return end
  local _, count = GetContainerItemInfo(bag, slot)
  local used = 0
  for _, p in ipairs(places) do if p ~= into and p.bag == bag and p.slot == slot then used = used + 1 end end
  if used >= (count or 1) then UIErrorsFrame:AddMessage("You have no more of that there.", 1, 0.5, 0.3) return end
  if not into then
    for _, p in ipairs(places) do if not p.id then into = p break end end
  end
  if not into then UIErrorsFrame:AddMessage("All four places are taken.", 1, 0.5, 0.3) return end
  local id = tonumber(link:match("item:(%d+)"))
  if id == ASH then
    E.ash = math.min(MAX_ASH, GetItemCount(ASH))
    E.blazing = true
  else
    into.bag, into.slot, into.id, into.link = bag, slot, id, link
  end
  E.result, E.word = nil, nil
  PlaySound("igMainMenuOptionCheckBoxOn")
  Redraw()
end
E.Lay = Lay

-- the cursor only says which item it carries; where it came from is remembered here. What is on the cursor is locked where it
-- lies, so a place remembered from an earlier drag is not taken for this one.
local fromBag, fromSlot, fromWorn, undress
hooksecurefunc("PickupContainerItem", function(bag, slot) if CursorHasItem() then fromBag, fromSlot, fromWorn = bag, slot, nil end end)
hooksecurefunc("PickupInventoryItem", function(slot) if CursorHasItem() then fromBag, fromSlot, fromWorn = nil, nil, slot end end)
local function DropHere(into)
  if not CursorHasItem() then return end
  if burning then return true end
  local _, id = GetCursorInfo()
  local function Same(link) return link and tonumber(link:match("item:(%d+)")) == id end
  if fromBag and Same(GetContainerItemLink(fromBag, fromSlot)) and select(3, GetContainerItemInfo(fromBag, fromSlot)) then
    local bag, slot = fromBag, fromSlot
    ClearCursor()
    Lay(bag, slot, into)
  elseif fromWorn and fromWorn >= 1 and fromWorn <= 19 and Same(GetInventoryItemLink("player", fromWorn)) and IsInventoryItemLocked(fromWorn) then
    -- worn or wielded: off into a free place of the bags first; it is laid in as soon as it has arrived there
    for bag = 0, 4 do
      if select(2, GetContainerNumFreeSlots(bag)) == 0 then
        for slot = 1, GetContainerNumSlots(bag) do
          if not GetContainerItemLink(bag, slot) then
            undress = { bag = bag, slot = slot, id = id, into = into }
            PickupContainerItem(bag, slot)
            return true
          end
        end
      end
    end
    ClearCursor()
    UIErrorsFrame:AddMessage("You wear that, and your bags are full.", 1, 0.5, 0.3)
  else
    ClearCursor()
    UIErrorsFrame:AddMessage("Only things you carry or wear.", 1, 0.5, 0.3)
  end
  return true
end
local function Undressed()
  local u = undress
  local link = u and GetContainerItemLink(u.bag, u.slot)
  if not link then return end
  undress = nil
  if tonumber(link:match("item:(%d+)")) == u.id then Lay(u.bag, u.slot, u.into) end
end
-- Alt-click in the bags lays a thing in while the window is open
hooksecurefunc("ContainerFrameItemButton_OnModifiedClick", function(self)
  if IsAltKeyDown() and f:IsShown() then Lay(self:GetParent():GetID(), self:GetID()) end
end)

for i, at in ipairs({ { 394, 274 }, { 640, 530 }, { 394, 786 }, { 148, 530 } }) do
  local p = CreateFrame("Button", nil, f)
  p:SetSize(98 * SCALE, 98 * SCALE)
  At(p, at[1], at[2])
  p:RegisterForClicks("LeftButtonUp", "RightButtonUp")
  p.icon = p:CreateTexture(nil, "ARTWORK")
  p.icon:SetAllPoints()
  p.icon:SetTexCoord(0.07, 0.93, 0.07, 0.93)
  -- it takes two things: as many free places glow as are still needed
  p.need = p:CreateTexture(nil, "OVERLAY")
  p.need:SetTexture("Interface\\Buttons\\UI-ActionButton-Border")
  p.need:SetBlendMode("ADD")
  p.need:SetVertexColor(1, 0.75, 0.3)
  p.need:SetPoint("CENTER")
  p.need:SetSize(170 * SCALE, 170 * SCALE)
  p.need:Hide()
  p:SetHighlightTexture("Interface\\Buttons\\ButtonHilight-Square", "ADD")
  p:SetScript("OnReceiveDrag", function(self) DropHere(self) end)
  p:SetScript("OnClick", function(self)
    if burning or DropHere(self) then return end
    Clear(self)
    Redraw()
  end)
  p:SetScript("OnEnter", function(self)
    GameTooltip:SetOwner(self, "ANCHOR_RIGHT")
    if self.link then
      GameTooltip:SetBagItem(self.bag, self.slot)
      GameTooltip:AddLine("Click to take it out.", 0.7, 0.7, 0.7)
    else
      GameTooltip:AddLine("Drag something here, or Alt-click it in your bags. What you wear is taken off for it.", 1, 1, 1, true)
      if self.need:IsShown() then GameTooltip:AddLine("It glows: something has to go in before you can combine.", 1, 0.6, 0.25, true)
      else GameTooltip:AddLine("This one may stay empty.", 0.5, 0.8, 0.5, true) end
      GameTooltip:AddLine("Two things are enough, four are the most. Which place and which order makes no difference.", 1, 0.82, 0, true)
      GameTooltip:AddLine("What you lay in is used up when something comes of it.", 0.7, 0.7, 0.7, true)
    end
    GameTooltip:Show()
  end)
  p:SetScript("OnLeave", function() GameTooltip:Hide() end)
  places[i] = p
end

-- ---- the fire in the middle ---------------------------------------------------------------------------------------
local fire = CreateFrame("Button", nil, f)
fire:SetSize(200 * SCALE, 200 * SCALE)
At(fire, 394, 530)
fire.glow = fire:CreateTexture(nil, "ARTWORK")
fire.glow:SetTexture("Interface\\Cooldown\\starburst")
fire.glow:SetBlendMode("ADD")
fire.glow:SetVertexColor(1, 0.55, 0.15)
fire.glow:SetPoint("CENTER")
fire.glow:SetSize(230 * SCALE, 230 * SCALE)
fire.star = fire:CreateTexture(nil, "ARTWORK")
fire.star:SetTexture("Interface\\Cooldown\\star4")
fire.star:SetBlendMode("ADD")
fire.star:SetVertexColor(1, 0.75, 0.3)
fire.star:SetPoint("CENTER")
fire.star:SetSize(290 * SCALE, 290 * SCALE)
fire.icon = fire:CreateTexture(nil, "OVERLAY")
fire.icon:SetPoint("CENTER")
fire.icon:SetSize(112 * SCALE, 112 * SCALE)
fire.icon:SetTexCoord(0.07, 0.93, 0.07, 0.93)
fire.count = fire:CreateFontString(nil, "OVERLAY", "NumberFontNormalLarge")
fire.count:SetPoint("BOTTOMRIGHT", fire.icon, -2, 2)
fire.time, fire.flash = 0, 0
fire:SetScript("OnUpdate", function(self, dt)
  self.time = self.time + dt
  self.flash = math.max(0, self.flash - dt)
  local a = burning and (0.65 + 0.3 * math.sin(self.time * 5)) or self.flash > 0 and self.flash / 2 or 0
  self.glow:SetAlpha(math.min(1, a))
  self.star:SetAlpha(math.min(1, a * 0.9))
  if burning or self.flash > 0 then
    local w = (270 + 40 * math.sin(self.time * 3)) * SCALE
    self.star:SetSize(w, w)
  end
  if burning then
    for _, p in ipairs(places) do if p.id then p.icon:SetAlpha(0.45 + 0.35 * math.sin(self.time * 5 + 1)) end end
  end
end)
fire:SetScript("OnEnter", function(self)
  if not E.result then return end
  GameTooltip:SetOwner(self, "ANCHOR_RIGHT")
  GameTooltip:SetHyperlink("item:" .. E.result)
  GameTooltip:Show()
end)
fire:SetScript("OnLeave", function() GameTooltip:Hide() end)
fire:SetScript("OnClick", function() if E.result and IsShiftKeyDown() then local _, l = GetItemInfo(E.result) if l then ChatEdit_InsertLink(l) end end end)

local word = Text(f, 13, 1, 0.8, 0.5)
At(word, 394, 690)
word:SetWidth(330 * SCALE)

-- ---- the flame and its ash ----------------------------------------------------------------------------------------
local function Small(x, tex, tip)
  local b = CreateFrame("Button", nil, f)
  b:SetSize(62 * SCALE, 62 * SCALE)
  At(b, x, 726)
  b:RegisterForClicks("LeftButtonUp", "RightButtonUp")
  b.icon = b:CreateTexture(nil, "ARTWORK")
  b.icon:SetAllPoints()
  b.icon:SetTexCoord(0.07, 0.93, 0.07, 0.93)
  b.icon:SetTexture(tex)
  b.ring = b:CreateTexture(nil, "OVERLAY")
  b.ring:SetTexture("Interface\\Buttons\\UI-Quickslot2")
  b.ring:SetPoint("CENTER")
  b.ring:SetSize(104 * SCALE, 104 * SCALE)
  b.label = Text(b, 12)
  b.label:SetPoint("TOP", b, "BOTTOM", 0, -4)
  b:SetHighlightTexture("Interface\\Buttons\\ButtonHilight-Square", "ADD")
  b:SetScript("OnEnter", function(self)
    GameTooltip:SetOwner(self, "ANCHOR_RIGHT")
    tip()
    GameTooltip:Show()
  end)
  b:SetScript("OnLeave", function() GameTooltip:Hide() end)
  return b
end

local flame = Small(190, "Interface\\Icons\\Spell_Fire_Fire", function()
  if E.blazing then
    GameTooltip:AddLine("Blazing flame", 1, 0.5, 0.2)
    GameTooltip:AddLine("Anything can happen: something better than you should get, something odd, or only ash. Every result is one of a kind and never stands in the book.", 1, 1, 1, true)
  else
    GameTooltip:AddLine("Gentle flame", 1, 0.85, 0.5)
    GameTooltip:AddLine("The same things always make the same thing, for everyone on this realm. What you find is written into your book.", 1, 1, 1, true)
  end
  GameTooltip:AddLine("Click to change the flame.", 0.7, 0.7, 0.7)
end)
flame:SetScript("OnClick", function() if not burning then E.blazing = not E.blazing Redraw() end end)

local ash = Small(598, "Interface\\Icons\\INV_Misc_Dust_02", function()
  GameTooltip:AddLine("Everember Ash", 1, 1, 1)
  GameTooltip:AddLine("Fuel for the blazing flame: every piece lowers the risk and raises the odds, up to " .. MAX_ASH .. ". It is no ingredient and changes no recipe.", 1, 0.82, 0, true)
  GameTooltip:AddLine("Left-click for more, right-click for less.", 0.7, 0.7, 0.7)
end)
ash:SetScript("OnClick", function(_, button)
  if burning then return end
  if CursorHasItem() then DropHere() return end
  E.ash = math.max(0, math.min(MAX_ASH, GetItemCount(ASH), (E.ash or 0) + (button == "RightButton" and -1 or 1)))
  if E.ash > 0 then E.blazing = true end
  Redraw()
end)

-- ---- the button on the brass plate --------------------------------------------------------------------------------
local go = CreateFrame("Button", nil, f)
go:SetSize(250 * SCALE, 68 * SCALE)
At(go, 394, 944)
go.text = Text(go, 18)
go.text:SetPoint("CENTER")
go:SetScript("OnEnter", function(self) if self:IsEnabled() == 1 then self.text:SetTextColor(1, 1, 0.85) end end)
-- only the colour: switching the button off under the mouse fires this too, and a redraw from here would never end
go:SetScript("OnLeave", function(self) if self:IsEnabled() == 1 then self.text:SetTextColor(1, 0.87, 0.56) end end)

-- ---- the embers, like coal under the fire -------------------------------------------------------------------------
E.embers, E.most, E.gentle, E.blaze = 0, 500, 10, 30
local function Cost() return E.blazing and E.blaze or E.gentle end
local coal = CreateFrame("StatusBar", nil, f)
coal:SetSize(300 * SCALE, 24 * SCALE)
At(coal, 394, 874)
coal:EnableMouse(true)
coal:SetStatusBarTexture("Interface\\TargetingFrame\\UI-StatusBar")
coal:SetStatusBarColor(1, 0.42, 0.08)
coal.back = coal:CreateTexture(nil, "BACKGROUND")
coal.back:SetAllPoints()
coal.back:SetTexture(0.1, 0.05, 0.03, 0.9)
coal.need = coal:CreateTexture(nil, "OVERLAY")
coal.need:SetTexture(1, 0.9, 0.6, 0.9)
coal.need:SetSize(2, 24 * SCALE)
coal.text = coal:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
coal.text:SetPoint("CENTER", 0, 1)
coal:SetScript("OnEnter", function(self)
  GameTooltip:SetOwner(self, "ANCHOR_RIGHT")
  GameTooltip:AddLine("Embers", 1, 0.6, 0.25)
  GameTooltip:AddLine("They keep the reliquary burning. A gentle flame uses " .. E.gentle .. ", a blazing one " .. E.blaze .. ".", 1, 1, 1, true)
  GameTooltip:AddLine("Slain foes leave them; the mightier the foe, the more. They fall into the fire by themselves.", 1, 0.82, 0, true)
  GameTooltip:Show()
end)
coal:SetScript("OnLeave", function() GameTooltip:Hide() end)

local function Burn()
  local out = { "BURN", E.blazing and 1 or 0, E.blazing and E.ash or 0 }
  for _, p in ipairs(places) do if p.id then tinsert(out, p.bag) tinsert(out, p.slot) end end
  E.Ask(table.concat(out, " "))
  burning = true
  E.result = nil
  Redraw()
end

StaticPopupDialogs["EVEREMBER_SURE"] = {
  text = "%s would be used up. Lay it into the fire?", button1 = YES, button2 = NO,
  OnAccept = Burn, timeout = 0, whileDead = nil, hideOnEscape = 1,
}

go:SetScript("OnClick", function()
  local dear
  for _, p in ipairs(places) do
    if p.link then
      local _, link, q = GetItemInfo(p.link)
      if (q or 0) >= 3 then dear = dear and (dear .. ", " .. link) or link end
    end
  end
  if dear then StaticPopup_Show("EVEREMBER_SURE", dear) else Burn() end
end)

-- the finest thing to wear or to wield says what kind of thing comes out, wherever it lies (the realm decides the same way)
local NOT_WORN = { INVTYPE_BAG = 1, INVTYPE_BODY = 1, INVTYPE_TABARD = 1, INVTYPE_QUIVER = 1, INVTYPE_AMMO = 1, INVTYPE_THROWN = 1 }
local function Shape()
  local best, bq, bl, bid
  for _, p in ipairs(places) do
    if p.id then
      local _, link, q, level, _, _, _, _, slot = GetItemInfo(p.id)
      if slot and slot ~= "" and not NOT_WORN[slot] and (not best or q > bq or q == bq and (level > bl or level == bl and p.id > bid)) then
        best, bq, bl, bid = link, q, level, p.id
      end
    end
  end
  return best and "The same kind of thing as\n" .. best or "Jewellery, a cloak or a drink may come of it."
end

function Redraw()
  local n = 0
  for _, p in ipairs(places) do
    p.icon:SetAlpha(1)
    if p.id then
      n = n + 1
      p.icon:SetTexture(GetItemIcon(p.id) or select(1, GetContainerItemInfo(p.bag, p.slot)))
    else
      p.icon:SetTexture(nil)
    end
  end
  local missing = burning and 0 or E.result and n == 0 and 0 or 2 - n
  for _, p in ipairs(places) do
    if not p.id and missing > 0 then p.need:Show() missing = missing - 1 else p.need:Hide() end
  end
  E.ash = math.min(E.ash or 0, GetItemCount(ASH))
  flame.icon:SetTexture(E.blazing and "Interface\\Icons\\Spell_Fire_Immolation" or "Interface\\Icons\\Spell_Fire_Fire")
  flame.label:SetText(E.blazing and "Blazing" or "Gentle")
  if E.gentle + E.blaze > 0 then
    coal:Show()
    coal:SetMinMaxValues(0, E.most)
    coal:SetValue(E.embers)
    coal.text:SetText(E.embers .. " / " .. E.most .. " Embers")
    coal.need:ClearAllPoints()
    coal.need:SetPoint("CENTER", coal, "LEFT", 300 * SCALE * math.min(1, Cost() / E.most), 0)
  else
    coal:Hide()
  end
  ash.icon:SetDesaturated(E.ash == 0)
  ash.label:SetText(E.ash .. " Ash")
  fire.icon:SetTexture(E.result and (GetItemIcon(E.result) or "Interface\\Icons\\INV_Misc_QuestionMark") or nil)
  fire.count:SetText(E.result and (E.resultCount or 1) > 1 and E.resultCount or "")
  if burning then
    go.text:SetText("...")
    go:Disable()
    word:SetText("The embers are thinking.")
  else
    go.text:SetText("Combine")
    local low = E.embers < Cost()
    if n >= 2 and not low then go:Enable() go.text:SetTextColor(1, 0.87, 0.56) else go:Disable() go.text:SetTextColor(0.6, 0.5, 0.35) end
    word:SetText(low and ("|cffff7040The fire is too low.|r " .. Cost() .. " embers are needed.") or E.word or (n < 2 and (n == 0 and "Two things are needed: the glowing places.\nThe other two may stay empty." or "One more is needed. The other places may stay empty.") or Shape()))
  end
end
E.Redraw = Redraw

-- a thing that was moved or used is no longer where it was laid from
local function Check()
  for _, p in ipairs(places) do
    if p.id then
      local link = GetContainerItemLink(p.bag, p.slot)
      if not link or tonumber(link:match("item:(%d+)")) ~= p.id then Clear(p) end
    end
  end
end

-- ---- what was unveiled --------------------------------------------------------------------------------------------
local show = CreateFrame("Button", "EveremberReveal", UIParent)
show:SetSize(72, 72)
show:SetPoint("CENTER", -150, 170)
show:SetFrameStrata("DIALOG")
show:Hide()
show.glow = show:CreateTexture(nil, "BACKGROUND")
show.glow:SetTexture("Interface\\Cooldown\\starburst")
show.glow:SetBlendMode("ADD")
show.glow:SetPoint("CENTER")
show.icon = show:CreateTexture(nil, "ARTWORK")
show.icon:SetAllPoints()
show.tip = CreateFrame("GameTooltip", "EveremberRevealTip", show, "GameTooltipTemplate")
show:SetScript("OnUpdate", function(self, dt)
  self.time = self.time + dt
  local s = 150 + 30 * math.sin(self.time * 3)
  self.glow:SetSize(s, s)
  if not self.told and self.time > 0.3 then
    self.tip:SetOwner(self, "ANCHOR_NONE")
    self.tip:SetPoint("TOPLEFT", self, "TOPRIGHT", 12, 0)
    self.tip:SetHyperlink("item:" .. self.id)
    self.tip:Show()
    self.told = GetItemInfo(self.id) ~= nil
  end
  self:SetAlpha(self.time < 0.4 and self.time / 0.4 or self.time > 9 and math.max(0, 10 - self.time) or 1)
  if self.time > 10 then self:Hide() end
end)
show:SetScript("OnClick", function(self) self:Hide() end)
show:SetScript("OnHide", function(self) self.tip:Hide() end)
local function Reveal(id)
  show.id, show.time, show.told = id, 0, false
  show.icon:SetTexture(GetItemIcon(id) or "Interface\\Icons\\INV_Misc_QuestionMark")
  local _, _, q = GetItemInfo(id)
  local r, g, b = GetItemQualityColor(q or 2)
  show.glow:SetVertexColor(r, g, b)
  show:SetAlpha(0)
  show:Show()
  PlaySoundFile("Sound\\Spells\\PVPFlagTaken.wav")
end

-- ---- what the realm says ------------------------------------------------------------------------------------------
local on = {}
function on.HELLO(open, ashId, most, embers, full, gentle, blaze, keeper)
  E.old = keeper == nil              -- a realm with an Everember from before this window
  E.keeper = tonumber(keeper) or 0   -- 1 a game master, 2 one who may take things back
  if E.Keeper then E.Keeper() end
  E.open = open == "1"
  E.embers, E.most, E.gentle, E.blaze = tonumber(embers) or 0, tonumber(full) or 500, tonumber(gentle) or 0, tonumber(blaze) or 0
  ASH, MAX_ASH = tonumber(ashId) or ASH, tonumber(most) or MAX_ASH
end
function on.FIRE(now, more)
  E.embers, more = tonumber(now) or 0, tonumber(more) or 0
  if more > 0 then
    DEFAULT_CHAT_FRAME:AddMessage("|cffff9a3c" .. (more == 1 and "An ember falls" or more .. " embers fall") .. " into your reliquary.|r (" .. E.embers .. ")")
  end
  if f:IsShown() then Redraw() end
end
function on.BURN() burning = true Redraw() end
function on.FAIL(why)
  burning = false
  E.word = why
  Check()
  Redraw()
  if not f:IsShown() then UIErrorsFrame:AddMessage(why, 1, 0.5, 0.3) end
end
function on.DONE(id, count, name, new)
  burning = false
  for _, p in ipairs(places) do Clear(p) end
  E.result, E.resultCount, E.ash = tonumber(id), tonumber(count), 0
  E.word = new and (name .. "\n|cffffff00Nobody ever made this before.|r") or name
  fire.flash = 2
  PlaySound(E.result == ASH and "igQuestFailed" or "LEVELUPSOUND")
  if new and not f:IsShown() then Reveal(E.result) end
  Redraw()
end
function on.UNVEIL(id) Reveal(tonumber(id)) end
function on.CORE() UIErrorsFrame:AddMessage("An Everember Core! It remembers something.", 1, 0.6, 0.2) PlaySoundFile("Sound\\Spells\\PVPFlagTaken.wav") end
function on.READY() UIErrorsFrame:AddMessage("The ash on your relic is stirring. Right-click it.", 1, 0.7, 0.3) PlaySound("igQuestLogOpen") end
function on.PLACES(...)
  for _, p in ipairs(places) do Clear(p) end
  E.blazing, E.word = false, nil
  local t = { ... }
  for i = 1, #t - 1, 2 do Lay(tonumber(t[i]), tonumber(t[i + 1])) end
end
E.on = on

local ev = CreateFrame("Frame")
ev:RegisterEvent("CHAT_MSG_ADDON")
ev:RegisterEvent("PLAYER_ENTERING_WORLD")
ev:RegisterEvent("BAG_UPDATE")
ev:SetScript("OnEvent", function(self, event, prefix, text, channel, sender)
  if event == "CHAT_MSG_ADDON" then
    if prefix ~= PREFIX or text:sub(1, 2) == "Q~" then return end
    local t = { strsplit("\t", text) }
    if on[t[1]] then on[t[1]](unpack(t, 2)) end
  elseif event == "BAG_UPDATE" then
    if f:IsShown() and not burning then Check() Undressed() Redraw() end
  elseif not self.asked then
    self.asked, self.wait = true, 3
    self:SetScript("OnUpdate", function(s, dt)
      s.wait = s.wait - dt
      if s.wait <= 0 then s:SetScript("OnUpdate", nil) E.Ask("HELLO") end
    end)
  end
end)

-- ---- what this thing is, for whoever opens it the first time -----------------------------------------------------------
local tell = CreateFrame("Button", nil, f)
tell:SetSize(570 * SCALE, 590 * SCALE)
At(tell, 394, 520)
tell:SetFrameLevel(f:GetFrameLevel() + 20)
tell:SetBackdrop({ bgFile = "Interface\\DialogFrame\\UI-DialogBox-Background-Dark", edgeFile = "Interface\\DialogFrame\\UI-DialogBox-Gold-Border",
  tile = true, tileSize = 32, edgeSize = 24, insets = { left = 6, right = 6, top = 6, bottom = 6 } })
tell:SetBackdropColor(0.45, 0.3, 0.2, 1)
tell.head = Text(tell, 18)
tell.head:SetPoint("TOP", 0, -20)
tell.head:SetText("What is this?")
tell.text = tell:CreateFontString(nil, "OVERLAY", "GameFontHighlight")
tell.text:SetPoint("TOP", 0, -50)
tell.text:SetWidth(490 * SCALE)
tell.text:SetJustifyH("LEFT")
tell.text:SetText("Lay in |cffffc864two to four things|r from your bags and press Combine. They melt into |cffffc864one new thing|r that nobody has seen before.\n\n" ..
  "|cffffc864Order and place make no difference.|r What you lay in is used up. Sometimes only ash is left; then weapons, armour and jewellery come back unharmed.\n\n" ..
  "To make a staff out of a staff, lay it in with anything else: |cffffc864the finest thing you could wear or wield says what kind of thing it becomes.|r\n\n" ..
  "The same things always make the same thing. What you find is written into your book, at the top right.\n\n" ..
  "Each time costs |cffff9a3cembers|r. Slain foes leave them, and they fall in by themselves.")
tell.close = Text(tell, 14, 1, 0.75, 0.4)
tell.close:SetPoint("BOTTOM", 0, 18)
tell.close:SetText("Click to begin")
tell:SetScript("OnClick", function(self) self:Hide() EveremberDB = EveremberDB or {} EveremberDB.told = true PlaySound("igMainMenuOptionCheckBoxOn") end)
tell:Hide()
local ask = CreateFrame("Button", nil, f)
ask:SetSize(24, 24)
At(ask, 98, 210)
ask:SetNormalTexture("Interface\\GossipFrame\\ActiveQuestIcon")
ask:SetHighlightTexture("Interface\\Buttons\\ButtonHilight-Square", "ADD")
ask:SetScript("OnClick", function() if tell:IsShown() then tell:Hide() else tell:Show() end end)
ask:SetScript("OnEnter", function(self) GameTooltip:SetOwner(self, "ANCHOR_RIGHT") GameTooltip:AddLine("What is this?") GameTooltip:Show() end)
ask:SetScript("OnLeave", function() GameTooltip:Hide() end)

function E.Toggle()
  if f:IsShown() then f:Hide() return end
  if E.open == false then DEFAULT_CHAT_FRAME:AddMessage("|cffff9a3cEverember:|r the reliquary sleeps on this realm.") return end
  E.word = nil
  f:Show()
  if not (EveremberDB and EveremberDB.told) then tell:Show() end
  Redraw()
end
f:SetScript("OnShow", function() PlaySound("igCharacterInfoOpen") if not IsBagOpen(0) then OpenAllBags() end end)
f:SetScript("OnHide", function() undress = nil PlaySound("igCharacterInfoClose") end)
SLASH_EVEREMBER1, SLASH_EVEREMBER2 = "/reliquary", "/everember"
SlashCmdList.EVEREMBER = function(text) if (text or ""):lower():match("^%s*gm") and E.Census then E.Census() else E.Toggle() end end

-- ---- the button on the minimap ------------------------------------------------------------------------------------
local b = CreateFrame("Button", "EveremberMinimapButton", Minimap)
b:SetSize(31, 31)
b:SetFrameStrata("MEDIUM")
b:SetFrameLevel(Minimap:GetFrameLevel() + 8)
b:RegisterForDrag("LeftButton")
local icon = b:CreateTexture("$parentIcon", "ARTWORK")
b.icon = icon
icon:SetTexture(MEDIA .. "Icon")
icon:SetSize(20, 20)
icon:SetPoint("TOPLEFT", 7, -6)
local ring = b:CreateTexture(nil, "OVERLAY")
ring:SetTexture("Interface\\Minimap\\MiniMap-TrackingBorder")
ring:SetSize(53, 53)
ring:SetPoint("TOPLEFT")
b:SetHighlightTexture("Interface\\Minimap\\UI-Minimap-ZoomButton-Highlight", "ADD")
local function Place()
  local a = math.rad(EveremberDB and EveremberDB.angle or 225)
  local r = Minimap:GetWidth() / 2 + 8
  b:ClearAllPoints()
  b:SetPoint("CENTER", Minimap, "CENTER", math.cos(a) * r, math.sin(a) * r)
end
b:RegisterEvent("PLAYER_LOGIN")
b:SetScript("OnEvent", Place)
b:SetScript("OnClick", E.Toggle)
b:SetScript("OnDragStart", function(self)
  if not IsShiftKeyDown() then return end
  self:SetScript("OnUpdate", function()
    local mx, my = Minimap:GetCenter()
    local cx, cy = GetCursorPosition()
    local s = Minimap:GetEffectiveScale()
    EveremberDB = EveremberDB or {}
    EveremberDB.angle = math.deg(math.atan2(cy / s - my, cx / s - mx)) % 360
    Place()
  end)
end)
b:SetScript("OnDragStop", function(self) self:SetScript("OnUpdate", nil) end)
b:SetScript("OnEnter", function(self)
  GameTooltip:SetOwner(self, "ANCHOR_LEFT")
  GameTooltip:AddLine("Everember Reliquary")
  GameTooltip:AddLine("Something inside is still warm.", 1, 1, 1)
  GameTooltip:AddLine(E.embers .. " / " .. E.most .. " embers", 1, 0.6, 0.25)
  GameTooltip:AddLine("Shift-drag to slide it round the map.", 0.7, 0.7, 0.7)
  GameTooltip:Show()
end)
b:SetScript("OnLeave", function() GameTooltip:Hide() end)
E.Text, E.scale, E.At = Text, SCALE, At
E.ash, E.blazing = 0, false
Place()
Redraw()
