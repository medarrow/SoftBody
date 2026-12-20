-- physics.dll config menu. Embedded in the DLL as the MENU_LUA resource; the DLL runs it once per UI load.
-- /physics (or /softbody) opens it; so does the minimap button.
-- WoW 1.12 / Lua 5.0: no '#' (table.getn), string.gfind, math.mod; scripts get 'this', 'arg1'.
if not Physics or PhysicsMenu then return end

local P = Physics
local M = {controls = {}, lights = {}, n = 0, cat = "hair", filterCat = "all", search = "", boneSource = "target"}
PhysicsMenu = M

M.CATS = {chest = "Chest", belly = "Belly", hair = "Hair and beards", ears = "Ears", tail = "Tails", cloth = "Cloth",
          other = "Other"}
M.CATORDER = {"chest", "belly", "hair", "ears", "tail", "cloth", "other"}
M.CATHELP = {
  chest = "Chest jiggle. The male chest rules ship turned off: turn them on under Advanced > Rules.",
  belly = "Belly jiggle on male models (its rules ship turned off).",
  hair = "Ponytails, braids, beards and long hair.",
  ears = "Long ears (elves, gnomes, goblins, trolls) and creature ears.",
  tail = "Tails: tauren, cats, wolves, raptors and Illusion forms.",
  cloth = "Cloth that hangs from bones.",
  other = "Rules that fit no other category: crests, tendrils, wings.",
}
M.BUILTIN = {Off = 1, Subtle = 1, Natural = 1, Bouncy = 1, Marshmallow = 1}
M.backdrop = {bgFile = "Interface\\DialogFrame\\UI-DialogBox-Background",
              edgeFile = "Interface\\DialogFrame\\UI-DialogBox-Border", tile = true, tileSize = 32, edgeSize = 32,
              insets = {left = 11, right = 12, top = 12, bottom = 11}}

function M.print(msg) DEFAULT_CHAT_FRAME:AddMessage("|cff88ccffPhysics:|r " .. msg) end
function M.name(kind) M.n = M.n + 1 return "PhysicsMenu" .. kind .. M.n end
function M.key(k) if type(k) == "function" then return k() end return k end

function M.fmt(x)
  if not x then return "?" end
  if math.abs(x - math.floor(x + 0.5)) < 0.0001 then return string.format("%d", math.floor(x + 0.5)) end
  local s = string.format("%.2f", x)
  s = string.gsub(s, "0$", "")
  return s
end

function M.step(lo, hi)
  local r = hi - lo
  if r <= 2 then return 0.01 elseif r <= 10 then return 0.05 elseif r <= 60 then return 0.5 end
  return 1
end

function M.trim(s) s = string.gsub(s or "", "^%s+", "") s = string.gsub(s, "%s+$", "") return s end

-- ------------------------------------------------------------------ tooltips
function M.showTip()
  GameTooltip:SetOwner(this, "ANCHOR_RIGHT")
  GameTooltip:SetText(this.tipTitle or "", 1, 1, 1)
  if this.tipText and this.tipText ~= "" then GameTooltip:AddLine(this.tipText, 1, 0.82, 0, 1) end
  GameTooltip:Show()
end
function M.hideTip() GameTooltip:Hide() end
function M.tip(f, title, text)
  f.tipTitle, f.tipText = title, text
  f:SetScript("OnEnter", M.showTip)
  f:SetScript("OnLeave", M.hideTip)
end

-- ------------------------------------------------------------------ controls
-- Every control has :Refresh(); "lights" (checks, dropdowns, labels) are refreshed after each change, sliders
-- only on a full refresh (presets, profiles, Defaults, Cancel), so a slider being dragged is left alone.
function M.add(c, light)
  table.insert(M.controls, c)
  if light then table.insert(M.lights, c) end
  return c
end

function M.label(parent, x, y, text, font)
  local l = parent:CreateFontString(nil, "OVERLAY", font or "GameFontNormal")
  l:SetPoint("TOPLEFT", parent, "TOPLEFT", x, y)
  l:SetJustifyH("LEFT")
  l:SetText(text or "")
  return l
end

-- A text that is recomputed on every refresh.
function M.liveLabel(parent, x, y, font, fn, width)
  local l = M.label(parent, x, y, "", font)
  if width then l:SetWidth(width) end
  l.Refresh = function(self) self:SetText(fn() or "") end
  return M.add(l, true)
end

function M.button(parent, x, y, w, text, onClick, help, point)
  local b = CreateFrame("Button", M.name("Button"), parent, "UIPanelButtonTemplate")
  b:SetWidth(w) b:SetHeight(22)
  b:SetPoint(point or "TOPLEFT", parent, point or "TOPLEFT", x, y)
  b:SetText(text)
  b:SetScript("OnClick", onClick)
  if help then M.tip(b, text, help) end
  return b
end

-- key: a key name, or a function returning one. onClick(on) / getter() replace the key.
function M.check(parent, x, y, label, key, help, onClick, getter)
  local name = M.name("Check")
  local c = CreateFrame("CheckButton", name, parent, "UICheckButtonTemplate")
  c:SetWidth(24) c:SetHeight(24)
  c:SetPoint("TOPLEFT", parent, "TOPLEFT", x, y)
  getglobal(name .. "Text"):SetText(label)
  c.key, c.onClick, c.getter, c.help = key, onClick, getter, help
  M.tip(c, label, help)
  c:SetScript("OnClick", function()
    local on = this:GetChecked() and true or false
    if this.onClick then this.onClick(on) else P.Set(M.key(this.key), on and 1 or 0) end
    M.Changed()
  end)
  c.Refresh = function(self)
    local on
    if self.getter then on = self.getter() else on = (P.Get(M.key(self.key)) or 0) ~= 0 end
    if on then self:SetChecked(1) else self:SetChecked(nil) end
    if self.key and not self.help then
      local v, lo, hi, d, h = P.KeyInfo(M.key(self.key))
      self.tipText = h
    end
  end
  return M.add(c, true)
end

-- A check for one bit of a who mask (1 you, 2 group, 4 other players, 8 NPCs).
function M.bitCheck(parent, x, y, label, keyFn, bit, help)
  local function has(w) return math.mod(math.floor(w / bit), 2) == 1 end
  return M.check(parent, x, y, label, nil, help, function(on)
    local k = keyFn()
    local w = P.Get(k) or 15
    if on and not has(w) then w = w + bit elseif not on and has(w) then w = w - bit end
    P.Set(k, w)
  end, function() return has(P.Get(keyFn()) or 15) end)
end

-- opts: help, lowText, highText, suffix(v), step, get() -> v, lo, hi, set(v)
function M.slider(parent, x, y, width, label, key, opts)
  opts = opts or {}
  local name = M.name("Slider")
  local s = CreateFrame("Slider", name, parent, "OptionsSliderTemplate")
  s:SetWidth(width) s:SetHeight(17)
  s:SetPoint("TOPLEFT", parent, "TOPLEFT", x, y)
  s.key, s.label, s.opts = key, label, opts
  s.text, s.low, s.high = getglobal(name .. "Text"), getglobal(name .. "Low"), getglobal(name .. "High")
  M.tip(s, label, opts.help)
  s:SetScript("OnValueChanged", function()
    if this.busy or not this.stepv then return end
    local v = this.lo + math.floor((arg1 - this.lo) / this.stepv + 0.5) * this.stepv
    if this.opts.set then this.opts.set(v) else P.Set(M.key(this.key), v) end
    this:ShowValue(v)
    M.Changed()
  end)
  s.ShowValue = function(self, v)
    local t = self.label .. ": " .. M.fmt(v)
    if self.opts.suffix then t = t .. self.opts.suffix(v) end
    self.text:SetText(t)
  end
  s.Refresh = function(self)
    local v, lo, hi, d, help
    if self.opts.get then v, lo, hi = self.opts.get() else v, lo, hi, d, help = P.KeyInfo(M.key(self.key)) end
    if not v then return end
    self.lo, self.hi = lo, hi
    self.stepv = self.opts.step or M.step(lo, hi)
    self.busy = true
    self:SetMinMaxValues(lo, hi)
    self:SetValueStep(self.stepv)
    self:SetValue(v)
    self.busy = nil
    self.low:SetText(self.opts.lowText or M.fmt(lo))
    self.high:SetText(self.opts.highText or M.fmt(hi))
    self:ShowValue(v)
    if help and not self.opts.help then self.tipText = help end
  end
  return M.add(s)
end

-- items() -> list of values or {text, value}; current() -> value; pick(value)
function M.dropdown(parent, x, y, width, label, items, current, pick, help)
  local name = M.name("Drop")
  local d = CreateFrame("Frame", name, parent, "UIDropDownMenuTemplate")
  d:SetPoint("TOPLEFT", parent, "TOPLEFT", x - 16, y - 14)
  UIDropDownMenu_SetWidth(width, d)
  if label then
    local l = d:CreateFontString(nil, "OVERLAY", "GameFontNormalSmall")
    l:SetPoint("BOTTOMLEFT", d, "TOPLEFT", 20, 0)
    l:SetText(label)
  end
  d.items, d.current, d.pick = items, current, pick
  UIDropDownMenu_Initialize(d, function()
    local list = d.items()
    local cur = d.current()
    for i = 1, table.getn(list) do
      local it = list[i]
      local text, value = it, it
      if type(it) == "table" then text, value = it[1], it[2] end
      local info = {}
      info.text = text
      info.value = value
      if value == cur then info.checked = 1 end
      info.func = function()
        d.pick(value)
        M.dirty = true
        M.Refresh()
      end
      UIDropDownMenu_AddButton(info)
    end
  end)
  d.Refresh = function(self)
    local cur = self.current()
    local text = cur
    local list = self.items()
    for i = 1, table.getn(list) do
      if type(list[i]) == "table" and list[i][2] == cur then text = list[i][1] end
    end
    UIDropDownMenu_SetText(text or "", self)
  end
  M.tip(getglobal(name .. "Button"), label or "", help)
  return M.add(d, true)
