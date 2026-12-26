import { t } from "./localization.js";

// Desktop layout presets (classic / minimal / workbench). Choosing a
// layout applies the whole set to the real desktop: the widget
// enable/disable combination plus the Dock edge/material/icon size.
// The user's own combination is snapshotted before the first
// non-classic layout is applied and restored when switching back to
// classic, so experimenting with a layout never loses their setup.
// Pins, notifications, startup and taskbar settings are never touched.
const STORAGE_KEY = "halodesk.desktop-layout.v1";
const SNAPSHOT_KEY = "halodesk.desktop-layout.snapshot.v1";
const PRESETS = Object.freeze({
  classic: Object.freeze({ edge: "bottom", material: "liquid-glass", iconScale: 100 }),
  minimal: Object.freeze({ edge: "right", material: "none", iconScale: 72 }),
  workbench: Object.freeze({ edge: "left", material: "frosted-glass", iconScale: 88 }),
});
const LAYOUT_IDS = Object.keys(PRESETS);
const DOCK_FIELDS = ["edge", "material", "iconScale"];
// Every desktop widget whose enable state the settings channel can
// drive (request(scope, "enabled", bool)); the desktop music widget
// has its own controller and is handled separately.
export const LAYOUT_WIDGET_SCOPES = Object.freeze([
  "clock", "calendar", "weather", "todayTodo", "almanac", "performance",
  "deviceBattery", "spectrum", "pomodoro", "moments", "countdown", "organizer",
]);
// Widgets left on the desktop per layout; classic restores the
// snapshot instead of forcing a set. Featured on the overview too.
const LAYOUT_WIDGETS = Object.freeze({
  classic: null,
  minimal: Object.freeze(["clock", "weather", "todayTodo"]),
  workbench: Object.freeze(["performance", "clock", "weather", "todayTodo", "calendar"]),
});

export const normalizeDesktopLayout = (value) => (LAYOUT_IDS.includes(value) ? value : "classic");

export function readDesktopLayout(storage) {
  try {
    return normalizeDesktopLayout((storage ?? globalThis.localStorage).getItem(STORAGE_KEY));
  } catch {
    return "classic";
  }
}

export function writeDesktopLayout(mode, storage) {
  if (!LAYOUT_IDS.includes(mode)) return false;
  try {
    (storage ?? globalThis.localStorage).setItem(STORAGE_KEY, mode);
    return true;
  } catch {
    return false;
  }
}

export function featuredWidgetIds(mode) {
  return LAYOUT_WIDGETS[normalizeDesktopLayout(mode)];
}

const scopeStatus = (state, scope) => (scope === "clock" ? state?.status : state?.[`${scope}Status`]);
// A scope's enabled value is only trustworthy once its host state has
// loaded and no save is in flight; applying earlier could snapshot or
// switch off widgets based on placeholder defaults.
// Error/unavailable scopes count as settled: their intent is dropped
// as dead instead of blocking every layout forever.
const scopeSettled = (state, scope) => !["loading", "saving"].includes(scopeStatus(state, scope));
const dockSettled = (state) => ["idle", "saved", "recovered"].includes(state?.dockStatus);

export function layoutReady(state) {
  return !!state?.dock && dockSettled(state) &&
    LAYOUT_WIDGET_SCOPES.every((scope) => scopeSettled(state, scope));
}

// Whether a queued intent may be sent now. Requests to a scope that
// is still saving/loading would be dropped by the caller, and the
// three Dock fields share one scope, so they must go one at a time.
export function layoutIntentReady(state, intent) {
  if (intent.scope === "dock") return dockSettled(state);
  return scopeSettled(state, intent.scope);
}
export function layoutIntentDead(state, intent) {
  const status = intent.scope === "dock" ? state?.dockStatus : scopeStatus(state, intent.scope);
  return ["unavailable", "error"].includes(status) && intent.scope !== "clock";
}

export function captureLayoutSnapshot(state, music) {
  const widgets = {};
  for (const scope of LAYOUT_WIDGET_SCOPES) widgets[scope] = !!state?.[scope]?.enabled;
  const dock = {};
  for (const field of DOCK_FIELDS) dock[field] = state?.dock?.[field] ?? PRESETS.classic[field];
  return { widgets, music: !!music?.enabled, dock };
}

