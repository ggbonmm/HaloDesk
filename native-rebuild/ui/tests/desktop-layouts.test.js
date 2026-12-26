import test from "node:test";
import assert from "node:assert/strict";
import {
  readDesktopLayout,
  writeDesktopLayout,
  normalizeDesktopLayout,
  dockLayoutIntent,
  desktopLayoutControls,
  featuredWidgetIds,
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