end

function M.edit(parent, x, y, w, label, get, set, help)
  local name = M.name("Edit")
  local e = CreateFrame("EditBox", name, parent, "InputBoxTemplate")
  e:SetWidth(w) e:SetHeight(20)
  e:SetAutoFocus(false)
  e:SetPoint("TOPLEFT", parent, "TOPLEFT", x, y)
  if label then
    local l = parent:CreateFontString(nil, "OVERLAY", "GameFontNormalSmall")
    l:SetPoint("RIGHT", e, "LEFT", -10, 0)
    l:SetText(label)
  end
  e.get, e.set = get, set
  e:SetScript("OnEnterPressed", function()
    if this.set then this.set(this:GetText()) M.dirty = true M.Refresh() end
    this:ClearFocus()
  end)
  e:SetScript("OnEscapePressed", function() this:ClearFocus() this:Refresh() end)
  e:SetScript("OnEditFocusGained", function() this.focused = true this:HighlightText() end)
  e:SetScript("OnEditFocusLost", function() this.focused = nil this:HighlightText(0, 0) end)
  e.Refresh = function(self) if self.get and not self.focused then self:SetText(self.get() or "") end end
  M.tip(e, label or "", help)
  return M.add(e)
end

-- ------------------------------------------------------------------ refresh, status
function M.Changed()
  M.dirty = true
  for i = 1, table.getn(M.lights) do M.lights[i]:Refresh() end
  M.UpdateButtons()
  M.UpdateStatus()
end

function M.Refresh()
  if not M.frame then return end
  for i = 1, table.getn(M.controls) do M.controls[i]:Refresh() end
  if M.rule then M.editor:Show() else M.editor:Hide() end
  M.UpdateRuleList()
  M.UpdateSizeList()
  M.UpdateDetailList()
  M.RefreshBones()
  M.UpdateButtons()
  M.UpdateStatus()
  M.PlaceMinimap()
end

function M.UpdateButtons()
  if not M.delBtn then return end
  local cur = P.Preset()
  if not cur or M.BUILTIN[cur] or cur == "Custom" then M.delBtn:Disable() else M.delBtn:Enable() end
end

function M.UpdateStatus()
  if not M.status then return end
  local s = {P.Status()}
  M.status:SetText(string.format("Jiggling: %d characters, %d bones    Plants bent: %d", s[4] or 0, s[5] or 0,
    s[6] or 0))
end

function M.ProfileNow()
  local mode, active, ctx = P.Profile()
  local t = "Now: " .. (active or "?")
  if ctx and ctx ~= "" then t = t .. "   (" .. ctx .. ")" end
  return t
end

function M.BounceName(v)
  local names = {{0, "Subtle"}, {0.4, "Natural"}, {1, "Bouncy"}, {1.4, "Marshmallow"}}
  for i = 1, table.getn(names) do
    if math.abs(v - names[i][1]) < 0.051 then return "  (" .. names[i][2] .. ")" end
  end
  return ""
end

function M.PresetItems() return {P.Presets()} end
function M.ProfileItems()
  local t = {{"Auto (by zone)", "Auto"}}
  local names = {P.Profiles()}
  for i = 1, table.getn(names) do
    local text = names[i]
    if text == "Raid" then text = "Raid & Battleground" end
    table.insert(t, {text, names[i]})
  end
  return t
end
function M.ProfileMode() local mode = P.Profile() return mode end

-- ------------------------------------------------------------------ presets
function M.SavePreset(name)
  name = M.trim(name)
  if name == "" then return end
  if M.BUILTIN[name] or name == "Custom" then M.print("\"" .. name .. "\" is a built-in name; pick another.") return end
  if P.SavePreset(name) then
    P.Preset(name)
    M.dirty = true
    M.print("saved the preset \"" .. name .. "\".")
  end
  M.Refresh()
end

StaticPopupDialogs["PHYSICS_SAVE_PRESET"] = {
  text = "Save the current physics settings as a preset named:",
  button1 = ACCEPT, button2 = CANCEL, hasEditBox = 1, maxLetters = 32, timeout = 0, whileDead = 1, hideOnEscape = 1,
  OnAccept = function() PhysicsMenu.SavePreset(getglobal(this:GetParent():GetName() .. "EditBox"):GetText()) end,
  EditBoxOnEnterPressed = function()
    PhysicsMenu.SavePreset(this:GetText())
    this:GetParent():Hide()
  end,
  EditBoxOnEscapePressed = function() this:GetParent():Hide() end,
  OnShow = function() getglobal(this:GetName() .. "EditBox"):SetFocus() end,
  OnHide = function() getglobal(this:GetName() .. "EditBox"):SetText("") end,
}
StaticPopupDialogs["PHYSICS_DELETE_PRESET"] = {
  text = "Delete the physics preset \"%s\"?",
  button1 = YES, button2 = NO, timeout = 0, whileDead = 1, hideOnEscape = 1,
  OnAccept = function()
    if PhysicsMenu.pendingDelete then P.DeletePreset(PhysicsMenu.pendingDelete) end
    PhysicsMenu.dirty = true
    PhysicsMenu.Refresh()
  end,
}
StaticPopupDialogs["PHYSICS_DEFAULTS"] = {
  text = "Reset every physics setting, rule and preset to the defaults? (Cancel in the menu still undoes it.)",
  button1 = YES, button2 = NO, timeout = 0, whileDead = 1, hideOnEscape = 1,
  OnAccept = function()
    P.Defaults()
    PhysicsMenu.dirty = true
    PhysicsMenu.Refresh()
  end,
}

-- ------------------------------------------------------------------ Simple mode
function M.BuildSimple(p)
  M.check(p, 10, -14, "Physics on", "general.enabled", "The master switch: jiggle, plants and grass.")
  M.dropdown(p, 250, -10, 120, "Preset", M.PresetItems, function() return P.Preset() end,
    function(v) P.Preset(v) end,
    "Off, Subtle, Natural, Bouncy, Marshmallow, or one you saved. Changing any setting makes it Custom.")
  M.button(p, 410, -26, 66, "Save as", function() StaticPopup_Show("PHYSICS_SAVE_PRESET") end,
    "Save the current settings as your own preset.")
  M.delBtn = M.button(p, 478, -26, 66, "Delete", function()
    M.pendingDelete = P.Preset()
    StaticPopup_Show("PHYSICS_DELETE_PRESET", M.pendingDelete)
  end, "Delete the selected preset (only your own).")

  M.slider(p, 20, -84, 510, "Subtle - Bouncy", "general.bounce", {
    lowText = "Subtle", highText = "Marshmallow", suffix = M.BounceName,
    help = "One slider for every body part and the plants: 0 Subtle, 0.4 Natural, 1 Bouncy, 1.4 Marshmallow."})

  M.label(p, 10, -126, "Body parts")
  for i = 1, table.getn(M.CATORDER) do
    local c = M.CATORDER[i]
    local col, row = math.mod(i - 1, 3), math.floor((i - 1) / 3)
    M.check(p, 14 + col * 180, -144 - row * 26, M.CATS[c], "cat." .. c .. ".enabled", M.CATHELP[c])
  end

  M.label(p, 10, -236, "World")
  M.check(p, 14, -254, "Bushes and plants bend", "general.foliage",
    "Bushes and plants bend away from characters walking through them, and sway in the wind.")
  M.check(p, 194, -254, "Grass bends", "general.grass", "Ground clutter (grass, small flowers) bends around your feet.")

  M.label(p, 10, -294, "Whose models")
  M.check(p, 14, -312, "Only my character", nil,
    "Jiggle only on you (and your pet). Off: also your group, other players and NPCs. Saved in the current performance profile.",
    function(on)
      local o = on and 0 or 1
      P.Set("who.self", 1) P.Set("who.group", o) P.Set("who.players", o) P.Set("who.npcs", o)
    end,
    function() return (P.Get("who.group") or 1) == 0 and (P.Get("who.players") or 1) == 0 and (P.Get("who.npcs") or 1) == 0 end)
  M.dropdown(p, 250, -298, 150, "Performance profile", M.ProfileItems, M.ProfileMode, function(v) P.Profile(v) end,
    "Auto picks Raid & Battleground in raids, battlegrounds and raid groups, City in the capitals, and Normal elsewhere. Each profile keeps its own who / distance / model cap settings.")
  M.liveLabel(p, 254, -350, "GameFontHighlightSmall", M.ProfileNow, 290)
end