const validSnapshot = (value) => {
  if (!value || typeof value !== "object") return null;
  const widgets = {};
  for (const scope of LAYOUT_WIDGET_SCOPES) {
    if (typeof value.widgets?.[scope] !== "boolean") return null;
    widgets[scope] = value.widgets[scope];
  }
  const dock = {};
  for (const field of DOCK_FIELDS) {
    const fieldValue = value.dock?.[field];
    const ok = field === "iconScale"
      ? Number.isInteger(fieldValue) && fieldValue >= 50 && fieldValue <= 200
      : typeof fieldValue === "string" && fieldValue.length > 0 && fieldValue.length <= 32;
    if (!ok) return null;
    dock[field] = fieldValue;
  }
  return { widgets, music: value.music === true, dock };
};

export function readLayoutSnapshot(storage) {
  try {
    return validSnapshot(JSON.parse((storage ?? globalThis.localStorage).getItem(SNAPSHOT_KEY)));
  } catch {
    return null;
  }
}

export function writeLayoutSnapshot(snapshot, storage) {
  const valid = validSnapshot(snapshot);
  if (!valid) return false;
  try {
    (storage ?? globalThis.localStorage).setItem(SNAPSHOT_KEY, JSON.stringify(valid));
    return true;
  } catch {
    return false;
  }
}

export function clearLayoutSnapshot(storage) {
  try {
    (storage ?? globalThis.localStorage).removeItem(SNAPSHOT_KEY);
  } catch { /* a stale snapshot only affects the next classic restore */ }
}

// The full one-click apply plan for a layout, or null while component
// states are still loading/saving. Intents only cover values that
// actually change; the caller queues them and sends each once its
// scope settles. `snapshot` is the stored pre-layout combination:
// non-classic layouts keep (or create) it, classic restores and
// clears it.
export function layoutApplyPlan(state, music, mode, snapshot) {
  const layout = normalizeDesktopLayout(mode);
  if (!layoutReady(state)) return null;
  const stored = validSnapshot(snapshot);
  const intents = [];
  let musicEnabled = null;
  if (layout === "classic") {
    const dock = stored?.dock ?? PRESETS.classic;
    if (stored) {
      for (const scope of LAYOUT_WIDGET_SCOPES) {
        if (!!state[scope]?.enabled !== stored.widgets[scope])
          intents.push({ scope, key: "enabled", value: stored.widgets[scope] });
      }
      if (!!music?.enabled !== stored.music) musicEnabled = stored.music;
    }
    for (const field of DOCK_FIELDS) {
      if (state.dock[field] !== dock[field]) intents.push({ scope: "dock", key: field, value: dock[field] });
    }
    return { intents, musicEnabled, snapshot: null, clearSnapshot: !!stored };
  }
  const onDesktop = new Set(LAYOUT_WIDGETS[layout]);
  for (const scope of LAYOUT_WIDGET_SCOPES) {
    const value = onDesktop.has(scope);
    if (!!state[scope]?.enabled !== value) intents.push({ scope, key: "enabled", value });
  }
  if (music?.enabled) musicEnabled = false;
  for (const field of DOCK_FIELDS) {
    if (state.dock[field] !== PRESETS[layout][field])
      intents.push({ scope: "dock", key: field, value: PRESETS[layout][field] });
  }
  return { intents, musicEnabled, snapshot: stored ?? captureLayoutSnapshot(state, music), clearSnapshot: false };
}

// One allowlisted Dock field at a time, and only once the Dock state
// has settled; returns null when the preset value is already applied.
export function dockLayoutIntent(state, mode, field) {
  if (!LAYOUT_IDS.includes(mode) || !DOCK_FIELDS.includes(field) || !state?.dock ||
      !dockSettled(state)) return null;
  const value = PRESETS[mode][field];
  return state.dock[field] === value ? null : { scope: "dock", key: field, value };
}

