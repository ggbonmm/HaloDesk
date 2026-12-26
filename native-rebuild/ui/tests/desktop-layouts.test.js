import test from "node:test";
import assert from "node:assert/strict";
import {
  readDesktopLayout,
  writeDesktopLayout,
  normalizeDesktopLayout,
  dockLayoutIntent,
  desktopLayoutControls,
  featuredWidgetIds,
  layoutApplyPlan,
  layoutIntentReady,
  layoutIntentDead,
  readLayoutSnapshot,
  writeLayoutSnapshot,
  LAYOUT_WIDGET_SCOPES,
} from "../desktop-layouts.js";
import { home } from "../pages.js";
import { initialState } from "../state.js";

test("bounded mode storage, safe fallback", () => {
  let value = null;
  const store = {
    getItem: () => value,
    setItem: (key, next) => { assert.equal(key, "halodesk.desktop-layout.v1"); value = next; },
  };
  assert.equal(readDesktopLayout(store), "classic");
  assert.equal(writeDesktopLayout("minimal", store), true);
  assert.equal(readDesktopLayout(store), "minimal");
  assert.equal(writeDesktopLayout("bad", store), false);
  assert.equal(normalizeDesktopLayout("__proto__"), "classic");
  assert.equal(readDesktopLayout({ getItem() { throw Error(); } }), "classic");
});