-- ------------------------------------------------------------------ Advanced: Body
function M.BuildBody(p)
  local function ck(name) return function() return "cat." .. M.cat .. "." .. name end end
  M.dropdown(p, 10, -10, 140, "Category", function()
    local t = {}
    for i = 1, table.getn(M.CATORDER) do table.insert(t, {M.CATS[M.CATORDER[i]], M.CATORDER[i]}) end
    return t
  end, function() return M.cat end, function(v) M.cat = v end, "The body part the settings below change.")
  M.check(p, 200, -26, "On", ck("enabled"), "Turn every rule in this category on or off.")
  M.label(p, 290, -30, "Multipliers on every rule in the category (1 = the rule's own value).", "GameFontDisableSmall")
    :SetWidth(250)

  M.slider(p, 20, -84, 240, "Strength", ck("strength"))
  M.slider(p, 300, -84, 240, "Stiffness", ck("stiffness"))
  M.slider(p, 20, -134, 240, "Damping", ck("damping"))
  M.slider(p, 300, -134, 240, "Max offset", ck("maxOffset"))

  M.label(p, 10, -178, "Whose models get this category")
  local wk = ck("who")
  M.bitCheck(p, 14, -196, "You", wk, 1, "Your character and your pet.")
  M.bitCheck(p, 134, -196, "Your group", wk, 2, "Party and raid members, and their pets.")
  M.bitCheck(p, 274, -196, "Other players", wk, 4, "Players outside your group.")
  M.bitCheck(p, 414, -196, "NPCs", wk, 8, "NPCs and creatures.")

  M.label(p, 10, -240, "Everything")
  M.check(p, 14, -258, "Character physics", "general.characters", "Jiggle rules on character and creature bones.")
  M.slider(p, 20, -306, 510, "Subtle - Bouncy", "general.bounce", {lowText = "Subtle", highText = "Marshmallow",
    suffix = M.BounceName})
  M.slider(p, 20, -356, 240, "Simulation speed", "general.timeScale")
end

-- ------------------------------------------------------------------ Advanced: Rules
M.ROWS = 15
function M.RuleData()
  if not M.rule then return nil end
  local r = {P.Rule(M.rule)}
  if not r[1] then return nil end
  return r
end

-- Bone tokens of a rule ("9", "9:0.5", "key3") and the set of plain bone numbers in it.
function M.RuleBones()
  local r = M.RuleData()
  local toks, set = {}, {}
  if not r then return toks, set end
  for t in string.gfind(r[12] or "", "[^,]+") do
    t = M.trim(t)
    table.insert(toks, t)
    if string.find(t, "^%d") then set[tonumber((string.gsub(t, ":.*", "")))] = t end
  end
  return toks, set
end

function M.ToggleBone(bone, on)
  if not M.rule then return end
  local toks, set = M.RuleBones()
  local out = {}
  for i = 1, table.getn(toks) do
    local t = toks[i]
    local n = string.find(t, "^%d") and tonumber((string.gsub(t, ":.*", "")))
    if n ~= bone then table.insert(out, t) end
  end
  if on then table.insert(out, tostring(bone)) end
  P.SetRule(M.rule, "bones", table.concat(out, ","))
  M.dirty = true
  M.Refresh()
end

function M.ruleSlider(p, y, label, field, idx, lo, hi, step, help)
  return M.slider(p, 4, y, 290, label, nil, {step = step, help = help,
    get = function()
      local r = M.RuleData()
      if not r then return nil end
      local h = hi
      if type(hi) == "function" then h = hi(r) end
      return r[idx], lo, h
    end,
    set = function(v) if M.rule then P.SetRule(M.rule, field, tostring(v)) end end})
end

function M.BuildRules(p)
  local cats = function()
    local t = {{"All categories", "all"}}
    for i = 1, table.getn(M.CATORDER) do table.insert(t, {M.CATS[M.CATORDER[i]], M.CATORDER[i]}) end
    return t
  end
  M.dropdown(p, 10, -10, 110, "Show", cats, function() return M.filterCat end, function(v) M.filterCat = v end)
  local s = CreateFrame("EditBox", "PhysicsMenuRuleSearch", p, "InputBoxTemplate")
  s:SetWidth(70) s:SetHeight(20) s:SetAutoFocus(false)
  s:SetPoint("TOPLEFT", p, "TOPLEFT", 150, -26)
  local sl = p:CreateFontString(nil, "OVERLAY", "GameFontNormalSmall")
  sl:SetPoint("BOTTOMLEFT", s, "TOPLEFT", -4, 2) sl:SetText("Find")
  s:SetScript("OnTextChanged", function() M.search = string.lower(this:GetText() or "") M.UpdateRuleList() end)
  s:SetScript("OnEnterPressed", function() this:ClearFocus() end)
  s:SetScript("OnEscapePressed", function() this:SetText("") this:ClearFocus() end)
  M.tip(s, "Find", "Show only rules whose name contains this.")

  local sf = CreateFrame("ScrollFrame", "PhysicsMenuRuleScroll", p, "FauxScrollFrameTemplate")
  sf:SetPoint("TOPLEFT", p, "TOPLEFT", 10, -58)
  sf:SetWidth(200) sf:SetHeight(M.ROWS * 18)
  sf:SetScript("OnVerticalScroll", function() FauxScrollFrame_OnVerticalScroll(18, M.UpdateRuleList) end)
  M.ruleScroll = sf
  M.ruleRows = {}
  for i = 1, M.ROWS do
    local row = CreateFrame("Button", "PhysicsMenuRuleRow" .. i, p)
    row:SetWidth(200) row:SetHeight(18)
    row:SetPoint("TOPLEFT", p, "TOPLEFT", 10, -58 - (i - 1) * 18)
    row:SetFrameLevel(sf:GetFrameLevel() + 2)
    row:SetHighlightTexture("Interface\\QuestFrame\\UI-QuestTitleHighlight")
    local sel = row:CreateTexture(nil, "BACKGROUND")
    sel:SetAllPoints(row) sel:SetTexture(1, 0.82, 0, 0.2) sel:Hide()
    row.sel = sel
    local c = CreateFrame("CheckButton", "PhysicsMenuRuleRow" .. i .. "Check", row, "UICheckButtonTemplate")
    c:SetWidth(18) c:SetHeight(18)
    c:SetPoint("LEFT", row, "LEFT", 0, 0)
    c:SetScript("OnClick", function()
      local r = this:GetParent().rule
      if r then P.SetRule(r, "enabled", this:GetChecked() and "1" or "0") M.dirty = true M.Refresh() end
    end)
    row.check = c
    local t = row:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
    t:SetPoint("LEFT", c, "RIGHT", 2, 0) t:SetWidth(178) t:SetJustifyH("LEFT")
    row.text = t
    row:SetScript("OnClick", function() M.rule = this.rule M.Refresh() end)
    row:EnableMouseWheel(true)
    row:SetScript("OnMouseWheel", function()
      local sb = getglobal("PhysicsMenuRuleScrollScrollBar")
      sb:SetValue(sb:GetValue() - arg1 * 18 * 3)
    end)
    M.ruleRows[i] = row
  end
  M.ruleCount = M.label(p, 14, -58 - M.ROWS * 18 - 6, "", "GameFontDisableSmall")

  -- editor for the selected rule
  local e = CreateFrame("Frame", nil, p)
  e:SetPoint("TOPLEFT", p, "TOPLEFT", 246, 0)
  e:SetWidth(310) e:SetHeight(400)
  M.editor = e
  M.liveLabel(e, 4, -8, "GameFontHighlightLarge", function() local r = M.RuleData() return r and r[1] or "" end, 300)
  M.check(e, 0, -30, "On", nil, "Turn this rule on or off.",
    function(on) if M.rule then P.SetRule(M.rule, "enabled", on and "1" or "0") M.UpdateRuleList() end end,
    function() local r = M.RuleData() return r and r[4] end)
  M.check(e, 110, -30, "Children move with it", nil,
    "On: the bone's child bones move with it (a whole ponytail). Off: only this bone (bellies, sibling tails).",
    function(on) if M.rule then P.SetRule(M.rule, "children", on and "1" or "0") end end,
    function() local r = M.RuleData() return r and r[10] end)
  M.dropdown(e, 4, -66, 110, "Category", function()
    local t = {}
    for i = 1, table.getn(M.CATORDER) do table.insert(t, {M.CATS[M.CATORDER[i]], M.CATORDER[i]}) end
    return t
  end, function() local r = M.RuleData() return r and r[2] end,
    function(v) if M.rule then P.SetRule(M.rule, "category", v) end end, "Which category's switches and multipliers apply.")
  M.dropdown(e, 164, -66, 110, "Mode", function() return {{"Spring (wobble)", "spring"}, {"Chain (swing)", "chain"}} end,
    function() local r = M.RuleData() return r and r[3] end,
    function(v) if M.rule then P.SetRule(M.rule, "mode", v) end end,
    "Spring: the bone wobbles around its rest place (chests, bellies). Chain: it swings from its root (hair, tails, ears).")
  M.ruleSlider(e, -128, "Stiffness (Hz)", "stiffness", 5, 0.5, 20, 0.1, "How fast the bone springs back.")
  M.ruleSlider(e, -170, "Damping", "damping", 6, 0, 1.5, 0.01, "1 = no overshoot; lower wobbles longer.")
  M.ruleSlider(e, -212, "Strength", "strength", 7, 0, 3, 0.05, "How far the bone moves.")
  M.ruleSlider(e, -254, "Max offset", "maxOffset", 8, 0, function(r) if r[3] == "chain" then return 1.5 end return 0.5 end,
    0.01, "Spring: the most it can move, in yards. Chain: the largest swing angle, in radians.")
  M.ruleSlider(e, -296, "Gravity", "gravity", 9, 0, 3, 0.05, "Extra sag pulling down while moving.")
  M.edit(e, 60, -322, 236, "Models", function() local r = M.RuleData() return r and r[11] end,
    function(t) if M.rule then P.SetRule(M.rule, "models", t) end end,
    "Model paths this rule is for (parts of the path, comma separated; * = any). Press Enter to apply.")
  M.edit(e, 60, -346, 236, "Bones", function() local r = M.RuleData() return r and r[12] end,
    function(t) if M.rule then P.SetRule(M.rule, "bones", t) end end,
    "Bone numbers, comma separated; 9:0.5 moves bone 9 half as much, 0 turns it off. Press Enter to apply.")
  M.button(e, 4, -374, 100, "Bone picker", function() if M.bones:IsShown() then M.bones:Hide() else M.bones:Show() M.RefreshBones() end end,
    "List the bones of your target (or you): click a name to kick that bone, tick it to add it to this rule.")
  M.button(e, 110, -374, 70, "Test", M.Test, "Kick this rule's bones on your target (or you) to see them move.")