const labels = () => ({
  classic: [t("灵动岛", "Island"),
    t("恢复你自己的组件组合，Dock 回到底部液态玻璃", "Restores your own widget set; Dock back to bottom liquid glass")],
  minimal: [t("极简桌面", "Minimal"),
    t("桌面只留时钟、天气、待办，Dock 移到右侧无材质小图标", "Desktop keeps only clock, weather and tasks; Dock moves right, plain and small")],
  workbench: [t("桌面工作台", "Workbench"),
    t("桌面留性能、时钟、天气、待办、日历，Dock 移到左侧磨砂玻璃", "Desktop keeps performance, clock, weather, tasks and calendar; Dock moves left in frosted glass")],
});

function preview(id) {
  return `<span class="layout-art layout-art--${id}" aria-hidden="true">` +
    `<span class="layout-art__island"></span><span class="layout-art__widgets"><i></i><i></i><i></i></span>` +
    `<span class="layout-art__dock"><i></i><i></i><i></i><i></i></span><span class="layout-art__taskbar"></span></span>`;
}

function fieldLabel(field, value) {
  if (field === "iconScale") return `${t("图标大小", "Icon size")} ${value}%`;
  if (field === "edge") {
    const edge = { bottom: t("底部", "Bottom"), right: t("右侧", "Right"), left: t("左侧", "Left") }[value];
    return `${t("Dock 位置", "Dock edge")} · ${edge}`;
  }
  const material = {
    "liquid-glass": t("液态玻璃", "Liquid glass"),
    "frosted-glass": t("磨砂玻璃", "Frosted glass"),
    none: t("无材质", "No material"),
  }[value];
  return `${t("Dock 材质", "Dock material")} · ${material}`;
}

export function desktopLayoutControls(state, mode) {
  const active = normalizeDesktopLayout(mode);
  const names = labels();
  const ready = layoutReady(state);
  const options = LAYOUT_IDS.map((id) =>
    `<button type="button" class="desktop-layout-option" data-desktop-layout="${id}" aria-pressed="${id === active}"${ready ? "" : " disabled"}>` +
    `${preview(id)}<strong>${names[id][0]}</strong><small>${names[id][1]}</small></button>`).join("");
  const fields = DOCK_FIELDS.map((field) =>
    `<button type="button" data-layout-dock-setting="${field}"${dockLayoutIntent(state, active, field) ? "" : " disabled"}>` +
    `${fieldLabel(field, PRESETS[active][field])}</button>`).join("");
  return `<section class="hd-section desktop-layout-controls" aria-label="${t("桌面形态", "Desktop layouts")}">` +
    `<div class="hd-section__head"><h2 class="hd-section__title">${t("桌面形态", "Desktop layouts")}</h2>` +
    `<button type="button" class="hd-link-btn" data-view="widgets">${t("全部组件", "All widgets")}</button></div>` +
    `<p class="desktop-layout-note">${t("点一种形态，桌面组件组合和 Dock 会立刻整套切换；切回「灵动岛」恢复你原来的组合。示意图不是桌面截图。", "Pick a layout and the desktop widgets plus Dock switch as a set; switching back to Island restores your own combination. Illustrations are not live screenshots.")}</p>` +
    `<div class="desktop-layout-options" role="group" aria-label="${t("桌面形态", "Desktop layout")}">${options}</div>` +
    `<div class="desktop-layout-actions"><strong>${t("也可以只微调 Dock 外观", "Or fine-tune the Dock appearance only")}</strong>` +
    `<div class="desktop-layout-fields">${fields}` +
    `<button type="button" data-open="dock">${t("Dock 设置", "Dock settings")}</button></div>` +
    `<small>${t("形态切换只改组件启停和 Dock 位置/材质/图标大小；固定应用、通知、自启动、任务栏透明和自动隐藏不变。", "Layouts only change widget on/off and Dock edge/material/icon size; pins, notifications, startup, and taskbar settings remain unchanged.")}</small></div></section>`;
}

export function syncLayoutControls(root, state, mode) {
  const ready = layoutReady(state);
  root?.querySelectorAll("[data-desktop-layout]").forEach((button) => {
    button.disabled = !ready;
  });
  root?.querySelectorAll("[data-layout-dock-setting]").forEach((button) => {
    button.disabled = !dockLayoutIntent(state, normalizeDesktopLayout(mode), button.dataset.layoutDockSetting);
  });
}
