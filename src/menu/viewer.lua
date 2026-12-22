-- physics.dll model viewer. Embedded as the VIEWER_LUA resource; Physics.LoadViewer() runs it the first time the
-- viewer opens (see M.Viewer in menu.lua).
local P = Physics
local M = PhysicsMenu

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