end

function M.UpdateRuleList()
  if not M.ruleRows then return end
  local list = {}
  local n = P.Rules() or 0
  for i = 1, n do
    local name, cat, mode, en = P.Rule(i)
    if name and (M.filterCat == "all" or cat == M.filterCat) and
       (M.search == "" or string.find(string.lower(name), M.search, 1, true)) then
      table.insert(list, {i, name, cat, en})
    end
  end
  local total = table.getn(list)
  FauxScrollFrame_Update(M.ruleScroll, total, M.ROWS, 18)
  local off = FauxScrollFrame_GetOffset(M.ruleScroll)
  for r = 1, M.ROWS do
    local row = M.ruleRows[r]
    local e = list[r + off]
    if e then
      row.rule = e[1]
      local t = e[2]
      if M.filterCat == "all" then t = t .. " |cff808080" .. e[3] .. "|r" end
      row.text:SetText(t)
      if e[4] then row.check:SetChecked(1) else row.check:SetChecked(nil) end
      if e[1] == M.rule then row.sel:Show() else row.sel:Hide() end
      row:Show()
    else
      row.rule = nil
      row:Hide()
    end
  end
  M.ruleCount:SetText(total .. " of " .. n .. " rules")
end

-- The model of the target, or yours.
function M.TestModel()
  local src = M.boneSource == "target" and P.UnitModel("target") or nil
  return src or P.UnitModel("player")
end

function M.Test()
  local path = M.TestModel()
  if not path then M.print("no model to test on.") return end
  local toks, set = M.RuleBones()
  local n = 0
  for b in pairs(set) do
    P.Poke(path, b, 1.2, 1.2, 1.5)
    n = n + 1
  end
  if n == 0 then M.print("this rule lists no bone numbers to kick.") end
end

-- ------------------------------------------------------------------ bone picker
M.BONEROWS = 16
function M.BuildBones()
  local b = CreateFrame("Frame", "PhysicsMenuBones", M.frame)
  b:SetWidth(260) b:SetHeight(560)
  b:SetPoint("TOPLEFT", M.frame, "TOPRIGHT", -8, -20)
  b:SetBackdrop(M.backdrop)
  b:EnableMouse(true)
  b:Hide()
  M.bones = b
  M.label(b, 18, -16, "Bone picker")
  local close = CreateFrame("Button", "PhysicsMenuBonesClose", b, "UIPanelCloseButton")
  close:SetPoint("TOPRIGHT", b, "TOPRIGHT", -4, -4)
  M.button(b, 16, -38, 70, "Target", function() M.boneSource = "target" M.RefreshBones() end, "Show your target's bones.")
  M.button(b, 90, -38, 50, "Me", function() M.boneSource = "player" M.RefreshBones() end, "Show your own bones.")
  b.model = M.label(b, 18, -66, "", "GameFontHighlightSmall")
  b.model:SetWidth(226)
  b.warn = M.label(b, 18, -80, "", "GameFontRedSmall")
  b.warn:SetWidth(226)

  local sf = CreateFrame("ScrollFrame", "PhysicsMenuBoneScroll", b, "FauxScrollFrameTemplate")
  sf:SetPoint("TOPLEFT", b, "TOPLEFT", 16, -108)
  sf:SetWidth(206) sf:SetHeight(M.BONEROWS * 19)
  sf:SetScript("OnVerticalScroll", function() FauxScrollFrame_OnVerticalScroll(19, M.RefreshBones) end)
  b.scroll = sf
  b.rows = {}
  for i = 1, M.BONEROWS do
    local row = CreateFrame("Button", "PhysicsMenuBoneRow" .. i, b)
    row:SetWidth(206) row:SetHeight(19)
    row:SetPoint("TOPLEFT", b, "TOPLEFT", 16, -108 - (i - 1) * 19)
    row:SetFrameLevel(sf:GetFrameLevel() + 2)
    row:SetHighlightTexture("Interface\\QuestFrame\\UI-QuestTitleHighlight")
    local c = CreateFrame("CheckButton", "PhysicsMenuBoneRow" .. i .. "Check", row, "UICheckButtonTemplate")
    c:SetWidth(18) c:SetHeight(18)
    c:SetPoint("LEFT", row, "LEFT", 0, 0)
    c:SetScript("OnClick", function()
      local on = this:GetChecked() and true or false
      if M.tab == "detail" then M.ToggleDetailBone(this:GetParent().bone, on) else M.ToggleBone(this:GetParent().bone, on) end
    end)
    M.tip(c, "In this rule", "Tick to add the bone to the selected rule (Rules tab) or detail rule (Detail tab); untick to take it out.")
    row.check = c
    local t = row:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
    t:SetPoint("LEFT", c, "RIGHT", 2, 0) t:SetWidth(184) t:SetJustifyH("LEFT")
    row.text = t
    local sel = row:CreateTexture(nil, "BACKGROUND")
    sel:SetAllPoints(row) sel:SetTexture(1, 0.82, 0, 0.2) sel:Hide()
    row.sel = sel
    row:SetScript("OnClick", function()
      local path = M.bones.path
      if path and this.bone then P.Poke(path, this.bone, 1.2, 1.2, 1.5) end
      M.pickBone = this.bone
      M.RefreshBones()
    end)
    row:EnableMouseWheel(true)
    row:SetScript("OnMouseWheel", function()
      local sb = getglobal("PhysicsMenuBoneScrollScrollBar")
      sb:SetValue(sb:GetValue() - arg1 * 19 * 3)
    end)
    b.rows[i] = row
  end
  local y = -108 - M.BONEROWS * 19
  b.size = M.slider(b, 22, y - 26, 214, "Size", nil, {step = 0.01, lowText = "0.5", highText = "2",
    help = "Make the selected bone bigger or smaller (only on your screen). 1 = normal. It goes into the size rule \"Sizes <model>\" (Advanced > Sizes), with the bone's children.",
    get = function()
      if not M.bones.path or not M.pickBone then return nil end
      return P.BoneSize(M.bones.path, M.pickBone), 0.5, 2
    end,
    set = function(v)
      if M.bones.path and M.pickBone then P.BoneSize(M.bones.path, M.pickBone, v) end
      M.RefreshBones(true)
      M.UpdateSizeList()
    end})
  b.sizeLabel = M.label(b, 18, y - 6, "", "GameFontNormalSmall")
  local hint = M.label(b, 18, y - 62,
    "Click a bone's name to kick it, see what moves, and pick it for Size. Tick it to add it to the selected rule. The number of vertices a bone moves is on the right.",
    "GameFontDisableSmall")
  hint:SetWidth(226)
end

function M.RefreshBones(keepSlider)
  local b = M.bones
  if not b or not b:IsShown() then return end
  local path = M.TestModel()
  b.path = path
  b.list = {}
  b.warn:SetText("")
  if not path then
    b.model:SetText("No model: target a character or creature.")
  else
    local short = string.gsub(path, "^.*\\", "")
    b.model:SetText((M.boneSource == "target" and P.UnitModel("target") and "Target: " or "You: ") .. short)
    local p, count, list = P.Bones(path)
    if list then
      for bone, parent, verts in string.gfind(list, "(%d+):(%-?%d+):(%d+)") do
        table.insert(b.list, {tonumber(bone), tonumber(parent), tonumber(verts)})
      end
    end
    local forDetail = M.tab == "detail"
    local r = M.RuleData()
    local models = r and r[11]
    if forDetail then
      r = M.DetailData()
      models = r and r[6]
    end
    if r then
      local match = false
      local lp = string.lower(path)
      for f in string.gfind(models or "", "[^,]+") do
        f = string.lower(M.trim(f))
        if f == "*" or string.find(lp, f, 1, true) then match = true end
      end
      if not match then b.warn:SetText("Not one of this rule's models, so ticked bones won't move it.") end
    else
      b.warn:SetText(forDetail and "Select a detail rule to tick bones into it." or "Select a rule to tick bones into it.")
    end
  end
  local toks, set = M.RuleBones()
  local canTick = M.rule
  if M.tab == "detail" then set, canTick = M.DetailBones(), M.detail end
  local total = table.getn(b.list)
  FauxScrollFrame_Update(b.scroll, total, M.BONEROWS, 19)
  local off = FauxScrollFrame_GetOffset(b.scroll)
  for i = 1, M.BONEROWS do
    local row = b.rows[i]
    local e = b.list[i + off]
    if e then
      row.bone = e[1]
      local t = "Bone " .. e[1]
      if e[2] >= 0 then t = t .. "  |cff808080< " .. e[2] .. "|r" end
      if e[3] > 0 then t = t .. "  |cffffd100" .. e[3] .. "|r" end
      local sz = P.BoneSize(b.path, e[1])
      if sz and math.abs(sz - 1) > 0.001 then t = t .. "  |cff88ccffx" .. M.fmt(sz) .. "|r" end
      row.text:SetText(t)
      if e[1] == M.pickBone then row.sel:Show() else row.sel:Hide() end
      if set[e[1]] then row.check:SetChecked(1) else row.check:SetChecked(nil) end
      if canTick then row.check:Enable() else row.check:Disable() end
      row:Show()
    else
      row.bone = nil
      row:Hide()
    end
  end
  if M.pickBone and b.path then
    b.sizeLabel:SetText("Bone " .. M.pickBone .. " selected")
    b.size:Show()
    if not keepSlider then b.size:Refresh() end
  else
    b.sizeLabel:SetText("Click a bone to change its size.")
    b.size:Hide()
  end
