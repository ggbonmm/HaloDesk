import { t } from "./localization.js";

// Desktop layout presets (classic / minimal / workbench), ported from
// George's personal Lume patch. Choosing a layout only rearranges the
// overview page and is remembered locally; applying a preset's Dock
// appearance is a separate, explicit per-field action so pins,
// notifications, startup and taskbar settings are never touched.
const STORAGE_KEY = "halodesk.desktop-layout.v1";
const PRESETS = Object.freeze({
  classic: Object.freeze({ edge: "bottom", material: "liquid-glass", iconScale: 100 }),
  minimal: Object.freeze({ edge: "right", material: "none", iconScale: 72 }),
  workbench: Object.freeze({ edge: "left", material: "frosted-glass", iconScale: 88 }),
});
const LAYOUT_IDS = Object.keys(PRESETS);
const DOCK_FIELDS = ["edge", "material", "iconScale"];
// Widget ids featured on the overview per layout; null keeps the
// default enabled-first selection.
const FEATURED_WIDGETS = Object.freeze({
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
  return FEATURED_WIDGETS[normalizeDesktopLayout(mode)];
}

// One allowlisted Dock field at a time, and only once the Dock state
// has settled; returns null when the preset value is already applied.
export function dockLayoutIntent(state, mode, field) {
  if (!LAYOUT_IDS.includes(mode) || !DOCK_FIELDS.includes(field) || !state?.dock ||
      !["idle", "saved", "recovered"].includes(state.dockStatus)) return null;
  const value = PRESETS[mode][field];
  return state.dock[field] === value ? null : { scope: "dock", key: field, value };
}

const labels = () => ({
  classic: [t("灵动岛", "Island"), t("顶部消息岛与底部 Dock", "Top island and bottom Dock")],
  minimal: [t("极简桌面", "Minimal"), t("少量组件与右侧 Dock", "Few widgets and right Dock")],
  workbench: [t("桌面工作台", "Workbench"), t("集中工具与左侧 Dock", "Grouped tools and left Dock")],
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
  const options = LAYOUT_IDS.map((id) =>
    `<button type="button" class="desktop-layout-option" data-desktop-layout="${id}" aria-pressed="${id === active}">` +
    `${preview(id)}<strong>${names[id][0]}</strong><small>${names[id][1]}</small></button>`).join("");
  const fields = DOCK_FIELDS.map((field) =>
    `<button type="button" data-layout-dock-setting="${field}"${dockLayoutIntent(state, active, field) ? "" : " disabled"}>` +
    `${fieldLabel(field, PRESETS[active][field])}</button>`).join("");
  return `<section class="hd-section desktop-layout-controls" aria-label="${t("桌面形态", "Desktop layouts")}">` +
    `<div class="hd-section__head"><h2 class="hd-section__title">${t("桌面形态", "Desktop layouts")}</h2>` +
    `<button type="button" class="hd-link-btn" data-view="widgets">${t("全部组件", "All widgets")}</button></div>` +
    `<p class="desktop-layout-note">${t("选择总览布局；以下是示意，不是当前桌面截图。", "Choose the overview layout; illustrations are not live screenshots.")}</p>` +
    `<div class="desktop-layout-options" role="group" aria-label="${t("总览布局", "Overview layout")}">${options}</div>` +
    `<div class="desktop-layout-actions"><strong>${t("可选：逐项应用真实 Dock 外观", "Optional: apply individual Dock appearance values")}</strong>` +
    `<div class="desktop-layout-fields">${fields}` +
    `<button type="button" data-open="dock">${t("Dock 设置", "Dock settings")}</button></div>` +
    `<small>${t("每个按钮只修改一项；固定应用、通知、自启动、任务栏透明和自动隐藏不变。", "Each button changes one value only; pins, notifications, startup, and taskbar settings remain unchanged.")}</small></div></section>`;
}

export function syncLayoutControls(root, state, mode) {
  root?.querySelectorAll("[data-layout-dock-setting]").forEach((button) => {
    button.disabled = !dockLayoutIntent(state, normalizeDesktopLayout(mode), button.dataset.layoutDockSetting);
  });
}