test("preview is inert and separate from explicit Dock apply", () => {
  const state = initialState(); // dockStatus "loading": apply buttons stay disabled
  const before = JSON.stringify(state);
  for (const mode of ["classic", "minimal", "workbench"]) {
    const html = desktopLayoutControls(state, mode);
    assert.match(html, new RegExp(`data-desktop-layout="${mode}" aria-pressed="true"`));
    assert.equal((html.match(/data-desktop-layout=/g) || []).length, 3);
    assert.equal((html.match(/data-layout-dock-setting="[^"]+" disabled/g) || []).length, 3);
    assert.match(home(state, { desktopLayout: mode }), new RegExp(`desktop-layout-grid--${mode}`));
    assert.doesNotMatch(html, /data-action="(dock-reset|taskbar-toggle|taskbar-transparent|taskbar-autoHide)"/);
  }
  assert.equal(JSON.stringify(state), before);
});

test("layout narrows featured widgets, classic keeps the default selection", () => {
  assert.equal(featuredWidgetIds("classic"), null);
  assert.deepEqual(featuredWidgetIds("minimal"), ["clock", "weather", "todayTodo"]);
  const minimal = home(initialState(), { desktopLayout: "minimal" });
  const grid = minimal.split("desktop-layout-grid--minimal")[1].split("</section>")[0];
  assert.equal((grid.match(/hd-card__open/g) || []).length, 3);
});

test("one allowlisted existing Dock field only", () => {
  const state = { ...initialState(), dockStatus: "idle" };
  for (const [mode, edge, material, scale] of [
    ["minimal", "right", "none", 72],
    ["workbench", "left", "frosted-glass", 88],
  ]) {
    assert.deepEqual(dockLayoutIntent(state, mode, "edge"), { scope: "dock", key: "edge", value: edge });
    assert.deepEqual(dockLayoutIntent(state, mode, "material"), { scope: "dock", key: "material", value: material });
    assert.deepEqual(dockLayoutIntent(state, mode, "iconScale"), { scope: "dock", key: "iconScale", value: scale });
  }
  for (const field of ["enabled", "reset", "pinned", "autoHide", "transparent", "startup", "__proto__"]) {
    assert.equal(dockLayoutIntent(state, "minimal", field), null);
  }
  // Classic preset matches the HaloDesk Dock defaults, so nothing to apply.
  assert.equal(dockLayoutIntent(state, "classic", "edge"), null);
  assert.equal(dockLayoutIntent(state, "classic", "material"), null);
  assert.equal(dockLayoutIntent(state, "classic", "iconScale"), null);
  for (const status of ["saving", "loading", "unavailable", "error"]) {
    assert.equal(dockLayoutIntent({ ...state, dockStatus: status }, "minimal", "edge"), null);
  }
});

// A state where every widget scope and the Dock have loaded, with a
// personal combination: almanac + spectrum + music on, clock off,
// Dock on top at 90%.
function settledState() {
  const state = { ...initialState(), status: "saved", dockStatus: "idle" };
  for (const scope of LAYOUT_WIDGET_SCOPES) {
    if (scope !== "clock") state[`${scope}Status`] = "idle";
    state[scope] = { ...state[scope], enabled: ["almanac", "spectrum"].includes(scope) };
  }
  state.dock = { ...state.dock, edge: "top", material: "frosted-glass", iconScale: 90 };
  return state;
}

test("minimal applies the whole desktop set and snapshots the user's own", () => {
  const state = settledState();
  const plan = layoutApplyPlan(state, { enabled: true }, "minimal", null);
  const enabled = Object.fromEntries(plan.intents.filter(i => i.key === "enabled").map(i => [i.scope, i.value]));
  assert.deepEqual(enabled, { clock: true, weather: true, todayTodo: true, almanac: false, spectrum: false });
  assert.equal(plan.musicEnabled, false);
  assert.deepEqual(plan.intents.filter(i => i.scope === "dock"), [
    { scope: "dock", key: "edge", value: "right" },
    { scope: "dock", key: "material", value: "none" },
    { scope: "dock", key: "iconScale", value: 72 },
  ]);
  assert.equal(plan.snapshot.widgets.almanac, true);
  assert.equal(plan.snapshot.widgets.clock, false);
  assert.equal(plan.snapshot.music, true);
  assert.deepEqual(plan.snapshot.dock, { edge: "top", material: "frosted-glass", iconScale: 90 });
  assert.equal(plan.clearSnapshot, false);
});

test("workbench keeps its five widgets; switching layouts keeps the original snapshot", () => {
  const state = settledState();
  const first = layoutApplyPlan(state, { enabled: false }, "minimal", null);
  const plan = layoutApplyPlan(state, { enabled: false }, "workbench", first.snapshot);
  const enabled = Object.fromEntries(plan.intents.filter(i => i.key === "enabled").map(i => [i.scope, i.value]));
  assert.deepEqual(enabled, {
    clock: true, calendar: true, weather: true, todayTodo: true,
    performance: true, almanac: false, spectrum: false,
  });
  assert.deepEqual(plan.snapshot, first.snapshot);
});

test("classic restores the snapshot combination and clears it", () => {
  const snapshot = layoutApplyPlan(settledState(), { enabled: true }, "minimal", null).snapshot;
  // Desktop now in minimal shape.
  const state = settledState();
  for (const scope of LAYOUT_WIDGET_SCOPES)
    state[scope] = { ...state[scope], enabled: ["clock", "weather", "todayTodo"].includes(scope) };
  state.dock = { ...state.dock, edge: "right", material: "none", iconScale: 72 };
  const plan = layoutApplyPlan(state, { enabled: false }, "classic", snapshot);
  const enabled = Object.fromEntries(plan.intents.filter(i => i.key === "enabled").map(i => [i.scope, i.value]));
  assert.deepEqual(enabled, { clock: false, weather: false, todayTodo: false, almanac: true, spectrum: true });
  assert.equal(plan.musicEnabled, true);
  assert.deepEqual(plan.intents.filter(i => i.scope === "dock"), [
    { scope: "dock", key: "edge", value: "top" },
    { scope: "dock", key: "material", value: "frosted-glass" },
    { scope: "dock", key: "iconScale", value: 90 },
  ]);
  assert.equal(plan.clearSnapshot, true);
  // No snapshot: classic only resets the Dock preset, widgets untouched.
  const bare = layoutApplyPlan(state, { enabled: false }, "classic", null);
  assert.equal(bare.intents.every(i => i.scope === "dock"), true);
  assert.equal(bare.clearSnapshot, false);
});

test("no plan while states load; queue readiness follows scope settling", () => {
  assert.equal(layoutApplyPlan(initialState(), { enabled: false }, "minimal", null), null);
  const state = settledState();
  assert.equal(layoutIntentReady(state, { scope: "dock", key: "edge", value: "right" }), true);
  assert.equal(layoutIntentReady({ ...state, dockStatus: "saving" }, { scope: "dock", key: "edge" }), false);
  assert.equal(layoutIntentReady({ ...state, weatherStatus: "saving" }, { scope: "weather", key: "enabled" }), false);
  assert.equal(layoutIntentDead({ ...state, weatherStatus: "unavailable" }, { scope: "weather" }), true);
  assert.equal(layoutIntentDead({ ...state, status: "error" }, { scope: "clock" }), false);
});

test("snapshot storage round-trips and rejects malformed values", () => {
  let value = null;
  const store = { getItem: () => value, setItem: (key, next) => { value = next; }, removeItem: () => { value = null; } };
  const snapshot = layoutApplyPlan(settledState(), { enabled: true }, "minimal", null).snapshot;
  assert.equal(writeLayoutSnapshot(snapshot, store), true);
  assert.deepEqual(readLayoutSnapshot(store), snapshot);
  value = JSON.stringify({ widgets: { clock: "yes" }, dock: {} });
  assert.equal(readLayoutSnapshot(store), null);
  value = "not json";
  assert.equal(readLayoutSnapshot(store), null);
});