end

-- ------------------------------------------------------------------ Advanced: Sizes
M.SIZEROWS = 14
function M.ScaleData()
  if not M.scale then return nil end
  local r = {P.Scale(M.scale)}
  if not r[1] then return nil end
  return r
end

function M.BuildSizes(p)
  M.check(p, 10, -10, "Size rules on", "general.sizes")
  M.button(p, 10, -40, 70, "New", function()
    local path = M.TestModel()
    local dir = path and string.gsub(string.lower(path), "[^\\]*$", "") or "*"
    M.scale = P.AddScale("New size rule", dir)
    M.dirty = true
    M.Refresh()
  end, "Add a size rule for your target's model (or yours). The bone picker's Size slider also makes one.")
  M.button(p, 84, -40, 70, "Delete", function()
    if M.scale then P.DeleteScale(M.scale) M.scale = nil M.dirty = true M.Refresh() end
  end, "Delete the selected size rule.")

  local sf = CreateFrame("ScrollFrame", "PhysicsMenuSizeScroll", p, "FauxScrollFrameTemplate")
  sf:SetPoint("TOPLEFT", p, "TOPLEFT", 10, -70)
  sf:SetWidth(200) sf:SetHeight(M.SIZEROWS * 18)
  sf:SetScript("OnVerticalScroll", function() FauxScrollFrame_OnVerticalScroll(18, M.UpdateSizeList) end)
  M.sizeScroll = sf
  M.sizeRows = {}
  for i = 1, M.SIZEROWS do
    local row = CreateFrame("Button", "PhysicsMenuSizeRow" .. i, p)
    row:SetWidth(200) row:SetHeight(18)
    row:SetPoint("TOPLEFT", p, "TOPLEFT", 10, -70 - (i - 1) * 18)
    row:SetFrameLevel(sf:GetFrameLevel() + 2)
    row:SetHighlightTexture("Interface\\QuestFrame\\UI-QuestTitleHighlight")
    local sel = row:CreateTexture(nil, "BACKGROUND")
    sel:SetAllPoints(row) sel:SetTexture(1, 0.82, 0, 0.2) sel:Hide()
    row.sel = sel
    local c = CreateFrame("CheckButton", "PhysicsMenuSizeRow" .. i .. "Check", row, "UICheckButtonTemplate")
    c:SetWidth(18) c:SetHeight(18)
    c:SetPoint("LEFT", row, "LEFT", 0, 0)
    c:SetScript("OnClick", function()
      local r = this:GetParent().scale
      if r then P.SetScale(r, "enabled", this:GetChecked() and "1" or "0") M.dirty = true M.Refresh() end
    end)
    row.check = c
    local t = row:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
    t:SetPoint("LEFT", c, "RIGHT", 2, 0) t:SetWidth(178) t:SetJustifyH("LEFT")
    row.text = t
    row:SetScript("OnClick", function() M.scale = this.scale M.Refresh() end)
    M.sizeRows[i] = row
  end
  M.sizeEmpty = M.label(p, 14, -76, "No size rules yet. Use the bone picker's Size slider (Rules tab), or New.",
    "GameFontDisableSmall")
  M.sizeEmpty:SetWidth(200)

  local e = CreateFrame("Frame", nil, p)
  e:SetPoint("TOPLEFT", p, "TOPLEFT", 246, 0)
  e:SetWidth(310) e:SetHeight(400)
  M.sizeEditor = e
  M.edit(e, 50, -12, 246, "Name", function() local r = M.ScaleData() return r and r[1] end,
    function(t) if M.scale then P.SetScale(M.scale, "name", t) end end, "The rule's name. Press Enter to apply.")
  M.check(e, 0, -40, "On", nil, "Turn this size rule on or off.",
    function(on) if M.scale then P.SetScale(M.scale, "enabled", on and "1" or "0") M.UpdateSizeList() end end,
    function() local r = M.ScaleData() return r and r[3] end)
  M.check(e, 110, -40, "Children grow with it", nil,
    "On: the bone's child bones are scaled with it (a whole tail or ponytail). Off: only this bone.",
    function(on) if M.scale then P.SetScale(M.scale, "children", on and "1" or "0") end end,
    function() local r = M.ScaleData() return r and r[4] end)
  M.dropdown(e, 4, -76, 110, "Category", function()
    local t = {}
    for i = 1, table.getn(M.CATORDER) do table.insert(t, {M.CATS[M.CATORDER[i]], M.CATORDER[i]}) end
    return t
  end, function() local r = M.ScaleData() return r and r[2] end,
    function(v) if M.scale then P.SetScale(M.scale, "category", v) end end,
    "The category's whose-models setting (Body tab) applies to this rule too.")
  M.edit(e, 50, -132, 246, "Models", function() local r = M.ScaleData() return r and r[5] end,
    function(t) if M.scale then P.SetScale(M.scale, "models", t) end end,
    "Model paths this rule is for (parts of the path, comma separated; * = any). Press Enter to apply.")
  M.edit(e, 50, -158, 246, "Bones", function() local r = M.ScaleData() return r and r[6] end,
    function(t) if M.scale then P.SetScale(M.scale, "bones", t) end end,
    "Bone:size pairs, comma separated: 9:1.2 makes bone 9 20% bigger (0.5 to 2). 9:1.2x1x0.9 sizes it forward x side x up. Press Enter to apply.")
  M.label(e, 4, -190, "Sizes change only how models look on your screen. Things attached to a resized bone (helmets, weapons) resize with it.",
    "GameFontDisableSmall"):SetWidth(296)
end

function M.UpdateSizeList()
  if not M.sizeRows then return end
  local n = P.Scales() or 0
  FauxScrollFrame_Update(M.sizeScroll, n, M.SIZEROWS, 18)
  local off = FauxScrollFrame_GetOffset(M.sizeScroll)
  for r = 1, M.SIZEROWS do
    local row = M.sizeRows[r]
    local i = r + off
    local name, cat, en = P.Scale(i)
    if name and i <= n then
      row.scale = i
      row.text:SetText(name .. " |cff808080" .. cat .. "|r")
      if en then row.check:SetChecked(1) else row.check:SetChecked(nil) end
      if i == M.scale then row.sel:Show() else row.sel:Hide() end
      row:Show()
    else
      row.scale = nil
      row:Hide()
    end
  end
  if n == 0 then M.sizeEmpty:Show() else M.sizeEmpty:Hide() end
  if M.scale and M.scale > n then M.scale = nil end
  if M.scale then M.sizeEditor:Show() else M.sizeEditor:Hide() end
end

-- ------------------------------------------------------------------ Advanced: Detail (mesh subdivision)
M.DETAILROWS = 12
function M.DetailData()
  if not M.detail then return nil end
  local r = {P.Detail(M.detail)}
  if not r[1] then return nil end
  return r
end

-- The selected detail rule's bones as a set (bone number -> true).
function M.DetailBones()
  local r = M.DetailData()
  local set = {}
  if r then
    for t in string.gfind(r[7] or "", "%d+") do set[tonumber(t)] = true end
  end
  return set
end

function M.ToggleDetailBone(bone, on)
  if not M.detail then return end
  local set = M.DetailBones()
  set[bone] = on or nil
  local out = {}
  for b in pairs(set) do table.insert(out, b) end
  table.sort(out)
  P.SetDetail(M.detail, "bones", table.concat(out, ","))
  M.dirty = true
  M.Refresh()
end

function M.BuildDetail(p)
  M.check(p, 10, -10, "Mesh detail rules on", "general.detail")
  M.button(p, 10, -40, 70, "New", function()
    local path = M.TestModel()
    local dir = path and string.gsub(string.lower(path), "[^\\]*$", "") or "*"
    M.detail = P.AddDetail("New detail rule", dir)
    M.dirty = true
    M.Refresh()
  end, "Add a detail rule for your target's model (or yours): the whole model, level 1, smooth.")
  M.button(p, 84, -40, 70, "Delete", function()
    if M.detail then P.DeleteDetail(M.detail) M.detail = nil M.dirty = true M.Refresh() end
  end, "Delete the selected detail rule.")
  M.button(p, 158, -40, 52, "View", function() M.Viewer(true, P.UnitModel("target") and "target" or "player") end,
    "Open the model viewer (/physics view) on your target (or you), with wire lines: yellow faces are new.")

  local sf = CreateFrame("ScrollFrame", "PhysicsMenuDetailScroll", p, "FauxScrollFrameTemplate")
  sf:SetPoint("TOPLEFT", p, "TOPLEFT", 10, -70)
  sf:SetWidth(200) sf:SetHeight(M.DETAILROWS * 18)
  sf:SetScript("OnVerticalScroll", function() FauxScrollFrame_OnVerticalScroll(18, M.UpdateDetailList) end)
  M.detailScroll = sf
  M.detailRows = {}
  for i = 1, M.DETAILROWS do
    local row = CreateFrame("Button", "PhysicsMenuDetailRow" .. i, p)
    row:SetWidth(200) row:SetHeight(18)
    row:SetPoint("TOPLEFT", p, "TOPLEFT", 10, -70 - (i - 1) * 18)
    row:SetFrameLevel(sf:GetFrameLevel() + 2)
    row:SetHighlightTexture("Interface\\QuestFrame\\UI-QuestTitleHighlight")
    local sel = row:CreateTexture(nil, "BACKGROUND")
    sel:SetAllPoints(row) sel:SetTexture(1, 0.82, 0, 0.2) sel:Hide()
    row.sel = sel
    local c = CreateFrame("CheckButton", "PhysicsMenuDetailRow" .. i .. "Check", row, "UICheckButtonTemplate")
    c:SetWidth(18) c:SetHeight(18)
    c:SetPoint("LEFT", row, "LEFT", 0, 0)
    c:SetScript("OnClick", function()
      local r = this:GetParent().rule
      if r then P.SetDetail(r, "enabled", this:GetChecked() and "1" or "0") M.dirty = true M.Refresh() end
    end)
    row.check = c
    local t = row:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
    t:SetPoint("LEFT", c, "RIGHT", 2, 0) t:SetWidth(178) t:SetJustifyH("LEFT")
    row.text = t
    row:SetScript("OnClick", function() M.detail = this.rule M.Refresh() end)
    M.detailRows[i] = row
  end
  M.detailEmpty = M.label(p, 14, -76, "No detail rules yet. New makes one for your target's model (or yours).",
    "GameFontDisableSmall")
  M.detailEmpty:SetWidth(200)
  M.detailStats = {}
  M.detailTotals = M.liveLabel(p, 10, -300, "GameFontNormalSmall", function()
    local one, all = P.DetailInfo("")
    return "In use: " .. (all or "")
  end, 210)
  table.insert(M.detailStats, M.detailTotals)
  -- rules apply a moment after a change (one model type per quarter second): keep the stats fresh
  p:SetScript("OnUpdate", function()
    this.t = (this.t or 0) + arg1
    if this.t < 0.5 then return end
    this.t = 0
    for i = 1, table.getn(M.detailStats) do M.detailStats[i]:Refresh() end
  end)

  local e = CreateFrame("Frame", nil, p)
  e:SetPoint("TOPLEFT", p, "TOPLEFT", 246, 0)
  e:SetWidth(310) e:SetHeight(400)
  M.detailEditor = e
  M.edit(e, 50, -12, 246, "Name", function() local r = M.DetailData() return r and r[1] end,
    function(t) if M.detail then P.SetDetail(M.detail, "name", t) end end, "The rule's name. Press Enter to apply.")
  M.check(e, 0, -40, "On", nil, "Turn this detail rule on or off.",
    function(on) if M.detail then P.SetDetail(M.detail, "enabled", on and "1" or "0") M.UpdateDetailList() end end,
    function() local r = M.DetailData() return r and r[2] end)
  M.check(e, 70, -40, "Smooth", nil,
    "On: rounds the shape off (Loop subdivision). Off: only splits the triangles, so the shape stays the same.",
    function(on) if M.detail then P.SetDetail(M.detail, "smooth", on and "1" or "0") end end,
    function() local r = M.DetailData() return r and r[4] end)
  M.check(e, 160, -40, "Bones' children too", nil,
    "On: faces near the listed bones' child bones are refined too (a whole ponytail from its first bone).",
    function(on) if M.detail then P.SetDetail(M.detail, "children", on and "1" or "0") end end,
    function() local r = M.DetailData() return r and r[5] end)
  M.slider(e, 8, -86, 286, "Level", nil, {step = 1, lowText = "0", highText = "2",
    help = "How many times each triangle is split in four. 1 = 4x the triangles where it applies, 2 = 16x. 0 = off.",
    get = function() local r = M.DetailData() return r and r[3], 0, 2 end,
    set = function(v) if M.detail then P.SetDetail(M.detail, "level", tostring(math.floor(v + 0.5))) end end})
  M.edit(e, 50, -124, 246, "Models", function() local r = M.DetailData() return r and r[6] end,
    function(t) if M.detail then P.SetDetail(M.detail, "models", t) end end,
    "Model paths this rule is for (parts of the path, comma separated). Press Enter to apply.")
  M.edit(e, 50, -150, 246, "Bones", function() local r = M.DetailData() return r and r[7] end,
    function(t) if M.detail then P.SetDetail(M.detail, "bones", t) end end,
    "Refine only faces near these bones (comma separated numbers). Empty = the whole model. The bone picker ticks bones in here. Press Enter to apply.")
  M.edit(e, 50, -176, 246, "Geosets", function() local r = M.DetailData() return r and r[8] end,
    function(t) if M.detail then P.SetDetail(M.detail, "geosets", t) end end,
    "Only these geosets (submesh ids: 0 body, 1-99 hair styles, 401 gloves, 501 boots and so on; the model viewer lists the visible ones). Empty = all. Press Enter to apply.")
  M.button(e, 4, -206, 100, "Bone picker", function()
    if M.bones:IsShown() then M.bones:Hide() else M.bones:Show() M.RefreshBones() end
  end, "Pick the bones to refine around from your target's (or your) skeleton.")
  local ruleStats = M.liveLabel(e, 4, -238, "GameFontHighlightSmall", function()
    local r = M.DetailData()
    if not r then return "" end
    local first = string.gsub(r[6] or "", ",.*", "")
    local one = P.DetailInfo(M.trim(first))
    return "This rule: " .. (one or "")
  end, 296)
  table.insert(M.detailStats, ruleStats)
  M.label(e, 4, -290,
    "Every character or creature that uses the same model file shares one mesh, so a rule changes all of them, not only nearby ones. More triangles cost drawing time for each one on screen. A model keeps under about 21,800 triangles: whole-model rules refine the body first and leave out geosets that don't fit.",
    "GameFontDisableSmall"):SetWidth(296)
end

function M.UpdateDetailList()
  if not M.detailRows then return end
  local n = P.Details() or 0
  FauxScrollFrame_Update(M.detailScroll, n, M.DETAILROWS, 18)
  local off = FauxScrollFrame_GetOffset(M.detailScroll)
  for r = 1, M.DETAILROWS do
    local row = M.detailRows[r]
    local i = r + off
    local name, en, level = P.Detail(i)
    if name and i <= n then
      row.rule = i
      row.text:SetText(name .. " |cff808080level " .. level .. "|r")
      if en then row.check:SetChecked(1) else row.check:SetChecked(nil) end
      if i == M.detail then row.sel:Show() else row.sel:Hide() end
      row:Show()
    else
      row.rule = nil
      row:Hide()
    end
  end
  if n == 0 then M.detailEmpty:Show() else M.detailEmpty:Hide() end
  if M.detail and M.detail > n then M.detail = nil end
  if M.detail then M.detailEditor:Show() else M.detailEditor:Hide() end
end

-- ------------------------------------------------------------------ Advanced: Plants, Grass, Performance
function M.BuildPlants(p)
  M.check(p, 10, -10, "Bushes and plants bend", "general.foliage")
  M.check(p, 250, -10, "Only my character pushes plants", "foliage.playerOnly")
  M.slider(p, 20, -66, 240, "Reach (yards)", "foliage.radius")
  M.slider(p, 20, -116, 240, "Push", "foliage.push")
  M.slider(p, 20, -166, 240, "Stiffness (Hz)", "foliage.stiffness")
  M.slider(p, 20, -216, 240, "Damping", "foliage.damping")
  M.slider(p, 20, -266, 240, "Max bend", "foliage.maxBend")
  M.slider(p, 20, -316, 240, "Max height (yards)", "foliage.maxHeight")
  M.slider(p, 300, -66, 240, "Wind sway", "foliage.wind")
  M.slider(p, 300, -116, 240, "Wind speed", "foliage.windSpeed")
  M.slider(p, 300, -166, 240, "Wind direction", "foliage.windDir")
end

function M.BuildGrass(p)
  M.check(p, 10, -10, "Grass bends", "general.grass")
  M.slider(p, 20, -66, 240, "Reach (yards)", "grass.radius")
  M.slider(p, 20, -116, 240, "Push", "grass.push")
  M.slider(p, 20, -166, 240, "Stiffness (Hz)", "grass.stiffness")
  M.slider(p, 300, -66, 240, "Damping", "grass.damping")
  M.slider(p, 300, -116, 240, "Max bend", "grass.maxBend")
end

function M.BuildPerformance(p)
  M.dropdown(p, 10, -10, 150, "Performance profile", M.ProfileItems, M.ProfileMode, function(v) P.Profile(v) end,
    "Auto picks Raid & Battleground in raids, battlegrounds and raid groups, City in the capitals, and Normal elsewhere.")
  M.liveLabel(p, 210, -20, "GameFontHighlightSmall", M.ProfileNow, 340)
  M.label(p, 210, -36, "The settings on this page are kept per profile: changes go into the profile in use now.",
    "GameFontDisableSmall"):SetWidth(340)
  M.label(p, 10, -74, "Whose models jiggle")
  M.check(p, 14, -92, "You", "who.self")
  M.check(p, 134, -92, "Your group", "who.group")
  M.check(p, 274, -92, "Other players", "who.players")
  M.check(p, 414, -92, "NPCs", "who.npcs")
  M.liveLabel(p, 18, -120, "GameFontDisableSmall", function()
    local n, a, b, c, d = P.Who()
    return string.format("In view now: %d you, %d group, %d other players, %d NPCs", a or 0, b or 0, c or 0, d or 0)
  end, 520)
  M.slider(p, 20, -166, 240, "Characters at once", "general.maxModels")
  M.slider(p, 300, -166, 240, "Distance (yards)", "general.distance")
  M.check(p, 14, -206, "Only my character pushes plants", "foliage.playerOnly")
  M.check(p, 14, -232, "A raid group counts as Raid", "profiles.raidGroups")
  M.label(p, 10, -276, "Menu")
  M.check(p, 14, -294, "Minimap button", "menu.minimap", "Show the Physics button on the minimap (/physics always works).")
end

-- ------------------------------------------------------------------ window
function M.SetMode(adv)
  M.advanced = adv
  for k, pg in pairs(M.pages) do pg:Hide() end
  for i = 1, table.getn(M.tabs) do if adv then M.tabs[i]:Show() else M.tabs[i]:Hide() end end
  if adv then
    M.ShowTab(M.tab or "body")
    M.modeBtn:SetText("Simple")
  else
    M.pages.simple:Show()
    M.modeBtn:SetText("Advanced")
    M.bones:Hide()
  end
end

function M.ShowTab(name)
  M.tab = name
  for k, pg in pairs(M.pages) do if k == name then pg:Show() else pg:Hide() end end
  for i = 1, table.getn(M.tabs) do
    if M.tabs[i].page == name then M.tabs[i]:LockHighlight() else M.tabs[i]:UnlockHighlight() end
  end
  if name ~= "rules" and name ~= "detail" then M.bones:Hide() end
  M.RefreshBones()
end

function M.Build()
  local f = CreateFrame("Frame", "PhysicsMenuFrame", UIParent)
  M.frame = f
  f:SetWidth(590) f:SetHeight(520)
  f:SetPoint("CENTER", UIParent, "CENTER", -120, 40)
  f:SetBackdrop(M.backdrop)
  f:SetFrameStrata("HIGH")
  f:SetToplevel(true)
  f:EnableMouse(true)
  f:SetMovable(true)
  f:RegisterForDrag("LeftButton")
  f:SetScript("OnDragStart", function() this:StartMoving() end)
  f:SetScript("OnDragStop", function() this:StopMovingOrSizing() end)
  f:Hide()
  table.insert(UISpecialFrames, "PhysicsMenuFrame")

  local hdr = f:CreateTexture(nil, "ARTWORK")
  hdr:SetTexture("Interface\\DialogFrame\\UI-DialogBox-Header")
  hdr:SetWidth(300) hdr:SetHeight(64)
  hdr:SetPoint("TOP", f, "TOP", 0, 12)
  local title = f:CreateFontString(nil, "OVERLAY", "GameFontNormal")
  title:SetPoint("TOP", hdr, "TOP", 0, -14)
  title:SetText("Physics " .. (P.Version or ""))
  local close = CreateFrame("Button", "PhysicsMenuClose", f, "UIPanelCloseButton")
  close:SetPoint("TOPRIGHT", f, "TOPRIGHT", -6, -6)
  M.modeBtn = M.button(f, -40, -14, 90, "Advanced", function()
    local adv = not M.advanced
    P.Set("menu.advanced", adv and 1 or 0)
    M.SetMode(adv)
  end, "Simple: the main switches. Advanced: every number, every rule and the bone picker.", "TOPRIGHT")

  M.pages = {}
  local function page(key, top)
    local p = CreateFrame("Frame", nil, f)
    p:SetPoint("TOPLEFT", f, "TOPLEFT", 16, top)
    p:SetWidth(558) p:SetHeight(400)
    p:Hide()
    M.pages[key] = p
    return p
  end
  M.tabs = {}
  local tabs = {{"body", "Body"}, {"rules", "Rules"}, {"sizes", "Sizes"}, {"detail", "Detail"}, {"plants", "Plants"},
                {"grass", "Grass"}, {"perf", "Performance"}}
  for i = 1, table.getn(tabs) do
    local key = tabs[i][1]
    local t = M.button(f, 18 + (i - 1) * 79, -40, 77, tabs[i][2], function() M.ShowTab(key) end)
    t.page = key
    M.tabs[i] = t
  end

  M.BuildSimple(page("simple", -44))
  M.BuildBody(page("body", -70))
  M.BuildRules(page("rules", -70))
  M.BuildPlants(page("plants", -70))
  M.BuildGrass(page("grass", -70))
  M.BuildPerformance(page("perf", -70))
  M.BuildSizes(page("sizes", -70))
  M.BuildDetail(page("detail", -70))
  M.BuildBones()

  M.button(f, 18, 16, 80, "Defaults", function() StaticPopup_Show("PHYSICS_DEFAULTS") end,
    "Reset every setting, rule and preset to the defaults.", "BOTTOMLEFT")
  M.saveBtn = M.button(f, -18, 16, 80, "Save", function()
    P.Save()
    M.dirty = nil
    f:Hide()
  end, "Write the settings to Physics.ini and close.", "BOTTOMRIGHT")
  M.cancelBtn = M.button(f, -102, 16, 80, "Cancel", function()
    if M.dirty then P.Restore() end
    M.dirty = nil
    f:Hide()
  end, "Undo every change made since the window opened, and close. (Escape does the same.)", "BOTTOMRIGHT")
  M.status = f:CreateFontString(nil, "OVERLAY", "GameFontDisableSmall")
  M.status:SetPoint("BOTTOMLEFT", f, "BOTTOMLEFT", 108, 22)

  f:SetScript("OnShow", function()
    P.Snapshot()
    M.dirty = nil
    M.SetMode((P.Get("menu.advanced") or 0) ~= 0)
    M.Refresh()
    PlaySound("igMainMenuOpen")
  end)
  f:SetScript("OnHide", function()
    if M.dirty then
      P.Restore()
      M.dirty = nil
      M.print("closed without saving: changes undone.")
    end
    M.bones:Hide()
    M.PlaceMinimap()
    PlaySound("igMainMenuClose")
  end)
  f:SetScript("OnUpdate", function()
    M.t = (M.t or 0) + arg1
    if M.t > 1 then
      M.t = 0
      M.UpdateStatus()
      for i = 1, table.getn(M.lights) do M.lights[i]:Refresh() end  -- the zone may have switched the profile
    end
  end)
end

function M.Toggle()
  if not M.frame then M.Build() end
  if M.frame:IsShown() then M.frame:Hide() else M.frame:Show() end
end

-- ------------------------------------------------------------------ minimap button
function M.BuildMinimap()
  local b = CreateFrame("Button", "PhysicsMinimapButton", Minimap)
  b:SetWidth(31) b:SetHeight(31)
  b:SetFrameStrata("MEDIUM")
  b:SetFrameLevel(8)
  b:SetHighlightTexture("Interface\\Minimap\\UI-Minimap-ZoomButton-Highlight")
  local icon = b:CreateTexture(nil, "BACKGROUND")
  icon:SetTexture("Interface\\Icons\\INV_Misc_Gear_01")
  icon:SetWidth(20) icon:SetHeight(20)
  icon:SetPoint("TOPLEFT", b, "TOPLEFT", 7, -5)
  local border = b:CreateTexture(nil, "OVERLAY")
  border:SetTexture("Interface\\Minimap\\MiniMap-TrackingBorder")
  border:SetWidth(53) border:SetHeight(53)
  border:SetPoint("TOPLEFT", b, "TOPLEFT", 0, 0)
  b:RegisterForClicks("LeftButtonUp")
  b:RegisterForDrag("LeftButton")
  b:SetScript("OnClick", function() M.Toggle() end)
  b:SetScript("OnDragStart", function() this.dragging = true end)
  b:SetScript("OnDragStop", function()
    this.dragging = nil
    if not (M.frame and M.frame:IsShown()) then P.Save() end
  end)
  b:SetScript("OnUpdate", function()
    if not this.dragging or this:GetParent() ~= Minimap then return end
    local mx, my = Minimap:GetCenter()
    local cx, cy = GetCursorPosition()
    local s = Minimap:GetEffectiveScale()
    local a = math.deg(math.atan2(cy / s - my, cx / s - mx))
    if a < 0 then a = a + 360 end
    P.Set("menu.minimapAngle", a)
    M.PlaceMinimap()
  end)
  M.tip(b, "Physics", "Click: open the settings (/physics).\nDrag: move this button.")
  M.minimap = b
  M.PlaceMinimap()
end

function M.PlaceMinimap()
  local b = M.minimap
  if not b then return end
  if (P.Get("menu.minimap") or 1) == 0 then b:Hide() return end
  b:Show()
  if b:GetParent() ~= Minimap then return end  -- a minimap button bag addon has taken it: leave it there
  local a = math.rad(P.Get("menu.minimapAngle") or 200)
  b:ClearAllPoints()
  b:SetPoint("CENTER", Minimap, "CENTER", 80 * math.cos(a), 80 * math.sin(a))
end


-- ------------------------------------------------------------------ model viewer (/physics view)
-- A full-screen model frame of the player (or target) with the mesh debug view on it. Left drag turns, right drag
-- moves, the wheel zooms; Escape closes. The buttons along the bottom toggle the debug views.
M.views = {
  {1, "Wire"}, {2, "Face normals"}, {4, "Vertex normals"}, {8, "Flipped"}, {16, "Borders"}, {32, "Weights"},
}
M.viewMask = 1 + 8
-- Sequence held while paused: 66, as Tmog's previews use (0, Stand, has variations the client swaps between).
M.pauseSeq = 66

function M.ViewerApply()
  local f = M.viewer
  if not f then return end
  f.facing = math.mod(math.mod(f.facing, 6.2832) + 6.2832, 6.2832)
  f.model:SetPosition(f.zoom, f.panX, f.panY)
  f.model:SetFacing(f.facing)
  if f.sliders then
    f.syncing = true
    for i = 1, table.getn(f.sliders) do f.sliders[i]:SetValue(f[f.sliders[i].key]) end
    f.syncing = false
  end
  for i = 1, table.getn(M.views) do
    local b = f.buttons[i]
    local on = math.mod(math.floor(M.viewMask / M.views[i][1]), 2) == 1
    b:SetText((on and "|cff40ff40" or "|cff808080") .. M.views[i][2] .. "|r")
  end
  if f.hiddenBox then f.hiddenBox:SetChecked(math.mod(math.floor(M.viewMask / 64), 2) == 1) end
  P.DebugView(f:IsShown() and M.viewMask or 0, "viewer")
end

function M.BuildViewer()
  local f = CreateFrame("Frame", "PhysicsViewer", nil)
  f:SetFrameStrata("FULLSCREEN_DIALOG")
  f:SetAllPoints(WorldFrame)
  f:EnableMouse(true)
  f:EnableMouseWheel(true)
  f:Hide()
  local bg = f:CreateTexture(nil, "BACKGROUND")
  bg:SetAllPoints(f)
  bg:SetTexture(0.12, 0.12, 0.14, 1)
  local m = CreateFrame("DressUpModel", nil, f)
  m:SetAllPoints(f)
  f.model = m
  M.viewerZoom = -3
  f.zoom, f.panX, f.panY, f.facing = M.viewerZoom, 0, 0, 0
  local info = f:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
  info:SetPoint("TOPLEFT", f, "TOPLEFT", 12, -10)
  info:SetJustifyH("LEFT")
  f.info = info
  f.buttons = {}
  for i = 1, table.getn(M.views) do
    local b = CreateFrame("Button", "PhysicsViewerButton" .. i, f, "UIPanelButtonTemplate")
    b:SetWidth(120)
    b:SetHeight(22)
    b:SetPoint("BOTTOMLEFT", f, "BOTTOMLEFT", 12 + (i - 1) * 124, 12)
    b.bit = M.views[i][1]
    b:SetScript("OnClick", function()
      local on = math.mod(math.floor(M.viewMask / this.bit), 2) == 1
      M.viewMask = M.viewMask + (on and -this.bit or this.bit)
      M.ViewerApply()
    end)
    f.buttons[i] = b
  end
  -- Pause holds the stand animation at one moment (SetSequenceTime on every model update, as Tmog's previews do);
  -- < and > step it by 50 ms.
  local pause = CreateFrame("Button", "PhysicsViewerPause", f, "UIPanelButtonTemplate")
  pause:SetWidth(90)
  pause:SetHeight(22)
  pause:SetPoint("BOTTOMLEFT", f, "BOTTOMLEFT", 12 + table.getn(M.views) * 124 + 12, 12)
  pause:SetText("Pause")
  pause:SetScript("OnClick", function() M.ViewerPause(not M.viewer.paused) end)
  f.pauseBtn = pause
  local function step(name, label, d, anchor)
    local b = CreateFrame("Button", name, f, "UIPanelButtonTemplate")
    b:SetWidth(30)
    b:SetHeight(22)
    b:SetPoint("LEFT", anchor, "RIGHT", 4, 0)
    b:SetText(label)
    b:SetScript("OnClick", function()
      M.ViewerPause(true)
      M.viewer.animTime = math.max(0, M.viewer.animTime + d)
    end)
    return b
  end
  local back = step("PhysicsViewerBack", "<", -50, pause)
  local fwd = step("PhysicsViewerFwd", ">", 50, back)
  m.animTime = 0
  f.animTime = 0
  m:SetScript("OnUpdateModel", function()
    if M.viewer.paused then this:SetSequenceTime(M.pauseSeq, M.viewer.animTime) end
  end)
  local reset = CreateFrame("Button", "PhysicsViewerReset", f, "UIPanelButtonTemplate")
  reset:SetWidth(90)
  reset:SetHeight(22)
  reset:SetPoint("LEFT", fwd, "RIGHT", 4, 0)
  reset:SetText("Reset view")
  reset:SetScript("OnClick", function()
    local v = M.viewer
    v.zoom, v.panX, v.panY, v.facing = M.viewerZoom, 0, 0, 0
    M.ViewerApply()
  end)
  -- sliders for exact control (they follow mouse drags too)
  f.sliders = {}
  local defs = {
    {"facing", "Spin", 0, 6.2832, 0.01, function(v) return string.format("%d°", math.floor(v * 57.2958 + 0.5)) end},
    {"zoom", "Zoom", -12, 4, 0.05, function(v) return string.format("%.2f", v) end},
    {"panX", "Move sideways", -4, 4, 0.01, function(v) return string.format("%.2f", v) end},
    {"panY", "Move up/down", -4, 4, 0.01, function(v) return string.format("%.2f", v) end},
  }
  for i = 1, table.getn(defs) do
    local d = defs[i]
    local sname = "PhysicsViewerSlider" .. i
    local sl = CreateFrame("Slider", sname, f, "OptionsSliderTemplate")
    sl:SetWidth(220)
    sl:SetHeight(16)
    sl:SetPoint("TOPRIGHT", f, "TOPRIGHT", -24, -40 - (i - 1) * 46)
    sl:SetMinMaxValues(d[3], d[4])
    sl:SetValueStep(d[5])
    getglobal(sname .. "Low"):SetText("")
    getglobal(sname .. "High"):SetText("")
    sl.key, sl.label, sl.fmt = d[1], d[2], d[6]
    sl:SetScript("OnValueChanged", function()
      getglobal(this:GetName() .. "Text"):SetText(this.label .. ": " .. this.fmt(this:GetValue()))
      if M.viewer.syncing then return end
      M.viewer[this.key] = this:GetValue()
      M.ViewerApply()
    end)
    f.sliders[i] = sl
  end
  -- hidden geosets (other hair styles, gear not worn): skipped unless this is ticked
  local hid = CreateFrame("CheckButton", "PhysicsViewerHidden", f, "UICheckButtonTemplate")
  hid:SetWidth(24)
  hid:SetHeight(24)
  hid:SetPoint("BOTTOMLEFT", f, "BOTTOMLEFT", 10, 38)
  getglobal("PhysicsViewerHiddenText"):SetText("Show hidden geosets")
  hid:SetScript("OnClick", function()
    local on = math.mod(math.floor(M.viewMask / 64), 2) == 1
    M.viewMask = M.viewMask + (on and -64 or 64)
    M.ViewerApply()
  end)
  f.hiddenBox = hid
  local close = CreateFrame("Button", "PhysicsViewerClose", f, "UIPanelButtonTemplate")
  close:SetWidth(80)
  close:SetHeight(22)
  close:SetPoint("BOTTOMRIGHT", f, "BOTTOMRIGHT", -12, 12)
  close:SetText("Close")
  close:SetScript("OnClick", function() M.Viewer(false) end)
  f:SetScript("OnMouseDown", function()
    this.drag = arg1
    this.cx, this.cy = GetCursorPosition()
  end)
  f:SetScript("OnMouseUp", function() this.drag = nil end)
  f:SetScript("OnMouseWheel", function()
    this.zoom = this.zoom + arg1 * (IsShiftKeyDown() and 0.05 or 0.25)
    M.ViewerApply()
  end)
  f:SetScript("OnUpdate", function()
    if this.paused then
      this.model:SetSequenceTime(M.pauseSeq, this.animTime)
    end
    if this.drag then
      local x, y = GetCursorPosition()
      local dx, dy = (x - this.cx) / UIParent:GetEffectiveScale(), (y - this.cy) / UIParent:GetEffectiveScale()
      this.cx, this.cy = x, y
      if this.drag == "LeftButton" then
        this.facing = this.facing + dx * 0.01
      else
        this.panX = this.panX + dx * 0.004
        this.panY = this.panY + dy * 0.004
      end
      M.ViewerApply()
    end
    this.info:SetText("Physics model viewer: left drag turns, right drag moves, wheel zooms (Shift: fine), Escape closes." ..
      (this.paused and string.format("  Paused at %d ms.", this.animTime) or "") .. "\n" .. (P.DebugView() or ""))
  end)
  f:SetScript("OnHide", function()
    P.DebugView(0)
    M.ViewerPause(false)
  end)
  tinsert(UISpecialFrames, "PhysicsViewer")
  M.viewer = f
end

function M.ViewerPause(on)
  local f = M.viewer
  f.paused0 = f.paused
  f.paused = on
  f.pauseBtn:SetText(on and "|cffffd040Paused|r" or "Pause")
  if on then
    -- the time must stay inside the stand animation: past its end the client moves on to the next one
    if not f.paused0 then f.animTime = 0 end
    f.model:SetSequence(M.pauseSeq)
  else
    f.model:SetUnit(f.unit or "player")  -- back to its own animation
    M.ViewerApply()
  end
end

-- Physics viewer: show (true/false/nil = toggle), unit ("player" by default)
function M.Viewer(show, unit)
  if not M.viewer then M.BuildViewer() end
  local f = M.viewer
  if show == nil then show = not f:IsShown() end
  if show then
    f:Show()
    f.unit = unit or "player"
    f.model:SetUnit(f.unit)
    M.ViewerApply()
  else
    f:Hide()
  end
end

-- ------------------------------------------------------------------ slash command
SLASH_PHYSICS1 = "/physics"
SLASH_PHYSICS2 = "/softbody"
SlashCmdList["PHYSICS"] = function(msg)
  msg = string.lower(M.trim(msg))
  if msg == "on" or msg == "off" then
    P.Set("general.enabled", msg == "on" and 1 or 0)
    P.Save()
    M.print("turned " .. msg .. ".")
  elseif msg == "view" or string.sub(msg, 1, 5) == "view " then
    local u = M.trim(string.sub(msg, 6))
    M.Viewer(nil, u ~= "" and u or nil)
  elseif msg == "help" then
    M.print("/physics opens the settings; /physics on or /physics off flips the master switch; /physics view [unit] opens the model viewer with mesh debug lines.")
  else
    M.Toggle()
  end
end

M.BuildMinimap()
